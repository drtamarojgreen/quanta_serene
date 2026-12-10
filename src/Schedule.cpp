#include "Schedule.h"

#include <algorithm>

#include "Text.h"

Settings loadSettings(Database& db) {
    const int administrator = db.administrator;
    Settings s;
    Result r = db.query("SELECT * FROM settings, administrators a WHERE a.id = $1", {administrator});
    if (r.rows() == 0) throw DatabaseError("There is no schedule yet. Add one as described in db/quantaserene.sql.");
    s.timeZone = r.text(0, "time_zone");
    s.name = r.text(0, "name");
    s.emailEnabled = r.boolean(0, "email_enabled");
    s.appointmentMinutes = r.integer(0, "appointment_minutes");
    s.minNoticeMinutes = r.integer(0, "min_notice_minutes");
    s.horizonDays = r.integer(0, "horizon_days");
    Result h = db.query("SELECT * FROM business_hours WHERE administrator_id = $1 ORDER BY weekday, opens_minute", {administrator});
    for (int i = 0; i < h.rows(); ++i) {
        s.hours[h.integer(i, "weekday")].push_back({static_cast<int>(h.integer(i, "opens_minute")), static_cast<int>(h.integer(i, "closes_minute"))});
    }
    Result x = db.query("SELECT day::text AS day, opens_minute, closes_minute FROM special_hours WHERE administrator_id = $1 ORDER BY day, opens_minute", {administrator});
    for (int i = 0; i < x.rows(); ++i) {
        auto& day = s.special[*parseDate(x.text(i, "day"))];
        if (!x.isNull(i, "opens_minute")) day.push_back({static_cast<int>(x.integer(i, "opens_minute")), static_cast<int>(x.integer(i, "closes_minute"))});
    }
    return s;
}

const std::vector<Settings::Hours>& Settings::on(const Date& day) const {
    static const std::vector<Hours> closed;
    auto own = special.find(day);
    if (own != special.end()) return own->second;
    auto usual = hours.find(weekday(day));
    return usual == hours.end() ? closed : usual->second;
}

bool withinHours(const Settings& s, Instant start, Instant end) {
    Date day = localDate(start);
    for (const auto& h : s.on(day)) if (start >= localInstant(day, h.opens) && end <= localInstant(day, h.closes)) return true;
    return false;
}

void lockSchedule(Database::Transaction& tx) { tx.query("SELECT pg_advisory_xact_lock(7182818284)"); }

int clientFor(Database::Transaction& tx, const std::string& name, const std::string& phone, const std::string& email) {
    std::string digits;
    for (char c : phone) if (c >= '0' && c <= '9') digits += c;
    Result r = tx.query(R"(
        SELECT client_id, count(*) OVER () AS candidates FROM (
            SELECT DISTINCT client_id FROM schedule_entries
            WHERE administrator_id = $1 AND client_id IS NOT NULL AND $2 <> '' AND lower(client_name) = lower($2)
              AND (($3 = '' AND $4 = '') OR ($3 <> '' AND regexp_replace(client_phone, '[^0-9]', '', 'g') = $3)
                   OR ($4 <> '' AND lower(client_email) = lower($4)))) c ORDER BY client_id)", {tx.administrator(), name, digits, email});
    if (r.rows() && (r.integer(0, "candidates") == 1 || !digits.empty() || !email.empty())) return r.integer(0, "client_id");
    return tx.query("INSERT INTO clients (administrator_id) VALUES ($1) RETURNING id", {tx.administrator()}).integer(0, "id");
}

void addHistory(Database::Transaction& tx, int entryId, const std::string& actor, const std::string& message) {
    tx.query("INSERT INTO entry_history (entry_id, actor, message) VALUES ($1, $2, $3)", {entryId, actor, message});
}

std::string idArray(const std::vector<int>& ids) {
    std::string list = "{";
    for (int id : ids) list += (list.size() > 1 ? "," : "") + std::to_string(id);
    return list + "}";
}

std::map<int, std::vector<AlternateTime>> alternateTimes(Database& db, const std::vector<int>& ids) {
    std::map<int, std::vector<AlternateTime>> out;
    if (ids.empty()) return out;
    Result r = db.query(R"(
        SELECT a.entry_id, extract(epoch FROM a.starts_at)::bigint AS s, extract(epoch FROM e.ends_at - e.starts_at)::bigint AS length,
               a.starts_at > now() AND NOT EXISTS (
                   SELECT 1 FROM schedule_entries o WHERE o.status = 'confirmed' AND o.id <> e.id AND o.administrator_id = e.administrator_id
                     AND tstzrange(o.starts_at, o.ends_at) && tstzrange(a.starts_at, a.starts_at + (e.ends_at - e.starts_at))) AS open
        FROM alternate_times a JOIN schedule_entries e ON e.id = a.entry_id
        WHERE a.entry_id = ANY($1::int[]) AND a.starts_at <> e.starts_at ORDER BY a.entry_id, a.position)", {idArray(ids)});
    if (r.rows() == 0) return out;
    Settings settings = loadSettings(db);
    for (int i = 0; i < r.rows(); ++i) {
        Instant start = r.integer(i, "s");
        out[r.integer(i, "entry_id")].push_back({start, r.boolean(i, "open") && withinHours(settings, start, start + r.integer(i, "length"))});
    }
    return out;
}

