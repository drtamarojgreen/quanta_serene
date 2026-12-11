#include "CalendarView.h"

#include <algorithm>
#include <functional>

#include "Availability.h"
#include "Platform.h"

Date weekStart(const Date& d) { return addDays(d, -weekday(d)); }
Date monthStart(const Date& d) { return {d.year, d.month, 1}; }
Date addMonths(const Date& d, int months) {
    int index = d.year * 12 + d.month - 1 + months;
    return {index / 12, index % 12 + 1, 1};
}
Date monthGridEnd(const Date& d) { return addDays(weekStart(addDays(addMonths(d, 1), -1)), 7); }

/// Reads one UTF-8 character (entries hold only valid UTF-8) and its width.
static int characterWidth(const std::string& s, size_t i, size_t& bytes) {
    unsigned char c = s[i];
    bytes = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    char32_t code = bytes == 1 ? c : c & (0xFF >> (bytes + 1));
    for (size_t k = 1; k < bytes && i + k < s.size(); ++k) code = code << 6 | (s[i + k] & 0x3F);
    return platform::characterWidth(code);
}

int displayWidth(const std::string& s) {
    int width = 0;
    for (size_t i = 0, n; i < s.size(); i += n) width += characterWidth(s, i, n);
    return width;
}

std::string fit(const std::string& s, int width) {
    std::string out;
    int used = 0;
    for (size_t i = 0, n; i < s.size(); i += n) {
        int w = characterWidth(s, i, n);
        if (used + w > width) break;
        out.append(s, i, n);
        used += w;
    }
    return out + std::string(width - used, ' ');
}

