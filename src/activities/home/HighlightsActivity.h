#pragma once

#include <string>
#include <vector>

#include "HighlightEntry.h"
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "util/HighlightFile.h"
#include "util/ImportedHighlights.h"

// Home > Highlights. Book highlights display expanded in full; tapping one opens
// the book at that passage (and Back returns here). Long-pressing deletes it.
// Sent highlights display expanded and open as paged passages.
class HighlightsActivity final : public UiListActivity {
 public:
  struct InitialState {
    std::string bookPath;
    bool showingSent = false;
    size_t sentOffset = 0;
    int selected = 0;
    int scrollTop = 0;
  };

  HighlightsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("Highlights", renderer, mappedInput, /*wantsTouchLongPress=*/true) {}

  HighlightsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, InitialState initialState)
      : UiListActivity("Highlights", renderer, mappedInput, /*wantsTouchLongPress=*/true),
        initialState(std::move(initialState)) {}

  void onEnter() override;
  void render(RenderLock&&) override;
  std::optional<NavRoute> captureNavRoute() const override;

 private:
  int listCount() const override { return static_cast<int>(rowItems.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void onBackButton() override;
  const char* headerTitle() const override;

  void loadBooks(int initialSelected = 0, int initialTop = -1);
  void openBook(int bookIndex, int initialSelected = 0, int initialTop = -1);
  void openSent(size_t offset, int selection = 0, int initialTop = -1);
  int sentIndex(int row) const;
  void rebuildRows();
  void confirmDelete(int index);

  InitialState initialState;
  std::vector<HighlightFile::BookSummary> books;
  int openBookIndex = -1;  // -1: the book list is showing
  std::vector<HighlightEntry> highlights;
  std::vector<ImportedHighlights::Summary> sent;
  size_t sentOffset = 0;
  bool hasSent = false;
  bool showingSent = false;
  bool hasOlderSent = false;

  std::vector<std::string> labels;
  std::vector<std::string> subtitles;
  std::vector<freeink::ui::ListItem> rowItems;
  OptionPopup popup;
};
