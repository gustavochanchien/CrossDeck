#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cmath>
#include <string>

#include "apps/BenchmarkSuite.h"
#include "apps/CalcEngine.h"
#include "apps/ChessEngine.h"
#include "apps/GridNav.h"
#include "apps/ListScrollHelper.h"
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
  EXPECT_NE(out.find("CrossDeck Z-Machine v3"), std::string::npos) << out;
  EXPECT_EQ(out.find("CrossInk"), std::string::npos) << out;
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

namespace {

std::vector<uint8_t> makeMinimalZ3Story(const std::vector<uint8_t>& code) {
  constexpr uint16_t kCodeAddr = 0x0080;
  std::vector<uint8_t> story(kCodeAddr + code.size(), 0);
  story[0x00] = 3;  // Version 3
  // High memory & static memory start at kCodeAddr
  story[0x04] = static_cast<uint8_t>(kCodeAddr >> 8);
  story[0x05] = static_cast<uint8_t>(kCodeAddr & 0xFF);
  story[0x06] = static_cast<uint8_t>(kCodeAddr >> 8);  // Initial PC
  story[0x07] = static_cast<uint8_t>(kCodeAddr & 0xFF);
  story[0x0C] = 0x00;  // Globals at 0x0040
  story[0x0D] = 0x40;
  story[0x0E] = static_cast<uint8_t>(kCodeAddr >> 8);
  story[0x0F] = static_cast<uint8_t>(kCodeAddr & 0xFF);
  for (size_t i = 0; i < code.size(); ++i) story[kCodeAddr + i] = code[i];
  return story;
}

}  // namespace

TEST(ZMachineTest, TruncatedUnterminatedZStringDoesNotHangOrOom) {
  // 0OP opcode 2 (print = 0xB2) followed by Z-string words WITHOUT the 0x8000 end bit, truncated at EOF.
  std::vector<uint8_t> code = {0xB2, 0x19, 0xA6, 0x19, 0xA6};
  const auto story = makeMinimalZ3Story(code);

  zmachine::ZMachine vm;
  ASSERT_TRUE(vm.loadFromMemory(story.data(), story.size()));
  const auto st = vm.stepUntilInput(5000);
  EXPECT_EQ(st, zmachine::RunState::Error);
  EXPECT_LE(vm.outputBuffer().size(), 16u * 1024u);
}

TEST(ZMachineTest, PrintTableMassiveDimensionsAreBounded) {
  // VAR opcode 30 (print_table = 0xFE), types: large, large, large, omitted = 0b00_00_00_11 = 0x03
  // addr = 0x0000, w = 65535, h = 65535, followed by quit (0xBA).
  std::vector<uint8_t> code = {0xFE, 0x03, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xBA};
  const auto story = makeMinimalZ3Story(code);

  zmachine::ZMachine vm;
  ASSERT_TRUE(vm.loadFromMemory(story.data(), story.size()));
  const auto st = vm.stepUntilInput(5000);
  EXPECT_EQ(st, zmachine::RunState::Halted);
  EXPECT_LE(vm.outputBuffer().size(), 16u * 1024u);
}

TEST(ZMachineTest, LongRunningTurnCompletesAcrossMultipleSlices) {
  // Loop 30,000 times using global 0 (var 0x10):
  //   dec_chk (2OP opcode 4, small+small = 0x04): var=0x10, value=0x00, branch-if-less to quit (+4)
  //   jump (1OP opcode 12, large = 0x8C): offset -5 (0xFFFB) back to dec_chk
  //   quit (0OP opcode 10 = 0xBA)
  // First store 30000 (0x7530) into global 0: store (2OP opcode 13, small+large = 0x2D? Use 2OP var form 0xCD:
  // types small(01), large(00), omitted(11), omitted(11) = 0x4F, var=0x10, val=0x7530)
  std::vector<uint8_t> code = {
      0xCD, 0x4F, 0x10, 0x75, 0x30,  // store global0, 30000 (offset 0..4)
      0x04, 0x10, 0x00, 0xC5,        // dec_chk global0, 0 -> if < 0 branch +5 (to offset 12 = quit) (offset 5..8)
      0x8C, 0xFF, 0xFA,              // jump -6 (from PC=12: 12 - 6 - 2? wait: PC after op is 12, 12 + (-5) - 2 = 5)
      0xBA,                          // quit (offset 12)
  };
  // Check jump math: at offset 9, op=0x8C, operand=2 bytes -> pc becomes 12.
  // Target = 12 + offset - 2 = 5 => offset = -5 = 0xFFFB.
  code[10] = 0xFF;
  code[11] = 0xFB;
  // Check branch math: at offset 5, dec_chk (0x04, 0x10, 0x00, 0xC5) -> pc becomes 9.
  // 0xC5 => branch on true, 1-byte offset = 5 => target = 9 + 5 - 2 = 12 (quit)!
  const auto story = makeMinimalZ3Story(code);

  zmachine::ZMachine vm;
  ASSERT_TRUE(vm.loadFromMemory(story.data(), story.size()));
  // Single 5,000-step slice must pause cleanly in Running state (not abandoned!)
  EXPECT_EQ(vm.stepUntilInput(5000), zmachine::RunState::Running);
  int slices = 1;
  while (vm.state() == zmachine::RunState::Running && slices < 30) {
    vm.stepUntilInput(5000);
    ++slices;
  }
  EXPECT_EQ(vm.state(), zmachine::RunState::Halted);
  EXPECT_GT(slices, 10);
}

