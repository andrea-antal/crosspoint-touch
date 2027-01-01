#include "LibraryListActivity.h"

#include <BoardConfig.h>
#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#include <esp_random.h>

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/media/cover-grid.h"
#include "components/icons/headerIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/search32.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"
#include "util/GridCover.h"

namespace fui = freeink::ui;

namespace {
constexpr int SIDE_PADDING = 12;

// Stands in for a missing cover: the title as big as fits, the author below,
// and the same spine HomeCoverCache draws on real covers.
void paintTitleCover(const GfxRenderer& renderer, const fui::Rect rect, const std::string& title,
                     const std::string& author) {
  constexpr int FONTS[] = {NOTOSANS_18_FONT_ID, NOTOSANS_16_FONT_ID, NOTOSANS_14_FONT_ID, NOTOSANS_12_FONT_ID,
                           UI_10_FONT_ID};
  constexpr int SPINE = 5;
  constexpr int PADDING = 12;
  constexpr auto BOLD = EpdFontFamily::BOLD;

  renderer.fillRect(rect.x, rect.y, rect.width, rect.height, false);
  renderer.drawRect(rect.x, rect.y, rect.width, rect.height);
  renderer.fillRect(rect.x, rect.y, 3, rect.height);
  renderer.fillRectDither(rect.x + 3, rect.y, 2, rect.height, Color::LightGray);

  const int left = rect.x + SPINE + PADDING;
  const int width = rect.width - SPINE - PADDING * 2;
  const auto drawCentered = [&](const int font, const int y, const std::string& text, const EpdFontFamily::Style style) {
    renderer.drawText(font, left + (width - renderer.getTextWidth(font, text.c_str(), style)) / 2, y, text.c_str(), true,
                      style);
  };

  int bottom = rect.y + rect.height - PADDING;
  if (!author.empty()) {
    bottom -= renderer.getLineHeight(SMALL_FONT_ID);
    drawCentered(SMALL_FONT_ID, bottom, renderer.truncatedText(SMALL_FONT_ID, author.c_str(), width),
                 EpdFontFamily::REGULAR);
    bottom -= PADDING;
  }
  const int top = rect.y + PADDING;
  const int height = bottom - top;
  const int font = FONTS[library::coverTitleSize(
      title, static_cast<int>(std::size(FONTS)), width, height,
      [&](const int size, const std::string& text) { return renderer.getTextWidth(FONTS[size], text.c_str(), BOLD); },
      [&](const int size) { return renderer.getLineHeight(FONTS[size]); })];
  const int lineHeight = renderer.getLineHeight(font);
  const auto lines = renderer.wrappedText(font, title.c_str(), width, height / lineHeight, BOLD);
  int y = top + (height - static_cast<int>(lines.size()) * lineHeight) / 2;
  for (const auto& line : lines) {
    drawCentered(font, y, line, BOLD);
    y += lineHeight;
  }
}

// Side clearance for the footer text in the panel's bottom corners.
int bottomCornerClearance() {
  const auto& board = BoardConfig::ACTIVE;
  return board.bottomCornerRadius != 0 ? board.bottomCornerRadius : board.cornerRadius;
}

constexpr unsigned long LONG_PRESS_MS = 1000;

constexpr int RECENT_TAB = 0;
constexpr int TITLE_TAB = 1;
constexpr int AUTHOR_TAB = 2;
constexpr int TAB_SLOTS = AUTHOR_TAB + 1;

constexpr bool isDescending(const library::SortOrder order) {
  return order == library::SortOrder::RecentDesc || order == library::SortOrder::TitleDesc ||
         order == library::SortOrder::AuthorDesc;
}

constexpr bool isRecentSort(const library::SortOrder order) {
  return order == library::SortOrder::RecentAsc || order == library::SortOrder::RecentDesc;
}

constexpr bool isAuthorSort(const library::SortOrder order) {
  return order == library::SortOrder::AuthorAsc || order == library::SortOrder::AuthorDesc;
}

constexpr library::SortOrder orderForTab(const int tab, const uint8_t descendingTabs) {
  const bool descending = (descendingTabs & (1u << tab)) != 0;
  if (tab == TITLE_TAB) return descending ? library::SortOrder::TitleDesc : library::SortOrder::TitleAsc;
  if (tab == AUTHOR_TAB) return descending ? library::SortOrder::AuthorDesc : library::SortOrder::AuthorAsc;
  return descending ? library::SortOrder::RecentDesc : library::SortOrder::RecentAsc;
}

const char* tabLabelFor(const int tab) {
  if (tab == TITLE_TAB) return tr(STR_LIBRARY_TAB_TITLE);
  if (tab == AUTHOR_TAB) return tr(STR_LIBRARY_TAB_AUTHOR);
  return tr(STR_LIBRARY_TAB_RECENT);
}

}  // namespace

LibraryListActivity::LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiTabListActivity("Library", renderer, mappedInput, true), coverPainter(renderer) {
  // Three short tab labels: a full-slot pill would stretch across a third of
  // the screen, so cap it at the label plus padding (slots stay put).
  tabPillMaxPad = 16;
}

void LibraryListActivity::onEnter() {
  // One lock across the base lifecycle AND the data phase: the base onEnter
  // schedules a paint, and the render task must not read the index or the
  // filter before they are in place. The rebuild also needs the lock: the
  // render task's SD-loaded fonts read glyph data at draw time, and the walk
  // needs the card to itself.
  RenderLock lock(*this);
  UiTabListActivity::onEnter();
  surpriseWait = esp_random();
  app.on(ACTION_SEARCH, &LibraryListActivity::searchActionTrampoline, this);
  app.on(ACTION_BACK, &LibraryListActivity::backActionTrampoline, this);
  app.on(ACTION_PAGE, &LibraryListActivity::pageActionTrampoline, this);
  app.on(
      ACTION_SURPRISE,
      [](const fui::ActionEvent&, void* user) { static_cast<LibraryListActivity*>(user)->surprise(); }, this);
  app.on(
      ACTION_SURPRISE_OPEN,
      [](const fui::ActionEvent&, void* user) {
        auto* self = static_cast<LibraryListActivity*>(user);
        self->openBookByPath(std::string(self->surprisePath));
      },
      this);

  // Recent is backed by the resident store. Prune before opening the index so
  // its persistence write never overlaps the long-lived index reader.
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();

  // Rebuild when the index is missing, invalid, or was built with the other
  // metadata or title-order mode. Otherwise entering the screen stays instant.
  const bool readMetadata = SETTINGS.libraryUseMetadata != 0;
  const bool skipArticles = SETTINGS.librarySkipArticles != 0;
  const bool rebuildNeeded = library::isLibraryIndexDirty() || !openIndex() ||
                             index.header().metadataEnabled != readMetadata || index.skipsArticles() != skipArticles;
  if (rebuildNeeded) {
    index.close();
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    rebuildIndex();
    if (!openIndex()) LOG_ERR("LIB", "cannot open library index");
  }
  degraded = index.isOpen() && index.ranksDegraded();
  if (index.isOpen() && index.dedupDegraded()) {
    LOG_ERR("LIB", "index was built without duplicate detection");
  }
  if (degraded) {  // no title order to show, and no tabs to leave it by
    activeTabIndex = RECENT_TAB;
    sortOrder = orderForTab(RECENT_TAB, descendingTabs);
  }
  resolvePinned();

  // Entered while Confirm was still held (typical when launched from the home
  // menu): ignore its release, or we would open whatever sits at row 0.
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

bool LibraryListActivity::openIndex() {
  if (!index.open(library::libraryIndexPath())) return false;
  index.loadIntoMemory();
  return true;
}

void LibraryListActivity::onExit() {
  index.close();
  Activity::onExit();
}

bool LibraryListActivity::rebuildIndex() {
  for (auto& saved : savedCovers) saved.pixels.reset();  // a book may have changed behind its path
  library::BuildStats stats;
  const bool ok = library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0,
                                             SETTINGS.librarySkipArticles != 0);
  if (!ok) {
    LOG_ERR("LIB", "index build failed");
    return false;
  }
  LOG_INF("LIB", "reconciled: %u unchanged, %u added, %u renamed, %u removed, %u enriched (%u dup, %u unreadable)",
          static_cast<unsigned>(stats.unchanged), static_cast<unsigned>(stats.added),
          static_cast<unsigned>(stats.renamed), static_cast<unsigned>(stats.removed),
          static_cast<unsigned>(stats.enriched), static_cast<unsigned>(stats.duplicatesDropped),
          static_cast<unsigned>(stats.unreadableSkipped));
  if (stats.dedupDegraded) LOG_ERR("LIB", "rebuild completed without duplicate detection");
  return true;
}

