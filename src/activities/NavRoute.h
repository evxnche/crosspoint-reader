#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Lightweight description of a top-level screen so ActivityManager can keep a
// phone-like Back history without keeping heavy activities resident in RAM.
struct NavRoute {
  enum class Kind : uint8_t {
    Home,
    HomeMore,
    Highlights,
    Library,
    FileBrowser,
    Settings,
    Plan,
    FileTransfer,
    OpdsServerList,
  };

  Kind kind = Kind::Home;
  std::string path;    // Highlights: open book path; FileBrowser: current folder
  int selected = 0;    // Restored row selection
  int scrollTop = 0;   // Restored list viewport top
  bool flag = false;   // Highlights: showingSent; Library: startInSearch
  size_t offset = 0;   // Highlights: sentOffset

  bool operator==(const NavRoute& other) const {
    return kind == other.kind && path == other.path && selected == other.selected && scrollTop == other.scrollTop &&
           flag == other.flag && offset == other.offset;
  }
};
