#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <lmcons.h>
#include <tlhelp32.h>

#include "Platform.h"

#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <sstream>
#include <stdexcept>

#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

namespace platform {

namespace {

std::wstring wide(const std::string& s) {
    if (s.empty()) return L"";
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], static_cast<int>(out.size()));
    return out;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return "";
    std::string out(WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], static_cast<int>(out.size()), nullptr, nullptr);
    return out;
}

[[noreturn]] void fail(const std::string& what) { throw std::runtime_error(what + " (Windows error " + std::to_string(GetLastError()) + ")"); }

std::string variable(const wchar_t* name) {
    const wchar_t* v = _wgetenv(name);
    return v ? narrow(v) : "";
}

/// One argument of a command line, as CommandLineToArgvW and the C library take it apart.
std::wstring quotedArgument(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') { ++slashes; continue; }
        out.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

struct CloseHandleLater {
    HANDLE h;
    ~CloseHandleLater() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};

}  // namespace

std::string userName() {
    wchar_t name[UNLEN + 1];
    DWORD size = UNLEN + 1;
    if (!GetUserNameW(name, &size)) fail("This user account has no name");
    return narrow(name);
}

std::string homeDirectory() {
    for (const wchar_t* name : {L"USERPROFILE", L"HOME"}) {
        std::string home = variable(name);
        for (char& c : home) if (c == '\\') c = '/';
        if (!home.empty()) return home;
    }
    throw std::runtime_error("This user account has no home directory.");
}

std::string programDirectory() {
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, &name[0], static_cast<DWORD>(name.size())));
    return narrow(std::filesystem::path(name).parent_path().generic_wstring());
}

std::string systemConfigDirectory() {
    const std::string data = variable(L"PROGRAMDATA");
    return (data.empty() ? "C:/ProgramData" : data) + "/QuantaSerene";
}

// pg_ctl gives up the rights of an administrator by itself.
bool runsAsRoot() { return false; }
std::filesystem::path toPath(const std::string& utf8) { return wide(utf8); }

// The C library of Windows does not know IANA names; the calendar of C++20 does.
#if defined(__cpp_lib_chrono) && __cpp_lib_chrono >= 201907L
static const std::chrono::time_zone* zone = nullptr;

bool setTimeZone(const std::string& name) {
    try {
        zone = std::chrono::locate_zone(name);
        return true;
    } catch (const std::runtime_error&) {
        return false;
    }
}

static const std::chrono::time_zone& currentZone() { return zone ? *zone : *std::chrono::current_zone(); }

std::tm localTime(std::int64_t instant) {
    using namespace std::chrono;
    const auto local = currentZone().to_local(sys_seconds(seconds(instant)));
    const auto day = floor<days>(local);
    const year_month_day date(day);
    const hh_mm_ss<seconds> time(local - day);
    std::tm out{};
    out.tm_year = static_cast<int>(date.year()) - 1900;
    out.tm_mon = static_cast<int>(static_cast<unsigned>(date.month())) - 1;
    out.tm_mday = static_cast<int>(static_cast<unsigned>(date.day()));
    out.tm_hour = static_cast<int>(time.hours().count());
    out.tm_min = static_cast<int>(time.minutes().count());
    out.tm_sec = static_cast<int>(time.seconds().count());
    out.tm_wday = static_cast<int>(weekday(day).c_encoding());
    return out;
}

std::int64_t fromLocalTime(std::tm t) {
    using namespace std::chrono;
    const year_month first = year(t.tm_year + 1900) / month(1) + months(t.tm_mon);
    const local_seconds local = local_days(first / 1) + days(t.tm_mday - 1) + hours(t.tm_hour) + minutes(t.tm_min) + seconds(t.tm_sec);
    // As elsewhere: the earlier of two, and for a time that is skipped, as if it were not.
    const auto info = currentZone().get_info(local);
    return (local.time_since_epoch() - info.first.offset).count();
}

std::string zoneAbbreviation(std::int64_t instant) {
    return currentZone().get_info(std::chrono::sys_seconds(std::chrono::seconds(instant))).abbrev;
}
#else
// A compiler without it can build the application, but not run it in another time zone.
bool setTimeZone(const std::string&) { return false; }
std::tm localTime(std::int64_t instant) {
    const __time64_t t = instant;
    std::tm out{};
    _localtime64_s(&out, &t);
    return out;
}
std::int64_t fromLocalTime(std::tm local) {
    local.tm_isdst = -1;
    return _mktime64(&local);
}
std::string zoneAbbreviation(std::int64_t) { return ""; }
#endif

void makePrivateDirectory(const std::string& directory) {
    // Below the user's profile, Windows already keeps other users out. Elsewhere, the rights
    // are taken from whoever is not this user.
    const auto path = toPath(directory);
    const bool existed = std::filesystem::exists(path);
    std::error_code error;
    std::filesystem::create_directories(path, error);
    if (!std::filesystem::is_directory(path)) throw std::runtime_error("Cannot create " + directory + ".");
    const std::string home = homeDirectory();
    if (existed || directory.compare(0, home.size(), home) == 0) return;
    const std::string icacls = variable(L"SystemRoot") + "\\System32\\icacls.exe";
    if (runProgram({icacls, directory, "/inheritance:r", "/grant:r", userName() + ":(OI)(CI)F"}).status != 0) {
        throw std::runtime_error("Cannot close " + directory + " to other users.");
    }
}

