#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"

namespace apps {

class CalculatorActivity final : public Activity {
 public:
  CalculatorActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Calculator", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  void pressCurrentKey();

  static constexpr int ROWS = 6;
  static constexpr int COLS = 4;

  int selRow = 3;
  int selCol = 0;
  std::string expr;
  std::string statusLine;
  double lastAns = 0.0;
  bool justEvaluated = false;
  std::vector<std::string> tape;
};

}  // namespace apps