void LibraryListActivity::swallowHeldReleases() {
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
}

int LibraryListActivity::selectedEntry() const {
  const int entry = ringPos() - 1;
  return entry < 0 ? 0 : entry;
}

// The pinned overlay applies only to the shelf that reads as "what am I up
// to": the unfiltered Recent sort, newest first. A search result is a flat
// list the reader narrowed down on purpose, and the ascending toggle asks for
// oldest-first, which pinned fresh reads would contradict.
int LibraryListActivity::pinnedCount() const {
  if (openedOnly()) return pinnedTotal;
  if (activeTabIndex != RECENT_TAB || !query.empty() || !isDescending(sortOrder)) return 0;
  return pinnedTotal;
}

// With the setting on, the unfiltered Recent tab is the store alone, in either
// direction. Search still covers the whole index.
bool LibraryListActivity::openedOnly() const {
  return SETTINGS.libraryRecentOpenedOnly != 0 && activeTabIndex == RECENT_TAB && query.empty();
}

// Store book behind a pinned entry; the ascending toggle reads the store backwards.
const RecentBook* LibraryListActivity::storeBook(const int entry) const {
  const auto& books = RECENT_BOOKS.getBooks();
  const int count = std::min(static_cast<int>(books.size()), static_cast<int>(pinnedTotal));
  if (entry < 0 || entry >= count) return nullptr;
  return &books[static_cast<size_t>(isDescending(sortOrder) ? entry : count - 1 - entry)];
}

void LibraryListActivity::resolvePinned() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinnedTotal = static_cast<uint8_t>(std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS));
  for (int i = 0; i < pinnedTotal; i++) pinnedAscRows[i] = 0xFFFF;
  if (pinnedTotal > 0 && index.isOpen()) {
    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];
    for (int i = 0; i < pinnedTotal; i++) {
      const std::string& path = books[static_cast<size_t>(i)].path;
      identities[i].pathHash = library::clixPathHash(path.data(), path.size());
      // Size is only a lookup prefilter; 0 (stat failed, e.g. the index handle
      // is the card's one open reader) falls back to hash-only matching.
      identities[i].fileSize = 0;
      HalFile file;
      if (Storage.openFileForRead("LIB", path.c_str(), file)) {
        identities[i].fileSize = static_cast<uint32_t>(file.fileSize());
      }
    }
    if (!index.recentRowsFor(identities, pinnedTotal, pinnedAscRows)) {
      // Without the match the overlay would duplicate every pinned book that is
      // also in the index; better to drop the pins than to show doubles.
      LOG_ERR("LIB", "recent-book lookup failed; overlay disabled");
      pinnedTotal = 0;
    }
  }
  refreshOverlap();
}

void LibraryListActivity::refreshOverlap() {
  overlapCount = 0;
  const int total = static_cast<int>(index.bookCount());
  for (int i = 0; i < pinnedTotal; i++) {
    if (pinnedAscRows[i] == 0xFFFF || pinnedAscRows[i] >= total) continue;
    const uint16_t row =
        isDescending(sortOrder) ? static_cast<uint16_t>(total - 1 - pinnedAscRows[i]) : pinnedAscRows[i];
    overlapRows[overlapCount++] = row;
  }
  std::sort(overlapRows, overlapRows + overlapCount);
}

bool LibraryListActivity::pathFor(const int entry, std::string& path) {
  if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return false;
    path = book->path;
    return true;
  }
  if (!index.isOpen()) return false;
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path)) {
    LOG_ERR("LIB", "cannot resolve path for row %d", entry);
    return false;
  }
  return true;
}

void LibraryListActivity::openSelectedBook() {
  std::string path;
  if (pathFor(selectedEntry(), path)) openBookByPath(path);
}

// Shared by row activation and the options menu: the reader screen this opens
// has its own surfaces; a lingering tap flash would gray an unrelated element
// there. The index handle is released first — on hardware only one reader can
// hold a file open at a time, and the reader is about to open files of its own.
void LibraryListActivity::openBookByPath(const std::string& path) {
  app.clearTapFlash();
  index.close();
  onSelectBook(path);
}

void LibraryListActivity::activateIndex(const int index) {
  if (groupsCollapsed) {
    expandGroup(index);
  } else {
    openSelectedBook();
  }
}

// Button-only devices: a hold prompts delete wherever grouping does not own the
// gesture, such as an active search. Unfiltered Title/Author lists collapse to
// groups, because there are no page buttons to hold instead.
bool LibraryListActivity::deleteEligible() const { return !groupsCollapsed && (!query.empty() || !groupable()); }

// On touch devices, and on the Recent shelf everywhere, holding a book opens its
// options menu. The page buttons own collapse-to-groups there.
void LibraryListActivity::onRowLongPress(const int index) {
  if (isRecentSort(sortOrder) || (mappedInput.hasTouch() && !groupsCollapsed)) {
    showBookOptions(index);
  } else if (deleteEligible()) {
    promptDeleteBook(index);
  } else if (!groupsCollapsed && groupable()) {
    collapseGroups(index);
  } else {
    activateIndex(index);
  }
}

// Book long-press menu (button hold and touch long-press). On the Recent shelf
// the first rows may come from RecentBooksStore; all others are index rows.
// Only store rows can be removed from recents.
void LibraryListActivity::showBookOptions(const int entry) {
  if (entry < 0 || entry >= listCount()) return;

  std::string path;
  std::string title;
  const bool isStoreRow = entry < pinnedCount();
  if (isStoreRow) {
    const RecentBook* book = storeBook(entry);
    if (!book) return;
    path = book->path;
    title = book->title;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    library::ClixRecord record{};
    std::string author;
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path) ||
        !rowTextFor(entry, title, author)) {
      LOG_ERR("LIB", "cannot resolve options row %d", entry);
      return;
    }
  }

  const char* STORE_OPTIONS[] = {tr(STR_OPEN), tr(STR_REMOVE_FROM_RECENTS), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD)};
  const char* INDEX_OPTIONS[] = {tr(STR_OPEN), tr(STR_DELETE), tr(STR_LIBRARY_REBUILD)};
  app.clearTapFlash();
  optionPopup.show(tr(STR_LIBRARY), title.c_str(), isStoreRow ? STORE_OPTIONS : INDEX_OPTIONS, isStoreRow ? 4 : 3, 0,
                   [this, path, title, isStoreRow](const int choice) {
                     swallowHeldReleases();
                     switch (choice) {
                       case 0:
                         openBookByPath(path);
                         break;
                       case 1:
                         if (isStoreRow) {
                           promptRemoveRecentBook(path, title);
                         } else {
                           promptDeleteBookByPath(path, title);
                         }
                         break;
                       case 2:
                         if (isStoreRow)
                           promptDeleteBookByPath(path, title);
                         else
                           promptRebuildIndex();
                         break;
                       case 3:
                         if (isStoreRow) promptRebuildIndex();
                         break;
                       default:
                         break;
                     }
                   });
  requestUpdate();
}

#if FREEINK_CAP_TOUCH
void LibraryListActivity::swipeDelete(const int entry) {
  activeNav().selected = entry + 1;
  if (isRecentSort(sortOrder) && entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (book) promptDeleteBookByPath(book->path, book->title);
  } else {
    promptDeleteBook(entry);
  }
}
#endif

