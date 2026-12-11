// SDD Suite 2: Scheduling & Availability Specifications
// Covers OfficeHours parsing/formatting, Availability openSlots/openBlocks,
// Schedule withinHours/Settings::on, Recurring Frequency stepping, and ICS export.

#include "sdd_framework.h"

#include <string>
#include <vector>

#include "../src/AppointmentBook.h"
#include "../src/Availability.h"
#include "../src/OfficeHours.h"
#include "../src/Schedule.h"
#include "../src/StaffSchedule.h"
#include "../src/TimeUtil.h"

int main() {
    setBusinessTimeZone("UTC");
    setDateStyle(*DateStyle::named("us"));

    sdd::Suite suite("Scheduling Engine, Office Hours, Recurrence & ICS Export");

    // --------------------------------------------------------- SPEC-HRS-*
    suite.add("SPEC-HRS-001", "parseHours() parses working-day shorthand, split shifts, 24h ranges, am/pm, and 'closed'", [] {
        auto standard = parseHours("9-5");
        EXPECT_EQ(standard.size(), static_cast<size_t>(1));
        EXPECT_EQ(standard[0].opens, 9 * 60);
        EXPECT_EQ(standard[0].closes, 17 * 60);

        auto split = parseHours("9-12 1-5");
        EXPECT_EQ(split.size(), static_cast<size_t>(2));
        EXPECT_EQ(split[0].opens, 9 * 60);
        EXPECT_EQ(split[0].closes, 12 * 60);
        EXPECT_EQ(split[1].opens, 13 * 60);
        EXPECT_EQ(split[1].closes, 17 * 60);

        auto exact = parseHours("08:30-12:00, 13:30-18:00");
        EXPECT_EQ(exact.size(), static_cast<size_t>(2));
        EXPECT_EQ(exact[0].opens, 510);
        EXPECT_EQ(exact[1].closes, 1080);

        EXPECT_TRUE(parseHours("closed").empty());
    });

    suite.add("SPEC-HRS-002", "parseHours() rejects overlapping intervals, inverted bounds, and >6 blocks", [] {
        EXPECT_THROWS(parseHours("9-13 12-17"), UserError);
        EXPECT_THROWS(parseHours("17:00-09:00"), UserError);
        EXPECT_THROWS(parseHours("not-hours"), UserError);
        EXPECT_THROWS(parseHours("08:00-09:00 09:00-10:00 10:00-11:00 11:00-12:00 12:00-13:00 13:00-14:00 14:00-15:00"), UserError);
    });

    suite.add("SPEC-HRS-003", "hoursText() and shortHours() format office hours and closed days consistently", [] {
        auto split = parseHours("9-12 1-5");
        EXPECT_EQ(hoursText(split), std::string("9:00 AM – 12:00 PM, 1:00 PM – 5:00 PM"));
        EXPECT_EQ(shortHours(split), std::string("9a-12p, 1p-5p"));
        EXPECT_EQ(hoursText({}), std::string("closed"));
        EXPECT_EQ(shortHours({}), std::string("closed"));
    });

    // --------------------------------------------------------- SPEC-AVL-*
    suite.add("SPEC-AVL-001", "Settings::on() prefers special-day overrides (including holiday closure) over weekday hours", [] {
        Settings s;
        const Date monday{2027, 1, 4};  // weekday 1
        s.hours[1] = {{9 * 60, 17 * 60}};
        EXPECT_EQ(s.on(monday).size(), static_cast<size_t>(1));

        s.special[monday] = {{10 * 60, 14 * 60}};
        EXPECT_EQ(s.on(monday).size(), static_cast<size_t>(1));
        EXPECT_EQ(s.on(monday)[0].opens, 10 * 60);

        s.special[monday] = {};  // Holiday closure
        EXPECT_TRUE(s.on(monday).empty());
    });

    suite.add("SPEC-AVL-002", "withinHours() accepts ranges within one continuous shift and rejects breaks or cross-day spans", [] {
        Settings s;
        const Date monday{2027, 1, 4};
        s.hours[1] = {{9 * 60, 12 * 60}, {13 * 60, 17 * 60}};

        EXPECT_TRUE(withinHours(s, localInstant(monday, 9 * 60), localInstant(monday, 10 * 60)));
        EXPECT_FALSE(withinHours(s, localInstant(monday, 11 * 60 + 30), localInstant(monday, 13 * 60 + 30)));
        EXPECT_FALSE(withinHours(s, localInstant(monday, 16 * 60), localInstant(addDays(monday, 1), 9 * 60)));
    });

    suite.add("SPEC-AVL-003", "openSlots() enforces office hours, busy blocks, minNoticeMinutes, and horizonDays", [] {
        Settings s;
        s.appointmentMinutes = 30;
        s.minNoticeMinutes = 120;
        s.horizonDays = 14;
        const Date monday{2027, 1, 4};
        s.hours[1] = {{9 * 60, 11 * 60}};  // 4 potential 30m slots: 9:00, 9:30, 10:00, 10:30

        const Instant now = localInstant(monday, 7 * 60 + 15);  // min notice cutoff = 9:15 -> 9:00 excluded
        std::vector<Interval> busy = {{localInstant(monday, 10 * 60), localInstant(monday, 10 * 60 + 30)}};  // 10:00 blocked
        auto slots = openSlots(s, monday, busy, now);
        EXPECT_EQ(slots.size(), static_cast<size_t>(2));
        EXPECT_EQ(minuteOfDay(slots[0]), 9 * 60 + 30);
        EXPECT_EQ(minuteOfDay(slots[1]), 10 * 60 + 30);

        // Beyond horizon -> empty
        const Date farDay = addDays(monday, 30);
        s.hours[weekday(farDay)] = {{9 * 60, 11 * 60}};
        EXPECT_TRUE(openSlots(s, farDay, {}, now).empty());
    });

    suite.add("SPEC-AVL-004", "openBlocks() coalesces contiguous slots into continuous stretches and preserves gaps", [] {
        const Date monday{2027, 1, 4};
        std::vector<Instant> slots = {
            localInstant(monday, 9 * 60),
            localInstant(monday, 9 * 60 + 30),
            localInstant(monday, 11 * 60),
        };
        auto blocks = openBlocks(slots, 30);
        EXPECT_EQ(blocks.size(), static_cast<size_t>(2));
        EXPECT_EQ(minuteOfDay(blocks[0].start), 9 * 60);
        EXPECT_EQ(minuteOfDay(blocks[0].end), 10 * 60);
        EXPECT_EQ(minuteOfDay(blocks[1].start), 11 * 60);
        EXPECT_EQ(minuteOfDay(blocks[1].end), 11 * 60 + 30);
    });

    // --------------------------------------------------------- SPEC-REC-*
    suite.add("SPEC-REC-001", "parseFrequency() accepts named words and compact N(d|w|m) codes and rejects invalid syntax", [] {
        auto w = parseFrequency("weekly");
        EXPECT_TRUE(w.has_value());
        EXPECT_EQ(w->code(), std::string("1w"));
        EXPECT_EQ(w->label(), std::string("weekly"));

        auto bi = parseFrequency("biweekly");
        EXPECT_TRUE(bi.has_value());
        EXPECT_EQ(bi->code(), std::string("2w"));

        auto custom = parseFrequency("3w");
        EXPECT_TRUE(custom.has_value());
        EXPECT_EQ(custom->count, 3);
        EXPECT_EQ(custom->unit, 'w');

        EXPECT_FALSE(parseFrequency("0w").has_value());
        EXPECT_FALSE(parseFrequency("yearly").has_value());
    });

    suite.add("SPEC-REC-002", "step() advances daily, weekly, and nth-weekday monthly series accurately", [] {
        const Date jan4{2027, 1, 4};  // 1st Monday of January 2027
        EXPECT_EQ(isoDate(step(jan4, *parseFrequency("daily"), 3)), std::string("2027-01-07"));
        EXPECT_EQ(isoDate(step(jan4, *parseFrequency("biweekly"), 2)), std::string("2027-02-01"));

        // 2027-01-04 is 1st Monday -> 1 month later is 1st Monday of Feb 2027 (2027-02-01)
        const Date nextMonth = step(jan4, *parseFrequency("monthly"), 1);
        EXPECT_EQ(isoDate(nextMonth), std::string("2027-02-01"));
        EXPECT_EQ(weekday(nextMonth), 1);

        // 5th Friday of Jan 2027 is 2027-01-29 -> Feb 2027 has no 5th Friday, falls back to last Friday (2027-02-26)
        const Date fifthFri{2027, 1, 29};
        const Date febFri = step(fifthFri, *parseFrequency("monthly"), 1);
        EXPECT_EQ(isoDate(febFri), std::string("2027-02-26"));
        EXPECT_EQ(weekday(febFri), 5);
    });

    // --------------------------------------------------------- SPEC-ICS-*
    suite.add("SPEC-ICS-001", "clientNumber() formats canonical C-prefixed IDs and exportIcs() emits valid VCALENDAR", [] {
        EXPECT_EQ(clientNumber(7), std::string("C7"));

        Entry e;
        e.id = 42;
        e.appointment = true;
        e.status = "confirmed";
        e.name = "Ana Ruiz";
        e.title = "Intake, Session; 1";
        e.start = localInstant({2027, 1, 4}, 10 * 60);
        e.end = localInstant({2027, 1, 4}, 10 * 60 + 30);
        e.origin = "Staff";

        const std::string ics = exportIcs({e});
        EXPECT_CONTAINS(ics, "BEGIN:VCALENDAR");
        EXPECT_CONTAINS(ics, "BEGIN:VEVENT");
        EXPECT_CONTAINS(ics, "DTSTART:20270104T100000Z");
        EXPECT_CONTAINS(ics, "DTEND:20270104T103000Z");
        EXPECT_CONTAINS(ics, "Ana Ruiz");
        EXPECT_CONTAINS(ics, "END:VEVENT");
        EXPECT_CONTAINS(ics, "END:VCALENDAR");
    });

    return suite.run();
}
