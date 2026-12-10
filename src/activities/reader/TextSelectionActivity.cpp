#include "TextSelectionActivity.h"

#include <Arduino.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <cstring>

#include "CrossPointSettings.h"
#include "DictionaryWordSelectActivity.h"
#include "ReaderUtils.h"
#include "activities/ActivityResult.h"
#include "components/UITheme.h"
#include "util/HighlightFile.h"

namespace {

uint32_t countCodepoints(const char* text) {
  uint32_t count = 0;
  for (const uint8_t* p = reinterpret_cast<const uint8_t*>(text); *p != 0; p++) {
    if ((*p & 0xC0) != 0x80) count++;
  }
  return count;
}

}  // namespace

void TextSelectionActivity::onEnter() {
  Activity::onEnter();
  if (pages.empty() || !pages[0]) {
    done = true;
    finish();
    return;
  }

  fontId = SETTINGS.getReaderFontId();
  lineHeight = renderer.getLineHeight(fontId);
  const int ascender = renderer.getFontAscenderSize(fontId);

  words.clear();
  wordPage.clear();
  pageSlices.clear();
  pageSlices.reserve(pages.size());

  std::vector<PageHighlights::Word> pageWords;
  for (size_t p = 0; p < pages.size(); p++) {
    PageSlice slice;
    slice.wordStart = static_cast<int>(words.size());
    if (pages[p]) {
      PageHighlights::collectWords(*pages[p], marginLeft, marginTop, ascender, pageWords);
      for (const auto& word : pageWords) {
        const int idx = static_cast<int>(words.size());
        if (word.selectable) {
          if (slice.firstSelectable < 0) slice.firstSelectable = idx;
          slice.lastSelectable = idx;
        }
        words.push_back(word);
        wordPage.push_back(static_cast<uint8_t>(p));
      }
    }
    slice.wordEnd = static_cast<int>(words.size());
    pageSlices.push_back(slice);
  }

  currentPageIndex = 0;
  ensurePageMeasured(0);

  anchor = wordNear(touchX, touchY);
  if (anchor < 0) {
    // Held on a margin or an image: nothing to select.
    done = true;
    finish();
    return;
  }
  focus = anchor;
  edgeTracker.reset(touchX, touchY);

  {
    RenderLock lock(*this);
    cleanFrameSize = renderer.getBufferSize();
    // A failed copy falls back to re-rendering the current page on repaint.
    cleanFrame = makeUniqueNoThrow<uint8_t[]>(cleanFrameSize);
    if (cleanFrame) {
      memcpy(cleanFrame.get(), renderer.getFrameBuffer(), cleanFrameSize);
    } else {
      LOG_ERR("TSEL", "OOM: page copy (%u bytes)", static_cast<uint32_t>(cleanFrameSize));
    }
  }
  requestUpdate();
}

void TextSelectionActivity::ensurePageMeasured(const int pageIndex) {
  if (pageIndex < 0 || pageIndex >= static_cast<int>(pageSlices.size())) return;
  auto& slice = pageSlices[pageIndex];
  if (slice.measured) return;
  if (slice.wordEnd > slice.wordStart) {
    std::vector<bool> marked(words.size(), false);
    for (int i = slice.wordStart; i < slice.wordEnd; i++) marked[i] = true;
    PageHighlights::measureWords(renderer, fontId, words, marked);
  }
  slice.measured = true;
}

int TextSelectionActivity::findSelectablePage(const int fromPage, const int dir) const {
  for (int p = fromPage + dir; p >= 0 && p < static_cast<int>(pageSlices.size()); p += dir) {
    if (pageSlices[p].firstSelectable >= 0) return p;
  }
  return -1;
}

TextSelectionEdgeTracker::PageBounds TextSelectionActivity::currentPageBounds() const {
  TextSelectionEdgeTracker::PageBounds bounds;
  bounds.screenHeight = renderer.getScreenHeight();
  bounds.canFlipNext = findSelectablePage(currentPageIndex, 1) >= 0;
  bounds.canFlipPrev = findSelectablePage(currentPageIndex, -1) >= 0;
  const auto& slice = pageSlices[currentPageIndex];
  if (slice.firstSelectable >= 0 && slice.lastSelectable >= 0) {
    bounds.firstWordY = words[slice.firstSelectable].y;
    bounds.lastWordY = words[slice.lastSelectable].y;
    bounds.lastWordBottom = bounds.lastWordY + lineHeight;
    bounds.onFirstWord = focus == slice.firstSelectable;
    bounds.onLastWord = focus == slice.lastSelectable;
  }
  return bounds;
}

