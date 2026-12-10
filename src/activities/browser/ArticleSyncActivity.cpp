#include "ArticleSyncActivity.h"

#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <numeric>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/HttpDownloader.h"
#include "util/BookCacheUtils.h"
#include "util/HighlightFile.h"
#include "util/ImportedHighlights.h"
#include "util/StringUtils.h"
#include "util/TextHash.h"
#include "util/UrlUtils.h"

namespace {
constexpr const char* TAG = "ARTSYNC";
constexpr const char* WEB_DIR = "/Articles/Web";
constexpr const char* X_DIR = "/Articles/X";
constexpr const char* SYNCED_PATH = "/.crosspoint/articles_synced.txt";
// Every downloaded article's path, one per line, oldest first.
constexpr const char* ORDER_PATH = "/.crosspoint/articles_order.txt";
constexpr const char* HIGHLIGHT_FEED_PATH = "/.crosspoint/reader-highlights.part";
// What the inbox has of each book's highlights: "<hash of the file> <book path>" lines.
constexpr const char* BACKED_UP_PATH = "/.crosspoint/highlights_backed_up.txt";
constexpr size_t HASH_DIGITS = 8;
constexpr size_t ORDER_CHUNK = 512;
constexpr size_t ORDER_LINE_MAX = 256;
constexpr const char* OPDS_SUFFIX = "/api/opds";
// Remembered ids beyond this are dropped oldest-first; the server keeps 300.
constexpr size_t MAX_SYNCED = 600;
constexpr size_t MAX_TITLE_BYTES = 80;
constexpr unsigned long PROGRESS_MIN_MS = 700;

std::string inboxUrl(const std::string& opdsUrl, const char* path) {
  std::string base = opdsUrl;
  const size_t query = base.find('?');
  if (query != std::string::npos) base.resize(query);
  while (!base.empty() && base.back() == '/') base.pop_back();
  base.resize(base.size() - strlen(OPDS_SUFFIX));
  return base + path;
}

bool isInboxUrl(const std::string& url) {
  std::string path = url.substr(0, url.find('?'));
  while (!path.empty() && path.back() == '/') path.pop_back();
  return path.size() > strlen(OPDS_SUFFIX) &&
         path.compare(path.size() - strlen(OPDS_SUFFIX), std::string::npos, OPDS_SUFFIX) == 0;
}
}  // namespace

bool ArticleSyncActivity::findInboxServer(OpdsServer& out) {
  for (const auto& s : OPDS_STORE.getServers()) {
    if (isInboxUrl(s.url)) {
      out = s;
      return true;
    }
  }
  return false;
}

void ArticleSyncActivity::sortNewestFirst(const std::string& folder, std::vector<std::string>& files) {
  std::string prefix = folder;
  while (prefix.size() > 1 && prefix.back() == '/') prefix.pop_back();
  if (prefix != WEB_DIR && prefix != X_DIR) return;
  prefix += '/';

  HalFile f;
  if (files.size() < 2 || !Storage.openFileForRead(TAG, ORDER_PATH, f)) return;
  auto buf = makeUniqueNoThrow<char[]>(ORDER_CHUNK + ORDER_LINE_MAX);
  if (!buf) {
    LOG_ERR(TAG, "OOM: order buffer");
    return;
  }
  char* chunk = buf.get();
  char* line = chunk + ORDER_CHUNK;

  // rank[i] = manifest line of files[i]; a later line is a newer download.
  std::vector<int> rank(files.size(), -1);
  int lineNo = 0;
  size_t len = 0;
  bool overlong = false;
  const auto takeLine = [&] {
    if (!overlong && len > prefix.size() && memcmp(line, prefix.data(), prefix.size()) == 0) {
      const std::string_view name(line + prefix.size(), len - prefix.size());
      for (size_t i = 0; i < files.size(); ++i) {
        if (files[i] == name) {
          rank[i] = lineNo;
          break;
        }
      }
    }
    ++lineNo;
    len = 0;
    overlong = false;
  };
  for (int n = f.read(chunk, ORDER_CHUNK); n > 0; n = f.read(chunk, ORDER_CHUNK)) {
    for (int i = 0; i < n; ++i) {
      if (chunk[i] == '\n') {
        takeLine();
      } else if (len < ORDER_LINE_MAX) {
        line[len++] = chunk[i];
      } else {
        overlong = true;
      }
    }
  }
  if (len > 0) takeLine();

  std::vector<size_t> order(files.size());
  std::iota(order.begin(), order.end(), 0);
  std::stable_sort(order.begin(), order.end(), [&rank](const size_t a, const size_t b) { return rank[a] > rank[b]; });
  std::vector<std::string> sorted;
  sorted.reserve(files.size());
  for (const size_t i : order) sorted.push_back(std::move(files[i]));
  files = std::move(sorted);
}

void ArticleSyncActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock(*this);
    state = State::Connecting;
    statusLine = tr(STR_CHECKING_WIFI);
  }
  requestUpdate();

  if (WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0)) {
    onWifiReady(true);
    return;
  }
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiReady(!result.isCancelled); });
}

void ArticleSyncActivity::stopWifi() {
  if (WiFi.getMode() == WIFI_MODE_NULL) return;
  wifiUsed = true;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(30);
}

void ArticleSyncActivity::onExit() {
  Activity::onExit();
  stopWifi();
  if (wifiUsed) {
    const auto heap = HalMemory::getInternalHeap();
    LOG_INF(TAG, "Wi-Fi stopped: internal free=%u max_block=%u", static_cast<unsigned>(heap.freeBytes),
            static_cast<unsigned>(heap.largestBlockBytes));
    if (!BoardConfig::isX4Pro() || heap.freeBytes < HttpDownloader::MIN_TLS_FREE_HEAP ||
        heap.largestBlockBytes < HttpDownloader::MIN_TLS_MAX_ALLOC)
      silentRestart();
  }
}

void ArticleSyncActivity::onWifiReady(const bool connected) {
  if (!connected) {
    LOG_ERR(TAG, "No Wi-Fi; returning home");
    markDone();
    return;
  }
  wifiUsed = true;
  sync();
}

// loop() makes the switch: this can run inside onEnter() or a result handler.
void ArticleSyncActivity::markDone() {
  RenderLock lock(*this);
  state = State::Done;
}

void ArticleSyncActivity::showOutcome(const Outcome result) {
  stopWifi();
  {
    RenderLock lock(*this);
    outcome = result;
    state = State::Finished;
  }
  requestUpdate(true);
}

void ArticleSyncActivity::loadSynced() {
  synced.clear();
  HalFile f;
  if (!Storage.openFileForRead(TAG, SYNCED_PATH, f)) return;
  synced.reserve(64);
  std::string line;
  while (f.available()) {
    const int c = f.read();
    if (c < 0) break;
    if (c == '\n') {
      if (!line.empty()) synced.push_back(line);
      line.clear();
    } else if (line.size() < 40) {
      line.push_back(static_cast<char>(c));
    }
  }
  if (!line.empty()) synced.push_back(line);
}

void ArticleSyncActivity::saveSynced() const {
  const size_t start = synced.size() > MAX_SYNCED ? synced.size() - MAX_SYNCED : 0;
  HalFile f;
  if (!Storage.openFileForWrite(TAG, SYNCED_PATH, f)) {
    LOG_ERR(TAG, "Cannot save synced ids");
    return;
  }
  for (size_t i = start; i < synced.size(); ++i) {
    f.write(reinterpret_cast<const uint8_t*>(synced[i].data()), synced[i].size());
    f.write(reinterpret_cast<const uint8_t*>("\n"), 1);
  }
}

