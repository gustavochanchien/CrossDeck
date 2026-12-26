#include "ZMachineActivity.h"

#include "util/CompactSort.h"

#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"
#include "util/StarterZ3Story.h"

namespace apps {
namespace {

constexpr const char* kGamesDir = "/games";
constexpr const char* kSavesDir = "/.crossink/zmachine_saves";
constexpr const char* kSeedMarker = "/.crossink/.games_seeded";
constexpr const char* kStarterPath = "/games/Dont Panic.z3";
constexpr size_t kMaxTranscriptLines = 180;
constexpr uint32_t kVmSliceBudget = 5000;
constexpr uint32_t kMaxTurnWorkBudget = 400000;

constexpr const char* kQuickCommands[] = {
    "Type...",
    "look",
    "light",
    "take towel",
    "take guide",
    "read guide",
    "inventory",
    "north",
    "south",
    "east",
    "west",
    "hitch",
    "wait",
    "save",
    "restore",
};
constexpr int kQuickCommandCount = static_cast<int>(sizeof(kQuickCommands) / sizeof(kQuickCommands[0]));

std::string toLowerCopy(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string sanitizeSaveName(const std::string& name) {
  std::string out;
  out.reserve(name.size());
  for (char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') {
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    } else if (c == ' ') {
      out.push_back('_');
    }
  }
  return out.empty() ? "story" : out;
}

}  // namespace

void ZMachineActivity::ensureGamesSeeded() {
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(kSavesDir);
  Storage.ensureDirectoryExists(kGamesDir);

  if (!Storage.exists(kSeedMarker) && !Storage.exists(kStarterPath)) {
    const std::string tmpPath = std::string(kStarterPath) + ".tmp";
    HalFile f;
    if (Storage.openFileForWrite("ZMachine", tmpPath, f)) {
      const size_t written = f.write(zmachine::STARTER_Z3_STORY, zmachine::STARTER_Z3_SIZE);
      f.close();
      if (written == zmachine::STARTER_Z3_SIZE && Storage.replaceFile(tmpPath.c_str(), kStarterPath)) {
        Storage.writeFile(kSeedMarker, String("1"));
      } else {
        Storage.remove(tmpPath.c_str());
      }
    }
    return;
  }

  // Non-destructively refresh an unmodified legacy starter story ("CrossInk Z-Machine v3")
  // to the current CrossDeck branding without touching user-modified .z3 files.
  if (Storage.exists(kStarterPath)) {
    static constexpr size_t kLegacyBrandOffset = 0x0541;
    static constexpr uint8_t kLegacyBrandBytes[17] = {
        0x8e, 0x4e, 0x00, 0x13, 0xe5, 0x70, 0x92, 0x19, 0x0d,
        0x3a, 0x6a, 0x03, 0x65, 0x2c, 0xbf, 0x94, 0xe5,
    };
    bool isLegacyBundled = false;
    HalFile existing;
    if (Storage.openFileForRead("ZMachine", kStarterPath, existing)) {
      if (existing.size() == zmachine::STARTER_Z3_SIZE && existing.seek(kLegacyBrandOffset)) {
        uint8_t probe[sizeof(kLegacyBrandBytes)] = {};
        if (existing.read(probe, sizeof(probe)) == static_cast<int>(sizeof(probe)) &&
            std::memcmp(probe, kLegacyBrandBytes, sizeof(probe)) == 0) {
          isLegacyBundled = true;
        }
      }
      existing.close();
    }
    if (isLegacyBundled) {
      const std::string tmpPath = std::string(kStarterPath) + ".tmp";
      HalFile f;
      if (Storage.openFileForWrite("ZMachine", tmpPath, f)) {
        const size_t written = f.write(zmachine::STARTER_Z3_STORY, zmachine::STARTER_Z3_SIZE);
        f.close();
        if (written != zmachine::STARTER_Z3_SIZE || !Storage.replaceFile(tmpPath.c_str(), kStarterPath)) {
          Storage.remove(tmpPath.c_str());
        }
      }
    }
  }
}

void ZMachineActivity::scanStories() {
  stories.clear();
  const auto files = Storage.listFiles(kGamesDir, 64);
  for (const auto& entry : files) {
    std::string name(entry.c_str());
    if (name.empty() || name[0] == '.') continue;
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos) continue;
    const std::string ext = toLowerCopy(name.substr(dot));
    if (ext != ".z3" && ext != ".z4" && ext != ".z5") continue;

    StoryEntry se;
    se.title = name.substr(0, dot);
    se.path = std::string(kGamesDir) + "/" + name;
    se.ext = ext;
    se.savePath = std::string(kSavesDir) + "/" + sanitizeSaveName(se.title) + ".zsave";
    se.hasSave = Storage.exists(se.savePath.c_str());

    HalFile f;
    if (Storage.openFileForRead("ZMachine", se.path, f)) {
      se.sizeBytes = static_cast<uint32_t>(f.size());
      f.close();
    }
    stories.push_back(std::move(se));
  }
  compact::sort(stories.begin(), stories.end(),
                [](const StoryEntry& a, const StoryEntry& b) { return a.title < b.title; });
  if (selectedStory >= static_cast<int>(stories.size())) {
    selectedStory = std::max(0, static_cast<int>(stories.size()) - 1);
  }
}

