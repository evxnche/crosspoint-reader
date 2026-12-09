#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace ImportedHighlights {

constexpr size_t MAX_FEED_BYTES = 3 * 1024 * 1024;

struct Summary {
  std::string id;
  std::string preview;
  std::string source;
};

// Newest first, with a bounded number of previews in memory.
std::vector<Summary> list(size_t offset = 0, size_t limit = 33);
std::string read(const std::string& id);
bool remove(const std::string& id);

// Import a complete NDJSON download, keeping any records committed before cancellation or a failure.
// When non-null, importedCount receives the number of newly saved clips (excluding already-saved/deleted ones).
bool importFeed(const char* path, const std::function<bool()>& shouldCancel, size_t* importedCount = nullptr);

}  // namespace ImportedHighlights
