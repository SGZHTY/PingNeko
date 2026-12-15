#pragma once

#include <string>
#include <vector>

struct NicSample {
    double rxBytesPerSec = 0.0;
    double txBytesPerSec = 0.0;
    std::wstring activeNicName;
    std::vector<std::wstring> availableNics;
};

class PhysicalNetMonitor {
public:
    PhysicalNetMonitor();
    ~PhysicalNetMonitor();

    PhysicalNetMonitor(const PhysicalNetMonitor&) = delete;
    PhysicalNetMonitor& operator=(const PhysicalNetMonitor&) = delete;

    bool Initialize();
    void Shutdown();
    NicSample Sample(const std::wstring& selectedNic);

private:
    static bool IsVirtualOrExcludedNic(const std::wstring& name);

    void* query_ = nullptr;
    void* rxCounter_ = nullptr;
    void* txCounter_ = nullptr;
    bool primed_ = false;
    int tickCount_ = 0;
};