void ZMachineActivity::appendWrappedText(const std::string& raw) {
  const int maxW = renderer.getScreenWidth() - 68;
  std::string line;
  auto pushLine = [&](const std::string& l) {
    transcript.push_back(l);
    if (transcript.size() > kMaxTranscriptLines) {
      transcript.erase(transcript.begin());
    }
  };

  size_t pos = 0;
  while (pos <= raw.size()) {
    size_t nl = raw.find('\n', pos);
    const std::string para = (nl == std::string::npos) ? raw.substr(pos) : raw.substr(pos, nl - pos);

    if (para.empty()) {
      if (!transcript.empty() && !transcript.back().empty()) pushLine("");
    } else {
      // Word-wrap paragraph cleanly for the current screen width
      size_t i = 0;
      std::string cur;
      while (i < para.size()) {
        while (i < para.size() && para[i] == ' ') ++i;
        if (i >= para.size()) break;
        size_t j = i;
        while (j < para.size() && para[j] != ' ') ++j;
        const std::string word = para.substr(i, j - i);
        const std::string cand = cur.empty() ? word : (cur + " " + word);
        if (!cur.empty() && renderer.getTextWidth(UI_10_FONT_ID, cand.c_str()) > maxW) {
          pushLine(cur);
          cur = word;
        } else {
          cur = cand;
        }
        i = j;
      }
      if (!cur.empty()) pushLine(cur);
    }

    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  scrollFromBottom = 0;
}

void ZMachineActivity::flushVmOutput() {
  const std::string& out = vm.outputBuffer();
  if (!out.empty()) {
    appendWrappedText(out);
    vm.clearOutputBuffer();
  }
  status = vm.readStatusBar();
  if (status.location.empty() && activeStory >= 0 && activeStory < static_cast<int>(stories.size())) {
    status.location = stories[static_cast<size_t>(activeStory)].title;
  }
}

void ZMachineActivity::stepVmSlice() {
  if (vm.state() != zmachine::RunState::Running) return;
  const bool hadOutput = !vm.outputBuffer().empty();
  vm.stepUntilInput(kVmSliceBudget);
  const uint32_t work = vm.lastStepWork();
  turnWorkUsed += (work > 0) ? work : kVmSliceBudget;
  const bool gotOutput = !vm.outputBuffer().empty() || hadOutput;
  flushVmOutput();

  if (vm.state() == zmachine::RunState::Running && turnWorkUsed >= kMaxTurnWorkBudget) {
    vm.abortWithError("Story exceeded step budget (possible infinite loop)");
  }

  if (vm.state() != zmachine::RunState::Running) {
    turnWorkUsed = 0;
    workingBannerShown = false;
    if (pendingSaveRefresh && activeStory >= 0 && activeStory < static_cast<int>(stories.size())) {
      stories[static_cast<size_t>(activeStory)].hasSave =
          Storage.exists(stories[static_cast<size_t>(activeStory)].savePath.c_str());
    }
    pendingSaveRefresh = false;
    dirty = true;
  } else if (!workingBannerShown || gotOutput) {
    workingBannerShown = true;
    dirty = true;
  }
}

bool ZMachineActivity::openStory(const int idx) {
  if (idx < 0 || idx >= static_cast<int>(stories.size())) return false;
  activeStory = idx;
  transcript.clear();
  scrollFromBottom = 0;
  bannerMsg.clear();
  turnWorkUsed = 0;
  workingBannerShown = false;
  pendingSaveRefresh = false;
  cmdIdx = 1;  // Default highlight to "look" or "light" (quick-tap ready)

  const auto& st = stories[static_cast<size_t>(idx)];
  if (!vm.loadFromFile(st.path, st.savePath)) {
    bannerMsg = "Load error: " + vm.errorMessage();
    return false;
  }
  mode = Mode::Playing;
  stepVmSlice();
  dirty = true;
  return true;
}

void ZMachineActivity::submitCommand(const std::string& cmd) {
  bannerMsg.clear();
  if (vm.state() == zmachine::RunState::Halted || vm.state() == zmachine::RunState::Error) {
    openStory(activeStory);
    return;
  }
  if (vm.state() == zmachine::RunState::WaitingChar) {
    const uint8_t ch = cmd.empty() ? static_cast<uint8_t>('\r') : static_cast<uint8_t>(cmd[0]);
    vm.submitChar(ch);
    turnWorkUsed = 0;
    workingBannerShown = false;
    stepVmSlice();
    dirty = true;
    return;
  }
  if (vm.state() != zmachine::RunState::WaitingLine) return;

  // Echo command cleanly (merge onto trailing prompt line if present)
  if (!transcript.empty() && (transcript.back() == ">" || transcript.back() == "> ")) {
    transcript.back() = "> " + cmd;
  } else {
    appendWrappedText("> " + cmd);
  }
  if (vm.submitLine(cmd)) {
    turnWorkUsed = 0;
    workingBannerShown = false;
    pendingSaveRefresh = (toLowerCopy(cmd) == "save");
    stepVmSlice();
  }
  dirty = true;
}

void ZMachineActivity::openKeyboardCommand() {
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, "Z-Machine Command", "", 64,
                                                     InputType::Text);
  if (!kb) return;
  startActivityForResult(std::move(kb), [this](const ActivityResult& res) {
    if (!res.isCancelled) {
      if (const auto* kr = std::get_if<KeyboardResult>(&res.data)) {
        if (!kr->text.empty()) {
          lastTypedCmd = kr->text;
          submitCommand(kr->text);
        }
      }
    }
    dirty = true;
    requestUpdate();
  });
}

