#include "QuoteCard.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>
#include <string_view>
#include <vector>

#include "fontIds.h"
#include "util/QuoteDeck.h"

namespace {

#ifdef OMIT_FONTS
constexpr int QUOTE_FONTS[] = {NOTOSERIF_14_FONT_ID};
#else
constexpr int QUOTE_FONTS[] = {NOTOSERIF_18_FONT_ID, NOTOSERIF_16_FONT_ID, NOTOSERIF_14_FONT_ID, NOTOSERIF_12_FONT_ID};
#endif
constexpr int RULE_WIDTH = 48;
constexpr int RULE_HEIGHT = 2;
constexpr int RULE_GAP = 28;
constexpr int SLEEP_SIDE_MARGIN = 44;
constexpr int SLEEP_TOP_MARGIN = 64;

// Wraps each paragraph; past maxLines the last line ends in an ellipsis.
std::vector<std::string> wrapText(const GfxRenderer& renderer, const int font, const std::string_view text,
                                  const int width, const int maxLines) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start < text.size() && static_cast<int>(lines.size()) < maxLines) {
    const size_t end = std::min(text.find('\n', start), text.size());
    if (end > start) {
      const std::string paragraph(text.substr(start, end - start));
      for (auto& line :
           renderer.wrappedText(font, paragraph.c_str(), width, maxLines - static_cast<int>(lines.size()))) {
        lines.push_back(std::move(line));
      }
    }
    start = end + 1;
  }
  return lines;
}

}  // namespace

int QuoteCard::draw(const GfxRenderer& renderer, const Quote& quote, const Rect& area) {
  const auto title = renderer.wrappedText(UI_10_FONT_ID, quote.title.c_str(), area.width, 2, EpdFontFamily::BOLD);
  const auto author = renderer.wrappedText(UI_10_FONT_ID, quote.author.c_str(), area.width, 2);
  const int sourceLine = renderer.getLineHeight(UI_10_FONT_ID);
  const int sourceHeight =
      RULE_GAP * 2 + RULE_HEIGHT + static_cast<int>(title.size() + author.size()) * sourceLine;

  int font = 0;
  int lineHeight = 0;
  std::vector<std::string> lines;
  for (const int candidate : QUOTE_FONTS) {
    font = candidate;
    lineHeight = renderer.getLineHeight(font);
    const int maxLines = std::max(1, (area.height - sourceHeight) / lineHeight);
    const bool smallest = candidate == QUOTE_FONTS[std::size(QUOTE_FONTS) - 1];
    lines = wrapText(renderer, font, quote.text, area.width, smallest ? maxLines : maxLines + 1);
    if (static_cast<int>(lines.size()) <= maxLines) break;
  }

  // A little above the middle reads as centered.
  const int blockHeight = static_cast<int>(lines.size()) * lineHeight + sourceHeight;
  const int top = area.y + std::max(0, (area.height - blockHeight) * 2 / 5);
  const int ruleY = top + static_cast<int>(lines.size()) * lineHeight + RULE_GAP;

  const auto paint = [&] {
    int y = top;
    for (const auto& line : lines) {
      renderer.drawText(font, area.x, y, line.c_str());
      y += lineHeight;
    }
    renderer.fillRect(area.x, ruleY, RULE_WIDTH, RULE_HEIGHT);
    y = ruleY + RULE_HEIGHT + RULE_GAP;
    for (const auto& line : title) {
      renderer.drawText(UI_10_FONT_ID, area.x, y, line.c_str(), true, EpdFontFamily::BOLD);
      y += sourceLine;
    }
    for (const auto& line : author) {
      renderer.drawText(UI_10_FONT_ID, area.x, y, line.c_str());
      y += sourceLine;
    }
  };
  auto scope = renderer.getFontCacheManager()->createPrewarmScope();
  paint();  // scan pass: records codepoints only
  scope.endScanAndPrewarm();
  paint();
  return ruleY;
}

bool QuoteCard::drawSleepScreen(GfxRenderer& renderer) {
  Quote quote;
  if (!QuoteDeck::nextForSleep(quote)) return false;
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  renderer.clearScreen();
  draw(renderer, quote,
       Rect{SLEEP_SIDE_MARGIN, SLEEP_TOP_MARGIN, renderer.getScreenWidth() - SLEEP_SIDE_MARGIN * 2,
            renderer.getScreenHeight() - SLEEP_TOP_MARGIN * 2});
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  return true;
}