bool ArticleSyncActivity::fetchPending(std::vector<Pending>& out) {
  std::string body;
  if (!HttpDownloader::fetchUrl(inboxUrl(server.url, "/api/articles"), body, server.username, server.password,
                                [this] { return pollCancel(); })) {
    LOG_ERR(TAG, "Fetching the article list failed");
    return false;
  }

  // Keep only the fields used here; the rest of each entry is never stored.
  JsonDocument filter;
  filter["articles"][0]["id"] = true;
  filter["articles"][0]["title"] = true;
  filter["articles"][0]["epub"] = true;
  filter["articles"][0]["site"] = true;
  JsonDocument doc;
  const DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  body.clear();
  body.shrink_to_fit();
  if (err) {
    LOG_ERR(TAG, "Bad article list: %s", err.c_str());
    return false;
  }

  const JsonArrayConst articles = doc["articles"];
  out.clear();
  out.reserve(articles.size());
  for (JsonVariantConst a : articles) {
    Pending p;
    p.id = a["id"] | "";
    p.title = a["title"] | "";
    p.href = a["epub"] | "";
    p.folder = strcmp(a["site"] | "", "X") == 0 ? X_DIR : WEB_DIR;
    if (p.id.empty() || p.href.empty()) continue;
    if (std::find(synced.begin(), synced.end(), p.id) != synced.end()) continue;
    out.push_back(std::move(p));
  }
  // The server lists newest first, but ORDER_PATH is oldest first and each
  // download is appended to it, so fetch the oldest first.
  std::reverse(out.begin(), out.end());
  return true;
}

bool ArticleSyncActivity::pollCancel() {
  mappedInput.update(true);
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture()) cancel = true;
  return cancel;
}

std::string ArticleSyncActivity::destinationFor(const Pending& article) const {
  std::string name = StringUtils::sanitizeFilename(article.title.empty() ? article.id : article.title, MAX_TITLE_BYTES);
  if (name.empty()) name = article.id;
  std::string path = std::string(article.folder) + "/" + name + ".epub";
  // Two different articles with the same title keep both files.
  if (Storage.exists(path.c_str()))
    path = std::string(article.folder) + "/" + name + " " + article.id.substr(0, 6) + ".epub";
  return path;
}

void ArticleSyncActivity::syncHighlights(size_t& added) {
  added = 0;
  if (!Storage.ensureDirectoryExists("/.crosspoint")) return;
  if (ESP.getFreeHeap() < HttpDownloader::MIN_TLS_FREE_HEAP ||
      ESP.getMaxAllocHeap() < HttpDownloader::MIN_TLS_MAX_ALLOC) {
    LOG_ERR(TAG, "Low heap while checking for web clips");
    return;
  }

  bool tooLarge = false;
  const auto result = HttpDownloader::downloadToFile(
      inboxUrl(server.url, "/api/highlights"), HIGHLIGHT_FEED_PATH,
      [&tooLarge](const size_t received, const size_t totalBytes) {
        tooLarge = std::max(received, totalBytes) > ImportedHighlights::MAX_FEED_BYTES;
      },
      &cancel, server.username, server.password, false, [this, &tooLarge] { return tooLarge || pollCancel(); });
  if (tooLarge) {
    LOG_ERR(TAG, "Highlight feed exceeds size limit");
    // A whole response can be returned in one callback before cancellation is checked again.
    if (result == HttpDownloader::OK) Storage.remove(HIGHLIGHT_FEED_PATH);
    return;
  }
  // An older inbox can lack the highlights route. Article sync still works with it.
  if (result != HttpDownloader::OK) return;

  ScopedCleanup cleanup{[] { Storage.remove(HIGHLIGHT_FEED_PATH); }};
  if (!ImportedHighlights::importFeed(HIGHLIGHT_FEED_PATH, [this] { return pollCancel(); }, &added) && !cancel) {
    LOG_ERR(TAG, "Highlight feed was not fully imported");
  }
}

