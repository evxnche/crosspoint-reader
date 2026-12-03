#include "BookCacheUtils.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Pdf.h>
#include <Txt.h>
#include <Xtc.h>

namespace {
void removeProgressFiles(const std::string& cachePath, const bool includeLinks) {
  if (cachePath.empty()) return;
  const std::string progressPath = cachePath + "/progress.bin";
  const std::string tmpPath = cachePath + "/progress.bin.tmp";
  if (Storage.exists(progressPath.c_str())) Storage.remove(progressPath.c_str());
  if (Storage.exists(tmpPath.c_str())) Storage.remove(tmpPath.c_str());
  if (includeLinks) {
    const std::string linksPath = cachePath + "/links.bin";
    if (Storage.exists(linksPath.c_str())) Storage.remove(linksPath.c_str());
  }
}
}  // namespace

bool isBookCacheDirectoryName(const char* name) {
  if (!name) {
    return false;
  }

  constexpr char EPUB_PREFIX[] = "epub_";
  constexpr char TXT_PREFIX[] = "txt_";
  constexpr char XTC_PREFIX[] = "xtc_";
  constexpr char PDF_PREFIX[] = "pdf_";

  return strncmp(name, EPUB_PREFIX, std::size(EPUB_PREFIX) - 1) == 0 ||
         strncmp(name, TXT_PREFIX, std::size(TXT_PREFIX) - 1) == 0 ||
         strncmp(name, XTC_PREFIX, std::size(XTC_PREFIX) - 1) == 0 ||
         strncmp(name, PDF_PREFIX, std::size(PDF_PREFIX) - 1) == 0;
}

void clearBookCache(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) {
    Epub(path, "/.crosspoint").clearCache();
  } else if (FsHelpers::hasXtcExtension(path)) {
    Xtc(path, "/.crosspoint").clearCache();
  } else if (FsHelpers::hasTxtExtension(path) || FsHelpers::hasMarkdownExtension(path)) {
    Txt(path, "/.crosspoint").clearCache();
  } else if (FsHelpers::hasPdfExtension(path)) {
    // Drops the extracted text too, so the next open re-parses the document.
    Pdf(path, "/.crosspoint").clearCache();
  } else {
    return;
  }
  LOG_DBG("BookCache", "Done checking metadata cache for: %s", path.c_str());
}

void clearBookProgress(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) {
    removeProgressFiles(Epub(path, "/.crosspoint").getCachePath(), true);
  } else if (FsHelpers::hasXtcExtension(path)) {
    removeProgressFiles(Xtc(path, "/.crosspoint").getCachePath(), false);
  } else if (FsHelpers::hasTxtExtension(path) || FsHelpers::hasMarkdownExtension(path)) {
    removeProgressFiles(Txt(path, "/.crosspoint").getCachePath(), false);
  } else if (FsHelpers::hasPdfExtension(path)) {
    const Pdf pdf(path, "/.crosspoint");
    removeProgressFiles(Txt(pdf.getTextPath(), "/.crosspoint").getCachePath(), false);
  } else {
    return;
  }
  LOG_DBG("BookCache", "Cleared saved progress for: %s", path.c_str());
}
