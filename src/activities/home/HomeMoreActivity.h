#pragma once

#include "activities/UiListActivity.h"

// The home screen's "+" menu: everything the reading list does not cover.
class HomeMoreActivity final : public UiListActivity {
 public:
  HomeMoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("HomeMore", renderer, mappedInput) {}

  void onEnter() override;

 private:
  enum class Row : uint8_t { GetNew, Library, BrowseFiles, Highlights, Plan, FileTransfer, OpdsBrowser };
  static constexpr int MAX_ROWS = 7;

  int listCount() const override { return rowCount; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

  freeink::ui::ListItem rowItems[MAX_ROWS]{};
  Row rows[MAX_ROWS]{};
  int rowCount = 0;
};
