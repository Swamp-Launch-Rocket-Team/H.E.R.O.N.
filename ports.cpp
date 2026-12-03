// ports.cpp: finds COM ports with SetupAPI, the same list Device Manager shows under
// "Ports (COM & LPT)". Kept apart from display.cpp because of windows.h (see ports.h).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include "ports.h"

// The "Ports (COM & LPT)" device class, {4D36E978-E325-11CE-BFC1-08002BE10318}.
// Written out so we don't need devguid.h + initguid.h just for this one GUID.
static const GUID PORTS_CLASS =
    {0x4D36E978, 0xE325, 0x11CE, {0xBF, 0xC1, 0x08, 0x00, 0x2B, 0xE1, 0x03, 0x18}};

// "COM12" -> 12, anything else -> large, so sorting puts real COM ports first.
static int port_number(const std::string& name){
    if(name.size() > 3 && name.compare(0, 3, "COM") == 0) return std::atoi(name.c_str() + 3);
    return 1 << 30;
}

std::vector<SerialPort> list_serial_ports(){
    std::vector<SerialPort> ports;
    // DIGCF_PRESENT: only devices plugged in now, not every board ever connected.
    HDEVINFO set = SetupDiGetClassDevsA(&PORTS_CLASS, nullptr, nullptr, DIGCF_PRESENT);
    if(set == INVALID_HANDLE_VALUE) return ports;

    SP_DEVINFO_DATA dev{};
    dev.cbSize = sizeof dev;
    for(DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &dev); ++i){
        // The COM name lives in the device's registry key as "PortName".
        HKEY key = SetupDiOpenDevRegKey(set, &dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if(key == INVALID_HANDLE_VALUE) continue;
        char name[64] = {};
        DWORD size = sizeof name - 1, type = 0;    // -1: room for a '\0' the registry may not store
        LONG r = RegQueryValueExA(key, "PortName", nullptr, &type, (BYTE*)name, &size);
        RegCloseKey(key);
        if(r != ERROR_SUCCESS || type != REG_SZ) continue;
        SerialPort p;
        p.name = name;
        if(p.name.compare(0, 3, "COM") != 0) continue;     // skip LPT printer ports

        char friendly[256] = {};
        if(SetupDiGetDeviceRegistryPropertyA(set, &dev, SPDRP_FRIENDLYNAME, nullptr,
                                             (BYTE*)friendly, sizeof friendly - 1, nullptr))
            p.description = friendly;
        else p.description = p.name;

        // Hardware IDs look like "USB\VID_239A&PID_8113&REV_0100" (several strings back to back;
        // the first has the VID and PID). Upper-case it so the match doesn't depend on case.
        char hwid[512] = {};
        if(SetupDiGetDeviceRegistryPropertyA(set, &dev, SPDRP_HARDWAREID, nullptr,
                                             (BYTE*)hwid, sizeof hwid - 2, nullptr)){
            std::string id = hwid;
            std::transform(id.begin(), id.end(), id.begin(),
                           [](unsigned char c){ return (char)std::toupper(c); });
            p.heron_board = id.find("VID_239A&PID_8113") != std::string::npos;
            p.bootloader  = id.find("VID_303A&PID_1001") != std::string::npos;
        }
        ports.push_back(p);
    }
    SetupDiDestroyDeviceInfoList(set);

    std::sort(ports.begin(), ports.end(), [](const SerialPort& a, const SerialPort& b){
        return port_number(a.name) < port_number(b.name);
    });
    return ports;
}
