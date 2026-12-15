#include "proxy_monitor.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <evntrace.h>
#include <evntcons.h>
#include <tdh.h>

#include <algorithm>
#include <cstring>
#include <cwctype>

namespace {

constexpr wchar_t kEtwSessionName[] = L"PingNekoKernelNetSession";

// Microsoft-Windows-Kernel-Network {7dd42a49-5329-4832-8dfd-43d979153a88}
const GUID kKernelNetworkProviderGuid = {
    0x7dd42a49, 0x5329, 0x4832, {0x8d, 0xfd, 0x43, 0xd9, 0x79, 0x15, 0x3a, 0x88}
};

bool IsLoopbackIpv4(uint32_t addrNetOrder) {
    // 127.0.0.0/8 in network byte order has 127 in the lowest-address byte
    const uint8_t firstOctet = static_cast<uint8_t>(addrNetOrder & 0xFF);
    return firstOctet == 127;
}

bool IsLoopbackIpv6(const uint8_t addr[16]) {
    for (int i = 0; i < 15; ++i) {
        if (addr[i] != 0) return false;
    }
    return addr[15] == 1;
}

bool ParseSimpleJsonField(const std::string& line, const char* key, uint64_t& outVal) {
    std::string pattern = std::string("\"") + key + "\"";
    size_t pos = line.find(pattern);
    if (pos == std::string::npos) return false;
    pos = line.find(':', pos + pattern.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
    if (pos >= line.size() || line[pos] < '0' || line[pos] > '9') return false;
    uint64_t val = 0;
    while (pos < line.size() && line[pos] >= '0' && line[pos] <= '9') {
        val = val * 10 + static_cast<uint64_t>(line[pos] - '0');
        ++pos;
    }
    outVal = val;
    return true;
}

} // namespace

ProxyNetMonitor* ProxyNetMonitor::sEtwInstance_ = nullptr;

ProxyNetMonitor::ProxyNetMonitor() {
    isElevated_ = IsProcessElevated();
}

ProxyNetMonitor::~ProxyNetMonitor() {
    Stop();
}

bool ProxyNetMonitor::IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev = {};
    DWORD retLen = 0;
    bool elevated = false;
    if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &retLen)) {
        elevated = (elev.TokenIsElevated != 0);
    }
    CloseHandle(token);
    return elevated;
}

void ProxyNetMonitor::Configure(const std::wstring& clashApiUrl,
                                const std::wstring& clashApiSecret,
                                const std::vector<std::wstring>& processPatterns) {
    bool wasRunning = running_.load();
    if (wasRunning) Stop();

    clashApiUrl_ = clashApiUrl;
    clashApiSecret_ = clashApiSecret;
    processPatterns_ = processPatterns;

    if (wasRunning) Start();
}

void ProxyNetMonitor::Start() {
    if (running_.exchange(true)) return;
    lastSampleTickMs_ = GetTickCount64();
    RefreshTrackedPids();

    if (!clashApiUrl_.empty()) {
        StartClashWorker();
    }
    if (isElevated_) {
        StartEtwWorker();
    }
}

void ProxyNetMonitor::Stop() {
    if (!running_.exchange(false)) return;
    StopClashWorker();
    StopEtwWorker();
}

