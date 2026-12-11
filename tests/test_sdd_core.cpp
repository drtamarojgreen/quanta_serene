// SDD Suite 1: Core Specifications
// Covers Text sanitization, JSON parsing/serialization, Time/Date formatting, and Config parsing.

#include "sdd_framework.h"

#include <stdexcept>
#include <string>

#include "../src/Config.h"
#include "../src/Json.h"
#include "../src/Text.h"
#include "../src/TimeUtil.h"

int main() {
    setBusinessTimeZone("UTC");
    setDateStyle(*DateStyle::named("us"));

    sdd::Suite suite("Core Utilities, JSON, Time & Configuration");

    // --------------------------------------------------------- SPEC-TXT-*
    suite.add("SPEC-TXT-001", "trim() removes leading/trailing ASCII whitespace and lower() folds A-Z only", [] {
        EXPECT_EQ(trim("  \t\r\n hello world \v\f "), std::string("hello world"));
        EXPECT_EQ(trim("   \t\n  "), std::string(""));
        EXPECT_EQ(lower("QuantaSerene-2026!"), std::string("quantaserene-2026!"));
    });

    suite.add("SPEC-TXT-002", "escapeHtml() encodes all five HTML-significant characters", [] {
        EXPECT_EQ(escapeHtml("<script>alert(\"x\" & 'y')</script>"),
                  std::string("&lt;script&gt;alert(&quot;x&quot; &amp; &#39;y&#39;)&lt;/script&gt;"));
    });

    suite.add("SPEC-TXT-003", "cleanText() drops NULs, C0/C1 control codes, and invalid UTF-8 while preserving valid multibyte characters without splitting", [] {
        std::string dirty = std::string("Hi") + '\0' + "\x1B[31m" + "\xC2\x9B" + "\xFF\xFE" + " café\nnext";
        const std::string cleaned = cleanText(dirty, 100);
        EXPECT_EQ(cleaned, std::string("Hi[31m café\nnext"));
        // "café" is 5 bytes ('c','a','f',0xC3,0xA9). Max 4 bytes must not split 'é'.
        EXPECT_EQ(cleanText("café", 4), std::string("caf"));
        EXPECT_EQ(cleanText("café", 5), std::string("café"));
    });

    suite.add("SPEC-TXT-004", "oneLine() flattens line breaks and tabs to spaces", [] {
        EXPECT_EQ(oneLine("  Dana\tReyes\r\nLMFT  ", 100), std::string("Dana Reyes  LMFT"));
    });

    suite.add("SPEC-TXT-005", "validPhone() and validEmail() enforce structural validation contracts", [] {
        EXPECT_TRUE(validPhone("+1 (555) 234-5678 ext 42"));
        EXPECT_FALSE(validPhone("123-456"));
        EXPECT_FALSE(validPhone("555-123-4567; DROP TABLE"));
        EXPECT_TRUE(validEmail("dana.reyes@greenhouse.org"));
        EXPECT_FALSE(validEmail("not-an-email"));
        EXPECT_FALSE(validEmail("two@@example.com"));
        EXPECT_FALSE(validEmail("trailing@dot."));
        EXPECT_FALSE(validEmail("bad space@example.com"));
    });

    // --------------------------------------------------------- SPEC-JSON-*
    suite.add("SPEC-JSON-001", "JsonValue::parseStrict() parses nested objects, arrays, escapes, booleans, numbers, and null", [] {
        const std::string doc = R"({
            "name": "Dana \"Dr.\" Reyes\nLine2",
            "active": true,
            "count": 42,
            "missing": null,
            "slots": [9, 10.5, false]
        })";
        const JsonValue v = JsonValue::parseStrict(doc);
        EXPECT_EQ(v["name"].get_string(), std::string("Dana \"Dr.\" Reyes\nLine2"));
        EXPECT_TRUE(v["active"].get_bool());
        EXPECT_EQ(v["count"].get_int(), 42);
        EXPECT_TRUE(v["missing"].type == JsonType::Null);
        EXPECT_EQ(v["slots"].size(), static_cast<size_t>(3));
        EXPECT_EQ(v["slots"][0].get_int(), 9);
        EXPECT_FALSE(v["slots"][2].get_bool());
    });

    suite.add("SPEC-JSON-002", "JsonValue::serialize() round-trips through parseStrict() losslessly", [] {
        JsonValue obj = JsonValue::object();
        obj["title"] = "Session\t#1";
        JsonValue arr = JsonValue::array();
        arr.push_back(1);
        arr.push_back("two");
        obj["items"] = arr;

        JsonValue again = JsonValue::parseStrict(obj.serialize(2));
        EXPECT_EQ(again["title"].get_string(), std::string("Session\t#1"));
        EXPECT_EQ(again["items"].size(), static_cast<size_t>(2));
        EXPECT_EQ(again["items"][1].get_string(), std::string("two"));
    });

    suite.add("SPEC-JSON-003", "Malformed JSON returns Null from parse() and throws from parseStrict()", [] {
        EXPECT_TRUE(JsonValue::parse("{bad json").type == JsonType::Null);
        EXPECT_THROWS(JsonValue::parseStrict("{bad json"), std::runtime_error);
        EXPECT_THROWS(JsonValue::parseStrict("[1, 2,]"), std::runtime_error);
        EXPECT_THROWS(JsonValue::parseStrict("{\"a\":1} trailing"), std::runtime_error);
    });

    // --------------------------------------------------------- SPEC-TIME-*
    suite.add("SPEC-TIME-001", "Date arithmetic handles leap years, month rollovers, and weekday calculation", [] {
        Date d{2024, 2, 28};
        Date leap = addDays(d, 1);
        EXPECT_EQ(isoDate(leap), std::string("2024-02-29"));
        EXPECT_EQ(isoDate(addDays(leap, 1)), std::string("2024-03-01"));
        Date nonLeap{2027, 2, 28};
        EXPECT_EQ(isoDate(addDays(nonLeap, 1)), std::string("2027-03-01"));
        // 2027-01-04 is a Monday (weekday == 1).
        EXPECT_EQ(weekday({2027, 1, 4}), 1);
        EXPECT_EQ(weekday({2027, 1, 3}), 0);
    });

    suite.add("SPEC-TIME-002", "parseDate(), parseTypedDate(), parseClock(), and parseDateTime() validate inputs strictly", [] {
        auto d = parseDate("2027-03-15");
        EXPECT_TRUE(d.has_value());
        EXPECT_EQ(d->year, 2027);
        EXPECT_EQ(d->month, 3);
        EXPECT_EQ(d->day, 15);
        EXPECT_FALSE(parseDate("2027-02-29").has_value());

        setDateStyle(*DateStyle::named("us"));
        auto us = parseTypedDate("03/15/2027");
        EXPECT_TRUE(us.has_value());
        EXPECT_EQ(isoDate(*us), std::string("2027-03-15"));

        setDateStyle(*DateStyle::named("european"));
        auto eu = parseTypedDate("15/03/2027");
        EXPECT_TRUE(eu.has_value());
        EXPECT_EQ(isoDate(*eu), std::string("2027-03-15"));
        setDateStyle(*DateStyle::named("us"));

        EXPECT_EQ(*parseClock("09:30"), 570);
        EXPECT_FALSE(parseClock("25:00").has_value());

        auto dt = parseDateTime("2027-01-04T14:30:00Z");
        EXPECT_TRUE(dt.has_value());
        EXPECT_EQ(utcStamp(*dt), std::string("20270104T143000Z"));
    });

    suite.add("SPEC-TIME-003", "DateStyle presets and pattern validation format dates/times consistently", [] {
        EXPECT_TRUE(DateStyle::named("us").has_value());
        EXPECT_TRUE(DateStyle::named("european").has_value());
        EXPECT_TRUE(DateStyle::named("iso").has_value());
        EXPECT_FALSE(DateStyle::named("mars").has_value());
        EXPECT_THROWS(DateStyle::check("YYYY"), std::runtime_error);
        EXPECT_NO_THROW(DateStyle::check("YYYY-MM-DD"));

        Date monday{2027, 1, 4};
        setDateStyle(*DateStyle::named("us"));
        EXPECT_EQ(formatLongDate(monday), std::string("Monday, January 4, 2027"));
        EXPECT_EQ(formatTime(localInstant(monday, 9 * 60 + 30)), std::string("9:30 AM"));

        setDateStyle(*DateStyle::named("iso"));
        EXPECT_EQ(formatTime(localInstant(monday, 14 * 60 + 5)), std::string("14:05"));
        setDateStyle(*DateStyle::named("us"));
    });

    // --------------------------------------------------------- SPEC-CFG-*
    suite.add("SPEC-CFG-001", "parseConfig() applies valid settings, comments, BOM, and date_format presets", [] {
        const std::string text = "\xEF\xBB\xBF# QuantaSerene config\n"
                                 "[schedule]\n"
                                 "day_start = 08:00\n"
                                 "day_end = 20:00\n"
                                 "office_start = 09:00\n"
                                 "office_end = 17:30\n"
                                 "date_format = european\n"
                                 "time_format = 12\n"
                                 "administrators = one\n"
                                 "database_path = ~/.quanta/clinic\n"
                                 "database_port = 5444\n"
                                 "database_url = \"postgresql://staff@localhost:5444/schedule\"\n";
        Config c = parseConfig(text, "test.conf");
        EXPECT_EQ(c.dayStart, 480);
        EXPECT_EQ(c.dayEnd, 1200);
        EXPECT_EQ(c.officeStart, 540);
        EXPECT_EQ(c.officeEnd, 1050);
        EXPECT_TRUE(c.dates.dayFirst);
        EXPECT_FALSE(c.dates.clock24);
        EXPECT_FALSE(c.severalAdministrators);
        EXPECT_EQ(c.databasePath, std::string("~/.quanta/clinic"));
        EXPECT_EQ(c.databasePort, 5444);
        EXPECT_EQ(c.databaseUrl, std::string("postgresql://staff@localhost:5444/schedule"));
    });

    suite.add("SPEC-CFG-002", "parseConfig() rejects unknown keys, duplicate keys, non-hour bounds, and invalid ranges", [] {
        EXPECT_THROWS(parseConfig("unknown_key = 1\n", "test.conf"), std::runtime_error);
        EXPECT_THROWS(parseConfig("database_port = 5433\ndatabase_port = 5434\n", "test.conf"), std::runtime_error);
        EXPECT_THROWS(parseConfig("day_start = 08:30\n", "test.conf"), std::runtime_error);
        EXPECT_THROWS(parseConfig("day_start = 18:00\nday_end = 09:00\n", "test.conf"), std::runtime_error);
        EXPECT_THROWS(parseConfig("office_start = 17:00\noffice_end = 09:00\n", "test.conf"), std::runtime_error);
        EXPECT_THROWS(parseConfig("database_path = relative/path\n", "test.conf"), std::runtime_error);
        EXPECT_THROWS(parseConfig("database_port = 70000\n", "test.conf"), std::runtime_error);
    });

    return suite.run();
}
