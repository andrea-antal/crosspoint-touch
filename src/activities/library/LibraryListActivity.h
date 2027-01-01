#pragma once

#include <LibraryIndexFile.h>
#include <PageTabs.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"
#include "components/HomeCoverCache.h"

// One Library screen: every indexed book on the card shown by recency, title,
// or author. The Recent shelf orders by file modification time (when a book
// landed on the card) and pins the recently OPENED books from RecentBooksStore
// on top, so active reads and fresh arrivals share one list.
//
// The two-slot row is the whole point rather than a styling choice: the problem
// being solved is "I cannot find my books because I do not know the authors",
// and that is answered by a column the eye can sweep, not by a tidier filename.
//
// Rows render through fui::list on the UiTabListActivity ring (0 = the sort
// strip, 1..N = the books), which is what brings touch to rows and tabs. Titles
// wrap to two lines and are ellipsized beyond that; only rows with a long
// title grow taller.
//
// Only the visible window of rows is materialized per render (strings and
// ListItems for at most one page). The ordinary shelf therefore keeps one page
// of strings; an active search additionally uses one fallible uint16_t slot per
// indexed book so an allocation failure remains recoverable on the C3.
class LibraryListActivity final : public UiTabListActivity {
 public:
  LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;

 protected:
  // --- UiListActivity / UiTabListActivity contract ---------------------------
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
#if FREEINK_CAP_TOUCH
  // A cover has no row to slide open; its long-press menu deletes.
  bool canSwipeDelete(int index) const override {
    return !coverGridShown() && !groupsCollapsed && index >= 0 && index < listCount();
  }
  void swipeDelete(int index) override;
#endif
  int tabCount() const override;
  int activeTab() const override;
  const char* tabLabel(int index) const override;
  freeink::ui::TabIndicator tabIndicator(int index) const override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void navigateButtons() override;
  // The FreeInkUI header owns both the title and search touch target.
  void drawChrome() override {}
  void drawFooter() override;
  // OptionPopup is a self-contained modal: it owns rendering (and the button
  // hints) whenever it is up.
  void render(RenderLock&& lock) override;
  void requestUpdate(bool immediate = false) override;

 private:
  // The screen's own actions, after the base's ACTION_ROW / ACTION_TAB.
  static constexpr freeink::ui::ActionId ACTION_SEARCH = ACTION_TAB_USER;
  // The app holds 8 handlers and ignores any more; with the base's three, this list is full.
  static constexpr freeink::ui::ActionId ACTION_BACK = ACTION_SEARCH + 1;
  static constexpr freeink::ui::ActionId ACTION_PAGE = ACTION_BACK + 1;
  static constexpr freeink::ui::ActionId ACTION_SURPRISE = ACTION_PAGE + 1;       // a random book, or another one
  static constexpr freeink::ui::ActionId ACTION_SURPRISE_OPEN = ACTION_SURPRISE + 1;

  // Walk the card and write a fresh index. Blocking, with a popup: at ~70 books
  // it is well under a second, and it only runs when the index is missing or the
  // user asks.
  bool rebuildIndex();
  bool openIndex();  // and keeps it in memory where the board has room

  // Input
  void openSelectedBook();
  void openSearch();
  // Shared tail of row activation and the options menu's Open entry.
  void openBookByPath(const std::string& path);
  void promptRebuildIndex();
  void resetAfterRebuild();
  // Recent-row long-press menu: open / remove from recents / delete / rebuild.
  void showRecentBookOptions(int entry);
  void promptRemoveRecentBook(const std::string& path, const std::string& title);
  // Long-press delete owns the gesture where grouping does not apply: the
  // Recent sort, degraded lists, and any active search result.
  bool deleteEligible() const;
  // Resolves the row's path and title, then confirms via promptDeleteBookByPath.
  void promptDeleteBook(int entry);
  void promptDeleteBookByPath(const std::string& path, const std::string& title);
  bool collapseGroups(int bookEntry);
  void expandGroup(int groupEntry);
  void restoreExpandedList();
  void selectTab(int index, bool toggleIfActive);
  void toggleSortDirection();
  // Sub-screens act on button press, so a button still held when we resume must
  // not also act here. Records what to swallow on the next release.
  void swallowHeldReleases();
  // Staged back-out shared by Button::Back and the header back arrow.
  void handleBackAction();
  static void searchActionTrampoline(const freeink::ui::ActionEvent& event, void* user);
  static void pageActionTrampoline(const freeink::ui::ActionEvent& event, void* user);
  static void backActionTrampoline(const freeink::ui::ActionEvent& event, void* user);

