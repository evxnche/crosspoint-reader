#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Per-book reading state for the home list: how far you got, whether you
// finished, and cached display info (title, author, estimated reading time).
//
// Stored as /.crosspoint/reading_log.tsv, one line per book. In memory every
// string lives in one arena and entries hold offsets into it: a few hundred
// small std::strings would each land in internal RAM (allocations at or under
// 4 KB stay internal), while the single arena allocation goes to PSRAM. The
// log is loaded only while needed (home, or one update when a reader closes).
struct ReadingEntry {
  uint32_t path = 0;   // arena offsets
  uint32_t title = 0;  // 0 = none (offset 0 is the arena's empty string)
  uint32_t author = 0;
  uint32_t fileSize = 0;  // size when the info below was looked up; a change means a new file
  uint32_t opened = 0;    // last-opened sequence number; higher = more recent
  uint16_t minutes = 0;   // whole-book reading time estimate, 0 = unknown
  int8_t percent = -1;    // -1 = never opened
  bool finished = false;
  bool infoDone = false;  // title/author/minutes were looked up for fileSize
};

class ReadingLog {
 public:
  static constexpr const char* PATH = "/.crosspoint/reading_log.tsv";

  std::vector<ReadingEntry> entries;
  uint32_t seq = 0;
  bool legacyScanned = false;  // books read before the log existed were imported

  // Missing file = empty log (not an error). extraEntries reserves room for
  // rows the caller is about to add, so the vector does not regrow.
  bool load(size_t extraEntries = 0);
  bool save() const;

  // Index of the entry for path, or -1.
  int find(std::string_view path) const;
  // Index of the entry for path, adding one if needed.
  int upsert(std::string_view path);

  // Pointers stay valid until the next set*/upsert call.
  const char* path(const ReadingEntry& e) const { return arena.c_str() + e.path; }
  const char* title(const ReadingEntry& e) const { return arena.c_str() + e.title; }
  const char* author(const ReadingEntry& e) const { return arena.c_str() + e.author; }
  void setTitle(ReadingEntry& e, std::string_view s) { e.title = addString(s); }
  void setAuthor(ReadingEntry& e, std::string_view s) { e.author = addString(s); }

  // Called when a reader closes: one load/update/save. Reaching the end of the
  // book marks it finished; leaving earlier clears finished so paging back
  // out of the end screen (or reopening earlier in a book) un-latches it.
  static void recordSession(const std::string& path, int percent, bool reachedEnd, const std::string& title,
                            const std::string& author);

 private:
  std::string arena;  // NUL-terminated strings back to back; starts with "" at offset 0
  uint32_t addString(std::string_view s);
};