void writePrivateFile(const std::string& file, const std::string& data, bool replace) {
    const std::wstring name = wide(replace ? file + ".new" : file);
    const HANDLE h = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, replace ? CREATE_ALWAYS : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) fail("Cannot create " + file);
    bool ok = true;
    for (size_t sent = 0; ok && sent < data.size();) {
        DWORD n = 0;
        ok = WriteFile(h, data.data() + sent, static_cast<DWORD>(std::min<size_t>(data.size() - sent, 1 << 20)), &n, nullptr) && n > 0;
        sent += n;
    }
    ok = FlushFileBuffers(h) && ok;
    CloseHandle(h);
    if (!ok || (replace && !MoveFileExW(name.c_str(), wide(file).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))) {
        const DWORD error = GetLastError();
        DeleteFileW(name.c_str());
        SetLastError(error);
        fail("Cannot write " + file);
    }
}

struct FileLock::Handle { HANDLE h = INVALID_HANDLE_VALUE; bool held = false; };
FileLock::FileLock(const std::string& file) : handle(new Handle) {
    handle->h = CreateFileW(wide(file).c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle->h == INVALID_HANDLE_VALUE) fail("Cannot use " + file);
}
FileLock::~FileLock() { CloseHandle(handle->h); }
bool FileLock::lock(bool shared, bool wait) {
    OVERLAPPED at{};
    if (handle->held) UnlockFileEx(handle->h, 0, 1, 0, &at);
    handle->held = LockFileEx(handle->h, (shared ? 0 : LOCKFILE_EXCLUSIVE_LOCK) | (wait ? 0 : LOCKFILE_FAIL_IMMEDIATELY), 0, 1, 0, &at) != 0;
    return handle->held;
}

Finished runProgram(const std::vector<std::string>& command, const std::string& logFile) {
    SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE reading = nullptr, writing = nullptr;
    if (logFile.empty()) {
        if (!CreatePipe(&reading, &writing, &inherited, 0)) fail("Cannot start " + command[0]);
        SetHandleInformation(reading, HANDLE_FLAG_INHERIT, 0);
    } else {
        writing = CreateFileW(wide(logFile).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (writing == INVALID_HANDLE_VALUE) fail("Cannot write " + logFile);
    }
    CloseHandleLater closeReading{reading};
    const HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_EXISTING, 0, nullptr);

    std::wstring line;
    for (const auto& a : command) line += (line.empty() ? L"" : L" ") + quotedArgument(wide(a));
    // The environment without what is meant for the other database.
    std::wstring environment;
    wchar_t* all = GetEnvironmentStringsW();
    for (const wchar_t* v = all; *v; v += wcslen(v) + 1) {
        const std::wstring entry = v;
        bool skip = false;
        for (const wchar_t* name : {L"PGHOST=", L"PGPORT=", L"PGUSER=", L"PGDATABASE=", L"PGDATA=", L"PGOPTIONS=", L"PGPASSWORD=", L"PGSERVICE=", L"DATABASE_URL="}) {
            skip = skip || _wcsnicmp(entry.c_str(), name, wcslen(name)) == 0;
        }
        if (!skip) environment += entry + L'\0';
    }
    FreeEnvironmentStringsW(all);
    environment += L'\0';

    STARTUPINFOW start{};
    start.cb = sizeof start;
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = nothing;
    start.hStdOutput = start.hStdError = writing;
    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(wide(command[0]).c_str(), &line[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                                        &environment[0], nullptr, &start, &process);
    const DWORD error = GetLastError();
    CloseHandle(writing);
    CloseHandle(nothing);
    SetLastError(error);
    if (!started) fail("Cannot start " + command[0]);
    CloseHandle(process.hThread);
    CloseHandleLater closeProcess{process.hProcess};

    Finished out;
    if (logFile.empty()) {
        char buffer[4096];
        DWORD n = 0;
        while (ReadFile(reading, buffer, sizeof buffer, &n, nullptr) && n > 0) out.output.append(buffer, n);
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD status = 0;
    GetExitCodeProcess(process.hProcess, &status);
    out.status = static_cast<int>(status);
    return out;
}

std::string executable(const std::string& name) { return name + ".exe"; }

std::vector<std::string> postgresDirectories() {
    std::vector<std::string> out;
    for (const wchar_t* base : {L"ProgramFiles", L"ProgramW6432"}) {
        const std::string root = variable(base);
        if (root.empty()) continue;
        std::error_code error;
        for (const auto& version : std::filesystem::directory_iterator(toPath(root + "/PostgreSQL"), error)) {
            out.push_back(narrow((version.path() / L"bin").generic_wstring()));
        }
    }
    std::istringstream in(variable(L"PATH"));
    for (std::string p; std::getline(in, p, ';');) if (p.size() > 2 && p[1] == ':') out.push_back(p);
    return out;
}

bool hasPeerLogin() { return false; }

bool inputIsTerminal() {
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
}
bool outputIsTerminal() {
    DWORD mode;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
}
bool canDrawOnScreen() { return inputIsTerminal() && outputIsTerminal(); }

void prepareConsole() {
    setvbuf(stdout, nullptr, _IOFBF, 1 << 16);  // or characters could arrive in pieces, which the console does not join
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(out, &mode)) SetConsoleMode(out, mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
}

bool readLine(std::string& line) {
    std::cout << std::flush;
    if (!inputIsTerminal()) {
        if (!std::getline(std::cin, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }
    // Not through the C library, which loses everything that is not ASCII.
    std::wstring all;
    while (all.empty() || all.back() != L'\n') {
        wchar_t buffer[256];
        DWORD n = 0;
        if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buffer, 256, &n, nullptr) || n == 0) return false;
        all.append(buffer, n);
    }
    line.clear();
    if (all[0] == 26) return false;  // Ctrl-Z
    while (!all.empty() && (all.back() == L'\n' || all.back() == L'\r')) all.pop_back();
    line = narrow(all);
    return true;
}

void showTyping(bool on) {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(in, &mode)) SetConsoleMode(in, on ? mode | ENABLE_ECHO_INPUT : mode & ~ENABLE_ECHO_INPUT);
}

int characterWidth(char32_t c) {
    // Characters that combine with the one before take no room, those of East Asia two columns.
    if ((c >= 0x300 && c <= 0x36F) || c == 0x200B || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F)) return 0;
    const bool wideOne = (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
                         (c >= 0xFE30 && c <= 0xFE6F) || (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1FAFF) ||
                         (c >= 0x20000 && c <= 0x3FFFD);
    return wideOne ? 2 : 1;
}

struct RawConsole::State { DWORD input = 0; std::pair<int, int> size; };
RawConsole::RawConsole() : state(new State) { GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &state->input); }
RawConsole::~RawConsole() = default;

