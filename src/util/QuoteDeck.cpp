#include "QuoteDeck.h"

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>

#include "util/ImportedHighlights.h"
#include "util/TextHash.h"

namespace {

constexpr const char* TAG = "QUOTE";
// Hashes of the quotes the sleep screen already showed, oldest first.
constexpr const char* SEEN_PATH = "/.crosspoint/sleep_quotes_seen.bin";
constexpr size_t MAX_SEEN = 4096;
// What fits the sleep screen at a size readable from across a desk.
constexpr size_t SLEEP_MAX_BYTES = 600;
constexpr int MIN_WORDS = 4;

bool isQuote(const std::string& text, const size_t maxBytes) {
  return text.size() <= maxBytes && std::count(text.begin(), text.end(), ' ') >= MIN_WORDS - 1;
}

std::vector<uint32_t> loadSeen() {
  std::vector<uint32_t> seen;
  HalFile file;
  if (!Storage.exists(SEEN_PATH) || !Storage.openFileForRead(TAG, SEEN_PATH, file)) return seen;
  seen.resize(std::min<size_t>(file.fileSize() / sizeof(uint32_t), MAX_SEEN));
  const size_t bytes = seen.size() * sizeof(uint32_t);
  if (file.read(seen.data(), bytes) != static_cast<int>(bytes)) seen.clear();
  return seen;
}

void saveSeen(const std::vector<uint32_t>& seen) {
  HalFile file;
  const size_t bytes = seen.size() * sizeof(uint32_t);
  if (!Storage.openFileForWrite(TAG, SEEN_PATH, file) || file.write(seen.data(), bytes) != bytes) {
    LOG_ERR(TAG, "Cannot save the shown quotes");
  }
}

}  // namespace

void QuoteDeck::collect(const size_t maxBytes) {
  cards.clear();
  clipIds.clear();
  books = HighlightFile::listBooks();

  size_t total = 0;
  for (const auto& book : books) total += book.count;
  cards.reserve(total);

  std::vector<HighlightEntry> highlights;
  for (size_t b = 0; b < books.size() && b < CLIP; ++b) {
    HighlightFile::load(books[b].bookPath, highlights);
    for (size_t i = 0; i < highlights.size(); ++i) {
      if (!isQuote(highlights[i].text, maxBytes)) continue;
      cards.push_back({textHash(highlights[i].text), static_cast<uint16_t>(b), static_cast<uint16_t>(i)});
    }
  }
  ImportedHighlights::forEach([this, maxBytes](const std::string_view id, const size_t textBytes) {
    if (textBytes > maxBytes || clipIds.size() >= CLIP) return;
    cards.push_back({textHash(id), CLIP, static_cast<uint16_t>(clipIds.size())});
    clipIds.emplace_back(id);
  });
}

void QuoteDeck::shuffle() {
  for (size_t i = cards.size(); i > 1; --i) std::swap(cards[i - 1], cards[random(i)]);
}

bool QuoteDeck::load(const size_t index, Quote& quote) const {
  if (index >= cards.size()) return false;
  const Card& card = cards[index];
  quote = {};
  if (card.book == CLIP) {
    ImportedHighlights::Clip clip;
    if (!ImportedHighlights::read(clipIds[card.index], clip)) return false;
    quote.text = std::move(clip.text);
    quote.title = std::move(clip.title);
    quote.author = std::move(clip.byline);
    quote.clipId = clipIds[card.index];
    return true;
  }
  const auto& book = books[card.book];
  std::vector<HighlightEntry> highlights;
  if (!HighlightFile::load(book.bookPath, highlights) || card.index >= highlights.size()) return false;
  auto& highlight = highlights[card.index];
  quote.text = std::move(highlight.text);
  quote.title = book.title;
  quote.author = book.author;
  quote.bookPath = book.bookPath;
  quote.spineIndex = highlight.spineIndex;
  quote.start = highlight.start;
  return true;
}

bool QuoteDeck::nextForSleep(Quote& quote) {
  QuoteDeck deck;
  deck.collect(SLEEP_MAX_BYTES);
  if (deck.cards.empty()) return false;

  auto seen = loadSeen();
  // Web clips are few next to book highlights, so they take every other turn.
  bool hasClip = false;
  bool hasHighlight = false;
  bool lastWasClip = false;
  for (const auto& card : deck.cards) {
    (card.book == CLIP ? hasClip : hasHighlight) = true;
    if (!seen.empty() && card.hash == seen.back()) lastWasClip = card.book == CLIP;
  }
  const bool wantClip = hasClip && (!hasHighlight || !lastWasClip);

  const auto pick = [&deck, &seen, wantClip]() -> int {
    std::vector<uint16_t> fresh;
    fresh.reserve(deck.cards.size());
    for (size_t i = 0; i < deck.cards.size(); ++i) {
      if ((deck.cards[i].book == CLIP) != wantClip) continue;
      if (std::find(seen.begin(), seen.end(), deck.cards[i].hash) == seen.end()) fresh.push_back(i);
    }
    return fresh.empty() ? -1 : fresh[random(fresh.size())];
  };

  int index = pick();
  if (index < 0) {
    // Every card of this kind was shown: start its round over, without
    // repeating the one on screen now. Hashes of cards no longer on the card go too.
    const uint32_t onScreen = seen.empty() ? 0 : seen.back();
    seen.erase(std::remove_if(seen.begin(), seen.end(),
                              [&deck, onScreen, wantClip](const uint32_t hash) {
                                if (hash == onScreen) return false;
                                const auto card = std::find_if(deck.cards.begin(), deck.cards.end(),
                                                               [hash](const Card& c) { return c.hash == hash; });
                                return card == deck.cards.end() || (card->book == CLIP) == wantClip;
                              }),
               seen.end());
    index = std::max(0, pick());
  }
  if (!deck.load(index, quote)) return false;

  if (seen.size() >= MAX_SEEN) seen.erase(seen.begin());
  seen.push_back(deck.cards[index].hash);
  saveSeen(seen);
  return true;
}
