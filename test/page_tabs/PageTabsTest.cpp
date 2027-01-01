#include <LibraryText.h>
#include <PageTabs.h>
#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

using library::pageTabLabel;

namespace {
uint32_t initial(const char* title) { return library::foldedGroupInitial(library::fold(title)); }

library::PageTabs plan(const std::string& initials, const int rows = 14) {
  return library::planPageTabs(static_cast<int>(initials.size()), rows, [&](const int row) {
    return static_cast<uint32_t>(static_cast<unsigned char>(initials[static_cast<size_t>(row)]));
  });
}

std::string spread(const std::vector<std::pair<char, int>>& letters) {
  std::string out;
  for (const auto& [letter, books] : letters) out.append(static_cast<size_t>(books), letter);
  return out;
}
}  // namespace

TEST(PageTabs, HiddenWhenEverythingFitsOrThereIsOneLetter) {
  EXPECT_EQ(plan("").count, 0);
  EXPECT_EQ(plan("aabbccddeeffgg").count, 0);
  EXPECT_EQ(plan("aabbccddeeffggh").count, 2);
  EXPECT_EQ(plan("aabbccddeeffggh", 0).count, 0);
  EXPECT_EQ(plan(std::string(90, 't')).count, 0);
}

// Andrea's 100 titles by first letter; "The ..." makes T a third of them.
const std::string TITLES = spread({{'a', 7}, {'b', 2}, {'c', 5}, {'d', 7}, {'e', 1}, {'f', 7}, {'g', 4},
                                   {'h', 3}, {'i', 6}, {'j', 1}, {'l', 2}, {'m', 2}, {'n', 2}, {'o', 4},
                                   {'p', 3}, {'r', 3}, {'s', 4}, {'t', 31}, {'v', 2}, {'w', 3}, {'y', 1}});

TEST(PageTabs, RealLibraryNeedsTheFewestScreens) {
  const auto tabs = plan(TITLES);
  ASSERT_EQ(tabs.count, 6);
  int screens = 0;
  for (int i = 0; i < 6; i++) screens += (tabs.firstRow(i + 1) - tabs.firstRow(i) + 13) / 14;
  EXPECT_EQ(screens, 8);
}

TEST(PageTabs, NoLetterIsSplitAndEveryBookIsCovered) {
  std::string reversed(TITLES.rbegin(), TITLES.rend());
  std::string many;  // more initials than the planner tracks
  for (int i = 0; i < 200; i++) many += std::string(3, static_cast<char>(i + 1));
  for (const auto& books : {TITLES, reversed, many, std::string(2000, 'a') + std::string(2000, 'b')}) {
    const auto tabs = plan(books);
    ASSERT_GT(tabs.count, 1);
    ASSERT_LE(tabs.count, 6);
    EXPECT_EQ(tabs.firstRow(0), 0);
    EXPECT_EQ(tabs.firstRow(tabs.count), static_cast<int>(books.size()));
    for (int i = 1; i < tabs.count; i++) {
      const auto row = static_cast<size_t>(tabs.firstRow(i));
      ASSERT_GT(tabs.firstRow(i), tabs.firstRow(i - 1));
      EXPECT_NE(books[row], books[row - 1]);
    }
  }
}

TEST(PageTabs, PagesStopWhereTheirSectionEnds) {
  const auto tabs = plan(TITLES);
  int row = 0;
  int seen = 0;
  for (int page = 0; page < 8; page++) {
    EXPECT_EQ(row, seen);
    EXPECT_EQ(tabs.tabForRow(row), tabs.tabForRow(tabs.pageEnd(row) - 1));
    EXPECT_LE(tabs.pageEnd(row) - row, 14);
    seen = tabs.pageEnd(row);
    const int next = tabs.turnPage(row, 1);
    if (page < 7) EXPECT_EQ(tabs.turnPage(next, -1), row);
    row = next;
  }
  EXPECT_EQ(seen, 100);
  EXPECT_EQ(tabs.turnPage(row, 1), row);
  EXPECT_EQ(tabs.turnPage(0, -1), 0);
  EXPECT_EQ(tabs.turnPage(0, 3), tabs.turnPage(tabs.turnPage(tabs.turnPage(0, 1), 1), 1));
}

TEST(PageTabs, AnyRowFindsItsPage) {
  const auto tabs = plan(TITLES);
  for (int row = 0; row < 100; row++) {
    const int start = tabs.pageStart(row);
    EXPECT_LE(start, row);
    EXPECT_GT(tabs.pageEnd(start), row);
    EXPECT_EQ(tabs.pageStart(start), start);
  }
}

