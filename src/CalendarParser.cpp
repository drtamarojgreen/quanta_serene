#include "CalendarParser.h"

#include <libical/ical.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>

#include "Crypto.h"
#include "Json.h"
#include "Text.h"

namespace {

constexpr size_t kMaxOccurrences = 50000;
constexpr int kMaxIterationsPerRule = 200000;

std::string boundedId(const std::string& raw) {
    std::string id = oneLine(raw, 100000);
    return id.size() > 200 ? "sha256:" + sha256Hex(id) : id;
}

/// Adds an occurrence if it falls in the window; cancelled ones are kept so that
/// callers can act on the cancellation.
void addEvent(ParsedCalendar& out, ImportedEvent e, Instant from, Instant to) {
    if (e.end <= from || e.start >= to) return;
    if (out.events.size() >= kMaxOccurrences) throw CalendarError("The calendar has too many events to import.");
    e.title = oneLine(e.title, 300);
    e.name = oneLine(e.name, 200);
    e.phone = oneLine(e.phone, 60);
    e.email = oneLine(e.email, 254);
    e.callbackTime = oneLine(e.callbackTime, 200);
    e.notes = cleanText(e.notes, 4000);
    out.events.push_back(std::move(e));
}

void warn(ParsedCalendar& out, const std::string& message) {
    for (const auto& w : out.warnings) if (w == message) return;
    if (out.warnings.size() < 10) out.warnings.push_back(oneLine(message, 300));
}

void skip(ParsedCalendar& out, const std::string& message) {
    ++out.skipped;
    warn(out, message);
}

// ---------------------------------------------------------------- iCalendar

// Outlook writes Windows zone names. It normally defines them in the file too;
// this covers exporters that do not.
const std::map<std::string, const char*> kWindowsZones = {
    {"Eastern Standard Time", "America/New_York"}, {"Central Standard Time", "America/Chicago"},
    {"Mountain Standard Time", "America/Denver"}, {"US Mountain Standard Time", "America/Phoenix"},
    {"Pacific Standard Time", "America/Los_Angeles"}, {"Alaskan Standard Time", "America/Anchorage"},
    {"Hawaiian Standard Time", "Pacific/Honolulu"}, {"Atlantic Standard Time", "America/Halifax"},
    {"GMT Standard Time", "Europe/London"}, {"W. Europe Standard Time", "Europe/Berlin"},
    {"Romance Standard Time", "Europe/Paris"}, {"Central Europe Standard Time", "Europe/Budapest"},
    {"India Standard Time", "Asia/Kolkata"}, {"AUS Eastern Standard Time", "Australia/Sydney"},
    {"UTC", "Etc/UTC"},
};

class IcsReader {
public:
    IcsReader(ParsedCalendar& out, Instant from, Instant to, int defaultMinutes)
        : out(out), from(from), to(to), defaultMinutes(defaultMinutes) {}

    void read(const std::string& content) {
        icalerror_set_errors_are_fatal(0);
        std::unique_ptr<icalcomponent, void (*)(icalcomponent*)> root(
            icalparser_parse_string(content.c_str()), icalcomponent_free);
        if (!root) throw CalendarError("The calendar file could not be read.");
        // Several calendars concatenated in one file are wrapped in an XROOT.
        if (icalcomponent_isa(root.get()) == ICAL_VCALENDAR_COMPONENT) {
            readCalendar(root.get());
        } else {
            for (auto* c = icalcomponent_get_first_component(root.get(), ICAL_VCALENDAR_COMPONENT); c;
                 c = icalcomponent_get_next_component(root.get(), ICAL_VCALENDAR_COMPONENT)) readCalendar(c);
        }
        for (auto& item : found) addEvent(out, std::move(item.second.event), from, to);
    }

private:
    struct Found { int sequence; ImportedEvent event; };

