# H.E.R.O.N. (High Elevation Radio Observation Network)

The ground station for Swamp Launch rockets. It receives telemetry from the rocket's radio through the ground board and shows altitude, vertical speed, GPS position, battery and signal strength live on screen, along with a plot of the rocket's path over the ground. Every session is saved to a log file.

<!-- TODO: add a screenshot of the dashboard here -->

Runs on Windows.

**Just want to run it?** If someone has given you a `HERON` folder (or `HERON.zip`, unzipped), double-click `HERON.exe` in it. To make that folder yourself, see [step 5](#5-make-a-standalone-copy-for-another-laptop). Nothing to install. Plug in the ground board and it connects on its own; press **Demo** to try it without hardware. The steps below are for building it from the code.

## 1. One-time setup

You only need to do this once per computer.

1. **Install MSYS2** from [msys2.org](https://www.msys2.org/). Keep the default install folder (`C:\msys64`).
2. **Install the compiler and raylib** (the graphics library the dashboard uses). Open **MSYS2 UCRT64** from the Start menu and run:

   ```
   pacman -S mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-raylib
   ```

   Press Enter to accept the defaults, then `Y` to confirm.
3. **Add the compiler to your PATH** so Windows can find it:
   1. In the Start menu, search for **Edit environment variables for your account** and open it.
   2. Under "User variables", select **Path**, click **Edit**, then **New**, and paste `C:\msys64\ucrt64\bin`.
   3. Click OK on every window, then close and reopen any terminals you have open.

   VS Code's guide walks through the same steps with pictures: [Using GCC with MinGW](https://code.visualstudio.com/docs/cpp/config-mingw).
4. **Get the code**, either way works:
   - With Git: `git clone https://github.com/Swamp-Launch-Rocket-Team/HERON.git`
   - Without Git: on the GitHub page, click **Code → Download ZIP**, then unzip it.

## 2. Open a terminal in the HERON folder

In File Explorer, open the `HERON` folder, click the address bar at the top, type `cmd` and press Enter. A Command Prompt window opens, already in the right folder.

> **Using PowerShell or the VS Code terminal?** Put `.\` in front of the commands below, for example `.\run.bat`.

## 3. Try the demo (no hardware needed)

```
run.bat
```

then press **Demo** in the Receiver bar at the top of the dashboard. This plays a simulated flight, so you can check that everything works before connecting a board.

- **The first run takes a few minutes** while it builds the graphics libraries. It hasn't frozen. Later runs take seconds.
- The dashboard opens (see [What you should see](#what-you-should-see)), with a console window behind it for messages.
- The flight lasts a little over a minute: 10 seconds on the pad, launch, apogee around 480 m, and landing about 50 seconds after launch. When it ends, the bar says **Demo finished** and the dashboard shows **NO SIGNAL**.

## 4. Run with the real ground board

1. Close anything else that might be using the board's port, such as a PlatformIO or Arduino serial monitor.
2. Plug the ground board into USB.
3. Run `run.bat` (or double-click `HERON.exe` in a standalone copy).

The dashboard finds the board by its USB ID and connects on its own; the Receiver bar shows **Connected to COM6** (or whichever port). If it doesn't, pick the port from the dropdown, where the board is marked **(H.E.R.O.N board)**, and press **Connect**. A port marked **(bootloader)** is the board in flashing mode, not sending telemetry.

If the board is unplugged or resets, the bar says the port was lost and the receiver reconnects on its own when it comes back.

## 5. Make a standalone copy (for another laptop)

```
build_release.bat
```

This builds `dist\HERON\` (and the same folder zipped as `dist\HERON.zip`): `HERON.exe`, the receiver, the demo flight, the test-site map and the rocket models. **`HERON.exe` is in `dist\HERON\`**, not next to `run.bat`: the `display.exe` there is the debug build of the same dashboard. Run `build_release.bat` again after any code change; the copy in `dist\HERON\` doesn't update by itself. Everything is built into the exes, so the folder runs on any Windows PC without MSYS2. Copy the whole folder, not just `HERON.exe`. Put it somewhere you can write to, such as the Desktop or Documents, not Program Files: the logs are saved inside it.

The first run takes a few minutes (it builds raylib from `third_party\raylib` and ImGui into `obj_release\`); later runs take seconds. At the end it lists the DLLs each exe needs; a **NOT STANDALONE** line there means something didn't build in. Test the copy on a laptop that has never had MSYS2 before relying on it.

## What you should see

One window, **High Elevation Radio Observation Network**. Across the top, the **Receiver bar**:

- The COM port dropdown, **Connect** / **Disconnect**, and **Demo** (greyed out while connected, so a live session can't be replaced by accident).
- What the receiver is doing: **Connected to COM6**, **COM6 lost** (reconnecting), **Stopped**, **Demo: simulated flight**, and any error in red.
- The log file being shown.

Below it, four panels:

| Panel | What it shows |
|---|---|
| Graphs (left) | Height above the pad, vertical speed (barometer and GPS) and total acceleration against T+. Tick boxes hide each graph; **Follow** keeps the last 30 seconds in view (dragging a graph turns it off). |
| Ground track (middle) | A satellite map around the pad with the pad, the rocket, the ground station and the rocket's track after launch (see below) |
| Data (top right) | **Flight**: time since the last packet, flight computer clock, T+ (time since launch), flight state (and how many times the flight computer rebooted)<br>**Altitude**: barometric altitude, vertical speed, height above the pad, peak altitude, GPS climb rate, temperature, air pressure<br>**Health and Link**: battery voltage, signal strength (RSSI), signal quality (SNR), callsign<br>**GPS**: GPS altitude, fix type and satellite count, position (click it to copy), ground speed and heading<br>**IMU**: total acceleration and each axis (in g), rotation rate |
| Rocket (bottom right) | A 3D model of the rocket, turning with the telemetry and flying where it really is: over the site's satellite map (GPS for position, barometer for height), with its flight path in orange, the pad as a red disc, the ground station as a green cube and compass points on the horizon. The camera follows the rocket: drag inside the panel to orbit, scroll to zoom from right next to it out to the whole flight. Without a map of the site it flies over a grid. |

About the ground track:

- The map is USGS satellite imagery about 4 km around the pad. When the first good GPS position arrives, the dashboard uses a map already saved in `maps\` that covers the site, or downloads one and saves it as `maps\site_<lat>_<lon>.jpg`, so each site is downloaded once and then works offline. Downloading needs an internet connection: to have the launch site's map with no signal on the day, open the dashboard (or replay a log from that site) somewhere with internet beforehand. A replay from another site picks that site's map the same way.
- Positions are in metres east and north of the first good GPS position of the session (normally the pad; the receiver's if the rocket has no fix yet), and the map stays put. The ground track works even if the dashboard is started after launch.
- While the rocket is on the pad or has landed, its marker shows its position averaged over 30 seconds, because a GPS that isn't moving still wanders a few metres. The ground station marker is averaged the same way. A jump of more than 30 m counts as a real move and shows up straight away.
- Only GPS fixes from 6 or more satellites are used on the map. Fixes from fewer satellites can be hundreds of metres off. When the latest fix has fewer, it is drawn as a hollow grey **Rocket (low-quality fix)** marker and the Data panel says it is not used on the map; it never moves the pad, the track or the averaged marker. The copy button always copies the latest position whatever its quality.

Status messages:

- **NO PACKET**: nothing has been received yet.
- **NO SIGNAL** (red): packets were arriving and then stopped. The panels turn grey and keep the last values received.

To stop, close the window. That also stops the receiver.

## Where the data goes

Each time the dashboard is opened and connects, it creates two files in the `logs` folder, named after the date and time it connected:

- `YYYYMMDD_HHMMSS_raw.log`: every line received from the board, exactly as it arrived, with the PC's time, plus lines starting with `#` for the receiver's own events (`# COM6 opened`, `# COM6 lost`, `# COM6 stopped`).
- `YYYYMMDD_HHMMSS_decoded.csv`: one row per packet in real units (metres, volts, g). Opens in Excel.

Disconnecting and connecting again, or the receiver being restarted after a crash, carries on in the same two files, so the pad reference, peak altitude and T+ aren't reset. Demo runs are saved as `..._demo_raw.log` and `..._demo_decoded.csv`.

The `logs` folder is not uploaded to GitHub, so copy out any flights you want to keep.

## Replay a saved session

Any `_raw.log` can be played back on the dashboard, exactly as it looked live: same packets, same signal drops, same flight computer reboots.

- **Replay** in the top bar lists every saved session in `logs` (subfolders too), newest first. Or drag a `_raw.log` (or its `_decoded.csv`) onto the window, or start it with `HERON.exe --replay <path to the _raw.log>`.
- An orange **REPLAY** bar appears under the Receiver bar: **Play/Pause**, speed (1x to 100x), a slider to move through the log, and **Liftoff**, **Apogee** and **Landed** buttons that jump to just before each one (found from the log itself; a bench test has no Apogee button).
- **Back to live** returns to the receiver. A receiver that was running keeps logging during a replay, and the dashboard catches up with everything it missed.

## Troubleshooting

| You see | What to do |
|---|---|
| Can't find `HERON.exe` | It's in `dist\HERON\`, made by `build_release.bat` (step 5). It isn't in the HERON folder itself and isn't on GitHub. |
| `g++ not found` | `C:\msys64\ucrt64\bin` isn't on your PATH (setup step 3). Close and reopen the terminal after changing it. |
| `'run.bat' is not recognized` | In PowerShell, type `.\run.bat`. Otherwise you're not in the HERON folder (step 2). |
| A popup saying a `.dll` was not found (for example `libraylib.dll`) | raylib isn't installed (setup step 2) or PATH isn't set (setup step 3). |
| `cannot find -lraylib` or `raylib.h: No such file` while building | raylib isn't installed (setup step 2). |
| The ground track has no map, or the test-site map instead of the launch site | No saved map of this site, and no internet connection when the first GPS position arrived. The track and markers still work; restart the dashboard (or replay the log) once you're online and the map is downloaded and kept. |
| The bar stays on **Waiting for COM6** | Wrong port, or another program has the port open. Close any serial monitors, then pick the port marked **(H.E.R.O.N board)** and press **Connect**. |
| The dropdown says **no COM ports**, or no port is marked (H.E.R.O.N board) | The board isn't plugged in or isn't running its program. A port marked (bootloader) means it's in flashing mode: press its RESET button. |
| Red: **another receiver is already running** | A receiver from an earlier session is still going (for example one started by hand with `gcs.exe COM6`). Close it, then press **Connect**. |
| **Connected**, but the dashboard says NO PACKET | The ground board is working but hearing nothing from the rocket. Check that the rocket is on and its radio settings match the ground board's. |

## How it works (for developers)

```
ground board (USB)  →  gcs.exe  →  logs\*_raw.log  →  display.exe
                         ↑ started, stopped and restarted by display.exe (receiver.cpp)
```

- **gcs.exe** (`heron-rx.exe` in the standalone copy) reads lines from the COM port (or from piped input), checks and decodes each packet, prints it, and writes both log files. `gcs.exe COM6 --log logs\NAME` writes `NAME_raw.log` and `NAME_decoded.csv`, appending if they exist; without `--log` it picks a new name from the time.
- **display.exe** (`HERON.exe`) is the dashboard, built with [raylib](https://www.raylib.com/) (window and 3D view), [Dear ImGui](https://github.com/ocornut/imgui) (user interface, connected to raylib through [rlImGui](https://github.com/raylib-extras/rlImGui)) and [ImPlot](https://github.com/epezent/implot) (plots). It starts gcs.exe with no window, tells it which log to write, and follows that log.
- **fake_rx.exe** prints a simulated flight in the same format as the ground board. The **Demo** button pipes it into gcs, like `fake_rx.exe | gcs.exe`.

The receiver is a separate program on purpose: if the dashboard crashes, the receiver keeps logging. Reopening the dashboard finds the receiver still running and follows its log from the start, so nothing is lost. If the receiver itself stops unexpectedly, the dashboard restarts it on the same log.

How the two talk, besides the log:

- **`Local\HERON_rx`** (a named mutex): held by a running gcs.exe. A second gcs.exe sees it and quits with exit code 1; the dashboard checks it to see whether a receiver is running.
- **`Local\HERON_rx_stop`** (a named event): set it and gcs.exe writes `# COM6 stopped`, prints its summary and exits within about 250 ms. To stop a receiver by hand from PowerShell: `[System.Threading.EventWaitHandle]::OpenExisting("Local\HERON_rx_stop").Set()`

### Building by hand

`run.bat` builds everything before it launches (a debug build that uses MSYS2's raylib DLL; `build_release.bat` makes the standalone one). To build separately:

```
build_display.bat
g++ -Wall -Wextra -std=c++17 -I include gcs.cpp -o gcs.exe
g++ -Wall -Wextra -std=c++17 -I include fake_rx.cpp -o fake_rx.exe
```

Run `build_display.bat clean` after updating ImGui or ImPlot, so they get recompiled.

### Tests

```
g++ -Wall -Wextra -std=c++17 -I include main.cpp -o main.exe
main.exe
```

Each check prints PASS or FAIL, and the exit code is the number of failures.

### Files

| File | What it does |
|---|---|
| `gcs.cpp` | Receiver, decoder and logger |
| `display.cpp` | Dashboard, including the Receiver bar |
| `receiver.cpp`, `include/receiver.h` | Starts, stops and restarts the receiver for the dashboard, and runs the demo (separate from `display.cpp` because of `windows.h`) |
| `ports.cpp`, `include/ports.h` | Lists COM ports and spots the H.E.R.O.N board by its USB ID (`239A:8113`; `303A:1001` is its bootloader) |
| `list_ports.cpp` | Prints what `ports.cpp` finds: `g++ -std=c++17 -I include list_ports.cpp ports.cpp -o list_ports.exe -lsetupapi` |
| `fake_rx.cpp` | Simulated flight; change the constants at the top to change the flight |
| `main.cpp` | Unit tests |
| `include/rasalhague_packet.h` | The 107-byte telemetry packet (from Alex's flight firmware) |
| `include/rx_line.h` | Parses one line from the ground board: `{"type":"rx","rssi":...,"snr":...,"hex":"..."}` |
| `include/line_reader.h` | Splits incoming bytes into lines |
| `include/session_log.h` | Writes the raw log and the CSV |
| `include/log_tail.h` | Lets the dashboard follow a log as it's written: the session it started, or the newest one |
| `include/replay.h` | Plays a saved `_raw.log` back through the dashboard on its own clock (Replay menu); finds liftoff, apogee and landing in it |
| `include/flight_stats.h` | Height above pad, peak altitude, vertical speed, T+, flight computer reboots; ground-track positions and smoothing |
| `include/history.h` | Data behind the graphs |
| `include/orientation.h` | Works out the rocket's orientation from the telemetry for the 3D view, and glides its position between packets |
| `include/rocket_view.h` | The 3D rocket panel: the rocket over the site map, its path, pad, ground station, compass |
| `include/map_box.h`, `map_download.cpp` | Downloads the USGS map around the pad (`map_download.cpp` is separate because `windows.h` clashes with raylib) |
| `include/map_image.h` | Loads the map image for the ground track |
| `maps/` | Test-site map; downloaded site maps (`site_<lat>_<lon>`, and `live_site` from older versions) are saved here too and reused offline (not uploaded to GitHub) |
| `resources/models/` | Rocket 3D models by Will Huff (see `SOURCE.txt`) |
| `resources/heron.rc`, `heron.ico`, `heron_icon.png` | App icon (title bar, taskbar, the exe in Explorer) and version details, built in by `windres`. To change the icon, replace `heron_icon.png` and remake `heron.ico` from it with every size from 16 to 256 px |
| `run.bat`, `build_display.bat` | Debug build and launch |
| `build_release.bat` | Standalone build into `dist\HERON\` |
| `third_party/` | Dear ImGui, ImPlot, rlImGui, stb, and raylib 6.2 source (used only by `build_release.bat`) |

### Bench mode

`bench/` (not in Git) holds a local copy of Alex's flight firmware with a `bench` build that sends packets over USB instead of the radio, so the ground station can be tested on a desk.

**Never flash the normal (radio) build without an antenna attached.** The radio's 2 W amplifier can be damaged.