// Sends every book whose highlights changed. One that fails stays due for the
// next run, and never holds up the articles.
void ArticleSyncActivity::backUpHighlights() {
  std::map<std::string, std::string> backedUp;  // book path -> hash
  std::string list;
  if (Storage.exists(BACKED_UP_PATH)) list = Storage.readFile(BACKED_UP_PATH).c_str();
  for (size_t start = 0; start < list.size();) {
    const size_t end = std::min(list.find('\n', start), list.size());
    if (end - start > HASH_DIGITS + 1) {
      backedUp[list.substr(start + HASH_DIGITS + 1, end - start - HASH_DIGITS - 1)] = list.substr(start, HASH_DIGITS);
    }
    start = end + 1;
  }

  const std::string url = inboxUrl(server.url, "/api/library");
  bool changed = false;
  bool announced = false;
  const auto send = [&](const std::string& json) {
    if (!announced) {
      announced = true;
      RenderLock lock(*this);
      statusLine = tr(STR_HIGHLIGHTS_BACKING_UP);
    }
    requestUpdate(true);
    if (pollCancel() || ESP.getFreeHeap() < HttpDownloader::MIN_TLS_FREE_HEAP ||
        ESP.getMaxAllocHeap() < HttpDownloader::MIN_TLS_MAX_ALLOC) {
      return false;
    }
    const bool ok = HttpDownloader::putJson(url, json, server.username, server.password);
    changed = changed || ok;
    return ok;
  };

  auto removed = backedUp;
  for (const auto& book : HighlightFile::listBooks()) {
    removed.erase(book.bookPath);
    const std::string json = HighlightFile::readJson(book.bookPath);
    char hash[HASH_DIGITS + 1];
    snprintf(hash, sizeof(hash), "%08x", static_cast<unsigned>(textHash(json)));
    if (backedUp[book.bookPath] == hash || json.empty()) continue;
    if (!send(json)) break;
    backedUp[book.bookPath] = hash;
  }
  for (const auto& [path, hash] : removed) {
    if (HighlightFile::exists(path)) continue;  // unreadable, not deleted
    JsonDocument doc;
    doc["book"] = path;
    doc["highlights"].to<JsonArray>();
    std::string json;
    serializeJson(doc, json);
    if (cancel || !send(json)) break;
    backedUp.erase(path);
  }
  if (!changed) return;

  HalFile file;
  if (!Storage.openFileForWrite(TAG, BACKED_UP_PATH, file)) return;
  for (const auto& [path, hash] : backedUp) {
    if (hash.empty()) continue;
    const std::string line = hash + " " + path + "\n";
    file.write(line.data(), line.size());
  }
}

void ArticleSyncActivity::sync() {
  {
    RenderLock lock(*this);
    state = State::Working;
    outcome = Outcome::None;
    clipsAdded = 0;
    statusLine = tr(STR_WEB_CLIPS_CHECKING);
    total = current = 0;
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  }
  requestUpdate(true);
  size_t newClips = 0;
  syncHighlights(newClips);
  clipsAdded = newClips;
  if (!cancel) backUpHighlights();
  if (cancel) {
    finish();
    return;
  }

  {
    RenderLock lock(*this);
    statusLine = tr(STR_ARTICLES_CHECKING);
  }
  requestUpdate(true);

  for (const char* dir : {FOLDER, WEB_DIR, X_DIR}) {
    if (!Storage.exists(dir)) Storage.mkdir(dir);
  }
  loadSynced();
  std::vector<Pending> pending;
  if (!fetchPending(pending)) {
    if (cancel) {
      finish();
      return;
    }
    showOutcome(clipsAdded > 0 ? Outcome::ClipsOnly : Outcome::Failed);
    return;
  }
  // Rebuildable SD-font caches give TLS the room a multi-MB transfer needs.
  {
    RenderLock lock(*this);
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  }

  {
    RenderLock lock(*this);
    total = static_cast<int>(pending.size());
  }

  int articlesAdded = 0;
  for (size_t i = 0; i < pending.size() && !cancel; ++i) {
    const Pending& article = pending[i];
    if (ESP.getFreeHeap() < HttpDownloader::MIN_TLS_FREE_HEAP ||
        ESP.getMaxAllocHeap() < HttpDownloader::MIN_TLS_MAX_ALLOC) {
      LOG_ERR(TAG, "Low heap (%u free, %u max block)", ESP.getFreeHeap(), ESP.getMaxAllocHeap());
      break;
    }
    {
      RenderLock lock(*this);
      current = static_cast<int>(i) + 1;
      currentTitle = article.title;
      bytesDone = bytesTotal = 0;
    }
    requestUpdate(true);

    const std::string dest = destinationFor(article);
    // Downloaded under a temporary name and renamed when complete, so a power
    // cut mid-transfer leaves no half-written book in /Articles.
    const std::string part = dest + ".part";
    Storage.remove(part.c_str());
    unsigned long lastDraw = 0;
    auto result = HttpDownloader::downloadToFile(
        UrlUtils::buildUrl(server.url, article.href), part,
        [this, &lastDraw](const size_t done, const size_t size) {
          {
            RenderLock lock(*this);
            bytesDone = done;
            bytesTotal = size;
          }
          const unsigned long now = millis();
          if (now - lastDraw >= PROGRESS_MIN_MS || (size > 0 && done >= size)) {
            lastDraw = now;
            requestUpdate(true);
          }
        },
        &cancel, server.username, server.password, false, [this] { return pollCancel(); });
    if (result == HttpDownloader::OK && !Storage.rename(part.c_str(), dest.c_str())) {
      LOG_ERR(TAG, "Rename failed: %s", part.c_str());
      Storage.remove(part.c_str());
      result = HttpDownloader::FILE_ERROR;
    }

    if (result == HttpDownloader::OK) {
      ++articlesAdded;
      clearBookCache(dest);
      synced.push_back(article.id);
      // Saved per article, so a run cut short (power off, a crash) does not
      // download everything again next time under " <id>" names.
      saveSynced();
      if (HalFile order = Storage.open(ORDER_PATH, O_WRONLY | O_CREAT | O_APPEND)) {
        order.write(dest.data(), dest.size());
        order.write("\n", 1);
      } else {
        LOG_ERR(TAG, "Cannot record article order");
      }
      LOG_INF(TAG, "Saved %s", dest.c_str());
    } else if (result != HttpDownloader::ABORTED) {
      LOG_ERR(TAG, "Download failed (%d): %s", static_cast<int>(result), article.id.c_str());
    }
  }

  if (cancel) {
    finish();
    return;
  }
  if (articlesAdded > 0) {
    markDone();
  } else if (clipsAdded > 0) {
    showOutcome(Outcome::ClipsOnly);
  } else {
    showOutcome(Outcome::UpToDate);
  }
}