void ProxyNetMonitor::RefreshTrackedPids() {
    std::set<uint32_t> found;
    std::wstring primaryName;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = {};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                std::wstring exe = pe.szExeFile;
                std::wstring base = exe;
                std::transform(base.begin(), base.end(), base.begin(), ::towlower);
                if (base.size() > 4 && base.substr(base.size() - 4) == L".exe") {
                    base.resize(base.size() - 4);
                }

                for (const auto& pat : processPatterns_) {
                    if (pat.empty()) continue;
                    // Match prefix (e.g. "mihomo" matches "mihomo-windows-386")
                    if (base.rfind(pat, 0) == 0 || base == pat) {
                        found.insert(pe.th32ProcessID);
                        if (primaryName.empty()) {
                            primaryName = exe;
                            if (primaryName.size() > 4) {
                                std::wstring tail = primaryName.substr(primaryName.size() - 4);
                                std::transform(tail.begin(), tail.end(), tail.begin(), ::towlower);
                                if (tail == L".exe") {
                                    primaryName.resize(primaryName.size() - 4);
                                }
                            }
                        }
                        break;
                    }
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    std::lock_guard<std::mutex> lk(pidMutex_);
    trackedPids_ = std::move(found);
    detectedProcessName_ = std::move(primaryName);
}

// ============================================================
// Priority 1: Clash / Mihomo External Controller /traffic API
// ============================================================

void ProxyNetMonitor::StartClashWorker() {
    clashConnected_.store(false);
    clashThread_ = std::thread(&ProxyNetMonitor::ClashWorkerLoop, this);
}

void ProxyNetMonitor::StopClashWorker() {
    clashConnected_.store(false);
    if (clashThread_.joinable()) {
        clashThread_.join();
    }
}

void ProxyNetMonitor::ClashWorkerLoop() {
    while (running_.load()) {
        std::wstring url = clashApiUrl_;
        while (!url.empty() && url.back() == L'/') url.pop_back();
        url += L"/traffic";

        URL_COMPONENTSW uc = {};
        uc.dwStructSize = sizeof(uc);
        wchar_t hostBuf[256] = {};
        wchar_t pathBuf[512] = {};
        uc.lpszHostName = hostBuf;
        uc.dwHostNameLength = static_cast<DWORD>(std::size(hostBuf));
        uc.lpszUrlPath = pathBuf;
        uc.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuf));

        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
            Sleep(3000);
            continue;
        }

        HINTERNET hSession = WinHttpOpen(L"PingNeko/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) {
            Sleep(2000);
            continue;
        }

        WinHttpSetTimeouts(hSession, 2000, 2000, 2000, 3000);
        HINTERNET hConnect = WinHttpConnect(hSession, hostBuf, uc.nPort, 0);
        HINTERNET hRequest = nullptr;
        if (hConnect) {
            DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
            hRequest = WinHttpOpenRequest(hConnect, L"GET", pathBuf, nullptr,
                                          WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        }

        if (hRequest) {
            if (!clashApiSecret_.empty()) {
                std::wstring hdr = L"Authorization: Bearer " + clashApiSecret_ + L"\r\n";
                WinHttpAddRequestHeaders(hRequest, hdr.c_str(), static_cast<DWORD>(hdr.size()),
                                         WINHTTP_ADDREQ_FLAG_ADD);
            }

            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr)) {
                DWORD statusCode = 0;
                DWORD sz = sizeof(statusCode);
                WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &sz, WINHTTP_NO_HEADER_INDEX);
                if (statusCode == 200) {
                    clashConnected_.store(true);
                    std::string lineBuf;
                    char chunk[1024];
                    while (running_.load()) {
                        DWORD avail = 0;
                        if (!WinHttpQueryDataAvailable(hRequest, &avail)) break;
                        if (avail == 0) break;
                        DWORD toRead = std::min<DWORD>(avail, sizeof(chunk));
                        DWORD read = 0;
                        if (!WinHttpReadData(hRequest, chunk, toRead, &read) || read == 0) break;

                        lineBuf.append(chunk, read);
                        size_t nl = 0;
                        while ((nl = lineBuf.find('\n')) != std::string::npos) {
                            std::string line = lineBuf.substr(0, nl);
                            lineBuf.erase(0, nl + 1);
                            uint64_t up = 0, down = 0;
                            if (ParseSimpleJsonField(line, "up", up) &&
                                ParseSimpleJsonField(line, "down", down)) {
                                clashTx_.store(up);
                                clashRx_.store(down);
                                clashLastTickMs_.store(GetTickCount64());
                            }
                        }
                    }
                }
            }
        }

        clashConnected_.store(false);
        if (hRequest) WinHttpCloseHandle(hRequest);
        if (hConnect) WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);

        for (int i = 0; i < 20 && running_.load(); ++i) {
            Sleep(100);
        }
    }
}