// Manual index refresh, same card discipline as the onEnter rebuild: the walk
// wants the card to itself, and the render task must not read the index (or
// the filter) around it.
void LibraryListActivity::promptRebuildIndex() {
  RenderLock lock(*this);
  GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
  index.close();
  rebuildIndex();
  if (!openIndex()) LOG_ERR("LIB", "cannot open library index");
  resetAfterRebuild();
  requestUpdate(true);
}

void LibraryListActivity::resetAfterRebuild() {
  // Sort positions, group starts, and pinned rows all point into the old order.
  applyFilter();
  resolvePinned();
  auto& nav = activeNav();
  const int count = listCount();
  if (count == 0) {
    nav.selected = 0;
  } else if (nav.selected > count) {
    nav.selected = count;
  }
  nav.followOnBuild = true;
}

void LibraryListActivity::promptRemoveRecentBook(const std::string& path, const std::string& title) {
  const bool reopenIndex = index.isOpen();
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: recent removal confirmation");
    if (reopenIndex && !openIndex()) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path, reopenIndex](const ActivityResult& result) {
    swallowHeldReleases();
    if (reopenIndex && !openIndex()) LOG_ERR("LIB", "cannot reopen library index");
    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {
      resolvePinned();
      closeRouting();
      auto& nav = activeNav();
      const int count = listCount();
      if (count == 0) {
        nav.selected = 0;
      } else if (nav.selected > count) {
        nav.selected = count;
      }
      nav.followOnBuild = true;
    }
  });
}

void LibraryListActivity::promptDeleteBook(const int entry) {
  if (!index.isOpen() || entry < 0 || entry >= bookRowCount()) return;
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  if (ordinal == 0xFFFF) return;

  std::string path;
  library::ClixRecord record{};
  if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
    LOG_ERR("LIB", "cannot resolve path for row %d", entry);
    return;
  }
  std::string title;
  std::string author;
  rowTextFor(entry, title, author);
  promptDeleteBookByPath(path, title);
}

void LibraryListActivity::promptDeleteBookByPath(const std::string& path, const std::string& title) {
  // The dialog and the delete both want the card; reopen when we resume.
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: delete confirmation");
    if (!openIndex()) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path](const ActivityResult& result) {
    swallowHeldReleases();
    {
      // Same lock rationale as onEnter: the walk wants the card to itself, and
      // the render task must not read the index (or the filter) around the
      // rebuild.
      RenderLock lock(*this);
      if (!result.isCancelled) {
        LOG_DBG("LIB", "deleting %s", path.c_str());
        if (!removeBookFile(path)) LOG_ERR("LIB", "cannot delete %s", path.c_str());
        RECENT_BOOKS.removeByPath(path);  // saves on removal
        GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
        rebuildIndex();
      }
      if (!openIndex()) LOG_ERR("LIB", "cannot reopen library index");
      if (!result.isCancelled) {
        resetAfterRebuild();
      }
    }
    if (!result.isCancelled) {
      closeRouting();
      requestUpdate(true);
    }
  });
}

void LibraryListActivity::openSearch() {
  app.clearTapFlash();
  // No key filtering here on purpose. Greying out the letters that lead nowhere
  // was built, tested on device and removed: a letter you can see but cannot
  // reach reads as a broken keyboard, and the eye keeps returning to it.
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,
                                                           InputType::Text);
  if (!keyboard) {
    LOG_ERR("LIB", "OOM: search keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    query = std::get<KeyboardResult>(result.data).text;
    applyFilter();
    auto& nav = activeNav();
    if (!query.empty() && filteredCount == 0 && !degraded) {
      // Up from the tab bar reopens Search even with no results.
      nav.selected = 0;
    } else {
      // A non-empty result belongs to the list: land on
      // its first surviving row, not on the strip.
      nav.selected = 1;
    }
    nav.top = 0;
    requestUpdate();
  });
}

void LibraryListActivity::stepTab(const int direction) {
  const int next = (activeTab() + (direction > 0 ? 1 : TAB_SLOTS - 1)) % TAB_SLOTS;
  selectTab(next, false);
}

void LibraryListActivity::onTabAction(const int index) {
  app.clearTapFlash();
  selectTab(index, true);
}

void LibraryListActivity::selectTab(const int index, const bool toggleIfActive) {
#if FREEINK_CAP_TOUCH
  closeSwipeDelete();
#endif
  if (index < 0 || index >= TAB_SLOTS) return;
  if (toggleIfActive && index == activeTab()) descendingTabs ^= static_cast<uint8_t>(1u << index);
  sortOrder = orderForTab(index, descendingTabs);
  // The filter and the overlap rows hold positions in the old order, so they
  // must be rebuilt.
  applyFilter();
  activeTabIndex = index;
  refreshOverlap();
  // Tab changes happen only while the bar owns focus. A tab's remembered row
  // must not pull focus back into the list after the switch.
  auto& nav = activeNav();
  nav.selected = 0;
  nav.top = 0;
  requestUpdate();
}

void LibraryListActivity::toggleSortDirection() { selectTab(activeTab(), true); }

int LibraryListActivity::tabCount() const { return TAB_SLOTS; }

int LibraryListActivity::activeTab() const { return activeTabIndex; }

const char* LibraryListActivity::tabLabel(const int index) const { return tabLabelFor(index); }

fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {
  if (index != activeTab()) return fui::TabIndicator::None;
  return isDescending(sortOrder) ? fui::TabIndicator::Down : fui::TabIndicator::Up;
}

int LibraryListActivity::bookRowCount() const {
  if (!query.empty()) return static_cast<int>(filteredCount);
  if (openedOnly()) return pinnedTotal;
  // Pinned books already in the index are skipped below the pins, not doubled;
  // pinned books the index missed still show, so the difference stays split.
  const int pinned = pinnedCount();
  return static_cast<int>(index.bookCount()) + (pinned > 0 ? pinned - overlapCount : 0);
}

int LibraryListActivity::listCount() const { return groupsCollapsed ? static_cast<int>(groupCount) : bookRowCount(); }

// Entry position on screen to row position in the sort order. Identity while
// unfiltered and unpinned, so the shelf costs nothing when nothing is typed.
// With pins active, entries below pinnedCount() belong to the store and must
// not reach this; the rest walk past the pinned books' own sort rows.
int LibraryListActivity::rowFor(const int entry) const {
  if (!query.empty()) {
    if (entry < 0 || entry >= static_cast<int>(filteredCount) || !filtered) return 0;
    return filtered[entry];
  }
  const int pinned = pinnedCount();
  if (pinned == 0) return entry;
  int row = entry - pinned;
  for (int i = 0; i < overlapCount; i++) {
    if (overlapRows[i] <= row) row++;
  }
  return row;
}

bool LibraryListActivity::groupable() const { return !degraded && !isRecentSort(sortOrder) && bookRowCount() > 0; }

uint32_t LibraryListActivity::titleInitialFor(const int entry) {
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) return 0;
  std::string_view key(record.fold, record.foldLen);
  std::string title;
  if (index.skipsArticles()) {
    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);
    key = library::titleSortKey(title, key);
  }
  return library::foldedGroupInitial(key);
}

uint32_t LibraryListActivity::pageInitialFor(const int entry) {
  if (!isAuthorSort(sortOrder)) return titleInitialFor(entry);
  std::string title;
  std::string author;
  rowTextFor(entry, title, author);
  return library::authorGroupInitial(author);
}

