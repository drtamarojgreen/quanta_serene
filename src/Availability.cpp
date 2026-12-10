#include "Availability.h"

#include <algorithm>

#include "Crypto.h"

std::vector<Instant> openSlots(const Settings& s, const Date& day, const std::vector<Interval>& busy, Instant now) {
    std::vector<Instant> slots;
    if (addDays(localDate(now), s.horizonDays) < day) return slots;
    const Instant length = s.appointmentMinutes * 60;
    for (const auto& h : s.on(day)) {
        const Instant closes = localInstant(day, h.closes);
        for (Instant t = localInstant(day, h.opens); t + length <= closes; t += length) {
            if (t < now + s.minNoticeMinutes * 60 || t <= now) continue;
            bool taken = std::any_of(busy.begin(), busy.end(), [&](const Interval& b) { return b.start < t + length && b.end > t; });
            if (!taken) slots.push_back(t);
        }
    }
    return slots;
}

std::vector<Interval> openBlocks(const std::vector<Instant>& slots, int minutes) {
    std::vector<Interval> out;
    for (Instant t : slots) {
        if (!out.empty() && out.back().end == t) out.back().end = t + minutes * 60;
        else out.push_back({t, t + minutes * 60});
    }
    return out;
}

static const char* kBusySql = R"(
    SELECT extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e
    FROM schedule_entries WHERE status = 'confirmed' AND administrator_id = $3
      AND tstzrange(starts_at, ends_at) && tstzrange(to_timestamp($1::bigint), to_timestamp($2::bigint)))";

static std::vector<Interval> intervals(const Result& r) {
    std::vector<Interval> out;
    for (int i = 0; i < r.rows(); ++i) out.push_back({r.integer(i, "s"), r.integer(i, "e")});
    return out;
}

std::vector<std::vector<Instant>> loadAvailability(Database& db, const Settings& s, const Date& first, int days) {
    auto busy = intervals(db.query(kBusySql, {localInstant(first, 0), localInstant(addDays(first, days), 0), db.administrator}));
    std::vector<std::vector<Instant>> out;
    Instant now = nowInstant();
    for (int i = 0; i < days; ++i) out.push_back(openSlots(s, addDays(first, i), busy, now));
    return out;
}

std::string requestAppointment(Database& db, const Settings& s, const AppointmentRequest& q) {
    std::string token = q.token;
    if (token.size() != 64 || token.find_first_not_of("0123456789abcdef") != std::string::npos) token = randomToken();
    Database::Transaction tx(db);
    lockSchedule(tx);
    Result sent = tx.query("SELECT extract(epoch FROM starts_at)::bigint AS s FROM schedule_entries WHERE status_token_hash = $1", {sha256Hex(token)});
    if (sent.rows()) {
        Instant at = sent.integer(0, "s");  // the same form, sent twice
        if (at == q.start || std::count(q.alternates.begin(), q.alternates.end(), at)) return token;
        token = randomToken();
    }
    std::vector<Instant> open;
    std::vector<Instant> wanted = q.alternates;
    wanted.insert(wanted.begin(), q.start);
    for (Instant t : wanted) {
        Date day = localDate(t);
        auto busy = intervals(tx.query(kBusySql, {localInstant(day, 0), localInstant(addDays(day, 1), 0), db.administrator}));
        auto slots = openSlots(s, day, busy, nowInstant());
        if (std::count(slots.begin(), slots.end(), t) && !std::count(open.begin(), open.end(), t)) open.push_back(t);
    }
    if (open.empty()) throw UserError("That time is no longer available. Please choose another.");
    const Instant start = open[0];
    open.erase(open.begin());
    const int client = clientFor(tx, q.name, q.phone, q.email);
    Result r = tx.query(R"(
        INSERT INTO schedule_entries (kind, status, starts_at, ends_at, client_name, client_phone, client_email,
                                      callback_time, message, origin, status_token_hash, administrator_id, client_id)
        VALUES ('appointment', 'pending', to_timestamp($1::bigint), to_timestamp($2::bigint), $3, $4, $5, $6, $7, 'Website', $8, $9, $10)
        RETURNING id)",
        {start, start + s.appointmentMinutes * 60, q.name, q.phone, q.email, q.callbackTime, q.notes, sha256Hex(token), db.administrator, client});
    int id = r.integer(0, "id");
    addAlternateTimes(tx, id, open);
    addHistory(tx, id, "Client", "Requested " + formatDateTime(start) + " on the website" +
                                     (start == q.start ? "" : ", as " + formatDateTime(q.start) + " had just been taken"));
    tx.commit();
    return token;
}

std::optional<RequestStatus> findRequest(Database& db, const std::string& token) {
    Result r = db.query(R"(SELECT id, administrator_id, status, extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e
                           FROM schedule_entries WHERE status_token_hash = $1)", {sha256Hex(token)});
    if (r.rows() == 0) return std::nullopt;
    return RequestStatus{static_cast<int>(r.integer(0, "id")), static_cast<int>(r.integer(0, "administrator_id")), r.text(0, "status"), r.integer(0, "s"), r.integer(0, "e")};
}
