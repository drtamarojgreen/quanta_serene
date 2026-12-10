#include "TimeUtil.h"

#include <cstdio>
#include <ctime>
#include <stdexcept>
#include <tuple>

#include "Platform.h"

namespace {

DateStyle style;

const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

// Calendar arithmetic without time zones, for any year (Howard Hinnant's algorithms).
std::int64_t dayNumber(int y, int m, int d) {
    y -= m <= 2;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = static_cast<int>(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
Date fromDayNumber(std::int64_t z) {
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int doe = static_cast<int>(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, month = mp + (mp < 10 ? 3 : -9);
    return {static_cast<int>(yoe + era * 400) + (month <= 2), month, doy - (153 * mp + 2) / 5 + 1};
}

std::string padded(int n, int width = 2) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%0*d", width, n);
    return buf;
}

std::string byPattern(const std::string& pattern, const Date& d) {
    std::string out;
    for (size_t i = 0; i < pattern.size();) {
        const char c = pattern[i];
        size_t n = 1;
        while (i + n < pattern.size() && pattern[i + n] == c) ++n;
        if (c == 'Y' && n == 4) out += padded(d.year, 4);
        else if (c == 'M' && n <= 4) out += n == 4 ? kMonths[d.month - 1] : n == 3 ? std::string(kMonths[d.month - 1]).substr(0, 3) : n == 2 ? padded(d.month) : std::to_string(d.month);
        else if (c == 'D' && n <= 2) out += n == 2 ? padded(d.day) : std::to_string(d.day);
        else if (c == 'd' && n == 4) out += kDays[weekday(d)];
        else if (c == 'd' && n == 3) out += formatWeekday(d);
        else out += pattern.substr(i, n);
        i += n;
    }
    return out;
}

/// Reads exactly `count` digits at `pos`.
bool digits(const std::string& s, size_t& pos, int count, int& out) {
    out = 0;
    for (int i = 0; i < count; ++i, ++pos) {
        if (pos >= s.size() || s[pos] < '0' || s[pos] > '9') return false;
        out = out * 10 + (s[pos] - '0');
    }
    return true;
}

bool symbol(const std::string& s, size_t& pos, char c) {
    if (pos >= s.size() || s[pos] != c) return false;
    ++pos;
    return true;
}

}  // namespace

bool Date::operator<(const Date& o) const {
    return std::tie(year, month, day) < std::tie(o.year, o.month, o.day);
}

std::optional<DateStyle> DateStyle::named(const std::string& name) {
    if (name == "us") return DateStyle();
    if (name == "european") return DateStyle{"ddd D MMM", "ddd D MMM YYYY", "dddd D MMMM YYYY", "DD/MM/YYYY", true, true};
    if (name == "iso") return DateStyle{"ddd YYYY-MM-DD", "ddd YYYY-MM-DD", "dddd YYYY-MM-DD", "YYYY-MM-DD", true, false};
    return std::nullopt;
}

void DateStyle::check(const std::string& pattern) {
    if (pattern.find('D') == std::string::npos || pattern.find('M') == std::string::npos || pattern.size() > 40) {
        throw std::runtime_error("a date pattern shows at least the day (D or DD) and the month (M to MMMM), e.g. ddd, MMM D");
    }
}

void setDateStyle(const DateStyle& s) { style = s; }
const DateStyle& dateStyle() { return style; }

void setBusinessTimeZone(const std::string& zone) {
    if (!platform::setTimeZone(zone)) throw std::runtime_error("Unknown time zone \"" + zone + "\". Use an IANA name such as America/New_York.");
}

Instant nowInstant() { return static_cast<Instant>(std::time(nullptr)); }

Date addDays(const Date& d, int days) { return fromDayNumber(dayNumber(d.year, d.month, d.day) + days); }
int weekday(const Date& d) { return static_cast<int>(((dayNumber(d.year, d.month, d.day) + 4) % 7 + 7) % 7); }

Date localDate(Instant t) {
    const std::tm tm = platform::localTime(t);
    return {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday};
}

int minuteOfDay(Instant t) {
    const std::tm tm = platform::localTime(t);
    return tm.tm_hour * 60 + tm.tm_min;
}

Instant localInstant(const Date& d, int minuteOfDay, int second) {
    std::tm tm{};
    tm.tm_year = d.year - 1900;
    tm.tm_mon = d.month - 1;
    tm.tm_mday = d.day;
    tm.tm_hour = minuteOfDay / 60;
    tm.tm_min = minuteOfDay % 60;
    tm.tm_sec = second;
    return platform::fromLocalTime(tm);
}

static std::optional<Date> readDate(const std::string& s, size_t& pos) {
    Date d;
    if (!digits(s, pos, 4, d.year) || !symbol(s, pos, '-') || !digits(s, pos, 2, d.month) ||
        !symbol(s, pos, '-') || !digits(s, pos, 2, d.day)) return std::nullopt;
    // Normalising changes impossible dates such as Feb 30, which is how they are caught.
    if (d.year < 1970 || d.year > 2200 || !(addDays(d, 0) == d)) return std::nullopt;
    return d;
}

std::optional<Date> parseDate(const std::string& s) {
    size_t pos = 0;
    auto d = readDate(s, pos);
    return d && pos == s.size() ? d : std::nullopt;
}

std::optional<Date> parseTypedDate(const std::string& s) {
    if (auto iso = parseDate(s)) return iso;
    int parts[3] = {0, 0, 0}, n = 0, digitsIn = 0;
    char separator = 0;
    for (char c : s) {
        if (c >= '0' && c <= '9') {
            if (++digitsIn > 4) return std::nullopt;
            parts[n] = parts[n] * 10 + (c - '0');
        } else if ((c == '/' || c == '.') && digitsIn && n < 2 && (!separator || separator == c)) {
            separator = c;
            ++n;
            digitsIn = 0;
        } else {
            return std::nullopt;
        }
    }
    if (n != 2 || digitsIn != 4) return std::nullopt;
    const bool dayFirst = style.dayFirst || separator == '.';  // nobody writes the month first with points
    return parseDate(padded(parts[2], 4) + "-" + padded(parts[dayFirst ? 1 : 0]) + "-" + padded(parts[dayFirst ? 0 : 1]));
}

std::optional<int> parseClock(const std::string& s) {
    size_t pos = 0;
    int h, m;
    if (!digits(s, pos, 2, h) || !symbol(s, pos, ':') || !digits(s, pos, 2, m) || pos != s.size()) return std::nullopt;
    if (m > 59 || h * 60 + m > 24 * 60) return std::nullopt;
    return h * 60 + m;
}

std::optional<Instant> parseDateTime(const std::string& s) {
    size_t pos = 0;
    auto d = readDate(s, pos);
    if (!d || (!symbol(s, pos, 'T') && !symbol(s, pos, ' '))) return std::nullopt;
    int h, m, sec = 0;
    if (!digits(s, pos, 2, h) || !symbol(s, pos, ':') || !digits(s, pos, 2, m)) return std::nullopt;
    if (symbol(s, pos, ':')) {
        if (!digits(s, pos, 2, sec)) return std::nullopt;
        if (symbol(s, pos, '.')) while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') ++pos;
    }
    if (h > 23 || m > 59 || sec > 59) return std::nullopt;
    if (pos == s.size()) return localInstant(*d, h * 60 + m, sec);

    int offset = 0;
    if (!symbol(s, pos, 'Z')) {
        int sign = symbol(s, pos, '+') ? 1 : symbol(s, pos, '-') ? -1 : 0;
        int oh, om;
        if (!sign || !digits(s, pos, 2, oh)) return std::nullopt;
        symbol(s, pos, ':');
        if (!digits(s, pos, 2, om) || oh > 14 || om > 59) return std::nullopt;
        offset = sign * (oh * 60 + om) * 60;
    }
    if (pos != s.size()) return std::nullopt;
    return dayNumber(d->year, d->month, d->day) * 86400 + h * 3600 + m * 60 + sec - offset;
}

std::string isoDate(const Date& d) { return padded(d.year, 4) + "-" + padded(d.month) + "-" + padded(d.day); }
std::string clockValue(int minute) { return padded(minute / 60) + ":" + padded(minute % 60); }
std::string localInputValue(Instant t) { return isoDate(localDate(t)) + "T" + clockValue(minuteOfDay(t)); }

std::string utcStamp(Instant t) {
    const std::int64_t day = t >= 0 ? t / 86400 : (t - 86399) / 86400;
    const int second = static_cast<int>(t - day * 86400);
    const Date d = fromDayNumber(day);
    return padded(d.year, 4) + padded(d.month) + padded(d.day) + "T" + padded(second / 3600) + padded(second / 60 % 60) + padded(second % 60) + "Z";
}

std::string mailDate(Instant t) {
    const std::string s = utcStamp(t);
    const Date d{std::stoi(s.substr(0, 4)), std::stoi(s.substr(4, 2)), std::stoi(s.substr(6, 2))};
    return byPattern("ddd, DD MMM YYYY ", d) + s.substr(9, 2) + ":" + s.substr(11, 2) + ":" + s.substr(13, 2) + " +0000";
}

std::string formatWeekday(const Date& d) { return std::string(kDays[weekday(d)]).substr(0, 3); }
std::string formatDate(const Date& d) { return byPattern(style.shortDate, d); }
std::string formatDateYear(const Date& d) { return byPattern(style.mediumDate, d); }
std::string formatNumericDate(const Date& d) { return byPattern(style.numericDate, d); }
std::string formatLongDate(const Date& d) { return byPattern(style.longDate, d); }

std::string formatTime(Instant t) {
    const int m = minuteOfDay(t);
    if (style.clock24) return clockValue(m);
    return std::to_string((m / 60 + 11) % 12 + 1) + ":" + padded(m % 60) + (m < 720 ? " AM" : " PM");
}

std::string formatHour(int m) {
    m %= 1440;
    return style.clock24 ? clockValue(m) : std::to_string((m / 60 + 11) % 12 + 1) + (m < 720 ? " AM" : " PM");
}

std::string shortTime(Instant t) {
    const int m = minuteOfDay(t);
    if (style.clock24) return std::to_string(m / 60) + ":" + padded(m % 60);
    return std::to_string((m / 60 + 11) % 12 + 1) + (m % 60 ? ":" + padded(m % 60) : "") + (m < 720 ? "a" : "p");
}

std::string formatDateTime(Instant t) { return formatDate(localDate(t)) + ", " + formatTime(t); }
std::string zoneAbbreviation(Instant t) { return platform::zoneAbbreviation(t); }

std::string formatRange(Instant start, Instant end) {
    if (minuteOfDay(start) == 0 && minuteOfDay(end) == 0 && end > start) {
        const Date first = localDate(start), last = addDays(localDate(end), -1);
        return first == last ? "All day" : formatDate(first) + " – " + formatDate(last) + ", all day";
    }
    if (localDate(start) == localDate(end)) return formatTime(start) + " – " + formatTime(end);
    return formatDateTime(start) + " – " + formatDateTime(end);
}