void ZMachineActivity::onEnter() {
  Activity::onEnter();
  ensureGamesSeeded();
  scanStories();
  mode = Mode::StoryList;
  dirty = true;
  requestUpdate();
}

void ZMachineActivity::onExit() {
  vm.close();
  Activity::onExit();
}

void ZMachineActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (mode == Mode::StoryList) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finish();
      return;
    }
    if (!stories.empty()) {
      if (mappedInput.wasPressed(navUp)) {
        selectedStory = (selectedStory + static_cast<int>(stories.size()) - 1) % static_cast<int>(stories.size());
        dirty = true;
      } else if (mappedInput.wasPressed(navDown)) {
        selectedStory = (selectedStory + 1) % static_cast<int>(stories.size());
        dirty = true;
      } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        openStory(selectedStory);
      }
    }
  } else {
    // Playing mode — always check Back first so long/looping stories can be exited immediately.
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      vm.close();
      turnWorkUsed = 0;
      workingBannerShown = false;
      pendingSaveRefresh = false;
      scanStories();
      mode = Mode::StoryList;
      dirty = true;
    } else if (vm.state() == zmachine::RunState::Running) {
      if (mappedInput.wasPressed(navUp)) {
        const int maxScroll = std::max(0, static_cast<int>(transcript.size()) - 10);
        scrollFromBottom = std::min(maxScroll, scrollFromBottom + 6);
        dirty = true;
      } else if (mappedInput.wasPressed(navDown)) {
        scrollFromBottom = std::max(0, scrollFromBottom - 6);
        dirty = true;
      }
      stepVmSlice();
    } else if (mappedInput.wasPressed(navLeft)) {
      cmdIdx = (cmdIdx + kQuickCommandCount - 1) % kQuickCommandCount;
      dirty = true;
    } else if (mappedInput.wasPressed(navRight)) {
      cmdIdx = (cmdIdx + 1) % kQuickCommandCount;
      dirty = true;
    } else if (mappedInput.wasPressed(navUp)) {
      const int maxScroll = std::max(0, static_cast<int>(transcript.size()) - 10);
      scrollFromBottom = std::min(maxScroll, scrollFromBottom + 6);
      dirty = true;
    } else if (mappedInput.wasPressed(navDown)) {
      scrollFromBottom = std::max(0, scrollFromBottom - 6);
      dirty = true;
    } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (vm.state() == zmachine::RunState::Halted || vm.state() == zmachine::RunState::Error) {
        openStory(activeStory);
      } else if (cmdIdx == 0) {
        openKeyboardCommand();
        return;
      } else {
        submitCommand(kQuickCommands[cmdIdx]);
      }
    }
  }

  if (dirty) {
    dirty = false;
    requestUpdate();
  }
}

