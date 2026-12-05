#include <gtest/gtest.h>

#include "src/HighlightEntry.h"
#include "src/activities/reader/TextSelectionEdge.h"

namespace {

TextSelectionEdgeTracker::PageBounds fullPageBounds(const bool canNext, const bool canPrev) {
  TextSelectionEdgeTracker::PageBounds b;
  b.firstWordY = 40;
  b.lastWordY = 710;
  b.lastWordBottom = 740;
  b.screenHeight = 800;
  b.canFlipNext = canNext;
  b.canFlipPrev = canPrev;
  return b;
}

}  // namespace

TEST(TextSelectionEdgeTest, StationaryHoldOnLastWordNeverFlips) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(300, 720);

  auto bounds = fullPageBounds(true, false);
  bounds.onLastWord = true;

  EXPECT_TRUE(tracker.updateTouch(300, 720, bounds));
  EXPECT_EQ(tracker.checkFlip(720, 1000, bounds), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(720, 3000, bounds), TextSelectionEdgeTracker::FlipAction::None);
}

TEST(TextSelectionEdgeTest, DragToBottomFlipsAfterDwell) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(100, 600);

  auto bounds = fullPageBounds(true, false);
  bounds.onLastWord = true;

  EXPECT_TRUE(tracker.updateTouch(350, 720, bounds));
  EXPECT_EQ(tracker.checkFlip(720, 1000, bounds), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(720, 1699, bounds), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(720, 1700, bounds), TextSelectionEdgeTracker::FlipAction::NextPage);
}

TEST(TextSelectionEdgeTest, LeavingBottomEdgeResetsDwell) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(100, 600);

  auto bounds = fullPageBounds(true, false);
  EXPECT_TRUE(tracker.updateTouch(200, 760, bounds));
  EXPECT_EQ(tracker.checkFlip(760, 1000, bounds), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(760, 1500, bounds), TextSelectionEdgeTracker::FlipAction::None);

  // Pull back into text before 700ms elapses.
  EXPECT_TRUE(tracker.updateTouch(200, 650, bounds));
  EXPECT_EQ(tracker.checkFlip(650, 1600, bounds), TextSelectionEdgeTracker::FlipAction::None);

  // Re-entering bottom zone starts a fresh 700ms dwell.
  EXPECT_TRUE(tracker.updateTouch(200, 760, bounds));
  EXPECT_EQ(tracker.checkFlip(760, 1700, bounds), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(760, 2399, bounds), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(760, 2400, bounds), TextSelectionEdgeTracker::FlipAction::NextPage);
}

TEST(TextSelectionEdgeTest, PostFlipBottomLockPreventsRunawayJumpAndUnlocksOnMoveUp) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(100, 600);
  tracker.noteFlipped(TextSelectionEdgeTracker::FlipAction::NextPage, 250, 765);

  auto page1 = fullPageBounds(true, true);

  // Holding still at the bottom after flipping stays locked on page 1's first word and never auto-flips to page 2.
  EXPECT_FALSE(tracker.updateTouch(250, 765, page1));
  EXPECT_EQ(tracker.checkFlip(765, 2000, page1), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(765, 5000, page1), TextSelectionEdgeTracker::FlipAction::None);

  // Moving up into page 1 text unlocks word tracking.
  EXPECT_TRUE(tracker.updateTouch(250, 700, page1));
  EXPECT_EQ(tracker.checkFlip(700, 5100, page1), TextSelectionEdgeTracker::FlipAction::None);

  // Now dragging back down to bottom edge can flip to page 2 after 700ms.
  EXPECT_TRUE(tracker.updateTouch(250, 760, page1));
  EXPECT_EQ(tracker.checkFlip(760, 5200, page1), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(760, 5900, page1), TextSelectionEdgeTracker::FlipAction::NextPage);
}

TEST(TextSelectionEdgeTest, ShortPageFlipUnlocksOnDownwardMoveOnNextPage) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(100, 300);
  // Flipped from a short page 0 whose text ended at y=400.
  tracker.noteFlipped(TextSelectionEdgeTracker::FlipAction::NextPage, 200, 400);

  auto page1 = fullPageBounds(true, true);
  EXPECT_FALSE(tracker.updateTouch(200, 405, page1));
  EXPECT_TRUE(tracker.updateTouch(200, 460, page1));
}

TEST(TextSelectionEdgeTest, LineOneNeverTriggersPrevFlipOnlyTopMarginDoes) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(100, 600);
  tracker.markDragged();

  auto page1 = fullPageBounds(true, true);
  page1.onFirstWord = true;

  // Holding directly on line 1 (y >= 40) must NOT flip back to page 0.
  EXPECT_TRUE(tracker.updateTouch(120, 40, page1));
  EXPECT_EQ(tracker.checkFlip(40, 1000, page1), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(40, 2500, page1), TextSelectionEdgeTracker::FlipAction::None);

  // Pushing into the top margin above line 1 (y < 36) flips back after 700ms.
  EXPECT_TRUE(tracker.updateTouch(120, 20, page1));
  EXPECT_EQ(tracker.checkFlip(20, 3000, page1), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(20, 3699, page1), TextSelectionEdgeTracker::FlipAction::None);
  EXPECT_EQ(tracker.checkFlip(20, 3700, page1), TextSelectionEdgeTracker::FlipAction::PrevPage);
}

TEST(TextSelectionEdgeTest, PostFlipTopLockUnlocksWhenReturningIntoText) {
  TextSelectionEdgeTracker tracker;
  tracker.reset(100, 600);
  tracker.noteFlipped(TextSelectionEdgeTracker::FlipAction::PrevPage, 120, 15);

  auto page0 = fullPageBounds(true, false);
  EXPECT_FALSE(tracker.updateTouch(120, 25, page0));
  EXPECT_TRUE(tracker.updateTouch(120, 50, page0));
}

TEST(TextSelectionEdgeTest, HighlightTextBudgetSupportsMultiPagePassages) {
  EXPECT_GE(HighlightEntry::MAX_TEXT_BYTES, 2048u);
}
