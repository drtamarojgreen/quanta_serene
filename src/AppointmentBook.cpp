#include "AppointmentBook.h"

#include <algorithm>

#include "Text.h"

namespace {

constexpr int kMostOccurrences = 104;

std::string ref(int id) { return "#" + std::to_string(id); }

struct Row {
    std::string status;
    Instant start, end;
    int series, index;  ///< series 0 = not recurring
};

Row load(Database::Transaction& tx, int id) {
    Result r = tx.query(R"(SELECT status, series_id, series_index, extract(epoch FROM starts_at)::bigint AS s,
                           extract(epoch FROM ends_at)::bigint AS e FROM schedule_entries WHERE id = $1 AND kind = 'appointment' AND administrator_id = $2)", {id, tx.administrator()});
    if (r.rows() == 0) throw UserError("There is no appointment " + ref(id) + ".");
    return {r.text(0, "status"), r.integer(0, "s"), r.integer(0, "e"), static_cast<int>(r.integer(0, "series_id")),
            static_cast<int>(r.integer(0, "series_index"))};
}

Row loadRecurring(Database::Transaction& tx, int id) {
    Row row = load(tx, id);
    if (!row.series) throw UserError(ref(id) + " is not a recurring appointment. To make it one: repeat " + std::to_string(id) + " weekly 8");
    return row;
}

/// Adds an appointment for the same client, with the same title, length and request text.
int copyAppointment(Database::Transaction& tx, int from, Instant start, const std::string& status) {
    return tx.query(R"(
        INSERT INTO schedule_entries (kind, status, starts_at, ends_at, title, client_name, client_phone, client_email, callback_time, message, origin,
                                      administrator_id, client_id)
        SELECT 'appointment', $2, to_timestamp($3::bigint), to_timestamp($3::bigint) + (ends_at - starts_at), title, client_name,
               client_phone, client_email, callback_time, message, 'Staff', administrator_id, client_id
        FROM schedule_entries WHERE id = $1 RETURNING id)", {from, status, start}).integer(0, "id");
}

struct Pattern {
    Frequency frequency;
    Instant anchor;
    int anchorIndex;
    Instant at(int index) const {
        return localInstant(step(localDate(anchor), frequency, index - anchorIndex), minuteOfDay(anchor));
    }
};

Pattern loadPattern(Database::Transaction& tx, int series) {
    Result r = tx.query("SELECT frequency, anchor_index, extract(epoch FROM anchor_at)::bigint AS a FROM appointment_series WHERE id = $1", {series});
    return {*parseFrequency(r.text(0, "frequency")), r.integer(0, "a"), static_cast<int>(r.integer(0, "anchor_index"))};
}

SeriesChange generate(Database::Transaction& tx, const Settings& s, int from, int series, int index, const Limit& limit, const std::string& actor) {
    Pattern pattern = loadPattern(tx, series);
    Row source = load(tx, from);
    SeriesChange out;
    for (int added = 0, tries = 0; tries < 5000; ++index, ++tries) {
        Instant start = pattern.at(index);
        if (limit.until ? *limit.until < localDate(start) : added == limit.count) break;
        // "Daily" means every day that is open.
        if (start <= nowInstant() || (pattern.frequency.unit == 'd' && s.on(localDate(start)).empty())) continue;
        if (++added > kMostOccurrences) {
            throw UserError("That would add more than " + std::to_string(kMostOccurrences) + " appointments. Choose an earlier end, and extend it later.");
        }
        int blocker = blockedBy(tx, start, start + source.end - source.start);
        int id = copyAppointment(tx, from, start, blocker ? "pending" : "confirmed");
        tx.query("UPDATE schedule_entries SET series_id = $2, series_index = $3 WHERE id = $1", {id, series, index});
        addHistory(tx, id, actor, "Added as a " + pattern.frequency.label() + " appointment" + (blocker ? ". The time is taken by " + ref(blocker) : ""));
        if (!blocker) out.emailed = queueEmail(tx, id, "confirmed");
        (blocker ? out.blocked : out.done).push_back({id, start, blocker});
    }
    if (out.done.empty() && out.blocked.empty()) throw UserError("No appointment falls before that end.");
    return out;
}

/// The entries that "this and following" covers.
std::vector<std::pair<int, Row>> following(Database::Transaction& tx, const Row& from) {
    Result r = tx.query(R"(SELECT id FROM schedule_entries WHERE series_id = $1 AND series_index >= $2
                           AND status IN ('pending', 'confirmed') AND ends_at > now() ORDER BY series_index)", {from.series, from.index});
    std::vector<std::pair<int, Row>> out;
    for (int i = 0; i < r.rows(); ++i) out.push_back({static_cast<int>(r.integer(i, "id")), load(tx, r.integer(i, "id"))});
    return out;
}

std::vector<Entry> inOrder(Database& db, const std::string& sql, const std::vector<Param>& params) {
    Result r = db.query(sql, params);
    std::vector<int> ids;
    for (int i = 0; i < r.rows(); ++i) ids.push_back(r.integer(i, "id"));
    auto found = findEntries(db, ids);
    std::vector<Entry> out;
    for (int id : ids) if (found.count(id)) out.push_back(found[id]);
    return out;
}

}  // namespace

