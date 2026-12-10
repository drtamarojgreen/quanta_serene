#include "Notes.h"

#include <algorithm>

#include "CalendarSync.h"
#include "Json.h"
#include "Text.h"

bool isAdministrator(Database& server) {
    Result r = server.query("SELECT pg_has_role(current_user, oid, 'USAGE') AS ok FROM pg_roles WHERE rolname = 'quantaserene_admin'");
    return r.rows() && r.boolean(0, "ok");
}

void checkCanAddNote(Database& server, int id) {
    const std::string ref = "#" + std::to_string(id);
    Result r = server.query("SELECT status, starts_at <= now() AS started, extract(epoch FROM starts_at)::bigint AS s "
                            "FROM schedule_entries WHERE id = $1 AND kind = 'appointment' AND administrator_id = $2", {id, server.administrator});
    if (r.rows() == 0) throw UserError("There is no appointment " + ref + ".");
    const std::string status = r.text(0, "status");
    if (status == "completed" || (status == "confirmed" && r.boolean(0, "started"))) return;
    if (status == "confirmed") throw UserError(ref + " has not started yet: it is on " + formatDateTime(r.integer(0, "s")) + ".");
    throw UserError(ref + " is " + status + ". Notes are for appointments that are taking place or completed.");
}

NotesArchive::NotesArchive(Database& local, const std::string& certificate) : local(local), certificate(certificate) {
    local.query("CREATE TABLE IF NOT EXISTS notes (id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY, entry_id integer NOT NULL, sealed bytea NOT NULL)");
    local.query("CREATE INDEX IF NOT EXISTS notes_entry ON notes (entry_id)");
    local.query("CREATE TABLE IF NOT EXISTS access_log (id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY, sealed bytea NOT NULL)");
}

void NotesArchive::add(Database& server, int id, NoteSection section, const std::string& raw, const std::string& author) {
    if (raw.size() > kLongestNote) throw UserError("The note is too long. Divide it into several.");
    const std::string text = cleanText(raw, kLongestNote);
    if (text.empty()) throw UserError("The note is empty.");
    checkCanAddNote(server, id);
    Result e = server.query("SELECT client_name, client_id, extract(epoch FROM starts_at)::bigint AS s FROM schedule_entries WHERE id = $1", {id});
    // Who, when and whose are as private as the text, so they are sealed along with it.
    JsonValue j = JsonValue::object();
    j["at"] = static_cast<long long>(nowInstant());
    j["author"] = author;
    j["client"] = e.text(0, "client_name");
    j["client_number"] = static_cast<int>(e.integer(0, "client_id"));
    j["appointment"] = static_cast<long long>(e.integer(0, "s"));
    j["entry"] = id;
    j["section"] = section == NoteSection::Interventions ? "interventions" : "general";
    j["text"] = text;
    local.query("INSERT INTO notes (entry_id, sealed) VALUES ($1, $2::bytea)", {id, toHex(seal(certificate, j.serialize()))});
}

std::vector<Note> NotesArchive::read(const std::vector<int>& entryIds, const PrivateKey& key) {
    Result r = local.query("SELECT entry_id, sealed FROM notes WHERE entry_id = ANY($1::int[])", {idArray(entryIds)});
    std::vector<Note> out;
    for (int i = 0; i < r.rows(); ++i) {
        Note n;
        n.entryId = r.integer(i, "entry_id");
        try {
            const JsonValue j = JsonValue::parseStrict(key.open(fromHex(r.text(i, "sealed"))));
            n.at = static_cast<Instant>(j["at"].get_number());
            n.appointment = static_cast<Instant>(j["appointment"].get_number());
            n.author = j["author"].get_string();
            n.client = j["client"].get_string();
            n.section = j["section"].get_string() == "interventions" ? NoteSection::Interventions : NoteSection::General;
            n.text = j["text"].get_string();
            if (j["entry"].get_int() != n.entryId) n.text += "\n[Written for appointment #" + std::to_string(j["entry"].get_int()) + ", not this one]";
        } catch (const std::exception& e) {
            n.text = std::string("[This note cannot be opened. ") + e.what() + "]";
        }
        out.push_back(n);
    }
    std::stable_sort(out.begin(), out.end(), [](const Note& a, const Note& b) { return a.at < b.at; });
    return out;
}

int NotesArchive::size() { return local.query("SELECT count(*) AS n FROM notes").integer(0, "n"); }

void NotesArchive::record(const std::string& who, const std::string& what, int entryId) {
    JsonValue j = JsonValue::object();
    j["at"] = static_cast<long long>(nowInstant());
    j["who"] = who;
    j["what"] = what;
    j["entry"] = entryId;
    local.query("INSERT INTO access_log (sealed) VALUES ($1::bytea)", {toHex(seal(certificate, j.serialize()))});
}

std::vector<AccessRecord> NotesArchive::accessLog(const PrivateKey& key) {
    Result r = local.query("SELECT sealed FROM access_log ORDER BY id DESC LIMIT 2000");
    std::vector<AccessRecord> out;
    for (int i = 0; i < r.rows(); ++i) {
        AccessRecord a;
        try {
            const JsonValue j = JsonValue::parseStrict(key.open(fromHex(r.text(i, "sealed"))));
            a = {static_cast<Instant>(j["at"].get_number()), j["who"].get_string(), j["what"].get_string(), j["entry"].get_int()};
        } catch (const std::exception&) {
            a.what = "[This record cannot be opened]";
        }
        out.push_back(a);
    }
    return out;
}