// ============================================================
// Priority 2: Elevated ETW (Microsoft-Windows-Kernel-Network)
// ============================================================

void ProxyNetMonitor::StartEtwWorker() {
    sEtwInstance_ = this;
    etwActive_.store(false);
    etwRxAccum_.store(0);
    etwTxAccum_.store(0);
    etwPrevRx_ = 0;
    etwPrevTx_ = 0;

    // Allocate properties struct + session name
    const size_t nameBytes = (wcslen(kEtwSessionName) + 1) * sizeof(wchar_t);
    const size_t propSize = sizeof(EVENT_TRACE_PROPERTIES) + nameBytes;
    std::vector<BYTE> propBuf(propSize, 0);
    auto* props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propBuf.data());
    props->Wnode.BufferSize = static_cast<ULONG>(propSize);
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->Wnode.ClientContext = 1;
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);

    // Stop any leftover orphaned session from a previous crash
    ControlTraceW(0, kEtwSessionName, props, EVENT_TRACE_CONTROL_STOP);

    // Re-zero and start fresh real-time ETW session
    std::memset(propBuf.data(), 0, propSize);
    props->Wnode.BufferSize = static_cast<ULONG>(propSize);
    props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    props->Wnode.ClientContext = 1;
    props->BufferSize = 64;
    props->MinimumBuffers = 2;
    props->MaximumBuffers = 16;
    props->FlushTimer = 1;
    props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);

    TRACEHANDLE sessionHandle = 0;
    ULONG st = StartTraceW(&sessionHandle, kEtwSessionName, props);
    if (st != ERROR_SUCCESS) {
        return;
    }

    // Enable Microsoft-Windows-Kernel-Network provider (TCP/UDP send & recv)
    st = EnableTraceEx2(sessionHandle, &kKernelNetworkProviderGuid,
                        EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                        TRACE_LEVEL_INFORMATION,
                        0x30, // KERNEL_NETWORK_KEYWORD_IPV4 | KERNEL_NETWORK_KEYWORD_IPV6
                        0, 0, nullptr);
    if (st != ERROR_SUCCESS) {
        ControlTraceW(sessionHandle, kEtwSessionName, props, EVENT_TRACE_CONTROL_STOP);
        return;
    }

    etwSessionHandle_ = static_cast<uint64_t>(sessionHandle);
    etwThread_ = std::thread(&ProxyNetMonitor::EtwWorkerLoop, this);
}

void ProxyNetMonitor::StopEtwWorker() {
    if (etwTraceHandle_ != 0) {
        CloseTrace(static_cast<TRACEHANDLE>(etwTraceHandle_));
        etwTraceHandle_ = 0;
    }
    if (etwSessionHandle_ != 0) {
        const size_t nameBytes = (wcslen(kEtwSessionName) + 1) * sizeof(wchar_t);
        const size_t propSize = sizeof(EVENT_TRACE_PROPERTIES) + nameBytes;
        std::vector<BYTE> propBuf(propSize, 0);
        auto* props = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(propBuf.data());
        props->Wnode.BufferSize = static_cast<ULONG>(propSize);
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        ControlTraceW(static_cast<TRACEHANDLE>(etwSessionHandle_), kEtwSessionName, props, EVENT_TRACE_CONTROL_STOP);
        etwSessionHandle_ = 0;
    }
    if (etwThread_.joinable()) {
        etwThread_.join();
    }
    etwActive_.store(false);
    sEtwInstance_ = nullptr;
}

void ProxyNetMonitor::DispatchEtwEvent(void* eventRecord) {
    if (sEtwInstance_) {
        sEtwInstance_->HandleEtwEvent(eventRecord);
    }
}

static VOID WINAPI EtwRecordTrampoline(PEVENT_RECORD eventRecord) {
    ProxyNetMonitor::DispatchEtwEvent(eventRecord);
}

