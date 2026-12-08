// swamp-gcs tests. Build and run from the swamp-gcs folder:
//   g++ -Wall -Wextra -I include .\main.cpp -o .\main.exe
//   .\main.exe
// Each check prints PASS or FAIL; the program returns the number of failures.
#include <line_reader.h>
#include <rx_line.h>
#include <rasalhague_packet.h>
#include <session_log.h>
#include <log_tail.h>
#include <flight_stats.h>
#include <replay.h>
#include <filesystem>
#include <cstdio>
#include <cstring>
#include <string>

static int failures = 0;

static void expect(bool ok, const char* what){
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if(!ok) failures++;
}

// Alex's 107-byte test packet, as the ground receiver will print it.
// Values in field order: 412345, 0, 4.012, 1007.25, 50.5, 22.15, -0.01, 0.02, 1.0,
// 0.35, -0.7, 0.07, 0.21, -0.05, 0.43, 3, 11, 29.6516, -82.3248, 54.0, 0.12, 0.05,
// -0.11, 0.02, 293.5, "N0CALL"
static const std::string TEST_LINE =
    R"({"type":"rx","rssi":-87.5,"snr":9.5,"hex":")"
    "b94a0600004e62804000d07b4400004a423333b1410ad723bc0ad7a33c0000803f3333b3"
    "3e333333bf295c8f3d3d0a573ecdcc4cbdf628dc3e030bd712f241cfa63d40696ff085c9"
    "9454c0000058428fc2f53dcdcc4c3dae47e1bd0ad7a33c00c092434e3043414c4c0000"
    R"("})";

static void test_line_reader(){
    std::printf("-- LineReader\n");
    std::string line;

    LineReader a;
    a.feed("abc\r\n", 5);
    expect(a.next_line(line) && line == "abc", "a CRLF line comes out without \\r\\n");

    LineReader b;
    b.feed("ab", 2);
    bool early = b.next_line(line);
    b.feed("c\n", 2);
    expect(!early && b.next_line(line) && line == "abc", "a line split across two feeds is joined");

    LineReader c;
    c.feed("\n\r\nxyz\n", 7);
    expect(c.next_line(line) && line == "xyz", "empty lines are skipped");

    LineReader d;
    d.feed("one\ntwo\n", 8);
    bool first = d.next_line(line) && line == "one";
    bool second = d.next_line(line) && line == "two";
    expect(first && second && !d.next_line(line), "two lines in one feed come out in order");

    LineReader e;
    std::string text(600, 'a');
    text += "\nok\n";
    e.feed(text.data(), text.size());
    expect(e.next_line(line) && line == "ok" && e.dropped_Count() == 1, "an over-long line is dropped and counted");
}

static void test_parse_rx_line(){
    std::printf("-- parse_rx_line\n");
    RxLine rx;
    expect(parse_rx_line(TEST_LINE, rx), "the test line parses");
    expect(rx.rssi == -87.5f, "rssi is -87.5 dBm");
    expect(rx.snr == 9.5f, "snr is 9.5 dB");
    expect(rx.hex.size() == 214, "hex is 214 characters (107 bytes)");

    RxLine junk;
    expect(!parse_rx_line(R"({"type":"status","msg":"E22 ready"})", junk), "a status line is not an rx line");
    expect(!parse_rx_line("[TRACKER] Azimuth: 12.00 deg | Elevation: 5.00 deg", junk), "receiver debug text is ignored");
    expect(!parse_rx_line(R"({"type":"rx","rssi":-87,"snr":9.5,"hex":""})", junk), "empty hex is rejected");
    expect(!parse_rx_line(R"({"type":"rx","rssi":-87,"snr":9.5,"hex":"abc"})", junk), "odd-length hex is rejected");
    expect(!parse_rx_line(R"({"type":"rx","rssi":-87,"snr":9.5,"hex":"zz"})", junk), "non-hex characters are rejected");
    expect(!parse_rx_line(R"({"type":"rx","rssi":-87,"hex":"abcd"})", junk), "a line without snr is rejected");
}

static void test_hex(){
    std::printf("-- hex_value and hex_to_bytes\n");
    expect(hex_value('0') == 0 && hex_value('9') == 9 && hex_value('a') == 10 && hex_value('F') == 15,
           "hex digits map to 0-15");
    expect(hex_value('g') == -1 && hex_value(':') == -1, "other characters give -1");
    uint8_t two[2] = {0, 0};
    expect(hex_to_bytes("01ff", two, 2) && two[0] == 0x01 && two[1] == 0xFF, "\"01ff\" becomes 0x01 0xFF");
    expect(!hex_to_bytes("01f", two, 2), "the wrong number of characters is rejected");
    expect(!hex_to_bytes("0g", two, 1), "a bad character is rejected");
}