    ParsedCalendar& out;
    Instant from, to;
    int defaultMinutes;
    icalcomponent* calendar = nullptr;
    std::map<std::string, std::set<Instant>> overridden;  ///< replaced occurrences, by UID
    std::map<std::string, Found> found;

    static icalproperty* first(icalcomponent* c, icalproperty_kind kind) {
        return icalcomponent_get_first_property(c, kind);
    }

    static std::string str(const char* s) { return s ? s : ""; }

    /// The zone named by a property, or null for business-local time.
    icaltimezone* zoneOf(icalproperty* prop) {
        icalparameter* p = icalproperty_get_first_parameter(prop, ICAL_TZID_PARAMETER);
        if (!p) return nullptr;
        std::string tzid = str(icalparameter_get_tzid(p));
        if (auto* z = icalcomponent_get_timezone(calendar, tzid.c_str())) return z;
        if (auto* z = icaltimezone_get_builtin_timezone(tzid.c_str())) return z;
        auto win = kWindowsZones.find(tzid);
        if (win != kWindowsZones.end()) {
            if (auto* z = icaltimezone_get_builtin_timezone(win->second)) return z;
        }
        warn(out, "Unknown time zone \"" + tzid + "\": its events were read as business-local time.");
        return nullptr;
    }

    static Instant instant(icaltimetype t, icaltimezone* zone) {
        if (t.is_date) return localInstant({t.year, t.month, t.day}, 0);
        if (icaltime_is_utc(t)) return icaltime_as_timet(t);
        if (!zone) return localInstant({t.year, t.month, t.day}, t.hour * 60 + t.minute, t.second);
        return icaltime_as_timet_with_zone(t, zone);
    }

    void readCalendar(icalcomponent* cal) {
        calendar = cal;
        overridden.clear();
        for (auto* e = icalcomponent_get_first_component(cal, ICAL_VEVENT_COMPONENT); e;
             e = icalcomponent_get_next_component(cal, ICAL_VEVENT_COMPONENT)) {
            if (auto* rid = first(e, ICAL_RECURRENCEID_PROPERTY)) {
                overridden[uidOf(e)].insert(instant(icalproperty_get_recurrenceid(rid), zoneOf(rid)));
                auto* range = icalproperty_get_first_parameter(rid, ICAL_RANGE_PARAMETER);
                if (range) warn(out, "A change to \"this and following\" events was applied to one occurrence only.");
            }
        }
        for (auto* e = icalcomponent_get_first_component(cal, ICAL_VEVENT_COMPONENT); e;
             e = icalcomponent_get_next_component(cal, ICAL_VEVENT_COMPONENT)) readEvent(e);
        if (icalcomponent_get_first_component(cal, ICAL_VFREEBUSY_COMPONENT)) {
            skip(out, "The file has free/busy blocks, which are not supported. Export full events instead.");
        }
    }

    std::string uidOf(icalcomponent* e) {
        auto* uid = first(e, ICAL_UID_PROPERTY);
        std::string id = uid ? boundedId(str(icalproperty_get_uid(uid))) : "";
        if (!id.empty()) return id;
        auto* start = first(e, ICAL_DTSTART_PROPERTY);
        auto* title = first(e, ICAL_SUMMARY_PROPERTY);
        return "generated:" + sha256Hex((start ? str(icalproperty_as_ical_string(start)) : "") +
                                        (title ? str(icalproperty_get_summary(title)) : ""));
    }

    void keep(ImportedEvent e, int sequence) {
        auto it = found.find(e.key);
        if (it != found.end() && it->second.sequence > sequence) return;
        if (it == found.end() && found.size() >= kMaxOccurrences) {
            throw CalendarError("The calendar has too many events to import.");
        }
        std::string key = e.key;
        found[key] = {sequence, std::move(e)};
    }

