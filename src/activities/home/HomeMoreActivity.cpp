#include "HomeMoreActivity.h"

#include <I18n.h>

#include <algorithm>

#include "OpdsServerStore.h"
#include "activities/browser/ArticleSyncActivity.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

void HomeMoreActivity::onEnter() {
  UiListActivity::onEnter();

  OpdsServer inbox;
  const bool hasInbox = ArticleSyncActivity::findInboxServer(inbox);
  // The inbox is itself an OPDS server; the catalog row is for any others.
  const bool hasCatalogs = OPDS_STORE.hasServers() && !(hasInbox && OPDS_STORE.getCount() == 1);

  rowCount = 0;
  const auto add = [this](const Row row, const char* label) {
    rows[rowCount] = row;
    rowItems[rowCount].label = label;
    rowItems[rowCount].actionValue = static_cast<int16_t>(rowCount);
    ++rowCount;
  };
  if (hasInbox) add(Row::GetNew, tr(STR_HOME_GET_NEW));
  add(Row::Library, tr(STR_LIBRARY));
  add(Row::BrowseFiles, tr(STR_BROWSE_FILES));
  add(Row::Highlights, tr(STR_HIGHLIGHTS));
  add(Row::WebClips, tr(STR_WEB_CLIPS));
  add(Row::FileTransfer, tr(STR_FILE_TRANSFER));
  if (hasCatalogs) add(Row::OpdsBrowser, tr(STR_OPDS_BROWSER));
  if (rowCount > 0) {
    nav.selected = std::clamp(initialSelected, 0, rowCount - 1);
    nav.top = std::clamp(initialTop, 0, rowCount - 1);
    nav.followOnBuild = (initialTop == 0 && initialSelected > 0);
  }
}

const char* HomeMoreActivity::headerTitle() const { return tr(STR_HOME_MORE); }

void HomeMoreActivity::activateIndex(const int index) {
  if (index < 0 || index >= rowCount) return;
  app.clearTapFlash();
  switch (rows[index]) {
    case Row::GetNew:
      activityManager.goToArticleSync();
      break;
    case Row::Library:
      activityManager.goToLibrary();
      break;
    case Row::BrowseFiles:
      activityManager.goToFileBrowser();
      break;
    case Row::Highlights:
      activityManager.goToHighlights();
      break;
    case Row::WebClips:
      activityManager.goToWebClips();
      break;
    case Row::FileTransfer:
      activityManager.goToFileTransfer();
      break;
    case Row::OpdsBrowser:
      activityManager.goToBrowser();
      break;
  }
}

void HomeMoreActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems;
  props.count = static_cast<uint16_t>(rowCount);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  syncListViewport(screen, props);
  screen.list(props);
}
