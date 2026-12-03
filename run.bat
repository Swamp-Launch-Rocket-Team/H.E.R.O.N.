@echo off
rem run.bat: builds everything (debug build, with a console for messages), then starts the dashboard.
rem The dashboard starts the receiver itself: it connects to a plugged-in H.E.R.O.N board on its own,
rem or pick the port / press Demo in the Receiver bar at the top.
cd /d "%~dp0"
where g++ >nul 2>nul ||  (echo g++ not found. Install MSYS2 and add C:\msys64\ucrt64\bin to PATH & exit /b 1)
call build_display.bat || exit /b 1
g++ -Wall -Wextra -std=c++17 -I include gcs.cpp -o gcs.exe || exit /b 1
g++ -Wall -Wextra -std=c++17 -I include fake_rx.cpp -o fake_rx.exe || exit /b 1
if not "%~1"=="" echo Note: run.bat no longer takes demo or a COM port; use the Receiver bar in the dashboard.
start "" display.exe
