@echo off
rem build_display.bat: builds display.exe in one step.
rem   build_display.bat         - compile ImGui/ImPlot once into obj\, then build display.exe
rem   build_display.bat clean   - recompile ImGui/ImPlot too (after updating either library)
cd /d "%~dp0"
setlocal enabledelayedexpansion

if /i "%1"=="clean" if exist obj rmdir /s /q obj

if not exist obj\rlImGui.o (
  echo Compiling ImGui and ImPlot into obj\ ^(first run only, slow^)
  if not exist obj mkdir obj
  for %%f in (third_party\imgui-master\*.cpp ^
              third_party\rlImGui\rlImGui.cpp ^
              third_party\implot\*.cpp) do (
    echo   %%~nxf
    g++ -c -g -std=c++17 -I third_party\imgui-master -I third_party\implot "%%f" -o "obj\%%~nf.o" || exit /b 1
  )
)

echo Building display.exe
rem App icon and version details, linked in with the other objects in obj\
windres -I resources resources\heron.rc -O coff -o obj\heron_res.o || exit /b 1
set OBJS=
for %%o in (obj\*.o) do set OBJS=!OBJS! %%o
g++ -g -Wall -Wextra -std=c++17 -I include -I third_party\imgui-master ^
  -I third_party\rlImGui -I third_party\implot -I third_party\stb ^
  display.cpp map_download.cpp receiver.cpp ports.cpp !OBJS! -o display.exe ^
  -lraylib -lopengl32 -lgdi32 -lwinmm -lurlmon -lsetupapi || exit /b 1
  echo Done: display.exe