void ZMachineActivity::renderStoryList() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, "Interactive Fiction",
                 "Z-Machine v3-v5");

  int y = metrics.topPadding + metrics.headerHeight + 12;
  const int cardX = 32;
  const int cardW = w - 64;

  if (stories.empty()) {
    renderer.drawCenteredText(UI_12_FONT_ID, h / 2 - 20, "No story files in /games/");
    renderer.drawCenteredText(UI_10_FONT_ID, h / 2 + 12, "Copy .z3, .z4 or .z5 stories to /games/");
  } else {
    for (int i = 0; i < static_cast<int>(stories.size()); ++i) {
      if (y + 66 > h - 105) break;
      const auto& st = stories[static_cast<size_t>(i)];
      const bool sel = (i == selectedStory);
      const bool fg = efficientui::drawSelectableCard(renderer, cardX, y, cardW, 60, 8, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2,
                                                      /*fillUnselectedWhite=*/true);

      const std::string title = renderer.truncatedText(UI_12_FONT_ID, st.title.c_str(), cardW - 96, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, cardX + 14, y + 10, title.c_str(), fg, EpdFontFamily::BOLD);

      char meta[64];
      std::snprintf(meta, sizeof(meta), "%s  ·  %u KB%s", st.ext.c_str(),
                    static_cast<unsigned>((st.sizeBytes + 512) / 1024), st.hasSave ? "  ·  Saved" : "");
      renderer.drawText(SMALL_FONT_ID, cardX + 14, y + 36, meta, fg);

      // Right play pill
      const char* tag = "PLAY";
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, tag, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, cardX + cardW - tw - 16, y + 22, tag, fg, EpdFontFamily::BOLD);

      y += 68;
    }
  }

  // Tip box for Hitchhiker's Guide & Infocom stories
  const int tipY = h - 98;
  renderer.drawRoundedRect(cardX, tipY, cardW, 44, 1, 6, true);
  renderer.drawText(SMALL_FONT_ID, cardX + 12, tipY + 7, "Drop Infocom stories (e.g. Hitchhiker's Guide .z3/.z5)", true);
  renderer.drawText(SMALL_FONT_ID, cardX + 12, tipY + 24, "into /games/ on your SD card to play them here.", true);

  if (!bannerMsg.empty()) {
    renderer.drawCenteredText(SMALL_FONT_ID, tipY - 22, bannerMsg.c_str());
  }

  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints("Back", "Play", sideHoriz ? "Up" : "^", sideHoriz ? "Down" : "v");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