int ArticleSyncActivity::openClipsButtonY() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth() - metrics.contentSidePadding * 2;
  const int bodyTop = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const int bodyBottom = renderer.getScreenHeight() - metrics.buttonHintsHeight - metrics.verticalSpacing;
  const int titleH = renderer.getLineHeight(UI_12_FONT_ID);
  const int subLineH = renderer.getLineHeight(UI_10_FONT_ID);
  const auto descLines = renderer.wrappedText(UI_10_FONT_ID, tr(STR_SYNC_CLIPS_DESC), width - 24, 3);
  const int descH = static_cast<int>(descLines.size()) * subLineH;
  constexpr int iconSize = 48;
  constexpr int btnH = 48;
  const int blockH = iconSize + 18 + titleH + 10 + descH + 24 + btnH;
  const int startY = bodyTop + std::max(0, (bodyBottom - bodyTop - blockH) / 2 - 16);
  return startY + iconSize + 18 + titleH + 10 + descH + 24;
}

void ArticleSyncActivity::loop() {
  if (opened) return;
  if (state == State::Done) {
    opened = true;
    activityManager.goHome();
    return;
  }
  if (state != State::Finished) return;

  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture()) {
    opened = true;
    activityManager.goHome();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    opened = true;
    if (outcome == Outcome::ClipsOnly) {
      activityManager.goToWebClips();
    } else {
      activityManager.goHome();
    }
    return;
  }
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    opened = true;
    if (outcome == Outcome::ClipsOnly) {
      constexpr int btnW = 240;
      constexpr int btnH = 48;
      const int btnX = (renderer.getScreenWidth() - btnW) / 2;
      const int btnY = openClipsButtonY();
      if (tx >= btnX && tx < btnX + btnW && ty >= btnY && ty < btnY + btnH) {
        activityManager.goToWebClips();
        return;
      }
    }
    activityManager.goHome();
  }
}

void ArticleSyncActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int x = metrics.contentSidePadding;
  const int width = pageWidth - x * 2;
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID) + 6;

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_HOME_GET_NEW), nullptr);
  int y = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing + lineHeight;

  char buf[96];
  switch (state) {
    case State::Connecting:
      renderer.drawText(UI_10_FONT_ID, x, y, statusLine.c_str());
      break;

    case State::Working:
      if (total == 0) {
        renderer.drawText(UI_10_FONT_ID, x, y, statusLine.c_str());
        break;
      }
      snprintf(buf, sizeof(buf), tr(STR_ARTICLES_PROGRESS), current, total);
      renderer.drawText(UI_10_FONT_ID, x, y, buf, true, EpdFontFamily::BOLD);
      y += lineHeight;
      renderer.drawText(UI_10_FONT_ID, x, y,
                        renderer.truncatedText(UI_10_FONT_ID, currentTitle.c_str(), width).c_str());
      y += lineHeight / 2;
      GUI.drawProgressBar(renderer, Rect{x, y, width, 12}, bytesDone, bytesTotal > 0 ? bytesTotal : 1);
      break;

    case State::Finished: {
      const char* heading = tr(STR_SYNC_UP_TO_DATE);
      const char* desc = tr(STR_SYNC_UP_TO_DATE_DESC);
      if (outcome == Outcome::ClipsOnly) {
        if (clipsAdded == 1) {
          heading = tr(STR_SYNC_CLIPS_ONE);
        } else {
          snprintf(buf, sizeof(buf), tr(STR_SYNC_CLIPS_MANY), static_cast<int>(clipsAdded));
          heading = buf;
        }
        desc = tr(STR_SYNC_CLIPS_DESC);
      } else if (outcome == Outcome::Failed) {
        heading = tr(STR_SYNC_FAILED);
        desc = tr(STR_SYNC_FAILED_DESC);
      }

      const int bodyTop = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
      const int bodyBottom = renderer.getScreenHeight() - metrics.buttonHintsHeight - metrics.verticalSpacing;
      const int titleH = renderer.getLineHeight(UI_12_FONT_ID);
      const int subLineH = renderer.getLineHeight(UI_10_FONT_ID);
      const auto descLines = renderer.wrappedText(UI_10_FONT_ID, desc, width - 24, 3);
      const int descH = static_cast<int>(descLines.size()) * subLineH;
      constexpr int iconSize = 48;
      constexpr int btnW = 240;
      constexpr int btnH = 48;
      const int extraBtn = outcome == Outcome::ClipsOnly ? (24 + btnH) : 0;
      const int blockH = iconSize + 18 + titleH + 10 + descH + extraBtn;
      int cy = bodyTop + std::max(0, (bodyBottom - bodyTop - blockH) / 2 - 16);
      const int cx = pageWidth / 2;

      // Clean line-drawn status badge matching Home's icon style.
      renderer.drawRoundedRect(cx - iconSize / 2, cy, iconSize, iconSize, 2, iconSize / 2, true);
      if (outcome == Outcome::Failed) {
        renderer.fillRect(cx - 1, cy + 12, 3, 16, true);
        renderer.fillRect(cx - 1, cy + 33, 3, 3, true);
      } else {
        renderer.drawLine(cx - 11, cy + 24, cx - 3, cy + 32, 3, true);
        renderer.drawLine(cx - 3, cy + 32, cx + 12, cy + 16, 3, true);
      }
      cy += iconSize + 18;

      const int headingW = renderer.getTextWidth(UI_12_FONT_ID, heading, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, std::max(x, (pageWidth - headingW) / 2), cy, heading, true, EpdFontFamily::BOLD);
      cy += titleH + 10;

      for (const auto& line : descLines) {
        const int lw = renderer.getTextWidth(UI_10_FONT_ID, line.c_str());
        renderer.drawText(UI_10_FONT_ID, std::max(x, (pageWidth - lw) / 2), cy, line.c_str());
        cy += subLineH;
      }

      if (outcome == Outcome::ClipsOnly) {
        const int btnX = (pageWidth - btnW) / 2;
        const int btnY = openClipsButtonY();
        renderer.drawRoundedRect(btnX, btnY, btnW, btnH, 2, 8, true);
        const char* btnLabel = tr(STR_SYNC_OPEN_CLIPS);
        const int labelW = renderer.getTextWidth(UI_10_FONT_ID, btnLabel, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, btnX + (btnW - labelW) / 2, btnY + (btnH - subLineH) / 2, btnLabel, true,
                          EpdFontFamily::BOLD);
      }
      break;
    }

    case State::Done:
      break;
  }

  const char* backLabel = state == State::Finished ? tr(STR_EOB_HOME) : tr(STR_BACK);
  const char* confirmLabel = (state == State::Finished && outcome == Outcome::ClipsOnly) ? tr(STR_WEB_CLIPS) : "";
  const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