static void test_rasalhague_packet(){
    std::printf("-- Rasalhague packet\n");
    RxLine rx;
    uint8_t buf[255] = {0};
    TelemetryPacket pkt{};
    bool parsed = parse_rx_line(TEST_LINE, rx);
    size_t n = rx.hex.size() / 2;
    bool bytes_ok = parsed && n <= sizeof buf && hex_to_bytes(rx.hex, buf, n);
    expect(bytes_ok && decodeTelemetryPacket(buf, n, pkt), "line -> bytes -> 107-byte packet");

    // Compare with float literals (4.012f, not 4.012): the float the board sent is
    // never equal to the double 4.012, but it is exactly equal to 4.012f.
    expect(pkt.timestamp_ms == 412345 && pkt.flight_state == STATE_PAD && pkt.batt_voltage_v == 4.012f,
           "time, flight state, battery");
    expect(pkt.baro_pressure_hpa == 1007.25f && pkt.baro_alt_m == 50.5f && pkt.baro_temp_c == 22.15f,
           "barometer: pressure, altitude, temperature");
    expect(pkt.accel_x_g == -0.01f && pkt.accel_y_g == 0.02f && pkt.accel_z_g == 1.0f, "accelerometer");
    expect(pkt.gyro_x_dps == 0.35f && pkt.gyro_y_dps == -0.7f && pkt.gyro_z_dps == 0.07f, "gyroscope");
    expect(pkt.mag_x_gauss == 0.21f && pkt.mag_y_gauss == -0.05f && pkt.mag_z_gauss == 0.43f, "magnetometer");
    expect(pkt.gps_fix_type == 3 && pkt.gps_num_sats == 11 && pkt.gps_latitude_deg == 29.6516
           && pkt.gps_longitude_deg == -82.3248 && pkt.gps_alt_msl_m == 54.0f,
           "GPS fix and position");
    expect(pkt.gps_ground_speed_ms == 0.12f && pkt.gps_vel_north_ms == 0.05f && pkt.gps_vel_east_ms == -0.11f
           && pkt.gps_vel_down_ms == 0.02f && pkt.gps_heading_deg == 293.5f,
           "GPS velocity and heading");
    expect(std::strcmp(pkt.callsign, "N0CALL") == 0, "callsign");

    expect(!decodeTelemetryPacket(buf, 52, pkt), "a 52-byte packet is rejected");
    expect(std::strcmp(flightStateToString(STATE_DESCENT), "DESCENT") == 0
           && std::strcmp(flightStateToString(9), "UNKNOWN") == 0,
           "state names, and UNKNOWN for anything else");

    uint8_t full[107];
    std::memset(full, 'A', sizeof full);   // the last 8 bytes (callsign) have no terminator
    expect(decodeTelemetryPacket(full, sizeof full, pkt) && pkt.callsign[7] == '\0',
           "callsign is null-terminated even if the board sends 8 letters");
}

// A restarted receiver (same --log name) appends to the same files: one CSV header, every row kept,
// and the display's LogTail::follow reads the whole session from that one file.
static void test_session_log_append(){
    const std::string base = "logs/_unit_test";
    std::error_code ec;
    std::filesystem::remove(base + "_raw.log", ec);
    std::filesystem::remove(base + "_decoded.csv", ec);

    RxLine rx;
    TelemetryPacket pkt;
    uint8_t bytes[255];
    bool decoded = parse_rx_line(TEST_LINE, rx);
    size_t n = rx.hex.size() / 2;
    decoded = decoded && hex_to_bytes(rx.hex, bytes, n) && decodeTelemetryPacket(bytes, n, pkt);
    expect(decoded, "test packet decodes (needed by the log tests)");

    for(int run = 0; run < 2; run++){          // two receiver runs, same session name
        SessionLog log;
        expect(log.open(base), "SessionLog opens a named session");
        log.line(TEST_LINE);
        log.packet(pkt, rx);
    }                                          // destructor closes the files

    int headers = 0, rows = 0;
    if(std::FILE* f = std::fopen((base + "_decoded.csv").c_str(), "r")){
        char buf[1024];
        while(std::fgets(buf, sizeof buf, f)){
            if(std::strncmp(buf, "pc_time_ms,", 11) == 0) headers++; else rows++;
        }
        std::fclose(f);
    }
    expect(headers == 1, "restarting the receiver doesn't write the CSV header again");
    expect(rows == 2, "both runs' rows are kept in the CSV");

    LogTail tail;
    expect(!tail.follow(base + "_missing_raw.log"), "LogTail::follow is false until the log exists");
    expect(tail.follow(base + "_raw.log"), "LogTail::follow opens the named log");
    std::string line;
    int lines = 0;
    while(tail.next_line(line)) lines++;
    expect(lines == 2, "LogTail::follow reads both runs from the one file");
    expect(tail.follow(base + "_raw.log") && !tail.next_line(line), "following the same log again doesn't restart it");

    std::filesystem::remove(base + "_raw.log", ec);
    std::filesystem::remove(base + "_decoded.csv", ec);
}

