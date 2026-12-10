#ifndef NOTESSTORE_H
#define NOTESSTORE_H

#include <memory>
#include <string>

#include "LocalPostgres.h"
#include "Notes.h"
#include "Platform.h"

/// The administrator's machine: the private key and a private PostgreSQL that holds the
/// notes, both in ~/.quanta/serene unless the configuration says otherwise. That PostgreSQL has no
/// network address (on Windows, one that only this machine can reach, and a password),
/// accepts only this user, and runs only while the application does.
class NotesStore {
public:
    /// Created if needed and closed to other users.
    static std::string directory();
    static bool isHere();  ///< whether this is the administrator's machine

    /// Makes the database and the key, or keeps those that are there.
    static void create(const std::string& passphrase, const std::string& administrator);
    static std::string administrator();  ///< whose notes they are: the account they sign in with

    NotesStore();   ///< starts the database if it is not running
    ~NotesStore();  ///< stops it if nobody else is using it
    NotesStore(const NotesStore&) = delete;
    NotesStore& operator=(const NotesStore&) = delete;

    const KeyPair& keys() const { return pair; }
    NotesArchive& archive() { return *notes; }

private:
    KeyPair pair;
    LocalPostgres server;
    std::unique_ptr<platform::FileLock> use;  ///< locked by everyone who uses the database
    std::unique_ptr<Database> local;
    std::unique_ptr<NotesArchive> notes;
};

#endif
