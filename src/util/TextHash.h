#pragma once

#include <cstdint>
#include <string_view>

// FNV-1a. Cheap, not secure: tells texts apart and notices changed ones.
constexpr uint32_t textHash(const std::string_view text) {
  uint32_t hash = 2166136261u;
  for (const char c : text) {
    hash ^= static_cast<uint8_t>(c);
    hash *= 16777619u;
  }
  return hash;
}
