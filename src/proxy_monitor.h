#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

enum class ProxyEngineMode {
    NotFound = 0,
    ProcessIo,  // Zero-privilege GetProcessIoCounters(OtherTransferCount)
    EtwKernel,  // Elevated ETW Microsoft-Windows-Kernel-Network (exact Rx/Tx)
    ClashApi    // Clash/Mihomo /traffic stream (exact Rx/Tx)
};

struct ProxySample {
    ProxyEngineMode mode = ProxyEngineMode::NotFound;
    bool hasSplitUpDown = false;  // true for ClashApi & EtwKernel; false for ProcessIo
    double rxBytesPerSec = 0.0;   // Download (or total throughput when !hasSplitUpDown)
    double txBytesPerSec = 0.0;   // Upload (0 when !hasSplitUpDown)
    std::wstring processName;     // Detected proxy core name, e.g. mihomo-windows-386
    bool isElevated = false;
};

class ProxyNetMonitor {
public:
    ProxyNetMonitor();
    ~ProxyNetMonitor();

    ProxyNetMonitor(const ProxyNetMonitor&) = delete;
    ProxyNetMonitor& operator=(const ProxyNetMonitor&) = delete;

    void Configure(const std::wstring& clashApiUrl,
                   const std::wstring& clashApiSecret,
                   const std::vector<std::wstring>& processPatterns);

    void Start();
    void Stop();

    ProxySample Sample();
    static bool IsProcessElevated();
    static void DispatchEtwEvent(void* eventRecord);

private:
    void RefreshTrackedPids();

    // Clash API worker
    void StartClashWorker();
    void StopClashWorker();
    void ClashWorkerLoop();

    // ETW worker (elevated only)
    void StartEtwWorker();
    void StopEtwWorker();
    void EtwWorkerLoop();
    void HandleEtwEvent(void* eventRecord);

    std::wstring clashApiUrl_;
    std::wstring clashApiSecret_;
    std::vector<std::wstring> processPatterns_;
    bool isElevated_ = false;

    // Shared tracked PIDs for ETW & ProcessIo
    std::mutex pidMutex_;
    std::set<uint32_t> trackedPids_;
    std::wstring detectedProcessName_;

    // ProcessIo state
    std::unordered_map<uint32_t, uint64_t> prevOtherBytes_;
    uint64_t lastSampleTickMs_ = 0;

    // Clash API live state
    std::atomic<bool> running_{false};
    std::atomic<bool> clashConnected_{false};
    std::atomic<uint64_t> clashRx_{0};
    std::atomic<uint64_t> clashTx_{0};
    std::atomic<uint64_t> clashLastTickMs_{0};
    std::thread clashThread_;

    // ETW live state
    std::atomic<bool> etwActive_{false};
    std::atomic<uint64_t> etwRxAccum_{0};
    std::atomic<uint64_t> etwTxAccum_{0};
    uint64_t etwPrevRx_ = 0;
    uint64_t etwPrevTx_ = 0;
    uint64_t etwSessionHandle_ = 0;
    uint64_t etwTraceHandle_ = 0;
    std::thread etwThread_;

    static ProxyNetMonitor* sEtwInstance_;
};
