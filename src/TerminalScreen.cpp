#include "TerminalScreen.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <tuple>

#include "CalendarView.h"
#include "TerminalTheme.h"

std::optional<Event> decodeEvent(std::string& in, bool complete, bool writing) {
    auto key = [](int k) { Event e{Event::Key}; e.key = k; return e; };
    while (!in.empty()) {
        const unsigned char c = in[0];
        if (c != 27 && writing && c >= 32 && c != 127) {
            const size_t n = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 0;
            if (n > in.size() && !complete) return std::nullopt;
            if (n == 0 || n > in.size()) { in.erase(0, 1); continue; }  // not the start of a character
            Event e{Event::Text};
            e.text = in.substr(0, n);
            in.erase(0, n);
            return e;
        }
        if (c != 27) {
            in.erase(0, 1);
            if (c == '\n') return key(kEnter);
            if (c >= 'A' && c <= 'Z') return key(c + 32);
            if (c < 0x80) return key(c);
            continue;  // part of an accented character
        }
        if (in.size() == 1) {
            if (!complete) return std::nullopt;
            in.clear();
            return key(kEscape);
        }
        if (in[1] != '[' && in[1] != 'O') {  // Escape, then something else
            in.erase(0, 1);
            return key(kEscape);
        }
        // ESC [ parameters final-byte
        size_t end = 2;
        while (end < in.size() && (in[end] < 0x40 || in[end] > 0x7E)) ++end;
        if (end >= in.size()) {
            if (!complete && in.size() < 64) return std::nullopt;
            in.clear();
            return std::nullopt;
        }
        const std::string parameters = in.substr(2, end - 2);
        const char final = in[end];
        in.erase(0, end + 1);
        if (!parameters.empty() && parameters[0] == '<') {
            int button = 0, column = 0, row = 0;
            if (std::sscanf(parameters.c_str(), "<%d;%d;%d", &button, &column, &row) != 3) continue;
            Event e{Event::Click};
            e.row = row - 1;
            e.column = column - 1;
            if (button == 64 || button == 65) {
                e.kind = button == 64 ? Event::WheelUp : Event::WheelDown;
                return e;
            }
            // A click counts when the button is let go, so that no part of it is left over
            // to be taken for typing if the click opens a question.
            if (button == 0) {
                e.kind = final == 'm' ? Event::Click : Event::Press;
                return e;
            }
            if (button == 32 || button == 35) {  // moved, with the left button held or with none
                e.kind = Event::Move;
                return e;
            }
            continue;
        }
        switch (final) {
            case 'A': return key(kUp);
            case 'B': return key(kDown);
            case 'C': return key(kRight);
            case 'D': return key(kLeft);
            case 'H': return key(kHome);
            case 'F': return key(kEnd);
            case 'Z': return key(kBackTab);
            case '~':
                if (parameters == "5") return key(kPageUp);
                if (parameters == "6") return key(kPageDown);
                if (parameters == "21") return key(kF10);
                if (parameters == "3") return key(kDelete);
                if (parameters == "1" || parameters == "7") return key(kHome);
                if (parameters == "4" || parameters == "8") return key(kEnd);
                break;
        }
    }
    return std::nullopt;
}

/// Length of the color code at `i`, or 0.
static size_t codeLength(const std::string& s, size_t i) {
    if (s[i] != '\033' || i + 1 >= s.size() || s[i + 1] != '[') return 0;
    size_t end = i + 2;
    while (end < s.size() && (s[end] < 0x40 || s[end] > 0x7E)) ++end;
    return std::min(end + 1, s.size()) - i;
}

static size_t characterLength(const std::string& s, size_t i) {
    size_t n = 1;
    while (i + n < s.size() && (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80) ++n;
    return n;
}

std::string withoutCodes(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (size_t n = codeLength(s, i)) i += n;
        else out += s[i++];
    }
    return out;
}

static std::vector<std::string> split(const std::string& s, int width, bool atSpaces) {
    std::vector<std::string> out(1);
    std::string code, codeAtSpace;  // the color in force, carried over to the next line
    int used = 0, usedAtSpace = 0;
    size_t space = 0;               // where the current line could be broken; 0 = nowhere
    for (size_t i = 0; i < s.size();) {
        if (size_t n = codeLength(s, i)) {
            code = s.substr(i, n);
            out.back() += code;
            i += n;
            continue;
        }
        const std::string c = s.substr(i, characterLength(s, i));
        const int w = displayWidth(c);
        i += c.size();
        if (used + w > width && used) {
            std::string rest;
            int restWidth = 0;
            if (atSpaces && c != " " && space && usedAtSpace > width / 2) {
                rest = out.back().substr(space + 1);
                restWidth = used - usedAtSpace - 1;
                out.back().resize(space);
                if (!codeAtSpace.empty()) { out.back() += "\033[0m"; rest = codeAtSpace + rest; }
            } else {
                if (!code.empty()) out.back() += "\033[0m";
                rest = code;
            }
            out.push_back(rest);
            used = restWidth;
            space = 0;
            if (atSpaces && c == " ") continue;  // the break stands for it
        }
        if (c == " ") {
            space = out.back().size();
            usedAtSpace = used;
            codeAtSpace = code;
        }
        out.back() += c;
        used += w;
    }
    return out;
}

