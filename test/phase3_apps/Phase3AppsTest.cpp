#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "apps/CalcEngine.h"
#include "apps/FluidEngine.h"
#include "apps/GridNav.h"
#include "apps/MinesweeperGame.h"
#include "util/StarterZ3Story.h"
#include "util/ZMachine.h"

TEST(CalcEngineTest, PrecedenceParensAndPowers) {
  auto r1 = calc::evaluate("2 + 3 * 4");
  ASSERT_TRUE(r1.ok);
  EXPECT_NEAR(r1.value, 14.0, 1e-9);

  auto r2 = calc::evaluate("(2 + 3) * 4");
  ASSERT_TRUE(r2.ok);
  EXPECT_NEAR(r2.value, 20.0, 1e-9);

  // Right-associative power: 2^3^2 == 2^9 == 512
  auto r3 = calc::evaluate("2^3^2");
  ASSERT_TRUE(r3.ok);
  EXPECT_NEAR(r3.value, 512.0, 1e-9);

  auto r4 = calc::evaluate("-5 + 12 / 3");
  ASSERT_TRUE(r4.ok);
  EXPECT_NEAR(r4.value, -1.0, 1e-9);
}

TEST(CalcEngineTest, ScientificFunctionsAndAns) {
  auto r1 = calc::evaluate("sqrt(144) + sin(90) + cos(0)");
  ASSERT_TRUE(r1.ok);
  EXPECT_NEAR(r1.value, 14.0, 1e-9);

  auto r2 = calc::evaluate("ANS * 2.5", 14.0);
  ASSERT_TRUE(r2.ok);
  EXPECT_NEAR(r2.value, 35.0, 1e-9);

  auto r3 = calc::evaluate("10 % 3");
  ASSERT_TRUE(r3.ok);
  EXPECT_NEAR(r3.value, 1.0, 1e-9);
}

TEST(CalcEngineTest, ErrorHandling) {
  EXPECT_FALSE(calc::evaluate("1 / 0").ok);
  EXPECT_FALSE(calc::evaluate("sqrt(-4)").ok);
  EXPECT_FALSE(calc::evaluate("(2 + 3").ok);
  EXPECT_FALSE(calc::evaluate("ln(0)").ok);
}

TEST(MinesweeperGameTest, SafeFirstClickFloodFillAndWin) {
  minesweeper::Game g;
  g.reset(minesweeper::Difficulty::Easy);  // 9x9, 10 mines
  EXPECT_EQ(g.getStatus(), minesweeper::Status::Ready);

  // First click at center must guarantee a safe 3x3 opening
  ASSERT_TRUE(g.reveal(4, 4, 12345u));
  EXPECT_EQ(g.getStatus(), minesweeper::Status::Playing);
  for (int dy = -1; dy <= 1; ++dy) {
    for (int dx = -1; dx <= 1; ++dx) {
      EXPECT_FALSE(g.at(4 + dx, 4 + dy).mine);
    }
  }

  // Reveal all non-mine cells -> must reach Won
  for (int y = 0; y < g.height(); ++y) {
    for (int x = 0; x < g.width(); ++x) {
      if (!g.at(x, y).mine) {
        g.reveal(x, y, 12345u);
      } else {
        g.toggleFlag(x, y);
      }
    }
  }
  EXPECT_EQ(g.getStatus(), minesweeper::Status::Won);
  EXPECT_EQ(g.minesRemaining(), 0);
}

TEST(MinesweeperGameTest, FlagBlocksRevealAndMineHitLoses) {
  minesweeper::Game g;
  g.reset(minesweeper::Difficulty::Easy);
  g.reveal(0, 0, 99u);
  ASSERT_EQ(g.getStatus(), minesweeper::Status::Playing);

  // Find a hidden mine and flag it
  int mx = -1, my = -1;
  for (int y = 0; y < g.height() && mx < 0; ++y) {
    for (int x = 0; x < g.width(); ++x) {
      if (g.at(x, y).mine) {
        mx = x;
        my = y;
        break;
      }
    }
  }
  ASSERT_GE(mx, 0);
  g.toggleFlag(mx, my);
  EXPECT_TRUE(g.at(mx, my).flagged);
  // Revealing a flagged cell does nothing (still Playing)
  EXPECT_FALSE(g.reveal(mx, my, 99u));
  EXPECT_EQ(g.getStatus(), minesweeper::Status::Playing);

  // Unflagging and revealing the mine triggers Lost
  g.toggleFlag(mx, my);
  g.reveal(mx, my, 99u);
  EXPECT_EQ(g.getStatus(), minesweeper::Status::Lost);
}

