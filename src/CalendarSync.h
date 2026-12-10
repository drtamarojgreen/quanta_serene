#ifndef CALENDARSYNC_H
#define CALENDARSYNC_H

#include <functional>
#include <string>

#include "CalendarParser.h"
#include "Database.h"

struct SyncCounts { int added = 0, changed = 0, removed = 0; };

/// Merges a source's current content into the schedule.
///
/// Busy calendars are mirrored. Request files are merged with what staff decided: new
/// requests arrive as pending and a cancellation cancels. Clients cannot change the time
/// of an appointment, so a different time is only flagged for staff, as is a request that
/// vanishes (booking sites prune old records).
SyncCounts applyCalendar(Database::Transaction& tx, int sourceId, const std::string& name, const std::string& purpose,
                         const ParsedCalendar& parsed, Instant from, Instant to);

using Fetcher = std::function<std::string(const std::string& url)>;

/// Brings one source up to date and records the outcome on it. `fetch` is needed only
/// for sources with a web address. Returns the error, or "" on success.
std::string syncSource(Database& db, int sourceId, const Fetcher& fetch);

/// Syncs every source that is due. Returns how many were checked.
int syncDueSources(Database& db, int intervalSeconds, const Fetcher& fetch);

std::string toHex(const std::string& bytes);
std::string fromHex(const std::string& hex);

#endif
