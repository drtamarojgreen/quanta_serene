#ifndef NOTES_H
#define NOTES_H

#include <string>
#include <vector>

#include "Database.h"
#include "Schedule.h"
#include "Sealing.h"

// Notes about appointments. Only administrators write and read them, and only on the
// administrator's machine, where they are kept in a database of their own. They never
// reach the scheduling server.

enum class NoteSection { General, Interventions };

struct Note {
    int entryId = 0;
    NoteSection section = NoteSection::General;
    Instant at = 0, appointment = 0;
    std::string author, client, text;
};

struct AccessRecord { Instant at = 0; std::string who, what; int entryId = 0; };

/// Whether the database account belongs to an administrator.
bool isAdministrator(Database& server);

/// Notes can be written from the moment an appointment starts. Throws UserError if not yet.
void checkCanAddNote(Database& server, int entryId);

/// The administrator's collection. Except for the number of the appointment, everything in
/// it is encrypted. Notes and the record of access can be added to, not changed.
class NotesArchive {
public:
    static constexpr size_t kLongestNote = 200000;  ///< bytes

    NotesArchive(Database& local, const std::string& certificate);

    /// Adds a note about an appointment on the server. Throws UserError if it is empty or
    /// too long; never shortens it.
    void add(Database& server, int entryId, NoteSection section, const std::string& text, const std::string& author);
    /// The notes about these appointments, in the order they were written.
    std::vector<Note> read(const std::vector<int>& entryIds, const PrivateKey& key);
    int size();

    /// Records who did what with the notes. Does not need the passphrase, so that failed
    /// attempts are recorded too.
    void record(const std::string& who, const std::string& what, int entryId = 0);
    std::vector<AccessRecord> accessLog(const PrivateKey& key);  ///< newest first

private:
    Database& local;
    std::string certificate;
};

#endif