namespace {

constexpr int kRow = 30;     // minutes per line
constexpr int kGutter = 9;   // "12:30 PM "

std::string paint(const ViewStyle& style, const char* code, const std::string& s) {
    return style.color && *code ? std::string("\033[") + code + "m" + s + "\033[0m" : s;
}

// In order of what matters most when several apply to one stretch of time.
enum class Shade { None, Open, Completed, Requested, Busy, Confirmed, Conflict };
struct Look { const char *fill, *color, *name; };
const Look& look(Shade s) {
    static const Look looks[] = {{" ", "", ""}, {"░", "36", "open"}, {"=", "2", "done"}, {"▒", "33", "requested"},
                                 {"/", "2", "busy"}, {"▓", "32", "confirmed"}, {"█", "1;31", "conflict"}};
    return looks[static_cast<int>(s)];
}

Shade shadeOf(const Entry& e) {
    return !e.appointment ? Shade::Busy : e.status == "confirmed" ? Shade::Confirmed : e.status == "completed" ? Shade::Completed : Shade::Requested;
}

/// One line of a shaded box, exactly `width` columns, with a label if it has room.
std::string box(const ViewStyle& style, Shade shade, const std::string& label, int width) {
    const std::string fill = look(shade).fill;
    std::string out = label.empty() ? "" : fit(fill + label, std::min(width, displayWidth(fill + label)));
    int used = displayWidth(out);
    if (used && used < width) { out += " "; ++used; }
    for (; used < width; ++used) out += fill;
    return paint(style, look(shade).color, out);
}

std::string nameOf(const Entry& e) {
    if (!e.appointment) return e.title.empty() ? "Busy" : e.title;
    return e.name.empty() ? "(no name)" : e.name;
}

using Entries = std::vector<const Entry*>;

bool overlaps(const Entry& e, Instant from, Instant to) { return e.start < to && e.end > from; }

Entries during(const std::vector<Entry>& all, Instant from, Instant to) {
    Entries out;
    for (const auto& e : all) if (overlaps(e, from, to)) out.push_back(&e);
    return out;
}

bool wholeDay(const Entry& e, const Date& day) {
    return e.start <= localInstant(day, 0) && e.end >= localInstant(addDays(day, 1), 0);
}

/// Whether two entries are in conflict at some moment of [from, to). Both must be marked:
/// an overlap that staff accepted is not a conflict.
bool clash(const Entry& a, const Entry& b, Instant from, Instant to) {
    return (a.conflict || a.contested) && (b.conflict || b.contested) &&
           std::max({a.start, b.start, from}) < std::min({a.end, b.end, to});
}

/// How to shade [from, to), given the entries during it.
Shade shadeOf(const Entries& here, const Settings& s, const ViewStyle& style, Instant from, Instant to) {
    Shade shade = Shade::None;
    for (size_t i = 0; i < here.size(); ++i) {
        shade = std::max(shade, shadeOf(*here[i]));
        for (size_t k = i + 1; k < here.size(); ++k) if (clash(*here[i], *here[k], from, to)) return Shade::Conflict;
    }
    if (here.empty() && from >= style.now && withinHours(s, from, to)) return Shade::Open;
    return shade;
}

std::string legend(const ViewStyle& style) {
    std::string out;
    for (Shade s : {Shade::Open, Shade::Requested, Shade::Confirmed, Shade::Conflict, Shade::Busy, Shade::Completed}) {
        out += (out.empty() ? "" : " ") + paint(style, look(s).color, std::string(look(s).fill) + look(s).name);
    }
    return out;
}
constexpr int kLegend = 49;  // its width

/// The title, with the legend at the end of the same line if there is room for both.
std::string titleLine(const ViewStyle& style, const std::string& title, bool today, bool& legendShown) {
    const bool showToday = today && displayWidth(title) + 9 + 2 + kLegend <= style.width;
    const int titleWidth = displayWidth(title) + (showToday ? 9 : 0);
    const int room = style.width - titleWidth;
    legendShown = room >= kLegend + 1;
    std::string heading = paint(style, style.color ? "1;96" : (today ? "1;7" : "1"), title);
    if (showToday) heading += "  " + paint(style, style.color ? "1;30;46" : "1;7", "(today)");
    return heading + (legendShown ? std::string(room - kLegend, ' ') + legend(style) : "") + "\n";
}

/// Where `count` columns begin that together take up exactly the width from `from` to `to`.
std::vector<int> columnsFrom(int from, int to, int count) {
    std::vector<int> out;
    for (int i = 0; i <= count; ++i) out.push_back(from + (to - from) * i / count);
    return out;
}

/// The minutes to draw: from morning until evening as set, whatever the office hours, and
/// further if something is open or scheduled then.
struct Range { int from = 24 * 60, to = 0; };
void widen(Range& r, const Date& day, const std::vector<Entry>& entries, const Settings& s) {
    for (const auto& h : s.on(day)) {
        r.from = std::min(r.from, h.opens);
        r.to = std::max(r.to, h.closes);
    }
    for (int m = 0; m < 24 * 60; m += kRow) {
        if (r.from <= m && m + kRow <= r.to) continue;
        Instant a = localInstant(day, m), b = localInstant(day, m + kRow);
        for (const auto& e : entries) {
            if (wholeDay(e, day) || !overlaps(e, a, b)) continue;
            r.from = std::min(r.from, m);
            r.to = std::max(r.to, m + kRow);
        }
    }
}
Range rounded(Range r, const ViewStyle& style) {
    return {std::min(style.dayStart, r.from / 60 * 60), std::max(style.dayEnd, (r.to + 59) / 60 * 60)};
}

/// The lines of a day or week, each from one minute to another: half hours, if they all fit.
/// Otherwise some hours that look the same throughout become one line each, as many as
/// necessary; first those in which nothing is open or scheduled, the latest before the earlier.
struct Row { int from, to; };
enum class HourKind { Mixed, Same, Idle };
std::vector<Row> rowsOf(const Range& r, int available, const std::function<HourKind(int)>& kindOf) {
    int lines = (r.to - r.from) / kRow;
    std::vector<int> merged;
    for (HourKind wanted : {HourKind::Idle, HourKind::Same}) {
        for (int m = r.to - 60; m >= r.from && lines > available; m -= 60) {
            if (kindOf(m) != wanted) continue;
            merged.push_back(m);
            --lines;
        }
    }
    std::vector<Row> out;
    for (int m = r.from; m < r.to;) {
        const int length = std::count(merged.begin(), merged.end(), m) ? 60 : kRow;
        out.push_back({m, m + length});
        m += length;
    }
    return out;
}

/// Whether the two halves of an hour look the same on a day.
HourKind hourOf(const std::vector<Entry>& all, const Settings& s, const ViewStyle& style, const Date& day, int minute) {
    const Instant a = localInstant(day, minute), b = localInstant(day, minute + kRow), c = localInstant(day, minute + 2 * kRow);
    const Entries first = during(all, a, b), second = during(all, b, c);
    const Shade one = shadeOf(first, s, style, a, b), two = shadeOf(second, s, style, b, c);
    if (first != second || one != two) return HourKind::Mixed;
    return one == Shade::None ? HourKind::Idle : HourKind::Same;
}

/// How many lines one of them gets when the calendar is stretched to fill the window.
int linesFor(const ViewStyle& style, int available, int row, int rows) {
    return style.stretch && available > rows ? available * (row + 1) / rows - available * row / rows : 1;
}

std::string gutter(const ViewStyle& style, int minute) {
    if (minute % 60) return paint(style, "2", std::string(kGutter - 2, ' ') + "┆") + " ";
    return paint(style, "2", fit(formatHour(minute), kGutter - 2) + "│") + " ";
}

std::string blankGutter(const ViewStyle& style) {
    return paint(style, "2", std::string(kGutter - 2, ' ') + "│") + " ";
}

std::string allDayGutter(const ViewStyle& style) {
    return paint(style, "2", fit("All day", kGutter - 2) + "│") + " ";
}

/// The line that the next character of `text` goes on.
int lineOf(const std::string& text) { return static_cast<int>(std::count(text.begin(), text.end(), '\n')); }

HotSpot spot(int line, int column, int width, bool first = true) {
    return {line, column, width, 0, 0, 0, std::nullopt, first};
}

std::string dayHeading(const ViewStyle& style, const Date& d, const std::string& text, int width) {
    return paint(style, d == style.today ? "1;30;46" : "1;36", fit(text, width));
}

}  // namespace

