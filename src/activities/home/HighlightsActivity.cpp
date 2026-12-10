#include "HighlightsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "QuoteShuffleActivity.h"
#include "activities/ActivityManager.h"
#include "activities/reader/EpubReaderActivity.h"
#include "activities/reader/PagedTextActivity.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"

namespace fui = freeink::ui;

namespace {

constexpr size_t CLIPS_PAGE_SIZE = 32;

}  // namespace

const char* HighlightsActivity::tabLabel(const int index) const {
  if (index == TAB_SHUFFLE) return tr(STR_SHUFFLE);
  return index == TAB_WEB_CLIPS ? tr(STR_WEB_CLIPS) : tr(STR_HIGHLIGHTS);
}

fui::ListNav& HighlightsActivity::activeNav() { return openBookIndex >= 0 ? bookNav : UiTabListActivity::activeNav(); }

void HighlightsActivity::onRowAction(const fui::ActionEvent& event) {
  if (openBookIndex >= 0) {
    UiListActivity::onRowAction(event);
  } else {
    UiTabListActivity::onRowAction(event);
  }
}

void HighlightsActivity::navigateButtons() {
  if (openBookIndex >= 0) {
    UiListActivity::navigateButtons();
  } else {
    UiTabListActivity::navigateButtons();
  }
}

void HighlightsActivity::onEnter() {
  InitialState restore = std::move(initialState);
  initialState = {};

  activeTabIndex = restore.showingWebClips ? TAB_WEB_CLIPS : TAB_HIGHLIGHTS;
  openBookIndex = -1;
  bookNav.reset();
  UiTabListActivity::onEnter();

  if (!restore.bookPath.empty()) {
    auto loaded = HighlightFile::listBooks();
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
      activeTabIndex = TAB_HIGHLIGHTS;
    }
    if (matchIndex >= 0) {
      openBook(matchIndex, restore.selected, restore.scrollTop);
      return;
    }
    loadBooks();
    return;
  }

  if (activeTabIndex == TAB_WEB_CLIPS) {
    loadClips(restore.clipsOffset, restore.selected, restore.scrollTop > 0 ? restore.scrollTop : -1);
    return;
  }

  loadBooks(restore.selected, restore.scrollTop > 0 ? restore.scrollTop : -1);
}

std::optional<NavRoute> HighlightsActivity::captureNavRoute() const {
  NavRoute route;
  route.kind = NavRoute::Kind::Highlights;
  if (openBookIndex >= 0 && openBookIndex < static_cast<int>(books.size())) {
    route.path = books[openBookIndex].bookPath;
    route.selected = bookNav.selected.load();
    route.scrollTop = bookNav.top;
  } else {
    route.flag = activeTabIndex == TAB_WEB_CLIPS;
    route.offset = clipsOffset;
    route.selected = ringPos();
    route.scrollTop = tabNavs.empty() ? 0 : tabNavs[static_cast<size_t>(activeTabIndex)].top;
  }
  return route;
}

void HighlightsActivity::selectTab(const int tab) {
  if (tab < 0 || tab >= TAB_COUNT) return;
  if (tab == TAB_SHUFFLE) {
    auto shuffle = makeUniqueNoThrow<QuoteShuffleActivity>(renderer, mappedInput);
    if (shuffle) startActivityForResult(std::move(shuffle), nullptr);
    return;
  }
  const int rememberedSel = tabNavs.empty() ? 0 : tabNavs[static_cast<size_t>(tab)].selected.load();
  const int rememberedTop = tabNavs.empty() ? 0 : tabNavs[static_cast<size_t>(tab)].top;
  if (tab == TAB_WEB_CLIPS) {
    loadClips(clipsOffset, rememberedSel, rememberedTop);
  } else {
    loadBooks(rememberedSel, rememberedTop);
  }
  requestUpdate();
}

void HighlightsActivity::onTabAction(const int index) {
  if (openBookIndex >= 0 || index == activeTabIndex) return;
  app.clearTapFlash();
  selectTab(index);
}