bool LibraryListActivity::buildGroupStarts() {
  const int count = bookRowCount();
  if (count <= 0) return false;
  if (groupCapacity < count) {
    auto starts = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(count));
    if (!starts) {
      LOG_ERR("LIB", "cannot allocate %u-byte group map", static_cast<unsigned>(count * sizeof(uint16_t)));
      return false;
    }
    groupStarts = std::move(starts);
    groupCapacity = static_cast<uint16_t>(count);
  }

  groupCount = 0;
  uint32_t previousInitial = 0;
  std::string previousAuthor;
  std::string title;
  std::string author;
  previousAuthor.reserve(128);
  title.reserve(128);
  author.reserve(128);
  for (int entry = 0; entry < count; entry++) {
    bool startsGroup = entry == 0;
    if (isAuthorSort(sortOrder)) {
      rowTextFor(entry, title, author);
      startsGroup = startsGroup || author != previousAuthor;
      previousAuthor = author;
    } else {
      const uint32_t initial = titleInitialFor(entry);
      startsGroup = startsGroup || initial != previousInitial;
      previousInitial = initial;
    }
    if (startsGroup) groupStarts[groupCount++] = static_cast<uint16_t>(entry);
  }
  LOG_DBG("LIB", "group map: %u groups, %u bytes", static_cast<unsigned>(groupCount),
          static_cast<unsigned>(groupCapacity * sizeof(uint16_t)));
  return groupCount > 0;
}

int LibraryListActivity::groupForBook(const int bookEntry) const {
  int group = 0;
  while (group + 1 < groupCount && groupStarts[group + 1] <= bookEntry) group++;
  return group;
}

bool LibraryListActivity::collapseGroups(const int bookEntry) {
  if (!groupable() || !buildGroupStarts()) return false;
  expandedNav = activeNav();
  groupsCollapsed = true;
  auto& nav = activeNav();
  nav.reset(groupForBook(bookEntry) + 1);
  requestUpdate();
  return true;
}

void LibraryListActivity::expandGroup(const int groupEntry) {
  if (!groupsCollapsed || groupEntry < 0 || groupEntry >= groupCount) return;
  const int bookEntry = groupStarts[groupEntry];
  groupsCollapsed = false;
  activeNav() = expandedNav;
  auto& nav = activeNav();
  nav.selected = bookEntry + 1;
  nav.top = bookEntry;
  nav.followOnBuild = true;
  requestUpdate();
}

void LibraryListActivity::restoreExpandedList() {
  if (!groupsCollapsed) return;
  groupsCollapsed = false;
  activeNav() = expandedNav;
  requestUpdate();
}

// One pass over the sort order, keeping what matches. No index, no cache: at the
// 4096-book format cap this is 4096 comparisons of at most 96 bytes. The result
// array is allocated once with the exact upper bound and fails back to an
// explicit message rather than letting vector growth abort the firmware.
void LibraryListActivity::applyFilter() {
  groupsCollapsed = false;
  groupCount = 0;
  pageTabBooks = -1;
  filtered.reset();
  filteredCount = 0;
  filterFailed = false;
  // The header shows the active query in place of the screen title, so the
  // reader can see what narrowed the list without reopening the keyboard.
  headerSearchTitle = query.empty() ? std::string() : "“" + query + "”";
  if (query.empty()) return;

  const std::string needle = library::fold(query);
  const int total = static_cast<int>(index.bookCount());
  if (total <= 0) return;

  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));
  if (!matches) {
    LOG_ERR("LIB", "cannot allocate %u-byte search result buffer", static_cast<unsigned>(total * sizeof(uint16_t)));
    filterFailed = true;
    return;
  }

  uint16_t matchCount = 0;
  std::string author;
  for (int row = 0; row < total; row++) {
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));
    library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) continue;
    if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {
      matches[matchCount++] = static_cast<uint16_t>(row);
      continue;
    }
    // The stored fold covers the title only, so the author has to be read and
    // folded here. That is the search most worth having: the reader who knows
    // the author usually also knows where the book is, while "emily" finding
    // Alice Hunter is the case the shelf exists to answer.
    author.clear();
    if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle)) {
      matches[matchCount++] = static_cast<uint16_t>(row);
    }
  }
  filtered = std::move(matches);
  filteredCount = matchCount;
}

// Staged back-out, shared by the Back button and the header's back arrow:
// clear the search, expand collapsed groups, return focus to the tabs, then
// leave for home.
void LibraryListActivity::handleBackAction() {
  auto& nav = activeNav();
  if (!surprisePath.empty()) {
    RenderLock lock(*this);
    app.clearTapFlash();
    surprisePath.clear();
    requestUpdate();
  } else if (!query.empty()) {
    query.clear();
    applyFilter();
    nav.selected = 0;
    nav.top = 0;
    requestUpdate();
  } else if (groupsCollapsed) {
    restoreExpandedList();
  } else if (!tabsFocused() && !degraded) {
    // Keep the current list and viewport while returning focus to the tabs.
    nav.selected = 0;
    requestUpdate();
  } else {
    onGoHome();
  }
}

void LibraryListActivity::searchActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->openSearch();
}

void LibraryListActivity::backActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->handleBackAction();
}

// Title and author for one entry, read straight from the index. Only ever
// called for rows about to be drawn, so at most a screenful of strings exists
// at once.
bool LibraryListActivity::rowTextFor(const int entry, std::string& title, std::string& author, std::string* fileName) {
  title.clear();
  author.clear();
  if (fileName) fileName->clear();
  if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return false;
    title = book->title;
    author = book->author;
    if (fileName) *fileName = book->path;
    return true;
  }
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal != 0xFFFF && index.readRecord(ordinal, record)) {
    // The build already decided both fields — from the book's own metadata when
    // it has any, and with one spelling chosen per author across the library.
    // Re-parsing the name here would throw that away, and only works while the
    // name still looks like "Title - Author".
    if (!index.readAuthor(record, author)) author.clear();
    // The stored title when the book gave one, the filename otherwise.
    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);
    if (fileName) index.readName(record, *fileName);
  }
  if (title.empty()) title = tr(STR_LIBRARY_UNKNOWN_TITLE);
  return true;
}

bool LibraryListActivity::handleCustomInput() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;

  if (lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    lockNextConfirmRelease = false;
    return true;
  }
  if (lockNextBackRelease && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    lockNextBackRelease = false;
    return true;
  }

  // Not through requestUpdate(): this pass must not draw.
  if (coverWork && !coverStep && surprisePath.empty() && coverGridShown()) {
    coverStep = true;
    activityManager.requestUpdate(true);
  }
  return handleSurpriseInput();
}

bool LibraryListActivity::handleButtons() {
  const int count = listCount();

  // Every hold action fires at the threshold, mid-hold, including the ones
  // that open a dialog (remove-recent, delete). The release that follows is
  // armed as suppressed by wasLongPressed() and consumed globally by
  // ActivityManager::loop() before any activity runs, so it cannot land in
  // the freshly opened confirmation and select its default.
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
    if (tabsFocused()) {
      if (!degraded) toggleSortDirection();
    } else if (count > 0) {
      onRowLongPress(selectedEntry());
    }
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBackAction();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (tabsFocused()) {
      stepTab(1);
      return true;
    }
    if (count > 0) activateIndex(selectedEntry());
    return true;
  }

  return false;
}

void LibraryListActivity::navigateButtons() {
  const int count = listCount();
  // Touch picks the book, so in the Title list the buttons turn pages, like a swipe.
  const bool turnsPages = activeTabIndex == TITLE_TAB && !groupsCollapsed && mappedInput.hasTouch();
  if (mappedInput.wasPressed(MappedInputManager::Button::NavNext) ||
      mappedInput.wasPressed(MappedInputManager::Button::NavPrevious)) {
    navigationStartedOnTabs = tabsFocused() && !turnsPages;
  }
  // A hold that began on another tab keeps stepping tabs through Title.
  if (turnsPages && !navigationStartedOnTabs) {
    const auto turnPage = [this, count](const int direction) {
      const int pageRows = activeNav().inputPageRows();
      if (count <= pageRows) return;
#if FREEINK_CAP_TOUCH
      closeSwipeDelete();
#endif
      activeNav().requestScroll(direction * pageRows);
      requestUpdate();
    };
    buttonNavigator.onNext([&turnPage] { turnPage(1); });
    buttonNavigator.onPrevious([&turnPage] { turnPage(-1); });
    return;
  }
  buttonNavigator.onNextPress([this, count] {
    if (count > 0) moveRingTo(ringPos() == count ? 1 : ringPos() + 1);
  });
  buttonNavigator.onPreviousPress([this, count] {
    if ((!navigationStartedOnTabs || degraded) && count > 0) {
      moveRingTo(ringPos() <= 1 ? count : ringPos() - 1);
    }
  });
  // Search is an activation: defer it so holding Previous can still step tabs.
  buttonNavigator.onPreviousRelease([this] {
    if (navigationStartedOnTabs && tabsFocused() && !degraded) openSearch();
  });
  // A held button steps tabs while the strip has focus (the base behaviour
  // Settings keeps) and page-jumps once the selection is down in the rows,
  // where fast travel through a long shelf is what a hold means.
  buttonNavigator.onNextContinuous([this, count] {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(1);
    } else if (count > 0) {
      moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    }
  });
  buttonNavigator.onPreviousContinuous([this, count] {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(-1);
    } else if (count > 0) {
      moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    }
  });
}

