#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/QrWalletStore.h"

namespace apps {

class QrWalletActivity final : public Activity {
 public:
  QrWalletActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("QrWallet", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  enum class Mode : uint8_t {
    List = 0,
    ShowQr = 1,
  };

  void reloadItems();
  void renderList();
  void renderFullQr();

  Mode mode = Mode::List;
  std::vector<qrwallet::QrItem> items;
  int selectedIdx = 0;
  std::string pendingDeleteId;
};

}  // namespace apps
