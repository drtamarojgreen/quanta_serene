#include "TextEditor.h"

#include <algorithm>

#include "CalendarView.h"
#include "TerminalTheme.h"

void TextBuffer::insert(const std::string& text) {
    for (size_t i = 0; i < text.size();) {
        size_t n = 1;
        while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xC0) == 0x80) ++n;
        const std::string c = text.substr(i, n);
        i += n;
        if (c == "\n") { newLine(); continue; }
        if (c == "\r") continue;
        content[line].insert(content[line].begin() + at, c);
        ++at;
    }
}

void TextBuffer::newLine() {
    Line rest(content[line].begin() + at, content[line].end());
    content[line].resize(at);
    content.insert(content.begin() + line + 1, rest);
    ++line;
    at = 0;
}

void TextBuffer::backspace() {
    if (at == 0 && line == 0) return;
    left();
    remove();
}

void TextBuffer::remove() {
    if (at < static_cast<int>(content[line].size())) {
        content[line].erase(content[line].begin() + at);
    } else if (line + 1 < lines()) {
        content[line].insert(content[line].end(), content[line + 1].begin(), content[line + 1].end());
        content.erase(content.begin() + line + 1);
    }
}

void TextBuffer::left() {
    if (at > 0) --at;
    else if (line > 0) at = static_cast<int>(content[--line].size());
}

void TextBuffer::right() {
    if (at < static_cast<int>(content[line].size())) ++at;
    else if (line + 1 < lines()) { ++line; at = 0; }
}

std::vector<TextBuffer::Row> TextBuffer::layout() const {
    std::vector<Row> out;
    for (int l = 0; l < lines(); ++l) {
        const Line& all = content[l];
        int from = 0, used = 0, space = -1;  // `space`: after the last one on this row
        for (int i = 0; i < static_cast<int>(all.size()); ++i) {
            const int w = displayWidth(all[i]);
            while (used + w >= width && i > from) {  // one column stays free for the cursor
                const int to = space > from ? space : i;
                out.push_back({l, from, to});
                from = to;
                used = 0;
                for (int k = from; k < i; ++k) used += displayWidth(all[k]);
                space = -1;
            }
            used += w;
            if (all[i] == " ") space = i + 1;
        }
        out.push_back({l, from, static_cast<int>(all.size())});
    }
    return out;
}

int TextBuffer::rowOf(const std::vector<Row>& rows) const {
    int found = 0;
    for (size_t i = 0; i < rows.size(); ++i) if (rows[i].line == line && rows[i].from <= at) found = static_cast<int>(i);
    return found;
}

std::vector<std::string> TextBuffer::rows() const {
    std::vector<std::string> out;
    for (const auto& r : layout()) {
        std::string s;
        for (int i = r.from; i < r.to; ++i) s += content[r.line][i];
        out.push_back(s);
    }
    return out;
}

int TextBuffer::cursorRow() const { return rowOf(layout()); }

int TextBuffer::cursorColumn() const {
    const auto all = layout();
    int column = 0;
    for (int i = all[rowOf(all)].from; i < at; ++i) column += displayWidth(content[line][i]);
    return column;
}

void TextBuffer::toRow(int row, int column) {
    const auto all = layout();
    const int last = static_cast<int>(all.size()) - 1;
    const Row& r = all[std::max(0, std::min(row, last))];
    line = r.line;
    at = r.from;
    int used = 0;
    // The end of a row that goes on below belongs to the next row.
    const bool goesOn = r.to < static_cast<int>(content[r.line].size());
    while (at < r.to - (goesOn ? 1 : 0)) {
        const int w = displayWidth(content[line][at]);
        if (used + w > column) break;
        used += w;
        ++at;
    }
}

void TextBuffer::up(int n) { toRow(std::max(0, cursorRow() - n), cursorColumn()); }
void TextBuffer::down(int n) { toRow(cursorRow() + n, cursorColumn()); }
void TextBuffer::home() { toRow(cursorRow(), 0); }
void TextBuffer::end() { toRow(cursorRow(), width * 2); }
void TextBuffer::place(int row, int column) { toRow(row, column); }

std::string TextBuffer::text() const {
    std::string out;
    for (size_t l = 0; l < content.size(); ++l) {
        if (l) out += "\n";
        for (const auto& c : content[l]) out += c;
    }
    return out;
}

