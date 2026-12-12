#include "BookProgress.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Xtc.h>

#include <algorithm>
#include <functional>

namespace {
uint32_t readLe32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
}  // namespace

int loadBookProgress(const std::string& path) {
  uint8_t data[10]{};
  if (FsHelpers::hasReflowableBookExtension(path)) {
    // Metadata objects exceed the stack budget; only the featured book is loaded, once per entry.
    auto epub = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
    if (!epub) {
      LOG_ERR("HOME", "OOM: progress metadata");
      return -1;
    }
    HalFile file;
    if (!Storage.openFileForRead("HOME", epub->getCachePath() + "/progress.bin", file)) return -1;
    const int size = file.read(data, sizeof(data));
    file.close();
    if (size != 4 && size != 6 && size != 10) return -1;
    if (!epub->load(false, true)) return -1;
    const int spine = data[0] | (data[1] << 8);
    const int page = data[2] | (data[3] << 8);
    const int total = size >= 6 ? data[4] | (data[5] << 8) : 0;
    if (epub->getSpineItemsCount() <= 0 || epub->getBookSize() == 0) return -1;
    if (spine == epub->getSpineItemsCount()) return 100;
    if (spine > epub->getSpineItemsCount()) return -1;
    const float fraction = total > 0 && page != UINT16_MAX ? std::clamp(float(page) / total, 0.0f, 1.0f) : 0;
    return std::clamp(static_cast<int>(epub->calculateProgress(spine, fraction) * 100 + 0.5f), 0, 100);
  }
  if (FsHelpers::hasXtcExtension(path)) {
    const std::string cachePath = "/.crosspoint/xtc_" + std::to_string(std::hash<std::string>{}(path));
    HalFile file;
    if (!Storage.openFileForRead("HOME", cachePath + "/progress.bin", file) || file.read(data, 4) != 4) return -1;
    file.close();
    const uint32_t page = readLe32(data);

    // Read only the 8-byte XTC header prefix (magic + version + pageCount) instead
    // of allocating XtcParser and parsing the full page/chapter tables.
    uint8_t hdr[8]{};
    HalFile xtcFile;
    if (!Storage.openFileForRead("HOME", path.c_str(), xtcFile) || xtcFile.read(hdr, sizeof(hdr)) != sizeof(hdr)) {
      return -1;
    }
    xtcFile.close();
    const uint32_t magic = readLe32(hdr);
    if (magic != xtc::XTC_MAGIC && magic != xtc::XTCH_MAGIC) return -1;
    const uint16_t pageCount = static_cast<uint16_t>(hdr[6] | (hdr[7] << 8));
    if (pageCount == 0) return -1;
    if (page >= pageCount) return 100;
    return static_cast<int>(((page + 1) * 100) / pageCount);
  }
  return -1;
}
