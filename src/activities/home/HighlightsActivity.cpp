#include "HighlightsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/PagedTextActivity.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"

namespace fui = freeink::ui;

namespace {

constexpr size_t SENT_PAGE_SIZE = 32;

}  // namespace

void HighlightsActivity::onEnter() {
  UiListActivity::onEnter();
  InitialState restore = std::move(initialState);
  initialState = {};

  if (restore.showingSent) {
    auto loaded = HighlightFile::listBooks();
    const bool anySent = !ImportedHighlights::list(0, 1).empty();
    {
      RenderLock lock(*this);
      books = std::move(loaded);
      hasSent = anySent;
    }
    openSent(restore.sentOffset, restore.selected, restore.scrollTop);
    return;
  }

  if (!restore.bookPath.empty()) {
    auto loaded = HighlightFile::listBooks();
    const bool anySent = !ImportedHighlights::list(0, 1).empty();
    int matchIndex = -1;
    for (size_t i = 0; i < loaded.size(); ++i) {
      if (loaded[i].bookPath == restore.bookPath) {
        matchIndex = static_cast<int>(i);
        break;
      }
    }
    {
      RenderLock lock(*this);
      books = std::move(loaded);
      hasSent = anySent;
    }
    if (matchIndex >= 0) {
      openBook(matchIndex, restore.selected, restore.scrollTop);
      return;
    }
    loadBooks();
    return;
  }

  loadBooks(restore.selected, restore.scrollTop > 0 ? restore.scrollTop : -1);
}

std::optional<NavRoute> HighlightsActivity::captureNavRoute() const {
  NavRoute route;
  route.kind = NavRoute::Kind::Highlights;
  route.selected = nav.selected.load();
  route.scrollTop = nav.top;
  if (showingSent) {
    route.flag = true;
    route.offset = sentOffset;
  } else if (openBookIndex >= 0 && openBookIndex < static_cast<int>(books.size())) {
    route.path = books[openBookIndex].bookPath;
  }
  return route;
}

// SD reads happen before taking the render lock; only the swap of what
// render() reads happens under it.
void HighlightsActivity::loadBooks(const int initialSelected, const int initialTop) {
  auto loaded = HighlightFile::listBooks();
  const bool anySent = !ImportedHighlights::list(0, 1).empty();
  RenderLock lock(*this);
  books = std::move(loaded);
  openBookIndex = -1;
  highlights.clear();
  sent.clear();
  hasSent = anySent;
  showingSent = false;
  rebuildRows();
  const int maxIdx = std::max(0, listCount() - 1);
  if (initialTop >= 0) {
    nav.selected = std::clamp(initialSelected, 0, maxIdx);
    nav.top = std::clamp(initialTop, 0, maxIdx);
    nav.followOnBuild = false;
  } else {
    moveSelectionTo(std::clamp(initialSelected, 0, maxIdx));
  }
}

void HighlightsActivity::openBook(const int bookIndex, const int initialSelected, const int initialTop) {
  if (bookIndex < 0 || bookIndex >= static_cast<int>(books.size())) return;
  std::vector<HighlightEntry> loaded;
  HighlightFile::load(books[bookIndex].bookPath, loaded);
  if (loaded.empty()) {
    loadBooks();  // the file vanished or emptied since the list was built
    requestUpdate();
    return;
  }
  {
    RenderLock lock(*this);
    highlights = std::move(loaded);
    openBookIndex = bookIndex;
    rebuildRows();
    const int maxIdx = std::max(0, listCount() - 1);
    if (initialTop >= 0) {
      nav.selected = std::clamp(initialSelected, 0, maxIdx);
      nav.top = std::clamp(initialTop, 0, maxIdx);
      nav.followOnBuild = false;
    } else {
      moveSelectionTo(std::clamp(initialSelected, 0, maxIdx));
    }
  }
  requestUpdate();
}

void HighlightsActivity::openSent(const size_t offset, const int selection, const int initialTop) {
  size_t pageOffset = offset;
  auto loaded = ImportedHighlights::list(pageOffset, SENT_PAGE_SIZE + 1);
  while (loaded.empty() && pageOffset >= SENT_PAGE_SIZE) {
    pageOffset -= SENT_PAGE_SIZE;
    loaded = ImportedHighlights::list(pageOffset, SENT_PAGE_SIZE + 1);
  }
  if (loaded.empty()) {
    loadBooks();
    requestUpdate();
    return;
  }
  const bool older = loaded.size() > SENT_PAGE_SIZE;
  if (older) loaded.pop_back();
  {
    RenderLock lock(*this);
    sent = std::move(loaded);
    showingSent = true;
    sentOffset = pageOffset;
    hasOlderSent = older;
    rebuildRows();
    const int maxIdx = std::max(0, listCount() - 1);
    if (initialTop >= 0) {
      nav.selected = std::clamp(selection, 0, maxIdx);
      nav.top = std::clamp(initialTop, 0, maxIdx);
      nav.followOnBuild = false;
    } else {
      moveSelectionTo(std::clamp(selection, 0, maxIdx));
    }
  }
  requestUpdate();
}

