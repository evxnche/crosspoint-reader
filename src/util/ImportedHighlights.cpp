#include "ImportedHighlights.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace {

constexpr const char* TAG = "IMPHL";
constexpr const char* DIRECTORY = "/.crosspoint/imported-highlights";
constexpr const char* PART_PATH = "/.crosspoint/imported-highlights/record.part";
constexpr std::string_view FILE_EXTENSION = ".clip";
constexpr std::string_view DELETED_EXTENSION = ".deleted";
constexpr size_t ID_BYTES = 24;
constexpr size_t TEXT_BYTES = 3000;
constexpr size_t TITLE_BYTES = 160;
constexpr size_t URL_BYTES = 512;
constexpr size_t TAG_BYTES = 48;
constexpr size_t TAG_COUNT = 8;
constexpr size_t BODY_BYTES = TEXT_BYTES + TITLE_BYTES + URL_BYTES + TAG_COUNT * (TAG_BYTES + 2) + 8;
constexpr size_t PREVIEW_BYTES = 120;
constexpr size_t SOURCE_BYTES = 96;
constexpr size_t MAX_LIST_ROWS = 64;
constexpr size_t MAX_FEED_LINE = 9 * 1024;
constexpr size_t FEED_CHUNK = 512;

bool isId(const std::string_view id) {
  return id.size() == ID_BYTES && std::all_of(id.begin(), id.end(), [](const char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

std::string pathFor(const std::string_view id, const std::string_view extension) {
  std::string path = DIRECTORY;
  path += '/';
  path += id;
  path += extension;
  return path;
}

bool isDeleted(const std::string_view id) { return Storage.exists(pathFor(id, DELETED_EXTENSION).c_str()); }

std::string oneLine(const std::string_view text, const size_t maxBytes) {
  size_t end = std::min(text.size(), maxBytes);
  if (end < text.size()) {
    while (end > 0 && (static_cast<uint8_t>(text[end]) & 0xc0) == 0x80) --end;
  }
  std::string line(text.substr(0, end));
  for (char& c : line) {
    if (c == '\n' || c == '\r' || c == '\t') c = ' ';
  }
  if (end < text.size()) line += "\xe2\x80\xa6";
  return line;
}

bool getString(const JsonVariantConst value, const size_t maxBytes, std::string_view& result) {
  const auto string = value.as<JsonString>();
  if (string.isNull() || string.size() > maxBytes) return false;
  result = std::string_view(string.c_str(), string.size());
  return result.find('\0') == std::string_view::npos;
}

bool writeText(HalFile& file, const std::string_view text) {
  return text.empty() || file.write(text.data(), text.size()) == text.size();
}

// Record layout is the save time, the source and quote lengths, then the source label and display text.
bool saveRecord(const char* line, const size_t size) {
  JsonDocument doc;
  if (deserializeJson(doc, line, size)) return false;

  std::string_view id, text, title, url;
  const auto savedAt = doc["savedAt"].as<uint64_t>();
  const auto tags = doc["tags"].as<JsonArrayConst>();
  if (!getString(doc["id"], ID_BYTES, id) || !isId(id) || savedAt == 0 || !getString(doc["text"], TEXT_BYTES, text) ||
      text.empty() || !getString(doc["title"], TITLE_BYTES, title) || !getString(doc["url"], URL_BYTES, url) ||
      tags.isNull() || tags.size() > TAG_COUNT) {
    return false;
  }

  const auto path = pathFor(id, FILE_EXTENSION);
  if (Storage.exists(path.c_str()) || isDeleted(id)) return true;

  const auto source = oneLine(title.empty() ? url : title, SOURCE_BYTES - 3);
  const auto sourceSize = static_cast<uint16_t>(source.size());
  const auto textSize = static_cast<uint16_t>(text.size());
  HalFile file;
  if (!Storage.openFileForWrite(TAG, PART_PATH, file)) return false;
  ScopedCleanup cleanup{[] { Storage.remove(PART_PATH); }};
  bool ok = file.write(&savedAt, sizeof(savedAt)) == sizeof(savedAt) &&
            file.write(&sourceSize, sizeof(sourceSize)) == sizeof(sourceSize) &&
            file.write(&textSize, sizeof(textSize)) == sizeof(textSize) && writeText(file, source) &&
            writeText(file, text) && writeText(file, "\n\n");
  if (!title.empty()) ok = ok && writeText(file, title) && writeText(file, "\n");
  if (!url.empty()) ok = ok && writeText(file, url) && writeText(file, "\n");
  for (const JsonVariantConst value : tags) {
    std::string_view tag;
    ok =
        ok && getString(value, TAG_BYTES, tag) && writeText(file, "#") && writeText(file, tag) && writeText(file, "\n");
  }
  const bool closed = file.close();
  return ok && closed && Storage.rename(PART_PATH, path.c_str());
}

struct RankedId {
  uint64_t savedAt;
  std::array<char, ID_BYTES> id;

  std::string_view view() const { return {id.data(), id.size()}; }
};

bool newer(const RankedId& a, const RankedId& b) {
  if (a.savedAt != b.savedAt) return a.savedAt > b.savedAt;
  return a.view() > b.view();
}

void newestBefore(std::vector<RankedId>& ranked, const size_t count, const RankedId* before) {
  ranked.clear();
  auto dir = Storage.open(DIRECTORY);
  if (!dir || !dir.isDirectory()) return;

  char name[ID_BYTES + FILE_EXTENSION.size() + 2] = {};
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (entry.isDirectory()) continue;
    entry.getName(name, sizeof(name));
    const std::string_view filename(name);
    const auto id = filename.substr(0, ID_BYTES);
    if (filename.size() != ID_BYTES + FILE_EXTENSION.size() || !filename.ends_with(FILE_EXTENSION) || !isId(id)) {
      continue;
    }
    RankedId item{};
    if (entry.read(&item.savedAt, sizeof(item.savedAt)) != sizeof(item.savedAt)) continue;
    std::copy(id.begin(), id.end(), item.id.begin());
    if (before && !newer(*before, item)) continue;
    const auto position = std::lower_bound(ranked.begin(), ranked.end(), item, newer) - ranked.begin();
    if (static_cast<size_t>(position) >= count || isDeleted(id)) continue;
    if (ranked.size() == count) ranked.pop_back();
    ranked.insert(ranked.begin() + position, item);
  }
}

struct RecordLengths {
  uint16_t source;
  uint16_t text;
};

bool openRecord(const std::string_view id, HalFile& file, RecordLengths& sizes) {
  if (!isId(id) || isDeleted(id) || !Storage.openFileForRead(TAG, pathFor(id, FILE_EXTENSION), file)) return false;
  return file.seekSet(sizeof(uint64_t)) && file.read(&sizes.source, sizeof(sizes.source)) == sizeof(sizes.source) &&
         file.read(&sizes.text, sizeof(sizes.text)) == sizeof(sizes.text) && sizes.source <= SOURCE_BYTES &&
         sizes.text > 0 && sizes.text <= TEXT_BYTES;
}

}  // namespace

std::vector<ImportedHighlights::Summary> ImportedHighlights::list(size_t offset, const size_t limit) {
  std::vector<Summary> result;
  const size_t count = std::min(limit, MAX_LIST_ROWS);
  if (count == 0) return result;

  std::vector<RankedId> ranked;
  ranked.reserve(std::max(count, std::min(offset, MAX_LIST_ROWS)));
  RankedId before{};
  // A later page is found with repeated bounded scans, independent of the number of saved passages.
  while (offset > 0) {
    const size_t skip = std::min(offset, MAX_LIST_ROWS);
    newestBefore(ranked, skip, before.savedAt == 0 ? nullptr : &before);
    if (ranked.size() != skip) return result;
    before = ranked.back();
    offset -= skip;
  }
  newestBefore(ranked, count, before.savedAt == 0 ? nullptr : &before);

  result.reserve(ranked.size());
  char buffer[PREVIEW_BYTES + 1];
  for (const auto& item : ranked) {
    HalFile file;
    RecordLengths sizes{};
    if (!openRecord(item.view(), file, sizes) || (sizes.source && file.read(buffer, sizes.source) != sizes.source)) {
      continue;
    }
    std::string source(buffer, sizes.source);
    const int length = file.read(buffer, std::min<size_t>(sizes.text, sizeof(buffer)));
    if (length > 0) {
      result.push_back(
          {std::string(item.view()), oneLine({buffer, static_cast<size_t>(length)}, PREVIEW_BYTES), std::move(source)});
    }
  }
  return result;
}

std::string ImportedHighlights::read(const std::string& id) {
  HalFile file;
  RecordLengths sizes{};
  if (!openRecord(id, file, sizes)) return {};
  const size_t contentStart = file.position() + sizes.source;
  const size_t fileSize = file.fileSize();
  if (fileSize < contentStart + sizes.text || fileSize - contentStart > BODY_BYTES || !file.seekSet(contentStart)) {
    return {};
  }

  std::string body(fileSize - contentStart, '\0');
  if (file.read(body.data(), body.size()) != static_cast<int>(body.size())) return {};
  return body;
}

bool ImportedHighlights::remove(const std::string& id) {
  if (!isId(id)) return false;
  const auto path = pathFor(id, FILE_EXTENSION);
  if (!Storage.exists(path.c_str())) return false;
  // Record the dismissal before removing the payload so a retry cannot resurrect it.
  HalFile marker;
  if (!Storage.openFileForWrite(TAG, pathFor(id, DELETED_EXTENSION), marker) || !marker.close()) return false;
  if (!Storage.remove(path.c_str())) LOG_ERR(TAG, "Cannot remove dismissed record");
  return true;
}

bool ImportedHighlights::importFeed(const char* path, const std::function<bool()>& shouldCancel) {
  if (!Storage.ensureDirectoryExists(DIRECTORY)) return false;
  HalFile file;
  if (!Storage.openFileForRead(TAG, path, file) || file.fileSize() > MAX_FEED_BYTES) return false;
  auto buffer = makeUniqueNoThrow<char[]>(FEED_CHUNK + MAX_FEED_LINE);
  if (!buffer) {
    LOG_ERR(TAG, "OOM: highlight feed buffer");
    return false;
  }
  char* line = buffer.get() + FEED_CHUNK;
  size_t length = 0;
  bool tooLong = false;
  bool complete = true;
  int received;
  while ((received = file.read(buffer.get(), FEED_CHUNK)) > 0) {
    if (shouldCancel && shouldCancel()) return false;
    for (int i = 0; i < received; ++i) {
      const char byte = buffer[i];
      if (byte == '\n') {
        if (tooLong || (length > 0 && !saveRecord(line, length))) {
          LOG_ERR(TAG, "Invalid or unwritable highlight record");
          complete = false;
        }
        length = 0;
        tooLong = false;
      } else if (length < MAX_FEED_LINE) {
        line[length++] = byte;
      } else {
        tooLong = true;
      }
    }
  }
  return complete && received == 0 && length == 0;
}