    void readEvent(icalcomponent* comp) {
        ImportedEvent base;
        base.uid = uidOf(comp);
        if (auto* p = first(comp, ICAL_SUMMARY_PROPERTY)) base.title = str(icalproperty_get_summary(p));
        std::string label = base.title.empty() ? base.uid : base.title;

        auto* startProp = first(comp, ICAL_DTSTART_PROPERTY);
        icaltimetype start = startProp ? icalproperty_get_dtstart(startProp) : icaltime_null_time();
        if (icaltime_is_null_time(start) || !icaltime_is_valid_time(start)) {
            skip(out, "Skipped \"" + label + "\": it has no valid start time.");
            return;
        }
        icaltimezone* zone = zoneOf(startProp);
        Instant startAt = instant(start, zone);

        // Length: whole days for all-day events (so they stay whole across clock
        // changes), elapsed seconds otherwise.
        int days = 0;
        Instant seconds = 0;
        auto* endProp = first(comp, ICAL_DTEND_PROPERTY);
        auto* durProp = first(comp, ICAL_DURATION_PROPERTY);
        if (endProp) {
            icaltimetype end = icalproperty_get_dtend(endProp);
            if (start.is_date && end.is_date) {
                days = icaltime_as_timet(end) / 86400 - icaltime_as_timet(start) / 86400;
            } else {
                seconds = instant(end, zoneOf(endProp)) - startAt;
            }
        } else if (durProp) {
            seconds = icaldurationtype_as_int(icalproperty_get_duration(durProp));
            if (start.is_date) { days = seconds / 86400; seconds = 0; }
        }
        if (start.is_date && days <= 0 && seconds <= 0) days = 1;
        if (days < 0 || seconds < 0) {
            skip(out, "Skipped \"" + label + "\": it ends before it starts.");
            return;
        }
        if (days == 0 && seconds == 0) {
            seconds = defaultMinutes * 60;
            base.lengthAssumed = true;
        }

        readDetails(comp, base);
        auto* seqProp = first(comp, ICAL_SEQUENCE_PROPERTY);
        int sequence = seqProp ? icalproperty_get_sequence(seqProp) : 0;

        auto occurrence = [&](icaltimetype t, icaltimezone* z) {
            ImportedEvent e = base;
            e.start = instant(t, z);
            e.end = t.is_date ? localInstant(addDays({t.year, t.month, t.day}, days), 0) + seconds : e.start + seconds;
            return e;
        };

        if (auto* rid = first(comp, ICAL_RECURRENCEID_PROPERTY)) {
            ImportedEvent e = occurrence(start, zone);
            e.key = seriesKey(e.uid, instant(icalproperty_get_recurrenceid(rid), zoneOf(rid)));
            keep(std::move(e), sequence);
            return;
        }
        bool recurring = first(comp, ICAL_RRULE_PROPERTY) || first(comp, ICAL_RDATE_PROPERTY);
        if (!recurring) {
            ImportedEvent e = occurrence(start, zone);
            e.key = e.uid;
            keep(std::move(e), sequence);
            return;
        }

        std::set<Instant> excluded = overridden[base.uid];
        std::set<std::string> excludedDates;
        for (auto* p = first(comp, ICAL_EXDATE_PROPERTY); p; p = icalcomponent_get_next_property(comp, ICAL_EXDATE_PROPERTY)) {
            icaltimetype t = icalproperty_get_exdate(p);
            if (t.is_date) excludedDates.insert(isoDate({t.year, t.month, t.day}));
            else excluded.insert(instant(t, zoneOf(p)));
        }
        std::set<Instant> seen;
        auto emit = [&](icaltimetype t, icaltimezone* z) {
            ImportedEvent e = occurrence(t, z);
            if (e.end <= from || e.start >= to || excluded.count(e.start) ||
                excludedDates.count(isoDate({t.year, t.month, t.day})) || !seen.insert(e.start).second) return;
            e.key = seriesKey(e.uid, e.start);
            keep(std::move(e), sequence);
        };

        emit(start, zone);
        for (auto* p = first(comp, ICAL_RDATE_PROPERTY); p; p = icalcomponent_get_next_property(comp, ICAL_RDATE_PROPERTY)) {
            icaldatetimeperiodtype d = icalproperty_get_rdate(p);
            emit(icaltime_is_null_time(d.time) ? d.period.start : d.time, zoneOf(p));
        }
        for (auto* p = first(comp, ICAL_RRULE_PROPERTY); p; p = icalcomponent_get_next_property(comp, ICAL_RRULE_PROPERTY)) {
            expandRule(icalproperty_get_rrule(p), start, zone, label, emit);
        }
    }

