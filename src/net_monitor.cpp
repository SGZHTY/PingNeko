#include "net_monitor.h"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <cwctype>
#include <map>
#include <set>
#include <vector>

PhysicalNetMonitor::PhysicalNetMonitor() = default;

PhysicalNetMonitor::~PhysicalNetMonitor() {
    Shutdown();
}

bool PhysicalNetMonitor::Initialize() {
    Shutdown();
    PDH_HQUERY q = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &q) != ERROR_SUCCESS) {
        return false;
    }

    PDH_HCOUNTER rx = nullptr;
    PDH_HCOUNTER tx = nullptr;
    PDH_STATUS s1 = PdhAddEnglishCounterW(q, L"\\Network Interface(*)\\Bytes Received/sec", 0, &rx);
    PDH_STATUS s2 = PdhAddEnglishCounterW(q, L"\\Network Interface(*)\\Bytes Sent/sec", 0, &tx);

    if (s1 != ERROR_SUCCESS || s2 != ERROR_SUCCESS) {
        PdhCloseQuery(q);
        return false;
    }

    query_ = q;
    rxCounter_ = rx;
    txCounter_ = tx;
    primed_ = false;
    tickCount_ = 0;

    // Prime the first baseline sample
    if (PdhCollectQueryData(q) == ERROR_SUCCESS) {
        primed_ = true;
    }
    return true;
}

void PhysicalNetMonitor::Shutdown() {
    if (query_) {
        PdhCloseQuery(static_cast<PDH_HQUERY>(query_));
        query_ = nullptr;
        rxCounter_ = nullptr;
        txCounter_ = nullptr;
        primed_ = false;
    }
}