std::string dayView(const Date& day, const std::vector<Entry>& all, const Settings& s, const ViewStyle& style, HotSpots* spots) {
    bool legendShown = false;
    std::string out = titleLine(style, formatLongDate(day), day == style.today, legendShown);
    Entries timed;
    for (const Entry* e : during(all, localInstant(day, 0), localInstant(addDays(day, 1), 0))) {
        if (wholeDay(*e, day)) {
            if (spots) {
                spots->push_back(spot(lineOf(out), kGutter, style.width - kGutter));
                spots->back().entry = e->id;
            }
            out += allDayGutter(style) + box(style, shadeOf(*e), " #" + std::to_string(e->id) + " " + nameOf(*e), style.width - kGutter) + "\n";
        } else {
            timed.push_back(e);
        }
    }

    Range r;
    widen(r, day, all, s);
    r = rounded(r, style);
    const int available = style.height ? style.height - lineOf(out) - (legendShown ? 0 : 1) : 1000;
    const auto rows = rowsOf(r, available, [&](int m) { return hourOf(all, s, style, day, m); });
    const int count = static_cast<int>(rows.size());
    auto starts = [&](int i) { return localInstant(day, rows[i].from); };
    auto ends = [&](int i) { return localInstant(day, rows[i].to); };

    // Overlapping entries go side by side, each in the first lane that is free on the lines
    // it needs.
    std::stable_sort(timed.begin(), timed.end(), [](const Entry* a, const Entry* b) { return a->start < b->start; });
    const int most = std::max(1, (style.width - kGutter) / 22);
    std::vector<Entries> lanes;
    std::vector<int> hidden(count, 0);
    for (const Entry* e : timed) {
        std::vector<int> needs;
        for (int i = 0; i < count; ++i) if (overlaps(*e, starts(i), ends(i))) needs.push_back(i);
        if (needs.empty()) continue;
        size_t lane = 0;
        while (lane < lanes.size() && std::any_of(needs.begin(), needs.end(), [&](int i) { return lanes[lane][i]; })) ++lane;
        if (lane == static_cast<size_t>(most)) { ++hidden[needs[0]]; continue; }
        if (lane == lanes.size()) lanes.emplace_back(count, nullptr);
        for (int i : needs) lanes[lane][i] = e;
    }
    const bool anyHidden = std::any_of(hidden.begin(), hidden.end(), [](int n) { return n > 0; });
    const int right = style.width - (anyHidden ? 9 : 0);
    const auto column = columnsFrom(kGutter, right, std::max<int>(1, lanes.size()));

    bool wasOpen = false;
    int lineNumber = lineOf(out);
    for (int i = 0; i < count; ++i) {
        const Instant from = starts(i), to = ends(i);
        const Entries here = during(all, from, to);
        const bool open = shadeOf(here, s, style, from, to) == Shade::Open;
        const int repeat = linesFor(style, available, i, count);
        for (int again = 0; again < repeat; ++again, ++lineNumber) {
            out += again ? blankGutter(style) : gutter(style, rows[i].from);
            if (open || here.empty()) {
                // What is closed can be booked, too, by whoever sets the hours.
                out += open ? box(style, Shade::Open, wasOpen || again ? "" : " open", right - kGutter) : std::string(right - kGutter, ' ');
                if (spots && from >= style.now) {
                    spots->push_back(spot(lineNumber, kGutter, right - kGutter, open && !wasOpen && !again));
                    spots->back().open = from;
                    if (open && to - from > kRow * 60) spots->back().openEnd = to;
                }
            } else {
                for (size_t k = 0; k < lanes.size(); ++k) {
                    const Entry* e = lanes[k][i];
                    const bool last = k + 1 == lanes.size();
                    const int width = column[k + 1] - column[k] - (last ? 0 : 1);
                    if (!e) { out += std::string(width + (last ? 0 : 1), ' '); continue; }
                    const bool first = !again && (i == 0 || lanes[k][i - 1] != e);
                    if (spots) {
                        spots->push_back(spot(lineNumber, column[k], width, first));
                        spots->back().entry = e->id;
                    }
                    const bool clashes = std::any_of(here.begin(), here.end(), [&](const Entry* o) { return o != e && clash(*e, *o, from, to); });
                    const std::string label = first ? " " + shortTime(e->start) + "-" + shortTime(e->end) + " #" + std::to_string(e->id) + " " + nameOf(*e) : "";
                    out += box(style, clashes ? Shade::Conflict : shadeOf(*e), label, width) + (last ? "" : " ");
                }
                if (hidden[i] && !again) out += " +" + std::to_string(hidden[i]) + " more";
            }
            out += "\n";
        }
        wasOpen = open;
    }
    return out + (legendShown ? "" : legend(style) + "\n");
}

