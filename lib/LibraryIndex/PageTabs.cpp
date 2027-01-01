#include "PageTabs.h"

#include <algorithm>
#include <vector>

#include <Utf8.h>

namespace library {

int PageTabs::tabForRow(const int row) const {
  int tab = 0;
  while (tab + 1 < count && starts[tab + 1] <= row) tab++;
  return tab;
}

int PageTabs::pageStart(const int row) const {
  const int first = firstRow(tabForRow(row));
  return first + (row - first) / rowsPerScreen * rowsPerScreen;
}

int PageTabs::pageEnd(const int row) const { return std::min(row + rowsPerScreen, firstRow(tabForRow(row) + 1)); }

int PageTabs::turnPage(int row, int pages) const {
  for (; pages > 0 && pageEnd(row) < starts[count]; pages--) row = pageEnd(row);
  for (; pages < 0 && row > 0; pages++) row = pageStart(row - 1);
  return row;
}

PageTabs planPageTabs(const int books, const int rowsPerScreen, const std::function<uint32_t(int)>& initialAt) {
  PageTabs tabs;
  if (rowsPerScreen <= 0 || books <= rowsPerScreen) return tabs;

  // Row where each letter starts, by binary search: every look reads the card.
  // ponytail: past 64 different initials (a big Chinese library) the rest count as one letter.
  constexpr int MAX_LETTERS = 64;
  std::vector<int> letters{0};
  while (static_cast<int>(letters.size()) < MAX_LETTERS) {
    const uint32_t initial = initialAt(letters.back());
    int same = letters.back();
    int other = books;
    while (other - same > 1) {
      const int middle = same + (other - same) / 2;
      (initialAt(middle) == initial ? same : other) = middle;
    }
    if (other == books) break;
    letters.push_back(other);
  }
  const int letterCount = static_cast<int>(letters.size());
  if (letterCount < 2) return tabs;
  letters.push_back(books);

  // best[s][l]: cheapest way to put the first l letters in s sections.
  constexpr int64_t NONE = INT64_MAX;
  struct Choice {
    int64_t cost = NONE;
    int from = 0;
  };
  const int maxTabs = std::min(PageTabs::MAX, letterCount);
  const auto width = static_cast<size_t>(letterCount + 1);
  std::vector<Choice> best(static_cast<size_t>(maxTabs + 1) * width);
  const auto at = [&](const int sections, const int upTo) -> Choice& {
    return best[static_cast<size_t>(sections) * width + static_cast<size_t>(upTo)];
  };
  at(0, 0).cost = 0;
  for (int sections = 1; sections <= maxTabs; sections++) {
    for (int upTo = sections; upTo <= letterCount; upTo++) {
      for (int from = sections - 1; from < upTo; from++) {
        if (at(sections - 1, from).cost == NONE) continue;
        const int64_t rows = letters[static_cast<size_t>(upTo)] - letters[static_cast<size_t>(from)];
        const int64_t screens = (rows + rowsPerScreen - 1) / rowsPerScreen;
        const int64_t cost = at(sections - 1, from).cost + (screens << 40) + rows * rows;
        if (cost < at(sections, upTo).cost) at(sections, upTo) = {cost, from};
      }
    }
  }

  tabs.count = 2;
  for (int sections = 3; sections <= maxTabs; sections++) {
    if (at(sections, letterCount).cost < at(tabs.count, letterCount).cost) tabs.count = sections;
  }
  tabs.rowsPerScreen = rowsPerScreen;
  int letter = letterCount;
  for (int tab = tabs.count; tab >= 0; tab--) {
    tabs.starts[tab] = letters[static_cast<size_t>(letter)];
    letter = at(tab, letter).from;
  }
  return tabs;
}

std::string pageTabLabel(const uint32_t first, const uint32_t last) {
  const auto append = [](std::string& out, uint32_t cp) {
    if (cp == 0) cp = '#';
    if (cp >= 'a' && cp <= 'z') cp -= 'a' - 'A';
    utf8AppendCodepoint(cp, out);
  };
  std::string label;
  append(label, first);
  if (first != last) {
    label.push_back('-');
    append(label, last);
  }
  return label;
}

int coverTitleSize(const std::string& title, const int sizes, const int width, const int height,
                   const std::function<int(int, const std::string&)>& textWidth,
                   const std::function<int(int)>& lineHeight) {
  for (int size = 0; size < sizes - 1; size++) {
    const int maxLines = height / lineHeight(size);
    int lines = 1;
    bool fits = true;
    std::string line;
    for (size_t start = 0; fits && start < title.size();) {
      const size_t end = std::min(title.find(' ', start), title.size());
      const std::string word = title.substr(start, end - start);
      start = end + 1;
      const std::string longer = line.empty() ? word : line + " " + word;
      if (textWidth(size, longer) <= width) {
        line = longer;
        continue;
      }
      if (!line.empty()) lines++;
      line = word;
      fits = textWidth(size, word) <= width;
    }
    if (fits && lines <= maxLines) return size;
  }
  return sizes - 1;
}

}  // namespace library
