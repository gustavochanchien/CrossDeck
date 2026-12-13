#pragma once

#include <functional>
#include <string>

#include "MappedInputManager.h"
#include "activities/Activity.h"

class BmpViewerActivity final : public Activity {
 public:
  BmpViewerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string filePath);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  void loadSiblingImages();
  void applyPendingNavigation();
  void doSetSleepCover();
  bool canSetSleepCover() const;
  bool renderImage(const std::string& path, bool hasPrevious, bool hasNext, bool canSetCover);
  bool saveJpegSleepCover(const std::string& path);

  std::string filePath;
  std::vector<std::string> siblingImages;
  int currentImageIndex = -1;
  int pendingNavDelta = 0;
};