namespace {

/// Where things are on the screen while writing.
struct Layout {
    bool shown = false, beside = false;  ///< the reference
    int panelTop = 0, panelRows = 0, panelWidth = 0;
    int textTop = 1, textLeft = 0, textRows = 1, textWidth = 80;
    Layout(const TerminalScreen& screen, bool wanted) : shown(wanted && screen.rows() >= 12) {
        const int rows = screen.rows(), width = screen.width();
        textRows = std::max(1, rows - 2);
        textWidth = width;
        if (!shown) return;
        beside = width >= 110;
        if (beside) {
            panelWidth = width / 2 - 1;
            panelRows = rows - 2;
            textLeft = panelWidth + 2;
            textWidth = width - textLeft;
        } else {
            panelWidth = width;
            panelRows = (rows - 3) / 2;
            textTop = panelRows + 2;
            textRows = rows - 1 - textTop;
        }
        panelTop = 1;
    }
};

}  // namespace

void turnPages(int& page, int& scroll, int rows, int visible, int pages, const std::function<int(int)>& lengthOf) {
    auto last = [&](int p) { return std::max(0, lengthOf(p) - visible); };
    if (rows > 0) {
        if (scroll < last(page)) scroll = std::min(scroll + rows, last(page));
        else if (page + 1 < pages) { ++page; scroll = 0; }
    } else if (scroll > 0) {
        scroll = std::max(0, scroll + rows);
    } else if (page > 0) {
        --page;
        scroll = last(page);
    }
}

