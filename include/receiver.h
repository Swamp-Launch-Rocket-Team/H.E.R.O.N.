#pragma once
// receiver.h: lets the display start and stop the receiver (heron-rx.exe in the release folder,
// gcs.exe in the dev folder) as a hidden background process.
// No windows.h here: display.cpp includes raylib, and the two clash (see map_download.cpp).
// The Windows code is in receiver.cpp.
//
// The receiver stays a separate process on purpose: if the display crashes, the receiver keeps
// logging. Reopening the display finds it still running (any_running) and follows its log.
#include <string>

// A new session name from the current time, e.g. "logs/20261203_170000" (+ suffix, e.g. "_demo").
std::string new_session_name(const char* suffix = "");

class Receiver{
public:
    // Starts the receiver on `port`, logging to `log_name` (appending if that session exists).
    // False, with `error` set, if the program couldn't be started.
    bool start(const std::string& port, const std::string& log_name, std::string& error);
    // Simulated flight: fake_rx.exe piped into the receiver, logging to `log_name`.
    bool start_demo(const std::string& log_name, std::string& error);
    // Stops the receiver: the one this display started, or one an earlier display left running.
    // The receiver gets up to timeout_ms to close its log cleanly; after that it is ended.
    // A demo is ended straight away.
    void stop(int timeout_ms = 1500);

    bool started() const { return process != nullptr; }  // started here and not stopped since
    bool is_demo() const { return demo; }
    bool running() const;    // the process started here is still alive
    int exit_code() const;   // once it has exited: 0 stopped normally, 1 refused to start, other: crashed

    // A receiver is running, whoever started it (it holds the "Local\HERON_rx" mutex).
    static bool any_running();

    Receiver() = default;
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    ~Receiver();             // closes handles only; a running port receiver keeps going

private:
    void* process = nullptr; // HANDLE of the receiver process started here
    void* job = nullptr;     // demo only: fake_rx + receiver in one job, ended together
    bool demo = false;
    void close_handles();
};
