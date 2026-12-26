#pragma once

// Adapted from yokki-vans/InkPointX src/util/SleepImageInstaller.h (dev
// branch), used under the MIT License (see licenses/borrowed-code.txt).

#include <string>

namespace SleepImageInstaller {

// The root image every custom sleep mode tries first
// (SleepActivity::renderCustomSleepScreen).
constexpr char INSTALLED_IMAGE_PATH[] = "/sleep.bmp";

// True for the formats install() accepts: JPEG and PNG (converted on the
// device) and BMP (copied as-is).
bool canInstall(const std::string& sourcePath);

// Converts a JPEG or PNG on the SD card to a screen-sized 2-bit BMP with the
// cover converters already in the firmware (or copies a BMP), then swaps it in
// as /sleep.bmp. The image is written beside the target and published with
// Storage.replaceFile(), so a failed or interrupted install keeps the previous
// sleep image. `crop` fills the screen instead of fitting the whole image.
bool install(const std::string& sourcePath, bool crop);

// Puts /sleep.bmp back from the .bak an interrupted replaceFile() leaves when
// power drops between its two renames. Cheap: one or two exists() calls.
void recoverInterruptedInstall();

}  // namespace SleepImageInstaller