bool PhysicalNetMonitor::IsVirtualOrExcludedNic(const std::wstring& name) {
    std::wstring low = name;
    std::transform(low.begin(), low.end(), low.begin(), ::towlower);

    static const wchar_t* kExcluded[] = {
        L"loopback", L"isatap", L"teredo", L"6to4",
        L"wintun", L"clash", L"mihomo", L"sing-box", L"singbox",
        L"wireguard", L"tailscale", L"zerotier", L"tap-windows",
        L"openvpn", L"vmware", L"virtualbox", L"hyper-v", L"vethernet",
        L"npcap", L"meta", L"nekobox", L"hiddify", L"vpn"
    };
    for (const wchar_t* kw : kExcluded) {
        if (low.find(kw) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

namespace {

std::map<std::wstring, double> ReadCounterArray(PDH_HCOUNTER counter) {
    std::map<std::wstring, double> result;
    if (!counter) return result;

    DWORD bufSize = 0;
    DWORD itemCount = 0;
    PDH_STATUS st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, nullptr);
    if (st != static_cast<PDH_STATUS>(PDH_MORE_DATA) || bufSize == 0) {
        return result;
    }

    std::vector<BYTE> buf(bufSize);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
    st = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &bufSize, &itemCount, items);
    if (st != ERROR_SUCCESS) {
        return result;
    }

    for (DWORD i = 0; i < itemCount; ++i) {
        if (!items[i].szName) continue;
        if (items[i].FmtValue.CStatus == ERROR_SUCCESS ||
            items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA) {
            double v = items[i].FmtValue.doubleValue;
            if (v >= 0.0) {
                result[items[i].szName] = v;
            }
        }
    }
    return result;
}

} // namespace

NicSample PhysicalNetMonitor::Sample(const std::wstring& selectedNic) {
    NicSample out;

    // Periodically re-open PDH query every 30 samples so newly plugged hot-swap NICs
    // (like plugging/unplugging iPhone USB tethering) are seamlessly picked up.
    ++tickCount_;
    if (!query_ || (tickCount_ % 30 == 0)) {
        if (query_) {
            // Re-enumerate only if query is invalid or periodically refresh cleanly
            PDH_HQUERY newQ = nullptr;
            PDH_HCOUNTER newRx = nullptr;
            PDH_HCOUNTER newTx = nullptr;
            if (PdhOpenQueryW(nullptr, 0, &newQ) == ERROR_SUCCESS &&
                PdhAddEnglishCounterW(newQ, L"\\Network Interface(*)\\Bytes Received/sec", 0, &newRx) == ERROR_SUCCESS &&
                PdhAddEnglishCounterW(newQ, L"\\Network Interface(*)\\Bytes Sent/sec", 0, &newTx) == ERROR_SUCCESS) {
                // Collect once from old query first so this tick has zero hiccup, then swap
                if (PdhCollectQueryData(static_cast<PDH_HQUERY>(query_)) == ERROR_SUCCESS) {
                    auto rxMap = ReadCounterArray(static_cast<PDH_HCOUNTER>(rxCounter_));
                    auto txMap = ReadCounterArray(static_cast<PDH_HCOUNTER>(txCounter_));
                    PdhCloseQuery(static_cast<PDH_HQUERY>(query_));
                    query_ = newQ;
                    rxCounter_ = newRx;
                    txCounter_ = newTx;
                    PdhCollectQueryData(newQ); // prime new query for next second

                    std::set<std::wstring> allNames;
                    for (const auto& kv : rxMap) allNames.insert(kv.first);
                    for (const auto& kv : txMap) allNames.insert(kv.first);

                    const bool autoMode = (selectedNic.empty() || selectedNic == L"AUTO");
                    double maxTraffic = -1.0;
                    for (const auto& name : allNames) {
                        if (!IsVirtualOrExcludedNic(name)) {
                            out.availableNics.push_back(name);
                        }
                        if (autoMode) {
                            if (IsVirtualOrExcludedNic(name)) continue;
                            double r = rxMap.count(name) ? rxMap[name] : 0.0;
                            double t = txMap.count(name) ? txMap[name] : 0.0;
                            out.rxBytesPerSec += r;
                            out.txBytesPerSec += t;
                            if (r + t > maxTraffic) {
                                maxTraffic = r + t;
                                out.activeNicName = name;
                            }
                        } else if (name == selectedNic) {
                            out.rxBytesPerSec = rxMap.count(name) ? rxMap[name] : 0.0;
                            out.txBytesPerSec = txMap.count(name) ? txMap[name] : 0.0;
                            out.activeNicName = name;
                        }
                    }
                    return out;
                }
                PdhCloseQuery(newQ);
            } else if (newQ) {
                PdhCloseQuery(newQ);
            }
        } else if (!Initialize()) {
            return out;
        }
    }

    if (PdhCollectQueryData(static_cast<PDH_HQUERY>(query_)) != ERROR_SUCCESS) {
        return out;
    }
    if (!primed_) {
        primed_ = true;
        return out;
    }

    auto rxMap = ReadCounterArray(static_cast<PDH_HCOUNTER>(rxCounter_));
    auto txMap = ReadCounterArray(static_cast<PDH_HCOUNTER>(txCounter_));

    std::set<std::wstring> allNames;
    for (const auto& kv : rxMap) allNames.insert(kv.first);
    for (const auto& kv : txMap) allNames.insert(kv.first);

    const bool autoMode = (selectedNic.empty() || selectedNic == L"AUTO");
    double maxTraffic = -1.0;
    for (const auto& name : allNames) {
        if (!IsVirtualOrExcludedNic(name)) {
            out.availableNics.push_back(name);
        }
        if (autoMode) {
            if (IsVirtualOrExcludedNic(name)) continue;
            double r = rxMap.count(name) ? rxMap[name] : 0.0;
            double t = txMap.count(name) ? txMap[name] : 0.0;
            out.rxBytesPerSec += r;
            out.txBytesPerSec += t;
            if (r + t > maxTraffic) {
                maxTraffic = r + t;
                out.activeNicName = name;
            }
        } else if (name == selectedNic) {
            out.rxBytesPerSec = rxMap.count(name) ? rxMap[name] : 0.0;
            out.txBytesPerSec = txMap.count(name) ? txMap[name] : 0.0;
            out.activeNicName = name;
        }
    }

    return out;
}