std::string Frequency::label() const {
    const char* unitName = unit == 'd' ? "day" : unit == 'w' ? "week" : "month";
    if (count == 1) return unit == 'd' ? "daily" : std::string(unitName) + "ly";
    return "every-" + std::to_string(count) + "-" + unitName + "s";
}

std::optional<Frequency> parseFrequency(const std::string& raw) {
    std::string text = lower(raw);
    if (text == "daily") return Frequency{1, 'd'};
    if (text == "weekly") return Frequency{1, 'w'};
    if (text == "biweekly") return Frequency{2, 'w'};
    if (text == "monthly") return Frequency{1, 'm'};
    if (text.size() < 2 || text.size() > 3 || text[0] == '0' || text.find_first_not_of("0123456789") != text.size() - 1 ||
        std::string("dwm").find(text.back()) == std::string::npos) return std::nullopt;
    return Frequency{std::stoi(text), text.back()};
}

Date step(const Date& from, const Frequency& f, int times) {
    int n = f.count * times;
    if (f.unit != 'm') return addDays(from, f.unit == 'w' ? 7 * n : n);
    int month = from.year * 12 + from.month - 1 + n, nth = (from.day - 1) / 7;
    Date first{month / 12, month % 12 + 1, 1};
    Date d = addDays(first, (weekday(from) - weekday(first) + 7) % 7 + 7 * nth);
    return d.month == first.month ? d : addDays(d, -7);
}

Booked bookAppointment(Database& db, const NewAppointment& a, const std::string& actor) {
    if (a.start <= nowInstant()) throw UserError("Choose a time in the future.");
    if (a.name.empty()) throw UserError("Give the client's name.");
    Instant end = a.start + loadSettings(db).appointmentMinutes * 60;
    Database::Transaction tx(db);
    lockSchedule(tx);
    if (int blocker = blockedBy(tx, a.start, end)) throw TimeTaken(a.start, blocker);
    Booked out;
    out.id = tx.query(R"(
        INSERT INTO schedule_entries (kind, status, starts_at, ends_at, title, client_name, client_phone, client_email, origin, administrator_id, client_id)
        VALUES ('appointment', 'confirmed', to_timestamp($1::bigint), to_timestamp($2::bigint), $3, $4, $5, $6, 'Staff', $7, $8) RETURNING id)",
        {a.start, end, a.title, a.name, a.phone, a.email, db.administrator, clientFor(tx, a.name, a.phone, a.email)}).integer(0, "id");
    addHistory(tx, out.id, actor, "Booked");
    out.emailed = queueEmail(tx, out.id, "confirmed");
    tx.commit();
    return out;
}

