#ifndef PLATFORM_H
#define PLATFORM_H

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

/// Everything that is done differently on Windows and on Linux or macOS. The rest of the
/// application uses only this and standard C++. Implemented in PlatformPosix.cpp and
/// PlatformWindows.cpp. All text is UTF-8, also in paths.
namespace platform {

// ------------------------------------------------------------ the user and the machine

std::string userName();
std::string homeDirectory();
std::string programDirectory();   ///< where the running program is
std::string systemConfigDirectory();
bool runsAsRoot();                ///< for which PostgreSQL refuses to work
std::filesystem::path toPath(const std::string& utf8);

// ------------------------------------------------------------------------------- time

/// Makes an IANA name such as America/New_York the local time zone. False if unknown.
bool setTimeZone(const std::string& name);
std::tm localTime(std::int64_t instant);
std::int64_t fromLocalTime(std::tm local);  ///< fields out of range are carried over
std::string zoneAbbreviation(std::int64_t instant);

// ------------------------------------------------------------------------------ files

/// Creates a directory, with those above it, that only this user can enter; or makes sure
/// that an existing one is like that. Throws if it belongs to somebody else.
void makePrivateDirectory(const std::string& directory);

/// Writes a file that only this user can read. It is complete and on disk under its name, or
/// not there at all. Without `replace`, an existing file is an error.
void writePrivateFile(const std::string& file, const std::string& data, bool replace);

/// A lock between processes, on a file that is created if necessary. Released when the
/// object or the process ends.
class FileLock {
public:
    explicit FileLock(const std::string& file);
    ~FileLock();
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    /// Replaces the lock held before. Without `wait`, false if somebody else is in the way.
    bool lock(bool shared, bool wait);

private:
    struct Handle;
    std::unique_ptr<Handle> handle;
};

// -------------------------------------------------------------------------- programs

struct Finished { int status = -1; std::string output; };
/// Runs a program to its end, without a shell and without the PG... settings of the
/// environment. What it prints is returned, or added to `logFile` if one is given.
Finished runProgram(const std::vector<std::string>& command, const std::string& logFile = "");
std::string executable(const std::string& name);  ///< with .exe where programs are called so
std::vector<std::string> postgresDirectories();   ///< where initdb might be
/// Whether PostgreSQL can recognise the user of the machine by itself. Otherwise the private
/// database uses a password.
bool hasPeerLogin();

// -------------------------------------------------------------------------- terminal

bool inputIsTerminal();
bool outputIsTerminal();
bool canDrawOnScreen();     ///< whether a full-screen menu is possible
void prepareConsole();      ///< UTF-8 and control sequences
bool readLine(std::string& line);  ///< from standard input. False at its end
void showTyping(bool on);   ///< off while a password is entered
int characterWidth(char32_t c);

/// The terminal while it is used for a full screen: keys arrive one by one, and are not shown.
class RawConsole {
public:
    RawConsole();
    ~RawConsole();
    void enter();
    void leave();
    static std::pair<int, int> size();  ///< rows and columns, or 0 and 0
    enum class Wait { Input, Nothing, Resized };
    Wait wait(int milliseconds);
    std::string read();  ///< empty at the end of input

private:
    struct State;
    std::unique_ptr<State> state;
};

// ------------------------------------------------------------------------ the process

void forbidCoreDumps();
/// For a server: call before starting threads. After that, waitForStop() returns when the
/// process is asked to end, or after cancelWaitForStop().
void prepareToStop(bool endWithParent);
void waitForStop();
void cancelWaitForStop();

}  // namespace platform

#endif