// One line per book. 44 px is the smallest row a finger hits reliably.
int16_t LibraryListActivity::compactRowHeight(UiScreen& screen) const {
  const int lineHeight = screen.target().lineHeight(screen.theme().bodyText.font);
  return static_cast<int16_t>(std::max(44, lineHeight + 8));
}

void LibraryListActivity::buildPageTabs(UiScreen& screen) {
  if (activeTabIndex == RECENT_TAB || !query.empty() || degraded || groupsCollapsed || !mappedInput.hasTouch()) return;
  const fui::Rect body = screen.body();
  const int books = bookRowCount();
  const int16_t rowHeight = compactRowHeight(screen);
  const int rowsPerScreen = body.height / rowHeight;

  if (pageTabBooks != books || pageTabOrder != sortOrder || pageTabRows != rowsPerScreen) {
    pageTabs = library::planPageTabs(books, rowsPerScreen, [this](const int row) { return pageInitialFor(row); });
    for (int i = 0; i < pageTabs.count; i++) {
      pageTabLabels[i] = library::pageTabLabel(pageInitialFor(pageTabs.firstRow(i)),
                                               pageInitialFor(pageTabs.firstRow(i + 1) - 1));
      sectionPage[i] = pageTabs.firstRow(i);
    }
    pageTabBooks = books;
    pageTabOrder = sortOrder;
    pageTabRows = rowsPerScreen;
  }
  if (pageTabs.count == 0) return;
  sectionsShown = true;

  // The nav counts rows; turn whatever moved it into whole pages of a section. The
  // spare screen in the count keeps it from pulling a short last page back up.
  auto& nav = activeNav();
  if (nav.selected > books) nav.selected = books;
  const bool follow = nav.followOnBuild.load();
  const int before = std::clamp(nav.top, 0, books - 1);
  nav.top = before;
  fui::ListProps scroll;
  nav.syncToProps(body, rowHeight, 0, books + rowsPerScreen, scroll, 1);
  const int moved = nav.top - before;
  if (follow) {
    nav.top = pageTabs.pageStart(std::max(0, selectedEntry()));
  } else {
    const int pages = moved == 0 ? 0 : moved / rowsPerScreen + (moved % rowsPerScreen > 0) - (moved % rowsPerScreen < 0);
    nav.top = pageTabs.turnPage(pageTabs.pageStart(before), pages);
  }
  const int current = pageTabs.tabForRow(nav.top);
  sectionPage[current] = nav.top;

  constexpr int16_t WIDTH = 72;
  constexpr int16_t GAP = 4;
  const int height = body.height / pageTabs.count;
  for (int i = 0; i < pageTabs.count; i++) {
    fui::ButtonProps button;
    button.label = pageTabLabels[i].c_str();
    button.action = ACTION_PAGE;
    button.value = static_cast<int16_t>(i);
    button.inputMask = fui::InputTouch | fui::InputLongPress;
    button.text = screen.theme().bodyText;
    button.text.align = fui::TextAlign::Center;
    button.styles = fui::outlinedButtonStyles(screen.theme().listRowRadius);
    button.styles.selected.background = fui::Paint::solid(fui::Color::Black);
    button.styles.selected.foreground = fui::Paint::solid(fui::Color::White);
    button.state = i == current ? fui::StateSelected : fui::StateNormal;
    button.hitPadding = fui::Insets{GAP / 2, 0, GAP / 2, GAP};
    fui::button(screen.frame(),
                fui::Rect{static_cast<int16_t>(body.right() - WIDTH), static_cast<int16_t>(body.y + i * height), WIDTH,
                          static_cast<int16_t>(height - GAP)},
                button);
  }
  screen.insetContent(fui::Insets{0, WIDTH + GAP, 0, 0});
}

void LibraryListActivity::pageActionTrampoline(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<LibraryListActivity*>(user);
  if (event.value < 0 || event.value >= self->pageTabs.count) return;
  self->app.clearTapFlash();
  if (event.longPress) {
#if FREEINK_CAP_TOUCH
    self->closeSwipeDelete();
#endif
    self->collapseGroups(self->pageTabs.firstRow(event.value));
    return;
  }
  // Back to the page last seen there; a second tap goes to the section's top.
  auto& nav = self->activeNav();
  const bool again = self->pageTabs.tabForRow(nav.top) == event.value;
  const int row = again ? self->pageTabs.firstRow(event.value) : self->sectionPage[event.value];
  nav.selected = row + 1;
  nav.top = row;
  nav.followOnBuild = false;
  self->requestUpdate();
}

const LibraryListActivity::SavedCover* LibraryListActivity::savedCover(const size_t slot) const {
  for (const auto& saved : savedCovers) {
    if (saved.pixels && saved.slot == slot && saved.inverted == display.isInverted() && saved.path == gridPaths[slot])
      return &saved;
  }
  return nullptr;
}

std::string LibraryListActivity::coverFileFor(const std::string& path, const int height,
                                              const std::function<bool()>& beforeSlowWork) {
  if (path.empty()) return {};
  RecentBook book;
  book.path = path;
  loadGridCover(book, height, beforeSlowWork);
  if (book.coverBmpPath.empty()) return {};
  auto file = UITheme::getCoverThumbPath(book.coverBmpPath, height);
  // An empty file marks a book already known to have no cover.
  HalFile thumb;
  return Storage.openFileForRead("LIB", file, thumb) && thumb.fileSize() > 0 ? file : std::string();
}

void LibraryListActivity::surprise() {
  RenderLock lock(*this);  // the render task reads the index and these strings
  app.clearTapFlash();
  const std::string previous = std::move(surprisePath);
  surprisePath.clear();
  library::ClixRecord record{};
  // A few tries to avoid the same book twice and old news issues; a tiny library may still repeat.
  for (int tries = 0; tries < 10; tries++) {
    if (index.bookCount() == 0) break;
    std::string path;
    if (!index.readRecord(static_cast<uint16_t>(esp_random() % index.bookCount()), record) ||
        !index.readPath(record, path)) {
      continue;
    }
    surprisePath = std::move(path);
    if (surprisePath != previous && surprisePath.rfind("/News/", 0) != 0) break;
  }
  if (!surprisePath.empty()) {
    if (!index.readTitle(record, surpriseTitle) || surpriseTitle.empty()) index.readName(record, surpriseTitle);
    if (!index.readAuthor(record, surpriseAuthor)) surpriseAuthor.clear();
  }
  requestUpdate();
}

