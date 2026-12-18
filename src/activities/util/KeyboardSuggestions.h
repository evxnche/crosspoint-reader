#pragma once

#include <string>

// Live results the keyboard lists between its text field and its keys, for
// search fields. The owner sits below the keyboard on the activity stack, so
// it outlives it.
class KeyboardSuggestions {
 public:
  static constexpr int MAX_ROWS = 5;

  virtual ~KeyboardSuggestions() = default;
  // Recomputes the results for text. Called on the main task with the render lock held.
  virtual void update(const std::string& text) = 0;
  // Rows to list, at most MAX_ROWS.
  virtual int count() const = 0;
  // Every match, listed or not.
  virtual int total() const = 0;
  virtual const char* label(int row) const = 0;
};