void ProxyNetMonitor::HandleEtwEvent(void* rawRecord) {
    auto* rec = static_cast<EVENT_RECORD*>(rawRecord);
    if (!rec) return;

    const USHORT id = rec->EventHeader.EventDescriptor.Id;
    // Standard Microsoft-Windows-Kernel-Network Event IDs:
    // 10=TCPv4 Send, 11=TCPv4 Recv, 26=TCPv6 Send, 27=TCPv6 Recv
    // 42=UDPv4 Send, 43=UDPv4 Recv, 58=UDPv6 Send, 59=UDPv6 Recv
    const bool isSend = (id == 10 || id == 26 || id == 42 || id == 58);
    const bool isRecv = (id == 11 || id == 27 || id == 43 || id == 59);
    if (!isSend && !isRecv) return;

    // Quick PID filter before touching TDH
    uint32_t pid = rec->EventHeader.ProcessId;
    bool matched = false;
    {
        std::lock_guard<std::mutex> lk(pidMutex_);
        if (trackedPids_.count(pid) > 0) matched = true;
    }

    // Some kernel network events deliver PID in payload property "PID" rather than EventHeader.ProcessId
    if (!matched) {
        PROPERTY_DATA_DESCRIPTOR pidDesc = {};
        pidDesc.PropertyName = reinterpret_cast<ULONGLONG>(L"PID");
        pidDesc.ArrayIndex = ULONG_MAX;
        uint32_t propPid = 0;
        if (TdhGetProperty(rec, 0, nullptr, 1, &pidDesc, sizeof(propPid), reinterpret_cast<PBYTE>(&propPid)) == ERROR_SUCCESS) {
            std::lock_guard<std::mutex> lk(pidMutex_);
            if (trackedPids_.count(propPid) > 0) matched = true;
        }
    }
    if (!matched) return;

    // Exclude local loopback (127.0.0.1 / ::1) so proxy forwarding between browser <-> mihomo is not double-counted
    const bool isIpv6 = (id == 26 || id == 27 || id == 58 || id == 59);
    PROPERTY_DATA_DESCRIPTOR addrDesc = {};
    addrDesc.PropertyName = reinterpret_cast<ULONGLONG>(L"daddr");
    addrDesc.ArrayIndex = ULONG_MAX;
    if (!isIpv6) {
        uint32_t daddr = 0;
        if (TdhGetProperty(rec, 0, nullptr, 1, &addrDesc, sizeof(daddr), reinterpret_cast<PBYTE>(&daddr)) == ERROR_SUCCESS) {
            if (IsLoopbackIpv4(daddr)) return;
        }
    } else {
        uint8_t daddr6[16] = {};
        if (TdhGetProperty(rec, 0, nullptr, 1, &addrDesc, sizeof(daddr6), daddr6) == ERROR_SUCCESS) {
            if (IsLoopbackIpv6(daddr6)) return;
        }
    }

    PROPERTY_DATA_DESCRIPTOR sizeDesc = {};
    sizeDesc.PropertyName = reinterpret_cast<ULONGLONG>(L"size");
    sizeDesc.ArrayIndex = ULONG_MAX;
    uint32_t pktSize = 0;
    if (TdhGetProperty(rec, 0, nullptr, 1, &sizeDesc, sizeof(pktSize), reinterpret_cast<PBYTE>(&pktSize)) != ERROR_SUCCESS) {
        return;
    }

    if (isRecv) {
        etwRxAccum_.fetch_add(pktSize, std::memory_order_relaxed);
    } else {
        etwTxAccum_.fetch_add(pktSize, std::memory_order_relaxed);
    }
}

void ProxyNetMonitor::EtwWorkerLoop() {
    EVENT_TRACE_LOGFILEW log = {};
    log.LoggerName = const_cast<LPWSTR>(kEtwSessionName);
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    log.EventRecordCallback = EtwRecordTrampoline;

    TRACEHANDLE hTrace = OpenTraceW(&log);
    if (hTrace == INVALID_PROCESSTRACE_HANDLE) {
        return;
    }
    etwTraceHandle_ = static_cast<uint64_t>(hTrace);
    etwActive_.store(true);

    ProcessTrace(&hTrace, 1, nullptr, nullptr);
    etwActive_.store(false);
}

