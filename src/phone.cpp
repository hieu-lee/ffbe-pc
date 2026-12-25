#include "phone.h"

#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>

#include <vector>

static DEVMODEW current_mode(const wchar_t* screen) {
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    EnumDisplaySettingsW(screen, ENUM_CURRENT_SETTINGS, &mode);
    return mode;
}

std::wstring find_phone_screen(const std::wstring& monitor) {
    DISPLAY_DEVICEW screen{}, shown{};
    screen.cb = shown.cb = sizeof screen;
    std::wstring found;
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &screen, 0); i++) {
        if (!(screen.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        if (screen.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) found = screen.DeviceName;
        if (monitor == screen.DeviceName) return monitor;
        if (!monitor.empty() && EnumDisplayDevicesW(screen.DeviceName, 0, &shown, 0) && std::wstring(shown.DeviceID).find(monitor) != std::wstring::npos) return screen.DeviceName;
    }
    return found;
}

SDL_Rect place_of_screen(const std::wstring& screen) {
    DEVMODEW now = current_mode(screen.c_str());
    return {(int)now.dmPosition.x, (int)now.dmPosition.y, (int)now.dmPelsWidth, (int)now.dmPelsHeight};
}

SDL_Rect use_phone_mode(const std::wstring& screen) {
    DEVMODEW now = current_mode(screen.c_str()), mode{};
    mode.dmSize = sizeof mode;
    for (DWORD i = 0; EnumDisplaySettingsW(screen.c_str(), i, &mode); i++) {
        if (mode.dmPelsWidth != 1280 || mode.dmPelsHeight != 720 || mode.dmBitsPerPel != 32 || mode.dmDisplayFrequency != 60) continue;
        // For as long as this program runs: Windows takes it back even after a crash.
        if (now.dmPelsWidth > 1280) ChangeDisplaySettingsExW(screen.c_str(), &mode, nullptr, CDS_FULLSCREEN, nullptr);
        break;
    }
    return place_of_screen(screen);
}

void use_own_mode(const std::wstring& screen) { ChangeDisplaySettingsExW(screen.c_str(), nullptr, nullptr, 0, nullptr); }

template <class Table> static bool port_is_open(ULONG family, u_short port) {
    static std::vector<ULONG> room(4096);
    DWORD size, error;
    while ((error = GetExtendedUdpTable(room.data(), &(size = (DWORD)room.size() * 4), FALSE, family, UDP_TABLE_OWNER_PID, 0)) == ERROR_INSUFFICIENT_BUFFER) room.resize(size / 4 + 1024);
    if (error) return false;
    auto* table = (Table*)room.data();
    for (DWORD i = 0; i < table->dwNumEntries; i++)
        if (ntohs((u_short)table->table[i].dwLocalPort) == port) return true;
    return false;
}

// Sunshine has the port of its pictures open only then.
bool phone_connected() { return port_is_open<MIB_UDPTABLE_OWNER_PID>(AF_INET, 47998) || port_is_open<MIB_UDP6TABLE_OWNER_PID>(AF_INET6, 47998); }