  // Data
  void applyFilter();
  int bookRowCount() const;
  int rowFor(int entry) const;
  bool pathFor(int entry, std::string& path);
  // fileName, when asked for, is the on-card name the row's icon derives from
  // (the display title may come from metadata and carry no extension).
  bool rowTextFor(int entry, std::string& title, std::string& author, std::string* fileName = nullptr);
  uint32_t titleInitialFor(int entry);
  uint32_t pageInitialFor(int entry);  // surname initial in author order
  bool buildGroupStarts();
  int groupForBook(int bookEntry) const;
  bool groupable() const;

  // Screen building
  void buildHeader(UiScreen& screen);
  // Materializes ListItems and their strings for the visible window only.
  void buildRows(UiScreen& screen);
  // Page buttons down the right edge of the Title and Author lists; they narrow the body.
  void buildPageTabs(UiScreen& screen);
  int16_t compactRowHeight(UiScreen& screen) const;
  // The unfiltered Recent tab shows four covers a page instead of rows.
  bool coverGridShown() const { return activeTabIndex == 0 && query.empty() && !degraded; }
  void buildCoverGrid(UiScreen& screen);
  static void formatInitialHeading(uint32_t initial, std::string& out);
  void formatAuthorHeading(const std::string& author, std::string& out) const;
  void drawPositionReadout() const;
  void drawHoldHelp() const;
  const char* headerTitle() const override;

  // Ring 0 is the strip; the selected BOOK is ring - 1, with the strip keeping
  // row 0 as the working selection exactly as the pre-ring code did.
  int selectedEntry() const;
  bool tabsFocused() const { return ringPos() == 0; }

  // --- pinned recently-opened overlay ---------------------------------------
  // On the unfiltered Recent shelf the RecentBooksStore entries sit on top, in
  // read order; the modification-time list follows with those books skipped.
  // Entries below pinnedCount() are store rows; the rest go through rowFor().
  int pinnedCount() const;
  // Setting: the Recent tab lists opened books only.
  bool openedOnly() const;
  const RecentBook* storeBook(int entry) const;
  // Re-match the store against the index (chunked scan). Call whenever the
  // index or the store changes.
  void resolvePinned();
  // Direction-space translation of the matched rows. Call on sort toggles.
  void refreshOverlap();

  library::LibraryIndexFile index;
  int activeTabIndex = 1;  // opens on Title
  library::SortOrder sortOrder = library::SortOrder::TitleAsc;
  // One bit per tab; Recent starts descending (newest first).
  uint8_t descendingTabs = 1u << 0;
  // Set when the walk finished but the sort did not, so the screen can say the
  // order is discovery order rather than silently showing a wrong one.
  bool degraded = false;

  // Rows surviving the current query, as positions in the active sort order.
  // Empty query means no filtering and this owns no allocation, so the ordinary
  // shelf pays nothing proportional to the library for the feature.
  std::string query;
  // The active query, pre-quoted for the header: headerTitle() returns a
  // stable c_str the render task can hold across a build.
  std::string headerSearchTitle;
  std::unique_ptr<uint16_t[]> filtered;
  uint16_t filteredCount = 0;
  bool filterFailed = false;

