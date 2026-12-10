#include "StaffSchedule.h"

#include <set>


/// Entries of the schedule that is worked on; the rest of the condition follows.
static std::string select(const Database& db) {
    static const std::string sql = R"(
    SELECT x.*, (SELECT frequency FROM appointment_series f WHERE f.id = x.series_id) AS frequency,
           (SELECT count(*) FROM schedule_entries c WHERE c.client_id = x.client_id) AS client_appointments, extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e,
           CASE WHEN feed_time_changed AND feed_starts_at <> starts_at THEN extract(epoch FROM feed_starts_at)::bigint END AS site_time,
           id IN (SELECT unnest(ARRAY[a_id, b_id]) FROM schedule_conflicts WHERE NOT both_requests) AS in_conflict,
           id IN (SELECT unnest(ARRAY[a_id, b_id]) FROM schedule_conflicts WHERE both_requests) AS contested
    FROM schedule_entries x WHERE administrator_id = )";
    return sql + std::to_string(db.administrator) + " AND ";
}

static std::vector<Entry> entries(const Result& r) {
    std::vector<Entry> out;
    for (int i = 0; i < r.rows(); ++i) {
        Entry e;
        e.id = r.integer(i, "id");
        e.appointment = r.text(i, "kind") == "appointment";
        e.status = r.text(i, "status");
        e.title = r.text(i, "title");
        e.name = r.text(i, "client_name");
        e.phone = r.text(i, "client_phone");
        e.email = r.text(i, "client_email");
        e.callbackTime = r.text(i, "callback_time");
        e.notes = r.text(i, "message");
        e.origin = r.text(i, "origin");
        e.uid = r.text(i, "source_uid");
        e.start = r.integer(i, "s");
        e.end = r.integer(i, "e");
        e.frequency = r.text(i, "frequency");
        e.clientId = r.integer(i, "client_id");
        e.clientAppointments = r.integer(i, "client_appointments");
        e.followUpOf = r.integer(i, "follow_up_of");
        e.missing = r.boolean(i, "feed_missing");
        e.siteTime = r.integer(i, "site_time");
        e.conflict = r.boolean(i, "in_conflict");
        e.contested = r.boolean(i, "contested");
        out.push_back(e);
    }
    return out;
}