void HighlightsActivity::stepTab(const int direction) {
  if (openBookIndex >= 0) return;
  selectTab((activeTabIndex + direction + TAB_COUNT) % TAB_COUNT);
}

// SD reads happen before taking the render lock; only the swap of what
// render() reads happens under it.
void HighlightsActivity::loadBooks(const int initialSelected, const int initialTop) {
  auto loaded = HighlightFile::listBooks();
  RenderLock lock(*this);
  books = std::move(loaded);
  activeTabIndex = TAB_HIGHLIGHTS;
  openBookIndex = -1;
  highlights.clear();
  rebuildRows();
  auto& n = activeNav();
  const int maxRing = listCount();  // 0 = tab bar, 1..listCount() = rows
  const int maxTop = std::max(0, listCount() - 1);
  if (initialTop >= 0) {
    n.selected = std::clamp(initialSelected, 0, maxRing);
    n.top = std::clamp(initialTop, 0, maxTop);
    n.followOnBuild = false;
  } else {
    n.requestSelection(std::clamp(initialSelected, 0, maxRing));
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
    bookNav.reset();
    rebuildRows();
    const int maxIdx = std::max(0, listCount() - 1);
    if (initialTop >= 0) {
      bookNav.selected = std::clamp(initialSelected, 0, maxIdx);
      bookNav.top = std::clamp(initialTop, 0, maxIdx);
      bookNav.followOnBuild = false;
    } else {
      bookNav.requestSelection(std::clamp(initialSelected, 0, maxIdx));
    }
  }
  requestUpdate();
}

void HighlightsActivity::loadClips(const size_t offset, const int initialSelected, const int initialTop) {
  size_t pageOffset = offset;
  auto loaded = ImportedHighlights::list(pageOffset, CLIPS_PAGE_SIZE + 1);
  while (loaded.empty() && pageOffset >= CLIPS_PAGE_SIZE) {
    pageOffset -= CLIPS_PAGE_SIZE;
    loaded = ImportedHighlights::list(pageOffset, CLIPS_PAGE_SIZE + 1);
  }
  const bool older = loaded.size() > CLIPS_PAGE_SIZE;
  if (older) loaded.pop_back();
  {
    RenderLock lock(*this);
    clips = std::move(loaded);
    clipsOffset = pageOffset;
    hasOlderClips = older;
    activeTabIndex = TAB_WEB_CLIPS;
    openBookIndex = -1;
    rebuildRows();
    auto& n = activeNav();
    const int maxRing = listCount();  // 0 = tab bar, 1..listCount() = rows
    const int maxTop = std::max(0, listCount() - 1);
    if (initialTop >= 0) {
      n.selected = std::clamp(initialSelected, 0, maxRing);
      n.top = std::clamp(initialTop, 0, maxTop);
      n.followOnBuild = false;
    } else {
      n.requestSelection(std::clamp(initialSelected, 0, maxRing));
    }
  }
}

int HighlightsActivity::clipIndex(const int row) const {
  const int index = row - (clipsOffset > 0 ? 1 : 0);
  return index >= 0 && index < static_cast<int>(clips.size()) ? index : -1;
}

