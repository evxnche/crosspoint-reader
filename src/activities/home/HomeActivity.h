#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "ReadingLog.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "util/ButtonNavigator.h"

struct Rect;

// Home: one reading list of everything on the card. Two tab rows filter it
// (Reading / Finished / New, then All / Books / Articles / Twitter / Others);
// the top bar opens Highlights/Web clips, Library search, Settings and the "+" menu.
//
// Rows show title, author and time left from the ReadingLog. The log is
// loaded on entry and freed with the activity, so it costs no heap while a
// book is open.
class HomeActivity final : public Activity {
 public:
  // The menu-item argument is kept for ActivityManager::goHome() callers; the
  // list has no menu rows to preselect.
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                        HomeMenuItem /*initialMenuItem*/ = HomeMenuItem::NONE, bool cleanInitialRefresh = false)
      : Activity("Home", renderer, mappedInput), cleanInitialRefresh(cleanInitialRefresh) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
  bool ownsStatusBarTap(int x, int y) const override;
  std::optional<NavRoute> captureNavRoute() const override { return NavRoute{NavRoute::Kind::Home}; }

 private:
  enum class Kind : uint8_t { Post, Article, Book, Document };
  struct Item {
    uint32_t path = 0;      // offset into `paths`
    uint32_t arrival = 0;   // higher = newer: download order for posts/articles, file time otherwise
    uint32_t fileTime = 0;  // FAT32 max(creationTime, modificationTime)
    uint32_t dirSeq = 0;    // 1-based FAT directory scan order
    uint32_t addedSeq = 0;  // 1-based persistent upload/arrival sequence (higher = newer)
    uint32_t size = 0;
    int16_t logIndex = -1;  // index into log.entries, -1 = no entry yet
    Kind kind = Kind::Book;
  };
  enum class Icon : uint8_t { Bookmarks, Search, Settings, More };
  static constexpr int ICON_COUNT = 4;
  static constexpr int STATUS_TABS = 3;  // Reading, Finished, New
  static constexpr int KIND_TABS = 5;    // All, then one per entry of TAB_KINDS
  // Second tab row after All: Books, Articles, Twitter (X posts), Others (PDF/TXT/MD).
  static constexpr Kind TAB_KINDS[KIND_TABS - 1] = {Kind::Book, Kind::Article, Kind::Post, Kind::Document};
  static constexpr int NAME_BUF = 256;

  // Every item's path, NUL-terminated, back to back. One allocation large
  // enough to land in PSRAM, instead of hundreds of small internal-RAM strings.
  std::string paths;
  std::vector<Item> items;
  std::vector<uint16_t> visible;  // items shown under the current tabs, in display order
  ReadingLog log;
  ButtonNavigator buttonNavigator;
  OptionPopup popup;
  int selected = -1;  // row on the current page picked with buttons/touch, -1 = none
  uint32_t scanSeq = 0;
  bool firstRenderDone = false;
  const bool cleanInitialRefresh;
  char nameBuf[NAME_BUF] = {};

  // Card scan
  void scanCard();
  void scanFolder(const char* folder, Kind kind);
  uint32_t addPath(std::string_view folder, const char* name);
  const char* pathOf(const Item& item) const { return paths.c_str() + item.path; }
  void walk(const std::string& folder, int depth);
  void applyArticleOrder();
  void applyAddedOrder();
  void linkLog();
  void importRecentBooks();
  void importLegacyProgress();
  void openLastBook();

  // List state
  void rebuildVisible();
  void fillPageInfo();
  void lookUpInfo(const Item& item, ReadingEntry& entry);
  int rowsPerPage() const;
  int pageCount() const;
  int pageStart() const;
  int rowsOnPage() const;
  void showPage(int page, int selectRow = -1);
  void openItem(int visibleIndex);
  void showRowMenu(int visibleIndex);
  void markItemUnread(int itemIndex);
  void moveItemToReading(int itemIndex);
  void markItemFinished(int itemIndex);
  void promptDeleteItem(int itemIndex, const std::string& title);
  void deleteItem(const std::string& path);
  const ReadingEntry* entryFor(const Item& item) const;

  // Layout
  int listTop() const;
  static const char* tabLabel(int row, int index);
  void tabRects(int row, Rect* out, int count) const;
  Rect iconRect(Icon icon) const;

  // Drawing
  void drawTopBar() const;
  void drawIcon(Icon icon) const;
  void drawTabs() const;
  void drawList() const;
  void drawRow(const Item& item, int y, bool isSelected) const;
};