std::optional<std::string> writeText(TerminalScreen& screen, const std::string& title, const Pages& pages, int lockSeconds,
                                     const std::function<bool()>& unlock) {
    bool showPages = !pages.empty(), giveUp = false;
    Layout at(screen, showPages);
    TextBuffer text(at.textWidth);
    int top = 0, page = 0, scroll = 0;
    const std::string save = "Ctrl-S save", cancel = "Esc cancel";
    const bool color = screen.hasColor();
    auto bar = [color](const std::string& s, int width) { return theme::bar(" " + s, width, color, theme::kEditorBar); };
    auto arrange = [&] {
        at = Layout(screen, showPages);
        text.resize(at.textWidth);
    };
    auto wrapped = [&](int p) {
        std::vector<std::string> out;
        for (const auto& l : pages[p].lines) for (const auto& piece : wrapIndented(l, at.panelWidth)) out.push_back(piece);
        return out;
    };
    auto turn = [&](int rows) {
        turnPages(page, scroll, rows, at.panelRows, static_cast<int>(pages.size()), [&](int p) { return static_cast<int>(wrapped(p).size()); });
    };
    auto draw = [&] {
        const std::vector<std::string> panel = at.shown ? wrapped(page) : std::vector<std::string>();
        const int panelLength = static_cast<int>(panel.size());
        scroll = std::max(0, std::min(scroll, panelLength - at.panelRows));
        const auto rows = text.rows();
        const int row = text.cursorRow();
        top = std::max(0, std::min(top, row));
        if (row >= top + at.textRows) top = row - at.textRows + 1;

        std::string panelTitle = pages.empty() ? "" : pages[page].title;
        if (panelLength > at.panelRows) panelTitle += "  (" + std::to_string(scroll + at.panelRows) + "/" + std::to_string(panelLength) + ")";
        auto panelRow = [&](int i) { return scroll + i < panelLength ? panel[scroll + i] : std::string(); };
        auto textRow = [&](int i) { return top + i < static_cast<int>(rows.size()) ? rows[top + i] : std::string(); };
        std::vector<std::string> lines;
        if (at.beside) {
            lines.push_back(bar(panelTitle, at.panelWidth) + "  " + bar(title, at.textWidth));
            const std::string sep = theme::paint(color, theme::kRule, "│") + " ";
            for (int i = 0; i < at.textRows; ++i) {
                const std::string left = panelRow(i);
                lines.push_back(left + "\033[0m" + std::string(std::max(0, at.panelWidth - displayWidth(withoutCodes(left))), ' ') + sep + textRow(i));
            }
        } else {
            if (at.shown) {
                lines.push_back(bar(panelTitle, screen.width()));
                for (int i = 0; i < at.panelRows; ++i) lines.push_back(panelRow(i) + "\033[0m");
            }
            lines.push_back(bar(title, screen.width()));
            for (int i = 0; i < at.textRows; ++i) lines.push_back(textRow(i));
        }
        std::string help = save + "  " + cancel;
        if (!pages.empty()) help += at.shown ? "  PgDn older  PgUp newer  Ctrl-P hide notes" : "  Ctrl-P show notes";
        if (screen.width() >= 100) help += "  Ctrl-F 80 columns";
        const std::string statusLine = help + "  ·  " + std::to_string(text.lines()) + (text.lines() == 1 ? " line" : " lines");
        lines.push_back(giveUp ? theme::bar(" Give up this note? y: yes, it is lost   any other key: go on writing", screen.width(), color, theme::kEditorWarn)
                               : theme::bar(statusLine, screen.width(), color, theme::kFooterBar));
        screen.draw(lines);
        if (!giveUp) screen.showCursor(at.textTop + row - top, at.textLeft + text.cursorColumn());
    };

    Instant active = nowInstant();
    struct HideCursor { TerminalScreen& s; ~HideCursor() { s.hideCursor(); } } hide{screen};
    while (true) {
        if (!screen.hasInput()) draw();  // pasted text is drawn once, not letter by letter
        const Event e = screen.next(true, lockSeconds * 1000);
        if (e.kind == Event::Closed) return std::nullopt;
        if (e.kind == Event::Refresh) {
            screen.measure();
            arrange();
            if (nowInstant() - active < lockSeconds) continue;
            screen.pause();
            while (!unlock()) {}
            screen.resume();
            arrange();
            active = nowInstant();
            continue;
        }
        active = nowInstant();
        bool leave = false;
        if (giveUp) {
            if (e.kind == Event::Text && (e.text == "y" || e.text == "Y")) return std::nullopt;
            if (e.kind == Event::Text || e.kind == Event::Key || e.kind == Event::Click) giveUp = false;
            continue;
        }
        const bool overPanel = at.shown && (at.beside ? e.column < at.panelWidth : e.row <= at.panelRows);
        if (e.kind == Event::Text) {
            text.insert(e.text);
        } else if (e.kind == Event::WheelUp || e.kind == Event::WheelDown) {
            const int direction = e.kind == Event::WheelUp ? -1 : 1;
            if (overPanel) turn(3 * direction);
            else if (direction < 0) text.up(3);
            else text.down(3);
        } else if (e.kind == Event::Click) {
            if (e.row == screen.rows() - 1) {
                const int saveEnd = displayWidth(save), cancelStart = saveEnd + 2;
                if (e.column < saveEnd) { if (!text.empty()) return text.text(); }
                else if (e.column >= cancelStart && e.column < cancelStart + displayWidth(cancel)) leave = true;
            } else if (!overPanel && e.row >= at.textTop && e.column >= at.textLeft) {
                text.place(top + e.row - at.textTop, e.column - at.textLeft);
            }
        } else if (e.kind == Event::Key) {
            switch (e.key) {
                case kEnter: text.newLine(); break;
                case 8: case 127: text.backspace(); break;
                case kDelete: text.remove(); break;
                case kLeft: text.left(); break;
                case kRight: text.right(); break;
                case kUp: text.up(); break;
                case kDown: text.down(); break;
                case kPageUp: if (at.shown) turn(1 - at.panelRows); else text.up(at.textRows - 1); break;
                case kPageDown: if (at.shown) turn(at.panelRows - 1); else text.down(at.textRows - 1); break;
                case kHome: text.home(); break;
                case kEnd: text.end(); break;
                case kTab: text.insert("    "); break;
                case 6:  // Ctrl-F
                    screen.setFull(!screen.isFull());
                    arrange();
                    break;
                case 16:  // Ctrl-P
                    showPages = !showPages && !pages.empty();
                    arrange();
                    break;
                case 19: if (!text.empty()) return text.text(); break;  // Ctrl-S
                case kEscape: case 3: leave = true; break;
            }
        }
        if (leave) {
            if (text.empty()) return std::nullopt;
            giveUp = true;
        }
    }
}
