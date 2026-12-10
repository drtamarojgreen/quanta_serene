#include "CalendarSync.h"

#include <iostream>
#include <map>
#include <set>

#include "Schedule.h"
#include "Text.h"

namespace {

struct Existing {
    int id;
    std::string status;
    Instant start, end, feedStart, feedEnd;
    bool feedCancelled, feedMissing;
    std::string title, name, phone, email, callbackTime, notes;
    bool sameDetails(const ImportedEvent& e) const {
        return title == e.title && name == e.name && phone == e.phone && email == e.email &&
               callbackTime == e.callbackTime && notes == e.notes;
    }
};

std::map<std::string, Existing> loadExisting(Database::Transaction& tx, int sourceId) {
    Result r = tx.query(R"(
        SELECT *, extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e,
               extract(epoch FROM feed_starts_at)::bigint AS fs, extract(epoch FROM feed_ends_at)::bigint AS fe
        FROM schedule_entries WHERE source_id = $1)", {sourceId});
    std::map<std::string, Existing> out;
    for (int i = 0; i < r.rows(); ++i) {
        out[r.text(i, "source_key")] = {
            static_cast<int>(r.integer(i, "id")), r.text(i, "status"), r.integer(i, "s"), r.integer(i, "e"),
            r.integer(i, "fs"), r.integer(i, "fe"), r.boolean(i, "feed_cancelled"), r.boolean(i, "feed_missing"),
            r.text(i, "title"), r.text(i, "client_name"), r.text(i, "client_phone"), r.text(i, "client_email"),
            r.text(i, "callback_time"), r.text(i, "message")};
    }
    return out;
}

class Merger {
public:
    Merger(Database::Transaction& tx, int sourceId, const std::string& name, bool requests)
        : tx(tx), sourceId(sourceId), name(name), requests(requests), existing(loadExisting(tx, sourceId)) {}

    SyncCounts run(const ParsedCalendar& parsed, Instant from, Instant to) {
        Instant now = nowInstant();
        std::set<std::string> present;
        for (const auto& e : parsed.events) {
            if (!requests && (e.cancelled || e.transparent)) continue;
            present.insert(e.key);
            auto it = existing.find(e.key);
            if (it == existing.end()) {
                if (requests && (e.cancelled || e.start <= now)) continue;
                insert(e);
            } else if (requests) {
                updateRequest(it->second, e);
            } else {
                updateBusy(it->second, e);
            }
        }
        // If some records could not be read, an absent one may just be unreadable.
        if (parsed.skipped) return counts;
        for (const auto& item : existing) {
            const Existing& x = item.second;
            Instant start = requests ? x.feedStart : x.start, end = requests ? x.feedEnd : x.end;
            if (present.count(item.first) || end <= now || end <= from || start >= to) continue;
            if (!requests) {
                tx.query("DELETE FROM schedule_entries WHERE id = $1", {x.id});
                ++counts.removed;
            } else if (!x.feedMissing && active(x)) {
                tx.query("UPDATE schedule_entries SET feed_missing = true WHERE id = $1", {x.id});
                addHistory(tx, x.id, name, "No longer listed by the booking site. Check with the client.");
                ++counts.changed;
            }
        }
        return counts;
    }

private:
    Database::Transaction& tx;
    int sourceId;
    std::string name;
    bool requests;
    std::map<std::string, Existing> existing;
    SyncCounts counts;

    static bool active(const Existing& x) { return x.status == "pending" || x.status == "confirmed"; }

    void insert(const ImportedEvent& e) {
        const Param client = requests ? Param(clientFor(tx, e.name, e.phone, e.email)) : Param(nullptr);
        Result r = tx.query(R"(
            INSERT INTO schedule_entries (kind, status, starts_at, ends_at, title, client_name, client_phone, client_email,
                                          callback_time, message, origin, source_id, source_uid, source_key, feed_starts_at, feed_ends_at, administrator_id, client_id)
            VALUES ($1, $2, to_timestamp($3::bigint), to_timestamp($4::bigint), $5, $6, $7, $8, $9, $10, $11, $12, $13, $14,
                    to_timestamp($3::bigint), to_timestamp($4::bigint), $15, $16) RETURNING id)",
            {requests ? "appointment" : "busy", requests ? "pending" : "confirmed", e.start, e.end, e.title, e.name, e.phone,
             e.email, e.callbackTime, e.notes, name, sourceId, e.uid, e.key, tx.administrator(), client});
        if (requests) {
            addAlternateTimes(tx, r.integer(0, "id"), e.alternates);
            addHistory(tx, r.integer(0, "id"), name, "Requested " + formatDateTime(e.start));
        }
        ++counts.added;
    }

