#include "HomeActivity.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <Pdf.h>
#include <ZipFile.h>
#include <strings.h>

#include <algorithm>
#include <cstring>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"
#include "components/icons/book.h"
#include "fontIds.h"
#include "util/BookCacheUtils.h"

namespace {
constexpr const char* TAG = "HOME";
constexpr const char* POSTS_DIR = "/Articles/X";
constexpr const char* ARTICLES_DIR = "/Articles/Web";
constexpr const char* ARTICLES_ROOT = "Articles";
// Every downloaded article's path, one per line, oldest first (ArticleSyncActivity).
constexpr const char* ORDER_PATH = "/.crosspoint/articles_order.txt";
// Persistent upload/arrival order for all items, one path per line, oldest first.
constexpr const char* ADDED_ORDER_PATH = "/.crosspoint/added_order.txt";
constexpr const char* CACHE_DIR = "/.crosspoint";
constexpr int MAX_DEPTH = 3;
// Sized for a card with a few hundred articles and books; both land in PSRAM.
constexpr size_t ITEMS_RESERVE = 512;
constexpr size_t PATHS_RESERVE = 48 * 1024;

// Layout (px). Rows are sized so eight fit under the bars on an 800 px screen.
constexpr int TOP_BAR_H = 64;
constexpr int TAB_H = 52;
constexpr int ROW_H = 76;
constexpr int FOOTER_H = 24;
constexpr int SIDE_PAD = 18;
constexpr int STATUS_W = 104;
constexpr int ICON_SLOT_W = 56;
constexpr int ROW_ICON_X = 14;
constexpr int ROW_TEXT_X = 58;
constexpr int TAB_PAD_MAX = 22;
constexpr int TAB_PAD_MIN = 10;

// Reading-time estimate. EPUB text is measured by the compressed size of its
// HTML entries (about 3:1 deflate), at ~7.5 bytes of markup-included text per
// word and 250 words a minute; plain text at ~6 bytes per word.
constexpr uint32_t EPUB_COMPRESSED_BYTES_PER_MINUTE = 625;
constexpr uint32_t TEXT_BYTES_PER_MINUTE = 1500;

// Tab state survives trips into a book and back.
int currentTab = 0;   // 0 = Reading, 1 = Finished, 2 = New (chronological)
int currentKind = 0;  // 0 = All, then TAB_KINDS[currentKind - 1]
int currentPage = 0;

bool endsWithNoCase(const std::string_view s, const char* suffix) {
  const size_t n = strlen(suffix);
  return s.size() >= n && strncasecmp(s.data() + s.size() - n, suffix, n) == 0;
}

// File name without folder or extension, for rows with no metadata title.
void displayStem(const char* path, char* out, const size_t outSize) {
  const char* slash = strrchr(path, '/');
  const char* start = slash ? slash + 1 : path;
  const char* dot = strrchr(start, '.');
  const char* end = (dot && dot > start) ? dot : start + strlen(start);
  snprintf(out, outSize, "%.*s", static_cast<int>(end - start), start);
}

// Home shows every string in lowercase. ASCII and Latin-1 capitals (À-Þ) are
// folded; in may equal out. A copy cut short ends on a whole UTF-8 character.
void lowerCopy(const char* in, char* out, const size_t outSize) {
  size_t n = 0;
  for (; in[n] != '\0' && n + 1 < outSize; ++n) {
    auto c = static_cast<unsigned char>(in[n]);
    if (c >= 'A' && c <= 'Z') {
      c += 'a' - 'A';
    } else if (n > 0 && static_cast<unsigned char>(in[n - 1]) == 0xC3 && c >= 0x80 && c <= 0x9E && c != 0x97) {
      c += 0x20;
    }
    out[n] = static_cast<char>(c);
  }
  if (in[n] != '\0') {
    size_t start = n;
    while (start > 0 && (static_cast<unsigned char>(out[start - 1]) & 0xC0) == 0x80) --start;
    if (start > 0) {
      const auto lead = static_cast<unsigned char>(out[start - 1]);
      const size_t len = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
      if (start - 1 + len > n) n = start - 1;
    }
  }
  out[n] = '\0';
}

void lowerPopup(const GfxRenderer& renderer, const char* message) {
  char text[48];
  lowerCopy(message, text, sizeof(text));
  GUI.drawPopup(renderer, text);
}

uint32_t pathHash(const char* s) {
  uint32_t h = 2166136261u;
  for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
  return h;
}

// Group order for never-opened items: posts and articles (download order),
// then books and documents (file time).
int newGroup(const uint8_t kind) { return kind <= 1 ? 0 : 1; }

// SdFat stamps Jan 1 00:00:00 of the build year (or 2000-01-01 01:00:00) when
// no RTC callback was registered; treat those sentinel dates as unstamped.
bool isRealFatTime(const uint32_t packed) {
  if (packed == 0) return false;
  const uint16_t date = static_cast<uint16_t>(packed >> 16);
  const uint16_t time = static_cast<uint16_t>(packed & 0xFFFFu);
  const uint16_t year = static_cast<uint16_t>(1980u + (date >> 9));
  const uint8_t month = static_cast<uint8_t>((date >> 5) & 0x0Fu);
  const uint8_t day = static_cast<uint8_t>(date & 0x1Fu);
  if (year < 2020) return false;
  if (month == 1 && day == 1 && (time == 0 || time == 0x0800u)) return false;
  return true;
}
}  // namespace

// ---------------------------------------------------------------------------
// Lifecycle

void HomeActivity::onEnter() {
  // One lock across the scan: the render task must not draw half-built lists,
  // and the card walk needs the SD bus to itself.
  RenderLock lock(*this);
  Activity::onEnter();

  const unsigned long started = millis();
  scanCard();
  log.load();
  linkLog();
  importRecentBooks();
  importLegacyProgress();
  rebuildVisible();
  currentPage = std::min(currentPage, pageCount() - 1);
  fillPageInfo();
  LOG_INF(TAG, "%u items, %u shown, %lu ms", static_cast<unsigned>(items.size()), static_cast<unsigned>(visible.size()),
          millis() - started);
  requestUpdate();
}

