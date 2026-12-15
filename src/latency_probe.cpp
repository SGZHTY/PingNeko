#include "latency_probe.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <sstream>
#include <vector>

namespace {

std::wstring FormatMbps(double bytesPerSec) {
    double mbps = bytesPerSec * 8.0 / 1000000.0;
    double mbs = bytesPerSec / 1048576.0;
    wchar_t buf[64];
    swprintf(buf, std::size(buf), L"%.2f MB/s (%.1f Mbps)", mbs, mbps);
    return buf;
}

std::wstring NormalizeWinHttpProxy(const std::wstring& raw) {
    // System registry may contain "127.0.0.1:7890" or "http=127.0.0.1:7890;https=127.0.0.1:7890"
    std::wstring s = raw;
    if (s.find(L'=') == std::wstring::npos && s.find(L"://") != std::wstring::npos) {
        size_t p = s.find(L"://");
        s = s.substr(p + 3);
    }
    return s;
}

} // namespace

LatencyProber::LatencyProber() = default;

LatencyProber::~LatencyProber() {
    Stop();
    if (speedThread_.joinable()) {
        speedThread_.join();
    }
}

void LatencyProber::Configure(const std::wstring& directHost, int directPort,
                              const std::wstring& proxyUrl, int intervalSec, bool enabled) {
    std::lock_guard<std::mutex> lk(cfgMutex_);
    directHost_ = directHost.empty() ? L"223.5.5.5" : directHost;
    directPort_ = directPort > 0 ? directPort : 443;
    proxyUrl_ = proxyUrl.empty() ? L"http://www.gstatic.com/generate_204" : proxyUrl;
    intervalSec_ = std::clamp(intervalSec, 2, 60);
    enabled_ = enabled;
}

void LatencyProber::Start() {
    if (running_.exchange(true)) return;
    worker_ = std::thread(&LatencyProber::WorkerLoop, this);
}

void LatencyProber::Stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) {
        worker_.join();
    }
}

LatencySnapshot LatencyProber::GetSnapshot() const {
    std::lock_guard<std::mutex> lk(snapMutex_);
    return snapshot_;
}

bool LatencyProber::ReadSystemProxy(bool& enabled, std::wstring& server) {
    enabled = false;
    server.clear();

    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings",
                      0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }

    DWORD dwEnable = 0;
    DWORD sz = sizeof(dwEnable);
    if (RegQueryValueExW(hKey, L"ProxyEnable", nullptr, nullptr, reinterpret_cast<LPBYTE>(&dwEnable), &sz) == ERROR_SUCCESS) {
        enabled = (dwEnable != 0);
    }

    wchar_t buf[512] = {};
    DWORD strSz = sizeof(buf);
    if (RegQueryValueExW(hKey, L"ProxyServer", nullptr, nullptr, reinterpret_cast<LPBYTE>(buf), &strSz) == ERROR_SUCCESS) {
        server = buf;
    }

    RegCloseKey(hKey);
    if (server.empty()) enabled = false;
    return true;
}

int LatencyProber::ProbeTcpDirectMs(const std::wstring& host, int port, int timeoutMs) {
    std::string hostA(host.begin(), host.end());
    std::string portA = std::to_string(port);

    addrinfo hints = {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    addrinfo* res = nullptr;
    if (getaddrinfo(hostA.c_str(), portA.c_str(), &hints, &res) != 0 || !res) {
        return -1;
    }

    int rttMs = -1;
    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s != INVALID_SOCKET) {
        u_long nonBlock = 1;
        ioctlsocket(s, FIONBIO, &nonBlock);

        auto t0 = std::chrono::steady_clock::now();
        int r = connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen));
        if (r == 0) {
            auto t1 = std::chrono::steady_clock::now();
            rttMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
        } else if (WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            timeval tv = {};
            tv.tv_sec = timeoutMs / 1000;
            tv.tv_usec = (timeoutMs % 1000) * 1000;

            int sel = select(0, nullptr, &wfds, &efds, &tv);
            if (sel > 0 && FD_ISSET(s, &wfds)) {
                int soErr = 0;
                int optLen = sizeof(soErr);
                if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &optLen) == 0 && soErr == 0) {
                    auto t1 = std::chrono::steady_clock::now();
                    rttMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
                }
            }
        }
        closesocket(s);
    }

    freeaddrinfo(res);
    return rttMs;
}

int LatencyProber::ProbeHttpViaProxyMs(const std::wstring& url, const std::wstring& proxyServer, int timeoutMs) {
    URL_COMPONENTSW uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256] = {};
    wchar_t pathBuf[512] = {};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        return -1;
    }

    std::wstring normProxy = NormalizeWinHttpProxy(proxyServer);
    HINTERNET hSession = WinHttpOpen(L"PingNeko/1.0", WINHTTP_ACCESS_TYPE_NAMED_PROXY,
                                     normProxy.c_str(), L"<local>", 0);
    if (!hSession) return -1;

    WinHttpSetTimeouts(hSession, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    int rttMs = -1;
    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (hConnect) {
        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", pathBuf, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hReq) {
            auto t0 = std::chrono::steady_clock::now();
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                DWORD code = 0, sz = sizeof(code);
                if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX) &&
                    code >= 200 && code < 400) {
                    auto t1 = std::chrono::steady_clock::now();
                    rttMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return rttMs;
}

