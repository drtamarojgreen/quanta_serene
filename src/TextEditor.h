#ifndef TEXTEDITOR_H
#define TEXTEDITOR_H

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "TerminalScreen.h"

/// Text being edited: any number of lines, with a cursor. Long lines are shown on several
/// rows, broken between words; the text itself is not changed by that.
class TextBuffer {
public:
    explicit TextBuffer(int width) : width(width) {}

    void insert(const std::string& text);  ///< may contain line breaks
    void newLine();
    void backspace();
    void remove();  ///< the character under the cursor
    void left();
    void right();
    void up(int rows = 1);
    void down(int rows = 1);
    void home();
    void end();
    void place(int row, int column);  ///< the cursor, at a position on the screen
    void resize(int newWidth) { width = newWidth; }

    std::vector<std::string> rows() const;  ///< as shown
    int cursorRow() const;
    int cursorColumn() const;
    std::string text() const;
    int lines() const { return static_cast<int>(content.size()); }
    bool empty() const { return content.size() == 1 && content[0].empty(); }

private:
    using Line = std::vector<std::string>;  // of whole characters
    struct Row { int line, from, to; };
    std::vector<Line> content{Line()};
    int line = 0, at = 0;  ///< the cursor: before character `at` of a line
    int width;
    std::vector<Row> layout() const;
    int rowOf(const std::vector<Row>& rows) const;
    void toRow(int row, int column);
};

/// Pages to read while writing: beside the text if the screen is wide, else above it.
struct Page { std::string title; std::vector<std::string> lines; };
using Pages = std::vector<Page>;

/// Moves a view of pages by `rows` lines. Past the end of a page comes the next one, from its
/// beginning; before the beginning comes the one before, at its end.
void turnPages(int& page, int& scroll, int rows, int visible, int pages, const std::function<int(int)>& lengthOf);

/// Lets the user write a text on the whole screen, with the pages in view if there are any. Nothing if it was given up. After
/// `lockSeconds` without a key or click the text is hidden until `unlock` returns true; it
/// is called with the screen paused.
std::optional<std::string> writeText(TerminalScreen& screen, const std::string& title, const Pages& pages, int lockSeconds, const std::function<bool()>& unlock);

#endif