TEST(ZMachineTest, SavePathAvoidsCollisionsAcrossPunctuationCaseExtensionAndLength) {
  const std::string dir = "/.crossink/zmachine_saves";
  const std::string pZ3 = zmachine::makeSavePath(dir, "/games/Zork.z3");
  const std::string pZ5 = zmachine::makeSavePath(dir, "/games/Zork.z5");
  const std::string pBang = zmachine::makeSavePath(dir, "/games/Zork!.z3");
  const std::string pQ = zmachine::makeSavePath(dir, "/games/Zork?.z3");
  const std::string pSpace = zmachine::makeSavePath(dir, "/games/Dont Panic.z3");
  const std::string pUnder = zmachine::makeSavePath(dir, "/games/dont_panic.z3");
  const std::string pSym1 = zmachine::makeSavePath(dir, "/games/!!!.z3");
  const std::string pSym2 = zmachine::makeSavePath(dir, "/games/???.z3");
  const std::string pLong1 =
      zmachine::makeSavePath(dir, "/games/a_very_long_story_title_exceeding_32_characters_part1.z3");
  const std::string pLong2 =
      zmachine::makeSavePath(dir, "/games/a_very_long_story_title_exceeding_32_characters_part2.z3");

  EXPECT_NE(pZ3, pZ5);
  EXPECT_NE(pBang, pQ);
  EXPECT_NE(pZ3, pBang);
  EXPECT_NE(pSpace, pUnder);
  EXPECT_NE(pSym1, pSym2);
  EXPECT_NE(pLong1, pLong2);
  // Deterministic for identical story path
  EXPECT_EQ(pSpace, zmachine::makeSavePath(dir, "/games/Dont Panic.z3"));
  // Stays inside savesDir with .zsave suffix
  EXPECT_EQ(pSpace.rfind(dir + "/", 0), 0u);
  EXPECT_NE(pSpace.find(".zsave"), std::string::npos);
}

TEST(ZMachineTest, RejectsOversizedDynamicRamAndCorruptSnapshots) {
  fake_storage::clear();
  // Dynamic RAM header > 48 KB must fail cleanly without aborting.
  std::vector<uint8_t> hugeHdr(64, 0);
  hugeHdr[0] = 3;
  hugeHdr[0x0E] = 0xC0;  // 0xC001 = 49153 > MAX_DYNAMIC_RAM (49152)
  hugeHdr[0x0F] = 0x01;
  zmachine::ZMachine vm;
  EXPECT_FALSE(vm.loadFromMemory(hugeHdr.data(), hugeHdr.size()));
  EXPECT_EQ(vm.state(), zmachine::RunState::Error);

  // Truncated/corrupt snapshot fails restore without corrupting live VM state.
  const std::string savePath = "/.crossink/zmachine_saves/corrupt.zsave";
  ASSERT_TRUE(vm.loadFromMemory(zmachine::STARTER_Z3_STORY, zmachine::STARTER_Z3_SIZE, savePath));
  ASSERT_EQ(vm.stepUntilInput(), zmachine::RunState::WaitingLine);
  ASSERT_TRUE(vm.saveSnapshot(savePath));
  ASSERT_TRUE(Storage.writeFile(savePath.c_str(), String("not-a-valid-snapshot")));
  EXPECT_FALSE(vm.restoreSnapshot(savePath));
}