void HomeActivity::loop() {
  if (popup.handleInput(mappedInput, [this] { requestUpdate(); })) return;

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up && currentPage + 1 < pageCount()) {
    showPage(currentPage + 1);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down && currentPage > 0) {
    showPage(currentPage - 1);
    return;
  }

  for (int i = 0; i < ICON_COUNT; ++i) {
    const Rect r = iconRect(static_cast<Icon>(i));
    if (!mappedInput.wasTapInRect(r.x, r.y, r.width, r.height)) continue;
    switch (static_cast<Icon>(i)) {
      case Icon::Bookmarks:
        activityManager.goToHighlights();
        break;
      case Icon::Search:
        activityManager.goToLibrary(true);
        break;
      case Icon::Settings:
        activityManager.goToSettings();
        break;
      case Icon::More:
        activityManager.goToHomeMore();
        break;
    }
    return;
  }

  Rect tabs[KIND_TABS];
  for (int row = 0; row < 2; ++row) {
    const int count = row == 0 ? STATUS_TABS : KIND_TABS;
    tabRects(row, tabs, count);
    for (int i = 0; i < count; ++i) {
      if (!mappedInput.wasTapInRect(tabs[i].x, tabs[i].y, tabs[i].width, tabs[i].height)) continue;
      int& state = row == 0 ? currentTab : currentKind;
      if (state != i) {
        RenderLock lock(*this);
        state = i;
        selected = -1;
        rebuildVisible();
        currentPage = 0;
        fillPageInfo();
      }
      requestUpdate();
      return;
    }
  }

  int longX = 0;
  int longY = 0;
  if (mappedInput.wasScreenLongPress(longX, longY)) {
    const int top = listTop();
    const int count = rowsOnPage();
    if (longY >= top && longY < top + count * ROW_H) {
      const int row = (longY - top) / ROW_H;
      selected = row;
      showRowMenu(pageStart() + row);
      return;
    }
  }

  int row = -1;
  const auto touch = mappedInput.rowTouch(row, listTop(), ROW_H, rowsOnPage(), 0, INT32_MAX, ROW_H);
  if (touch == MappedInputManager::RowTouch::Down) {
    if (selected != row) {
      selected = row;
      requestUpdate();
    }
    return;
  }
  if (touch == MappedInputManager::RowTouch::Tap) {
    openItem(pageStart() + row);
    return;
  }

  const int total = static_cast<int>(visible.size());
  if (total > 0) {
    const auto step = [this, total](const int delta) {
      const int current = selected < 0 ? (delta > 0 ? -1 : 0) : pageStart() + selected;
      const int next = (current + delta + total) % total;
      showPage(next / rowsPerPage(), next % rowsPerPage());
    };
    buttonNavigator.onNext([&step] { step(1); });
    buttonNavigator.onPrevious([&step] { step(-1); });
  }

  if (selected >= 0 && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, 700)) {
    showRowMenu(pageStart() + selected);
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && selected >= 0) {
    openItem(pageStart() + selected);
    return;
  }

  // Physical Back is otherwise unused here: reopen the most recent book.
  // Touch Back swipe is a no-op at the root Home screen.
  if (!mappedInput.wasBackGesture() && mappedInput.wasReleased(MappedInputManager::Button::Back)) openLastBook();
}

void HomeActivity::openLastBook() {
  const auto& recent = RECENT_BOOKS.getBooks();
  if (!recent.empty() && !RecentBooksStore::isMissing(recent.front())) {
    activityManager.goToReader(recent.front().path);
  }
}

// The top bar's icons sit in the status-bar band; taps elsewhere in it (clock,
// battery) still open the light panel.
bool HomeActivity::ownsStatusBarTap(const int x, const int y) const {
  for (int i = 0; i < ICON_COUNT; ++i) {
    const Rect r = iconRect(static_cast<Icon>(i));
    if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) return true;
  }
  return false;
}

void HomeActivity::render(RenderLock&&) {
  if (popup.processRender(renderer, mappedInput)) return;
  renderer.clearScreen();
  drawTopBar();
  drawTabs();
  drawList();
  renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  firstRenderDone = true;
}

// ---------------------------------------------------------------------------
// Card scan

void HomeActivity::scanCard() {
  items.clear();
  items.reserve(ITEMS_RESERVE);
  paths.clear();
  paths.reserve(PATHS_RESERVE);
  scanSeq = 0;
  scanFolder(POSTS_DIR, Kind::Post);
  scanFolder(ARTICLES_DIR, Kind::Article);
  applyArticleOrder();
  walk("/", 0);
  applyAddedOrder();
}

void HomeActivity::scanFolder(const char* folder, const Kind kind) {
  HalFile dir = Storage.open(folder);
  if (!dir || !dir.isDirectory()) return;
  dir.rewindDirectory();
  for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (entry.isDirectory()) continue;
    nameBuf[0] = '\0';
    entry.getName(nameBuf, NAME_BUF);
    if (nameBuf[0] == '.' || !FsHelpers::hasEpubExtension(std::string_view{nameBuf})) continue;
    Item item;
    item.path = addPath(folder, nameBuf);
    item.size = static_cast<uint32_t>(entry.fileSize());
    item.fileTime = std::max(entry.creationTime(), entry.modificationTime());
    item.dirSeq = ++scanSeq;
    item.kind = kind;
    items.push_back(item);
  }
}

uint32_t HomeActivity::addPath(const std::string_view folder, const char* name) {
  const auto offset = static_cast<uint32_t>(paths.size());
  paths.append(folder.data(), folder.size());
  if (folder.empty() || folder.back() != '/') paths.push_back('/');
  paths.append(name);
  paths.push_back('\0');
  return offset;
}

