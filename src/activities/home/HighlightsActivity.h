#pragma once

#include <string>
#include <vector>

#include "HighlightEntry.h"
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "util/HighlightFile.h"
#include "util/ImportedHighlights.h"

// Home > Highlights. Book highlights open at their position in the EPUB.
// Sent highlights open as paged passages.
class HighlightsActivity final : public UiListActivity {
 public:
  HighlightsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("Highlights", renderer, mappedInput, /*wantsTouchLongPress=*/true) {}

  void onEnter() override;
  void render(RenderLock&&) override;

 private:
  int listCount() const override { return static_cast<int>(rowItems.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void onBackButton() override;
  const char* headerTitle() const override;

  void loadBooks();
  void openBook(int bookIndex);
  void openSent(size_t offset, int selection = 0);
  int sentIndex(int row) const;
  void rebuildRows();
  void confirmDelete(int index);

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
