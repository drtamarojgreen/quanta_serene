#ifndef TIMEUTIL_H
#define TIMEUTIL_H

#include <cstdint>
#include <optional>
#include <string>

/// Seconds since the Unix epoch. Every instant in the application is one of these;
/// "local" always means the business time zone, set once at start-up.
using Instant = std::int64_t;

struct Date {
    int year = 1970, month = 1, day = 1;
    bool operator==(const Date& o) const { return year == o.year && month == o.month && day == o.day; }
    bool operator<(const Date& o) const;
};

/// How dates and times are shown to people. In patterns, YYYY is the year, MMMM, MMM, MM and M
/// the month, DD and D the day, and dddd and ddd the weekday; anything else is copied.
struct DateStyle {
    std::string shortDate = "ddd, MMM D";            ///< Mon, Jan 4
    std::string mediumDate = "ddd, MMM D, YYYY";     ///< Mon, Jan 4, 2027
    std::string longDate = "dddd, MMMM D, YYYY";     ///< Monday, January 4, 2027
    std::string numericDate = "YYYY-MM-DD";           ///< in lists
    bool clock24 = false;
    bool dayFirst = false;                           ///< how 4/1/2027 is read
    static std::optional<DateStyle> named(const std::string& name);  ///< us, european, iso
    static void check(const std::string& pattern);   ///< throws if it shows no day or month
};
void setDateStyle(const DateStyle& style);
const DateStyle& dateStyle();

/// Makes `zone` (an IANA name) the business time zone. Throws if it is unknown: some
/// systems would otherwise silently fall back to UTC.
void setBusinessTimeZone(const std::string& zone);

Instant nowInstant();
Date addDays(const Date& d, int days);
int weekday(const Date& d);  ///< 0 = Sunday ... 6 = Saturday
Date localDate(Instant t);
int minuteOfDay(Instant t);
Instant localInstant(const Date& d, int minuteOfDay, int second = 0);

std::optional<Date> parseDate(const std::string& text);  ///< YYYY-MM-DD
std::optional<Date> parseTypedDate(const std::string& text);  ///< or 1/4/2027, 4.1.2027 according to the style
/// ISO 8601 date-time. Without an offset it is read as business-local time.
std::optional<Instant> parseDateTime(const std::string& text);
std::optional<int> parseClock(const std::string& text);  ///< HH:MM to minute of day

// For machines and forms, always the same:
std::string isoDate(const Date& d);
std::string clockValue(int minuteOfDay);     ///< 09:30
std::string localInputValue(Instant t);      ///< 2027-01-04T09:30
std::string utcStamp(Instant t);             ///< 20270104T143000Z, for iCalendar
std::string mailDate(Instant t);             ///< Mon, 04 Jan 2027 14:30:00 +0000

// For people, in the date style that is set. Without one:
std::string formatTime(Instant t);           ///< 9:30 AM
std::string formatHour(int minuteOfDay);     ///< 9 AM
std::string shortTime(Instant t);            ///< 9a, 9:30a, 12p
std::string formatDate(const Date& d);       ///< Mon, Jan 4
std::string formatDateYear(const Date& d);   ///< Mon, Jan 4, 2027
std::string formatLongDate(const Date& d);   ///< Monday, January 4, 2027
std::string formatNumericDate(const Date& d);  ///< 2027-01-04
std::string formatWeekday(const Date& d);    ///< Mon
std::string formatDateTime(Instant t);       ///< Mon, Jan 4, 9:30 AM
std::string formatRange(Instant start, Instant end);
std::string zoneAbbreviation(Instant t);

#endif
