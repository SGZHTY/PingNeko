#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

struct LatencySnapshot {
    int directMs = -1;     // -1 = timeout/unreachable, -2 = disabled
    int proxyMs = -1;      // -1 = timeout/unreachable, -2 = proxy off
    bool systemProxyEnabled = false;
    std::wstring systemProxyServer;
};

struct SpeedTestReport {
    int directPingMs = -1;
    double directBytesPerSec = 0.0;
    int proxyPingMs = -1;
    double proxyBytesPerSec = 0.0;
    bool proxyEnabled = false;
    std::wstring proxyServer;
    std::wstring verdict;
};

class LatencyProber {
public:
    LatencyProber();
    ~LatencyProber();

    LatencyProber(const LatencyProber&) = delete;
    LatencyProber& operator=(const LatencyProber&) = delete;

    void Configure(const std::wstring& directHost, int directPort,
                   const std::wstring& proxyUrl, int intervalSec, bool enabled);
    void Start();
    void Stop();

    LatencySnapshot GetSnapshot() const;

    // Runs a quick ~8s sequential direct vs proxy speed comparison on a background thread.
    bool StartQuickSpeedTest(std::function<void(const SpeedTestReport&)> onComplete);
    bool IsSpeedTestRunning() const { return speedTestRunning_.load(); }

    static bool ReadSystemProxy(bool& enabled, std::wstring& server);

private:
    void WorkerLoop();
    static int ProbeTcpDirectMs(const std::wstring& host, int port, int timeoutMs);
    static int ProbeHttpViaProxyMs(const std::wstring& url, const std::wstring& proxyServer, int timeoutMs);
    static double MeasureDownloadBytesPerSec(const std::wstring& url, bool useProxy,
                                             const std::wstring& proxyServer, int maxDurationMs);

    mutable std::mutex cfgMutex_;
    std::wstring directHost_ = L"223.5.5.5";
    int directPort_ = 443;
    std::wstring proxyUrl_ = L"http://www.gstatic.com/generate_204";
    int intervalSec_ = 4;
    bool enabled_ = true;

    mutable std::mutex snapMutex_;
    LatencySnapshot snapshot_;

    std::atomic<bool> running_{false};
    std::atomic<bool> speedTestRunning_{false};
    std::thread worker_;
    std::thread speedThread_;
};