void LibraryListActivity::buildSurprise(UiScreen& screen) {
  const auto& theme = screen.theme();
  constexpr int16_t MARGIN = 24;
  constexpr int16_t BUTTON_HEIGHT = 64;
  const fui::Rect body = screen.body();
  auto title = theme.titleText;
  title.align = fui::TextAlign::Center;
  title.maxLines = 2;
  auto author = theme.smallText;
  author.align = fui::TextAlign::Center;

  const auto width = static_cast<int16_t>(body.width - MARGIN * 2);
  const auto left = static_cast<int16_t>(body.x + MARGIN);
  const auto buttonY = static_cast<int16_t>(body.bottom() - BUTTON_HEIGHT);
  const auto authorHeight = screen.target().lineHeight(author.font);
  const auto authorY = static_cast<int16_t>(buttonY - MARGIN - authorHeight);
  const auto titleHeight = static_cast<int16_t>(screen.target().lineHeight(title.font) * 2);
  const auto titleY = static_cast<int16_t>(authorY - titleHeight - 4);
  const auto coverY = static_cast<int16_t>(body.y + MARGIN);
  const int coverHeight = std::min<int>(titleY - 12 - coverY, width * 3 / 2);
  const int coverWidth = coverHeight * 2 / 3;
  const fui::Rect cover{static_cast<int16_t>(body.x + (body.width - coverWidth) / 2), coverY,
                        static_cast<int16_t>(coverWidth), static_cast<int16_t>(coverHeight)};

  // Not on the cover itself: there it reads as the title of a book without cover art.
  // Shown every time, even when the cover is ready: the line is part of the surprise.
  constexpr StrId LINES[] = {StrId::STR_LIBRARY_SURPRISE_WAIT_1, StrId::STR_LIBRARY_SURPRISE_WAIT_2,
                             StrId::STR_LIBRARY_SURPRISE_WAIT_3, StrId::STR_LIBRARY_SURPRISE_WAIT_4,
                             StrId::STR_LIBRARY_SURPRISE_WAIT_5, StrId::STR_LIBRARY_SURPRISE_WAIT_6,
                             StrId::STR_LIBRARY_SURPRISE_WAIT_7, StrId::STR_LIBRARY_SURPRISE_WAIT_8,
                             StrId::STR_LIBRARY_SURPRISE_WAIT_9};
  GUI.drawPopup(renderer, I18N.get(LINES[surpriseWait++ % std::size(LINES)]));
  const bool reopen = !index.inMemory();
  if (reopen) index.close();
  const auto file = coverFileFor(surprisePath, coverHeight + 8, [] { return true; });
  renderer.fillRect(body.x, body.y, body.width, body.height, false);  // take the popup away
  if (reopen && !openIndex()) LOG_ERR("LIB", "cannot reopen library index");
  if (file.empty()) {
    paintTitleCover(renderer, cover, surpriseTitle, surpriseAuthor);
  } else {
    coverPainter.paint(cover, 0, file);
  }
  screen.target().text(fui::Rect{left, titleY, width, titleHeight}, surpriseTitle.c_str(), title);
  screen.target().text(fui::Rect{left, authorY, width, authorHeight}, surpriseAuthor.c_str(), author);

  const auto buttonWidth = static_cast<int16_t>((width - theme.spaceMd) / 2);
  const auto drawButton = [&](const int column, const char* label, const fui::ActionId action) {
    fui::ButtonProps button;
    button.label = label;
    button.action = action;
    button.inputMask = fui::InputTouch;
    button.text = theme.bodyText;
    button.text.align = fui::TextAlign::Center;
    button.styles = fui::outlinedButtonStyles(theme.listRowRadius);
    fui::button(screen.frame(),
                fui::Rect{static_cast<int16_t>(left + column * (buttonWidth + theme.spaceMd)), buttonY, buttonWidth,
                          BUTTON_HEIGHT},
                button);
  };
  drawButton(0, tr(STR_OPEN), ACTION_SURPRISE_OPEN);
  drawButton(1, tr(STR_LIBRARY_SURPRISE_AGAIN), ACTION_SURPRISE);
}

// Back leaves, Confirm opens, page keys and swipes bring another book.
bool LibraryListActivity::handleSurpriseInput() {
  if (surprisePath.empty()) return false;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBackAction();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    openBookByPath(surprisePath);
  } else if (UiAppHost::routeTouch(mappedInput, true)) {
    // a button on the screen; its action has already run
  } else if (mappedInput.wasSwipe() != MappedInputManager::SwipeDir::None ||
             mappedInput.wasPressed(MappedInputManager::Button::NavNext) ||
             mappedInput.wasPressed(MappedInputManager::Button::NavPrevious)) {
    surprise();
  }
  return true;
}

void LibraryListActivity::paintGridCover(const fui::Rect rect, const size_t slot) {
  if (const auto* saved = savedCover(slot)) {
    if (renderer.copyBufferToRegion(rect.x, rect.y, rect.width, rect.height, saved->pixels.get(), saved->bytes)) return;
  }
  renderer.fillRect(rect.x, rect.y, rect.width, rect.height, false);  // no popup or old page in the saved copy
  if (gridCovers[slot].empty()) {
    paintTitleCover(renderer, rect, winTitles[slot], winAuthors[slot]);
  } else {
    coverPainter.paint(rect, slot, gridCovers[slot]);
  }
  if (gridPending[slot]) return;  // the real cover is still to come

  // Oldest first out. About 7 KB each, and only where PSRAM has room.
  auto& saved = savedCovers[nextSavedCover];
  saved.bytes = renderer.getRegionByteSize(rect.x, rect.y, rect.width, rect.height);
  saved.pixels = HalMemory::allocatePsram(saved.bytes);
  if (!saved.pixels ||
      !renderer.copyRegionToBuffer(rect.x, rect.y, rect.width, rect.height, saved.pixels.get(), saved.bytes)) {
    saved.pixels.reset();
    return;
  }
  saved.path = gridPaths[slot];
  saved.slot = slot;
  saved.inverted = display.isInverted();
  nextSavedCover = (nextSavedCover + 1) % SAVED_COVERS;
}

void LibraryListActivity::buildCoverGrid(UiScreen& screen) {
  const auto& theme = screen.theme();
  const int count = bookRowCount();
  const int slots = library::coverGridSlots(count);
  screen.insetContent(fui::Insets{0, theme.spaceSm, 0, theme.spaceSm});
  const fui::Rect body = screen.body();

  fui::CoverGridProps grid;
  grid.columns = library::COVER_GRID_COLUMNS;
  grid.titleText = theme.smallText;
  grid.titleText.maxLines = 1;
  grid.labelGap = 6;
  grid.gap = theme.spaceSm;
  if (!fui::fitCoverGrid(body, library::COVER_GRID_PAGE, screen.target().lineHeight(grid.titleText.font), body.height,
                         grid)) {
    return;
  }

  // The nav scrolls by book; a page is always four, whatever the last list on this tab measured.
  auto& nav = activeNav();
  nav.drawnRows = library::COVER_GRID_PAGE;
  nav.drawnCount = slots;
  fui::ListProps scroll;
  nav.syncToProps(body, static_cast<int16_t>(body.height / library::COVER_GRID_PAGE), 0, slots, scroll, 1);
  const int top = library::coverGridTop(nav.top, selectedEntry());

  const int shown = std::min(library::COVER_GRID_PAGE, count - top);
  if (winTitles.size() < library::COVER_GRID_PAGE) winTitles.resize(library::COVER_GRID_PAGE);
  if (winAuthors.size() < library::COVER_GRID_PAGE) winAuthors.resize(library::COVER_GRID_PAGE);
  for (int i = 0; i < shown; i++) {
    rowTextFor(top + i, winTitles[static_cast<size_t>(i)], winAuthors[static_cast<size_t>(i)]);
    gridPaths[i].clear();
    pathFor(top + i, gridPaths[i]);
  }

  // A few px of bleed, as on the home grid: the art is nudged right of its slot.
  gridThumbHeight = grid.coverSize.height + 8;
  const bool reopen = !index.inMemory();
  if (reopen) index.close();  // making a cover opens files of its own
  for (int i = 0; i < library::COVER_GRID_PAGE; i++) {
    gridPending[i] = false;
    gridCovers[i].clear();
    if (i >= shown || savedCover(i)) continue;
    gridCovers[i] = coverFileFor(gridPaths[i], gridThumbHeight, [&] {
      gridPending[i] = true;
      return false;
    });
  }
  if (reopen && !openIndex()) LOG_ERR("LIB", "cannot reopen library index");
  gridAhead.clear();
  for (int entry = std::min(top + 2 * library::COVER_GRID_PAGE, count) - 1; entry >= top + shown; entry--) {
    std::string path;
    if (pathFor(entry, path)) gridAhead.push_back(std::move(path));  // taken from the back, so nearest last
  }
  coverWork = true;

  grid.count = static_cast<uint16_t>(count);
  grid.topIndex = static_cast<uint16_t>(top);
  grid.selectedIndex = static_cast<int16_t>(ringPos() - 1);
  grid.action = ACTION_ROW;
  grid.inputMask = fui::InputTouch | fui::InputLongPress;
  grid.selectionIndicator = fui::CoverGridSelectionIndicator::CoverFrame;
  grid.selectedCoverFrameGap = 6;
  grid.selectedCoverFrameWidth = 4;
  grid.cellInset = fui::Insets{8, 0, 0, 0};
  grid.cellStyles = theme.listRow;
  grid.itemProviderUserData = this;
  grid.itemProvider = [](const uint16_t entry, void* user) {
    const auto& self = *static_cast<LibraryListActivity*>(user);
    const auto slot = static_cast<size_t>(entry - self.gridTop);
    return fui::coverGridItem(self.winTitles[slot].c_str(), entry);
  };
  grid.coverPainterUserData = this;
  grid.coverPainter = [](fui::DrawTarget&, const fui::Rect rect, const fui::CoverGridItem&, const uint16_t entry,
                         void* user) {
    auto& self = *static_cast<LibraryListActivity*>(user);
    const auto slot = static_cast<size_t>(entry - self.gridTop);
    self.paintGridCover(rect, slot);
    return true;
  };
  gridTop = top;
  fui::coverGrid(screen.frame(), body, grid);
  nav.onListRendered(static_cast<uint16_t>(top), library::COVER_GRID_PAGE, true);
}