TEST(PageTabs, Labels) {
  EXPECT_EQ(pageTabLabel('a', 'c'), "A-C");
  EXPECT_EQ(pageTabLabel('s', 's'), "S");
  EXPECT_EQ(pageTabLabel(0, 'b'), "#-B");
  EXPECT_EQ(pageTabLabel(0, 0), "#");
}

TEST(PageTabs, NumbersAndSymbolsShareOneGroup) {
  EXPECT_EQ(pageTabLabel(initial("1984"), initial("20,000 Leagues")), "#");
  EXPECT_EQ(initial("\"Surely You're Joking\""), static_cast<uint32_t>('s'));
}

TEST(PageTabs, HungarianAccentsSitWithTheirBaseLetter) {
  EXPECT_EQ(pageTabLabel(initial("Árnyékország"), initial("Őszi álom")), "A-O");
  EXPECT_EQ(pageTabLabel(initial("Édes Anna"), initial("Űrhajó")), "E-U");
}

TEST(PageTabs, OtherAlphabetsKeepTheirOwnLetters) {
  EXPECT_EQ(pageTabLabel(initial("Zen"), initial("Анна Каренина")), "Z-А");
  EXPECT_EQ(pageTabLabel(initial("Ωμέγα"), initial("三体")), "Ω-三");
}

TEST(PageTabs, AuthorsUseTheSurnameTheListIsSortedBy) {
  EXPECT_EQ(pageTabLabel(library::authorGroupInitial("Isaac Asimov"), library::authorGroupInitial("Octavia E. Butler")),
            "A-B");
  EXPECT_EQ(library::authorGroupInitial("Magda Szab\u00f3"), static_cast<uint32_t>('s'));
  EXPECT_EQ(library::authorGroupInitial("Plato"), static_cast<uint32_t>('p'));
  EXPECT_EQ(pageTabLabel(library::authorGroupInitial(""), library::authorGroupInitial("")), "#");
}

TEST(CoverGridPaging, CountFillsTheLastRow) {
  EXPECT_EQ(library::coverGridSlots(84), 84);
  EXPECT_EQ(library::coverGridSlots(85), 86);
  EXPECT_EQ(library::coverGridSlots(0), 0);
}

TEST(CoverGridPaging, TopStartsARowAndKeepsTheSelectionVisible) {
  EXPECT_EQ(library::coverGridTop(4, 0), 4);
  // Following a selection moves the top the least possible, which can land mid-row.
  for (int top = 0; top < 40; top++) {
    for (int selected = top; selected < top + 4; selected++) {
      const int aligned = library::coverGridTop(top, selected);
      EXPECT_EQ(aligned % 2, 0);
      EXPECT_GE(selected, aligned);
      EXPECT_LT(selected, aligned + 4);
    }
  }
}

// Stand-in font: size 0 is the biggest, every letter is as wide as its size.
int titleSize(const std::string& title, const int width, const int height) {
  static constexpr int LETTER[] = {20, 15, 10};
  return library::coverTitleSize(
      title, 3, width, height,
      [](const int size, const std::string& text) { return LETTER[size] * static_cast<int>(text.size()); },
      [](const int size) { return LETTER[size] * 2; });
}

TEST(CoverTitle, ShortTitlesUseTheBiggestText) { EXPECT_EQ(titleSize("Dune", 200, 200), 0); }

TEST(CoverTitle, LongTitlesStepDownUntilEveryLineFits) {
  // 200 px holds 10, 13 or 20 letters a line; 80 px holds 2, 2 or 4 lines.
  EXPECT_EQ(titleSize("aaaa bbbb cccc dddd", 200, 80), 0);
  EXPECT_EQ(titleSize("aaaa bbbb cccc dddd eeee", 200, 80), 2);
  EXPECT_EQ(titleSize("aaaaaa bbbbbb cccccc", 200, 80), 1);
}

TEST(CoverTitle, AWordIsNeverSplitWhileASmallerSizeHoldsIt) {
  EXPECT_EQ(titleSize("aaaaaaaaaaaa", 200, 200), 1);
  EXPECT_EQ(titleSize("a aaaaaaaaaaaaaaaaaa", 200, 200), 2);
}

TEST(CoverTitle, NothingFitsFallsBackToTheSmallest) {
  EXPECT_EQ(titleSize(std::string(300, 'a'), 200, 200), 2);
  EXPECT_EQ(titleSize("one two three four five six seven eight", 60, 40), 2);
  EXPECT_EQ(titleSize("", 200, 200), 0);
}
