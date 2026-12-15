#include "config.h"

#include <windows.h>
#include <algorithm>
#include <cwctype>
#include <sstream>

namespace {

constexpr wchar_t kAppSection[] = L"PingNeko";
constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"PingNeko";

std::wstring ReadIniString(const std::wstring& path, const wchar_t* key, const std::wstring& defVal) {
    wchar_t buf[1024] = {};
    GetPrivateProfileStringW(kAppSection, key, defVal.c_str(), buf, static_cast<DWORD>(std::size(buf)), path.c_str());
    return std::wstring(buf);
}

int ReadIniInt(const std::wstring& path, const wchar_t* key, int defVal) {
    return static_cast<int>(GetPrivateProfileIntW(kAppSection, key, defVal, path.c_str()));
}

void WriteIniString(const std::wstring& path, const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(kAppSection, key, val.c_str(), path.c_str());
}

void WriteIniInt(const std::wstring& path, const wchar_t* key, int val) {
    WritePrivateProfileStringW(kAppSection, key, std::to_wstring(val).c_str(), path.c_str());
}

} // namespace

std::wstring ConfigManager::GetExeDirectory() {
    wchar_t path[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0) return L".";
    std::wstring full(path, len);
    size_t pos = full.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : full.substr(0, pos);
}

std::wstring ConfigManager::GetConfigPath() {
    return GetExeDirectory() + L"\\config.ini";
}

AppConfig ConfigManager::Load() {
    AppConfig cfg;
    const std::wstring path = GetConfigPath();

    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) {
        Save(cfg);
        return cfg;
    }

    std::wstring modeStr = ReadIniString(path, L"mode", L"taskbar");
    std::transform(modeStr.begin(), modeStr.end(), modeStr.begin(), ::towlower);
    cfg.mode = (modeStr == L"floating") ? DisplayMode::Floating : DisplayMode::Taskbar;

    std::wstring anchorStr = ReadIniString(path, L"taskbar_anchor", L"auto");
    std::transform(anchorStr.begin(), anchorStr.end(), anchorStr.begin(), ::towlower);
    if (anchorStr == L"left") cfg.taskbarAnchor = TaskbarAnchor::Left;
    else if (anchorStr == L"right") cfg.taskbarAnchor = TaskbarAnchor::Right;
    else cfg.taskbarAnchor = TaskbarAnchor::Auto;

    cfg.floatX = ReadIniInt(path, L"float_x", -1);
    cfg.floatY = ReadIniInt(path, L"float_y", -1);
    cfg.taskbarOffsetX = ReadIniInt(path, L"taskbar_offset_x", -1);
    cfg.lockPosition = ReadIniInt(path, L"lock_position", 0) != 0;
    cfg.showLatency = ReadIniInt(path, L"show_latency", 1) != 0;
    cfg.showNeko = ReadIniInt(path, L"show_neko", 1) != 0;
    cfg.floatTopMost = ReadIniInt(path, L"float_topmost", 1) != 0;
    cfg.hideOnFullscreen = ReadIniInt(path, L"hide_on_fullscreen", 1) != 0;
    cfg.opacityPercent = std::clamp(ReadIniInt(path, L"opacity_percent", 88), 50, 100);
    cfg.probeIntervalSec = std::clamp(ReadIniInt(path, L"probe_interval_sec", 4), 2, 60);

    cfg.selectedNic = ReadIniString(path, L"selected_nic", L"AUTO");
    if (cfg.selectedNic.empty()) cfg.selectedNic = L"AUTO";

    cfg.clashApiUrl = ReadIniString(path, L"clash_api_url", L"");
    cfg.clashApiSecret = ReadIniString(path, L"clash_api_secret", L"");
    cfg.proxyProcesses = ReadIniString(path, L"proxy_processes", cfg.proxyProcesses);

    cfg.directProbeHost = ReadIniString(path, L"direct_probe_host", L"223.5.5.5");
    cfg.directProbePort = std::clamp(ReadIniInt(path, L"direct_probe_port", 443), 1, 65535);
    cfg.proxyProbeUrl = ReadIniString(path, L"proxy_probe_url", L"http://www.gstatic.com/generate_204");

    return cfg;
}

