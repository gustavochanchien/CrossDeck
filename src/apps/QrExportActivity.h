#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"

namespace apps {

// Zero-Wi-Fi QR export screen usable by any Native or WASM CrossInk app.
// Renders one or more scannable QR pages via QrUtils with 6-button paging.
class QrExportActivity final : public Activity {
 public:
  QrExportActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title, std::string payload,
                   std::string subtitle = {});

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  std::string title;
  std::string subtitle;
  size_t rawBytes = 0;
  std::vector<std::string> chunks;
  size_t pageIndex = 0;
};

}  // namespace apps
