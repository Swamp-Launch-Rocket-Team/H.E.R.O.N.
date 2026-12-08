#pragma once
// replay.h: plays a saved session log (<name>_raw.log) back through the display.
// The raw log is every receiver line with the PC time it arrived, so handing those lines to the
// display again, on a clock we control instead of the wall clock, shows the session exactly as it
// was live: same packets, same gaps, same reboots. The clock can be paused, sped up and moved.
#include "line_reader.h"
#include "rx_line.h"
#include "rasalhague_packet.h"
#include "flight_stats.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

struct ReplayLine{
    long long pc_ms;      // PC time the receiver wrote it
    std::string text;     // the line after the tab, as the live display would see it
};
struct ReplayEvent{
    std::string name;     // "Liftoff", "Apogee", "Landed"; "Liftoff 2"... when the log has more than one flight
    long long pc_ms;
    bool liftoff;         // jump to 10 s before it, not 5
};

class Replay{
    std::vector<ReplayLine> lines;
    size_t next = 0;          // next line to hand out
    double play_ms = 0;       // playback clock, in the log's PC time (double: 1x at 60 fps adds 16.7 ms a frame)
    std::string path_;
    void find_events();
public:
    bool playing = false;
    double speed = 1.0;
    int packets = 0;                      // decoded telemetry packets in the log
    std::vector<ReplayEvent> events;      // found by running the display's own FlightStats over the log

    bool load(const std::string& raw_path, std::string& err);
    void close(){ lines.clear(); events.clear(); path_.clear(); next = 0; play_ms = 0; playing = false; packets = 0; }
    bool active() const { return !path_.empty(); }
    const std::string& path() const { return path_; }
    long long start_ms() const { return lines.empty() ? 0 : lines.front().pc_ms; }
    long long end_ms()   const { return lines.empty() ? 0 : lines.back().pc_ms; }
    long long now_ms()   const { return (long long)play_ms; }   // use this wherever live code uses the wall clock
    bool at_end() const { return play_ms >= end_ms(); }
    // Moves the clock on by one frame (dt_s of real time) if playing. Stops at the end.
    void advance(double dt_s){
        if(!playing) return;
        play_ms += dt_s * 1000.0 * speed;
        if(play_ms >= end_ms()){ play_ms = (double)end_ms(); playing = false; }
    }
    // Moves the clock to t_ms. Returns true if that is backwards: the display's state (pad average,
    // peak, vertical-speed window, reboot offset...) can only be built forwards, so the caller must
    // clear it, and the lines then come again from the start of the log up to t_ms.
    bool seek(long long t_ms){
        double t = (double)std::clamp(t_ms, start_ms(), end_ms());
        bool back = t < play_ms;
        if(back) next = 0;
        play_ms = t;
        return back;
    }
    // The next line that is due by the playback clock. Call until it returns false, every frame.
    bool next_line(long long& pc_ms, const std::string*& text){
        if(next >= lines.size() || lines[next].pc_ms > play_ms) return false;
        pc_ms = lines[next].pc_ms;
        text = &lines[next].text;
        next++;
        return true;
    }
};