    static std::string seriesKey(const std::string& uid, Instant original) { return uid + "#" + std::to_string(original); }

    /// Walks a rule in wall-clock time. UNTIL is applied here, as an instant, because
    /// it is usually written in UTC while the rule runs in the event's own zone.
    template <typename Emit>
    void expandRule(icalrecurrencetype rule, icaltimetype start, icaltimezone* zone, const std::string& label, Emit emit) {
        if (rule.freq == ICAL_NO_RECURRENCE) {
            skip(out, "\"" + label + "\" repeats in a way that could not be read; only its first date was used.");
            return;
        }
        std::optional<Instant> until;
        if (!icaltime_is_null_time(rule.until)) {
            icaltimetype u = rule.until;
            until = u.is_date ? localInstant(addDays({u.year, u.month, u.day}, 1), 0) - 1 : instant(u, zone);
            rule.until = icaltime_null_time();
        }
        if (icaltime_is_utc(start)) zone = icaltimezone_get_utc_timezone();
        start.zone = nullptr;
        std::unique_ptr<icalrecur_iterator, void (*)(icalrecur_iterator*)> it(
            icalrecur_iterator_new(rule, start), icalrecur_iterator_free);
        if (!it) {
            skip(out, "\"" + label + "\" repeats in a way that could not be read; only its first date was used.");
            return;
        }
        for (int i = 0;; ++i) {
            icaltimetype t = icalrecur_iterator_next(it.get());
            if (icaltime_is_null_time(t)) return;
            Instant at = instant(t, zone);
            if (at >= to || (until && at > *until)) return;
            if (i >= kMaxIterationsPerRule) {
                skip(out, "\"" + label + "\" repeats too often to import completely.");
                return;
            }
            emit(t, zone);
        }
    }