    void updateDetails(int id, const ImportedEvent& e) {
        tx.query(R"(UPDATE schedule_entries SET title = $2, client_name = $3, client_phone = $4, client_email = $5,
                    callback_time = $6, message = $7 WHERE id = $1)",
                 {id, e.title, e.name, e.phone, e.email, e.callbackTime, e.notes});
    }

    void updateBusy(const Existing& x, const ImportedEvent& e) {
        bool moved = x.start != e.start || x.end != e.end;
        if (!moved && x.sameDetails(e)) return;
        updateDetails(x.id, e);
        if (moved) setTime(x.id, e);
        ++counts.changed;
    }

    void setTime(int id, const ImportedEvent& e) {
        tx.query(R"(UPDATE schedule_entries SET starts_at = to_timestamp($2::bigint), ends_at = to_timestamp($3::bigint)
                    WHERE id = $1)", {id, e.start, e.end});
    }

    void updateRequest(const Existing& x, ImportedEvent e) {
        // Changing the default appointment length must not look like a new request.
        if (e.lengthAssumed) e.end = e.start + (x.feedEnd - x.feedStart);
        bool changed = false;
        if (!x.sameDetails(e)) {
            updateDetails(x.id, e);
            addHistory(tx, x.id, name, "Client details changed");
            changed = true;
        }
        bool newTime = x.feedStart != e.start || x.feedEnd != e.end;
        if (e.cancelled) {
            if (!x.feedCancelled && active(x)) {
                tx.query("UPDATE schedule_entries SET status = 'cancelled' WHERE id = $1", {x.id});
                addHistory(tx, x.id, name, "Cancelled by the client");
                changed = true;
            }
        } else if (x.feedCancelled && (x.status == "cancelled" || x.status == "declined")) {
            tx.query("UPDATE schedule_entries SET status = 'pending' WHERE id = $1", {x.id});
            addHistory(tx, x.id, name, "Client requested the appointment again. Needs confirming.");
            changed = true;
        }
        if (newTime && x.status != "completed") {
            tx.query("UPDATE schedule_entries SET feed_time_changed = true WHERE id = $1", {x.id});
            addHistory(tx, x.id, name, "The booking site now shows " + formatDateTime(e.start) +
                                           ". The appointment was not moved. Check with the client.");
            changed = true;
        }
        if (newTime || x.feedCancelled != e.cancelled || x.feedMissing) {
            tx.query(R"(UPDATE schedule_entries SET feed_starts_at = to_timestamp($2::bigint),
                        feed_ends_at = to_timestamp($3::bigint), feed_cancelled = $4, feed_missing = false WHERE id = $1)",
                     {x.id, e.start, e.end, e.cancelled});
        }
        if (changed) ++counts.changed;
    }
};

}  // namespace

SyncCounts applyCalendar(Database::Transaction& tx, int sourceId, const std::string& name, const std::string& purpose,
                         const ParsedCalendar& parsed, Instant from, Instant to) {
    return Merger(tx, sourceId, name, purpose == "requests").run(parsed, from, to);
}

std::string syncSource(Database& any, int id, const Fetcher& fetch) {
    Result owner = any.query("SELECT administrator_id AS a FROM calendar_sources WHERE id = $1", {id});
    if (owner.rows() == 0) return "";
    Database db = any.on(owner.integer(0, "a"));
    std::string error;
    try {
        Result src = db.query("SELECT url FROM calendar_sources WHERE id = $1 AND enabled", {id});
        if (src.rows() == 0) return "";
        std::string url = src.text(0, "url"), content;
        if (!url.empty()) content = fetch(url);  // slow, so not while holding the lock

        int minutes = loadSettings(db).appointmentMinutes;
        // Busy time is needed for as far ahead as clients could ever book.
        Instant from = nowInstant() - 86400, to = nowInstant() + 400LL * 86400;
        Database::Transaction tx(db);
        lockSchedule(tx);
        Result r = tx.query("SELECT name, purpose, coalesce(url, '') AS url, content FROM calendar_sources WHERE id = $1 AND enabled", {id});
        if (r.rows() == 0 || r.text(0, "url") != url) return "";  // changed by staff meanwhile
        if (url.empty()) content = fromHex(r.text(0, "content"));
        ParsedCalendar parsed = parseCalendar(content, from, to, minutes);
        applyCalendar(tx, id, r.text(0, "name"), r.text(0, "purpose"), parsed, from, to);
        std::string warning;
        for (const auto& w : parsed.warnings) warning += (warning.empty() ? "" : "\n") + w;
        tx.query(R"(UPDATE calendar_sources SET last_checked_at = now(), last_success_at = now(), last_error = NULL,
                    last_warning = nullif($2, ''), sync_requested = false WHERE id = $1)", {id, warning});
        tx.commit();
        return "";
    } catch (const std::exception& e) {
        error = oneLine(e.what(), 500);
    }
    // The last good data stays in place when a source fails.
    db.query("UPDATE calendar_sources SET last_checked_at = now(), last_error = $2, sync_requested = false WHERE id = $1", {id, error});
    return error;
}

int syncDueSources(Database& db, int intervalSeconds, const Fetcher& fetch) {
    Result due = db.query(R"(SELECT id, name FROM calendar_sources WHERE enabled AND
        (sync_requested OR last_checked_at IS NULL OR last_checked_at < now() - make_interval(secs => $1::int)) ORDER BY id)",
        {intervalSeconds});
    for (int i = 0; i < due.rows(); ++i) {
        std::string error = syncSource(db, due.integer(i, "id"), fetch);
        if (!error.empty()) std::cerr << "Calendar \"" << due.text(i, "name") << "\": " << error << std::endl;
    }
    return due.rows();
}

std::string toHex(const std::string& bytes) {
    static const char* digits = "0123456789abcdef";
    std::string out = "\\x";
    for (unsigned char c : bytes) { out += digits[c >> 4]; out += digits[c & 15]; }
    return out;
}

std::string fromHex(const std::string& hex) {
    auto value = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
    std::string out;
    for (size_t i = 2; i + 1 < hex.size(); i += 2) out += static_cast<char>(value(hex[i]) * 16 + value(hex[i + 1]));
    return out;
}
