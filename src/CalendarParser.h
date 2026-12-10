#ifndef CALENDARPARSER_H
#define CALENDARPARSER_H

#include <stdexcept>
#include <string>
#include <vector>

#include "TimeUtil.h"

/// One dated occurrence read from a calendar or scheduling file.
struct ImportedEvent {
    std::string uid;  ///< identifies the event (shared by all occurrences of a series)
    std::string key;  ///< identifies this occurrence within the file
    Instant start = 0, end = 0;
    bool cancelled = false;
    bool lengthAssumed = false;  ///< the file gave no end, so the default length was used
    bool transparent = false;  ///< marked "free": does not block time
    std::vector<Instant> alternates;  ///< other times the client could come
    std::string title, name, phone, email, callbackTime, notes;
};

struct ParsedCalendar {
    std::vector<ImportedEvent> events;
    std::vector<std::string> warnings;
    int skipped = 0;  ///< records that could not be read
};

struct CalendarError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// Reads an iCalendar, JSON or CSV file (detected from its content) and returns the
/// occurrences overlapping [from, to), with recurring events expanded. Throws
/// CalendarError if the file as a whole is unreadable or truncated, so that callers
/// never mistake an error page for an empty calendar.
ParsedCalendar parseCalendar(const std::string& content, Instant from, Instant to, int defaultMinutes);

#endif