// Books and documents anywhere else on the card. Subfolders are visited after
// the parent's handle is closed, so at most one directory is open at a time.
void HomeActivity::walk(const std::string& folder, const int depth) {
  std::vector<std::string> subfolders;
  {
    HalFile dir = Storage.open(folder.c_str());
    if (!dir || !dir.isDirectory()) return;
    dir.rewindDirectory();
    for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      nameBuf[0] = '\0';
      entry.getName(nameBuf, NAME_BUF);
      if (nameBuf[0] == '\0' || nameBuf[0] == '.' || strcmp(nameBuf, "System Volume Information") == 0) continue;
      if (entry.isDirectory()) {
        // Posts and articles were listed by scanFolder().
        if (depth == 0 && strcasecmp(nameBuf, ARTICLES_ROOT) == 0) continue;
        if (depth < MAX_DEPTH) subfolders.push_back((folder == "/" ? folder : folder + "/") + nameBuf);
        continue;
      }
      const std::string_view name{nameBuf};
      Kind kind;
      if (FsHelpers::hasEpubExtension(name) || FsHelpers::hasXtcExtension(name)) {
        kind = Kind::Book;
      } else if (FsHelpers::hasPdfExtension(name) || FsHelpers::hasTxtExtension(name) ||
                 FsHelpers::hasMarkdownExtension(name)) {
        kind = Kind::Document;
      } else {
        continue;
      }
      Item item;
      item.path = addPath(folder, nameBuf);
      item.size = static_cast<uint32_t>(entry.fileSize());
      item.fileTime = std::max(entry.creationTime(), entry.modificationTime());
      item.arrival = item.fileTime;
      item.dirSeq = ++scanSeq;
      item.kind = kind;
      items.push_back(item);
    }
  }
  for (const auto& sub : subfolders) walk(sub, depth + 1);
}

// Posts and articles rank by their line in the download log: later = newer.
void HomeActivity::applyArticleOrder() {
  HalFile f;
  if (!Storage.openFileForRead(TAG, ORDER_PATH, f)) return;
  constexpr size_t CHUNK = 512;
  auto chunk = makeUniqueNoThrow<char[]>(CHUNK);
  if (!chunk) {
    LOG_ERR(TAG, "OOM: order chunk");
    return;
  }
  // Only posts and articles are listed at this point.
  std::vector<uint32_t> hashes;
  hashes.reserve(items.size());
  for (const auto& item : items) hashes.push_back(pathHash(pathOf(item)));

  std::string line;
  line.reserve(NAME_BUF);
  uint32_t lineNo = 0;
  const auto takeLine = [&] {
    ++lineNo;
    const uint32_t h = pathHash(line.c_str());
    for (size_t i = 0; i < items.size(); ++i) {
      if (hashes[i] == h && line == pathOf(items[i])) {
        items[i].arrival = lineNo;
        break;
      }
    }
    line.clear();
  };
  for (int n = f.read(chunk.get(), CHUNK); n > 0; n = f.read(chunk.get(), CHUNK)) {
    for (int i = 0; i < n; ++i) {
      if (chunk[i] == '\n') {
        takeLine();
      } else if (line.size() < NAME_BUF) {
        line.push_back(chunk[i]);
      }
    }
  }
  if (!line.empty()) takeLine();
}

// Persistent chronological upload/arrival order across all kinds. Existing
// paths keep their line number in ADDED_ORDER_PATH; newly discovered files are
// sorted oldest-first and appended so the latest uploads always rise to the top.
void HomeActivity::applyAddedOrder() {
  if (items.empty()) return;

  std::vector<uint32_t> hashes;
  hashes.reserve(items.size());
  for (const auto& item : items) hashes.push_back(pathHash(pathOf(item)));

  uint32_t maxSeq = 0;
  {
    HalFile f;
    if (Storage.openFileForRead(TAG, ADDED_ORDER_PATH, f)) {
      constexpr size_t CHUNK = 512;
      auto chunk = makeUniqueNoThrow<char[]>(CHUNK);
      if (chunk) {
        std::string line;
        line.reserve(NAME_BUF);
        const auto takeLine = [&] {
          ++maxSeq;
          if (!line.empty()) {
            const uint32_t h = pathHash(line.c_str());
            for (size_t i = 0; i < items.size(); ++i) {
              if (hashes[i] == h && line == pathOf(items[i])) {
                items[i].addedSeq = maxSeq;
                break;
              }
            }
          }
          line.clear();
        };
        for (int n = f.read(chunk.get(), CHUNK); n > 0; n = f.read(chunk.get(), CHUNK)) {
          for (int i = 0; i < n; ++i) {
            if (chunk[i] == '\n') {
              takeLine();
            } else if (line.size() < NAME_BUF) {
              line.push_back(chunk[i]);
            }
          }
        }
        if (!line.empty()) takeLine();
      } else {
        LOG_ERR(TAG, "OOM: added order chunk");
      }
    }
  }

  std::vector<size_t> unseen;
  for (size_t i = 0; i < items.size(); ++i) {
    if (items[i].addedSeq == 0) unseen.push_back(i);
  }
  if (unseen.empty()) return;

  const bool initialSeed = (maxSeq == 0);
  std::sort(unseen.begin(), unseen.end(), [this, initialSeed](const size_t a, const size_t b) {
    const Item& ia = items[a];
    const Item& ib = items[b];
    if (initialSeed) {
      // Initial migration: preserve legacy FAT directory order for books/docs
      // (older Wi-Fi uploads lacked real timestamps) and articles_order.txt for
      // synced articles/posts.
      const int ga = newGroup(static_cast<uint8_t>(ia.kind));
      const int gb = newGroup(static_cast<uint8_t>(ib.kind));
      if (ga != gb) return ga > gb;  // books/docs first, then synced articles/posts
      if (ga == 0 && ia.arrival != ib.arrival) return ia.arrival < ib.arrival;
      if (ia.dirSeq != ib.dirSeq) return ia.dirSeq < ib.dirSeq;
      return strcmp(pathOf(ia), pathOf(ib)) < 0;
    }

    // Incremental additions: real RTC/USB timestamps order across all kinds,
    // with download log and directory order breaking ties in the same batch.
    const uint32_t ta = isRealFatTime(ia.fileTime) ? ia.fileTime : 0;
    const uint32_t tb = isRealFatTime(ib.fileTime) ? ib.fileTime : 0;
    if (ta != tb) return ta < tb;
    const bool aArticle = newGroup(static_cast<uint8_t>(ia.kind)) == 0;
    const bool bArticle = newGroup(static_cast<uint8_t>(ib.kind)) == 0;
    if (aArticle && bArticle && ia.arrival != ib.arrival) return ia.arrival < ib.arrival;
    if (ia.dirSeq != ib.dirSeq) return ia.dirSeq < ib.dirSeq;
    return strcmp(pathOf(ia), pathOf(ib)) < 0;
  });

  Storage.ensureDirectoryExists(CACHE_DIR);
  HalFile out = Storage.open(ADDED_ORDER_PATH, O_WRONLY | O_CREAT | O_APPEND);
  for (const size_t idx : unseen) {
    items[idx].addedSeq = ++maxSeq;
    if (out) {
      const char* p = pathOf(items[idx]);
      out.write(p, strlen(p));
      out.write("\n", 1);
    }
  }
  if (!out) LOG_ERR(TAG, "Cannot record added order");
}

