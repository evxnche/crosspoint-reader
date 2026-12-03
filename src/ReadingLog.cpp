#include "ReadingLog.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
constexpr const char* TAG = "RLOG";
constexpr const char* TMP_PATH = "/.crosspoint/reading_log.tsv.tmp";
constexpr const char* HEADER = "RL1";
constexpr int FIELD_COUNT = 9;
// Arena headroom for strings added during one visit (titles, authors, new paths).
constexpr size_t ARENA_SLACK = 8 * 1024;
constexpr size_t LINE_NUMBERS_MAX = 64;  // the numeric fields of one line
}  // namespace

uint32_t ReadingLog::addString(const std::string_view s) {
  if (s.empty()) return 0;
  const auto offset = static_cast<uint32_t>(arena.size());
  arena.append(s.data(), s.size());
  arena.push_back('\0');
  // Tabs and newlines are the file's separators.
  std::replace_if(
      arena.begin() + offset, arena.end() - 1, [](const char c) { return c == '\t' || c == '\n' || c == '\r'; }, ' ');
  return offset;
}

// Line format: percent finished infoDone opened minutes fileSize path title author,
// tab-separated. The file is read straight into the arena and split in place.
bool ReadingLog::load(const size_t extraEntries) {
  entries.clear();
  seq = 0;
  legacyScanned = false;
  arena.clear();

  HalFile f;
  const bool exists = Storage.exists(PATH) && Storage.openFileForRead(TAG, PATH, f);
  const size_t size = exists ? f.fileSize() : 0;
  arena.reserve(1 + size + 1 + ARENA_SLACK);
  arena.push_back('\0');
  if (!exists) {
    entries.reserve(extraEntries);
    return false;
  }

  const size_t base = arena.size();
  arena.resize(base + size);
  if (f.read(&arena[base], size) != static_cast<int>(size)) {
    LOG_ERR(TAG, "Short read of %s", PATH);
    arena.resize(1);
    entries.reserve(extraEntries);
    return false;
  }
  arena.push_back('\n');

  size_t lines = 0;
  for (size_t i = base; i < arena.size(); ++i) lines += arena[i] == '\n';
  entries.reserve(lines + extraEntries);

  size_t pos = base;
  bool header = true;
  while (pos < arena.size()) {
    const size_t lineEnd = arena.find('\n', pos);
    uint32_t fields[FIELD_COUNT] = {};
    int count = 0;
    size_t start = pos;
    for (size_t i = pos; i <= lineEnd && count < FIELD_COUNT; ++i) {
      if (i == lineEnd || arena[i] == '\t') {
        arena[i] = '\0';
        fields[count++] = static_cast<uint32_t>(start);
        start = i + 1;
      }
    }
    const char* first = arena.c_str() + fields[0];
    if (header) {
      header = false;
      if (count >= 2 && strcmp(first, HEADER) == 0) {
        seq = strtoul(arena.c_str() + fields[1], nullptr, 10);
        legacyScanned = count >= 3 && arena[fields[2]] == '1';
      }
    } else if (count >= 7 && arena[fields[6]] != '\0') {
      ReadingEntry e;
      e.percent = static_cast<int8_t>(strtol(first, nullptr, 10));
      e.finished = arena[fields[1]] == '1';
      e.infoDone = arena[fields[2]] == '1';
      e.opened = strtoul(arena.c_str() + fields[3], nullptr, 10);
      e.minutes = static_cast<uint16_t>(strtoul(arena.c_str() + fields[4], nullptr, 10));
      e.fileSize = strtoul(arena.c_str() + fields[5], nullptr, 10);
      e.path = fields[6];
      e.title = count > 7 && arena[fields[7]] ? fields[7] : 0;
      e.author = count > 8 && arena[fields[8]] ? fields[8] : 0;
      entries.push_back(e);
    }
    pos = lineEnd + 1;
  }
  return true;
}

bool ReadingLog::save() const {
  // One buffer for the whole file: sized from the arena, so it lands in PSRAM.
  std::string out;
  out.reserve(arena.size() + entries.size() * LINE_NUMBERS_MAX + 32);
  char numbers[LINE_NUMBERS_MAX];
  snprintf(numbers, sizeof(numbers), "%s\t%lu\t%d\n", HEADER, static_cast<unsigned long>(seq), legacyScanned ? 1 : 0);
  out.append(numbers);
  for (const auto& e : entries) {
    snprintf(numbers, sizeof(numbers), "%d\t%d\t%d\t%lu\t%u\t%lu\t", e.percent, e.finished ? 1 : 0, e.infoDone ? 1 : 0,
             static_cast<unsigned long>(e.opened), static_cast<unsigned>(e.minutes),
             static_cast<unsigned long>(e.fileSize));
    out.append(numbers);
    out.append(path(e));
    out.push_back('\t');
    out.append(title(e));
    out.push_back('\t');
    out.append(author(e));
    out.push_back('\n');
  }

  {
    HalFile f;
    if (!Storage.openFileForWrite(TAG, TMP_PATH, f)) return false;
    if (f.write(out.data(), out.size()) != out.size()) {
      LOG_ERR(TAG, "Short write to %s", TMP_PATH);
      return false;
    }
    f.flush();
  }
  // SdFat's rename does not overwrite, so drop the old file first.
  Storage.remove(PATH);
  if (!Storage.rename(TMP_PATH, PATH)) {
    LOG_ERR(TAG, "Failed to rename %s", TMP_PATH);
    return false;
  }
  return true;
}

int ReadingLog::find(const std::string_view p) const {
  for (size_t i = 0; i < entries.size(); ++i) {
    if (p == path(entries[i])) return static_cast<int>(i);
  }
  return -1;
}

int ReadingLog::upsert(const std::string_view p) {
  const int found = find(p);
  if (found >= 0) return found;
  ReadingEntry e;
  e.path = addString(p);
  entries.push_back(e);
  return static_cast<int>(entries.size()) - 1;
}

void ReadingLog::recordSession(const std::string& path, const int percent, const bool reachedEnd,
                               const std::string& title, const std::string& author) {
  ReadingLog log;
  log.load(1);
  ReadingEntry& e = log.entries[log.upsert(path)];
  e.percent = static_cast<int8_t>(std::clamp(reachedEnd ? 100 : percent, 0, 100));
  if (reachedEnd) {
    e.finished = true;
  } else if (e.finished && e.percent < 100) {
    e.finished = false;
  }
  if (!title.empty()) log.setTitle(e, title);
  if (!author.empty()) log.setAuthor(e, author);
  e.opened = ++log.seq;
  if (!log.save()) LOG_ERR(TAG, "Failed to save reading log for %s", path.c_str());
}