std::vector<std::string> wrap(const std::string& s, int width) { return split(s, width, true); }
std::string clip(const std::string& s, int width) { return split(s, width, false)[0]; }

std::vector<std::string> wrapIndented(const std::string& s, int width) {
    const size_t text = s.find_first_not_of(' ');
    const size_t indent = text == std::string::npos ? 0 : std::min<size_t>(text, 12);
    auto out = wrap(s.substr(indent), width - static_cast<int>(indent));
    for (auto& piece : out) piece.insert(0, indent, ' ');
    return out;
}

std::string columns(const std::string& s, int column, int width) {
    const std::string plain = withoutCodes(s);
    return fit(plain, column + width).substr(fit(plain, column).size());
}

TerminalScreen::TerminalScreen() : color(!std::getenv("NO_COLOR")) {
    std::cout << "\033[?1049h";  // a screen of its own: what was there before comes back later
    resume();
}

TerminalScreen::~TerminalScreen() {
    pause();
    std::cout << "\033[?1049l" << std::flush;
}

void TerminalScreen::resume() {
    if (active) return;
    active = true;
    console.enter();
    std::cout << "\033[?25l\033[?1000h\033[?1006h" << std::flush;  // hide the cursor, report the mouse
    measure();
}

void TerminalScreen::pause() {
    if (!active) return;
    active = false;
    input.clear();
    std::cout << "\033[?1003l\033[?1006l\033[?1000l\033[?25h\033[H\033[2J" << std::flush;
    console.leave();
}

void TerminalScreen::measure() {
    const auto size = platform::RawConsole::size();
    if (size.first && size.second) std::tie(height, breadth) = size;
}

void TerminalScreen::followMouse(bool on) {
    // Switching the fuller report off also ends the plain one in some terminals.
    std::cout << (on ? "\033[?1003h" : "\033[?1003l\033[?1000h") << std::flush;
}

void TerminalScreen::draw(const std::vector<std::string>& lines, int row, int column, int highlighted, const std::vector<Overlay>& overlays) {
    // Synchronized update reduces flicker on terminals that support DEC mode 2026,
    // and per-line clearing avoids full-screen black flashes between redraws.
    std::string out = "\033[?2026h\033[H";
    const size_t shown = std::min<size_t>(lines.size(), height);
    for (size_t i = 0; i < shown; ++i) out += (i ? "\r\n" : "") + clip(lines[i], width()) + "\033[0m\033[K";
    if (static_cast<int>(shown) < height) out += "\033[J";
    if (highlighted && row < static_cast<int>(shown)) {
        const int visible = std::min(highlighted, width() - column);
        out += "\033[" + std::to_string(row + 1) + ";" + std::to_string(column + 1) + "H" + theme::focusPrefix(color) +
               columns(lines[row], column, visible) + "\033[0m";
    }
    for (const auto& o : overlays) {
        if (o.row >= height || o.column >= width()) continue;
        out += "\033[" + std::to_string(o.row + 1) + ";" + std::to_string(o.column + 1) + "H\033[0m" + clip(o.text, width() - o.column) + "\033[0m";
    }
    out += "\033[?2026l";
    std::cout << out << std::flush;
}

void TerminalScreen::showCursor(int row, int column) {
    std::cout << "\033[" << row + 1 << ";" << column + 1 << "H\033[?25h" << std::flush;
}

void TerminalScreen::hideCursor() { std::cout << "\033[?25l" << std::flush; }

bool TerminalScreen::hasInput() const {
    return !input.empty() || console.wait(0) == platform::RawConsole::Wait::Input;
}

Event TerminalScreen::next(bool writing, int milliseconds) {
    while (true) {
        if (auto e = decodeEvent(input, false, writing)) return *e;
        const auto what = console.wait(input.empty() ? milliseconds : 50);
        if (what == platform::RawConsole::Wait::Resized) return Event{Event::Refresh};
        if (what == platform::RawConsole::Wait::Nothing) {
            if (auto e = decodeEvent(input, true, writing)) return *e;
            return Event{Event::Refresh};
        }
        const std::string more = console.read();
        if (more.empty()) return Event{Event::Closed};
        input += more;
    }
}