void HomeActivity::linkLog() {
  std::vector<uint32_t> hashes;
  hashes.reserve(log.entries.size());
  for (const auto& e : log.entries) hashes.push_back(pathHash(log.path(e)));
  for (auto& item : items) {
    item.logIndex = -1;
    const char* path = pathOf(item);
    const uint32_t h = pathHash(path);
    for (size_t i = 0; i < hashes.size(); ++i) {
      if (hashes[i] == h && strcmp(log.path(log.entries[i]), path) == 0) {
        item.logIndex = static_cast<int16_t>(i);
        break;
      }
    }
  }
}

// Books opened before the reading log existed: carry over their position so
// they show as in progress, ordered as the recent list had them.
void HomeActivity::importRecentBooks() {
  const auto& recent = RECENT_BOOKS.getBooks();
  bool changed = false;
  for (auto it = recent.rbegin(); it != recent.rend(); ++it) {
    auto found = std::find_if(items.begin(), items.end(), [&](const Item& i) { return it->path == pathOf(i); });
    if (found == items.end() || found->logIndex >= 0) continue;
    found->logIndex = static_cast<int16_t>(log.upsert(pathOf(*found)));
    ReadingEntry& e = log.entries[found->logIndex];
    log.setTitle(e, it->title);
    log.setAuthor(e, it->author);
    e.opened = ++log.seq;
    lookUpInfo(*found, e);
    if (e.percent < 0) e.percent = 0;
    changed = true;
  }
  if (changed && !log.save()) LOG_ERR(TAG, "Failed to save reading log");
}

// Every other EPUB read before the log existed, found once by its cache folder
// (/.crosspoint/epub_<hash of path>) holding a progress.bin. Their open times
// are unknown, so they sort after books opened since, as "read earlier".
void HomeActivity::importLegacyProgress() {
  if (log.legacyScanned) return;
  std::vector<size_t> cached;
  cached.reserve(128);
  {
    HalFile dir = Storage.open(CACHE_DIR);
    if (dir && dir.isDirectory()) {
      dir.rewindDirectory();
      for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        nameBuf[0] = '\0';
        entry.getName(nameBuf, NAME_BUF);
        if (entry.isDirectory() && strncmp(nameBuf, "epub_", 5) == 0)
          cached.push_back(strtoul(nameBuf + 5, nullptr, 10));
      }
    }
  }
  std::sort(cached.begin(), cached.end());

  bool popupShown = false;
  for (auto& item : items) {
    const char* path = pathOf(item);
    if (!FsHelpers::hasEpubExtension(std::string_view{path})) continue;
    if (item.logIndex >= 0 && log.entries[item.logIndex].percent >= 0) continue;
    const std::string key(path);
    const size_t hash = std::hash<std::string>{}(key);
    if (!std::binary_search(cached.begin(), cached.end(), hash)) continue;
    snprintf(nameBuf, NAME_BUF, "%s/epub_%lu/progress.bin", CACHE_DIR, static_cast<unsigned long>(hash));
    if (!Storage.exists(nameBuf)) continue;
    if (!popupShown) {
      lowerPopup(renderer, tr(STR_LOADING_POPUP));
      popupShown = true;
    }
    if (item.logIndex < 0) item.logIndex = static_cast<int16_t>(log.upsert(path));
    ReadingEntry& e = log.entries[item.logIndex];
    lookUpInfo(item, e);
    if (e.percent < 0) e.percent = 0;
  }
  log.legacyScanned = true;
  if (!log.save()) LOG_ERR(TAG, "Failed to save reading log");
}

// ---------------------------------------------------------------------------
// List state

const ReadingEntry* HomeActivity::entryFor(const Item& item) const {
  return item.logIndex >= 0 ? &log.entries[item.logIndex] : nullptr;
}