SeriesChange repeatAppointment(Database& db, int id, const Frequency& f, const Limit& limit, const std::string& actor) {
    Settings s = loadSettings(db);
    Database::Transaction tx(db);
    lockSchedule(tx);
    Row row = load(tx, id);
    if (row.series) throw UserError(ref(id) + " already repeats. To add more: extend " + std::to_string(id) + " 8");
    if (row.status == "pending") throw UserError("Confirm " + ref(id) + " first.");
    if (row.status != "confirmed" && row.status != "completed") throw UserError(ref(id) + " is " + row.status + ".");
    int series = tx.query("INSERT INTO appointment_series (frequency, anchor_at, administrator_id) VALUES ($1, to_timestamp($2::bigint), $3) RETURNING id",
                          {f.code(), row.start, db.administrator}).integer(0, "id");
    tx.query("UPDATE schedule_entries SET series_id = $2, series_index = 0 WHERE id = $1", {id, series});
    addHistory(tx, id, actor, "Made a " + f.label() + " appointment");
    SeriesChange out = generate(tx, s, id, series, 1, limit, actor);
    tx.commit();
    return out;
}

SeriesChange extendSeries(Database& db, int id, const Limit& limit, const std::string& actor) {
    Settings s = loadSettings(db);
    Database::Transaction tx(db);
    lockSchedule(tx);
    Row row = loadRecurring(tx, id);
    int last = tx.query("SELECT max(series_index) AS i FROM schedule_entries WHERE series_id = $1", {row.series}).integer(0, "i");
    SeriesChange out = generate(tx, s, id, row.series, last + 1, limit, actor);
    tx.commit();
    return out;
}

SeriesChange moveSeries(Database& db, int id, Instant start, const std::string& actor) {
    if (start <= nowInstant()) throw UserError("Choose a time in the future.");
    Database::Transaction tx(db);
    lockSchedule(tx);
    Row first = loadRecurring(tx, id);
    auto entries = following(tx, first);
    if (entries.empty() || entries[0].first != id) throw UserError(ref(id) + " is over or " + first.status + ", so it cannot be moved.");
    Pattern pattern{loadPattern(tx, first.series).frequency, start, first.index};

    // An occurrence that has to stay may itself be in the way of another one, so this
    // repeats until the ones still moving all fit.
    std::vector<Occurrence> moving, staying;
    for (const auto& e : entries) moving.push_back({e.first, pattern.at(e.second.index), 0});
    auto length = [&](int which) {
        for (const auto& e : entries) if (e.first == which) return e.second.end - e.second.start;
        return Instant(0);
    };
    for (bool changed = true; changed;) {
        changed = false;
        std::vector<int> ids;
        for (const auto& m : moving) ids.push_back(m.id);
        for (auto it = moving.begin(); it != moving.end();) {
            it->blocker = blockedBy(tx, it->start, it->start + length(it->id), ids);
            if (!it->blocker) { ++it; continue; }
            if (it->id == id) throw TimeTaken(start, it->blocker);
            staying.push_back(*it);
            it = moving.erase(it);
            changed = true;
        }
    }
    SeriesChange out;
    for (const auto& m : moving) {
        tx.query("UPDATE schedule_entries SET starts_at = to_timestamp($2::bigint), ends_at = to_timestamp($2::bigint) + (ends_at - starts_at) WHERE id = $1",
                 {m.id, m.start});
        addHistory(tx, m.id, actor, "Moved to " + formatDateTime(m.start) + " with the rest of the series");
        out.emailed = queueEmail(tx, m.id, "moved");
    }
    tx.query("UPDATE appointment_series SET anchor_at = to_timestamp($2::bigint), anchor_index = $3 WHERE id = $1", {first.series, start, first.index});
    out.done = moving;
    out.blocked = staying;
    std::sort(out.blocked.begin(), out.blocked.end(), [](const Occurrence& a, const Occurrence& b) { return a.start < b.start; });
    tx.commit();
    return out;
}

