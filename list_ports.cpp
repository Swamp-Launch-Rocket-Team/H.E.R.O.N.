// list_ports.cpp: prints what list_serial_ports() finds, to check ports.cpp on its own.
//   g++ -Wall -Wextra -std=c++17 -I include list_ports.cpp ports.cpp -o list_ports.exe -lsetupapi
//   list_ports.exe
#include <cstdio>
#include "ports.h"

int main(){
    auto ports = list_serial_ports();
    if(ports.empty()) std::printf("no COM ports found\n");
    for(const auto& p : ports)
        std::printf("%-6s %-40s %s\n", p.name.c_str(), p.description.c_str(),
                    p.heron_board ? "<- H.E.R.O.N board" : p.bootloader ? "(bootloader, for flashing)" : "");
    return 0;
}