TEST(ChessEngineTest, UnderPromotionAllPiecesAndInvalidPromoRejected) {
  for (uint8_t promo : {uint8_t{5}, uint8_t{4}, uint8_t{3}, uint8_t{2}}) {
    chess::Position p;
    p.sq[60] = chess::W_KING;
    p.sq[4] = chess::B_KING;
    p.sq[8] = chess::W_PAWN;  // a7 -> a8
    p.whiteToMove = true;
    p.castleRights = 0;

    ASSERT_TRUE(p.makeMove({8, 0, promo})) << "Failed promo=" << static_cast<int>(promo);
    EXPECT_EQ(p.sq[0], static_cast<int8_t>(promo));
  }

  // Omitted promo (0) defaults to Queen; invalid promo (9) is rejected.
  chess::Position defPromo;
  defPromo.sq[60] = chess::W_KING;
  defPromo.sq[4] = chess::B_KING;
  defPromo.sq[8] = chess::W_PAWN;
  defPromo.whiteToMove = true;
  defPromo.castleRights = 0;
  EXPECT_FALSE(defPromo.makeMove({8, 0, 9}));
  ASSERT_TRUE(defPromo.makeMove({8, 0, 0}));
  EXPECT_EQ(defPromo.sq[0], chess::W_QUEEN);
}

