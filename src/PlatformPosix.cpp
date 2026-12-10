#ifndef _WIN32

#include "Platform.h"

#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include <cerrno>
#include <clocale>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace platform {

namespace {
[[noreturn]] void fail(const std::string& what) { throw std::runtime_error(what + ": " + std::strerror(errno)); }
}  // namespace

std::string userName() {
    const passwd* p = getpwuid(geteuid());
    if (!p) throw std::runtime_error("This user account has no name.");
    return p->pw_name;
}

std::string homeDirectory() {
    const char* home = std::getenv("HOME");
    const passwd* p = home && *home ? nullptr : getpwuid(geteuid());
    const std::string out = home && *home ? home : p ? p->pw_dir : "";
    if (out.empty()) throw std::runtime_error("This user account has no home directory.");
    return out;
}

std::string programDirectory() {
#ifdef __linux__
    std::error_code error;
    const auto program = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? "" : program.parent_path().string();
#else
    return "";
#endif
}

std::string systemConfigDirectory() { return "/etc"; }
bool runsAsRoot() { return geteuid() == 0; }
std::filesystem::path toPath(const std::string& utf8) { return utf8; }

bool setTimeZone(const std::string& zone) {
    struct stat st{};
    if (zone.empty() || zone[0] == '/' || zone.find("..") != std::string::npos ||
        stat(("/usr/share/zoneinfo/" + zone).c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    setenv("TZ", zone.c_str(), 1);
    tzset();
    return true;
}

std::tm localTime(std::int64_t instant) {
    const std::time_t t = static_cast<std::time_t>(instant);
    std::tm out{};
    localtime_r(&t, &out);
    return out;
}

std::int64_t fromLocalTime(std::tm local) {
    local.tm_isdst = -1;
    return static_cast<std::int64_t>(std::mktime(&local));
}

std::string zoneAbbreviation(std::int64_t instant) {
    const std::tm tm = localTime(instant);
    char buf[40];
    return std::string(buf, std::strftime(buf, sizeof buf, "%Z", &tm));
}

void makePrivateDirectory(const std::string& directory) {
    for (size_t slash = directory.find('/', 1);; slash = directory.find('/', slash + 1)) {
        const std::string part = directory.substr(0, slash);
        if (mkdir(part.c_str(), 0700) != 0 && errno != EEXIST) fail("Cannot create " + part);
        if (slash == std::string::npos) break;
    }
    struct stat st{};
    if (stat(directory.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) throw std::runtime_error(directory + " is not a directory.");
    if (st.st_uid != geteuid()) throw std::runtime_error(directory + " belongs to another user.");
    if ((st.st_mode & 077) && chmod(directory.c_str(), 0700) != 0) fail("Cannot close " + directory + " to other users");
}

void writePrivateFile(const std::string& file, const std::string& data, bool replace) {
    const std::string name = replace ? file + ".new" : file;
    if (replace) unlink(name.c_str());
    const int fd = open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) fail("Cannot create " + file);
    bool ok = true;
    for (size_t sent = 0; ok && sent < data.size();) {
        const ssize_t n = write(fd, data.data() + sent, data.size() - sent);
        ok = n > 0;
        if (ok) sent += n;
    }
    ok = fsync(fd) == 0 && ok;
    ok = close(fd) == 0 && ok;
    if (!ok || (replace && rename(name.c_str(), file.c_str()) != 0)) {
        unlink(name.c_str());
        fail("Cannot write " + file);
    }
}

struct FileLock::Handle { int fd = -1; };
FileLock::FileLock(const std::string& file) : handle(new Handle) {
    handle->fd = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (handle->fd < 0) fail("Cannot use " + file);
}
FileLock::~FileLock() { close(handle->fd); }
bool FileLock::lock(bool shared, bool wait) {
    int result;
    do result = flock(handle->fd, (shared ? LOCK_SH : LOCK_EX) | (wait ? 0 : LOCK_NB)); while (result != 0 && errno == EINTR);
    return result == 0;
}

Finished runProgram(const std::vector<std::string>& command, const std::string& logFile) {
    int ends[2] = {-1, -1};
    if (logFile.empty() && pipe(ends) != 0) fail("Cannot start " + command[0]);
    if (logFile.empty()) for (int e : ends) fcntl(e, F_SETFD, FD_CLOEXEC);
    const pid_t pid = fork();
    if (pid < 0) fail("Cannot start " + command[0]);
    if (pid == 0) {
        const int out = logFile.empty() ? ends[1] : open(logFile.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0600), in = open("/dev/null", O_RDONLY);
        dup2(in, 0);
        dup2(out, 1);
        dup2(out, 2);
        for (const char* name : {"PGHOST", "PGPORT", "PGUSER", "PGDATABASE", "PGDATA", "PGOPTIONS", "PGPASSWORD", "PGSERVICE", "DATABASE_URL"}) unsetenv(name);
        std::vector<char*> args;
        for (const auto& a : command) args.push_back(const_cast<char*>(a.c_str()));
        args.push_back(nullptr);
        if (chdir("/") != 0) _exit(126);
        execv(args[0], args.data());
        _exit(127);
    }
    Finished out;
    if (logFile.empty()) {
        close(ends[1]);
        char buffer[4096];
        ssize_t n;
        while ((n = read(ends[0], buffer, sizeof buffer)) > 0 || (n < 0 && errno == EINTR)) if (n > 0) out.output.append(buffer, n);
        close(ends[0]);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    out.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return out;
}

std::string executable(const std::string& name) { return name; }

std::vector<std::string> postgresDirectories() {
    std::vector<std::string> out;
    for (const char* pattern : {"/usr/lib/postgresql/*/bin", "/usr/pgsql-*/bin", "/opt/homebrew/opt/postgresql*/bin", "/usr/local/opt/postgresql*/bin",
                                "/Library/PostgreSQL/*/bin"}) {
        glob_t found{};
        if (glob(pattern, 0, nullptr, &found) == 0) for (size_t i = 0; i < found.gl_pathc; ++i) out.push_back(found.gl_pathv[i]);
        globfree(&found);
    }
    std::istringstream in(std::getenv("PATH") ? std::getenv("PATH") : "");
    for (std::string p; std::getline(in, p, ':');) if (!p.empty() && p[0] == '/') out.push_back(p);
    return out;
}

bool hasPeerLogin() { return true; }

bool inputIsTerminal() { return isatty(STDIN_FILENO); }
bool outputIsTerminal() { return isatty(STDOUT_FILENO); }
bool canDrawOnScreen() {
    const char* term = std::getenv("TERM");
    return inputIsTerminal() && outputIsTerminal() && term && *term && std::strcmp(term, "dumb") != 0;
}

void prepareConsole() {
    // Only for the width of characters; names and dates do not depend on it.
    if (!setlocale(LC_CTYPE, "") || MB_CUR_MAX == 1) setlocale(LC_CTYPE, "C.UTF-8");
}

bool readLine(std::string& line) {
    if (std::getline(std::cin, line)) return true;
    if (inputIsTerminal()) std::cin.clear();  // Ctrl-D ends one answer, not all reading for good
    return false;
}

void showTyping(bool on) {
    termios t{};
    if (!inputIsTerminal() || tcgetattr(STDIN_FILENO, &t) != 0) return;
    if (on) t.c_lflag |= ECHO; else t.c_lflag &= ~ECHO;
    tcsetattr(STDIN_FILENO, TCSANOW, &t);
}

int characterWidth(char32_t c) {
    const int w = wcwidth(static_cast<wchar_t>(c));
    return w < 0 ? 1 : w;
}

struct RawConsole::State { termios original{}; };
static void onResize(int) {}  // only has to interrupt poll()

RawConsole::RawConsole() : state(new State) { tcgetattr(STDIN_FILENO, &state->original); }
RawConsole::~RawConsole() = default;

void RawConsole::enter() {
    struct sigaction action{};
    action.sa_handler = onResize;
    sigaction(SIGWINCH, &action, nullptr);
    termios raw = state->original;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);  // Ctrl-C arrives as a key, so the terminal is always restored
    raw.c_iflag &= ~(ICRNL | IXON);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
}

void RawConsole::leave() {
    signal(SIGWINCH, SIG_DFL);  // or a resize would look like the end of the input to whoever reads a line
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &state->original);
}

std::pair<int, int> RawConsole::size() {
    winsize size{};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) != 0) return {0, 0};
    return {size.ws_row, size.ws_col};
}