void LatencyProber::WorkerLoop() {
    while (running_.load()) {
        std::wstring dHost, pUrl;
        int dPort = 443;
        int interval = 4;
        bool enabled = true;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            dHost = directHost_;
            dPort = directPort_;
            pUrl = proxyUrl_;
            interval = intervalSec_;
            enabled = enabled_;
        }

        if (enabled && !speedTestRunning_.load()) {
            bool proxyOn = false;
            std::wstring proxySrv;
            ReadSystemProxy(proxyOn, proxySrv);

            int dMs = ProbeTcpDirectMs(dHost, dPort, 2500);
            int pMs = -2;
            if (proxyOn && !proxySrv.empty()) {
                pMs = ProbeHttpViaProxyMs(pUrl, proxySrv, 3500);
            }

            std::lock_guard<std::mutex> lk(snapMutex_);
            snapshot_.directMs = dMs;
            snapshot_.proxyMs = pMs;
            snapshot_.systemProxyEnabled = proxyOn;
            snapshot_.systemProxyServer = proxySrv;
        }

        for (int i = 0; i < interval * 10 && running_.load(); ++i) {
            Sleep(100);
        }
    }
}

double LatencyProber::MeasureDownloadBytesPerSec(const std::wstring& url, bool useProxy,
                                                 const std::wstring& proxyServer, int maxDurationMs) {
    URL_COMPONENTSW uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256] = {};
    wchar_t pathBuf[1024] = {};
    uc.lpszHostName = hostBuf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
    uc.lpszUrlPath = pathBuf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
        return 0.0;
    }

    DWORD accessType = useProxy ? WINHTTP_ACCESS_TYPE_NAMED_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY;
    std::wstring normProxy = useProxy ? NormalizeWinHttpProxy(proxyServer) : L"";
    HINTERNET hSession = WinHttpOpen(L"PingNeko/1.0", accessType,
                                     useProxy ? normProxy.c_str() : WINHTTP_NO_PROXY_NAME,
                                     useProxy ? L"<local>" : WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return 0.0;

    WinHttpSetTimeouts(hSession, 4000, 4000, 4000, 4000);
    double speed = 0.0;

    HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
    if (hConnect) {
        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", pathBuf, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (hReq) {
            const wchar_t* rangeHdr = L"Range: bytes=0-31457279\r\n";
            WinHttpAddRequestHeaders(hReq, rangeHdr, static_cast<DWORD>(wcslen(rangeHdr)), WINHTTP_ADDREQ_FLAG_ADD);

            auto tStart = std::chrono::steady_clock::now();
            if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hReq, nullptr)) {
                auto tDataStart = std::chrono::steady_clock::now();
                uint64_t totalBytes = 0;
                std::vector<char> buf(65536);

                while (true) {
                    auto now = std::chrono::steady_clock::now();
                    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - tStart).count();
                    if (elapsedMs >= maxDurationMs) break;

                    DWORD read = 0;
                    if (!WinHttpReadData(hReq, buf.data(), static_cast<DWORD>(buf.size()), &read) || read == 0) {
                        break;
                    }
                    totalBytes += read;
                }

                auto tEnd = std::chrono::steady_clock::now();
                double sec = std::chrono::duration<double>(tEnd - tDataStart).count();
                if (sec < 0.05) sec = std::chrono::duration<double>(tEnd - tStart).count();
                if (sec > 0.05 && totalBytes > 0) {
                    speed = static_cast<double>(totalBytes) / sec;
                }
            }
            WinHttpCloseHandle(hReq);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return speed;
}

bool LatencyProber::StartQuickSpeedTest(std::function<void(const SpeedTestReport&)> onComplete) {
    if (speedTestRunning_.exchange(true)) {
        return false;
    }
    if (speedThread_.joinable()) {
        speedThread_.join();
    }

    speedThread_ = std::thread([this, cb = std::move(onComplete)]() {
        SpeedTestReport rep;
        std::wstring dHost, pUrl;
        int dPort = 443;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            dHost = directHost_;
            dPort = directPort_;
            pUrl = proxyUrl_;
        }

        ReadSystemProxy(rep.proxyEnabled, rep.proxyServer);

        // 1. Direct latency & 5s domestic CDN download (bypassing system proxy)
        rep.directPingMs = ProbeTcpDirectMs(dHost, dPort, 3000);
        rep.directBytesPerSec = MeasureDownloadBytesPerSec(
            L"https://dldir1.qq.com/weixin/Windows/WeChatSetup.exe",
            false, L"", 5000);

        // 2. Proxy latency & 5s overseas CDN download (via current system proxy)
        if (rep.proxyEnabled && !rep.proxyServer.empty()) {
            rep.proxyPingMs = ProbeHttpViaProxyMs(pUrl, rep.proxyServer, 4000);
            rep.proxyBytesPerSec = MeasureDownloadBytesPerSec(
                L"https://dl.google.com/android/repository/platform-tools-latest-windows.zip",
                true, rep.proxyServer, 5000);
        }

        // 3. Build concise diagnosis verdict
        double dMB = rep.directBytesPerSec / 1048576.0;
        double pMB = rep.proxyBytesPerSec / 1048576.0;
        if (!rep.proxyEnabled) {
            rep.verdict = L"系统代理未开启，仅测得物理网络直连速度：" + FormatMbps(rep.directBytesPerSec);
        } else if (dMB < 0.8 && pMB < 0.8) {
            rep.verdict = L"底层热点/宽带直连本身较慢，建议先改善信号或切换网络。";
        } else if (dMB >= 1.0 && pMB < dMB * 0.45) {
            rep.verdict = L"底层网络尚可，过梯子后衰减严重 —— 瓶颈在当前代理节点，建议换节点。";
        } else if (rep.proxyPingMs < 0 || pMB < 0.1) {
            rep.verdict = L"代理通道超时或极慢，请检查当前代理节点是否失效。";
        } else {
            rep.verdict = L"底层网络与梯子通道均表现正常。";
        }

        speedTestRunning_.store(false);
        if (cb) cb(rep);
    });
    return true;
}
