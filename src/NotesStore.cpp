#include "NotesStore.h"

#include <filesystem>
#include <fstream>
#include <iterator>

#include "Config.h"

namespace {

std::string path(const std::string& name) { return NotesStore::directory() + "/" + name; }
bool exists(const std::string& file) {
    std::error_code error;
    return std::filesystem::exists(platform::toPath(file), error);
}

std::string readFile(const std::string& file) {
    std::ifstream in(platform::toPath(file), std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && s.empty()) throw UserError("Cannot read " + file + ".");
    return s;
}

/// Held while the database is started or stopped.
struct Starting {
    platform::FileLock file{path("lock")};
    Starting() { if (!file.lock(false, true)) throw UserError("Cannot use " + path("lock") + "."); }
};

/// Without a network address where the system allows it.
LocalPostgres database() { return LocalPostgres(NotesStore::directory(), "notes", platform::hasPeerLogin() ? 0 : config().databasePort + 1); }

}  // namespace

std::string NotesStore::directory() {
    const std::string dir = config().databaseDirectory();
    platform::makePrivateDirectory(dir);
    return dir;
}

std::string NotesStore::administrator() {
    std::ifstream in(platform::toPath(path("administrator")));
    std::string name;
    std::getline(in, name);
    return name;
}

bool NotesStore::isHere() { return exists(path("notes.key")) && exists(path("notes.crt")); }

void NotesStore::create(const std::string& passphrase, const std::string& administrator) {
    if (platform::runsAsRoot()) throw UserError("PostgreSQL does not run as root. Use an ordinary user account on the administrator's machine.");
    Starting lock;
    database().create();
    if (!isHere()) {
        const KeyPair pair = makeKeyPair(passphrase);
        platform::writePrivateFile(path("administrator"), administrator + "\n", true);
        platform::writePrivateFile(path("notes.key"), pair.privateKey, true);
        platform::writePrivateFile(path("notes.crt"), pair.certificate, true);
    }
}

NotesStore::NotesStore() : server(database()) {
    if (!isHere()) throw UserError("This is not the administrator's machine.");
    pair = {readFile(path("notes.crt")), readFile(path("notes.key"))};
    {
        Starting lock;
        server.start();
        use.reset(new platform::FileLock(path("in-use")));
        if (!use->lock(true, true)) throw UserError("Cannot use " + path("in-use") + ".");
    }
    local.reset(new Database(server.url()));
    notes.reset(new NotesArchive(*local, pair.certificate));
}

NotesStore::~NotesStore() {
    notes.reset();
    local.reset();
    try {
        Starting lock;
        if (use->lock(false, false)) server.stop();
    } catch (const std::exception&) {
        // It stays running, unreachable for anyone else, and is found again next time.
    }
}
