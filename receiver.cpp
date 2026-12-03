// receiver.cpp: starts and stops the receiver process for the display (see include/receiver.h).
// Kept apart from display.cpp because of windows.h, like map_download.cpp. Never include raylib here.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <ctime>
#include <string>
#include <vector>
#include "receiver.h"

// Same names as gcs.cpp.
static const char* MUTEX_NAME = "Local\\HERON_rx";       // held by a running receiver
static const char* STOP_NAME  = "Local\\HERON_rx_stop";  // set it and the receiver stops cleanly

std::string new_session_name(const char* suffix){
    std::time_t now = std::time(nullptr);
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", std::localtime(&now));
    return std::string("logs/") + stamp + suffix;
}

// The folder HERON.exe / display.exe is in. The receiver runs there, so its logs\ is the display's.
static std::string app_dir(){
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string path(buf, n);
    size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

static bool file_exists(const std::string& path){
    DWORD attr = GetFileAttributesA(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

// heron-rx.exe in the release folder, gcs.exe in the dev folder.
static std::string receiver_exe(){
    std::string dir = app_dir();
    if(file_exists(dir + "\\heron-rx.exe")) return dir + "\\heron-rx.exe";
    return dir + "\\gcs.exe";
}

// Starts `exe args` with no window, in the app folder. in/out: handles for its stdin and
// stdout/stderr (both or neither); they must be inheritable. job: if given, the process is put in it
// before it runs. Returns the process handle, or nullptr with `error` set.
static HANDLE launch(const std::string& exe, const std::string& args, HANDLE in, HANDLE out,
                     HANDLE job, std::string& error){
    if(!file_exists(exe)){
        error = "Can't find " + exe;
        return nullptr;
    }
    // The exe path is quoted: "C:\Engineering\Swamp Launch\..." has a space in it.
    std::string cmd = "\"" + exe + "\"" + (args.empty() ? "" : " " + args);
    std::vector<char> cmdline(cmd.begin(), cmd.end());
    cmdline.push_back('\0');                 // CreateProcess may write to the command line buffer

    STARTUPINFOA si{};
    si.cb = sizeof si;
    BOOL inherit = FALSE;
    if(in && out){
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in;
        si.hStdOutput = out;
        si.hStdError = out;
        inherit = TRUE;
    }
    // CREATE_NO_WINDOW: the receiver's console exists (printf still works) but is never shown.
    DWORD flags = CREATE_NO_WINDOW | (job ? CREATE_SUSPENDED : 0);
    PROCESS_INFORMATION pi{};
    std::string dir = app_dir();
    if(!CreateProcessA(exe.c_str(), cmdline.data(), nullptr, nullptr, inherit, flags, nullptr,
                       dir.c_str(), &si, &pi)){
        error = "Couldn't start " + exe + " (Windows error " + std::to_string(GetLastError()) + ")";
        return nullptr;
    }
    if(job){
        AssignProcessToJobObject((HANDLE)job, pi.hProcess);
        ResumeThread(pi.hThread);           // suspended until it was in the job
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

bool Receiver::start(const std::string& port, const std::string& log_name, std::string& error){
    close_handles();
    demo = false;
    process = launch(receiver_exe(), port + " --log " + log_name, nullptr, nullptr, nullptr, error);
    return process != nullptr;
}

bool Receiver::start_demo(const std::string& log_name, std::string& error){
    close_handles();
    demo = true;

    // One job for both programs, ended when its last handle closes: stopping the demo, or the
    // display exiting or crashing, ends fake_rx and the receiver together.
    HANDLE j = CreateJobObjectA(nullptr, nullptr);
    if(!j){ error = "Couldn't create the demo job"; return false; }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(j, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    job = j;

    // fake_rx's stdout -> pipe -> the receiver's stdin, the same as "fake_rx.exe | gcs.exe".
    // Each pipe end is made inheritable only while its own child is started: if the receiver also
    // inherited the write end, it would never see the end of the input when fake_rx finishes.
    HANDLE pipe_read = nullptr, pipe_write = nullptr;
    if(!CreatePipe(&pipe_read, &pipe_write, nullptr, 0)){
        error = "Couldn't create the demo pipe";
        close_handles();
        return false;
    }
    SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &inheritable, OPEN_EXISTING, 0, nullptr);

    SetHandleInformation(pipe_write, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    HANDLE fake = launch(app_dir() + "\\fake_rx.exe", "", nul, pipe_write, job, error);
    CloseHandle(pipe_write);                // fake_rx has its own copy now

    HANDLE rx = nullptr;
    if(fake){
        SetHandleInformation(pipe_read, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        rx = launch(receiver_exe(), "--log " + log_name, pipe_read, nul, job, error);
        CloseHandle(fake);                  // still in the job; the receiver is the one to watch
    }
    CloseHandle(pipe_read);
    if(nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if(!rx){
        close_handles();                    // ends fake_rx through the job
        return false;
    }
    process = rx;
    return true;
}

void Receiver::stop(int timeout_ms){
    if(job){                                // demo: nothing worth finishing cleanly
        TerminateJobObject((HANDLE)job, 0);
        close_handles();
        return;
    }
    // Ours has already exited (finished, crashed, or refused to start because another receiver is
    // running): only tidy up. Setting the stop event now would stop that other receiver.
    if(process && !running()){
        close_handles();
        return;
    }
    // Ask it to stop, but only if one is running: the event resets when the receiver reads it,
    // so a stop set with no receiver to read it would stop the next one as soon as it started.
    if(any_running()){
        HANDLE ev = OpenEventA(EVENT_MODIFY_STATE, FALSE, STOP_NAME);
        if(ev){
            SetEvent(ev);
            CloseHandle(ev);
        }
    }
    if(process){
        // It checks for the stop every 250 ms. Ending it after the timeout loses nothing:
        // it flushes both log files after every line.
        if(WaitForSingleObject((HANDLE)process, timeout_ms) == WAIT_TIMEOUT)
            TerminateProcess((HANDLE)process, 2);
    }
    else{
        // Left running by an earlier display: no process handle, so wait for its mutex to go.
        for(int waited = 0; waited < timeout_ms && any_running(); waited += 50) Sleep(50);
    }
    close_handles();
}

bool Receiver::running() const{
    return process && WaitForSingleObject((HANDLE)process, 0) == WAIT_TIMEOUT;
}

int Receiver::exit_code() const{
    DWORD code = 0;
    if(!process || !GetExitCodeProcess((HANDLE)process, &code)) return -1;
    return (int)code;
}

bool Receiver::any_running(){
    HANDLE m = OpenMutexA(SYNCHRONIZE, FALSE, MUTEX_NAME);
    if(!m) return false;
    CloseHandle(m);
    return true;
}

void Receiver::close_handles(){
    if(process){ CloseHandle((HANDLE)process); process = nullptr; }
    if(job){ CloseHandle((HANDLE)job); job = nullptr; }   // KILL_ON_JOB_CLOSE ends a demo
    demo = false;
}

Receiver::~Receiver(){
    close_handles();
}
