#include "LocalPostgres.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "Crypto.h"
#include "Database.h"
#include "Platform.h"
#include "Schedule.h"

namespace {

bool exists(const std::string& file) {
    std::error_code error;
    return std::filesystem::exists(platform::toPath(file), error);
}

std::string inQuotes(const std::string& s) {  // for connection strings and postgresql.conf alike
    std::string out = "'";
    for (char c : s) { if (c == '\'' || c == '\\') out += '\\'; out += c; }
    return out + "'";
}

std::string firstLine(const std::string& file) {
    std::ifstream in(platform::toPath(file));
    std::string line;
    std::getline(in, line);
    return line;
}

}  // namespace

LocalPostgres::LocalPostgres(std::string d, std::string n, int p) : directory(std::move(d)), name(std::move(n)), port(p) {}

bool LocalPostgres::exists() const { return ::exists(path(".ready")); }

void LocalPostgres::failed(const std::string& what) const { throw UserError(what + " See " + path(".log") + "."); }

/// The directory with initdb and pg_ctl. An existing database needs its own major version.
std::string LocalPostgres::programs() const {
    const std::string version = ::exists(path("/PG_VERSION")) ? firstLine(path("/PG_VERSION")) : "";
    std::string best;
    int bestVersion = 0;
    for (const auto& place : platform::postgresDirectories()) {
        const std::string initdb = place + "/" + platform::executable("initdb");
        if (!::exists(initdb) || !::exists(place + "/" + platform::executable("pg_ctl"))) continue;
        std::string said;
        try { said = platform::runProgram({initdb, "--version"}).output; } catch (const std::exception&) { continue; }
        const size_t digit = said.find_first_of("0123456789");
        const int major = digit == std::string::npos ? 0 : std::atoi(said.c_str() + digit);
        if (!version.empty() ? std::to_string(major) == version : major > bestVersion) {
            best = place;
            bestVersion = major;
        }
    }
    if (!best.empty()) return best;
    if (!version.empty()) throw UserError("The database in " + path("") + " needs PostgreSQL " + version + ", which is not installed on this machine any more.");
    throw UserError("PostgreSQL is not installed on this machine, but its programs are needed (on Debian and Ubuntu: sudo apt install postgresql; "
                    "on Windows: the installer from postgresql.org).");
}

/// Runs a program of PostgreSQL. Its messages go to the log.
int LocalPostgres::run(const std::string& program, const std::vector<std::string>& arguments) const {
    std::vector<std::string> command{programs() + "/" + platform::executable(program)};
    command.insert(command.end(), arguments.begin(), arguments.end());
    return platform::runProgram(command, path(".log")).status;
}

std::string LocalPostgres::socketDirectory() const {
    const std::string dir = directory + "/run";
    if (dir.size() + std::strlen("/.s.PGSQL.5432") > 100) throw UserError("The path " + dir + " is too long for a database. Set a shorter database_path.");
    platform::makePrivateDirectory(dir);
    return dir;
}

/// Who can connect. Written each time, since a restored copy may be in another place or
/// belong to another user. What is added to postgresql.conf is kept.
void LocalPostgres::writeSettings() const {
    std::string settings = "max_connections = " + std::string(port ? "100" : "20\nshared_buffers = '16MB'") + "\nlog_min_error_statement = panic\n";
    if (port) {
        settings += "port = " + std::to_string(port) + "\npassword_encryption = 'scram-sha-256'\n";
        if (platform::hasPeerLogin()) settings += "unix_socket_directories = ''\n";
    } else {
        // The owner inside is the same for every user name, so that the files can be restored
        // for a user with another one.
        settings += "listen_addresses = ''\nport = 5432\nunix_socket_directories = " + inQuotes(socketDirectory()) + "\nunix_socket_permissions = 0700\n";
        platform::writePrivateFile(path("/pg_hba.conf"), "local all all peer map=owner\n", true);
        platform::writePrivateFile(path("/pg_ident.conf"), "owner \"" + platform::userName() + "\" \"" + name + "\"\n", true);
    }
    platform::writePrivateFile(path("/postgresql.auto.conf"), settings, true);
}

void LocalPostgres::create() {
    if (exists()) return;
    if (platform::runsAsRoot()) throw UserError("PostgreSQL does not run as root. Use an ordinary user account.");
    platform::makePrivateDirectory(directory);
    // Anything here is from an attempt that did not finish, and holds nothing yet.
    if (::exists(path(""))) throw UserError(path("") + " is incomplete. Move it away and try again. See " + path(".log") + ".");
    std::vector<std::string> arguments{"-D", path(""), "-U", name, "-E", "UTF8", "--locale=C", "--data-checksums"};
    if (port) {
        platform::writePrivateFile(path(".password"), randomToken() + "\n", true);
        arguments.insert(arguments.end(), {"--auth=scram-sha-256", "--pwfile=" + path(".password")});
    } else {
        arguments.insert(arguments.end(), {"--auth-local=peer", "--auth-host=reject"});
    }
    if (run("initdb", arguments) != 0) failed("The database could not be created.");
    start();
    try {
        Database maintenance(address("postgres", name, port ? firstLine(path(".password")) : ""));
        maintenance.execute("CREATE DATABASE \"" + name + "\"");
    } catch (const std::exception&) {
        stop();
        throw;
    }
    stop();
    platform::writePrivateFile(path(".ready"), "The database is complete.\n", true);
}

bool LocalPostgres::running() const { return run("pg_ctl", {"-D", path(""), "status"}) == 0; }

void LocalPostgres::start() {
    if (running()) return;
    writeSettings();
    std::error_code ignored;
    std::filesystem::remove(platform::toPath(path("/postmaster.opts")), ignored);
    if (run("pg_ctl", {"-w", "-t", "60", "-D", path(""), "-l", path(".log"), "start"}) != 0) {
        failed("The database in " + path("") + " does not start." + (port ? " Port " + std::to_string(port) + " may be in use: another can be set as database_port." : ""));
    }
}

void LocalPostgres::stop() { run("pg_ctl", {"-w", "-D", path(""), "-m", "fast", "stop"}); }

std::string LocalPostgres::address(const std::string& database, const std::string& user, const std::string& password) const {
    return "host=" + inQuotes(port ? "127.0.0.1" : socketDirectory()) + " port=" + std::to_string(port ? port : 5432) + " dbname=" + inQuotes(database) +
           " options='' user=" + inQuotes(user) + (password.empty() ? "" : " password=" + inQuotes(password));
}

std::string LocalPostgres::url() const { return address(name, name, port ? firstLine(path(".password")) : ""); }
std::string LocalPostgres::urlFor(const std::string& user, const std::string& password) const { return address(name, user, password); }