void HomeActivity::rebuildVisible() {
  visible.clear();
  visible.reserve(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    const Item& item = items[i];
    if (currentTab != 2) {
      const ReadingEntry* e = entryFor(item);
      const bool finished = e && e->finished;
      if (finished != (currentTab == 1)) continue;
    }
    if (currentKind != 0 && item.kind != TAB_KINDS[currentKind - 1]) continue;
    visible.push_back(static_cast<uint16_t>(i));
  }
  if (currentTab == 2) {
    // Chronological upload/arrival order: latest added on top, oldest at the end.
    std::sort(visible.begin(), visible.end(), [this](const uint16_t a, const uint16_t b) {
      const Item& ia = items[a];
      const Item& ib = items[b];
      if (ia.addedSeq != ib.addedSeq) return ia.addedSeq > ib.addedSeq;
      if (ia.fileTime != ib.fileTime) return ia.fileTime > ib.fileTime;
      return strcmp(pathOf(ia), pathOf(ib)) < 0;
    });
    return;
  }
  // By when you last opened them, most recent first. Items read before the log
  // existed (open time unknown) follow, then never-opened ones, newest first.
  std::sort(visible.begin(), visible.end(), [this](const uint16_t a, const uint16_t b) {
    const Item& ia = items[a];
    const Item& ib = items[b];
    const ReadingEntry* ea = entryFor(ia);
    const ReadingEntry* eb = entryFor(ib);
    const auto tier = [](const ReadingEntry* e) { return !e || e->percent < 0 ? 0 : (e->opened > 0 ? 2 : 1); };
    const int ta = tier(ea);
    const int tb = tier(eb);
    if (ta != tb) return ta > tb;
    if (ta == 2 && ea->opened != eb->opened) return ea->opened > eb->opened;
    const int ga = newGroup(static_cast<uint8_t>(ia.kind));
    const int gb = newGroup(static_cast<uint8_t>(ib.kind));
    if (ga != gb) return ga < gb;
    if (ia.arrival != ib.arrival) return ia.arrival > ib.arrival;
    return strcmp(pathOf(ia), pathOf(ib)) < 0;
  });
}

int HomeActivity::listTop() const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  return safe.y + TOP_BAR_H + 2 * TAB_H;
}

int HomeActivity::rowsPerPage() const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  return std::max(1, (safe.y + safe.height - listTop() - FOOTER_H) / ROW_H);
}

int HomeActivity::pageCount() const {
  const int perPage = rowsPerPage();
  return std::max(1, (static_cast<int>(visible.size()) + perPage - 1) / perPage);
}

int HomeActivity::pageStart() const { return currentPage * rowsPerPage(); }

int HomeActivity::rowsOnPage() const {
  return std::max(0, std::min(rowsPerPage(), static_cast<int>(visible.size()) - pageStart()));
}

void HomeActivity::showPage(const int page, const int selectRow) {
  {
    RenderLock lock(*this);
    if (page != currentPage) {
      currentPage = page;
      fillPageInfo();
    }
    selected = selectRow;
  }
  requestUpdate();
}

void HomeActivity::openItem(const int visibleIndex) {
  if (visibleIndex < 0 || visibleIndex >= static_cast<int>(visible.size())) return;
  activityManager.goToReader(pathOf(items[visible[visibleIndex]]));
}

void HomeActivity::showRowMenu(const int visibleIndex) {
  if (visibleIndex < 0 || visibleIndex >= static_cast<int>(visible.size())) return;
  const int itemIndex = visible[visibleIndex];
  const Item& item = items[itemIndex];
  const ReadingEntry* e = entryFor(item);
  const bool isFinished = e && e->finished;
  const bool isOpened = e && e->percent >= 0;

  char titleBuf[160];
  const char* rawTitle = e ? log.title(*e) : "";
  if (rawTitle[0] == '\0') {
    displayStem(pathOf(item), titleBuf, sizeof(titleBuf));
    rawTitle = titleBuf;
  }
  lowerCopy(rawTitle, titleBuf, sizeof(titleBuf));

  char opt0[48];
  char opt1[48];
  char opt2[48];
  char opt3[48];
  const char* options[4] = {};
  int optCount = 0;

  enum class Action : uint8_t { Unread, ToReading, Finished, Delete, Cancel };
  Action actions[4] = {};

  if (isFinished) {
    lowerCopy(tr(STR_MARK_AS_UNREAD), opt0, sizeof(opt0));
    lowerCopy(tr(STR_MOVE_TO_READING), opt1, sizeof(opt1));
    lowerCopy(tr(STR_DELETE), opt2, sizeof(opt2));
    lowerCopy(tr(STR_CANCEL), opt3, sizeof(opt3));
    options[0] = opt0;
    actions[0] = Action::Unread;
    options[1] = opt1;
    actions[1] = Action::ToReading;
    options[2] = opt2;
    actions[2] = Action::Delete;
    options[3] = opt3;
    actions[3] = Action::Cancel;
    optCount = 4;
  } else if (isOpened) {
    lowerCopy(tr(STR_MARK_AS_UNREAD), opt0, sizeof(opt0));
    lowerCopy(tr(STR_MARK_AS_FINISHED), opt1, sizeof(opt1));
    lowerCopy(tr(STR_DELETE), opt2, sizeof(opt2));
    lowerCopy(tr(STR_CANCEL), opt3, sizeof(opt3));
    options[0] = opt0;
    actions[0] = Action::Unread;
    options[1] = opt1;
    actions[1] = Action::Finished;
    options[2] = opt2;
    actions[2] = Action::Delete;
    options[3] = opt3;
    actions[3] = Action::Cancel;
    optCount = 4;
  } else {
    lowerCopy(tr(STR_MARK_AS_FINISHED), opt0, sizeof(opt0));
    lowerCopy(tr(STR_DELETE), opt1, sizeof(opt1));
    lowerCopy(tr(STR_CANCEL), opt2, sizeof(opt2));
    options[0] = opt0;
    actions[0] = Action::Finished;
    options[1] = opt1;
    actions[1] = Action::Delete;
    options[2] = opt2;
    actions[2] = Action::Cancel;
    optCount = 3;
  }

  const std::string title = titleBuf;
  popup.show(titleBuf, options, optCount, 0, [this, itemIndex, actions, optCount, title](const int choice) {
    if (choice < 0 || choice >= optCount) return;
    switch (actions[choice]) {
      case Action::Unread:
        markItemUnread(itemIndex);
        break;
      case Action::ToReading:
        moveItemToReading(itemIndex);
        break;
      case Action::Finished:
        markItemFinished(itemIndex);
        break;
      case Action::Delete:
        promptDeleteItem(itemIndex, title);
        break;
      case Action::Cancel:
        break;
    }
  });
  requestUpdate();
}

