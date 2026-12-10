#pragma once

#include <string>
#include <vector>

#include "OpdsServerStore.h"
#include "activities/Activity.h"

// Fetches web clips and new articles from Reader Inbox, then returns home. Book
// highlights that changed since the last run are sent to it on the way.
// X posts land in /Articles/X and web pages in /Articles/Web.
//
// The inbox is configured as an ordinary OPDS server (its URL ends in
// /api/opds), so the same entry also browses it in the catalog browser; this
// screen reads the sibling /api/articles list instead and fetches the EPUBs
// it does not have. Downloaded ids are remembered, so an article deleted on
// the device is not fetched again.
class ArticleSyncActivity final : public Activity {
 public:
  ArticleSyncActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, OpdsServer server)
      : Activity("ArticleSync", renderer, mappedInput), server(std::move(server)) {}

  static constexpr const char* FOLDER = "/Articles";

  // The configured inbox, if any: the first OPDS server whose URL ends in /api/opds.
  static bool findInboxServer(OpdsServer& out);

  // In an article list folder, reorders `files` newest download first; names
  // this device never downloaded keep their order after them. Elsewhere a no-op.
  static void sortNewestFirst(const std::string& folder, std::vector<std::string>& files);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == State::Connecting || state == State::Working; }

 private:
  enum class State { Connecting, Working, Finished, Done };
  enum class Outcome { None, UpToDate, ClipsOnly, Failed };

  struct Pending {
    std::string id;
    std::string title;
    std::string href;
    const char* folder;
  };

  void onWifiReady(bool connected);
  void sync();
  void syncHighlights(size_t& added);
  void backUpHighlights();
  bool fetchPending(std::vector<Pending>& out);
  bool pollCancel();
  std::string destinationFor(const Pending& article) const;
  void loadSynced();
  void saveSynced() const;
  void stopWifi();
  void markDone();
  void showOutcome(Outcome result);
  int openClipsButtonY() const;

  OpdsServer server;
  State state = State::Connecting;
  Outcome outcome = Outcome::None;
  bool opened = false;
  bool wifiUsed = false;
  size_t clipsAdded = 0;
  std::string statusLine;

  // Progress of the current run.
  int total = 0;
  int current = 0;
  std::string currentTitle;
  size_t bytesDone = 0;
  size_t bytesTotal = 0;

  std::vector<std::string> synced;  // ids already downloaded, oldest first
  bool cancel = false;
};