void addAlternateTimes(Database::Transaction& tx, int id, const std::vector<Instant>& times) {
    int position = 0;
    for (Instant t : times) {
        tx.query("INSERT INTO alternate_times VALUES ($1, $2, to_timestamp($3::bigint))", {id, ++position, t});
    }
}

int blockedBy(Database::Transaction& tx, Instant start, Instant end, const std::vector<int>& except) {
    Result r = tx.query(R"(
        SELECT id FROM schedule_entries WHERE status = 'confirmed' AND administrator_id = $4 AND id <> ALL($1::int[])
          AND tstzrange(starts_at, ends_at) && tstzrange(to_timestamp($2::bigint), to_timestamp($3::bigint))
        ORDER BY starts_at LIMIT 1)", {idArray(except), start, end, tx.administrator()});
    return r.rows() ? r.integer(0, "id") : 0;
}

bool queueEmail(Database::Transaction& tx, int id, const std::string& kind) {
    Result r = tx.query("SELECT client_email, (SELECT email_enabled FROM settings) AS enabled FROM schedule_entries WHERE id = $1", {id});
    if (!r.boolean(0, "enabled") || !validEmail(r.text(0, "client_email"))) {
        tx.query("DELETE FROM client_emails WHERE entry_id = $1 AND slot = 'change'", {id});
        return false;
    }
    // Merged with one that has not gone out: the text is written when it is sent, so one
    // email about the latest time is enough. "Confirmed" must not be lost by a move.
    tx.query(R"(
        INSERT INTO client_emails AS m (entry_id, slot, kind) VALUES ($1, 'change', $2)
        ON CONFLICT (entry_id, slot) DO UPDATE SET
            kind = CASE WHEN m.state <> 'sent' AND m.kind = 'confirmed' THEN 'confirmed' ELSE excluded.kind END,
            state = 'queued', attempts = 0, next_attempt_at = now(), revision = m.revision + 1)", {id, kind});
    return true;
}

ConflictList listConflicts(Database& db, int limit) {
    Result r = db.query(R"(
        WITH grouped AS (
            SELECT DISTINCT ON (key_a, key_b) *, count(*) OVER (PARTITION BY key_a, key_b) AS occurrences
            FROM schedule_conflicts WHERE NOT both_requests AND administrator_id = $2 ORDER BY key_a, key_b, overlap_start)
        SELECT count(*) OVER () AS total, g.occurrences,
               extract(epoch FROM overlap_start)::bigint AS o_start, extract(epoch FROM overlap_end)::bigint AS o_end,
               a.id AS a_id, a.kind AS a_kind, a.status AS a_status, a.origin AS a_origin,
               extract(epoch FROM a.starts_at)::bigint AS a_start, extract(epoch FROM a.ends_at)::bigint AS a_end,
               b.id AS b_id, b.kind AS b_kind, b.status AS b_status, b.origin AS b_origin,
               extract(epoch FROM b.starts_at)::bigint AS b_start, extract(epoch FROM b.ends_at)::bigint AS b_end
        FROM grouped g JOIN schedule_entries a ON a.id = g.a_id JOIN schedule_entries b ON b.id = g.b_id
        ORDER BY has_appointment DESC, overlap_start, a.id, b.id LIMIT $1)", {limit, db.administrator});
    auto side = [](const Result& r, int row, const std::string& p) {
        auto col = [&](const char* name) { return p + name; };
        ConflictSide s;
        s.id = r.integer(row, col("id").c_str());
        s.appointment = r.text(row, col("kind").c_str()) == "appointment";
        s.status = r.text(row, col("status").c_str());
        s.origin = r.text(row, col("origin").c_str());
        s.start = r.integer(row, col("start").c_str());
        s.end = r.integer(row, col("end").c_str());
        return s;
    };
    ConflictList list;
    for (int i = 0; i < r.rows(); ++i) {
        Conflict c;
        c.sides = {side(r, i, "a_"), side(r, i, "b_")};
        c.start = r.integer(i, "o_start");
        c.end = r.integer(i, "o_end");
        c.occurrences = r.integer(i, "occurrences");
        list.items.push_back(c);
        list.total = r.integer(i, "total");
    }

    // Requests competing for a time, as one conflict per time rather than one per pair.
    // Those that already overlap something confirmed are listed above instead.
    Result q = db.query(R"(
        WITH pairs AS (SELECT a_id, b_id, both_requests FROM schedule_conflicts WHERE administrator_id = $1),
             settled AS (SELECT a_id AS id FROM pairs WHERE NOT both_requests UNION SELECT b_id FROM pairs WHERE NOT both_requests)
        SELECT id, kind, status, origin, extract(epoch FROM starts_at)::bigint AS start, extract(epoch FROM ends_at)::bigint AS "end"
        FROM schedule_entries
        WHERE id IN (SELECT a_id FROM pairs WHERE both_requests UNION SELECT b_id FROM pairs WHERE both_requests)
          AND id NOT IN (SELECT id FROM settled)
        ORDER BY starts_at, id)", {db.administrator});
    std::vector<Conflict> contested;
    for (int i = 0; i < q.rows(); ++i) {
        ConflictSide s = side(q, i, "");
        if (contested.empty() || s.start >= contested.back().end) {
            contested.emplace_back();
            contested.back().competingRequests = true;
            contested.back().start = s.start;
        }
        Conflict& c = contested.back();
        c.sides.push_back(s);
        c.end = std::max(c.end, s.end);
    }
    for (auto& c : contested) {
        if (c.sides.size() < 2) continue;
        list.items.push_back(std::move(c));
        ++list.total;
    }
    auto urgency = [](const Conflict& c) {
        bool appointment = std::any_of(c.sides.begin(), c.sides.end(), [](const ConflictSide& s) { return s.appointment; });
        return std::make_pair(!appointment, c.start);
    };
    std::stable_sort(list.items.begin(), list.items.end(), [&](const Conflict& x, const Conflict& y) { return urgency(x) < urgency(y); });
    if (list.items.size() > static_cast<size_t>(limit)) list.items.resize(limit);
    std::vector<int> requests;
    for (const auto& c : list.items) for (const auto& s : c.sides) if (s.status == "pending") requests.push_back(s.id);
    auto alternates = alternateTimes(db, requests);
    for (auto& c : list.items) {
        for (auto& s : c.sides) for (const auto& a : alternates[s.id]) if (a.open) s.alternates.push_back(a.start);
    }
    return list;
}

