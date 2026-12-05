#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>

// Pure edge-dwell and post-flip state machine for press-hold-and-drag
// multi-page text selection. Kept header-only so host tests can verify every
// timing and geometry boundary without ESP32/display dependencies.
struct TextSelectionEdgeTracker {
  static constexpr unsigned long DWELL_MS = 700;
  static constexpr int DRAG_THRESHOLD_PX = 12;
  static constexpr int BOTTOM_EDGE_PX = 44;
  static constexpr int TOP_TEXT_CLEARANCE_PX = 4;
  static constexpr int TOP_MIN_STRIP_PX = 16;
  static constexpr int POST_FLIP_RELEASE_PX = 24;

  enum class PostFlipLock : uint8_t { None, FromBottom, FromTop };

  enum class FlipAction : uint8_t { None, NextPage, PrevPage };

  struct PageBounds {
    int firstWordY = 0;
    int lastWordY = 0;
    int lastWordBottom = 0;
    int screenHeight = 800;
    bool onFirstWord = false;
    bool onLastWord = false;
    bool canFlipNext = false;
    bool canFlipPrev = false;
  };

  int initialTouchX = 0;
  int initialTouchY = 0;
  bool dragged = false;
  PostFlipLock postFlipLock = PostFlipLock::None;
  int flipTouchX = 0;
  int flipTouchY = 0;
  int8_t dwellDir = 0;  // -1 = prev, 0 = none, +1 = next
  unsigned long dwellSinceMs = 0;

  void reset(const int startX, const int startY) {
    initialTouchX = startX;
    initialTouchY = startY;
    dragged = false;
    postFlipLock = PostFlipLock::None;
    flipTouchX = 0;
    flipTouchY = 0;
    dwellDir = 0;
    dwellSinceMs = 0;
  }

  void markDragged() { dragged = true; }

  // Call whenever the finger is held at (x, y). Returns true when word
  // hit-testing should update `focus`, or false while waiting for the finger
  // to move off the flip edge after a page turn.
  bool updateTouch(const int x, const int y, const PageBounds& bounds) {
    if (!dragged && (std::abs(x - initialTouchX) >= DRAG_THRESHOLD_PX ||
                     std::abs(y - initialTouchY) >= DRAG_THRESHOLD_PX)) {
      dragged = true;
    }

    if (postFlipLock == PostFlipLock::FromBottom) {
      const int bottomExitY = std::min(bounds.lastWordBottom, bounds.screenHeight - BOTTOM_EDGE_PX);
      const int movedPx = std::max(std::abs(x - flipTouchX), std::abs(y - flipTouchY));
      if (movedPx >= POST_FLIP_RELEASE_PX && y < bottomExitY) {
        postFlipLock = PostFlipLock::None;
        return true;
      }
      return false;
    }

    if (postFlipLock == PostFlipLock::FromTop) {
      const int movedPx = std::max(std::abs(x - flipTouchX), std::abs(y - flipTouchY));
      if (movedPx >= POST_FLIP_RELEASE_PX && y >= bounds.firstWordY) {
        postFlipLock = PostFlipLock::None;
        return true;
      }
      return false;
    }

    return true;
  }

  // Evaluate edge dwell AFTER `focus` has been updated for this tick.
  FlipAction checkFlip(const int y, const unsigned long nowMs, const PageBounds& bounds) {
    if (!dragged || postFlipLock != PostFlipLock::None) {
      dwellDir = 0;
      return FlipAction::None;
    }

    const int bottomStripY = bounds.screenHeight - BOTTOM_EDGE_PX;
    const bool wantNext = bounds.canFlipNext &&
                          (y >= bottomStripY || y >= bounds.lastWordBottom ||
                           (bounds.onLastWord && y >= bounds.lastWordY));

    const int topThreshold = std::max(TOP_MIN_STRIP_PX, bounds.firstWordY - TOP_TEXT_CLEARANCE_PX);
    const bool inTopMargin =
        y < topThreshold && (bounds.firstWordY >= TOP_MIN_STRIP_PX + TOP_TEXT_CLEARANCE_PX || bounds.onFirstWord);
    const bool wantPrev = bounds.canFlipPrev && inTopMargin;

    const int8_t desired = wantNext ? 1 : (wantPrev ? -1 : 0);
    if (desired == 0) {
      dwellDir = 0;
      return FlipAction::None;
    }

    if (dwellDir != desired) {
      dwellDir = desired;
      dwellSinceMs = nowMs;
      return FlipAction::None;
    }

    if (nowMs - dwellSinceMs >= DWELL_MS) {
      dwellDir = 0;
      return desired > 0 ? FlipAction::NextPage : FlipAction::PrevPage;
    }
    return FlipAction::None;
  }

  void noteFlipped(const FlipAction action, const int touchX, const int touchY) {
    dragged = true;
    dwellDir = 0;
    flipTouchX = touchX;
    flipTouchY = touchY;
    postFlipLock = action == FlipAction::NextPage ? PostFlipLock::FromBottom : PostFlipLock::FromTop;
  }
};
