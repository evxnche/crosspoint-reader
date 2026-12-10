#pragma once

#include <atomic>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"
#include "util/QuoteDeck.h"

// One highlight or web clip at a time, in random order. Tap for the next one,
// the left edge for the previous one, and the source line to open it.
class QuoteShuffleActivity final : public Activity {
 public:
  QuoteShuffleActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("QuoteShuffle", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  std::optional<NavRoute> captureNavRoute() const override;

 private:
  // Shows the quote `step` places away, skipping any that cannot be read.
  void show(int step);
  void openSource();

  QuoteDeck deck;
  int position = 0;
  Quote quote;
  std::atomic<int> sourceY{0};  // set by render(), where taps open the source
  ButtonNavigator buttonNavigator;
};
