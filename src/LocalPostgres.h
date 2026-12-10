#ifndef LOCALPOSTGRES_H
#define LOCALPOSTGRES_H

#include <string>
#include <vector>

/// A PostgreSQL that the application creates and starts by itself, in a directory that only
/// this user can enter. An installed and running PostgreSQL is not touched: only its
/// programs are used.
class LocalPostgres {
public:
    /// Everything is in `directory`, named after `name`, which is also the database. With
    /// port 0 it has no network address, and the machine itself says who the user is.
    /// Otherwise it listens on this machine only, and its owner has a password.
    LocalPostgres(std::string directory, std::string name, int port);

    bool exists() const;   ///< whether it was created completely
    void create();         ///< leaves it stopped
    bool running() const;
    void start();          ///< if it is not running
    void stop();
    std::string url() const;  ///< for signing in as its owner
    /// An address for somebody else, for a database with a port.
    std::string urlFor(const std::string& user, const std::string& password) const;

private:
    std::string directory, name;
    int port;
    std::string path(const std::string& ending) const { return directory + "/" + name + ending; }
    std::string programs() const;
    int run(const std::string& program, const std::vector<std::string>& arguments) const;
    void writeSettings() const;
    std::string address(const std::string& database, const std::string& user, const std::string& password) const;
    std::string socketDirectory() const;
    [[noreturn]] void failed(const std::string& what) const;
};

#endif