std::string weekView(const Date& anyDay, const std::vector<Entry>& all, const Settings& s, const ViewStyle& style, HotSpots* spots) {
    const Date first = weekStart(anyDay);
    const auto column = columnsFrom(kGutter, style.width, 7);
    auto widthOf = [&](int d) { return column[d + 1] - column[d] - (d < 6 ? 1 : 0); };
    const std::string between[] = {" ", ""};
    bool legendShown = false;
    std::string out = titleLine(style, "Week of " + formatDate(first) + ", " + std::to_string(first.year), false, legendShown) + std::string(kGutter, ' ');
    Range r;
    std::vector<Entries> whole(7);
    for (int d = 0; d < 7; ++d) {
        const Date day = addDays(first, d);
        for (const auto& e : all) if (wholeDay(e, day)) whole[d].push_back(&e);
        widen(r, day, all, s);
        if (spots) {
            spots->push_back(spot(1, column[d], widthOf(d)));
            spots->back().day = day;
        }
        out += dayHeading(style, day, formatDate(day).substr(0, 3) + " " + std::to_string(day.day), widthOf(d)) + between[d == 6];
    }
    r = rounded(r, style);
    out += "\n";

    // A box is labelled where it starts: with the entry, or with how many share the time.
    auto cell = [&](int d, const Entries& here, const Entries& above, Shade shade) {
        std::string label = here.empty() || here == above ? "" : here.size() > 1 ? std::to_string(here.size()) + " here" : (widthOf(d) < 13 ? "" : " ") + nameOf(*here[0]);
        return box(style, shade, label, widthOf(d)) + between[d == 6];
    };
    // Several entries in one box lead to their day, where each has its own.
    int lineNumber = 2;
    auto mark = [&](int d, const Entries& here, const Entries& above, Instant from, Instant to, bool bookable, bool open) {
        if (!spots || (here.empty() && !bookable)) return;
        spots->push_back(spot(lineNumber, column[d], widthOf(d), !here.empty() && here != above));
        if (here.size() > 1) spots->back().day = addDays(first, d);
        else if (here.size() == 1) spots->back().entry = here[0]->id;
        else {
            spots->back().open = from;
            if (open && to - from > kRow * 60) spots->back().openEnd = to;
        }
    };
    if (std::any_of(whole.begin(), whole.end(), [](const Entries& w) { return !w.empty(); })) {
        out += allDayGutter(style);
        for (int d = 0; d < 7; ++d) {
            const Date day = addDays(first, d);
            mark(d, whole[d], {}, 0, 0, false, false);
            out += whole[d].empty() ? std::string(column[d + 1] - column[d], ' ')
                                    : cell(d, whole[d], {}, shadeOf(whole[d], s, style, localInstant(day, 0), localInstant(addDays(day, 1), 0)));
        }
        out += "\n";
        ++lineNumber;
    }
    const int available = style.height ? style.height - lineNumber - (legendShown ? 0 : 1) : 1000;
    const auto rows = rowsOf(r, available, [&](int m) {
        HourKind week = HourKind::Idle;
        for (int d = 0; d < 7; ++d) week = std::min(week, hourOf(all, s, style, addDays(first, d), m));
        return week;
    });
    std::vector<Entries> above(7);
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& row = rows[i];
        const int repeat = linesFor(style, available, static_cast<int>(i), static_cast<int>(rows.size()));
        for (int again = 0; again < repeat; ++again, ++lineNumber) {
            out += again ? blankGutter(style) : gutter(style, row.from);
            for (int d = 0; d < 7; ++d) {
                const Date day = addDays(first, d);
                const Instant from = localInstant(day, row.from), to = localInstant(day, row.to);
                const Entries here = during(all, from, to);
                Entries timed;
                for (const Entry* e : here) if (!wholeDay(*e, day)) timed.push_back(e);
                // A whole-day event is drawn once, at the top; below it, nothing is open.
                const Shade shade = timed.empty() && !here.empty() ? Shade::None : shadeOf(here, s, style, from, to);
                mark(d, timed, above[d], from, to, here.empty() && from >= style.now, shade == Shade::Open);
                out += cell(d, timed, above[d], shade);
                above[d] = timed;
            }
            out += "\n";
        }
    }
    return out + (legendShown ? "" : legend(style) + "\n");
}