void TextSelectionActivity::flipToPage(const int targetPage, const TextSelectionEdgeTracker::FlipAction action,
                                       const int x, const int y) {
  {
    RenderLock lock(*this);
    ensurePageMeasured(targetPage);
    currentPageIndex = targetPage;
    const auto& slice = pageSlices[targetPage];
    focus = action == TextSelectionEdgeTracker::FlipAction::NextPage ? slice.firstSelectable : slice.lastSelectable;
    moved = true;
    pageDirty = true;
  }
  edgeTracker.noteFlipped(action, x, y);
  requestUpdate();
}

void TextSelectionActivity::renderCleanPage(const int pageIndex) {
  if (pageIndex < 0 || pageIndex >= static_cast<int>(pages.size()) || !pages[pageIndex]) return;

  struct PxcSlotGuard {
    ~PxcSlotGuard() { ImageBlock::releaseRenderCache(); }
  } pxcSlotGuard;

  if (auto* fcm = renderer.getFontCacheManager()) {
    auto scope = fcm->createPrewarmScope();
    pages[pageIndex]->render(renderer, fontId, marginLeft, marginTop);
    scope.endScanAndPrewarm();
  }

  renderer.clearScreen();
  pages[pageIndex]->render(renderer, fontId, marginLeft, marginTop);
  PageHighlights::shadePage(renderer, *pages[pageIndex], fontId, marginLeft, marginTop, spineIndex, highlights);

  if (cleanFrame) {
    memcpy(cleanFrame.get(), renderer.getFrameBuffer(), cleanFrameSize);
  }
  pageDirty = false;
}

// Nearest selectable word on `currentPageIndex` to (x, y): the row whose line
// box is vertically closest, then the word on it horizontally closest. -1 when
// the point is more than a line away from all text (only matters for the
// initial press; a drag past the last line clamps to it).
int TextSelectionActivity::wordNear(const int x, const int y) const {
  const auto& slice = pageSlices[currentPageIndex];
  int bestRowDistance = INT_MAX;
  int bestRow = -1;
  for (int i = slice.wordStart; i < slice.wordEnd; i++) {
    const auto& word = words[i];
    if (!word.selectable) continue;
    const int distance = y < word.y ? word.y - y : (y >= word.y + lineHeight ? y - (word.y + lineHeight) + 1 : 0);
    if (distance < bestRowDistance) {
      bestRowDistance = distance;
      bestRow = word.row;
    }
  }
  if (bestRow < 0 || (anchor < 0 && bestRowDistance > lineHeight)) return -1;

  int best = -1;
  int bestDistance = INT_MAX;
  for (int i = slice.wordStart; i < slice.wordEnd; i++) {
    const auto& word = words[i];
    if (!word.selectable || word.row != bestRow) continue;
    const int distance = x < word.x ? word.x - x : (x >= word.x + word.width ? x - (word.x + word.width) + 1 : 0);
    if (distance < bestDistance) {
      bestDistance = distance;
      best = i;
    }
  }
  return best;
}

void TextSelectionActivity::loop() {
  if (done) return;

  if (showNoDictionary) {
    if (millis() - noDictionaryTime >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
      done = true;
      finish();
    }
    return;
  }

  int x = 0;
  int y = 0;
  if (mappedInput.isScreenTouchHeld(x, y)) {
    const auto boundsBefore = currentPageBounds();
    if (edgeTracker.updateTouch(x, y, boundsBefore)) {
      const int hit = wordNear(x, y);
      if (hit >= 0 && hit != focus) {
        {
          RenderLock lock(*this);
          focus = hit;
          moved = true;
        }
        edgeTracker.markDragged();
        requestUpdate();
      }
    }

    const auto boundsAfter = currentPageBounds();
    const auto action = edgeTracker.checkFlip(y, millis(), boundsAfter);
    if (action != TextSelectionEdgeTracker::FlipAction::None) {
      const int dir = action == TextSelectionEdgeTracker::FlipAction::NextPage ? 1 : -1;
      const int targetPage = findSelectablePage(currentPageIndex, dir);
      if (targetPage >= 0) {
        flipToPage(targetPage, action, x, y);
      }
    }
    return;
  }

  // Finger lifted.
  commit();
}

