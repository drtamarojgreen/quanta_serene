// SDD Suite 3: Terminal Interface, Calendar View, Text Editor & Theme Specifications
// Verifies keyboard/mouse decoding, ANSI-safe clipping/wrapping, calendar rendering
// invariants (width, height, HotSpots, shade symbols, color/monochrome), TextBuffer,
// page scrolling, and TerminalTheme contracts.

#include "sdd_framework.h"

#include <sstream>
#include <string>
#include <vector>

#include "../src/CalendarView.h"
#include "../src/TerminalScreen.h"
#include "../src/TerminalTheme.h"
#include "../src/TextEditor.h"
#include "../src/TimeUtil.h"

static std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}

int main() {
    setBusinessTimeZone("UTC");
    setDateStyle(*DateStyle::named("us"));

    sdd::Suite suite("Terminal UI, Calendar Rendering, Text Editor & Theme");

    // --------------------------------------------------------- SPEC-TERM-*
    suite.add("SPEC-TERM-001", "decodeEvent() decodes keys, CSI arrows/navigation, SGR mouse events, and UTF-8 text mode", [] {
        std::string in = "A\n\033[A\033[B\033[C\033[D\033[21~\033[<0;12;5M\033[<0;12;5m\033[<64;1;1M";
        auto e1 = decodeEvent(in, false);
        EXPECT_TRUE(e1 && e1->kind == Event::Key && e1->key == 'a');
        auto e2 = decodeEvent(in, false);
        EXPECT_TRUE(e2 && e2->kind == Event::Key && e2->key == kEnter);
        auto e3 = decodeEvent(in, false);
        EXPECT_TRUE(e3 && e3->kind == Event::Key && e3->key == kUp);
        auto e4 = decodeEvent(in, false);
        EXPECT_TRUE(e4 && e4->kind == Event::Key && e4->key == kDown);
        auto e5 = decodeEvent(in, false);
        EXPECT_TRUE(e5 && e5->kind == Event::Key && e5->key == kRight);
        auto e6 = decodeEvent(in, false);
        EXPECT_TRUE(e6 && e6->kind == Event::Key && e6->key == kLeft);
        auto e7 = decodeEvent(in, false);
        EXPECT_TRUE(e7 && e7->kind == Event::Key && e7->key == kF10);
        auto e8 = decodeEvent(in, false);
        EXPECT_TRUE(e8 && e8->kind == Event::Press && e8->column == 11 && e8->row == 4);
        auto e9 = decodeEvent(in, false);
        EXPECT_TRUE(e9 && e9->kind == Event::Click && e9->column == 11 && e9->row == 4);
        auto e10 = decodeEvent(in, false);
        EXPECT_TRUE(e10 && e10->kind == Event::WheelUp);

        // Lone Escape waits when complete=false and resolves to kEscape when complete=true
        std::string esc = "\033";
        EXPECT_FALSE(decodeEvent(esc, false).has_value());
        auto eEsc = decodeEvent(esc, true);
        EXPECT_TRUE(eEsc && eEsc->kind == Event::Key && eEsc->key == kEscape);

        // UTF-8 text mode preserves exact case and multibyte sequences
        std::string txt = "É";
        auto eTxt = decodeEvent(txt, true, true);
        EXPECT_TRUE(eTxt && eTxt->kind == Event::Text && eTxt->text == "É");
    });

    suite.add("SPEC-TERM-002", "withoutCodes(), clip(), wrap(), wrapIndented(), and columns() preserve width and carry ANSI codes across wraps", [] {
        const std::string colored = "\033[1;96mQuanta\033[0m \033[38;5;45mSerene\033[0m";
        EXPECT_EQ(withoutCodes(colored), std::string("Quanta Serene"));
        EXPECT_EQ(withoutCodes(clip(colored, 6)), std::string("Quanta"));
        EXPECT_EQ(columns(colored, 7, 6), std::string("Serene"));

        const std::string longLine = "    \033[36malpha beta gamma delta epsilon\033[0m";
        auto wrapped = wrapIndented(longLine, 16);
        EXPECT_TRUE(wrapped.size() >= 2);
        for (const auto& l : wrapped) {
            EXPECT_TRUE(displayWidth(withoutCodes(l)) <= 16);
            EXPECT_TRUE(withoutCodes(l).compare(0, 4, "    ") == 0);
        }
        // Color code carried over to wrapped continuation line
        EXPECT_CONTAINS(wrapped[1], "\033[36m");
    });

    // --------------------------------------------------------- SPEC-THEME-*
    suite.add("SPEC-THEME-001", "TerminalTheme emits zero color codes when color=false and exact-width styled bars/rules when color=true", [] {
        EXPECT_EQ(theme::paint(false, theme::kAccent, "hello"), std::string("hello"));
        EXPECT_NOT_CONTAINS(theme::rule(40, false), "\033[");
        EXPECT_EQ(displayWidth(withoutCodes(theme::rule(40, true))), 40);
        EXPECT_EQ(displayWidth(withoutCodes(theme::rule(40, false))), 40);

        const std::string colorBar = theme::bar(" QuantaSerene", 80, true, theme::kTopBar);
        const std::string monoBar = theme::bar(" QuantaSerene", 80, false, theme::kTopBar);
        EXPECT_EQ(displayWidth(withoutCodes(colorBar)), 80);
        EXPECT_EQ(displayWidth(withoutCodes(monoBar)), 80);
        EXPECT_CONTAINS(colorBar, "\033[97;44m");
        EXPECT_CONTAINS(monoBar, "\033[7m");

        EXPECT_EQ(std::string(theme::focusPrefix(true)), std::string("\033[1;30;106m"));
        EXPECT_EQ(std::string(theme::focusPrefix(false)), std::string("\033[7m"));
        EXPECT_NOT_CONTAINS(theme::statusBadge("confirmed", false), "\033[");
        EXPECT_CONTAINS(theme::statusBadge("confirmed", true), "\033[32m");
    });

    // --------------------------------------------------------- SPEC-CAL-*
    suite.add("SPEC-CAL-001", "Calendar date helpers compute weekStart, monthStart, addMonths, and monthGridEnd accurately", [] {
        const Date wed{2027, 1, 6};
        EXPECT_EQ(isoDate(weekStart(wed)), std::string("2027-01-03"));
        EXPECT_EQ(isoDate(monthStart(wed)), std::string("2027-01-01"));
        EXPECT_EQ(isoDate(addMonths({2027, 11, 15}, 3)), std::string("2028-02-01"));
        EXPECT_EQ(isoDate(addMonths({2027, 1, 15}, -2)), std::string("2026-11-01"));
        EXPECT_EQ(weekday(monthGridEnd(wed)), 0);  // Sunday after the final week shown
    });

    suite.add("SPEC-CAL-002", "dayView(), weekView(), and monthView() obey width/height bounds, HotSpot bounds, and monochrome contracts", [] {
        Settings s;
        for (int d = 1; d <= 5; ++d) s.hours[d] = {{9 * 60, 17 * 60}};
        const Date monday{2027, 1, 4};

        Entry confirmed;
        confirmed.id = 10;
        confirmed.appointment = true;
        confirmed.status = "confirmed";
        confirmed.name = "Ana Ruiz";
        confirmed.start = localInstant(monday, 10 * 60);
        confirmed.end = localInstant(monday, 10 * 60 + 30);

        Entry clashA = confirmed;
        clashA.id = 11;
        clashA.name = "Ben Ode";
        clashA.start = localInstant(monday, 11 * 60);
        clashA.end = localInstant(monday, 11 * 60 + 30);
        clashA.conflict = true;

        Entry clashB;
        clashB.id = 12;
        clashB.appointment = false;
        clashB.status = "confirmed";
        clashB.title = "Dentist";
        clashB.start = localInstant(monday, 11 * 60);
        clashB.end = localInstant(monday, 11 * 60 + 30);
        clashB.conflict = true;

        std::vector<Entry> entries = {confirmed, clashA, clashB};

        for (bool useColor : {false, true}) {
            ViewStyle style;
            style.width = 80;
            style.height = 24;
            style.color = useColor;
            style.today = monday;
            style.now = localInstant(monday, 8 * 60);

            // Day view
            HotSpots daySpots;
            const std::string dayOut = dayView(monday, entries, s, style, &daySpots);
            if (!useColor) EXPECT_NOT_CONTAINS(dayOut, "\033[");
            else EXPECT_CONTAINS(dayOut, "\033[");
            EXPECT_CONTAINS(dayOut, "▓");  // confirmed shade
            EXPECT_CONTAINS(dayOut, "█");  // conflict shade
            EXPECT_CONTAINS(dayOut, "░");  // open shade
            EXPECT_CONTAINS(dayOut, "│");  // upgraded timeline gutter
            const auto dayLines = splitLines(dayOut);
            for (const auto& l : dayLines) EXPECT_TRUE(displayWidth(withoutCodes(l)) <= style.width);
            for (const auto& h : daySpots) {
                EXPECT_TRUE(h.line >= 0 && h.line < static_cast<int>(dayLines.size()));
                EXPECT_TRUE(h.column >= 0 && h.column + h.width <= style.width);
            }

            // Week view
            HotSpots weekSpots;
            const std::string weekOut = weekView(monday, entries, s, style, &weekSpots);
            const auto weekLines = splitLines(weekOut);
            for (const auto& l : weekLines) EXPECT_TRUE(displayWidth(withoutCodes(l)) <= style.width);
            for (const auto& h : weekSpots) {
                EXPECT_TRUE(h.line >= 0 && h.line < static_cast<int>(weekLines.size()));
                EXPECT_TRUE(h.column >= 0 && h.column + h.width <= style.width);
            }

            // Month view (rounded borders + fits style.height)
            HotSpots monthSpots;
            const std::string monthOut = monthView(monday, entries, s, style, &monthSpots);
            EXPECT_CONTAINS(monthOut, "╭");
            EXPECT_CONTAINS(monthOut, "╰");
            const auto monthLines = splitLines(monthOut);
            EXPECT_TRUE(static_cast<int>(monthLines.size()) <= style.height);
            for (const auto& l : monthLines) EXPECT_TRUE(displayWidth(withoutCodes(l)) <= style.width);
            for (const auto& h : monthSpots) {
                EXPECT_TRUE(h.line >= 0 && h.line < static_cast<int>(monthLines.size()));
                EXPECT_TRUE(h.column >= 0 && h.column + h.width <= style.width);
            }
        }
    });

    // --------------------------------------------------------- SPEC-EDIT-*
    suite.add("SPEC-EDIT-001", "TextBuffer supports insert, newline, backspace, delete, cursor movement, word-wrap, and resize without mutating text", [] {
        TextBuffer buf(10);
        EXPECT_TRUE(buf.empty());
        buf.insert("Hello world today");
        EXPECT_FALSE(buf.empty());
        EXPECT_EQ(buf.text(), std::string("Hello world today"));
        EXPECT_TRUE(buf.rows().size() >= 2);  // wrapped within 10 cols

        buf.home();
        EXPECT_EQ(buf.cursorColumn(), 0);
        buf.end();
        buf.newLine();
        buf.insert("Line 2");
        EXPECT_EQ(buf.lines(), 2);

        buf.home();
        buf.backspace();  // merges Line 2 back onto Line 1
        EXPECT_EQ(buf.lines(), 1);

        const std::string beforeResize = buf.text();
        buf.resize(40);
        EXPECT_EQ(buf.text(), beforeResize);
        EXPECT_EQ(buf.rows().size(), static_cast<size_t>(1));
    });

    suite.add("SPEC-EDIT-002", "turnPages() scrolls within a page and transitions cleanly across page boundaries", [] {
        int page = 0, scroll = 0;
        auto lengths = [](int p) { return p == 0 ? 12 : 6; };
        // Page 0 has 12 lines, visible = 10 -> max scroll = 2
        turnPages(page, scroll, 5, 10, 2, lengths);
        EXPECT_EQ(page, 0);
        EXPECT_EQ(scroll, 2);
        // Scrolling further advances to page 1 at top
        turnPages(page, scroll, 1, 10, 2, lengths);
        EXPECT_EQ(page, 1);
        EXPECT_EQ(scroll, 0);
        // Scrolling up returns to bottom of page 0
        turnPages(page, scroll, -1, 10, 2, lengths);
        EXPECT_EQ(page, 0);
        EXPECT_EQ(scroll, 2);
    });

    return suite.run();
}
