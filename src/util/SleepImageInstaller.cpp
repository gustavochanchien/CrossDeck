// Adapted from yokki-vans/InkPointX src/util/SleepImageInstaller.cpp (dev
// branch), used under the MIT License (see licenses/borrowed-code.txt).
// CrossDeck changes: publishes through Storage.replaceFile() (its .bak swap
// replaces the hand-rolled backup rename), copies BMPs through a heap buffer,
// and clears the converted sleep caches after a successful install.

#include "SleepImageInstaller.h"

#include <Bitmap.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <Memory.h>
#include <PngToBmpConverter.h>

#include <cstdint>

#include "util/BookCacheUtils.h"

namespace {
// Shared with BmpViewerActivity's "Set Cover" path: both publish over /sleep.bmp.
constexpr char TEMP_IMAGE_PATH[] = "/sleep.bmp.tmp";
constexpr char BACKUP_IMAGE_PATH[] = "/sleep.bmp.bak";
// Heap, not stack: a BMP copy chunk this size would be most of a task stack.
constexpr size_t COPY_CHUNK_BYTES = 1024;

// Headers parse and the file holds every pixel row they promise.
bool isCompleteBmp(const char* path) {
  HalFile file;
  if (!Storage.openFileForRead("SLPIMG", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;
  const uint64_t pixelBytes = static_cast<uint64_t>(bitmap.getRowBytes()) * static_cast<uint64_t>(bitmap.getHeight());
  return file.fileSize64() >= pixelBytes;
}

bool copyFile(HalFile& source, HalFile& destination) {
  auto buffer = makeUniqueNoThrow<uint8_t[]>(COPY_CHUNK_BYTES);
  if (!buffer) {
    LOG_ERR("SLPIMG", "OOM: copy buffer (%u bytes)", static_cast<unsigned>(COPY_CHUNK_BYTES));
    return false;
  }
  while (true) {
    const int bytesRead = source.read(buffer.get(), COPY_CHUNK_BYTES);
    if (bytesRead < 0) return false;
    if (bytesRead == 0) return true;
    if (destination.write(buffer.get(), static_cast<size_t>(bytesRead)) != static_cast<size_t>(bytesRead)) {
      return false;
    }
  }
}
}  // namespace

namespace SleepImageInstaller {

bool canInstall(const std::string& sourcePath) {
  return FsHelpers::hasJpgExtension(sourcePath) || FsHelpers::hasPngExtension(sourcePath) ||
         FsHelpers::hasBmpExtension(sourcePath);
}

void recoverInterruptedInstall() {
  if (!Storage.exists(INSTALLED_IMAGE_PATH) && Storage.exists(BACKUP_IMAGE_PATH) &&
      !Storage.rename(BACKUP_IMAGE_PATH, INSTALLED_IMAGE_PATH)) {
    LOG_ERR("SLPIMG", "Could not restore %s from backup", INSTALLED_IMAGE_PATH);
  }
}

bool install(const std::string& sourcePath, const bool crop) {
  if (!canInstall(sourcePath)) {
    LOG_ERR("SLPIMG", "Unsupported sleep image: %s", sourcePath.c_str());
    return false;
  }
  recoverInterruptedInstall();
  // Already installed: nothing to convert, but report whether it is usable.
  if (sourcePath == INSTALLED_IMAGE_PATH) return isCompleteBmp(INSTALLED_IMAGE_PATH);

  if (Storage.exists(TEMP_IMAGE_PATH)) Storage.remove(TEMP_IMAGE_PATH);

  bool converted = false;
  {
    HalFile source;
    if (!Storage.openFileForRead("SLPIMG", sourcePath, source)) return false;
    HalFile destination;
    if (!Storage.openFileForWrite("SLPIMG", TEMP_IMAGE_PATH, destination)) return false;

    if (FsHelpers::hasJpgExtension(sourcePath)) {
      converted = JpegToBmpConverter::jpegFileToBmpStream(source, destination, crop);
    } else if (FsHelpers::hasPngExtension(sourcePath)) {
      converted = PngToBmpConverter::pngFileToBmpStream(source, destination, crop);
    } else {
      converted = copyFile(source, destination);
    }
    destination.flush();
    // Close both before the temp is reopened, validated, and renamed.
    source.close();
    converted = destination.close() && converted;
  }

  if (!converted || !isCompleteBmp(TEMP_IMAGE_PATH)) {
    LOG_ERR("SLPIMG", "Could not convert %s to a sleep image", sourcePath.c_str());
    Storage.remove(TEMP_IMAGE_PATH);
    return false;
  }

  // replaceFile() keeps /sleep.bmp.bak until the new image is in place, so a
  // failed swap leaves the previous sleep image rather than none.
  if (!Storage.replaceFile(TEMP_IMAGE_PATH, INSTALLED_IMAGE_PATH)) {
    LOG_ERR("SLPIMG", "Could not publish %s", INSTALLED_IMAGE_PATH);
    Storage.remove(TEMP_IMAGE_PATH);
    return false;
  }

  // Drop screen-sized conversions of the previous image.
  sleepImageChanged(INSTALLED_IMAGE_PATH);
  LOG_INF("SLPIMG", "Installed %s as %s", sourcePath.c_str(), INSTALLED_IMAGE_PATH);
  return true;
}

}  // namespace SleepImageInstaller