std::string monthView(const Date& anyDay, const std::vector<Entry>& all, const Settings& settings, const ViewStyle& style, HotSpots* spots) {
    static const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July",
                                    "August", "September", "October", "November", "December"};
    static const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    const Date firstWeek = weekStart(monthStart(anyDay)), end = monthGridEnd(anyDay);
    std::vector<Date> weeks;
    for (Date w = firstWeek; w < end; w = addDays(w, 7)) weeks.push_back(w);
    // The lines between the days are columns of their own.
    const auto column = columnsFrom(1, style.width, 7);
    auto inner = [&](int d) { return column[d + 1] - column[d] - 1; };
    auto rule = [&](const char* left, const char* middle, const char* right) {
        std::string out = left;
        for (int d = 0; d < 7; ++d) {
            for (int i = 0; i < inner(d); ++i) out += "─";
            out += d < 6 ? middle : right;
        }
        return paint(style, "2", out) + "\n";
    };
    const std::string vbar = paint(style, "2", "│");
    bool legendShown = false;
    std::string out = titleLine(style, std::string(kMonths[anyDay.month - 1]) + " " + std::to_string(anyDay.year), false, legendShown) + " ";
    for (int d = 0; d < 7; ++d) {
        std::string name = kDays[d];
        if (static_cast<int>(name.size()) > inner(d)) name.resize(3);
        out += paint(style, "1;36", fit(name, inner(d))) + (d < 6 ? " " : "");
    }
    out += "\n" + rule("╭", "┬", "╮");

    Settings s = settings;  // open for staff to book, not only for clients to ask for
    s.minNoticeMinutes = 0;
    s.horizonDays = 100000;
    struct Item { Instant at; Shade shade; std::string label; HotSpot what; };
    struct Day { bool inMonth = false, conflict = false, closed = false; size_t open = 0; std::vector<Item> items; };
    std::vector<std::vector<Day>> grid(weeks.size(), std::vector<Day>(7));
    std::vector<int> needs(weeks.size(), 2);
    for (size_t w = 0; w < weeks.size(); ++w) {
        for (int d = 0; d < 7; ++d) {
            const Date date = addDays(weeks[w], d);
            if (date.month != anyDay.month) continue;
            Day& day = grid[w][d];
            day.inMonth = true;
            const Instant from = localInstant(date, 0), to = localInstant(addDays(date, 1), 0);
            std::vector<Interval> taken;
            for (const Entry* e : during(all, from, to)) {
                if (e->status == "confirmed") taken.push_back({e->start, e->end});
                const bool clashes = e->conflict || e->contested;
                day.conflict = day.conflict || clashes;
                HotSpot what = spot(0, 0, 0, false);
                what.entry = e->id;
                day.items.push_back({std::max(e->start, from), clashes ? Shade::Conflict : shadeOf(*e), (e->start <= from ? "" : shortTime(e->start) + " ") + nameOf(*e), what});
            }
            const auto slots = to > style.now ? openSlots(s, date, taken, style.now) : std::vector<Instant>();
            day.open = slots.size();
            for (const auto& b : openBlocks(slots, s.appointmentMinutes)) {
                std::string label = shortTime(b.start) + "-" + shortTime(b.end);
                if (displayWidth(label) + 1 > inner(d)) label = shortTime(b.start) + "-…";
                HotSpot what = spot(0, 0, 0, false);
                what.open = b.start;
                what.openEnd = b.end;
                day.items.push_back({b.start, Shade::Open, label, what});
            }
            std::stable_sort(day.items.begin(), day.items.end(), [](const Item& a, const Item& b) { return a.at < b.at; });
            auto special = s.special.find(date);
            day.closed = special != s.special.end() && special->second.empty();
            needs[w] = std::max(needs[w], 1 + static_cast<int>(day.items.size()) + (day.closed ? 1 : 0));
        }
    }

    // The whole month fits the window: every week gets a line, and then whichever has most
    // left to show. What remains is shared out, so that the calendar fills the window.
    const int count = static_cast<int>(weeks.size());
    std::vector<int> height(weeks.size(), 1);
    if (!style.height) {
        for (int w = 0; w < count; ++w) height[w] = std::min(7, needs[w]);
    } else {
        int left = style.height - lineOf(out) - (legendShown ? 0 : 1) - 2 * count;
        while (left > 0) {
            int next = -1;
            for (int w = 0; w < count; ++w) {
                if (height[w] >= needs[w]) continue;
                if (next < 0 || height[w] < height[next] || (height[w] == height[next] && needs[w] > needs[next])) next = w;
            }
            if (next < 0) break;
            ++height[next];
            --left;
        }
        for (; left > 0; --left) ++*std::min_element(height.begin(), height.end());
    }

    for (int w = 0; w < count; ++w) {
        std::vector<std::string> lines(height[w], vbar);
        const int top = lineOf(out);
        for (int d = 0; d < 7; ++d) {
            const Day& day = grid[w][d];
            const Date date = addDays(weeks[w], d);
            const int width = inner(d);
            auto mark = [&](int line, int from, int columns, const HotSpot* what) {
                if (!spots) return;
                HotSpot h = what ? *what : spot(0, 0, 0);
                h.line = top + line;
                h.column = column[d] + from;
                h.width = columns;
                h.first = line == 0 && !what;
                if (!what) h.day = date;
                spots->push_back(h);
            };
            for (int i = 0; i < height[w]; ++i) {
                std::string text;
                const std::string number = std::to_string(date.day);
                if (!day.inMonth) {
                    text = std::string(width, ' ');
                } else if (i == 0 && height[w] == 1 && !day.items.empty()) {
                    // A single line for the week: the number, and the first open time beside it.
                    auto best = std::find_if(day.items.begin(), day.items.end(), [](const Item& x) { return x.shade == Shade::Open; });
                    if (best == day.items.end()) best = day.items.begin();
                    text = dayHeading(style, date, number, 2) + " " + box(style, day.conflict ? Shade::Conflict : best->shade, best->label, width - 3);
                    mark(0, 0, 3, nullptr);
                    mark(0, 3, width - 3, &best->what);
                } else if (i == 0) {
                    // A mark if something is in conflict, and how many can still be booked.
                    const std::string open = day.open ? std::to_string(day.open) + (width >= 12 ? " open" : "") : "";
                    const std::string flag = day.conflict ? (open.empty() ? "!" : "! ") : "";
                    const int gap = std::max(0, width - displayWidth(number) - displayWidth(flag) - displayWidth(open));
                    text = dayHeading(style, date, number, number.size()) + std::string(gap, ' ') + paint(style, "1;31", flag) + paint(style, look(Shade::Open).color, open);
                    mark(i, 0, width, nullptr);
                } else {
                    const int offset = day.closed ? 2 : 1, index = i - offset, room = height[w] - offset, total = static_cast<int>(day.items.size());
                    if (day.closed && i == 1) {
                        text = paint(style, "2", fit("closed", width));
                        mark(i, 0, width, nullptr);
                    } else if (index >= total) {
                        text = std::string(width, ' ');
                        mark(i, 0, width, nullptr);
                    } else if (total > room && index == room - 1 && room > 1) {
                        text = fit("+" + std::to_string(total - index) + " more", width);
                        mark(i, 0, width, nullptr);
                    } else {
                        const Item& item = day.items[index];
                        // With a single line for several, they are counted behind the first.
                        const std::string others = total > room && room == 1 ? " +" + std::to_string(total - 1) : "";
                        text = box(style, item.shade, item.label, width - static_cast<int>(others.size())) + others;
                        mark(i, 0, width, &item.what);
                    }
                }
                lines[i] += text + vbar;
            }
        }
        for (const auto& l : lines) out += l + "\n";
        out += w + 1 < count ? rule("├", "┼", "┤") : rule("╰", "┴", "╯");
    }
    return out + (legendShown ? "" : legend(style) + "\n");
}