TEST(ChessEngineTest, DrawsStalemateFiftyMoveAndInsufficientMaterial) {
  // Stalemate: Black king on h8, White king f7, White queen g6, Black to move.
  chess::Position stale;
  stale.sq[7] = chess::B_KING;   // h8
  stale.sq[13] = chess::W_KING;  // f7
  stale.sq[22] = chess::W_QUEEN; // g6
  stale.whiteToMove = false;
  stale.castleRights = 0;
  EXPECT_EQ(stale.getStatus(), chess::Status::Stalemate);
  EXPECT_TRUE(chess::isDraw(stale.getStatus()));
  EXPECT_TRUE(chess::isGameOver(stale.getStatus()));

  // 50-move rule: 100 quiet half-moves triggers Draw50Move, pawn move resets clock.
  chess::Position fifty;
  fifty.sq[60] = chess::W_KING;
  fifty.sq[4] = chess::B_KING;
  fifty.sq[56] = chess::W_ROOK;
  fifty.sq[48] = chess::W_PAWN;
  fifty.whiteToMove = true;
  fifty.castleRights = 0;
  fifty.halfmoveClock = 99;
  EXPECT_EQ(fifty.getStatus(), chess::Status::Playing);
  ASSERT_TRUE(fifty.makeMove({56, 57, 0}));  // quiet rook move -> halfmoveClock == 100
  EXPECT_EQ(fifty.halfmoveClock, 100);
  EXPECT_EQ(fifty.getStatus(), chess::Status::Draw50Move);
  EXPECT_TRUE(chess::isDraw(fifty.getStatus()));

  // Pawn push resets halfmoveClock back to 0.
  fifty.halfmoveClock = 99;
  fifty.whiteToMove = true;
  ASSERT_TRUE(fifty.makeMove({48, 40, 0}));  // a2-a3
  EXPECT_EQ(fifty.halfmoveClock, 0);
  EXPECT_EQ(fifty.getStatus(), chess::Status::Playing);

  // Checkmate takes precedence over 50-move draw on the 100th half-move.
  chess::Position mateAt100;
  mateAt100.sq[60] = chess::W_KING;
  mateAt100.sq[7] = chess::B_KING;   // h8
  mateAt100.sq[14] = chess::B_PAWN;  // g7
  mateAt100.sq[15] = chess::B_PAWN;  // h7
  mateAt100.sq[56] = chess::W_ROOK;  // a1 -> a8#
  mateAt100.whiteToMove = true;
  mateAt100.castleRights = 0;
  mateAt100.halfmoveClock = 99;
  ASSERT_TRUE(mateAt100.makeMove({56, 0, 0}));
  EXPECT_EQ(mateAt100.halfmoveClock, 100);
  EXPECT_EQ(mateAt100.getStatus(), chess::Status::Checkmate);

  // Insufficient material: K vs K, K+N vs K, K+B vs K, K+B vs K+B same color.
  auto makeBareKings = []() {
    chess::Position p;
    p.sq[60] = chess::W_KING;
    p.sq[4] = chess::B_KING;
    p.whiteToMove = true;
    p.castleRights = 0;
    return p;
  };
  EXPECT_EQ(makeBareKings().getStatus(), chess::Status::DrawInsufficient);

  auto knVsK = makeBareKings();
  knVsK.sq[57] = chess::W_KNIGHT;
  EXPECT_EQ(knVsK.getStatus(), chess::Status::DrawInsufficient);

  auto kbVsK = makeBareKings();
  kbVsK.sq[58] = chess::W_BISHOP;  // c1 (dark square: (7+2)&1 == 1)
  EXPECT_EQ(kbVsK.getStatus(), chess::Status::DrawInsufficient);

  auto sameColorBishops = kbVsK;
  sameColorBishops.sq[5] = chess::B_BISHOP;  // f8 (dark square: (0+5)&1 == 1)
  EXPECT_EQ(sameColorBishops.getStatus(), chess::Status::DrawInsufficient);

  // Opposite-colored bishops can still produce checkmate -> NOT insufficient.
  auto oppColorBishops = kbVsK;
  oppColorBishops.sq[2] = chess::B_BISHOP;  // c8 (light square: (0+2)&1 == 0)
  EXPECT_EQ(oppColorBishops.getStatus(), chess::Status::Playing);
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

TEST(ListScrollHelperTest, PagedScrollReportsOverflowAboveBelowAndThumbBounds) {
  // Fits on a single page -> no overflow indicator
  const auto fits = apps::computePagedScrollMetrics(8, 2, 12, 100, 500);
  EXPECT_FALSE(fits.overflows);
  EXPECT_EQ(fits.startIdx, 0);
  EXPECT_EQ(fits.visibleCount, 8);
  EXPECT_EQ(fits.hiddenAbove, 0);
  EXPECT_EQ(fits.hiddenBelow, 0);
  EXPECT_EQ(fits.curPage, 1);
  EXPECT_EQ(fits.numPages, 1);

  // Page 1 of 2 (15 items, 12 per page): 3 more below, thumb starts at trackTop
  const auto p1 = apps::computePagedScrollMetrics(15, 0, 12, 100, 600);
  EXPECT_TRUE(p1.overflows);
  EXPECT_EQ(p1.startIdx, 0);
  EXPECT_EQ(p1.visibleCount, 12);
  EXPECT_EQ(p1.hiddenAbove, 0);
  EXPECT_EQ(p1.hiddenBelow, 3);
  EXPECT_EQ(p1.curPage, 1);
  EXPECT_EQ(p1.numPages, 2);
  EXPECT_EQ(p1.thumbY, 100);
  EXPECT_EQ(p1.thumbH, 480);  // 12/15 of 600

  // Page 2 of 2: 12 above, 0 below, thumb sits flush at track bottom
  const auto p2 = apps::computePagedScrollMetrics(15, 13, 12, 100, 600);
  EXPECT_TRUE(p2.overflows);
  EXPECT_EQ(p2.startIdx, 12);
  EXPECT_EQ(p2.visibleCount, 3);
  EXPECT_EQ(p2.hiddenAbove, 12);
  EXPECT_EQ(p2.hiddenBelow, 0);
  EXPECT_EQ(p2.curPage, 2);
  EXPECT_EQ(p2.numPages, 2);
  EXPECT_EQ(p2.thumbH, 120);  // 3/15 of 600
  EXPECT_EQ(p2.thumbY + p2.thumbH, 700);

  // Middle page of 3 (25 items, 10 per page)
  const auto mid = apps::computePagedScrollMetrics(25, 14, 10, 50, 500);
  EXPECT_EQ(mid.hiddenAbove, 10);
  EXPECT_EQ(mid.hiddenBelow, 5);
  EXPECT_EQ(mid.curPage, 2);
  EXPECT_EQ(mid.numPages, 3);
  EXPECT_GE(mid.thumbY, 50);
  EXPECT_LE(mid.thumbY + mid.thumbH, 550);
}

TEST(ListScrollHelperTest, RollingScrollTracksHiddenAboveAndBelow) {
  // At top of 15 items with 8 visible -> 0 above, 7 below
  const auto top = apps::computeRollingScrollMetrics(15, 0, 8, 80, 480);
  EXPECT_TRUE(top.overflows);
  EXPECT_EQ(top.startIdx, 0);
  EXPECT_EQ(top.visibleCount, 8);
  EXPECT_EQ(top.hiddenAbove, 0);
  EXPECT_EQ(top.hiddenBelow, 7);
  EXPECT_EQ(top.thumbY, 80);

  // Scrolled halfway -> both above and below non-zero
  const auto mid = apps::computeRollingScrollMetrics(15, 10, 8, 80, 480);
  EXPECT_EQ(mid.startIdx, 3);
  EXPECT_EQ(mid.hiddenAbove, 3);
  EXPECT_EQ(mid.hiddenBelow, 4);
  EXPECT_GT(mid.thumbY, 80);
  EXPECT_LT(mid.thumbY + mid.thumbH, 560);

  // At bottom -> 7 above, 0 below, thumb flush with bottom
  const auto bot = apps::computeRollingScrollMetrics(15, 14, 8, 80, 480);
  EXPECT_EQ(bot.startIdx, 7);
  EXPECT_EQ(bot.hiddenAbove, 7);
  EXPECT_EQ(bot.hiddenBelow, 0);
  EXPECT_EQ(bot.thumbY + bot.thumbH, 560);
}

TEST(BenchmarkSuiteTest, TimingStatsBayerAndDiagnostics) {
  bench::TimingStats st;
  EXPECT_EQ(st.avgMs(), 0u);
  EXPECT_EQ(st.hzTenths(), 0u);

  st.record(80);
  st.record(100);
  st.record(90);
  EXPECT_EQ(st.count, 3u);
  EXPECT_EQ(st.minMs, 80u);
  EXPECT_EQ(st.maxMs, 100u);
  EXPECT_EQ(st.avgMs(), 90u);
  EXPECT_EQ(st.hzTenths(), 111u);  // 11.1 Hz

  // 4x4 Bayer matrix density must exactly match darkness 0..16 over a 4x4 tile
  for (int d = 0; d <= 16; ++d) {
    int blackPixels = 0;
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        if (bench::bayer4x4Black(x, y, d)) ++blackPixels;
      }
    }
    EXPECT_EQ(blackPixels, d) << "Bayer 4x4 density mismatch for level " << d;
  }

  EXPECT_EQ(bench::gradientToGray4(0, 100), 0u);
  EXPECT_EQ(bench::gradientToGray4(99, 100), 3u);
  EXPECT_EQ(bench::gradientToBayer16(0, 100), 0);
  EXPECT_EQ(bench::gradientToBayer16(99, 100), 16);

  EXPECT_EQ(bench::fragmentationPct(100000, 100000), 0u);
  EXPECT_EQ(bench::fragmentationPct(100000, 60000), 40u);
  EXPECT_EQ(bench::fragmentationPct(0, 0), 100u);
  EXPECT_EQ(bench::throughputKbps(16384, 16000), 1000u);
  EXPECT_EQ(bench::drawMpixTenths(400000, 4000), 1000u);  // 100.0 MP/s

  // Diagnostic report verdicts
  bench::DiagReport rep;
  EXPECT_STREQ(rep.overallVerdict(), "READY TO RUN");
  rep.hasRun = true;
  rep.displayStatus = bench::CheckStatus::Pass;
  rep.heapStatus = bench::DiagReport::evaluateHeap(120 * 1024, 80 * 1024);
  rep.sdStatus = bench::CheckStatus::Pass;
  rep.powerStatus = bench::DiagReport::evaluatePower(65, false);
  rep.rtcStatus = bench::CheckStatus::Pass;
  rep.imuStatus = bench::DiagReport::evaluateImuMagnitudeMilliG(1005);
  EXPECT_STREQ(rep.overallVerdict(), "ALL CHECKS PASSED");

  rep.heapStatus = bench::DiagReport::evaluateHeap(32 * 1024, 14 * 1024);
  EXPECT_EQ(rep.heapStatus, bench::CheckStatus::Warn);
  EXPECT_STREQ(rep.overallVerdict(), "PASS WITH WARNINGS");

  rep.sdStatus = bench::CheckStatus::Fail;
  EXPECT_STREQ(rep.overallVerdict(), "FAILURES DETECTED");
}