int HighlightsActivity::sentIndex(const int row) const {
  const int index = row - (sentOffset > 0 ? 1 : 0);
  return index >= 0 && index < static_cast<int>(sent.size()) ? index : -1;
}

void HighlightsActivity::rebuildRows() {
  labels.clear();
  subtitles.clear();
  rowItems.clear();
  const bool showingRoot = !showingSent && openBookIndex < 0;
  const size_t count = showingSent   ? sent.size() + (sentOffset > 0) + hasOlderSent
                       : showingRoot ? books.size() + hasSent
                                     : highlights.size();
  labels.reserve(count);
  subtitles.reserve(count);
  rowItems.reserve(count);

  if (showingSent) {
    if (sentOffset > 0) {
      labels.emplace_back(tr(STR_NEWER_HIGHLIGHTS));
      subtitles.emplace_back();
    }
    for (const auto& passage : sent) {
      labels.push_back(passage.preview);
      subtitles.push_back(passage.source);
    }
    if (hasOlderSent) {
      labels.emplace_back(tr(STR_OLDER_HIGHLIGHTS));
      subtitles.emplace_back();
    }
  } else if (showingRoot) {
    if (hasSent) {
      labels.emplace_back(tr(STR_SENT_HIGHLIGHTS));
      subtitles.emplace_back();
    }
    for (const auto& book : books) {
      labels.push_back(book.title);
      if (book.count == 1) {
        subtitles.emplace_back(tr(STR_HIGHLIGHT_COUNT_ONE));
      } else {
        char buf[48];
        snprintf(buf, sizeof(buf), tr(STR_HIGHLIGHT_COUNT), static_cast<int>(book.count));
        subtitles.emplace_back(buf);
      }
    }
  } else {
    for (const auto& highlight : highlights) {
      labels.push_back(highlight.text);
      char buf[48];
      snprintf(buf, sizeof(buf), "%d%%",
               static_cast<int>(std::clamp(highlight.percentage, 0.0f, 1.0f) * 100.0f + 0.5f));
      subtitles.emplace_back(buf);
    }
  }
  // Pointers into labels/subtitles: taken only after both stopped growing.
  for (size_t i = 0; i < count; i++) {
    fui::ListItem item;
    item.label = labels[i].c_str();
    item.subtitle = subtitles[i].c_str();
    if (showingRoot && (!hasSent || i > 0)) item.icon = listIconFor(UIIcon::Book, 32);
    item.actionValue = static_cast<int16_t>(i);
    rowItems.push_back(item);
  }
}

const char* HighlightsActivity::headerTitle() const {
  if (showingSent) return tr(STR_SENT_HIGHLIGHTS);
  return openBookIndex < 0 ? tr(STR_HIGHLIGHTS) : books[openBookIndex].title.c_str();
}

void HighlightsActivity::activateIndex(const int index) {
  if (popup.isActive() || index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  if (showingSent) {
    if (sentOffset > 0 && index == 0) {
      openSent(sentOffset - SENT_PAGE_SIZE);
      return;
    }
    if (hasOlderSent && index == listCount() - 1) {
      openSent(sentOffset + SENT_PAGE_SIZE, 1);
      return;
    }
    const int sentRow = sentIndex(index);
    if (sentRow < 0) return;
    const auto& passage = sent[sentRow];
    auto text = ImportedHighlights::read(passage.id);
    if (text.empty()) return;
    auto viewer = makeUniqueNoThrow<PagedTextActivity>(renderer, mappedInput, tr(STR_HIGHLIGHTS), std::move(text));
    if (viewer) startActivityForResult(std::move(viewer), nullptr);
    return;
  }
  if (openBookIndex < 0) {
    if (hasSent && index == 0) {
      openSent(0);
    } else {
      openBook(index - hasSent);
    }
    return;
  }
  const auto& highlight = highlights[index];
  EpubReaderActivity::openAtHighlight(books[openBookIndex].bookPath, highlight.spineIndex, highlight.start);
  activityManager.goToReader(books[openBookIndex].bookPath);
}

void HighlightsActivity::onRowLongPress(const int index) {
  if (popup.isActive() || index < 0 || index >= listCount()) return;
  if (showingSent ? sentIndex(index) < 0 : openBookIndex < 0) return;
  app.clearTapFlash();
  confirmDelete(index);
}

void HighlightsActivity::confirmDelete(const int index) {
  nav.selected = index;
  const char* options[] = {tr(STR_CANCEL), tr(STR_DELETE)};
  popup.show(tr(STR_CONFIRM_DELETE_HIGHLIGHT), options, 2, 0, [this, index](const int choice) {
    if (choice != 1) return;
    if (showingSent) {
      const int sentRow = sentIndex(index);
      if (sentRow >= 0 && ImportedHighlights::remove(sent[sentRow].id)) openSent(sentOffset, index);
      return;
    }
    if (openBookIndex < 0 || index >= static_cast<int>(highlights.size())) return;
    std::vector<HighlightEntry> remaining = highlights;
    remaining.erase(remaining.begin() + index);
    const auto& book = books[openBookIndex];
    if (!HighlightFile::save(book.bookPath, book.title, remaining)) {
      LOG_ERR("HLS", "Failed to save highlights for %s", book.bookPath.c_str());
    }
    if (remaining.empty()) {
      loadBooks();
      return;
    }
    RenderLock lock(*this);
    highlights = std::move(remaining);
    books[openBookIndex].count = static_cast<uint16_t>(highlights.size());
    rebuildRows();
    moveSelectionTo(std::min(index, listCount() - 1));
  });
  requestUpdate();
}

bool HighlightsActivity::handleCustomInput() {
  return popup.handleInput(mappedInput, [this] { requestUpdate(); });
}

bool HighlightsActivity::handleButtons() {
  // Hold Confirm on a highlight: delete (the touch long-press equivalent).
  if ((openBookIndex >= 0 || showingSent) && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 700)) {
    onRowLongPress(nav.selected);
    return true;
  }
  return UiListActivity::handleButtons();
}

