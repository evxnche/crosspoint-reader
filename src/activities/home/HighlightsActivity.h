#pragma once

#include <string>
#include <vector>

#include "HighlightEntry.h"
#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"
#include "util/HighlightFile.h"
#include "util/ImportedHighlights.h"

// Home bookmark icon / More > Highlights / More > Web clips.
// Top level has two tabs, and a Shuffle button beside them:
//   - Highlights: books you highlighted on the reader (tap a book for full cards;
//     tap a highlight to open the book there; Back returns to the exact scroll spot)
//   - Web clips: passages sent from the web with source metadata + link (tap to
//     read in full; long-press to delete)
class HighlightsActivity final : public UiTabListActivity {
 public:
  struct InitialState {
    std::string bookPath;
    bool showingWebClips = false;
    size_t clipsOffset = 0;
    int selected = 0;
    int scrollTop = 0;
  };

  HighlightsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiTabListActivity("Highlights", renderer, mappedInput, /*wantsTouchLongPress=*/true) {
    tabPillMaxPad = 16;
  }

  HighlightsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, InitialState initialState)
      : UiTabListActivity("Highlights", renderer, mappedInput, /*wantsTouchLongPress=*/true),
        initialState(std::move(initialState)) {
    tabPillMaxPad = 16;
  }

  void onEnter() override;
  void render(RenderLock&&) override;
  std::optional<NavRoute> captureNavRoute() const override;

 private:
  static constexpr int TAB_HIGHLIGHTS = 0;
  static constexpr int TAB_WEB_CLIPS = 1;
  static constexpr int TAB_SHUFFLE = 2;  // a button: opens its own screen
  static constexpr int TAB_COUNT = 3;

  int listCount() const override { return static_cast<int>(rowItems.size()); }
  int tabCount() const override { return TAB_COUNT; }
  int activeTab() const override { return activeTabIndex; }
  const char* tabLabel(int index) const override;
  freeink::ui::ListNav& activeNav() override;
  void onRowAction(const freeink::ui::ActionEvent& event) override;
  void navigateButtons() override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void onBackButton() override;
  const char* headerTitle() const override;

  void selectTab(int tab);
  void loadBooks(int initialSelected = 0, int initialTop = -1);
  void openBook(int bookIndex, int initialSelected = 0, int initialTop = -1);
  void loadClips(size_t offset, int initialSelected = 0, int initialTop = -1);
  int clipIndex(int row) const;
  void rebuildRows();
  void confirmDelete(int index);

  InitialState initialState;
  int activeTabIndex = TAB_HIGHLIGHTS;
  int openBookIndex = -1;  // -1: top-level tabbed view; >= 0: viewing books[openBookIndex]
  freeink::ui::ListNav bookNav;

  std::vector<HighlightFile::BookSummary> books;
  std::vector<HighlightEntry> highlights;
  std::vector<ImportedHighlights::Summary> clips;
  size_t clipsOffset = 0;
  bool hasOlderClips = false;

  std::vector<std::string> labels;
  std::vector<std::string> subtitles;
  std::vector<freeink::ui::ListItem> rowItems;
  OptionPopup popup;
};