void LibraryListActivity::buildRows(UiScreen& screen) {
  auto& nav = activeNav();
  const int count = listCount();
  const bool authorGrouped = isAuthorSort(sortOrder);
  const bool compact = !groupsCollapsed;

  fui::ListProps props;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = 1;
  props.valueText = screen.theme().smallText;
  props.rowGap = compact ? 0 : std::max<int16_t>(screen.theme().listRowGap, 6);
  if (compact) props.rowHeight = compactRowHeight(screen);
  props.headerUnderline = false;
  if (sectionsShown) {  // buildPageTabs() already placed the viewport
    props.topIndex = static_cast<uint16_t>(nav.top);
    props.selectedIndex = static_cast<int16_t>(ringPos() - 1);
    props.nav = &nav;
  } else {
    syncTabListViewport(screen, props);
  }
  if (activeTabIndex != RECENT_TAB) props.scrollIndicator = false;  // the page buttons show the position
  if (compact) props.partialTrailingRow = false;  // whole rows only, so pages match their buttons

  // Keep one extra entry in the reusable window for a clipped trailing row.
  const size_t cap = static_cast<size_t>(nav.visibleRows > 0 ? nav.visibleRows : 1) + 1;
  if (winTitles.size() < cap) winTitles.resize(cap);
  if (winAuthors.size() < cap) winAuthors.resize(cap);
  winItems.clear();
  if (winItems.capacity() < cap) winItems.reserve(cap);

  int rows = 0;
  // Row insets plus the gap between title and author.
  const int rowWidth = screen.body().width - 2 * (screen.theme().listInset + screen.theme().listSidePadding) - 12;
  // Capture this after syncTabListViewport(), which may clamp nav.top.
  const int windowStart = static_cast<int>(props.topIndex);
  const int windowEnd = sectionsShown ? pageTabs.pageEnd(windowStart) : count;
  for (int entry = windowStart; entry < windowEnd && rows < static_cast<int>(cap); entry++) {
    std::string& title = winTitles[static_cast<size_t>(rows)];
    std::string& author = winAuthors[static_cast<size_t>(rows)];
    fui::ListItem item;
    if (groupsCollapsed) {
      const int bookEntry = groupStarts[entry];
      if (authorGrouped) {
        rowTextFor(bookEntry, title, author);
        formatAuthorHeading(author, title);
      } else {
        formatInitialHeading(titleInitialFor(bookEntry), title);
      }
    } else {
      if (!rowTextFor(entry, title, author)) continue;
      // The sorted field leads and gets the line; the other takes what is left.
      if (authorGrouped) {
        std::string heading;
        formatAuthorHeading(author, heading);
        author = std::move(title);
        title = renderer.truncatedText(UI_12_FONT_ID, heading.c_str(), rowWidth / 2);
      } else if (activeTabIndex != RECENT_TAB && query.empty() && index.skipsArticles()) {
        title = library::shelfTitle(title);
      }
      const int labelWidth =
          screen.target().measureText(props.labelText.font, title.c_str(), props.labelText).width;
      const int valueWidth = rowWidth - labelWidth;
      if (!author.empty() && valueWidth >= 90) {
        author = renderer.truncatedText(UI_10_FONT_ID, author.c_str(), valueWidth);
        item.value = author.c_str();
      }
    }

    item.label = title.c_str();
    item.actionValue = static_cast<int16_t>(entry);
    winItems.push_back(item);
    rows++;
  }

  props.items = winItems.data();
  props.itemsWindowFirst = static_cast<uint16_t>(windowStart);
  props.itemsWindowCount = static_cast<uint16_t>(winItems.size());
#if FREEINK_CAP_TOUCH
  configureSwipeDelete(screen, props);
#endif
  screen.list(props);
  // A swipe is always one page, however few books the section's last page has.
  if (sectionsShown) nav.onListRendered(static_cast<uint16_t>(windowStart), pageTabs.rowsPerScreen, true);
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 2
  const int next = nav.drawnRows;
  const auto body = screen.body();
  LOG_DBG("LIB", "page tab=%d top=%d full=%d loaded=%d body=%d..%d next=%d title=%s", activeTabIndex, windowStart,
          nav.drawnRows, rows, body.y, body.bottom(),
          next < rows ? winItems[static_cast<size_t>(next)].actionValue : -1,
          next < rows ? winItems[static_cast<size_t>(next)].label : "<none>");
  LOG_DBG("LIB", "page first=%d title=%s", rows > 0 ? winItems[0].actionValue : -1,
          rows > 0 ? winItems[0].label : "<none>");
#endif
}

void LibraryListActivity::formatInitialHeading(uint32_t initial, std::string& out) {
  out.clear();
  if (initial == 0) {
    out.push_back('#');
    return;
  }
  if (initial >= 'a' && initial <= 'z') initial -= 'a' - 'A';
  utf8AppendCodepoint(initial, out);
}

void LibraryListActivity::formatAuthorHeading(const std::string& author, std::string& out) const {
  out = author.empty() ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : author;
  if (author.empty()) return;
  const size_t lastSpace = out.find_last_of(' ');
  if (lastSpace != std::string::npos && lastSpace + 1 < out.size()) {
    out = out.substr(lastSpace + 1) + ", " + out.substr(0, lastSpace);
  }
}