int cancelSeries(Database& db, int id, const std::string& actor) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    Row first = loadRecurring(tx, id);
    auto entries = following(tx, first);
    if (entries.empty()) throw UserError("Nothing is left of that series.");
    for (const auto& e : entries) {
        tx.query("UPDATE schedule_entries SET status = 'cancelled' WHERE id = $1", {e.first});
        addHistory(tx, e.first, actor, "Cancelled with the rest of the series");
    }
    tx.commit();
    return static_cast<int>(entries.size());
}

std::vector<SeriesSummary> listSeries(Database& db) {
    const std::string sql = R"(
        SELECT DISTINCT ON (series_id) id, count(*) OVER (PARTITION BY series_id) AS remaining,
               extract(epoch FROM max(starts_at) OVER (PARTITION BY series_id))::bigint AS last
        FROM schedule_entries WHERE series_id IS NOT NULL AND administrator_id = $1 AND status IN ('pending', 'confirmed') AND ends_at > now()
        ORDER BY series_id, starts_at)";
    Result r = db.query(sql, {db.administrator});
    std::vector<int> ids;
    for (int i = 0; i < r.rows(); ++i) ids.push_back(r.integer(i, "id"));
    auto found = findEntries(db, ids);
    std::vector<SeriesSummary> out;
    for (int i = 0; i < r.rows(); ++i) out.push_back({found[ids[i]], static_cast<int>(r.integer(i, "remaining")), r.integer(i, "last")});
    std::sort(out.begin(), out.end(), [](const SeriesSummary& a, const SeriesSummary& b) { return a.next.start < b.next.start; });
    return out;
}

std::vector<Entry> seriesOf(Database& db, int id) {
    { Database::Transaction tx(db); loadRecurring(tx, id); }
    return inOrder(db, "SELECT id FROM schedule_entries WHERE series_id = (SELECT series_id FROM schedule_entries WHERE id = $1) ORDER BY starts_at, id", {id});
}

std::vector<Entry> appointmentsToComplete(Database& db) {
    return inOrder(db, "SELECT id FROM schedule_entries WHERE kind = 'appointment' AND status = 'confirmed' AND ends_at <= now() "
                       "AND administrator_id = $1 ORDER BY starts_at, id", {db.administrator});
}

void completeAppointment(Database& db, int id, const std::string& actor) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    Row row = load(tx, id);
    if (row.status == "pending") throw UserError(ref(id) + " was never confirmed.");
    if (row.status != "confirmed") throw UserError(ref(id) + " is already " + row.status + ".");
    if (row.start > nowInstant()) throw UserError(ref(id) + " has not started yet: it is on " + formatDateTime(row.start) + ".");
    tx.query("UPDATE schedule_entries SET status = 'completed' WHERE id = $1", {id});
    addHistory(tx, id, actor, "Completed");
    tx.commit();
}

Booked bookFollowUp(Database& db, int id, Instant start, const std::string& actor) {
    if (start <= nowInstant()) throw UserError("Choose a time in the future.");
    Database::Transaction tx(db);
    lockSchedule(tx);
    Row row = load(tx, id);
    if (row.status != "completed") throw UserError("Follow-ups are for completed appointments. First: complete " + std::to_string(id));
    if (int blocker = blockedBy(tx, start, start + row.end - row.start)) throw TimeTaken(start, blocker);
    Booked out;
    out.id = copyAppointment(tx, id, start, "confirmed");
    tx.query("UPDATE schedule_entries SET follow_up_of = $2 WHERE id = $1", {out.id, id});
    addHistory(tx, out.id, actor, "Booked as a follow-up of " + ref(id));
    addHistory(tx, id, actor, "Booked the follow-up " + ref(out.id));
    out.emailed = queueEmail(tx, out.id, "confirmed");
    tx.commit();
    return out;
}