void HighlightsActivity::onBackButton() {
  if (showingSent) {
    loadBooks();
    requestUpdate();
    return;
  }
  if (openBookIndex >= 0) {
    const int previous = openBookIndex + hasSent;
    loadBooks();
    {
      RenderLock lock(*this);
      moveSelectionTo(std::min(previous, std::max(0, listCount() - 1)));
    }
    requestUpdate();
    return;
  }
  activityManager.goBack(HomeMenuItem::HIGHLIGHTS);
}

void HighlightsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int16_t topInset = static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight);
  const int16_t rightInset = static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width));
  const int16_t bottomInset =
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height) + metrics.buttonHintsHeight);
  const int16_t leftInset = static_cast<int16_t>(safe.x);
  screen.setContentMarginFromScreen(fui::Insets{topInset, rightInset, bottomInset, leftInset});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  if (rowItems.empty()) {
    screen.centeredText(tr(STR_NO_HIGHLIGHTS), screen.theme().bodyText);
    return;
  }

  const bool expandedHighlights = openBookIndex >= 0 || showingSent;
  fui::ListProps props;
  props.items = rowItems.data();
  props.count = static_cast<uint16_t>(rowItems.size());
  props.action = ACTION_ROW;
  props.inputMask = expandedHighlights ? (fui::InputTouch | fui::InputLongPress) : fui::InputTouch;

  if (expandedHighlights) {
    const auto& theme = screen.theme();
    props.labelText = theme.bodyText;
    props.labelText.bold = false;
    const int16_t labelLh = std::max<int16_t>(1, screen.target().lineHeight(props.labelText.font));
    const int16_t subLh = screen.target().lineHeight(theme.smallText.font);
    constexpr int16_t padY = 12;
    const int16_t availH = static_cast<int16_t>(renderer.getScreenHeight() - topInset - bottomInset -
                                                metrics.verticalSpacing);
    const int maxLines = std::clamp<int>((availH - subLh - padY * 2 - 8) / labelLh, 4, 16);
    props.labelText.maxLines = static_cast<uint8_t>(maxLines);
    props.rowPaddingY = padY;
    props.rowGap = 10;

    fui::StyleSet styles = theme.listRow.unset() ? fui::defaultListRowStyles() : theme.listRow;
    styles.normal.border = fui::Paint::dither(fui::Color::DarkGray);
    styles.normal.borderWidth = 1;
    styles.normal.radius = theme.listRowRadius;
    switch (theme.listSelectionStyle) {
      case fui::SelectionStyle::LightPill:
        styles.selected.background = fui::Paint::dither(fui::Color::LightGray);
        styles.selected.foreground = fui::Paint::solid(fui::Color::Black);
        styles.selected.border = fui::Paint::solid(fui::Color::Black);
        styles.selected.borderWidth = 1;
        styles.selected.radius = theme.listRowRadius;
        styles.active = styles.selected;
        break;
      case fui::SelectionStyle::Underline:
      case fui::SelectionStyle::Triangle:
        styles.selected = styles.normal;
        styles.selected.border = fui::Paint::solid(fui::Color::Black);
        styles.selected.borderWidth = 2;
        break;
      case fui::SelectionStyle::InvertFill:
      default:
        styles.selected.radius = theme.listRowRadius;
        break;
    }
    props.rowStyles = styles;
  }

  syncListViewport(screen, props);
  screen.list(props);
}

void HighlightsActivity::render(RenderLock&& lock) {
  if (popup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