std::vector<Entry> mergedSchedule(Database& db, Instant from, Instant to) {
    auto all = entries(db.query(select(db) + R"(status IN ('pending', 'confirmed', 'completed')
          AND tstzrange(starts_at, ends_at) && tstzrange(to_timestamp($1::bigint), to_timestamp($2::bigint))
        ORDER BY starts_at, ends_at, id)", {from, to}));
    std::vector<Entry> out;
    std::set<std::string> seen;
    for (auto& e : all) {
        std::string same = e.uid + "\n" + std::to_string(e.start) + "\n" + std::to_string(e.end);
        if (e.appointment || seen.insert(same).second) out.push_back(std::move(e));
    }
    return out;
}

std::vector<Entry> pendingRequests(Database& db) {
    return entries(db.query(select(db) + "kind = 'appointment' AND status = 'pending' AND ends_at > now() ORDER BY created_at, id"));
}

std::optional<Entry> findEntry(Database& db, int id) {
    auto found = entries(db.query(select(db) + "id = $1", {id}));
    return found.empty() ? std::nullopt : std::optional<Entry>(found[0]);
}

std::map<int, Entry> findEntries(Database& db, const std::vector<int>& ids) {
    std::map<int, Entry> out;
    for (auto& e : entries(db.query(select(db) + "id = ANY($1::int[])", {idArray(ids)}))) out[e.id] = e;
    return out;
}

std::vector<HistoryLine> entryHistory(Database& db, int id) {
    Result r = db.query("SELECT extract(epoch FROM at)::bigint AS at, actor, message FROM entry_history WHERE entry_id = $1 ORDER BY id", {id});
    std::vector<HistoryLine> out;
    for (int i = 0; i < r.rows(); ++i) out.push_back({r.integer(i, "at"), r.text(i, "actor"), r.text(i, "message")});
    return out;
}

std::vector<Entry> overlapping(Database& db, int id) {
    return entries(db.query(select(db) + R"(id IN (SELECT CASE WHEN a_id = $1 THEN b_id ELSE a_id END FROM schedule_conflicts WHERE a_id = $1 OR b_id = $1)
        ORDER BY starts_at, id)", {id}));
}

static std::string statusOf(Database::Transaction& tx, int id) {
    Result r = tx.query("SELECT status FROM schedule_entries WHERE id = $1 AND kind = 'appointment' AND administrator_id = $2", {id, tx.administrator()});
    if (r.rows() == 0) throw UserError("There is no appointment #" + std::to_string(id) + ".");
    return r.text(0, "status");
}

bool confirmAppointment(Database& db, int id, const std::string& actor, std::optional<Instant> start) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    std::string status = statusOf(tx, id);
    if (status != "pending") throw UserError("Appointment #" + std::to_string(id) + " is already " + status + ".");
    if (start) {
        if (*start <= nowInstant()) throw UserError("Choose a time in the future.");
        Result t = tx.query("SELECT extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e FROM schedule_entries WHERE id = $1", {id});
        Instant old = t.integer(0, "s"), end = *start + t.integer(0, "e") - old;
        if (*start != old) {
            if (int blocker = blockedBy(tx, *start, end, {id})) throw TimeTaken(*start, blocker);
            tx.query("UPDATE schedule_entries SET starts_at = to_timestamp($2::bigint), ends_at = to_timestamp($3::bigint) WHERE id = $1", {id, *start, end});
            addHistory(tx, id, actor, "Moved from " + formatDateTime(old) + " to " + formatDateTime(*start));
        }
    }
    // Another pending request for the same time does not block this one: staff are
    // choosing between them.
    Result blockers = tx.query(R"(
        SELECT o.id FROM schedule_conflicts c
        JOIN schedule_entries o ON o.id = CASE WHEN c.a_id = $1 THEN c.b_id ELSE c.a_id END
        WHERE (c.a_id = $1 OR c.b_id = $1) AND o.status = 'confirmed' ORDER BY o.id)", {id});
    if (blockers.rows()) {
        std::string other = blockers.text(0, "id");
        throw UserError("#" + std::to_string(id) + " overlaps #" + other + ". Move or decline it, or accept the overlap with: allow " +
                        std::to_string(id) + " " + other);
    }
    tx.query("UPDATE schedule_entries SET status = 'confirmed' WHERE id = $1", {id});
    addHistory(tx, id, actor, "Confirmed");
    bool email = queueEmail(tx, id, "confirmed");
    tx.commit();
    return email;
}

std::vector<Entry> unsentEmails(Database& db) {
    return entries(db.query(select(db) + R"(status IN ('pending', 'confirmed') AND ends_at > now()
        AND id IN (SELECT entry_id FROM client_emails WHERE state = 'failed') ORDER BY starts_at, id)"));
}

void markClientTold(Database& db, int id, const std::string& actor) {
    Database::Transaction tx(db);
    Result r = tx.query("UPDATE client_emails SET state = 'sent' WHERE entry_id = $1 AND state = 'failed'", {id});
    if (r.affected() == 0) throw UserError("#" + std::to_string(id) + " has no unsent email.");
    addHistory(tx, id, actor, "Told the client");
    tx.commit();
}

void reopenAppointment(Database& db, int id, const std::string& actor) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    std::string status = statusOf(tx, id);
    if (status != "declined" && status != "cancelled" && status != "completed") throw UserError("Appointment #" + std::to_string(id) + " is " + status + ", not closed.");
    tx.query("UPDATE schedule_entries SET status = $2 WHERE id = $1", {id, status == "completed" ? "confirmed" : "pending"});
    addHistory(tx, id, actor, "Reopened");
    tx.commit();
}

/// Writes one content line, folded at 75 bytes without splitting a character.
static void icsLine(std::string& out, const std::string& name, const std::string& value) {
    std::string line = name + ":";
    for (char c : value) {
        if (c == '\n') line += "\\n";
        else if (c == '\\' || c == ';' || c == ',') { line += '\\'; line += c; }
        else line += c;
    }
    size_t width = 0;
    for (size_t i = 0; i < line.size();) {
        size_t n = 1;
        while (i + n < line.size() && (static_cast<unsigned char>(line[i + n]) & 0xC0) == 0x80) ++n;
        if (width + n > 74) { out += "\r\n "; width = 1; }
        out.append(line, i, n);
        width += n;
        i += n;
    }
    out += "\r\n";
}

std::string exportIcs(const std::vector<Entry>& list) {
    std::string out = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//QuantaSerene//Merged schedule//EN\r\n";
    for (const auto& e : list) {
        out += "BEGIN:VEVENT\r\n";
        icsLine(out, "UID", "entry-" + std::to_string(e.id) + "@quantaserene");
        out += "DTSTAMP:" + utcStamp(nowInstant()) + "\r\nDTSTART:" + utcStamp(e.start) + "\r\nDTEND:" + utcStamp(e.end) + "\r\n";
        out += e.status == "pending" ? "STATUS:TENTATIVE\r\n" : "STATUS:CONFIRMED\r\n";
        std::string label = !e.name.empty() ? e.name : !e.title.empty() ? e.title : "Busy";
        icsLine(out, "SUMMARY", e.appointment ? "Appointment: " + label : e.title.empty() ? "Busy" : e.title);
        std::string details = "Source: " + e.origin;
        if (!e.phone.empty()) details += "\nPhone: " + e.phone;
        if (!e.email.empty()) details += "\nEmail: " + e.email;
        if (!e.notes.empty()) details += "\n" + e.notes;
        icsLine(out, "DESCRIPTION", details);
        out += "END:VEVENT\r\n";
    }
    return out + "END:VCALENDAR\r\n";
}

std::string clientNumber(int id) { return "C" + std::to_string(id); }

static std::vector<Client> clients(Database& db, const std::string& search, int only) {
    Result r = db.query(R"(
        SELECT (array_agg(client_name ORDER BY id DESC))[1] AS name, (array_agg(client_phone ORDER BY (client_phone <> '') DESC, id DESC))[1] AS client_phone,
               (array_agg(client_email ORDER BY (client_email <> '') DESC, id DESC))[1] AS client_email, client_id, count(*) AS appointments,
               (array_agg(id ORDER BY starts_at DESC))[1] AS latest,
               extract(epoch FROM max(starts_at) FILTER (WHERE status IN ('confirmed', 'completed') AND starts_at <= now()))::bigint AS last,
               extract(epoch FROM min(starts_at) FILTER (WHERE status = 'confirmed' AND starts_at > now()))::bigint AS next
        FROM schedule_entries
        WHERE administrator_id = $1 AND client_id IN (
                  SELECT client_id FROM schedule_entries
                  WHERE administrator_id = $1 AND strpos(lower(client_name || ' ' || client_phone || ' ' || client_email || ' C' || client_id), lower($2)) > 0)
          AND ($3::int = 0 OR client_id = $3)
        GROUP BY client_id ORDER BY lower(max(client_name)), client_id LIMIT 1000)", {db.administrator, search, only});
    std::vector<Client> out;
    for (int i = 0; i < r.rows(); ++i) {
        out.push_back({static_cast<int>(r.integer(i, "client_id")), r.text(i, "name"), r.text(i, "client_phone"), r.text(i, "client_email"), static_cast<int>(r.integer(i, "appointments")),
                       static_cast<int>(r.integer(i, "latest")), r.integer(i, "last"), r.integer(i, "next")});
    }
    return out;
}

std::vector<Client> findClients(Database& db, const std::string& search) { return clients(db, search, 0); }

std::optional<Client> findClient(Database& db, int id) {
    auto found = clients(db, "", id);
    return found.empty() ? std::nullopt : std::optional<Client>(found[0]);
}