void ConfigManager::Save(const AppConfig& cfg) {
    const std::wstring path = GetConfigPath();
    WriteIniString(path, L"mode", cfg.mode == DisplayMode::Floating ? L"floating" : L"taskbar");
    const wchar_t* anchorVal = L"auto";
    if (cfg.taskbarAnchor == TaskbarAnchor::Left) anchorVal = L"left";
    else if (cfg.taskbarAnchor == TaskbarAnchor::Right) anchorVal = L"right";
    WriteIniString(path, L"taskbar_anchor", anchorVal);
    WriteIniInt(path, L"float_x", cfg.floatX);
    WriteIniInt(path, L"float_y", cfg.floatY);
    WriteIniInt(path, L"taskbar_offset_x", cfg.taskbarOffsetX);
    WriteIniInt(path, L"lock_position", cfg.lockPosition ? 1 : 0);
    WriteIniInt(path, L"show_latency", cfg.showLatency ? 1 : 0);
    WriteIniInt(path, L"show_neko", cfg.showNeko ? 1 : 0);
    WriteIniInt(path, L"float_topmost", cfg.floatTopMost ? 1 : 0);
    WriteIniInt(path, L"hide_on_fullscreen", cfg.hideOnFullscreen ? 1 : 0);
    WriteIniInt(path, L"opacity_percent", cfg.opacityPercent);
    WriteIniInt(path, L"probe_interval_sec", cfg.probeIntervalSec);

    WriteIniString(path, L"selected_nic", cfg.selectedNic.empty() ? L"AUTO" : cfg.selectedNic);
    WriteIniString(path, L"clash_api_url", cfg.clashApiUrl);
    WriteIniString(path, L"clash_api_secret", cfg.clashApiSecret);
    WriteIniString(path, L"proxy_processes", cfg.proxyProcesses);
    WriteIniString(path, L"direct_probe_host", cfg.directProbeHost);
    WriteIniInt(path, L"direct_probe_port", cfg.directProbePort);
    WriteIniString(path, L"proxy_probe_url", cfg.proxyProbeUrl);
}

bool ConfigManager::IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    LONG res = RegQueryValueExW(hKey, kRunValueName, nullptr, &type, nullptr, &size);
    RegCloseKey(hKey);
    return (res == ERROR_SUCCESS && type == REG_SZ && size > 0);
}

bool ConfigManager::SetAutoStartEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = false;
    if (enable) {
        wchar_t exePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0) {
            std::wstring quoted = L"\"" + std::wstring(exePath, len) + L"\"";
            ok = (RegSetValueExW(
                      hKey, kRunValueName, 0, REG_SZ,
                      reinterpret_cast<const BYTE*>(quoted.c_str()),
                      static_cast<DWORD>((quoted.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS);
        }
    } else {
        LONG r = RegDeleteValueW(hKey, kRunValueName);
        ok = (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hKey);
    return ok;
}

std::vector<std::wstring> ConfigManager::ParseProcessPatterns(const std::wstring& csv) {
    std::vector<std::wstring> out;
    std::wstringstream ss(csv);
    std::wstring item;
    while (std::getline(ss, item, L',')) {
        size_t first = item.find_first_not_of(L" \t\r\n");
        if (first == std::wstring::npos) continue;
        size_t last = item.find_last_not_of(L" \t\r\n");
        std::wstring trimmed = item.substr(first, last - first + 1);
        std::transform(trimmed.begin(), trimmed.end(), trimmed.begin(), ::towlower);
        if (!trimmed.empty()) out.push_back(trimmed);
    }
    return out;
}