// update_stats with made-up packets: fc_ms is the board's clock, pc_ms the PC's
static TelemetryPacket pkt_at(uint32_t fc_ms, uint8_t state, float baro_alt){
    TelemetryPacket p{};
    p.timestamp_ms = fc_ms; p.flight_state = state; p.baro_alt_m = baro_alt;
    return p;
}
static void test_flight_stats_reboots(){
    // Reboot in flight: the board comes back in PAD, the flight carries on
    FlightStats s;
    long long pc = 1000000;
    for(uint32_t t = 0; t <= 5000; t += 500, pc += 500) update_stats(s, pkt_at(t, STATE_PAD, 10), pc);
    update_stats(s, pkt_at(5500, STATE_BOOST, 60), pc += 500);
    update_stats(s, pkt_at(6000, STATE_COAST, 200), pc += 500);
    update_stats(s, pkt_at(1100, STATE_PAD, 250), pc += 1300);      // brownout, 1.3 s restart
    expect(s.launched && s.reboots == 1, "reboot in flight: still launched");
    expect(s.t_plus_s > 1.5, "reboot in flight: T+ keeps counting");
    expect(s.peak_agl_m > 200, "reboot in flight: peak kept");

    // Landed, then switched off and on: that flight is over
    update_stats(s, pkt_at(1600, STATE_DESCENT, 100), pc += 500);
    for(uint32_t t = 2100; t <= 8100; t += 500) update_stats(s, pkt_at(t, STATE_LANDED, 12), pc += 500);
    update_stats(s, pkt_at(1100, STATE_PAD, 12), pc += 60000);      // board restarted a minute later
    expect(!s.launched && s.flights_ended == 1 && s.false_starts == 0, "reboot after LANDED: flight over, not a false start");
    expect(s.t_plus_s == 0 && s.peak_agl_m == 0, "reboot after LANDED: T+ and peak reset");
    expect(s.have_pad && s.agl_m == 0, "reboot after LANDED: new pad reference");
    // Second flight from the new pad gets its own T+
    for(uint32_t t = 1600; t <= 4100; t += 500) update_stats(s, pkt_at(t, STATE_PAD, 12), pc += 500);
    update_stats(s, pkt_at(4600, STATE_BOOST, 40), pc += 500);
    update_stats(s, pkt_at(5100, STATE_COAST, 90), pc += 500);
    expect(s.launched && s.t_plus_s > 0.4 && s.t_plus_s < 0.6, "second flight: T+ from its own liftoff");

    // A launch taken back on the pad is still a false start
    FlightStats f;
    pc = 0;
    for(uint32_t t = 0; t <= 2000; t += 500) update_stats(f, pkt_at(t, STATE_PAD, 10), pc += 500);
    update_stats(f, pkt_at(2500, STATE_BOOST, 10), pc += 500);
    update_stats(f, pkt_at(3000, STATE_PAD, 10), pc += 500);
    expect(!f.launched && f.false_starts == 1 && f.flights_ended == 0, "launch taken back: false start");
}
// Replay finds both flights in a log with a power cycle between them
static void test_replay_two_flights(){
    std::string path = "replay_test_raw.log";
    std::FILE* out = std::fopen(path.c_str(), "wb");
    long long pc = 1000000;
    auto put = [&](uint32_t fc, uint8_t state, float alt){
        TelemetryPacket p = pkt_at(fc, state, alt);
        uint8_t bytes[TELEMETRY_PACKET_SIZE];
        std::memcpy(bytes, &p, sizeof bytes);            // packed: the same bytes the radio sends
        std::fprintf(out, "%lld\t{\"type\":\"rx\",\"rssi\":-80.0,\"snr\":9.0,\"hex\":\"%s\"}\n",
                     pc, bytes_to_hex(bytes, sizeof bytes).c_str());
        pc += 500;
    };
    for(int flight = 0; flight < 2; flight++){
        uint32_t t = 1100;
        for(int i = 0; i < 10; i++, t += 500) put(t, STATE_PAD, 10);
        put(t, STATE_BOOST, 80); t += 500;
        put(t, STATE_COAST, 300); t += 500;
        put(t, STATE_DESCENT, 150); t += 500;
        put(t, STATE_LANDED, 10); t += 500;
        pc += 30000;                                    // switched off for 30 s
    }
    std::fclose(out);
    Replay r; std::string err;
    bool ok = r.load(path, err);
    expect(ok && r.packets == 28, "replay: loads the made-up log");
    std::string names;
    for(const ReplayEvent& e : r.events) names += e.name + ",";
    expect(names == "Liftoff 1,Apogee 1,Landed 1,Liftoff 2,Apogee 2,Landed 2,", "replay: finds both flights");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

int main(){
    test_flight_stats_reboots();
    test_replay_two_flights();
    test_line_reader();
    test_parse_rx_line();
    test_hex();
    test_rasalhague_packet();
    test_session_log_append();
    if(failures == 0) std::printf("\nALL PASS\n");
    else std::printf("\n%d FAILED\n", failures);
    return failures;
}