    /// Client details come from the attendee, the CONTACT field, or "Phone: ..." style
    /// lines that booking sites put in the description.
    void readDetails(icalcomponent* comp, ImportedEvent& e) {
        if (auto* p = first(comp, ICAL_STATUS_PROPERTY)) e.cancelled = icalproperty_get_status(p) == ICAL_STATUS_CANCELLED;
        if (auto* p = first(comp, ICAL_TRANSP_PROPERTY)) {
            auto t = icalproperty_get_transp(p);
            e.transparent = t == ICAL_TRANSP_TRANSPARENT || t == ICAL_TRANSP_TRANSPARENTNOCONFLICT;
        }
        if (auto* p = first(comp, ICAL_DESCRIPTION_PROPERTY)) e.notes = str(icalproperty_get_description(p));
        size_t pos = 0;
        while (pos < e.notes.size()) {
            size_t end = e.notes.find('\n', pos);
            if (end == std::string::npos) end = e.notes.size();
            std::string line = e.notes.substr(pos, end - pos);
            pos = end + 1;
            size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::string field = lower(trim(line.substr(0, colon))), value = trim(line.substr(colon + 1));
            if (field == "name" || field == "client" || field == "client name") e.name = value;
            else if (field == "phone" || field == "phone number" || field == "callback" || field == "tel") e.phone = value;
            else if (field == "email" || field == "e-mail") e.email = value;
            else if (field == "best time to call" || field == "callback time") e.callbackTime = value;
        }
        if (auto* p = first(comp, ICAL_ATTENDEE_PROPERTY)) {
            auto* cn = icalproperty_get_first_parameter(p, ICAL_CN_PARAMETER);
            if (e.name.empty() && cn) e.name = str(icalparameter_get_cn(cn));
            std::string address = str(icalproperty_get_attendee(p)), scheme = lower(address.substr(0, 7));
            if (e.email.empty() && scheme == "mailto:") e.email = address.substr(7);
            if (e.phone.empty() && scheme.substr(0, 4) == "tel:") e.phone = address.substr(4);
        }
        if (auto* p = first(comp, ICAL_CONTACT_PROPERTY)) {
            std::string contact = str(icalproperty_get_contact(p));
            if (e.phone.empty()) e.phone = contact;
        }
    }
};

// -------------------------------------------------------------- JSON and CSV

using Record = std::map<std::string, std::string>;

void readRecord(ParsedCalendar& out, const Record& r, size_t number, Instant from, Instant to, int defaultMinutes) {
    auto get = [&](std::initializer_list<const char*> names) {
        for (const char* n : names) {
            auto it = r.find(n);
            if (it != r.end() && !trim(it->second).empty()) return trim(it->second);
        }
        return std::string();
    };
    std::string where = "Skipped record " + std::to_string(number) + ": ";
    auto start = parseDateTime(get({"start", "starts_at", "start_time"}));
    if (!start) return skip(out, where + "its start time is missing or not in the form 2027-01-31T14:30.");

    ImportedEvent e;
    e.start = *start;
    std::string endText = get({"end", "ends_at", "end_time"}), minutes = get({"duration_minutes", "duration"});
    if (!endText.empty()) {
        auto end = parseDateTime(endText);
        if (!end) return skip(out, where + "its end time could not be read.");
        e.end = *end;
    } else {
        char* stop = nullptr;
        double length = minutes.empty() ? defaultMinutes : std::strtod(minutes.c_str(), &stop);
        if ((stop && *stop) || !(length >= 1 && length <= 60 * 24 * 31)) return skip(out, where + "its duration is not valid.");
        e.end = e.start + static_cast<Instant>(length * 60);
        e.lengthAssumed = minutes.empty();
    }
    if (e.end <= e.start) return skip(out, where + "it ends before it starts.");

    std::string alternates = get({"alternates", "alternate_times"});
    for (size_t pos = 0; pos < alternates.size();) {
        size_t semicolon = std::min(alternates.find(';', pos), alternates.size());
        std::string text = trim(alternates.substr(pos, semicolon - pos));
        pos = semicolon + 1;
        if (text.empty() || e.alternates.size() == 5) continue;
        if (auto t = parseDateTime(text)) e.alternates.push_back(*t);
        else warn(out, "Record " + std::to_string(number) + " has an alternate time that could not be read.");
    }
    e.title = get({"title", "summary", "service"});
    e.name = get({"name", "client_name"});
    e.phone = get({"phone", "callback", "client_phone"});
    e.email = get({"email", "client_email"});
    e.callbackTime = get({"callback_time"});
    e.notes = get({"notes", "message", "reason"});
    std::string status = lower(get({"status"}));
    e.cancelled = status == "cancelled" || status == "canceled" || status == "declined";
    e.uid = boundedId(get({"id", "uid"}));
    if (e.uid.empty()) e.uid = "generated:" + sha256Hex(std::to_string(e.start) + "\n" + e.name + "\n" + e.phone + "\n" + e.title);
    e.key = e.uid;
    addEvent(out, std::move(e), from, to);
}

std::vector<Record> jsonRecords(const std::string& content) {
    JsonValue doc;
    try {
        doc = JsonValue::parseStrict(content);
    } catch (const std::runtime_error& e) {
        throw CalendarError(e.what());
    }
    const JsonValue* list = &doc;
    if (doc.type == JsonType::Object) {
        for (const char* key : {"requests", "appointments", "events"}) {
            if (doc.contains(key)) { list = &static_cast<const JsonValue&>(doc)[key]; break; }
        }
    }
    if (list->type != JsonType::Array) throw CalendarError("The JSON file has no list of \"requests\", \"appointments\" or \"events\".");
    std::vector<Record> records;
    for (const auto& item : list->get_array()) {
        Record r;
        for (const auto& field : item.get_object()) {
            const JsonValue& v = field.second;
            if (v.type == JsonType::String) r[lower(field.first)] = v.get_string();
            else if (v.type == JsonType::Number) r[lower(field.first)] = v.serialize();
            else if (v.type == JsonType::Array) {
                for (const auto& part : v.get_array()) r[lower(field.first)] += part.get_string() + ";";
            }
        }
        records.push_back(std::move(r));
    }
    return records;
}

std::vector<std::vector<std::string>> csvRows(const std::string& s) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string cell;
    bool quoted = false;
    auto endRow = [&] {
        row.push_back(cell);
        cell.clear();
        if (row.size() > 1 || !trim(row[0]).empty()) rows.push_back(row);
        row.clear();
    };
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quoted) {
            if (c != '"') cell += c;
            else if (i + 1 < s.size() && s[i + 1] == '"') { cell += '"'; ++i; }
            else quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == ',') { row.push_back(cell); cell.clear(); }
        else if (c == '\n') endRow();
        else if (c != '\r') cell += c;
    }
    if (quoted) throw CalendarError("The CSV file ends inside a quoted value; it may be incomplete.");
    if (!cell.empty() || !row.empty()) endRow();
    return rows;
}

