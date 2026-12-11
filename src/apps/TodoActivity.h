#pragma once

#include "activities/Activity.h"
#include "util/TodoStore.h"

namespace apps {

class TodoActivity final : public Activity {
 public:
  TodoActivity(GfxRenderer& renderer, MappedInputManager& mappedInput) : Activity("Todo", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  void reload();
  int totalRows() const;

  todo::TodoList list;
  uint16_t openCount = 0;
  uint16_t doneCount = 0;
  int selectedIdx = 0;
};

}  // namespace apps
