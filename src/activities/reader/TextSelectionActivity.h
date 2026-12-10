#pragma once

#include <Epub/Page.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "HighlightEntry.h"
#include "PageHighlights.h"
#include "TextSelectionEdge.h"
#include "activities/Activity.h"

// Started by a long-press on the reader page while the finger is still down.
// Sliding the finger extends a gray selection word by word; holding at the
// bottom edge (or top margin) flips across preloaded pages in the same chapter
// without lifting the finger. Lifting saves the selection as a highlight (or
// removes the highlight it lies inside). Lifting without sliding looks the
// pressed word up in the dictionary instead.
//
// On entry the reader's current page stays in the framebuffer, a copy of it is
// restored before each selection repaint, and the selection wash only adds
// pixels on top. Flipping to another page renders that page cleanly and refreshes
// the copy so dragging stays fast.
class TextSelectionActivity final : public Activity {
 public:
  TextSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        std::vector<std::unique_ptr<Page>> pages, int marginLeft, int marginTop, int touchX, int touchY,
                        std::string bookPath, std::string bookTitle, std::string bookAuthor, uint16_t spineIndex,
                        float bookProgress, std::vector<HighlightEntry>& highlights)
      : Activity("TextSelection", renderer, mappedInput),
        pages(std::move(pages)),
        marginLeft(marginLeft),
        marginTop(marginTop),
        touchX(touchX),
        touchY(touchY),
        bookPath(std::move(bookPath)),
        bookTitle(std::move(bookTitle)),
        bookAuthor(std::move(bookAuthor)),
        spineIndex(spineIndex),
        bookProgress(bookProgress),
        highlights(highlights) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct PageSlice {
    int wordStart = 0;
    int wordEnd = 0;
    int firstSelectable = -1;
    int lastSelectable = -1;
    bool measured = false;
  };

  void ensurePageMeasured(int pageIndex);
  int findSelectablePage(int fromPage, int dir) const;
  TextSelectionEdgeTracker::PageBounds currentPageBounds() const;
  void flipToPage(int targetPage, TextSelectionEdgeTracker::FlipAction action, int x, int y);
  void renderCleanPage(int pageIndex);
  int wordNear(int x, int y) const;
  void commit();
  void lookUpAnchor();
  void saveHighlight();

  std::vector<std::unique_ptr<Page>> pages;
  const int marginLeft;
  const int marginTop;
  const int touchX;
  const int touchY;
  const std::string bookPath;
  const std::string bookTitle;
  const std::string bookAuthor;
  const uint16_t spineIndex;
  const float bookProgress;
  std::vector<HighlightEntry>& highlights;

  int fontId = 0;
  int lineHeight = 0;
  std::vector<PageHighlights::Word> words;
  std::vector<uint8_t> wordPage;
  std::vector<PageSlice> pageSlices;
  int currentPageIndex = 0;
  int anchor = -1;
  int focus = -1;  // word under the finger now
  bool moved = false;
  bool done = false;
  bool pageDirty = false;
  bool showNoDictionary = false;
  unsigned long noDictionaryTime = 0;
  TextSelectionEdgeTracker edgeTracker;

  // The visible page as it was before the active selection wash; each repaint starts from it.
  std::unique_ptr<uint8_t[]> cleanFrame;
  size_t cleanFrameSize = 0;
};