TEST(ZMachineTest, StarterDontPanicFullPlaythroughAndSaveRestore) {
  fake_storage::clear();
  const std::string savePath = "/.crossink/zmachine_saves/test.zsave";

  zmachine::ZMachine vm;
  ASSERT_TRUE(vm.loadFromMemory(zmachine::STARTER_Z3_STORY, zmachine::STARTER_Z3_SIZE, savePath))
      << vm.errorMessage();
  EXPECT_EQ(vm.version(), 3);

  ASSERT_EQ(vm.stepUntilInput(), zmachine::RunState::WaitingLine) << vm.errorMessage();
  std::string out = vm.outputBuffer();
  EXPECT_NE(out.find("DON'T PANIC"), std::string::npos) << out;
  EXPECT_NE(out.find("pitch dark"), std::string::npos) << out;
  vm.clearOutputBuffer();

  auto send = [&](const std::string& cmd) -> std::string {
    EXPECT_TRUE(vm.submitLine(cmd)) << "submitLine failed for: " << cmd;
    vm.stepUntilInput();
    std::string s = vm.outputBuffer();
    vm.clearOutputBuffer();
    return s;
  };

  // Turn on bedroom light (+10)
  out = send("light");
  EXPECT_NE(out.find("Warm light floods your bedroom"), std::string::npos) << out;
  EXPECT_EQ(vm.readStatusBar().scoreOrHours, 10);

  // Take towel (+10) and take guide (+10)
  out = send("take towel");
  EXPECT_NE(out.find("towel"), std::string::npos) << out;
  out = send("take guide");
  EXPECT_NE(out.find("e-ink screen gleams"), std::string::npos) << out;
  EXPECT_EQ(vm.readStatusBar().scoreOrHours, 30);

  // Read the Guide
  out = send("read guide");
  EXPECT_NE(out.find("DON'T PANIC"), std::string::npos) << out;

  // Save snapshot in bedroom!
  out = send("save");
  EXPECT_NE(out.find("Game saved to SD card"), std::string::npos) << out;
  ASSERT_TRUE(Storage.exists(savePath.c_str()));

  // Walk south -> Front Lawn -> east -> The Horse & Groom Pub
  out = send("south");
  EXPECT_NE(out.find("Front Lawn"), std::string::npos) << out;
  EXPECT_EQ(vm.readStatusBar().location, "Front Lawn");

  out = send("east");
  EXPECT_NE(out.find("The Horse & Groom Pub"), std::string::npos) << out;
  EXPECT_NE(out.find("overhead - say hitch"), std::string::npos) << out;
  EXPECT_EQ(vm.readStatusBar().location, "The Horse & Groom Pub");

  // Hitch a ride -> win (+10 => 40/40) and Halt!
  out = send("hitch");
  EXPECT_NE(out.find("YOU WIN"), std::string::npos) << out;
  EXPECT_EQ(vm.readStatusBar().scoreOrHours, 40);
  EXPECT_EQ(vm.state(), zmachine::RunState::Halted);

  // Reload and verify snapshot restore brings us cleanly back to Dark Bedroom at score 30!
  zmachine::ZMachine vm2;
  ASSERT_TRUE(vm2.loadFromMemory(zmachine::STARTER_Z3_STORY, zmachine::STARTER_Z3_SIZE, savePath));
  ASSERT_EQ(vm2.stepUntilInput(), zmachine::RunState::WaitingLine);
  vm2.clearOutputBuffer();
  ASSERT_TRUE(vm2.submitLine("restore"));
  ASSERT_EQ(vm2.stepUntilInput(), zmachine::RunState::WaitingLine);
  EXPECT_EQ(vm2.readStatusBar().scoreOrHours, 30);
  EXPECT_EQ(vm2.readStatusBar().location, "Dark Bedroom");
}

