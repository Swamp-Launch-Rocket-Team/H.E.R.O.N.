@echo off
rem build_release.bat: builds a standalone H.E.R.O.N folder that runs on any Windows PC,
rem with no MSYS2 or DLLs needed. Output: dist\HERON\ and dist\HERON.zip
rem   build_release.bat         - build (ImGui/ImPlot compiled once into obj_release\)
rem   build_release.bat clean   - recompile ImGui/ImPlot too
rem Day-to-day development still uses run.bat / build_display.bat (debug, with console).
cd /d "%~dp0"
setlocal enabledelayedexpansion
where g++ >nul 2>nul || (echo g++ not found. Add C:\msys64\ucrt64\bin to PATH & exit /b 1)

if /i "%1"=="clean" if exist obj_release rmdir /s /q obj_release
rem obj_release from before raylib was built from source: rebuild it all (rlImGui must see the same raylib.h)
if exist obj_release\rlImGui.o if not exist obj_release\raylib\rcore.o rmdir /s /q obj_release

rem -O2: optimised. -s: no debug symbols (display.exe is ~29 MB with -g).
rem -static*: put libstdc++, libgcc, winpthread and raylib inside the exe.
set OPT=-O2 -std=c++17
set STATIC=-s -static -static-libgcc -static-libstdc++
rem raylib 6.2 from source (third_party\raylib\src), with its own GLFW inside (rglfw.c).
rem MSYS2's libraylib.a expects GLFW from a DLL, so it can't make a standalone exe.
set RL=third_party\raylib\src
set RLFLAGS=-O2 -std=c99 -D_GNU_SOURCE -DPLATFORM_DESKTOP_GLFW -DGRAPHICS_API_OPENGL_33 -DUNICODE ^
  -Wno-missing-braces -fno-strict-aliasing -I %RL% -I %RL%\external\glfw\include

if not exist obj_release\raylib\rcore.o (
  echo Compiling raylib 6.2 into obj_release\raylib\ ^(first run only^)
  if not exist obj_release\raylib mkdir obj_release\raylib
  for %%m in (rcore rshapes rtextures rtext rmodels raudio) do (
    echo   %%m.c
    gcc -c %RLFLAGS% %RL%\%%m.c -o obj_release\raylib\%%m.o || exit /b 1
  )
  echo   rglfw.c
  gcc -c %RLFLAGS% -U_GNU_SOURCE %RL%\rglfw.c -o obj_release\raylib\rglfw.o || exit /b 1
)

if not exist obj_release\rlImGui.o (
  echo Compiling ImGui and ImPlot into obj_release\ ^(first run only, slow^)
  if not exist obj_release mkdir obj_release
  for %%f in (third_party\imgui-master\*.cpp ^
              third_party\rlImGui\rlImGui.cpp ^
              third_party\implot\*.cpp) do (
    echo   %%~nxf
    g++ -c %OPT% -I %RL% -I third_party\imgui-master -I third_party\implot "%%f" -o "obj_release\%%~nf.o" || exit /b 1
  )
)

set OUT=dist\HERON
if exist dist rmdir /s /q dist
mkdir %OUT% || exit /b 1

echo Building HERON.exe
rem App icon and version details, linked in with the other objects in obj_release\
windres -I resources resources\heron.rc -O coff -o obj_release\heron_res.o || exit /b 1
set OBJS=
for %%o in (obj_release\*.o) do set OBJS=!OBJS! %%o
for %%o in (obj_release\raylib\*.o) do set OBJS=!OBJS! %%o
rem -mwindows: no console window behind the dashboard.
g++ %OPT% -Wall -Wextra -mwindows -I %RL% -I include -I third_party\imgui-master ^
  -I third_party\rlImGui -I third_party\implot -I third_party\stb ^
  display.cpp map_download.cpp receiver.cpp ports.cpp !OBJS! -o %OUT%\HERON.exe ^
  %STATIC% -lopengl32 -lgdi32 -lwinmm -lshell32 -lurlmon -lsetupapi || goto :link_failed

echo Building heron-rx.exe and fake_rx.exe
g++ %OPT% -Wall -Wextra -I include gcs.cpp -o %OUT%\heron-rx.exe %STATIC% || exit /b 1
g++ %OPT% -Wall -Wextra -I include fake_rx.cpp -o %OUT%\fake_rx.exe %STATIC% || exit /b 1

echo Copying maps and models
mkdir %OUT%\maps %OUT%\resources\models %OUT%\logs
copy /y maps\test_site.jpg %OUT%\maps\ >nul || exit /b 1
copy /y maps\test_site.txt %OUT%\maps\ >nul || exit /b 1
copy /y resources\models\*.* %OUT%\resources\models\ >nul || exit /b 1

echo.
echo DLLs each exe needs (should be Windows system DLLs only: KERNEL32, USER32, GDI32,
echo OPENGL32, WINMM, SHELL32, urlmon, api-ms-win-crt-*, ...):
for %%e in (%OUT%\HERON.exe %OUT%\heron-rx.exe %OUT%\fake_rx.exe) do (
  echo   %%~nxe
  objdump -p %%e | findstr /c:"DLL Name" | findstr /i "libstdc++ libgcc libwinpthread libraylib glfw" && echo     NOT STANDALONE: the DLLs listed above must not be there
)

powershell -NoProfile -Command "Compress-Archive -Path '%OUT%' -DestinationPath 'dist\HERON.zip' -Force" || exit /b 1
echo.
echo Done: %OUT%\  and  dist\HERON.zip
echo Double-click %OUT%\HERON.exe to run it. Copy the whole HERON folder to use it on another PC.
exit /b 0

:link_failed
echo.
echo Linking HERON.exe failed. Paste the first error lines to Claude.
exit /b 1