void HighlightsActivity::rebuildRows() {
  labels.clear();
  subtitles.clear();
  rowItems.clear();
  const bool showingBook = openBookIndex >= 0;
  const bool showingClips = !showingBook && activeTabIndex == TAB_WEB_CLIPS;
  const size_t count = showingBook    ? highlights.size()
                       : showingClips ? clips.size() + (clipsOffset > 0) + hasOlderClips
                                      : books.size();
  labels.reserve(count);
  subtitles.reserve(count);
  rowItems.reserve(count);

  if (showingBook) {
    for (const auto& highlight : highlights) {
      labels.push_back(highlight.text);
      char buf[48];
      snprintf(buf, sizeof(buf), "%d%%",
               static_cast<int>(std::clamp(highlight.percentage, 0.0f, 1.0f) * 100.0f + 0.5f));
      subtitles.emplace_back(buf);
    }
  } else if (showingClips) {
    if (clipsOffset > 0) {
      labels.emplace_back(tr(STR_NEWER_WEB_CLIPS));
      subtitles.emplace_back();
    }
    for (const auto& clip : clips) {
      labels.push_back(clip.preview);
      subtitles.push_back(clip.source);
    }
    if (hasOlderClips) {
      labels.emplace_back(tr(STR_OLDER_WEB_CLIPS));
      subtitles.emplace_back();
    }
  } else {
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
  }
  // Pointers into labels/subtitles: taken only after both stopped growing.
  for (size_t i = 0; i < count; i++) {
    fui::ListItem item;
    item.label = labels[i].c_str();
    item.subtitle = subtitles[i].empty() ? nullptr : subtitles[i].c_str();
    if (!showingBook && !showingClips) item.icon = listIconFor(UIIcon::Book, 32);
    item.actionValue = static_cast<int16_t>(i);
    rowItems.push_back(item);
  }
}

const char* HighlightsActivity::headerTitle() const {
  if (openBookIndex >= 0) return books[openBookIndex].title.c_str();
  return activeTabIndex == TAB_WEB_CLIPS ? tr(STR_WEB_CLIPS) : tr(STR_HIGHLIGHTS);
}

void HighlightsActivity::activateIndex(const int index) {
  if (popup.isActive() || index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  if (openBookIndex >= 0) {
    const auto& highlight = highlights[index];
    EpubReaderActivity::openAtHighlight(books[openBookIndex].bookPath, highlight.spineIndex, highlight.start);
    activityManager.goToReader(books[openBookIndex].bookPath);
    return;
  }
  if (activeTabIndex == TAB_WEB_CLIPS) {
    if (clipsOffset > 0 && index == 0) {
      loadClips(clipsOffset - CLIPS_PAGE_SIZE, 1);
      requestUpdate();
      return;
    }
    if (hasOlderClips && index == listCount() - 1) {
      loadClips(clipsOffset + CLIPS_PAGE_SIZE, 1);
      requestUpdate();
      return;
    }
    const int clipRow = clipIndex(index);
    if (clipRow < 0) return;
    const auto& clip = clips[clipRow];
    auto text = ImportedHighlights::read(clip.id);
    ImportedHighlights::Clip parts;
    if (text.empty() || !ImportedHighlights::read(clip.id, parts)) return;
    auto viewer = makeUniqueNoThrow<PagedTextActivity>(renderer, mappedInput, tr(STR_WEB_CLIPS), std::move(text),
                                                       PagedTextActivity::Content::PlainText, std::move(parts.url));
    if (viewer) startActivityForResult(std::move(viewer), nullptr);
    return;
  }
  openBook(index);
}

void HighlightsActivity::onRowLongPress(const int index) {
  if (popup.isActive() || index < 0 || index >= listCount()) return;
  if (openBookIndex < 0 && (activeTabIndex != TAB_WEB_CLIPS || clipIndex(index) < 0)) return;
  app.clearTapFlash();
  confirmDelete(index);
}

void HighlightsActivity::confirmDelete(const int index) {
  const bool deletingClip = openBookIndex < 0 && activeTabIndex == TAB_WEB_CLIPS;
  activeNav().selected = deletingClip ? index + 1 : index;
  const char* options[] = {tr(STR_CANCEL), tr(STR_DELETE)};
  const char* prompt = deletingClip ? tr(STR_CONFIRM_DELETE_WEB_CLIP) : tr(STR_CONFIRM_DELETE_HIGHLIGHT);
  popup.show(prompt, options, 2, 0, [this, index, deletingClip](const int choice) {
    if (choice != 1) return;
    if (deletingClip) {
      const int clipRow = clipIndex(index);
      if (clipRow >= 0 && ImportedHighlights::remove(clips[clipRow].id)) {
        loadClips(clipsOffset, index + 1);
        requestUpdate();
      }
      return;
    }
    if (openBookIndex < 0 || index >= static_cast<int>(highlights.size())) return;
    std::vector<HighlightEntry> remaining = highlights;
    remaining.erase(remaining.begin() + index);
    const auto& book = books[openBookIndex];
    if (!HighlightFile::save(book.bookPath, book.title, book.author, remaining)) {
      LOG_ERR("HLS", "Failed to save highlights for %s", book.bookPath.c_str());
    }
    if (remaining.empty()) {
      loadBooks();
      requestUpdate();
      return;
    }
    {
      RenderLock lock(*this);
      highlights = std::move(remaining);
      books[openBookIndex].count = static_cast<uint16_t>(highlights.size());
      rebuildRows();
      bookNav.requestSelection(std::min(index, listCount() - 1));
    }
    requestUpdate();
  });
  requestUpdate();
}

bool HighlightsActivity::handleCustomInput() {
  return popup.handleInput(mappedInput, [this] { requestUpdate(); });
}

bool HighlightsActivity::handleButtons() {
  if (openBookIndex >= 0) {
    if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 700)) {
      onRowLongPress(bookNav.selected);
      return true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      onBackButton();
      return true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const int selected = bookNav.selected;
      if (selected >= 0 && selected < listCount()) activateIndex(selected);
      return true;
    }
    return false;
  }

  if (activeTabIndex == TAB_WEB_CLIPS && ringPos() > 0 &&
      mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 700)) {
    onRowLongPress(ringPos() - 1);
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    onBackButton();
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (ringPos() == 0) {
      stepTab(1);
    } else {
      activateIndex(ringPos() - 1);
    }
    return true;
  }
  return false;
}