void LibraryListActivity::buildHeader(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();
  fui::HeaderProps header;
  header.title = headerTitle();
  header.titleText = theme.titleText;
  header.titleText.align = theme.headerTitleAlign;
  header.sidePadding = theme.headerSidePadding;
  header.minTouchSize = theme.minTouchSize;
  header.styles = theme.popup;
  if (header.styles.normal.border.kind == fui::PaintKind::None && theme.headerUnderline > 0) {
    header.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    header.styles.normal.borderWidth = theme.headerUnderline;
  }
  header.trailingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  header.borderEdges = fui::EdgeBottom;
  // Same battery/clock band as every GUI.drawHeader screen; the header
  // heights are unified across themes, so the buttons derive from the band.
  GUI.applyHeaderStatus(renderer, header);
  if (mappedInput.hasTouch()) {
    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    header.leadingAction = ACTION_BACK;
  }
  if (!degraded && surprisePath.empty()) {
    // Keep both touch actions together on the right. Rebuild is in the row
    // options menu and in Settings.
    header.trailingIcon = fui::bitmapFromIcon(icon_search_32);
    header.trailingAction = ACTION_SEARCH;
    if (mappedInput.hasTouch()) {
      header.trailingAdjacentIcon = fui::bitmapFromIcon(icon_dices_32);
      header.trailingAdjacentAction = ACTION_SURPRISE;
    }
    // Vertical placement comes from applyHeaderStatus: buttons center on the
    // unified band.
  }
  const auto frameRect = screen.frame().screen();
  // Header and tabs share a screen-relative boundary, independent of bezel insets.
  const fui::Rect band = BaseTheme::headerBand(renderer,
                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),
                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},
                                               header);
  fui::header(screen.frame(), band, header);
}

void LibraryListActivity::buildScreen(UiScreen& screen) {
  sectionsShown = false;  // buildPageTabs() turns it on
  const auto& metrics = UITheme::getInstance().getMetrics();
  // The position readout owns the line above the hints; rows must not overlap
  // it.
  constexpr int READOUT_GAP = 1;  // the list's fold sits just above the readout's line box
  const int16_t readoutReserved = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + READOUT_GAP);
  const Rect area = UITheme::getContentArea(renderer);
  const auto bottomInset = static_cast<int16_t>(renderer.getScreenHeight() - area.y - area.height);
  buildHeader(screen);
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                  static_cast<int16_t>(bottomInset + metrics.buttonHintsHeight + readoutReserved), 0});

  if (!surprisePath.empty()) {
    buildSurprise(screen);
    return;
  }
  if (!degraded) buildTabBar(screen);
  if (bookRowCount() == 0) {
    const char* message = tr(STR_LIBRARY_NO_RESULTS);
    if (filterFailed) {
      message = tr(STR_LIBRARY_SEARCH_UNAVAILABLE);
    } else if (openedOnly() && index.bookCount() > 0) {
      message = tr(STR_LIBRARY_NO_OPENED);
    } else if (query.empty()) {
      message = tr(STR_LIBRARY_EMPTY);
    }
    screen.centeredText(message);
    return;
  }
  if (coverGridShown()) {
    buildCoverGrid(screen);
    return;
  }
  buildPageTabs(screen);
  buildRows(screen);
}

// "12/69 books" at the bottom right: which book is selected, out of how many.
// With section buttons it is the page within the section instead: "T-Y  2/3".
//
// NOT a page count. How many rows fit varies with the view (author headings
// consume band height), so a page total grows and shrinks as you scroll. The
// book position is stable by construction, and it answers the question the
// reader actually has: how far in am I, and how much is left.
void LibraryListActivity::drawPositionReadout() const {
  const int count = listCount();
  if (count <= 0) return;

  char buf[32];
  const char* positionFormat = groupsCollapsed ? tr(STR_LIBRARY_GROUP_POSITION) : tr(STR_LIBRARY_POSITION);
  if (sectionsShown) {
    const int top = pageTabs.pageStart(tabNavs[static_cast<size_t>(activeTabIndex)].top);
    const int tab = pageTabs.tabForRow(top);
    const int rows = pageTabs.rowsPerScreen;
    const int pages = (pageTabs.firstRow(tab + 1) - pageTabs.firstRow(tab) + rows - 1) / rows;
    snprintf(buf, sizeof(buf), "%s  %d/%d", pageTabLabels[tab].c_str(), (top - pageTabs.firstRow(tab)) / rows + 1,
             pages);
  } else {
    snprintf(buf, sizeof(buf), positionFormat, selectedEntry() + 1, count);
  }
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getTextWidth(SMALL_FONT_ID, buf);
  // Bottom-right of the viewable area, clear of the bezel and rounded corner.
  const Rect area = UITheme::getContentArea(renderer);
  const int right = std::max(renderer.getScreenWidth() - area.x - area.width, bottomCornerClearance());
  const int x = renderer.getScreenWidth() - right - width - SIDE_PADDING;
  const int y = area.y + area.height - metrics.buttonHintsHeight - renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, x, y, buf, true);
}

const char* LibraryListActivity::headerTitle() const {
  if (!surprisePath.empty()) return tr(STR_LIBRARY_SURPRISE);
  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();
  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);
}

void LibraryListActivity::drawHoldHelp() const {
  if (mappedInput.hasTouch() || groupsCollapsed) return;
  const char* help = nullptr;
  if (tabsFocused() && !degraded)
    help = tr(STR_LIBRARY_HOLD_SORT);
  else if (!tabsFocused() && isRecentSort(sortOrder) && listCount() > 0)
    help = tr(STR_LIBRARY_HOLD_OPTIONS);  // recent rows: hold opens the row menu
  else if (!tabsFocused() && deleteEligible() && listCount() > 0)
    help = tr(STR_HOLD_OPEN_TO_DELETE);
  else if (!tabsFocused() && groupable())
    help = tr(STR_LIBRARY_HOLD_GROUPS);
  if (!help) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const Rect area = UITheme::getContentArea(renderer);
  const int left = std::max(area.x, bottomCornerClearance());
  const int y = area.y + area.height - metrics.buttonHintsHeight - lineHeight;
  GUI.drawHelpText(renderer,
                   Rect{left + SIDE_PADDING, y, renderer.getScreenWidth() / 2 - left - SIDE_PADDING, lineHeight}, help);
}

// OptionPopup is a self-contained modal: it owns the whole frame (hints
// included) whenever it is up, mirroring the FileBrowser pattern.
void LibraryListActivity::requestUpdate(const bool immediate) {
  drawWanted = true;
  UiTabListActivity::requestUpdate(immediate);
}

void LibraryListActivity::makeNextCover() {
  std::string path;
  const auto pending = std::find(std::begin(gridPending), std::end(gridPending), true);
  const bool onPage = pending != std::end(gridPending);
  if (onPage) {
    *pending = false;
    path = gridPaths[pending - std::begin(gridPending)];
  } else if (!gridAhead.empty()) {
    path = std::move(gridAhead.back());
    gridAhead.pop_back();
  }
  const bool pageDone = onPage && std::find(pending, std::end(gridPending), true) == std::end(gridPending);
  if (!path.empty()) {
    const bool reopen = !index.inMemory();
    if (reopen) index.close();
    coverFileFor(path, gridThumbHeight, [] { return true; });
    if (reopen && !openIndex()) LOG_ERR("LIB", "cannot reopen library index");
  }
  coverWork = !pageDone && (onPage || !gridAhead.empty());  // the redraw queues the next page again
  if (pageDone) requestUpdate();
}

void LibraryListActivity::render(RenderLock&& lock) {
  const bool step = coverStep;
  // A screen that covered this one asks the manager for the redraw, not us.
  if (!drawWanted.exchange(false) && step && activityManager.visit() == drawnVisit) {
    makeNextCover();
    coverStep = false;  // only now, or loop() queues the next cover ahead of waiting input
    return;
  }
  if (step) coverStep = false;
  drawnVisit = activityManager.visit();
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}

void LibraryListActivity::drawFooter() {
  if (!surprisePath.empty()) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_OPEN), "", tr(STR_LIBRARY_SURPRISE_AGAIN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }
  drawPositionReadout();
  drawHoldHelp();

  const bool backGoesHome = tabsFocused() && !groupsCollapsed && query.empty();
  const char* backLabel = backGoesHome ? tr(STR_HOME) : tr(STR_BACK);
  const char* confirmLabel = groupsCollapsed ? tr(STR_SELECT) : tr(STR_OPEN);
  const bool canSearch = tabsFocused() && !degraded;
  const auto labels = mappedInput.mapLabels(backLabel, tabsFocused() ? tr(STR_TOGGLE) : confirmLabel,
                                            canSearch ? tr(STR_SEARCH) : tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