void RawConsole::enter() {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    FlushConsoleInputBuffer(in);
    // Keys and the mouse arrive as the same sequences as on other systems.
    SetConsoleMode(in, ENABLE_VIRTUAL_TERMINAL_INPUT | ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);
    state->size = size();
}

void RawConsole::leave() {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    FlushConsoleInputBuffer(in);
    SetConsoleMode(in, state->input);
}

std::pair<int, int> RawConsole::size() {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info)) return {0, 0};
    return {info.srWindow.Bottom - info.srWindow.Top + 1, info.srWindow.Right - info.srWindow.Left + 1};
}

RawConsole::Wait RawConsole::wait(int milliseconds) {
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    const ULONGLONG end = GetTickCount64() + milliseconds;
    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (WaitForSingleObject(in, now >= end ? 0 : static_cast<DWORD>(end - now)) != WAIT_OBJECT_0) return Wait::Nothing;
        // Some events carry no text: those are taken away, or reading would wait for a key.
        INPUT_RECORD record;
        DWORD n = 0;
        if (!PeekConsoleInputW(in, &record, 1, &n) || n == 0) continue;
        if (record.EventType == KEY_EVENT && record.Event.KeyEvent.bKeyDown && record.Event.KeyEvent.uChar.UnicodeChar) return Wait::Input;
        ReadConsoleInputW(in, &record, 1, &n);
        if (record.EventType == WINDOW_BUFFER_SIZE_EVENT && size() != state->size) {
            state->size = size();
            return Wait::Resized;
        }
    }
}

std::string RawConsole::read() {
    wchar_t buffer[128];
    DWORD n = 0;
    if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buffer, 128, &n, nullptr)) return "";
    return narrow(std::wstring(buffer, n));
}

void forbidCoreDumps() {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // no report with the contents of memory
}

static HANDLE stopEvent = nullptr, parent = nullptr;
static BOOL WINAPI onControl(DWORD) {
    SetEvent(stopEvent);
    Sleep(10000);  // Windows ends the process when this returns; it should end by itself before
    return TRUE;
}

/// The program that started this one, to be waited for.
static HANDLE openParent() {
    CloseHandleLater all{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
    PROCESSENTRY32W p{};
    p.dwSize = sizeof p;
    for (BOOL more = Process32FirstW(all.h, &p); more; more = Process32NextW(all.h, &p)) {
        if (p.th32ProcessID == GetCurrentProcessId()) return OpenProcess(SYNCHRONIZE, FALSE, p.th32ParentProcessID);
    }
    return nullptr;
}

void prepareToStop(bool endWithParent) {
    if (endWithParent) parent = openParent();
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(onControl, TRUE);
}
void waitForStop() {
    const HANDLE either[] = {stopEvent, parent};
    WaitForMultipleObjects(parent ? 2 : 1, either, FALSE, INFINITE);
}
void cancelWaitForStop() { SetEvent(stopEvent); }

}  // namespace platform

#endif