std::vector<Record> csvRecords(const std::string& content) {
    auto rows = csvRows(content);
    std::vector<std::string> header;
    bool hasStart = false;
    if (!rows.empty()) {
        for (const auto& h : rows[0]) {
            header.push_back(lower(trim(h)));
            hasStart = hasStart || header.back() == "start" || header.back() == "starts_at" || header.back() == "start_time";
        }
    }
    if (!hasStart) throw CalendarError("This is not an iCalendar, JSON or CSV scheduling file (a CSV file needs a \"start\" column).");
    std::vector<Record> records;
    for (size_t i = 1; i < rows.size(); ++i) {
        Record r;
        for (size_t c = 0; c < header.size() && c < rows[i].size(); ++c) r[header[c]] = rows[i][c];
        records.push_back(std::move(r));
    }
    return records;
}

}  // namespace

ParsedCalendar parseCalendar(const std::string& raw, Instant from, Instant to, int defaultMinutes) {
    std::string content = trim(raw.compare(0, 3, "\xEF\xBB\xBF") == 0 ? raw.substr(3) : raw);
    ParsedCalendar out;
    if (lower(content.substr(0, 15)) == "begin:vcalendar") {
        const std::string tail = "end:vcalendar";
        if (content.size() < tail.size() || lower(content.substr(content.size() - tail.size())) != tail) {
            throw CalendarError("The calendar file is incomplete.");
        }
        static std::mutex libicalMutex;  // its time zone cache is shared, mutable state
        std::lock_guard<std::mutex> lock(libicalMutex);
        IcsReader(out, from, to, defaultMinutes).read(content);
        return out;
    }
    bool json = !content.empty() && (content[0] == '{' || content[0] == '[');
    auto records = json ? jsonRecords(content) : csvRecords(content);
    std::set<std::string> keys;
    for (size_t i = 0; i < records.size(); ++i) readRecord(out, records[i], i + 1, from, to, defaultMinutes);
    for (auto it = out.events.begin(); it != out.events.end();) {
        if (keys.insert(it->key).second) { ++it; continue; }
        skip(out, "Skipped a second record with the id \"" + it->key + "\".");
        it = out.events.erase(it);
    }
    return out;
}
