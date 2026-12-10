#pragma once

#include <Epub/Page.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

// Paged viewer for a saved passage or a dictionary entry. Tapping a
// cross-reference in a styled dictionary entry finishes with a
// DictionaryLinkResult naming the linked word.
class PagedTextActivity final : public Activity {
 public:
  enum class Content { PlainText, DictionaryText, DictionaryHtml };

  PagedTextActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title, std::string text,
                    Content content = Content::PlainText, std::string qrUrl = {})
      : Activity("PagedText", renderer, mappedInput),
        title(std::move(title)),
        text(std::move(text)),
        content(content),
        qrUrl(std::move(qrUrl)) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  // One wrapped display line: a byte span of `text`. Wrapping keeps
  // lines under the screen width, so uint16_t length is ample.
  struct Line {
    uint32_t start;
    uint16_t len;
  };

  // Usable body-text area between the header and the button hints.
  struct BodyArea {
    int width;
    int height;
  };

  // Screen position of the body's top-left corner.
  struct BodyOrigin {
    int x;
    int y;
  };

  BodyArea bodyArea() const;
  BodyOrigin bodyOrigin() const;
  bool dictionaryLinkAt(int x, int y, std::string& wordOut) const;
  bool layoutHtmlPages();
  void wrapText();
  int measureSpan(int fontId, const char* text, size_t len) const;
  void drawBody(int fontId, int x, int startY) const;
  void placeQrCode(int bodyHeight, int lineHeight);
  void drawQrCode(const BodyArea& area, const BodyOrigin& origin) const;

  const std::string title;
  // Not const: onEnter() normalizes embedded NULs (StarDict multi-type
  // separators) to newlines so C-string APIs see the whole text.
  std::string text;
  const Content content;
  const std::string qrUrl;  // plain text only: a link to scan after the last line
  int qrY = 0;              // within the body of the last page
  // Styled path: reader-identical Pages laid out from the HTML text.
  // Empty means the plain-text span path below is active.
  std::vector<std::unique_ptr<Page>> pages;
  std::vector<Line> lines;
  int currentPage = 0;
  int totalPages = 1;
  int linesPerPage = 1;
  ButtonNavigator buttonNavigator;
};