void HighlightsActivity::onBackButton() {
  if (openBookIndex >= 0) {
    const int previousRing = openBookIndex + 1;
    loadBooks(previousRing, -1);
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

  const bool showingBook = openBookIndex >= 0;
  const bool showingClips = !showingBook && activeTabIndex == TAB_WEB_CLIPS;
  if (!showingBook) {
    buildTabBar(screen);
  } else {
    screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  }

  if (rowItems.empty()) {
    screen.centeredText(showingClips ? tr(STR_NO_WEB_CLIPS) : tr(STR_NO_HIGHLIGHTS), screen.theme().bodyText);
    return;
  }

  const bool expandedCards = showingBook || showingClips;
  fui::ListProps props;
  props.items = rowItems.data();
  props.count = static_cast<uint16_t>(rowItems.size());
  props.action = ACTION_ROW;
  props.inputMask = expandedCards ? (fui::InputTouch | fui::InputLongPress) : fui::InputTouch;

  if (expandedCards) {
    const auto& theme = screen.theme();
    props.labelText = theme.bodyText;
    props.labelText.bold = false;
    if (showingClips) {
      props.subtitleText = theme.smallText;
      props.subtitleText.maxLines = 3;
    }
    const int16_t labelLh = std::max<int16_t>(1, screen.target().lineHeight(props.labelText.font));
    const int16_t subLh = screen.target().lineHeight(theme.smallText.font);
    const int16_t subReserve = showingClips ? static_cast<int16_t>(subLh * 3) : subLh;
    constexpr int16_t padY = 12;
    const int16_t tabReserve = showingBook ? 0 : 56;
    const int16_t availH = static_cast<int16_t>(renderer.getScreenHeight() - topInset - bottomInset -
                                                metrics.verticalSpacing - tabReserve);
    const int maxLines = std::clamp<int>((availH - subReserve - padY * 2 - 8) / labelLh, 4, 14);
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

  if (showingBook) {
    syncListViewport(screen, props, 0);
  } else {
    syncTabListViewport(screen, props);
  }
  screen.list(props);
}

void HighlightsActivity::render(RenderLock&& lock) {
  if (popup.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}