std::vector<Entry> followUpsOf(Database& db, int id) {
    return inOrder(db, "SELECT id FROM schedule_entries WHERE follow_up_of = $1 ORDER BY starts_at, id", {id});
}

static void checkClient(Database::Transaction& tx, int id) {
    if (tx.query("SELECT 1 FROM clients WHERE id = $1 AND administrator_id = $2", {id, tx.administrator()}).rows() == 0) {
        throw UserError("There is no client " + clientNumber(id) + ".");
    }
}

std::vector<Entry> appointmentsOf(Database& db, int clientId) {
    return inOrder(db, "SELECT id FROM schedule_entries WHERE administrator_id = $2 AND client_id = $1 ORDER BY starts_at DESC, id DESC", {clientId, db.administrator});
}

Booked bookForClient(Database& db, int clientId, Instant start, const std::string& title, const std::string& actor) {
    if (start <= nowInstant()) throw UserError("Choose a time in the future.");
    const auto client = findClient(db, clientId);
    if (!client) throw UserError("There is no client " + clientNumber(clientId) + ".");
    const Instant end = start + loadSettings(db).appointmentMinutes * 60;
    Database::Transaction tx(db);
    lockSchedule(tx);
    checkClient(tx, clientId);
    if (int blocker = blockedBy(tx, start, end)) throw TimeTaken(start, blocker);
    Result last = tx.query("SELECT id FROM schedule_entries WHERE client_id = $1 AND status = 'completed' ORDER BY starts_at DESC LIMIT 1", {clientId});
    Booked out;
    out.id = tx.query(R"(
        INSERT INTO schedule_entries (kind, status, starts_at, ends_at, title, client_name, client_phone, client_email, origin, administrator_id,
                                      client_id, follow_up_of)
        VALUES ('appointment', 'confirmed', to_timestamp($1::bigint), to_timestamp($2::bigint), $3, $4, $5, $6, 'Staff', $7, $8, $9) RETURNING id)",
        {start, end, title, client->name, client->phone, client->email, db.administrator, clientId,
         last.rows() ? Param(last.integer(0, "id")) : Param(nullptr)}).integer(0, "id");
    addHistory(tx, out.id, actor, "Booked for client " + clientNumber(clientId) + (last.rows() ? " as a follow-up of " + ref(last.integer(0, "id")) : ""));
    out.emailed = queueEmail(tx, out.id, "confirmed");
    tx.commit();
    return out;
}

int joinClients(Database& db, int keep, int other, const std::string& actor) {
    if (keep == other) throw UserError("Both belong to client " + clientNumber(keep) + " already.");
    Database::Transaction tx(db);
    lockSchedule(tx);
    checkClient(tx, keep);
    checkClient(tx, other);
    Result moved = tx.query("UPDATE schedule_entries SET client_id = $1 WHERE client_id = $2 RETURNING id", {keep, other});
    tx.query("DELETE FROM clients WHERE id = $1", {other});
    for (int i = 0; i < moved.rows(); ++i) addHistory(tx, moved.integer(i, "id"), actor, "Client " + clientNumber(other) + " is now " + clientNumber(keep));
    tx.commit();
    return moved.rows();
}

int separateClient(Database& db, int id, const std::string& actor) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    load(tx, id);
    const int client = tx.query("SELECT client_id FROM schedule_entries WHERE id = $1", {id}).integer(0, "client_id");
    if (tx.query("SELECT 1 FROM schedule_entries WHERE client_id = $1 AND id <> $2", {client, id}).rows() == 0) {
        throw UserError(ref(id) + " is the only appointment of client " + clientNumber(client) + ".");
    }
    const int added = tx.query("INSERT INTO clients (administrator_id) VALUES ($1) RETURNING id", {db.administrator}).integer(0, "id");
    tx.query("UPDATE schedule_entries SET client_id = $2 WHERE id = $1", {id, added});
    addHistory(tx, id, actor, "Moved from client " + clientNumber(client) + " to a new one, " + clientNumber(added));
    tx.commit();
    return added;
}
