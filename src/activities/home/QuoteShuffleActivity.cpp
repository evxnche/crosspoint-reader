#include "QuoteShuffleActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdio>

#include "HighlightEntry.h"
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/PagedTextActivity.h"
#include "components/QuoteCard.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/ImportedHighlights.h"

namespace {
constexpr int SIDE_PADDING = 32;
constexpr size_t MAX_QUOTE_BYTES = 3000;
}  // namespace

void QuoteShuffleActivity::onEnter() {
  Activity::onEnter();
  // Coming back from a clip keeps the same order and place.
  if (deck.size() == 0) {
    deck.collect(MAX_QUOTE_BYTES);
    deck.shuffle();
    show(0);
  }
  requestUpdate();
}

void QuoteShuffleActivity::show(const int step) {
  const int count = static_cast<int>(deck.size());
  Quote next;
  for (int tried = 0, at = position + step; tried < count; ++tried, at += step < 0 ? -1 : 1) {
    at = (at + count) % count;
    if (!deck.load(at, next)) continue;
    {
      RenderLock lock(*this);
      position = at;
      quote = std::move(next);
    }
    requestUpdate();
    return;
  }
}

void QuoteShuffleActivity::openSource() {
  if (!quote.bookPath.empty()) {
    EpubReaderActivity::openAtHighlight(quote.bookPath, quote.spineIndex, quote.start);
    activityManager.goToReader(quote.bookPath);
    return;
  }
  ImportedHighlights::Clip clip;
  if (!ImportedHighlights::read(quote.clipId, clip)) return;
  auto viewer = makeUniqueNoThrow<PagedTextActivity>(renderer, mappedInput, tr(STR_WEB_CLIPS),
                                                     ImportedHighlights::read(quote.clipId),
                                                     PagedTextActivity::Content::PlainText, std::move(clip.url));
  if (!viewer) {
    LOG_ERR("SHUF", "OOM: clip viewer");
    return;
  }
  startActivityForResult(std::move(viewer), nullptr);
}

std::optional<NavRoute> QuoteShuffleActivity::captureNavRoute() const {
  NavRoute route;
  route.kind = NavRoute::Kind::Highlights;
  return route;
}

void QuoteShuffleActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture()) {
    finish();
    return;
  }
  if (deck.size() == 0) return;

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    openSource();
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (y >= sourceY) {
      openSource();
    } else {
      show(x < renderer.getScreenWidth() / 3 ? -1 : 1);
    }
    return;
  }
  buttonNavigator.onNext([this] { show(1); });
  buttonNavigator.onPrevious([this] { show(-1); });
}

void QuoteShuffleActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int headerY = safe.y + metrics.topPadding + 10;
  renderer.drawText(UI_12_FONT_ID, safe.x + metrics.contentSidePadding, headerY, tr(STR_SHUFFLE), true,
                    EpdFontFamily::BOLD);

  if (deck.size() == 0) {
    UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, safe.y + safe.height / 2, tr(STR_NO_HIGHLIGHTS));
  } else {
    char counter[24];
    snprintf(counter, sizeof(counter), "%d/%d", position + 1, static_cast<int>(deck.size()));
    const int counterX =
        safe.x + safe.width - metrics.contentSidePadding - renderer.getTextWidth(UI_10_FONT_ID, counter);
    renderer.drawText(UI_10_FONT_ID, counterX, headerY, counter);

    const int top = safe.y + metrics.topPadding + metrics.headerHeight;
    sourceY = QuoteCard::draw(renderer, quote,
                              Rect{safe.x + SIDE_PADDING, top, safe.width - SIDE_PADDING * 2,
                                   safe.y + safe.height - top - metrics.verticalSpacing});
  }

  const bool hasQuotes = deck.size() > 0;
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), hasQuotes ? tr(STR_OPEN) : "", hasQuotes ? "<" : "",
                                            hasQuotes ? ">" : "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
