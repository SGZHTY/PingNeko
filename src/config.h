#pragma once

#include <string>
#include <vector>

enum class DisplayMode {
    Taskbar = 0,
    Floating = 1
};

enum class TaskbarAnchor {
    Auto = 0,
    Left = 1,
    Right = 2
};

struct AppConfig {
    DisplayMode mode = DisplayMode::Taskbar;
    TaskbarAnchor taskbarAnchor = TaskbarAnchor::Auto;
    int floatX = -1;            // -1 means auto-place near bottom-right
    int floatY = -1;
    int taskbarOffsetX = -1;    // -1 = auto smart offset; >=0 = DIPs from anchor edge
    bool lockPosition = false;
    bool showLatency = true;
    bool showNeko = true;
    bool floatTopMost = true;
    bool hideOnFullscreen = true;
    int opacityPercent = 88;    // Floating card opacity (50..100)
    int probeIntervalSec = 4;

    // Physical NIC selection: empty or "AUTO" = sum all active physical NICs
    std::wstring selectedNic = L"AUTO";

    // Proxy telemetry settings
    // Optional Clash / Mihomo external-controller, e.g. "http://127.0.0.1:9090"
    std::wstring clashApiUrl;
    std::wstring clashApiSecret;
    // Comma-separated lowercase process name prefixes (without .exe)
    std::wstring proxyProcesses =
        L"mihomo,clash,sing-box,v2ray,xray,hysteria,tuic,naive,ss-local,trojan,flclash,verge-mihomo";

    // Probe endpoints
    std::wstring directProbeHost = L"223.5.5.5";
    int directProbePort = 443;
    std::wstring proxyProbeUrl = L"http://www.gstatic.com/generate_204";
};

class ConfigManager {
public:
    static std::wstring GetExeDirectory();
    static std::wstring GetConfigPath();
    static AppConfig Load();
    static void Save(const AppConfig& cfg);

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enable);
    static std::vector<std::wstring> ParseProcessPatterns(const std::wstring& csv);
};