void HomeActivity::markItemUnread(const int itemIndex) {
  if (itemIndex < 0 || itemIndex >= static_cast<int>(items.size())) return;
  Item& item = items[itemIndex];
  const std::string path = pathOf(item);

  clearBookProgress(path);
  RECENT_BOOKS.removeByPath(path);
  if (APP_STATE.openEpubPath == path) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }

  {
    RenderLock lock(*this);
    if (item.logIndex < 0) item.logIndex = static_cast<int16_t>(log.upsert(path));
    ReadingEntry& e = log.entries[item.logIndex];
    e.percent = -1;
    e.finished = false;
    e.opened = 0;
    if (!log.save()) LOG_ERR(TAG, "Failed to save reading log");
    rebuildVisible();
    currentPage = std::min(currentPage, pageCount() - 1);
    selected = -1;
    fillPageInfo();
  }
}

void HomeActivity::moveItemToReading(const int itemIndex) {
  if (itemIndex < 0 || itemIndex >= static_cast<int>(items.size())) return;
  Item& item = items[itemIndex];
  const std::string path = pathOf(item);
  const ReadingEntry* existing = entryFor(item);
  const bool wasAtEnd = existing && existing->percent >= 100;
  if (wasAtEnd) {
    // Clearing progress.bin prevents reopening straight back onto the end-of-book screen.
    clearBookProgress(path);
  }

  {
    RenderLock lock(*this);
    if (item.logIndex < 0) item.logIndex = static_cast<int16_t>(log.upsert(path));
    ReadingEntry& e = log.entries[item.logIndex];
    e.finished = false;
    if (e.percent >= 100) e.percent = 0;
    if (!log.save()) LOG_ERR(TAG, "Failed to save reading log");
    rebuildVisible();
    currentPage = std::min(currentPage, pageCount() - 1);
    selected = -1;
    fillPageInfo();
  }
}

void HomeActivity::markItemFinished(const int itemIndex) {
  if (itemIndex < 0 || itemIndex >= static_cast<int>(items.size())) return;
  Item& item = items[itemIndex];
  const std::string path = pathOf(item);

  {
    RenderLock lock(*this);
    if (item.logIndex < 0) item.logIndex = static_cast<int16_t>(log.upsert(path));
    ReadingEntry& e = log.entries[item.logIndex];
    e.finished = true;
    e.percent = 100;
    e.opened = ++log.seq;
    if (!log.save()) LOG_ERR(TAG, "Failed to save reading log");
    rebuildVisible();
    currentPage = std::min(currentPage, pageCount() - 1);
    selected = -1;
    fillPageInfo();
  }
}

void HomeActivity::promptDeleteItem(const int itemIndex, const std::string& title) {
  if (itemIndex < 0 || itemIndex >= static_cast<int>(items.size())) return;
  const std::string path = pathOf(items[itemIndex]);
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE) + std::string("? "), title);
  if (!confirmation) {
    LOG_ERR(TAG, "OOM: delete confirmation");
    return;
  }
  startActivityForResult(std::move(confirmation), [this, path](const ActivityResult& result) {
    // No row stays selected, so a button release left over from the dialog cannot open one.
    selected = -1;
    if (!result.isCancelled) deleteItem(path);
    requestUpdate(true);
  });
}

// Removes the file, its cache and its reading-log line. Synced articles stay
// listed in articles_synced.txt, so Get New does not download them again.
void HomeActivity::deleteItem(const std::string& path) {
  RenderLock lock(*this);
  const auto found =
      std::find_if(items.begin(), items.end(), [this, &path](const Item& item) { return path == pathOf(item); });
  if (found == items.end()) return;
  const bool inLibrary = found->kind == Kind::Book || found->kind == Kind::Document;

  LOG_INF(TAG, "Deleting %s", path.c_str());
  clearBookCache(path);
  if (!Storage.remove(path.c_str())) {
    LOG_ERR(TAG, "Cannot delete %s", path.c_str());
    return;
  }
  RECENT_BOOKS.removeByPath(path);
  if (APP_STATE.openEpubPath == path) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }
  if (inLibrary) library::markLibraryIndexDirty();

  const int logIndex = log.find(path);
  if (logIndex >= 0) {
    log.entries.erase(log.entries.begin() + logIndex);
    if (!log.save()) LOG_ERR(TAG, "Failed to save reading log");
  }
  items.erase(found);
  linkLog();
  rebuildVisible();
  currentPage = std::min(currentPage, pageCount() - 1);
  fillPageInfo();
}

// Title, author and reading time for the rows about to be shown, looked up
// once per file and kept in the log. Called with the render lock held.
void HomeActivity::fillPageInfo() {
  const int start = pageStart();
  const int end = start + rowsOnPage();
  int missing = 0;
  for (int v = start; v < end; ++v) {
    const ReadingEntry* e = entryFor(items[visible[v]]);
    if (!e || !e->infoDone || e->fileSize != items[visible[v]].size) ++missing;
  }
  if (missing == 0) return;

  if (missing > 2) lowerPopup(renderer, tr(STR_LOADING_POPUP));
  for (int v = start; v < end; ++v) {
    Item& item = items[visible[v]];
    const ReadingEntry* existing = entryFor(item);
    if (existing && existing->infoDone && existing->fileSize == item.size) continue;
    if (item.logIndex < 0) item.logIndex = static_cast<int16_t>(log.upsert(pathOf(item)));
    lookUpInfo(item, log.entries[item.logIndex]);
  }
  if (!log.save()) LOG_ERR(TAG, "Failed to save reading log");
}

