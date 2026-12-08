// display.cpp: the H.E.R.O.N ground station dashboard.
// raylib owns the window and OpenGL context; rlImGui draws Dear ImGui (and ImPlot) through it.
// It starts the receiver (receiver.h) and follows the log it writes; the Receiver bar at the top
// picks the port, connects, disconnects and runs the demo. Replay (replay.h) plays a saved log back
// through the same code: pick one from the Replay menu, drag it onto the window, or --replay <log>.
#include "imgui.h"
#include "imgui_internal.h"   // BeginViewportSideBar: the replay bar under the Receiver bar
#include "raylib.h"
#include "rlImGui.h"
#include "rasalhague_packet.h"
#include "session_log.h"
#include "rx_line.h"
#include "log_tail.h"
#include "flight_stats.h"
#include "implot.h"
#include "map_image.h"
#include "history.h"
#include "rocket_view.h"
#include "orientation.h"
#include "receiver.h"
#include "ports.h"
#include "replay.h"
#include <algorithm>
#include <ctime>
#include <filesystem>
#include <vector>
#include <cmath>
#include <cstring>
#include <stdio.h>
#ifndef STB_IMAGE_STATIC
#define STB_IMAGE_STATIC   // must match map_image.h: raylib has its own stbi_* functions
#endif
// STB_IMAGE_STATIC makes every stb function private to this file, so -Wall warns about each
// one we never call. raylib silences the same warnings around its own copy.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#pragma GCC diagnostic pop