/// Loads an active appointment for changing, enforcing the caller's scope.
static Result activeAppointment(Database::Transaction& tx, int id, Scope scope) {
    Result r = tx.query(R"(
        SELECT status, extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e,
               EXISTS (SELECT 1 FROM schedule_conflicts WHERE a_id = $1 OR b_id = $1) AS in_conflict
        FROM schedule_entries WHERE id = $1 AND kind = 'appointment' AND administrator_id = $2)", {id, tx.administrator()});
    if (r.rows() == 0) throw UserError("There is no appointment #" + std::to_string(id) + ".");
    if (scope == Scope::ConflictsOnly && !r.boolean(0, "in_conflict")) {
        throw UserError("Appointment #" + std::to_string(id) + " is no longer in conflict, so nothing was changed.");
    }
    std::string status = r.text(0, "status");
    if (status != "pending" && status != "confirmed") {
        throw UserError("Appointment #" + std::to_string(id) + " is already " + status + ".");
    }
    return r;
}

void removeAppointment(Database& db, int id, const std::string& actor, Scope scope) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    bool pending = activeAppointment(tx, id, scope).text(0, "status") == "pending";
    tx.query("UPDATE schedule_entries SET status = $2 WHERE id = $1", {id, pending ? "declined" : "cancelled"});
    addHistory(tx, id, actor, pending ? "Declined the request" : "Cancelled the appointment");
    tx.commit();
}

bool moveAppointment(Database& db, int id, Instant start, const std::string& actor, Scope scope) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    Result r = activeAppointment(tx, id, scope);
    Instant oldStart = r.integer(0, "s"), end = start + r.integer(0, "e") - oldStart;
    if (start <= nowInstant()) throw UserError("Choose a time in the future.");
    if (start == oldStart) throw UserError("Appointment #" + std::to_string(id) + " is already at that time.");
    if (int blocker = blockedBy(tx, start, end, {id})) throw TimeTaken(start, blocker);
    tx.query("UPDATE schedule_entries SET starts_at = to_timestamp($2::bigint), ends_at = to_timestamp($3::bigint) WHERE id = $1",
             {id, start, end});
    addHistory(tx, id, actor, "Moved from " + formatDateTime(oldStart) + " to " + formatDateTime(start));
    bool emailed = queueEmail(tx, id, "moved");
    tx.commit();
    return emailed;
}

void allowOverlap(Database& db, int a, int b, const std::string& actor) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    Result r = tx.query(R"(
        INSERT INTO allowed_overlaps (key_a, key_b, allowed_by, administrator_id)
        SELECT key_a, key_b, $3, administrator_id FROM schedule_conflicts WHERE a_id = least($1::int, $2::int) AND b_id = greatest($1::int, $2::int) AND administrator_id = $4
        ON CONFLICT DO NOTHING)", {a, b, actor, tx.administrator()});
    if (r.affected() == 0) throw UserError("Those two entries are no longer in conflict, so nothing was changed.");
    Result appts = tx.query("SELECT id FROM schedule_entries WHERE id IN ($1, $2) AND kind = 'appointment'", {a, b});
    for (int i = 0; i < appts.rows(); ++i) {
        int id = appts.integer(i, "id");
        addHistory(tx, id, actor, "Allowed the overlap with #" + std::to_string(id == a ? b : a));
    }
    tx.commit();
}
