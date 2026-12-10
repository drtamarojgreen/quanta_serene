#include "OfficeHours.h"

#include <algorithm>
#include <optional>

#include "CalendarView.h"
#include "Text.h"

namespace {

struct Clock { int minute; bool exact; };  ///< exact: with am or pm, or written as 09:00

std::optional<Clock> parseTime(const std::string& raw) {
    std::string s = lower(raw);
    int half = 0;
    for (const auto& suffix : {std::make_pair("am", 1), std::make_pair("pm", 2), std::make_pair("a", 1), std::make_pair("p", 2)}) {
        const std::string end = suffix.first;
        if (s.size() > end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0) {
            half = suffix.second;
            s.resize(s.size() - end.size());
            break;
        }
    }
    const size_t colon = s.find(':');
    const std::string hours = s.substr(0, colon), minutes = colon == std::string::npos ? "00" : s.substr(colon + 1);
    auto digits = [](const std::string& t) { return !t.empty() && t.size() <= 2 && t.find_first_not_of("0123456789") == std::string::npos; };
    if (!digits(hours) || !digits(minutes) || minutes.size() != 2) return std::nullopt;
    int h = std::stoi(hours);
    const int m = std::stoi(minutes);
    if (m > 59 || h > 24 || (half && (h < 1 || h > 12))) return std::nullopt;
    if (half) h = h % 12 + (half == 2 ? 12 : 0);
    if (h * 60 + m > 24 * 60) return std::nullopt;
    return Clock{h * 60 + m, half != 0 || hours.size() == 2};
}

}  // namespace

std::vector<Settings::Hours> parseHours(const std::string& raw) {
    const std::string example = "Give the hours as 9-5, as 9-12 1-5 for a break in between, or as closed.";
    std::string text = lower(trim(raw));
    if (text == "closed") return {};
    for (size_t at; (at = text.find("–")) != std::string::npos;) text.replace(at, std::string("–").size(), "-");
    for (char& c : text) if (c == ',' || c == ';') c = ' ';
    for (size_t at; (at = text.find(" -")) != std::string::npos;) text.erase(at, 1);
    for (size_t at; (at = text.find("- ")) != std::string::npos;) text.erase(at + 1, 1);

    std::vector<Settings::Hours> out;
    for (size_t pos = 0; pos < text.size();) {
        const size_t end = std::min(text.find(' ', pos), text.size());
        const std::string part = text.substr(pos, end - pos);
        pos = end + 1;
        if (part.empty()) continue;
        const size_t dash = part.find('-');
        auto opens = parseTime(part.substr(0, dash)), closes = dash == std::string::npos ? std::nullopt : parseTime(part.substr(dash + 1));
        if (!opens || !closes) throw UserError(example);
        // "1-5" is in the afternoon, and so is what comes after a morning.
        if (!opens->exact && opens->minute < 12 * 60 && (opens->minute < 6 * 60 || (!out.empty() && opens->minute < out.back().closes))) opens->minute += 12 * 60;
        if (!closes->exact && closes->minute <= opens->minute && closes->minute < 12 * 60) closes->minute += 12 * 60;
        if (closes->minute <= opens->minute) throw UserError("The office would close before it opens: " + part + ".");
        if (!out.empty() && opens->minute < out.back().closes) throw UserError("The hours overlap, or are not in order.");
        out.push_back({opens->minute, closes->minute});
    }
    if (out.empty()) throw UserError(example);
    if (out.size() > 6) throw UserError("That is more than six parts for one day.");
    return out;
}

std::string hoursText(const std::vector<Settings::Hours>& hours) {
    std::string out;
    const Date any{2027, 1, 4};
    for (const auto& h : hours) out += (out.empty() ? "" : ", ") + formatTime(localInstant(any, h.opens)) + " – " + formatTime(localInstant(any, h.closes));
    return out.empty() ? "closed" : out;
}

std::string shortHours(const std::vector<Settings::Hours>& hours) {
    std::string out;
    const Date any{2027, 1, 4};
    for (const auto& h : hours) out += (out.empty() ? "" : ", ") + shortTime(localInstant(any, h.opens)) + "-" + shortTime(localInstant(any, h.closes));
    return out.empty() ? "closed" : out;
}

void setWeekdayHours(Database& db, int weekday, const std::vector<Settings::Hours>& hours) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    tx.query("DELETE FROM business_hours WHERE administrator_id = $1 AND weekday = $2", {db.administrator, weekday});
    for (const auto& h : hours) {
        tx.query("INSERT INTO business_hours (administrator_id, weekday, opens_minute, closes_minute) VALUES ($1, $2, $3, $4)",
                 {db.administrator, weekday, h.opens, h.closes});
    }
    tx.commit();
}

static void clearSpecial(Database::Transaction& tx, const Date& first, const Date& last) {
    if (last < first) throw UserError("The last day is before the first.");
    if (addDays(first, 366) < last) throw UserError("That is more than a year.");
    tx.query("DELETE FROM special_hours WHERE administrator_id = $1 AND day BETWEEN $2::date AND $3::date", {tx.administrator(), isoDate(first), isoDate(last)});
}

void setSpecialHours(Database& db, const Date& first, const Date& last, const std::vector<Settings::Hours>& hours) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    clearSpecial(tx, first, last);
    for (Date d = first; !(last < d); d = addDays(d, 1)) {
        if (hours.empty()) tx.query("INSERT INTO special_hours (administrator_id, day) VALUES ($1, $2::date)", {db.administrator, isoDate(d)});
        for (const auto& h : hours) {
            tx.query("INSERT INTO special_hours (administrator_id, day, opens_minute, closes_minute) VALUES ($1, $2::date, $3, $4)",
                     {db.administrator, isoDate(d), h.opens, h.closes});
        }
    }
    tx.commit();
}

void removeSpecialHours(Database& db, const Date& first, const Date& last) {
    Database::Transaction tx(db);
    lockSchedule(tx);
    clearSpecial(tx, first, last);
    tx.commit();
}

std::vector<Entry> appointmentsOutsideHours(Database& db) {
    const Settings s = loadSettings(db);
    std::vector<Entry> out;
    for (const auto& e : mergedSchedule(db, nowInstant(), nowInstant() + 800LL * 86400)) {
        if (e.appointment && e.status == "confirmed" && e.start > nowInstant() && !withinHours(s, e.start, e.end)) out.push_back(e);
    }
    return out;
}