void ZMachineActivity::renderPlaying() const {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  // Infocom-style inverted status header bar
  const int barH = 38;
  renderer.fillRect(0, 0, w, barH, true);
  const std::string loc = renderer.truncatedText(UI_10_FONT_ID, status.location.c_str(), w - 180, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, 24, 10, loc.c_str(), false, EpdFontFamily::BOLD);

  char scoreBuf[48];
  if (status.isTimeGame) {
    std::snprintf(scoreBuf, sizeof(scoreBuf), "%02d:%02d", status.scoreOrHours, status.turnsOrMinutes);
  } else {
    std::snprintf(scoreBuf, sizeof(scoreBuf), "Score %d · Turns %d", status.scoreOrHours, status.turnsOrMinutes);
  }
  const int sw = renderer.getTextWidth(SMALL_FONT_ID, scoreBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, w - sw - 24, 12, scoreBuf, false, EpdFontFamily::BOLD);

  // Transcript area
  const int textTop = barH + 10;
  const int cmdBarH = 44;
  const int cmdBarY = h - 52 - cmdBarH - 8;
  const int textBottom = cmdBarY - 8;
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID) + 3;
  const int visibleLines = std::max(1, (textBottom - textTop) / lineH);

  const int total = static_cast<int>(transcript.size());
  const int endIdx = std::max(0, total - scrollFromBottom);
  const int startIdx = std::max(0, endIdx - visibleLines);

  int y = textTop;
  for (int i = startIdx; i < endIdx; ++i) {
    const std::string& ln = transcript[static_cast<size_t>(i)];
    const bool isEcho = (!ln.empty() && ln[0] == '>');
    renderer.drawText(UI_10_FONT_ID, 34, y, ln.c_str(), true,
                      isEcho ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    y += lineH;
  }

  if (scrollFromBottom > 0) {
    char sbuf[24];
    std::snprintf(sbuf, sizeof(sbuf), "Scrolled +%d", scrollFromBottom);
    const int sbw = renderer.getTextWidth(SMALL_FONT_ID, sbuf);
    renderer.fillRect(w - sbw - 34, textTop, sbw + 10, 18, true);
    renderer.drawText(SMALL_FONT_ID, w - sbw - 29, textTop + 2, sbuf, false);
  }

  // Command bar at bottom
  const int bx = 28;
  const int bw = w - 56;
  renderer.drawRoundedRect(bx, cmdBarY, bw, cmdBarH, 2, 8, true);

  if (vm.state() == zmachine::RunState::Running) {
    renderer.drawCenteredText(UI_10_FONT_ID, cmdBarY + 12, "Working... (Back to cancel)", true,
                              EpdFontFamily::BOLD);
  } else if (vm.state() == zmachine::RunState::Halted) {
    renderer.drawCenteredText(UI_10_FONT_ID, cmdBarY + 12, "Story ended — press Select to restart", true,
                              EpdFontFamily::BOLD);
  } else if (vm.state() == zmachine::RunState::Error) {
    const std::string err = "VM Error: " + vm.errorMessage();
    renderer.drawText(SMALL_FONT_ID, bx + 12, cmdBarY + 14,
                      renderer.truncatedText(SMALL_FONT_ID, err.c_str(), bw - 24).c_str(), true);
  } else {
    const char* curCmd = kQuickCommands[cmdIdx];
    const char* prevCmd = kQuickCommands[(cmdIdx + kQuickCommandCount - 1) % kQuickCommandCount];
    const char* nextCmd = kQuickCommands[(cmdIdx + 1) % kQuickCommandCount];

    char leftHint[32];
    char rightHint[32];
    std::snprintf(leftHint, sizeof(leftHint), "< %s", prevCmd);
    std::snprintf(rightHint, sizeof(rightHint), "%s >", nextCmd);

    renderer.drawText(SMALL_FONT_ID, bx + 10, cmdBarY + 14, leftHint, true);
    const int rw = renderer.getTextWidth(SMALL_FONT_ID, rightHint);
    renderer.drawText(SMALL_FONT_ID, bx + bw - rw - 10, cmdBarY + 14, rightHint, true);

    // Highlighted active command pill in center
    char activeLabel[40];
    std::snprintf(activeLabel, sizeof(activeLabel), "> %s", curCmd);
    const int aw = renderer.getTextWidth(UI_10_FONT_ID, activeLabel, EpdFontFamily::BOLD) + 22;
    const int ax = bx + (bw - aw) / 2;
    const bool pillFg = efficientui::drawSelectableKey(renderer, ax, cmdBarY + 6, aw, cmdBarH - 12, 6, true);
    renderer.drawText(UI_10_FONT_ID, ax + 11, cmdBarY + 11, activeLabel, pillFg, EpdFontFamily::BOLD);
  }

  const auto hints = mappedInput.mapMenuHints("Menu", (cmdIdx == 0) ? "Type" : "Run", "Scroll-", "Scroll+", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

void ZMachineActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (mode == Mode::StoryList) {
    renderStoryList();
  } else {
    renderPlaying();
  }
  renderer.displayBuffer();
}

}  // namespace apps