// ============================================================
// Sampling (called every ~1 second on UI/metrics tick)
// ============================================================

ProxySample ProxyNetMonitor::Sample() {
    ProxySample out;
    out.isElevated = isElevated_;

    const uint64_t nowMs = GetTickCount64();
    double dtSec = (lastSampleTickMs_ > 0 && nowMs > lastSampleTickMs_)
                       ? static_cast<double>(nowMs - lastSampleTickMs_) / 1000.0
                       : 1.0;
    if (dtSec < 0.1) dtSec = 1.0;
    lastSampleTickMs_ = nowMs;

    // Always keep PIDs fresh (handles proxy client restarts automatically)
    RefreshTrackedPids();

    std::set<uint32_t> pids;
    {
        std::lock_guard<std::mutex> lk(pidMutex_);
        pids = trackedPids_;
        out.processName = detectedProcessName_;
    }

    // 1) Clash / Mihomo API stream (exact Rx/Tx, works without admin)
    if (clashConnected_.load() && (nowMs - clashLastTickMs_.load() < 5000)) {
        out.mode = ProxyEngineMode::ClashApi;
        out.hasSplitUpDown = true;
        out.rxBytesPerSec = static_cast<double>(clashRx_.load());
        out.txBytesPerSec = static_cast<double>(clashTx_.load());
        if (out.processName.empty()) out.processName = L"Clash API";
        return out;
    }

    if (pids.empty()) {
        prevOtherBytes_.clear();
        out.mode = ProxyEngineMode::NotFound;
        return out;
    }

    // 2) Elevated ETW kernel network session (exact Rx/Tx excluding loopback)
    if (etwActive_.load()) {
        uint64_t curRx = etwRxAccum_.load(std::memory_order_relaxed);
        uint64_t curTx = etwTxAccum_.load(std::memory_order_relaxed);
        uint64_t dRx = (curRx >= etwPrevRx_) ? (curRx - etwPrevRx_) : 0;
        uint64_t dTx = (curTx >= etwPrevTx_) ? (curTx - etwPrevTx_) : 0;
        etwPrevRx_ = curRx;
        etwPrevTx_ = curTx;

        out.mode = ProxyEngineMode::EtwKernel;
        out.hasSplitUpDown = true;
        out.rxBytesPerSec = static_cast<double>(dRx) / dtSec;
        out.txBytesPerSec = static_cast<double>(dTx) / dtSec;
        return out;
    }

    // 3) Zero-privilege GetProcessIoCounters(OtherTransferCount)
    // On Windows AFD/Winsock (Go/mihomo/v2ray/sing-box), socket traffic is accounted in OtherTransferCount
    // cleanly separated from disk Read/Write logs and calibrated ~1:1 with forwarded throughput.
    double totalBytesDelta = 0.0;
    std::unordered_map<uint32_t, uint64_t> nextMap;

    for (uint32_t pid : pids) {
        HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!hProc) continue;
        IO_COUNTERS ioc = {};
        if (GetProcessIoCounters(hProc, &ioc)) {
            uint64_t cur = ioc.OtherTransferCount;
            auto it = prevOtherBytes_.find(pid);
            if (it != prevOtherBytes_.end() && cur >= it->second) {
                totalBytesDelta += static_cast<double>(cur - it->second);
            }
            nextMap[pid] = cur;
        }
        CloseHandle(hProc);
    }
    prevOtherBytes_ = std::move(nextMap);

    out.mode = ProxyEngineMode::ProcessIo;
    out.hasSplitUpDown = false;
    out.rxBytesPerSec = totalBytesDelta / dtSec;
    out.txBytesPerSec = 0.0;
    return out;
}
