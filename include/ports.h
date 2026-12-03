#pragma once
// ports.h: lists the serial (COM) ports Windows knows about, for the Receiver bar's dropdown.
// No windows.h here: display.cpp includes raylib, and the two clash (see map_download.cpp).
// The Windows code is in ports.cpp; link with -lsetupapi.
#include <string>
#include <vector>

struct SerialPort{
    std::string name;          // "COM6": what gcs.exe / heron-rx.exe takes
    std::string description;   // Device Manager's name, e.g. "USB Serial Device (COM6)"
    bool heron_board = false;  // Rasalhague board running its app (USB 239A:8113)
    bool bootloader = false;   // ESP32-S3 in its bootloader (303A:1001): for flashing, not telemetry
};

// Ports present right now, sorted by number (COM3 before COM10). Takes a few ms; don't call
// it every frame. Calling it when the dropdown opens or once a second is fine.
std::vector<SerialPort> list_serial_ports();