void TextSelectionActivity::commit() {
  if (!moved) {
    lookUpAnchor();
    return;
  }
  saveHighlight();
  done = true;
  setResult(PageResult{static_cast<uint32_t>(currentPageIndex)});
  finish();
}

void TextSelectionActivity::lookUpAnchor() {
  if (SETTINGS.dictionaryName[0] == '\0') {
    showNoDictionary = true;
    noDictionaryTime = millis();
    requestUpdate();
    return;
  }
  const auto& word = words[anchor];
  const int centerX = word.x + word.width / 2;
  const int centerY = word.y + lineHeight / 2;
  done = true;
  // Move only the current page to the lookup screen and release any preloaded
  // follow-on pages so dictionary lookup/indexing gets full heap headroom.
  auto lookupPage = std::move(pages[0]);
  pages.clear();
  startActivityForResult(std::make_unique<DictionaryWordSelectActivity>(renderer, mappedInput, std::move(lookupPage),
                                                                        marginLeft, marginTop, centerX, centerY),
                         [](const ActivityResult&) { finish(); });
}

void TextSelectionActivity::saveHighlight() {
  const int lo = std::min(anchor, focus);
  const int hi = std::max(anchor, focus);

  HighlightEntry entry;
  entry.spineIndex = spineIndex;
  entry.start = words[lo].offset;
  entry.end = words[hi].offset + std::max<uint32_t>(1, countCodepoints(words[hi].text));
  entry.percentage = bookProgress;
  entry.text.reserve(std::min<size_t>(HighlightEntry::MAX_TEXT_BYTES, 512));
  for (int i = lo; i <= hi; i++) {
    if (i > lo) {
      const auto& prev = words[i - 1];
      const size_t prevLen = strlen(prev.text);
      const bool samePage = wordPage[i] == wordPage[i - 1];
      const bool hyphenBreak = (!samePage || words[i].row != prev.row) && prevLen > 0 && prev.text[prevLen - 1] == '-';
      // Touching words were glued in the source (punctuation, split tokens).
      const bool glued = samePage && words[i].row == prev.row && words[i].x <= prev.x + prev.width + 1;
      if (!hyphenBreak && !glued) entry.text.push_back(' ');
      // A hyphen the layout added to break the word is not in the book, so the
      // rest of the word starts where that hyphen would be.
      if (hyphenBreak && words[i].offset + 1 == prev.offset + countCodepoints(prev.text)) entry.text.pop_back();
    }
    entry.text.append(words[i].text);
    if (entry.text.size() > HighlightEntry::MAX_TEXT_BYTES) break;  // addOrToggle trims and marks the cut
  }

  const bool added = HighlightFile::addOrToggle(highlights, std::move(entry));
  if (!HighlightFile::save(bookPath, bookTitle, bookAuthor, highlights)) {
    LOG_ERR("TSEL", "Failed to save highlights for %s", bookPath.c_str());
  }
  LOG_DBG("TSEL", "Highlight %s (%zu in book)", added ? "added" : "removed", highlights.size());
}

void TextSelectionActivity::render(RenderLock&&) {
  if (showNoDictionary) {
    if (cleanFrame) {
      memcpy(renderer.getFrameBuffer(), cleanFrame.get(), cleanFrameSize);
    }
    // drawPopup refreshes the display itself.
    GUI.drawPopup(renderer, tr(STR_DICT_NO_DICT_SET));
    return;
  }

  if (pageDirty || !cleanFrame) {
    renderCleanPage(currentPageIndex);
  } else {
    memcpy(renderer.getFrameBuffer(), cleanFrame.get(), cleanFrameSize);
  }

  if (anchor >= 0 && focus >= 0 && !words.empty()) {
    const int lo = std::min(anchor, focus);
    const int hi = std::max(anchor, focus);
    const auto& slice = pageSlices[currentPageIndex];
    const int pageLo = std::max(lo, slice.wordStart);
    const int pageHi = std::min(hi, slice.wordEnd - 1);
    if (pageLo <= pageHi) {
      std::vector<bool> marked(words.size(), false);
      for (int i = pageLo; i <= pageHi; i++) marked[i] = true;
      PageHighlights::shadeMarked(renderer, words, marked, lineHeight);
    }
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
