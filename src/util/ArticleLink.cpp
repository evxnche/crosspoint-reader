#include "ArticleLink.h"

#include <ZipFile.h>

#include <cstdlib>
#include <memory>
#include <string_view>
#include <utility>

#include "activities/browser/ArticleSyncActivity.h"

namespace {

// Where Reader Inbox puts the package file in every EPUB it builds.
constexpr const char* OPF_PATH = "OEBPS/content.opf";
constexpr std::string_view OPEN_TAG = "<dc:source>";
constexpr std::string_view CLOSE_TAG = "</dc:source>";

void unescapeXml(std::string& text) {
  // &amp; last, so that "&amp;lt;" becomes "&lt;" and no more.
  constexpr std::pair<std::string_view, char> ENTITIES[] = {
      {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&amp;", '&'}};
  for (const auto& [entity, character] : ENTITIES) {
    for (size_t at = text.find(entity); at != std::string::npos; at = text.find(entity, at + 1)) {
      text.replace(at, entity.size(), 1, character);
    }
  }
}

}  // namespace

std::string ArticleLink::read(const std::string& bookPath) {
  if (bookPath.rfind(std::string(ArticleSyncActivity::FOLDER) + "/", 0) != 0) return {};
  size_t size = 0;
  const std::unique_ptr<uint8_t, decltype(&free)> opf(ZipFile(bookPath).readFileToMemory(OPF_PATH, &size), &free);
  if (!opf) return {};

  const std::string_view package(reinterpret_cast<const char*>(opf.get()), size);
  const size_t open = package.find(OPEN_TAG);
  const size_t start = open + OPEN_TAG.size();
  const size_t end = open == std::string_view::npos ? open : package.find(CLOSE_TAG, start);
  if (end == std::string_view::npos) return {};
  std::string url(package.substr(start, end - start));
  unescapeXml(url);
  return url.rfind("http", 0) == 0 ? url : std::string();
}
