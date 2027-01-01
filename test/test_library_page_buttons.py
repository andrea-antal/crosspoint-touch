"""Exercise production Library button navigation: the Title list turns whole pages on touch devices.

Run: python3 test/test_library_page_buttons.py (requires a C++20 compiler).
"""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "src/activities/library/LibraryListActivity.cpp").read_text()
start = source.index("void LibraryListActivity::navigateButtons()")
navigation = source[start:source.index("\n}\n", start) + 3]

harness = r"""
#include <cassert>
#include <functional>
#define FREEINK_CAP_TOUCH 1

constexpr int RECENT_TAB = 0;
constexpr int TITLE_TAB = 1;
constexpr int AUTHOR_TAB = 2;

struct MappedInputManager {
  enum class Button { NavNext, NavPrevious };
  bool touch = true;
  bool hasTouch() const { return touch; }
  bool pressed = true;
  bool wasPressed(Button) const { return pressed; }
};

enum class Input { NextPress, NextHold, PreviousPress, PreviousHold, PreviousRelease };
struct ButtonNavigator {
  using Callback = std::function<void()>;
  Input input = Input::NextPress;
  void on(Input wanted, const Callback& callback) { if (input == wanted) callback(); }
  void onNextPress(const Callback& c) { on(Input::NextPress, c); }
  void onPreviousPress(const Callback& c) { on(Input::PreviousPress, c); }
  void onPreviousRelease(const Callback& c) { on(Input::PreviousRelease, c); }
  void onNextContinuous(const Callback& c) { on(Input::NextHold, c); }
  void onPreviousContinuous(const Callback& c) { on(Input::PreviousHold, c); }
  void onNext(const Callback& c) { onNextPress(c); onNextContinuous(c); }
  void onPrevious(const Callback& c) { onPreviousPress(c); onPreviousContinuous(c); }
  static int nextPageIndex(int, int, int) { return 0; }
  static int previousPageIndex(int, int, int) { return 0; }
};

struct Nav {
  int selected = 0;
  int scrolled = 0;
  int inputPageRows() const { return 14; }
  int pageRows() const { return 14; }
  void requestScroll(int rows) { scrolled += rows; }
};

struct LibraryListActivity {
  MappedInputManager mappedInput;
  ButtonNavigator buttonNavigator;
  Nav nav;
  int activeTabIndex = TITLE_TAB;
  bool groupsCollapsed = false;
  bool degraded = false;
  bool navigationStartedOnTabs = false;
  int count = 100;
  int updates = 0;
  int ringMoves = 0;
  int searches = 0;
  int tabSteps = 0;
  int listCount() const { return count; }
  Nav& activeNav() { return nav; }
  int ringPos() const { return nav.selected; }
  int selectedEntry() const { return nav.selected > 0 ? nav.selected - 1 : 0; }
  bool tabsFocused() const { return nav.selected == 0; }
  void moveRingTo(int ring) { nav.selected = ring; ++ringMoves; }
  void openSearch() { ++searches; }
  void stepTab(int) { ++tabSteps; }
  void closeSwipeDelete() {}
  void requestUpdate() { ++updates; }
  void navigateButtons();
};

""" + navigation + r"""
LibraryListActivity run(Input input, int selected, const std::function<void(LibraryListActivity&)>& setup = {}) {
  LibraryListActivity list;
  list.buttonNavigator.input = input;
  list.nav.selected = selected;
  list.mappedInput.pressed = input == Input::NextPress || input == Input::PreviousPress;
  if (setup) setup(list);
  list.navigateButtons();
  return list;
}

int main() {
  for (int selected : {0, 5}) {  // tabs focused, then a book selected
    for (Input input : {Input::NextPress, Input::NextHold, Input::PreviousPress, Input::PreviousHold}) {
      const int page = input == Input::NextPress || input == Input::NextHold ? 14 : -14;
      const auto list = run(input, selected);
      assert(list.nav.scrolled == page);
      assert(list.updates == 1);
      assert(list.nav.selected == selected);
      assert(list.ringMoves + list.searches + list.tabSteps == 0);

      // One page, full or empty: no scroll and no screen refresh.
      for (int count : {0, 1, 14}) {
        const auto single = run(input, selected, [&](auto& l) { l.count = count; });
        assert(single.nav.scrolled == 0 && single.nav.selected == selected);
        assert(single.updates + single.ringMoves + single.searches + single.tabSteps == 0);
      }
    }
  }
  assert(run(Input::PreviousRelease, 0).searches == 0);

  // A hold that began on another tab's strip keeps stepping tabs through Title.
  for (Input input : {Input::NextHold, Input::PreviousHold}) {
    const auto list = run(input, 0, [](auto& l) { l.navigationStartedOnTabs = true; });
    assert(list.tabSteps == 1 && list.nav.scrolled == 0);
  }
  // A new press in Title ends that.
  const auto fresh = run(Input::NextPress, 0, [](auto& l) { l.navigationStartedOnTabs = true; });
  assert(fresh.nav.scrolled == 14 && !fresh.navigationStartedOnTabs);

  // Everywhere else a press still moves one row.
  const std::function<void(LibraryListActivity&)> others[] = {
      [](auto& l) { l.activeTabIndex = RECENT_TAB; },
      [](auto& l) { l.activeTabIndex = AUTHOR_TAB; },
      [](auto& l) { l.groupsCollapsed = true; },
      [](auto& l) { l.mappedInput.touch = false; },
  };
  for (const auto& setup : others) {
    const auto list = run(Input::NextPress, 5, setup);
    assert(list.nav.selected == 6 && list.nav.scrolled == 0);
  }
}
"""

with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    (tmp / "library_buttons.cpp").write_text(harness)
    subprocess.run(
        ["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-unused-const-variable",
         str(tmp / "library_buttons.cpp"), "-o", str(tmp / "library_buttons")],
        check=True,
    )
    subprocess.run([str(tmp / "library_buttons")], check=True)

print("Passed: Title list page turns, single page, and unchanged lists")
