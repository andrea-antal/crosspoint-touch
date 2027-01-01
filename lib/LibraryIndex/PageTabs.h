#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace library {

// Big section buttons beside a sorted list. A section holds whole letters, and its
// pages stop where it ends, so a button's label is always true.
struct PageTabs {
  static constexpr int MAX = 6;
  int count = 0;  // 0 when everything already fits on one screen
  int rowsPerScreen = 1;
  int starts[MAX + 1] = {};  // first row of each section, then the book count

  int firstRow(int tab) const { return starts[tab]; }
  int tabForRow(int row) const;
  int pageStart(int row) const;
  int pageEnd(int row) const;  // one past the last row of the page starting at row
  // Moves a page start by whole pages, into the next or previous section when needed.
  int turnPage(int row, int pages) const;
};

// Picks the sections that need the fewest screens, then the most even ones.
// initialAt must give rows with the same letter next to each other.
PageTabs planPageTabs(int books, int rowsPerScreen, const std::function<uint32_t(int row)>& initialAt);

// "A-C" for the group initials at both ends of a button, "S" when they match.
// 0 is the shared group for digits and symbols and shows as "#".
std::string pageTabLabel(uint32_t first, uint32_t last);

// The cover grid scrolls like a list of books, two to a row and two rows to a page.
constexpr int COVER_GRID_COLUMNS = 2;
constexpr int COVER_GRID_PAGE = 4;

// Book count rounded up to whole rows, so the last page also starts on a row.
constexpr int coverGridSlots(const int books) {
  return (books + COVER_GRID_COLUMNS - 1) / COVER_GRID_COLUMNS * COVER_GRID_COLUMNS;
}

// Moves a mid-row top to a row start without losing the selected book.
constexpr int coverGridTop(const int top, const int selected) {
  if (top % COVER_GRID_COLUMNS == 0) return top;
  return selected == top ? top - 1 : top + 1;
}

// Text size for a title printed on a blank cover. Sizes run from biggest (0) to
// smallest; picks the first that holds the whole title without splitting a word,
// or the smallest when none does.
int coverTitleSize(const std::string& title, int sizes, int width, int height,
                   const std::function<int(int size, const std::string& text)>& textWidth,
                   const std::function<int(int size)>& lineHeight);

}  // namespace library
