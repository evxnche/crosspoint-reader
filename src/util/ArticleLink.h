#pragma once

#include <string>

namespace ArticleLink {

// Web address of an article saved from the web, or empty for any other book.
std::string read(const std::string& bookPath);

}  // namespace ArticleLink