  // One start row per group. Grouping is only offered for the sorted <=512-book
  // index, so this fallible allocation is at most 1 KiB and is reused after its
  // first successful allocation.
  std::unique_ptr<uint16_t[]> groupStarts;
  uint16_t groupCapacity = 0;
  uint16_t groupCount = 0;
  bool groupsCollapsed = false;

  // Labels need a card read at both ends of every button, so they are kept
  // until the list or its order changes. count 0 = no buttons.
  library::PageTabs pageTabs;
  std::string pageTabLabels[library::PageTabs::MAX];
  int sectionPage[library::PageTabs::MAX] = {};  // page last seen in each section
  bool sectionsShown = false;                     // buttons are on the current screen
  int pageTabBooks = -1;
  int pageTabRows = 0;
  library::SortOrder pageTabOrder = library::SortOrder::TitleAsc;
  freeink::ui::ListNav expandedNav;

  // Visible-window row storage, reused across renders (buildRows). Bounded by
  // the densest page, never by the library. Headings get their own storage:
  // the surname-first inversion must not overwrite the author slot, whose raw
  // value the next row's group comparison reads.
  std::vector<freeink::ui::ListItem> winItems;
  std::vector<std::string> winTitles;
  std::vector<std::string> winAuthors;

  // Covers on the current grid page.
  HomeCoverCache coverPainter;
  std::string gridCovers[library::COVER_GRID_PAGE];
  std::string gridPaths[library::COVER_GRID_PAGE];

  // A page shows at once, with title covers standing in for covers not made yet.
  // Those are then made one per render pass, so input waits for one at most;
  // the page redraws when it is complete, and the next page is prepared.
  int gridThumbHeight = 0;
  bool gridPending[library::COVER_GRID_PAGE] = {};
  std::vector<std::string> gridAhead;    // next page's books
  std::atomic<bool> coverWork{false};    // covers left to make
  std::atomic<bool> coverStep{false};    // the next render pass is for one of them...
  std::atomic<bool> drawWanted{false};   // ...unless something also asked for a draw
  uint32_t drawnVisit = 0;
  void makeNextCover();

  // Finished covers as drawn, so a page seen before needs no card access.
  struct SavedCover {
    std::string path;
    size_t slot = 0;
    bool inverted = false;
    size_t bytes = 0;
    HalMemory::PsramBuffer pixels;
  };
  static constexpr size_t SAVED_COVERS = 40;  // ten pages
  std::array<SavedCover, SAVED_COVERS> savedCovers;
  size_t nextSavedCover = 0;
  const SavedCover* savedCover(size_t slot) const;
  void paintGridCover(freeink::ui::Rect rect, size_t slot);
  // Thumbnail file for a book, made when missing; empty when it has no cover.
  std::string coverFileFor(const std::string& path, int height, const std::function<bool()>& beforeSlowWork);

  // "Surprise me": one random book over the whole screen. Empty path = not shown.
  std::string surprisePath;
  std::string surpriseTitle;
  std::string surpriseAuthor;
  uint32_t surpriseWait = 0;  // which waiting line comes next
  void surprise();
  void buildSurprise(UiScreen& screen);
  bool handleSurpriseInput();
  int gridTop = 0;

  // Pinned overlay state: per store entry its RecentAsc row (0xFFFF when the
  // book is not in the index), and the current-direction rows to skip, sorted
  // ascending, so unpinned entries map to sort rows with a <=10-step walk.
  uint16_t pinnedAscRows[RecentBooksStore::MAX_RECENT_BOOKS] = {};
  uint16_t overlapRows[RecentBooksStore::MAX_RECENT_BOOKS] = {};
  uint8_t pinnedTotal = 0;
  uint8_t overlapCount = 0;

  bool lockNextConfirmRelease = false;
  bool lockNextBackRelease = false;

  // Row options modal (Recent long-press menu); owned here so it outlives the
  // touch event that opened it.
  OptionPopup optionPopup;
};