RawConsole::Wait RawConsole::wait(int milliseconds) {
    pollfd p{STDIN_FILENO, POLLIN, 0};
    const int ready = poll(&p, 1, milliseconds);
    return ready > 0 ? Wait::Input : ready == 0 ? Wait::Nothing : Wait::Resized;
}

std::string RawConsole::read() {
    char buffer[256];
    const ssize_t n = ::read(STDIN_FILENO, buffer, sizeof buffer);
    return n > 0 ? std::string(buffer, n) : "";
}

void forbidCoreDumps() {
    const rlimit none{0, 0};
    setrlimit(RLIMIT_CORE, &none);
}

static sigset_t stopSignals() {
    sigset_t s;
    sigemptyset(&s);
    sigaddset(&s, SIGINT);
    sigaddset(&s, SIGTERM);
    return s;
}

void prepareToStop(bool endWithParent) {
    // Signals are taken by the one thread that waits for them, so ending runs ordinary code.
    const sigset_t s = stopSignals();
    pthread_sigmask(SIG_BLOCK, &s, nullptr);
    signal(SIGPIPE, SIG_IGN);
#ifdef __linux__
    if (endWithParent) prctl(PR_SET_PDEATHSIG, SIGTERM);
#else
    (void)endWithParent;
#endif
}

void waitForStop() {
    const sigset_t s = stopSignals();
    int received;
    sigwait(&s, &received);
}

// To the process: whichever thread waits receives it, also if it only starts to wait later.
void cancelWaitForStop() { kill(getpid(), SIGTERM); }

}  // namespace platform

#endif