TEST(GridNavTest, WrapsRowsOnLeftRightAndColumnsOnUpDown) {
  int c = 3, r = 0;  // top-right of 4x3 grid
  apps::GridNav::stepRight(c, r, 4, 3);
  EXPECT_EQ(c, 0);
  EXPECT_EQ(r, 1);

  apps::GridNav::stepLeft(c, r, 4, 3);
  EXPECT_EQ(c, 3);
  EXPECT_EQ(r, 0);

  // Left from (0,0) wraps to bottom-right (3,2)
  c = 0;
  r = 0;
  apps::GridNav::stepLeft(c, r, 4, 3);
  EXPECT_EQ(c, 3);
  EXPECT_EQ(r, 2);

  // Down from bottom of col 1 wraps to top of col 2!
  c = 1;
  r = 2;
  apps::GridNav::stepDown(c, r, 4, 3);
  EXPECT_EQ(c, 2);
  EXPECT_EQ(r, 0);

  // Up from top of col 2 wraps to bottom of col 1!
  apps::GridNav::stepUp(c, r, 4, 3);
  EXPECT_EQ(c, 1);
  EXPECT_EQ(r, 2);

  // Up from (0,0) wraps to bottom-right (3,2)
  c = 0;
  r = 0;
  apps::GridNav::stepUp(c, r, 4, 3);
  EXPECT_EQ(c, 3);
  EXPECT_EQ(r, 2);
}

TEST(FluidEngineTest, FixedPoint400ParticlesSettleAndStayInBounds) {
  fluid::FluidEngine eng;
  eng.configure(440, 500, 400, 3);
  eng.resetParticles();
  ASSERT_EQ(eng.count(), 400);

  long initialSumY = 0;
  for (int i = 0; i < eng.count(); ++i) initialSumY += eng.particlePxY(i);

  // Simulate 30 substeps under downward gravity with central baffle
  for (int s = 0; s < 30; ++s) {
    eng.step(0, 256, true);
  }

  long finalSumY = 0;
  for (int i = 0; i < eng.count(); ++i) {
    const int x = eng.particlePxX(i);
    const int y = eng.particlePxY(i);
    EXPECT_GE(x, 0);
    EXPECT_LE(x, eng.width());
    EXPECT_GE(y, 0);
    EXPECT_LE(y, eng.height());
    finalSumY += y;
  }
  // Particles must visibly fall downward under gravity
  EXPECT_GT(finalSumY, initialSumY);
}

TEST(FluidEngineTest, AllPresetsSettleCalmlyWithoutPopcornBouncing) {
  constexpr int presets[4][2] = {{96, 7}, {180, 5}, {280, 4}, {400, 3}};
  for (const auto& preset : presets) {
    fluid::FluidEngine eng;
    eng.configure(440, 500, preset[0], preset[1]);
    eng.resetParticles();

    // Verify per-frame (2-substep) travel stays smooth & bounded (no teleportation)
    int prevX[fluid::FluidEngine::MAX_PARTICLES]{};
    int prevY[fluid::FluidEngine::MAX_PARTICLES]{};
    for (int i = 0; i < eng.count(); ++i) {
      prevX[i] = eng.particlePxX(i);
      prevY[i] = eng.particlePxY(i);
    }

    int maxFrameJumpPx = 0;
    for (int frame = 0; frame < 85; ++frame) {
      eng.step(0, 256, true);
      eng.step(0, 256, true);
      for (int i = 0; i < eng.count(); ++i) {
        const int x = eng.particlePxX(i);
        const int y = eng.particlePxY(i);
        const int dx = std::abs(x - prevX[i]);
        const int dy = std::abs(y - prevY[i]);
        maxFrameJumpPx = std::max(maxFrameJumpPx, std::max(dx, dy));
        prevX[i] = x;
        prevY[i] = y;
      }
    }
    EXPECT_LE(maxFrameJumpPx, 20);

    // After settling (170 substeps), average particle speed must decay cleanly (no popcorn oscillation)
    long speedSumQ4 = 0;
    for (int i = 0; i < eng.count(); ++i) {
      speedSumQ4 += std::abs(eng.particleVxQ4(i)) + std::abs(eng.particleVyQ4(i));
      EXPECT_GE(eng.particlePxX(i), 0);
      EXPECT_LE(eng.particlePxX(i), eng.width());
      EXPECT_GE(eng.particlePxY(i), 0);
      EXPECT_LE(eng.particlePxY(i), eng.height());
    }
    const long avgSpeedQ4 = speedSumQ4 / eng.count();
    EXPECT_LT(avgSpeedQ4, 16);  // < 1.0 px/substep mean speed when settled
  }
}