inline bool Replay::load(const std::string& raw_path, std::string& err){
    std::FILE* f = std::fopen(raw_path.c_str(), "rb");
    if(!f){ err = "Can't open " + raw_path; return false; }
    std::vector<ReplayLine> got;
    LineReader reader;                    // same line splitting as the live display (LogTail)
    char buf[65536];
    std::string line;
    long long last_ms = 0;
    auto take = [&](){
        while(reader.next_line(line)){
            size_t tab = line.find('\t');
            if(tab == std::string::npos) continue;       // the live display skips these too
            long long pc_ms = std::strtoll(line.c_str(), nullptr, 10);
            std::string text = line.substr(tab + 1);
            // Only lines the display does something with: JSON lines (rx, gs) and the receiver's
            // "# ..." events. The rest is the board's debug printout ([RADIO], [HB], the packet
            // dump), about 7 lines in 8 of a flight log; dropping it keeps seeking fast.
            if(text.find(R"("type":)") == std::string::npos && text.rfind("# ", 0) != 0) continue;
            // PC time should only go forwards; if the PC clock was ever set back, keep the file order
            pc_ms = std::max(pc_ms, last_ms);
            last_ms = pc_ms;
            got.push_back({pc_ms, std::move(text)});
        }
    };
    size_t n;
    while((n = std::fread(buf, 1, sizeof buf, f)) > 0){ reader.feed(buf, n); take(); }
    std::fclose(f);
    if(got.empty()){ err = "No receiver lines in " + raw_path + " (empty session?)"; return false; }
    close();
    lines = std::move(got);
    path_ = raw_path;
    play_ms = (double)start_ms();
    find_events();
    return true;
}
// Liftoff, apogee and landing of each flight, as the display itself would call them: the same
// update_stats, so a launch the display took back (handling on the pad) doesn't count, a reboot in
// flight doesn't end the flight, and switching the board off and on after landing does.
inline void Replay::find_events(){
    struct Flight{ long long liftoff = -1, apogee = -1, landed = -1; double peak = -1e9; };
    std::vector<Flight> flights;
    Flight cur;
    FlightStats s;
    bool was_launched = false;
    int false_starts = 0;
    for(const ReplayLine& l : lines){
        RxLine rx; TelemetryPacket p; uint8_t bytes[255];
        if(!(parse_rx_line(l.text, rx) && hex_to_bytes(rx.hex, bytes, rx.hex.size()/2)
             && decodeTelemetryPacket(bytes, rx.hex.size()/2, p))) continue;
        packets++;
        update_stats(s, p, l.pc_ms);
        if(was_launched && !s.launched){
            if(s.false_starts == false_starts) flights.push_back(cur);   // ended after landing: keep it
            cur = Flight{};                                               // taken back: not a flight
        }
        false_starts = s.false_starts;
        if(s.launched && !was_launched) cur.liftoff = l.pc_ms;
        if(s.launched && s.agl_m > cur.peak){ cur.peak = s.agl_m; cur.apogee = l.pc_ms; }
        if(s.launched && cur.landed < 0 && p.flight_state == STATE_LANDED) cur.landed = l.pc_ms;
        was_launched = s.launched;
    }
    if(s.launched) flights.push_back(cur);
    for(size_t i = 0; i < flights.size(); i++){
        const Flight& f = flights[i];
        std::string n = flights.size() > 1 ? " " + std::to_string(i + 1) : "";
        events.push_back({"Liftoff" + n, f.liftoff, true});
        // A bench shake test also "launches"; only call it an apogee if the rocket really went up
        if(f.apogee > f.liftoff && f.peak > 10.0) events.push_back({"Apogee" + n, f.apogee, false});
        if(f.landed >= 0) events.push_back({"Landed" + n, f.landed, false});
    }
}

// Saved sessions for the Replay menu: every non-empty *_raw.log under folder, subfolders included
// (flight logs get moved into their own folders), newest first. Log names start with the date and
// time, so newest first is the file name sorted backwards.
struct SessionFile{
    std::string path;       // e.g. logs/Moonfall/20261205_125816_raw.log
    std::string shown;      // the path under folder, e.g. Moonfall/20261205_125816_raw.log
    unsigned long long bytes;
};
inline std::vector<SessionFile> find_session_logs(const std::string& folder){
    std::vector<SessionFile> found;
    std::error_code ec;
    const std::string RAW = "_raw.log";
    for(auto it = std::filesystem::recursive_directory_iterator(folder,
            std::filesystem::directory_options::skip_permission_denied, ec);
        !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)){
        if(!it->is_regular_file(ec)) continue;
        std::string name = it->path().filename().string();
        if(name.size() < RAW.size() || name.compare(name.size() - RAW.size(), RAW.size(), RAW) != 0) continue;
        unsigned long long bytes = it->file_size(ec);
        if(ec || bytes == 0){ ec.clear(); continue; }    // receiver started and stopped with nothing heard
        found.push_back({it->path().string(), std::filesystem::relative(it->path(), folder, ec).string(), bytes});
    }
    std::sort(found.begin(), found.end(), [](const SessionFile& a, const SessionFile& b){
        return std::filesystem::path(a.path).filename() > std::filesystem::path(b.path).filename();
    });
    return found;
}