void HomeActivity::lookUpInfo(const Item& item, ReadingEntry& entry) {
  const std::string path = pathOf(item);
  uint32_t minutes = 0;
  if (FsHelpers::hasEpubExtension(path)) {
    Epub epub(path, CACHE_DIR);
    std::string title;
    std::string author;
    if (epub.loadMetadata(title, author)) {
      if (!title.empty()) log.setTitle(entry, title);
      if (!author.empty()) log.setAuthor(entry, author);
    }
    uint32_t htmlBytes = 0;
    ZipFile zip(path);
    zip.enumerateFileEntries([&htmlBytes](const std::string_view name, uint32_t, const uint32_t compressedSize) {
      if (endsWithNoCase(name, ".html") || endsWithNoCase(name, ".xhtml") || endsWithNoCase(name, ".htm")) {
        htmlBytes += compressedSize;
      }
    });
    minutes = htmlBytes / EPUB_COMPRESSED_BYTES_PER_MINUTE;

    // Opened before the reading log existed: read the saved position.
    HalFile f;
    if (entry.percent < 0 && Storage.openFileForRead(TAG, epub.getCachePath() + "/progress.bin", f)) {
      uint8_t data[10];
      const int n = f.read(data, sizeof(data));
      entry.percent = 0;
      if (n >= 4 && epub.load(false, true)) {
        const int spine = data[0] | (data[1] << 8);
        int page = data[2] | (data[3] << 8);
        if (page == 0xFFFF) page = 0;
        const int pages = n >= 6 ? (data[4] | (data[5] << 8)) : 0;
        if (spine >= epub.getSpineItemsCount()) {
          entry.percent = 100;
        } else {
          const float chapter = pages > 0 ? static_cast<float>(page) / static_cast<float>(pages) : 0.0f;
          entry.percent = static_cast<int8_t>(
              std::clamp(static_cast<int>(epub.calculateProgress(spine, chapter) * 100.0f + 0.5f), 0, 100));
        }
      }
    }
  } else if (FsHelpers::hasPdfExtension(path)) {
    const Pdf pdf(path, CACHE_DIR);
    HalFile text = Storage.open(pdf.getTextPath().c_str());
    if (text) minutes = static_cast<uint32_t>(text.fileSize()) / TEXT_BYTES_PER_MINUTE;
  } else if (FsHelpers::hasTxtExtension(path) || FsHelpers::hasMarkdownExtension(path)) {
    minutes = item.size / TEXT_BYTES_PER_MINUTE;
  }
  entry.minutes = static_cast<uint16_t>(std::min<uint32_t>(minutes, UINT16_MAX));
  entry.fileSize = item.size;
  entry.infoDone = true;
}

// ---------------------------------------------------------------------------
// Layout

Rect HomeActivity::iconRect(const Icon icon) const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const int right = safe.x + safe.width - SIDE_PAD + 12;
  const int slot = static_cast<int>(icon);
  return Rect{right - ICON_SLOT_W * (ICON_COUNT - slot), safe.y, ICON_SLOT_W, TOP_BAR_H};
}

const char* HomeActivity::tabLabel(const int row, const int index) {
  if (row == 0) {
    if (index == 0) return tr(STR_HOME_READING);
    if (index == 1) return tr(STR_HOME_FINISHED);
    return tr(STR_HOME_NEW);
  }
  if (index == 0) return tr(STR_HOME_ALL);
  switch (TAB_KINDS[index - 1]) {
    case Kind::Book:
      return tr(STR_HOME_BOOKS);
    case Kind::Article:
      return tr(STR_ARTICLES);
    case Kind::Post:
      return tr(STR_HOME_TWITTER);
    case Kind::Document:
      return tr(STR_HOME_OTHERS);
  }
  return "";
}

// Tabs hug their labels; the second row tightens its padding to fit the width.
void HomeActivity::tabRects(const int row, Rect* out, const int count) const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  int textTotal = 0;
  char label[32];
  for (int i = 0; i < count; ++i) {
    lowerCopy(tabLabel(row, i), label, sizeof(label));
    textTotal += renderer.getTextWidth(UI_12_FONT_ID, label);
  }
  const int pad = std::clamp((safe.width - textTotal) / (2 * count), TAB_PAD_MIN, TAB_PAD_MAX);
  int x = safe.x;
  const int y = safe.y + TOP_BAR_H + row * TAB_H;
  for (int i = 0; i < count; ++i) {
    lowerCopy(tabLabel(row, i), label, sizeof(label));
    const int w = renderer.getTextWidth(UI_12_FONT_ID, label) + 2 * pad;
    out[i] = Rect{x, y, w, TAB_H};
    x += w;
  }
}

// ---------------------------------------------------------------------------
// Drawing

void HomeActivity::drawTopBar() const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const auto& metrics = UITheme::getInstance().getMetrics();
  int x = safe.x + SIDE_PAD;
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);

  char clock[12];
  if (halClock.isAvailable() && halClock.formatTime(clock, sizeof(clock), SETTINGS.clockFormat == 1)) {
    lowerCopy(clock, clock, sizeof(clock));
    renderer.drawText(UI_12_FONT_ID, x, safe.y + (TOP_BAR_H - lineH) / 2, clock);
    x += renderer.getTextWidth(UI_12_FONT_ID, clock) + 14;
  }
  const bool showPercent = SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS;
  GUI.drawBatteryLeft(renderer, Rect{x, safe.y + (TOP_BAR_H - 20) / 2, metrics.batteryWidth, metrics.batteryHeight},
                      showPercent);

  for (int i = 0; i < ICON_COUNT; ++i) drawIcon(static_cast<Icon>(i));
}