// Main code
int main(int argc, char** argv)
{
    // --replay <log>: open a saved session at start. Made absolute now, before the working folder
    // changes to the exe's own.
    std::string replay_arg;
    for(int i = 1; i + 1 < argc; i++){
        if(std::string(argv[i]) == "--replay"){
            std::error_code ec;
            replay_arg = std::filesystem::absolute(argv[i + 1], ec).string();
        }
    }
    // Window. No FLAG_WINDOW_HIGHDPI: we scale ImGui ourselves (below), as the GLFW version did,
    // and rlImGui only applies its own DPI scale when that flag is set.
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_VSYNC_HINT);
    InitWindow(1280, 800, "High Elevation Radio Observation Network");
    SetExitKey(KEY_NULL);                     // raylib closes on Esc by default; not on launch day
    // Work from the exe's own folder, so logs\, maps\, resources\ and imgui.ini are found
    // however the app was started (shortcut, double-click, another folder).
    ChangeDirectory(GetApplicationDirectory());
    float main_scale = GetWindowScaleDPI().x; // monitor scale, e.g. 1.5 at 150%
    SetWindowSize((int)(1280 * main_scale), (int)(800 * main_scale));

    // Dear ImGui + ImPlot. rlImGuiSetup creates the ImGui context, the dark style and the default font.
    IMGUI_CHECKVERSION();
    rlImGuiSetup(true);
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;     // Enable Keyboard Controls
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;      // Enable Gamepad Controls

    // Setup scaling
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(main_scale);        // Bake a fixed style scale.
    style.FontScaleDpi = main_scale;        // Set initial font scale.

    MapImage map;
    if(!fillMapImage(map, "maps\\live_site.jpg", "maps\\live_site.txt") &&
   !fillMapImage(map, "maps\\test_site.jpg", "maps\\test_site.txt")) fprintf(stderr, "no map loaded\n");
    RocketView rocket_view;
    if(!rocket_view.Load()) fprintf(stderr, "rocket models not loaded\n");
    OrientationTracker orient;
    

    // Load Fonts
    // - If fonts are not explicitly loaded, Dear ImGui will select an embedded font: either AddFontDefaultVector() or AddFontDefaultBitmap().
    //   This selection is based on (style.FontSizeBase * style.FontScaleMain * style.FontScaleDpi) reaching a small threshold.
    // - You can load multiple fonts and use ImGui::PushFont()/PopFont() to select them.
    // - If a file cannot be loaded, AddFont functions will return a nullptr. Please handle those errors in your code (e.g. use an assertion, display an error and quit).
    // - Read 'docs/FONTS.md' for more instructions and details.
    // - Use '#define IMGUI_ENABLE_FREETYPE' in your imconfig file to use FreeType for higher quality font rendering.
    // - Remember that in C/C++ if you want to include a backslash \ in a string literal you need to write a double backslash \\ !
    // - Our Emscripten build process allows embedding fonts to be accessible at runtime from the "fonts/" folder. See Makefile.emscripten for details.
    //style.FontSizeBase = 20.0f;
    //io.Fonts->AddFontDefaultVector();
    //io.Fonts->AddFontDefaultBitmap();
    //io.Fonts->AddFontFromFileTTF("c:\\Windows\\Fonts\\segoeui.ttf");
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/DroidSans.ttf");
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/Roboto-Medium.ttf");
    //io.Fonts->AddFontFromFileTTF("../../misc/fonts/Cousine-Regular.ttf");
    //ImFont* font = io.Fonts->AddFontFromFileTTF("c:\\Windows\\Fonts\\ArialUni.ttf");
    //IM_ASSERT(font != nullptr);

    ImVec4 clear_color = ImVec4(0.45f, 0.55f, 0.60f, 1.00f);

    TelemetryPacket pkt;
    RxLine rx;    
    LogTail tail;
    FlightStats stats;
    History hist;
    long long last_packet_ms = 0;
    long long next_check_ms = 0;
    double last_good_latitude = 0;
    double last_good_longitude = 0;
    long long last_good_fix_ms = 0;
    bool have_good_fix = false;
    bool last_fix_low_quality = false;   // latest 3D fix has fewer than GPS_MIN_SATS satellites
    bool have_packet = false;
    // Ground-track map: chosen again whenever the session's origin changes (see the main loop)
    bool have_map_for = false;
    double map_for_lat = 0, map_for_lon = 0;
    const double MAP_ROOM_M = 1500;   // the origin must be this far inside a map to use it (downloads give 4000)
    GsLine gs{};
    // Smoothed positions for markers that stand still (see SmoothedPos in flight_stats.h)
    // 30 s: bench logs showed GPS error drifting slowly over minutes, so shorter averages barely helped.
    const double STILL_SMOOTHING_S = 30.0;
    SmoothedPos rocket_smooth, gs_smooth;
    PositionTracker rocket_pos;          // the rocket in the 3D view, glided between packets
    std::vector<Vector3> trail;          // its flight path for the 3D view (x north, y west, z up, m)
    uint8_t prev_state = 0xFF;
    // Latest fix good enough for the map (gps_fix_usable). The Data panel and the copy button
    // keep showing the raw latest 3D fix.
    double map_lat = 0, map_lon = 0;
    bool have_map_fix = false;
    bool show_gs = true;
    bool show_alt = true, show_vs = true, show_acc = true;
    bool follow = true;
    double x_min = -30, x_max = 2;
    std::string line;

    // Replay (replay.h). While one is open the display stops reading the live log; the receiver,
    // if running, keeps logging, and "Back to live" reads that log again from the start.
    Replay replay;
    std::string replay_status;      // the replayed receiver's own "# ..." events ("COM6 lost", ...)
    std::string replay_error;
    std::vector<SessionFile> replay_logs;   // what the Replay menu offers, listed when it opens
    bool replay_menu_open = false;
    const double REPLAY_SPEEDS[] = {1, 2, 5, 10, 20, 50, 100};
    // The time the display runs on: the wall clock live, the playback clock in a replay. Everything
    // that asks "how long ago" (NO SIGNAL, time since last packet, fix age, the 3D view's smoothing)
    // uses this. Receiver management below stays on the wall clock.
    auto display_now_ms = [&](){ return replay.active() ? replay.now_ms() : SessionLog::now_ms(); };

    // Clears everything shown for a session: a new live log, opening or leaving a replay, or a
    // replay moved backwards.
    auto reset_view = [&](){
        stats = FlightStats{};
        hist.clear(); orient = OrientationTracker{};
        rocket_smooth = SmoothedPos{}; gs_smooth = SmoothedPos{}; prev_state = 0xFF;
        have_map_fix = false;
        have_packet = false; have_good_fix = false; last_fix_low_quality = false;
        last_packet_ms = 0; last_good_fix_ms = 0;
        rocket_pos = PositionTracker{}; trail.clear();
    };
    // The rocket's position east/north of the map origin: smoothed while it stands still (PAD,
    // LANDED), the latest fix while it flies. False until there is a usable fix.
    auto rocket_en = [&](double& east_m, double& north_m){
        east_m = north_m = 0;
        if(!(stats.have_origin && have_map_fix)) return false;
        bool rocket_still = (pkt.flight_state == STATE_PAD || pkt.flight_state == STATE_LANDED);
        double lat = (rocket_still && rocket_smooth.have) ? rocket_smooth.lat : map_lat;
        double lon = (rocket_still && rocket_smooth.have) ? rocket_smooth.lon : map_lon;
        latlon_to_en(stats, lat, lon, east_m, north_m);
        return true;
    };
    // One line of a raw log, live or replayed: pc_ms is when the receiver wrote it, text is the
    // part after the tab. status gets the receiver's "# ..." events.
    auto handle_line = [&](long long pc_ms, const std::string& text, std::string& status){
        RxLine new_rx;
        TelemetryPacket new_pkt;
        uint8_t bytes[255];
        
        bool pkt_ok = (parse_rx_line(text, new_rx) 
        && hex_to_bytes(new_rx.hex,bytes,new_rx.hex.size()/2))
        &&decodeTelemetryPacket(bytes, new_rx.hex.size()/2, new_pkt);  
        if(pkt_ok){
            rx = new_rx;
            pkt = new_pkt;
            update_stats(stats,pkt,pc_ms);
            hist.add(pkt,stats);
            orient.on_packet(pkt, stats, pc_ms);
            last_packet_ms = pc_ms;
            have_packet = true;
            // Entering PAD or LANDED: restart the smoothed position so it doesn't lag behind the flight
            bool still_state = (pkt.flight_state == STATE_PAD || pkt.flight_state == STATE_LANDED);
            if(pkt.flight_state != prev_state && still_state) rocket_smooth = SmoothedPos{};
            prev_state = pkt.flight_state;
            if(pkt.gps_fix_type >= 3){
               last_good_latitude = pkt.gps_latitude_deg;
               last_good_longitude = pkt.gps_longitude_deg;
               last_good_fix_ms = pc_ms;
               have_good_fix = true;
               // Latest 3D fix too few satellites to use on the map: shown as its own hollow marker
               last_fix_low_quality = !gps_fix_usable(pkt.gps_fix_type, pkt.gps_num_sats);
            }
            // Map: only fixes with enough satellites (low-satellite fixes jumped up to 448 m)
            if(gps_fix_usable(pkt.gps_fix_type, pkt.gps_num_sats)){
                map_lat = pkt.gps_latitude_deg;
                map_lon = pkt.gps_longitude_deg;
                have_map_fix = true;
                rocket_smooth.add(pkt.gps_latitude_deg, pkt.gps_longitude_deg, pc_ms, STILL_SMOOTHING_S);
                // Track starts at launch: on the pad it only drew the GPS noise as a scribble
                if(stats.have_origin && stats.launched){
                    double east_m, north_m;
                    latlon_to_en(stats, pkt.gps_latitude_deg, pkt.gps_longitude_deg, east_m, north_m);
                    stats.track_e.push_back(east_m);
                    stats.track_n.push_back(north_m);
                }
            }
            // 3D view: GPS for where over the ground (held between usable fixes), baro for the height
            double east_m, north_m;
            rocket_en(east_m, north_m);
            Vector3 at{ (float)north_m, (float)-east_m, stats.have_pad ? (float)std::max(0.0, stats.agl_m) : 0.0f };
            rocket_pos.on_packet(at, pc_ms);
            if(stats.launched) trail.push_back(at);
        } 
        else if(text.rfind("# ", 0) == 0){
            status = text.substr(2);         // the receiver's own events: "COM6 opened", "COM6 lost", ...
        }
        else{
            GsLine new_gs;
            if(parse_gs_line(text,new_gs) && gps_fix_usable(new_gs.fix, new_gs.sats)){
                gs = new_gs;
                gs_smooth.add(new_gs.lat, new_gs.lon, pc_ms, STILL_SMOOTHING_S);   // the receiver doesn't move
                // No rocket fix yet: anchor the map on the receiver so the map still shows
                if(!stats.have_origin){
                    stats.origin_lat = new_gs.lat; stats.origin_lon = new_gs.lon; stats.have_origin = true;
                }
            } 
        } 
    };
    // Hands the display every replayed line that is due by the playback clock
    auto drain_replay = [&](){
        long long pc_ms; const std::string* text;
        while(replay.next_line(pc_ms, text)) handle_line(pc_ms, *text, replay_status);
    };
    // Backwards can't be undone packet by packet (pad average, peak, reboot offset), so it clears
    // the view and plays the log again from the start up to t_ms, in this same frame.
    auto replay_seek = [&](long long t_ms){
        if(replay.seek(t_ms)){ reset_view(); replay_status.clear(); }
        follow = true;                      // graphs jump with it
        drain_replay();
    };
    auto open_replay = [&](std::string path){
        replay_error.clear();
        const std::string CSV = "_decoded.csv";   // dropped the CSV: its _raw.log has the lines
        if(path.size() > CSV.size() && path.compare(path.size() - CSV.size(), CSV.size(), CSV) == 0)
            path = path.substr(0, path.size() - CSV.size()) + "_raw.log";
        if(!replay.load(path, replay_error)) return;    // a replay already open stays open
        reset_view();
        replay_status.clear();
        follow = true;
        replay.playing = true;
    };
    auto close_replay = [&](){
        replay.close();
        reset_view();
        tail.close();           // read the live log again from the start...
        next_check_ms = 0;      // ...now, not up to a second from now
    };

    // Receiver (see receiver.h). The display starts it, stops it when the window closes, and restarts
    // it on the same session if it crashes. A receiver already running when the display opens (left
    // by a display that crashed, or started by run.bat) is followed instead of starting a second one.
    Receiver receiver;
    std::vector<SerialPort> ports = list_serial_ports();
    std::string port_choice;        // port picked in the dropdown
    std::string rx_port;            // port the receiver was started on
    std::string session;            // log name for this run's receiver; kept across reconnects
    std::string follow_path;        // raw log to follow; empty: the newest in logs\ (attached receiver)
    std::string rx_status;          // what the receiver is doing, mostly from its "# ..." log lines
    std::string rx_error;
    bool auto_connect = true;       // connect as soon as a H.E.R.O.N board is plugged in
    bool attached = Receiver::any_running();
    long long next_port_scan_ms = 0;
    long long last_restart_ms = 0;

    // Keep the picked port if it's still there, else the first H.E.R.O.N board, else the first port.
    auto pick_port = [&](){
        for(const auto& p : ports) if(p.name == port_choice) return;
        port_choice.clear();
        for(const auto& p : ports) if(p.heron_board){ port_choice = p.name; return; }
        if(!ports.empty()) port_choice = ports[0].name;
    };
    auto connect = [&](const std::string& port){
        rx_error.clear();
        if(receiver.started() || Receiver::any_running()) receiver.stop();
        attached = false;
        if(session.empty()) session = new_session_name();
        if(receiver.start(port, session, rx_error)){
            rx_port = port;
            follow_path = session + "_raw.log";
            rx_status = "Waiting for " + port;
        }
    };
    auto start_demo = [&](){
        rx_error.clear();
        if(receiver.started() || Receiver::any_running()) receiver.stop();
        attached = false;
        auto_connect = false;       // don't jump to the board halfway through the demo
        std::string demo_session = new_session_name("_demo");
        if(receiver.start_demo(demo_session, rx_error)){
            rx_port.clear();
            follow_path = demo_session + "_raw.log";
            rx_status = "Demo: simulated flight";
        }
    };
    auto disconnect = [&](){
        receiver.stop();
        attached = false;
        auto_connect = false;       // until Connect is pressed again
        rx_status = "Disconnected";
    };
    if(attached) rx_status = "Following a receiver that was already running";
    else rx_status = "Not connected";
    pick_port();
    if(!replay_arg.empty()) open_replay(replay_arg);

    if(have_packet) last_packet_ms = SessionLog::now_ms();
    /*
        Buttons to switch btwn them
    
    */
    // Main loop
    while (!WindowShouldClose())
    {
        // Minimized: keep the window responsive (EndDrawing polls input) but skip the work.
        if (IsWindowMinimized())
        {
            BeginDrawing();
            EndDrawing();
            WaitTime(0.01);
            continue;
        }
        // A log dragged onto the window opens as a replay
        if(IsFileDropped()){
            FilePathList dropped = LoadDroppedFiles();
            if(dropped.count > 0) open_replay(dropped.paths[0]);
            UnloadDroppedFiles(dropped);
        }
        double fix_age_s = (display_now_ms() - last_good_fix_ms) / 1000.0;
        if(SessionLog::now_ms() >= next_check_ms){
            
            long long now_ms = SessionLog::now_ms();
            // The receiver we started has exited
            if(receiver.started() && !receiver.running()){
                int code = receiver.exit_code();
                bool was_demo = receiver.is_demo();
                receiver.stop();                    // already exited: just closes its handles
                if(was_demo) rx_status = "Demo finished";
                else if(code == 0){
                    // Stopped on purpose by something other than this display (the stop event)
                    rx_status = "Receiver stopped";
                    auto_connect = false;
                }
                else if(code == 1){
                    rx_error = "The receiver didn't start: another receiver is already running, or logs\\ can't be written";
                    auto_connect = false;
                }
                else if(now_ms - last_restart_ms > 5000){
                    // Crashed: start it again on the same session, so the log and the stats carry on
                    last_restart_ms = now_ms;
                    connect(rx_port);
                    rx_status = "Receiver restarted after it stopped unexpectedly";
                }
                else{
                    rx_error = "The receiver keeps stopping. Press Connect to try again";
                    auto_connect = false;
                }
            }
            if(attached && !Receiver::any_running()){
                attached = false;
                rx_status = "The receiver that was running has stopped";
            }
            // New ports, and connecting by itself once a H.E.R.O.N board appears
            if(!receiver.started() && now_ms >= next_port_scan_ms){
                ports = list_serial_ports();
                pick_port();
                next_port_scan_ms = now_ms + 2000;
                if(auto_connect && !Receiver::any_running()){
                    for(const auto& p : ports) if(p.heron_board){
                        port_choice = p.name;
                        connect(p.name);
                        break;
                    }
                }
            }

            if(!replay.active()){
                std::string before = tail.current();
                if(follow_path.empty()) tail.follow_newest("logs");
                else tail.follow(follow_path);
                // Attached to a receiver left running: reconnecting carries on its session, not a new one
                const std::string RAW = "_raw.log";
                const std::string& cur = tail.current();
                if(attached && session.empty() && cur.size() > RAW.size() && cur.find("_demo") == std::string::npos
                   && cur.compare(cur.size() - RAW.size(), RAW.size(), RAW) == 0)
                    session = cur.substr(0, cur.size() - RAW.size());
                // A different session (e.g. the demo, then the real board): don't show its last packet
                if(tail.current() != before) reset_view();
            }
            next_check_ms = SessionLog::now_ms() + 1000;
        }
        if(!replay.active()){
            while(tail.next_line(line)){
                size_t tab = line.find('\t');
                if(tab == std::string::npos) continue;
                long long pc_ms = std::strtoll(line.c_str(),nullptr,10);
                handle_line(pc_ms, line.substr(tab+1), rx_status);
            }
        }
        else{
            // At most 0.25 s a frame, so a stall (window being dragged, a long seek) doesn't jump ahead
            replay.advance(std::min(GetFrameTime(), 0.25f));
            drain_replay();
        }

        
        // Ground-track map, chosen again whenever the origin changes: a new session, or a replay from
        // another site. (It used to be downloaded once per run, so a replay from another site kept
        // the first session's map, hundreds of km off the plot.) In order:
        //  1. the map already loaded, if the origin is well inside it;
        //  2. a map saved in maps\ that has it well inside, so a site seen before works offline;
        //  3. download one, saved under its own name (maps\site_<lat>_<lon>), never over another site's;
        //  4. offline: any saved map with the origin on it at all.
        if(stats.have_origin && (!have_map_for || stats.origin_lat != map_for_lat || stats.origin_lon != map_for_lon)){
            have_map_for = true;                      // once per origin, even if nothing is found
            map_for_lat = stats.origin_lat; map_for_lon = stats.origin_lon;
            MapBox loaded{map.west, map.south, map.east, map.north};
            if(map.tex.id == 0 || map_margin_m(loaded, map_for_lat, map_for_lon) < MAP_ROOM_M){
                std::string jpg, txt;
                bool found = find_saved_map("maps", map_for_lat, map_for_lon, MAP_ROOM_M, jpg, txt);
                if(!found){
                    char base[64];
                    std::snprintf(base, sizeof base, "maps\\site_%.4f_%.4f", map_for_lat, map_for_lon);
                    jpg = std::string(base) + ".jpg";
                    txt = std::string(base) + ".txt";
                    found = download_map(map_box_around(map_for_lat, map_for_lon), jpg.c_str(), txt.c_str());
                    if(!found) fprintf(stderr, "map download failed, looking for any saved map of the site\n");
                }
                if(!found) found = find_saved_map("maps", map_for_lat, map_for_lon, 0, jpg, txt);
                MapImage new_map;
                if(found && fillMapImage(new_map, jpg.c_str(), txt.c_str())){
                    if(map.tex.id != 0) UnloadTexture(map.tex);
                    map = new_map;
                }
                else fprintf(stderr, "no map of this site, keeping the old map\n");
            }
        }
        // Start the ImGui frame (rlImGuiBegin calls ImGui::NewFrame)
        rlImGuiBegin();
        // Receiver bar across the top. The panels below lay out in what's left (vp->WorkPos/WorkSize).
        if(ImGui::BeginMainMenuBar()){
            bool real_running = (receiver.started() && !receiver.is_demo()) || attached;
            bool demo_running = receiver.started() && receiver.is_demo();
            ImGui::TextUnformatted("Receiver");
            ImGui::BeginDisabled(real_running);
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
            std::string preview = port_choice.empty() ? std::string("no COM ports") : port_choice;
            for(const auto& p : ports) if(p.name == port_choice && p.heron_board) preview += " (H.E.R.O.N board)";
            if(ImGui::BeginCombo("##port", preview.c_str(), ImGuiComboFlags_HeightLarge)){
                if(ImGui::IsWindowAppearing()){ ports = list_serial_ports(); pick_port(); }
                for(const auto& p : ports){
                    std::string label = p.name + "   " + p.description;
                    if(p.heron_board) label += "   (H.E.R.O.N board)";
                    else if(p.bootloader) label += "   (bootloader: for flashing)";
                    if(ImGui::Selectable(label.c_str(), p.name == port_choice)) port_choice = p.name;
                }
                if(ports.empty()) ImGui::TextDisabled("No COM ports. Is the ground board plugged in?");
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            if(real_running){
                if(ImGui::Button("Disconnect")) disconnect();
            }
            else{
                ImGui::BeginDisabled(port_choice.empty());
                if(ImGui::Button("Connect")){ auto_connect = true; connect(port_choice); }
                ImGui::EndDisabled();
            }
            if(demo_running){
                if(ImGui::Button("Stop demo")){ receiver.stop(); rx_status = "Demo stopped"; }
            }
            else{
                ImGui::BeginDisabled(real_running);   // never replace a live session by accident
                if(ImGui::Button("Demo")) start_demo();
                ImGui::EndDisabled();
            }
            // Replay: a saved session from logs\ (listed fresh each time the menu opens)
            if(ImGui::BeginMenu("Replay")){
                if(!replay_menu_open) replay_logs = find_session_logs("logs");
                replay_menu_open = true;
                ImGui::TextDisabled("Play a saved session back. Or drag a _raw.log onto the window.");
                if(replay_logs.empty()) ImGui::TextDisabled("No saved sessions in logs\\");
                else{
                    // Wide enough for the longest name plus its size, at most 20 rows (it scrolls)
                    float widest = 0;
                    for(const SessionFile& f : replay_logs) widest = std::max(widest, ImGui::CalcTextSize(f.shown.c_str()).x);
                    float rows = (float)std::min<size_t>(replay_logs.size(), 20);
                    ImVec2 size(widest + ImGui::GetFontSize() * 8, rows * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y);
                    if(ImGui::BeginChild("##logs", size)){
                        for(const SessionFile& f : replay_logs){
                            char kb[32];
                            if(f.bytes >= 1024 * 1024) std::snprintf(kb, sizeof kb, "%.1f MB", f.bytes / (1024.0 * 1024.0));
                            else std::snprintf(kb, sizeof kb, "%.0f KB", f.bytes / 1024.0 + 0.5);
                            bool open_now = replay.active() && replay.path() == f.path;
                            if(ImGui::MenuItem(f.shown.c_str(), kb, open_now)) open_replay(f.path);
                        }
                    }
                    ImGui::EndChild();
                }
                ImGui::EndMenu();
            }
            else replay_menu_open = false;
            ImGui::Separator();
            auto ends_with = [](const std::string& t, const char* end){
                size_t n = std::strlen(end);
                return t.size() >= n && t.compare(t.size() - n, n, end) == 0;
            };
            if(ends_with(rx_status, " opened"))
                ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1), "Connected to %s", rx_status.substr(0, rx_status.size() - 7).c_str());
            else if(ends_with(rx_status, " lost"))
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.2f, 1), "%s lost: board unplugged or reset. Reconnecting...", rx_status.substr(0, rx_status.size() - 5).c_str());
            else if(ends_with(rx_status, " stopped"))
                ImGui::TextDisabled("Stopped");
            else ImGui::TextUnformatted(rx_status.c_str());
            if(!rx_error.empty()){
                ImGui::Separator();
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1), "%s", rx_error.c_str());
            }
            if(!replay_error.empty()){
                ImGui::Separator();
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1), "%s", replay_error.c_str());
                ImGui::SameLine();
                if(ImGui::SmallButton("OK##replayerr")) replay_error.clear();
            }
            if(!follow_path.empty() || !tail.current().empty()){
                ImGui::Separator();
                ImGui::TextDisabled("%s", tail.current().c_str());
            }
            ImGui::EndMainMenuBar();
        }
        // Replay bar, under the Receiver bar, orange so nobody takes a replay for a live flight
        if(replay.active()){
            ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4(0.50f, 0.27f, 0.04f, 1.0f));
            ImGuiWindowFlags bar_flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
            bool back_to_live = false;      // acted on after the bar is drawn
            if(ImGui::BeginViewportSideBar("##replaybar", ImGui::GetMainViewport(), ImGuiDir_Up, ImGui::GetFrameHeight(), bar_flags)){
                if(ImGui::BeginMenuBar()){
                    ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.35f, 1.0f), "REPLAY");
                    if(ImGui::Button("Back to live")) back_to_live = true;
                    ImGui::Separator();
                    const char* play_label = replay.playing ? "Pause" : (replay.at_end() ? "Restart" : "Play");
                    if(ImGui::Button(play_label)){
                        if(!replay.playing && replay.at_end()) replay_seek(replay.start_ms());
                        replay.playing = !replay.playing;
                    }
                    char speed_label[16];
                    std::snprintf(speed_label, sizeof speed_label, "%gx", replay.speed);
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4);
                    if(ImGui::BeginCombo("##speed", speed_label)){
                        for(double sp : REPLAY_SPEEDS){
                            std::snprintf(speed_label, sizeof speed_label, "%gx", sp);
                            if(ImGui::Selectable(speed_label, sp == replay.speed)) replay.speed = sp;
                        }
                        ImGui::EndCombo();
                    }
                    // Where we are: T+/T- from liftoff if the log has one, and the time into the log
                    // (with more than one flight: the latest liftoff before now, else the first)
                    long long liftoff_ms = -1;
                    for(const ReplayEvent& e : replay.events)
                        if(e.liftoff && (liftoff_ms < 0 || e.pc_ms <= replay.now_ms())) liftoff_ms = e.pc_ms;
                    auto mmss = [](long long ms, char* out, size_t n){
                        long long s = ms / 1000;
                        std::snprintf(out, n, "%lld:%02lld", s / 60, s % 60);
                    };
                    char pos[16], len[16], label[64];
                    mmss(replay.now_ms() - replay.start_ms(), pos, sizeof pos);
                    mmss(replay.end_ms() - replay.start_ms(), len, sizeof len);
                    if(liftoff_ms >= 0) std::snprintf(label, sizeof label, "T%+.1f s   (%s / %s)", (replay.now_ms() - liftoff_ms) / 1000.0, pos, len);
                    else std::snprintf(label, sizeof label, "%s / %s", pos, len);
                    float at_s = (replay.now_ms() - replay.start_ms()) / 1000.0f;
                    float len_s = (replay.end_ms() - replay.start_ms()) / 1000.0f;
                    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22);
                    if(ImGui::SliderFloat("##pos", &at_s, 0.0f, len_s, label, ImGuiSliderFlags_NoInput))
                        replay_seek(replay.start_ms() + (long long)(at_s * 1000.0));
                    // Jump a little before each event, so you watch it happen
                    for(const ReplayEvent& e : replay.events){
                        long long lead_ms = e.liftoff ? 10000 : 5000;
                        if(ImGui::Button(e.name.c_str())){ replay_seek(e.pc_ms - lead_ms); replay.playing = true; }
                        ImGui::SetItemTooltip("Jump to %lld s before %s", lead_ms / 1000, e.name.c_str());
                    }
                    ImGui::Separator();
                    std::time_t started = (std::time_t)(replay.start_ms() / 1000);
                    char when[32];
                    std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&started));
                    ImGui::TextDisabled("%s  (recorded %s)", std::filesystem::path(replay.path()).filename().string().c_str(), when);
                    if(!replay_status.empty()){
                        ImGui::Separator();
                        ImGui::TextDisabled("Receiver: %s", replay_status.c_str());
                    }
                    ImGui::EndMenuBar();
                }
            }
            ImGui::End();               // always, as for any Begin
            ImGui::PopStyleColor();
            if(back_to_live) close_replay();
        }
        //Split Display into 3 windows
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImVec2 origin = vp->WorkPos;    // top-left of the usable area
        ImVec2 area   = vp->WorkSize;   // its width and height
        float left_w  = area.x * 0.25f;
        float mid_w   = area.x * 0.50f;
        float right_w = area.x - left_w - mid_w;
        ImGuiWindowFlags fixed = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
        double age_s = (display_now_ms() - last_packet_ms) / 1000.0;
        // How long without a packet counts as NO SIGNAL: 3 packet intervals for the state the rocket
        // is in now, at least 2 s. (Was worked out once before the loop, from a packet that hadn't
        // been received yet, so the limit was 2 s or 6.9 s depending on leftover memory.)
        double limit_s = std::max(3 * expected_interval_s(pkt.flight_state), 2.0);
        bool no_signal = have_packet && age_s > limit_s;
        if(no_signal) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));
        ImGui::SetNextWindowPos(ImVec2(origin.x + left_w + mid_w, origin.y));
        float data_h = area.y * 0.55f;   // right column: Data on top, rocket view below
        ImGui::SetNextWindowSize(ImVec2(right_w, data_h));
        ImGui::Begin("Data", nullptr, fixed);
        if(no_signal){
            ImGui::PushFont(nullptr, 32.0f);
            ImGui::TextColored(ImVec4(1.0f, 0.25f, 0.25f, 1.0f), "NO SIGNAL");
            ImGui::PopFont();
        } 
        if(!have_packet) ImGui::Text("NO PACKET");
        else {
            ImGui::SeparatorText("Flight");   
            ImGui::Text("Time since last packet %.1f s", age_s);
            ImGui::Text("FC time %.1f s", pkt.timestamp_ms/1000.0);
            if(stats.launched == true) ImGui::Text("T+ %.1f s", stats.t_plus_s);
            else ImGui::Text("T+ -- s");
            if (stats.launched && stats.reboots > 0 && pkt.flight_state == STATE_PAD)
            ImGui::TextColored(ImVec4(1, 0.3f, 0.3f, 1), "Flight State: PAD (FC rebooted x%d)", stats.reboots);
            else ImGui::Text("Flight State: %s", flightStateToString(pkt.flight_state));
            
            ImGui::SeparatorText("Altitude");
            ImGui::Text("Baro alt: %.1f m", pkt.baro_alt_m); 
            ImGui::Text("Vertical Speed %.1f m/s", stats.vspeed_ms);
            if(stats.have_pad) ImGui::Text("Height Above Pad %.1f m\nPeak Altitude %.1f m", stats.agl_m, stats.peak_agl_m);
            else ImGui::Text("Height Above Pad -- m\nPeak Altitude -- m" );
            ImGui::Text("GPS climb: %.1f m/s", -pkt.gps_vel_down_ms);
            ImGui::Text("Temperature: %.1f C\nPressure: %.1f hPa", pkt.baro_temp_c, pkt.baro_pressure_hpa);

            ImGui::SeparatorText("Health and Link");
            ImGui::Text("Battery Voltage %.2f V" , pkt.batt_voltage_v);
            ImGui::Text("RSSI (signal strength): %.1f dBm \nSNR (signal quality) %.1f dB", rx.rssi, rx.snr);
            ImGui::Text("Callsign: %s", pkt.callsign);

            ImGui::SeparatorText("GPS");
            ImGui::Text("GPS altitude: %.1f m", pkt.gps_alt_msl_m);
            if(have_good_fix){
                ImGui::Text("Fix Type: %d, Satellites: %u",pkt.gps_fix_type, pkt.gps_num_sats);
                if(last_fix_low_quality){
                    ImGui::SameLine();
                    ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), "(low quality: not used on the map, needs %d+)", GPS_MIN_SATS);
                }
                char label[96];
                std::snprintf(label, sizeof label, "Latitude: %.7f, Longitude: %.7f###copypos", last_good_latitude, last_good_longitude);
                if(ImGui::Button(label)){
                    char buf[64];
                    std::snprintf(buf, sizeof buf, "%.7f, %.7f", last_good_latitude, last_good_longitude);
                    ImGui::SetClipboardText(buf);
                }
            }
            else ImGui::Text("Fix is %fs old", fix_age_s);
            ImGui::Text("Ground Speed: %.1f m/s Headed: %.1f deg", pkt.gps_ground_speed_ms, pkt.gps_heading_deg);

            ImGui::SeparatorText("IMU");
            ImGui::Text("Total Acceleration: %.1f g \n x: %.1fg y: %.1fg z: %.1fg" ,std::sqrt(pkt.accel_x_g*pkt.accel_x_g + pkt.accel_y_g*pkt.accel_y_g +pkt.accel_z_g*pkt.accel_z_g), pkt.accel_x_g,pkt.accel_y_g,pkt.accel_z_g);
            ImGui::Text("Rotation Rate: \nx: %.1f deg/s y: %.1f deg/s z: %.1f deg/s", pkt.gyro_x_dps, pkt.gyro_y_dps, pkt.gyro_z_dps);
        }   
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2(origin.x + left_w + mid_w, origin.y + data_h));
        ImGui::SetNextWindowSize(ImVec2(right_w, area.y - data_h));
        ImGui::Begin("Rocket", nullptr, fixed | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        rocket_view.Draw();
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2(origin.x + left_w, origin.y));
        ImGui::SetNextWindowSize(ImVec2(mid_w, area.y));
        ImGui::Begin("Ground track", nullptr, fixed);
        ImGui::Checkbox("Ground Station", &show_gs);
        if(ImPlot::BeginPlot("##track", ImVec2(-1, -1), ImPlotFlags_Equal)){
            ImPlot::SetupAxes("East (m)", "North (m)", 0, 0);
            ImPlot::SetupAxesLimits(-500, 500, -500, 500, ImPlotCond_Once);
            if(map.tex.id != 0 && stats.have_origin){
                double sw_e, sw_n, ne_e, ne_n;
                latlon_to_en(stats, map.south, map.west, sw_e, sw_n);
                latlon_to_en(stats, map.north, map.east, ne_e, ne_n);
                ImPlotSpec spec;
                spec.Flags = ImPlotItemFlags_NoFit;
                ImPlot::PlotImage("##map", (ImTextureID)map.tex.id, ImPlotPoint(sw_e, sw_n), ImPlotPoint(ne_e, ne_n), ImVec2(0,0), ImVec2(1,1), ImVec4(1,1,1,1), spec);
            }
            ImPlot::PlotLine("Track", stats.track_e.data(), stats.track_n.data(), (int)stats.track_e.size());
            if(stats.have_pad_pos){
                double pad_e, pad_n;   // the pad estimate, in the plot's fixed frame
                latlon_to_en(stats, stats.pad_lat, stats.pad_lon, pad_e, pad_n);
                ImPlot::PlotScatter("Pad Marker", &pad_e, &pad_n, 1);
            }
            // Rocket: smoothed while it stands still (PAD, LANDED), the latest fix while it flies
            double rk_e, rk_n;
            if(rocket_en(rk_e, rk_n)) ImPlot::PlotScatter("Rocket", &rk_e, &rk_n, 1);
            // Latest fix from too few satellites: drawn hollow and grey, raw, so it's visible but not
            // trusted. It never moves the pad estimate, the track or the smoothed marker (it can be
            // hundreds of metres off).
            if(stats.have_origin && have_good_fix && last_fix_low_quality){
                double lq_e, lq_n;
                latlon_to_en(stats, last_good_latitude, last_good_longitude, lq_e, lq_n);
                ImPlotSpec lq_spec;
                lq_spec.Marker = ImPlotMarker_Circle;
                lq_spec.MarkerSize = 6;
                lq_spec.LineWeight = 2.0f;
                lq_spec.MarkerLineColor = ImVec4(0.75f, 0.75f, 0.75f, 1.0f);
                lq_spec.MarkerFillColor = ImVec4(0, 0, 0, 0);   // hollow
                ImPlot::PlotScatter("Rocket (low-quality fix)", &lq_e, &lq_n, 1, lq_spec);
            }
            if(show_gs && gs_smooth.have && stats.have_origin){
                double gs_e, gs_n;
                latlon_to_en(stats, gs_smooth.lat, gs_smooth.lon, gs_e, gs_n);
                ImPlotSpec gs_spec;
                gs_spec.Marker = ImPlotMarker_Square;
                gs_spec.MarkerSize = 6;
                ImPlot::PlotScatter("Ground station", &gs_e, &gs_n, 1, gs_spec);  
            }
            ImPlot::EndPlot();
        }
        ImGui::End();
        ImGui::SetNextWindowPos(ImVec2(origin.x, origin.y));
        ImGui::SetNextWindowSize(ImVec2(left_w, area.y));
        ImGui::Begin("Graphs", nullptr, fixed);
        ImGui::Checkbox("Altitude", &show_alt);
        ImGui::SameLine();
        ImGui::Checkbox("Velocity", &show_vs);
        ImGui::SameLine();
        ImGui::Checkbox("Acceleration", &show_acc);
        ImGui::SameLine(); 
        ImGui::Checkbox("Follow", &follow);
        if(!hist.t_s.empty()){
            double t0 = stats.launched ? stats.liftoff_ms / 1000.0 : hist.t_s.back();
            std::vector<double> x(hist.t_s.size());
            for(size_t i = 0; i < x.size(); i++) x[i] = hist.t_s[i] - t0;
            double now = x.back();
            if(follow){ x_min = now - 30; x_max = now + 2;}
            int n = show_alt + show_vs + show_acc;
            if(n > 0){
                float h = ImGui::GetContentRegionAvail().y / n - ImGui::GetStyle().ItemSpacing.y;
                if(show_alt){
                    if(ImPlot::BeginPlot("Height above pad", ImVec2(-1, h), ImPlotFlags_NoLegend)){
                        ImPlot::SetupAxes("T+ (s)", "m", 0, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit);
                        ImPlot::SetupAxisLinks(ImAxis_X1, &x_min, &x_max);
                        if(ImPlot::IsPlotHovered() && 
                        (ImGui::IsMouseDragging(ImGuiMouseButton_Left) || ImGui::GetIO().MouseWheel != 0))
                        follow = false;
                        ImPlot::PlotLine("baro", x.data(), hist.agl_m.data(), (int)x.size());
                        if(stats.launched){ double zero = 0; ImPlot::PlotInfLines("liftoff", &zero, 1); }
                        ImPlot::EndPlot();
                    }
                }
                if(show_vs){
                    if(ImPlot::BeginPlot("Vertical Speed", ImVec2(-1, h))){
        
                        ImPlot::SetupAxes("T+ (s)", "m/s", 0, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit);
                        ImPlot::SetupAxisLinks(ImAxis_X1, &x_min, &x_max);
                        if(ImPlot::IsPlotHovered() && 
                        (ImGui::IsMouseDragging(ImGuiMouseButton_Left) || ImGui::GetIO().MouseWheel != 0))
                        follow = false;
                        ImPlot::PlotLine("baro", x.data(), hist.vs_baro.data(), (int)x.size());
                        ImPlot::PlotLine("GPS Climb", x.data(), hist.vs_gps.data(), (int)x.size());
                        if(stats.launched){
                            double zero = 0;
                            ImPlotSpec spec; spec.Flags = ImPlotItemFlags_NoLegend;
                            ImPlot::PlotInfLines("liftoff", &zero, 1, spec);
                        }                        
                        ImPlot::EndPlot();
                    }
                }
                if(show_acc){
                    if(ImPlot::BeginPlot("Acceleration##plot", ImVec2(-1, h), ImPlotFlags_NoLegend)){
                        ImPlot::SetupAxes("T+ (s)", "g", 0, ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit);
                        ImPlot::SetupAxisLinks(ImAxis_X1, &x_min, &x_max);
                        if(ImPlot::IsPlotHovered() && 
                        (ImGui::IsMouseDragging(ImGuiMouseButton_Left) || ImGui::GetIO().MouseWheel != 0))
                        follow = false;
                        ImPlot::PlotLine("|a|", x.data(), hist.accel_g.data(), (int)x.size());
                        if(stats.launched){ double zero = 0; ImPlot::PlotInfLines("liftoff", &zero, 1); }
                        ImPlot::EndPlot();
                        }
                }
            }
            

        }
        ImGui::End();
        if(no_signal)ImGui::PopStyleColor();         
        
        
        
        
        // 3D rocket into its texture (must be outside BeginDrawing/EndDrawing)
        // with the rocket where it is over the site's map (see RocketScene in rocket_view.h)
        RocketScene scene;
        scene.rocket = rocket_pos.at(display_now_ms());
        scene.trail = &trail;
        auto to_world = [&](double lat, double lon){
            double e, n;
            latlon_to_en(stats, lat, lon, e, n);
            return Vector3{ (float)n, (float)-e, 0.0f };   // x north, y west
        };
        if(stats.have_origin && map.tex.id != 0){
            scene.map_tex = map.tex.id;
            scene.map_nw = to_world(map.north, map.west); scene.map_ne = to_world(map.north, map.east);
            scene.map_se = to_world(map.south, map.east); scene.map_sw = to_world(map.south, map.west);
        }
        if(stats.have_origin && stats.have_pad_pos){ scene.have_pad = true; scene.pad = to_world(stats.pad_lat, stats.pad_lon); }
        if(stats.have_origin && show_gs && gs_smooth.have){ scene.have_gs = true; scene.gs = to_world(gs_smooth.lat, gs_smooth.lon); }
        rocket_view.Render(orient.at(display_now_ms()), scene);

        // Rendering (rlImGuiEnd calls ImGui::Render and draws it with raylib)
        BeginDrawing();
        ClearBackground(ColorFromNormalized(Vector4{ clear_color.x, clear_color.y, clear_color.z, clear_color.w }));
        rlImGuiEnd();
        EndDrawing();
    }

    // Closing the window stops the receiver, including one this display attached to.
    if(receiver.started() || Receiver::any_running()) receiver.stop();

    // Cleanup (rlImGuiShutdown destroys the ImGui context)
    if (map.tex.id != 0) UnloadTexture(map.tex);
    rocket_view.Unload();
    ImPlot::DestroyContext();
    rlImGuiShutdown();
    CloseWindow();

    return 0;
}
