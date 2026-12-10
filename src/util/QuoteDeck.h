#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "util/HighlightFile.h"

struct Quote {
  std::string text;
  std::string title;
  std::string author;

  // A highlight made in a book...
  std::string bookPath;
  uint16_t spineIndex = 0;
  uint32_t start = 0;
  // ...or a web clip.
  std::string clipId;
};

// Book highlights and web clips together, for the sleep screen and Shuffle.
// Only positions are kept in memory; each text is read from the card when shown.
class QuoteDeck {
 public:
  // Skips highlights of only a few words, and anything longer than maxBytes.
  void collect(size_t maxBytes);
  void shuffle();
  size_t size() const { return cards.size(); }
  bool load(size_t index, Quote& quote) const;

  // Picks a random quote for the sleep screen. None repeats until all were shown.
  static bool nextForSleep(Quote& quote);

 private:
  static constexpr uint16_t CLIP = UINT16_MAX;

  struct Card {
    uint32_t hash;
    uint16_t book;   // index into books, or CLIP
    uint16_t index;  // within the book, or into clipIds
  };

  std::vector<Card> cards;
  std::vector<HighlightFile::BookSummary> books;
  std::vector<std::string> clipIds;
};