// Line-drawn glyphs, ~28 px, centred in their touch slot.
void HomeActivity::drawIcon(const Icon icon) const {
  const Rect r = iconRect(icon);
  const int cx = r.x + r.width / 2;
  const int cy = r.y + r.height / 2;
  switch (icon) {
    case Icon::Bookmarks:  // bookmark ribbon
      renderer.fillRect(cx - 8, cy - 12, 17, 2, true);
      renderer.fillRect(cx - 8, cy - 12, 2, 24, true);
      renderer.fillRect(cx + 7, cy - 12, 2, 24, true);
      renderer.drawLine(cx - 7, cy + 10, cx, cy + 3, 2, true);
      renderer.drawLine(cx, cy + 3, cx + 7, cy + 10, 2, true);
      break;
    case Icon::Search:
      renderer.drawRoundedRect(cx - 12, cy - 12, 19, 19, 2, 9, true);
      renderer.drawLine(cx + 4, cy + 4, cx + 12, cy + 12, 3, true);
      break;
    case Icon::Settings:  // vertical sliders
      for (int i = 0; i < 3; ++i) {
        const int lx = cx - 10 + i * 10;
        renderer.fillRect(lx, cy - 12, 2, 25, true);
        const int knob = (i == 0) ? cy + 5 : (i == 1 ? cy - 6 : cy + 1);
        renderer.fillRect(lx - 4, knob - 1, 10, 3, true);
      }
      break;
    case Icon::More:  // plus
      renderer.fillRect(cx - 12, cy - 1, 25, 3, true);
      renderer.fillRect(cx - 1, cy - 12, 3, 25, true);
      break;
  }
}

void HomeActivity::drawTabs() const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const int lineH = renderer.getLineHeight(UI_12_FONT_ID);
  Rect tabs[KIND_TABS];
  for (int row = 0; row < 2; ++row) {
    const int count = row == 0 ? STATUS_TABS : KIND_TABS;
    const int active = row == 0 ? currentTab : currentKind;
    tabRects(row, tabs, count);
    for (int i = 0; i < count; ++i) {
      const Rect& t = tabs[i];
      const bool on = i == active;
      if (on) {
        renderer.fillRect(t.x, t.y, t.width, t.height, true);
      } else {
        // 2 px white seam between neighbouring grey tabs.
        renderer.fillRectDither(t.x, t.y, t.width - 2, t.height, Color::LightGray);
      }
      char label[32];
      lowerCopy(tabLabel(row, i), label, sizeof(label));
      const int textW = renderer.getTextWidth(UI_12_FONT_ID, label);
      renderer.drawText(UI_12_FONT_ID, t.x + (t.width - textW) / 2, t.y + (t.height - lineH) / 2, label, !on);
    }
    const int bottom = safe.y + TOP_BAR_H + (row + 1) * TAB_H - 1;
    renderer.fillRectDither(safe.x, bottom, safe.width, 1, Color::DarkGray);
  }
}

void HomeActivity::drawList() const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const int top = listTop();
  if (visible.empty()) {
    char empty[48];
    lowerCopy(tr(STR_HOME_EMPTY), empty, sizeof(empty));
    UITheme::drawCenteredText(renderer, safe, UI_12_FONT_ID, top + 3 * ROW_H, empty);
    return;
  }
  const int start = pageStart();
  const int count = rowsOnPage();
  for (int r = 0; r < count; ++r) {
    drawRow(items[visible[start + r]], top + r * ROW_H, r == selected);
  }
  const int pages = pageCount();
  if (pages > 1) {
    char pageText[16];
    snprintf(pageText, sizeof(pageText), "%d / %d", currentPage + 1, pages);
    const int y = safe.y + safe.height - FOOTER_H + (FOOTER_H - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
    UITheme::drawCenteredText(renderer, safe, SMALL_FONT_ID, y, pageText);
  }
}

void HomeActivity::drawRow(const Item& item, const int y, const bool isSelected) const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const ReadingEntry* e = entryFor(item);
  const int statusX = safe.x + safe.width - STATUS_W;
  const int textX = safe.x + ROW_TEXT_X;
  const int textW = statusX - 12 - textX;
  const int titleH = renderer.getLineHeight(UI_12_FONT_ID);
  const int subH = renderer.getLineHeight(UI_10_FONT_ID);
  const int textTop = y + (ROW_H - titleH - subH - 2) / 2;

  renderer.fillRectDither(statusX, y, STATUS_W, ROW_H, Color::LightGray);
  if (isSelected) renderer.fillRect(safe.x, y, 6, ROW_H, true);
  renderer.drawIcon(BookIcon, safe.x + ROW_ICON_X, y + (ROW_H - 32) / 2, 32);

  // One buffer for the title, then the subtitle.
  char text[160];
  const char* title = e ? log.title(*e) : "";
  if (title[0] == '\0') {
    displayStem(pathOf(item), text, sizeof(text));
    title = text;
  }
  lowerCopy(title, text, sizeof(text));
  renderer.drawText(UI_12_FONT_ID, textX, textTop,
                    renderer.truncatedText(UI_12_FONT_ID, text, textW, EpdFontFamily::BOLD).c_str(), true,
                    EpdFontFamily::BOLD);

  // "Author · 3 hr 16 min" — time left at the current position.
  char timeText[32] = {};
  if (e && e->minutes > 0) {
    const int left = e->percent > 0 ? e->minutes * (100 - e->percent) / 100 : e->minutes;
    if (left >= 60) {
      snprintf(timeText, sizeof(timeText), tr(STR_HOME_HOURS_MINUTES), left / 60, left % 60);
    } else {
      snprintf(timeText, sizeof(timeText), tr(STR_HOME_MINUTES), std::max(1, left));
    }
  }
  const char* author = e ? log.author(*e) : "";
  snprintf(text, sizeof(text), "%s%s%s", author, (author[0] && timeText[0]) ? " \xC2\xB7 " : "", timeText);
  lowerCopy(text, text, sizeof(text));
  renderer.drawText(UI_10_FONT_ID, textX, textTop + titleH + 2,
                    renderer.truncatedText(UI_10_FONT_ID, text, textW).c_str());

  char status[8];
  if (!e || e->percent < 0) {
    lowerCopy(tr(STR_HOME_NEW), status, sizeof(status));
  } else {
    snprintf(status, sizeof(status), "%d%%", e->percent);
  }
  const int statusW = renderer.getTextWidth(UI_12_FONT_ID, status);
  renderer.drawText(UI_12_FONT_ID, statusX + (STATUS_W - statusW) / 2, y + (ROW_H - titleH) / 2, status);

  renderer.fillRectDither(safe.x, y + ROW_H - 1, statusX - safe.x, 1, Color::DarkGray);
}
