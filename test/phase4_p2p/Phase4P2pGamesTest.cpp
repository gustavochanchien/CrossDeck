#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "apps/BattleshipGame.h"
// Regression guard: Xtensa ESP32-S3 SDK (xtensa/config/specreg.h) defines `#define BR 4`.
// ChessEngine.h must compile cleanly even when BR is defined as a macro.
#define BR 4
#include "apps/ChessEngine.h"
#undef BR
#include "apps/MastermindGame.h"
#include "apps/P2pGameGuards.h"
#include "apps/P2pLink.h"
#include "apps/TicTacToeGame.h"

TEST(P2pLinkTest, PacketSerializeDeserializeAndCrcGuard) {
  p2p::Packet tx{};
  tx.gameId = static_cast<uint8_t>(p2p::GameId::Chess);
  tx.type = static_cast<uint8_t>(p2p::MsgType::Move);
  tx.seq = 42;
  tx.payloadLen = 3;
  tx.payload[0] = 52;  // e2
  tx.payload[1] = 36;  // e4
  tx.payload[2] = 0;

  uint8_t wire[p2p::PACKET_SIZE];
  p2p::serializePacket(tx, wire);

  p2p::Packet rx{};
  ASSERT_TRUE(p2p::deserializePacket(wire, sizeof(wire), rx));
  EXPECT_EQ(rx.gameId, tx.gameId);
  EXPECT_EQ(rx.type, tx.type);
  EXPECT_EQ(rx.seq, 42);
  EXPECT_EQ(rx.payloadLen, 3);
  EXPECT_EQ(rx.payload[0], 52);
  EXPECT_EQ(rx.payload[1], 36);

  // Flipping a single payload bit must fail CRC
  wire[11] ^= 0x01;
  EXPECT_FALSE(p2p::deserializePacket(wire, sizeof(wire), rx));
}

TEST(P2pLinkTest, HandshakeAndMoveDeliveryViaLoopbackFrames) {
  p2p::P2pLink link;
  ASSERT_TRUE(link.begin(p2p::GameId::TicTacToe));
  EXPECT_EQ(link.state(), p2p::LinkState::Searching);

  // Inject Invite from peer MAC -> should connect as Guest!
  const uint8_t peerMac[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x02};
  p2p::Packet inv{};
  inv.gameId = static_cast<uint8_t>(p2p::GameId::TicTacToe);
  inv.type = static_cast<uint8_t>(p2p::MsgType::Invite);
  inv.seq = 1;
  uint8_t wire[p2p::PACKET_SIZE];
  p2p::serializePacket(inv, wire);
  link.injectRawFrame(peerMac, wire, sizeof(wire));
  link.poll(100);
  EXPECT_TRUE(link.isConnected());
  EXPECT_FALSE(link.isHost());

  // Inject Move & verify deduplication of duplicate seq
  p2p::Packet mv{};
  mv.gameId = static_cast<uint8_t>(p2p::GameId::TicTacToe);
  mv.type = static_cast<uint8_t>(p2p::MsgType::Move);
  mv.seq = 7;
  mv.payloadLen = 1;
  mv.payload[0] = 4;
  p2p::serializePacket(mv, wire);
  link.injectRawFrame(peerMac, wire, sizeof(wire));
  link.injectRawFrame(peerMac, wire, sizeof(wire));  // duplicate retransmit
  link.poll(200);

  p2p::Packet out{};
  ASSERT_TRUE(link.popIncoming(out));
  EXPECT_EQ(out.seq, 7);
  EXPECT_EQ(out.payload[0], 4);
  EXPECT_FALSE(link.popIncoming(out));  // duplicate dropped cleanly
}

#ifdef SIMULATOR
TEST(P2pLinkTest, SimulatorLocalhostUdpLoopbackPeersAndDeliversMoves) {
  p2p::P2pLink nodeA;
  p2p::P2pLink nodeB;

  ::setenv("CROSSDECK_SIM_P2P_ID", "1", 1);
  ASSERT_TRUE(nodeA.begin(p2p::GameId::Chess));
  ::setenv("CROSSDECK_SIM_P2P_ID", "2", 1);
  ASSERT_TRUE(nodeB.begin(p2p::GameId::Chess));
  ::unsetenv("CROSSDECK_SIM_P2P_ID");

  for (uint32_t t = 100; t <= 4000 && (!nodeA.isConnected() || !nodeB.isConnected()); t += 150) {
    nodeA.poll(t);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    nodeB.poll(t + 20);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  ASSERT_TRUE(nodeA.isConnected());
  ASSERT_TRUE(nodeB.isConnected());
  EXPECT_NE(nodeA.isHost(), nodeB.isHost());

  const uint8_t movePayload[3] = {52, 36, 0};  // e2 -> e4
  ASSERT_TRUE(nodeA.sendMove(movePayload, sizeof(movePayload)));
  EXPECT_TRUE(nodeA.hasPendingAck());

  p2p::Packet rx{};
  bool gotMove = false;
  for (uint32_t step = 0; step < 30 && (!gotMove || nodeA.hasPendingAck()); ++step) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    nodeB.poll(3050 + step * 20);
    if (!gotMove && nodeB.popIncoming(rx)) {
      gotMove = true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    nodeA.poll(3060 + step * 20);
  }

  ASSERT_TRUE(gotMove);
  EXPECT_EQ(rx.type, static_cast<uint8_t>(p2p::MsgType::Move));
  EXPECT_EQ(rx.payloadLen, 3);
  EXPECT_EQ(rx.payload[0], 52);
  EXPECT_EQ(rx.payload[1], 36);
  EXPECT_FALSE(nodeA.hasPendingAck());

  nodeA.end();
  nodeB.end();
}
#endif

TEST(TicTacToeTest, UnbeatableMinimaxNeverLosesAndBlocksThreats) {
  tictactoe::Game g;
  g.reset();
  // X takes top-left and top-center -> O MUST block top-right (index 2)!
  ASSERT_TRUE(g.play(0));  // X
  ASSERT_TRUE(g.play(4));  // O center
  ASSERT_TRUE(g.play(1));  // X threatens index 2
  EXPECT_EQ(g.bestMove(2), 2);

  // Full AI vs AI match must always end in a draw!
  g.reset();
  while (g.getStatus() == 0) {
    const int mv = g.bestMove(g.currentTurn());
    ASSERT_GE(mv, 0);
    ASSERT_TRUE(g.play(mv));
  }
  EXPECT_EQ(g.getStatus(), 3);
}

TEST(MastermindTest, DuplicatePegScoringAndWinDetection) {
  // Secret: [0, 0, 1, 2], Guess: [0, 1, 0, 0] -> 1 exact (slot 0), 2 partial (one '0' & one '1')!
  const mastermind::Code secret = {0, 0, 1, 2};
  const mastermind::Code guess = {0, 1, 0, 0};
  const auto fb = mastermind::evaluateGuess(secret, guess);
  EXPECT_EQ(fb.exact, 1);
  EXPECT_EQ(fb.partial, 2);

  // Exact match -> 4 exact, 0 partial
  const auto winFb = mastermind::evaluateGuess(secret, secret);
  EXPECT_EQ(winFb.exact, 4);
  EXPECT_EQ(winFb.partial, 0);

  mastermind::Game g;
  g.startWithSecret({5, 2, 2, 1});
  ASSERT_TRUE(g.submitGuess({0, 0, 0, 0}));
  EXPECT_EQ(g.getStatus(), mastermind::Game::Status::Playing);
  ASSERT_TRUE(g.submitGuess({5, 2, 2, 1}));
  EXPECT_EQ(g.getStatus(), mastermind::Game::Status::Won);
}

TEST(BattleshipTest, FleetPlacementSinkingAndHuntTargetAiWins) {
  battleship::Board b;
  b.randomizeFleet(42u);
  // Count total ship cells = 4+3+3+2+2 = 14
  int shipCells = 0;
  for (int i = 0; i < battleship::SIZE * battleship::SIZE; ++i) {
    if (b.shipId[i] != 0) shipCells++;
  }
  EXPECT_EQ(shipCells, 14);
  EXPECT_EQ(b.shipsRemaining(), 5);

  battleship::HuntTargetAi ai;
  ai.reset(99u);
  int shots = 0;
  while (b.shipsRemaining() > 0 && shots < 64) {
    int x = 0, y = 0;
    ai.pickShot(b, x, y);
    const auto res = b.receiveShot(x, y);
    ASSERT_TRUE(res.valid);
    ai.notifyResult(x, y, res);
    shots++;
  }
  EXPECT_EQ(b.shipsRemaining(), 0);
  EXPECT_LE(shots, 64);
}

TEST(ChessEngineTest, OpeningMovesFoolsMateCastlingEnPassantAndAi) {
  chess::Position pos;
  pos.resetStart();

  // Standard chess has exactly 20 legal opening moves
  chess::Move moves[128];
  EXPECT_EQ(pos.generateLegalMoves(moves), 20);

  // Fool's mate: 1. f3 e5 2. g4 Qh4#
  ASSERT_TRUE(pos.makeMove({53, 45, 0}));  // f2-f3
  ASSERT_TRUE(pos.makeMove({12, 28, 0}));  // e7-e5
  ASSERT_TRUE(pos.makeMove({54, 38, 0}));  // g2-g4
  ASSERT_TRUE(pos.makeMove({3, 39, 0}));   // d8-h4#
  EXPECT_EQ(pos.getStatus(), chess::Status::Checkmate);

  // Verify castling right + execution (White king-side O-O)
  chess::Position castlePos;
  castlePos.sq[60] = chess::W_KING;
  castlePos.sq[63] = chess::W_ROOK;
  castlePos.sq[4] = chess::B_KING;
  castlePos.castleRights = 0x01;
  castlePos.whiteToMove = true;
  ASSERT_TRUE(castlePos.makeMove({60, 62, 0}));  // White O-O
  EXPECT_EQ(castlePos.sq[62], chess::W_KING);
  EXPECT_EQ(castlePos.sq[61], chess::W_ROOK);

  // Verify Black king-side O-O (exercises chess::B_ROOK)
  chess::Position blackCastlePos;
  blackCastlePos.sq[60] = chess::W_KING;
  blackCastlePos.sq[4] = chess::B_KING;
  blackCastlePos.sq[7] = chess::B_ROOK;
  blackCastlePos.castleRights = 0x04;
  blackCastlePos.whiteToMove = false;
  ASSERT_TRUE(blackCastlePos.makeMove({4, 6, 0}));  // Black O-O
  EXPECT_EQ(blackCastlePos.sq[6], chess::B_KING);
  EXPECT_EQ(blackCastlePos.sq[5], chess::B_ROOK);

  // Verify En Passant capture (White pawn e5 captures Black d7-d5 on d6)
  chess::Position epPos;
  epPos.sq[60] = chess::W_KING;
  epPos.sq[4] = chess::B_KING;
  epPos.sq[28] = chess::W_PAWN;  // e5
  epPos.sq[11] = chess::B_PAWN;  // d7
  epPos.whiteToMove = false;
  epPos.castleRights = 0;
  ASSERT_TRUE(epPos.makeMove({11, 27, 0}));  // d7-d5 (sets epSq = d6 = 19)
  EXPECT_EQ(epPos.epSq, 19);
  ASSERT_TRUE(epPos.makeMove({28, 19, 0}));  // e5xd6 e.p.
  EXPECT_EQ(epPos.sq[19], chess::W_PAWN);
  EXPECT_EQ(epPos.sq[27], chess::EMPTY);

  // Verify 2-ply AI finds immediate mate-in-1 (Qa8# or Rb8#)
  chess::Position matePos;
  matePos.sq[60] = chess::W_KING;
  matePos.sq[7] = chess::B_KING;  // h8
  matePos.sq[14] = chess::B_PAWN;  // g7
  matePos.sq[15] = chess::B_PAWN;  // h7
  matePos.sq[56] = chess::W_ROOK;  // a1 -> a8#
  matePos.whiteToMove = true;
  matePos.castleRights = 0;
  chess::Move best{};
  ASSERT_TRUE(matePos.findBestMove(best, 2));
  ASSERT_TRUE(matePos.makeMove(best));
  EXPECT_EQ(matePos.getStatus(), chess::Status::Checkmate);
}

TEST(P2pLinkTest, DroppedAcceptRecoversViaInviteRetryAndTimesOutIfUnanswered) {
  // Host has higher MAC (SIMULATOR default: C3:51:4D:00:00:01) than peer (01:02:03:04:05:06).
  p2p::P2pLink host;
  ASSERT_TRUE(host.begin(p2p::GameId::Battleship));
  const uint8_t peerMac[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};

  // Peer sends a Beacon -> host sends Invite and waits for Accept.
  p2p::Packet beacon{};
  beacon.gameId = static_cast<uint8_t>(p2p::GameId::Battleship);
  beacon.type = static_cast<uint8_t>(p2p::MsgType::Beacon);
  beacon.seq = 1;
  uint8_t wire[p2p::PACKET_SIZE];
  p2p::serializePacket(beacon, wire);
  host.injectRawFrame(peerMac, wire, sizeof(wire));
  host.poll(100);
  EXPECT_TRUE(host.isHost());
  EXPECT_FALSE(host.isConnected());

  // Simulate dropped Accept: advance several retry intervals without Accept -> still searching, no deadlock.
  for (uint32_t t = 600; t <= 3000; t += 500) {
    host.poll(t);
  }
  EXPECT_EQ(host.state(), p2p::LinkState::Searching);

  // Late Accept arrives after Host's Invite retry -> transitions cleanly to Connected.
  p2p::Packet acc{};
  acc.gameId = static_cast<uint8_t>(p2p::GameId::Battleship);
  acc.type = static_cast<uint8_t>(p2p::MsgType::Accept);
  acc.seq = 1;
  p2p::serializePacket(acc, wire);
  host.injectRawFrame(peerMac, wire, sizeof(wire));
  host.poll(3100);
  EXPECT_TRUE(host.isConnected());
  EXPECT_EQ(host.failure(), p2p::LinkFailure::None);

  // Separate host whose peer powers off mid-handshake -> times out with HandshakeTimeout.
  p2p::P2pLink hostTimeout;
  ASSERT_TRUE(hostTimeout.begin(p2p::GameId::Battleship));
  hostTimeout.injectRawFrame(peerMac, wire, sizeof(wire));  // ignored (not beacon)
  p2p::serializePacket(beacon, wire);
  hostTimeout.injectRawFrame(peerMac, wire, sizeof(wire));
  hostTimeout.poll(100);
  for (uint32_t t = 600; t <= 15000; t += 500) {
    hostTimeout.poll(t);
  }
  EXPECT_EQ(hostTimeout.state(), p2p::LinkState::Searching);
  EXPECT_EQ(hostTimeout.failure(), p2p::LinkFailure::HandshakeTimeout);
}

TEST(P2pLinkTest, MultiPacketSendQueueDeliveryFailureAndPeerLost) {
  p2p::P2pLink link;
  ASSERT_TRUE(link.begin(p2p::GameId::Battleship));
  const uint8_t peerMac[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x02};
  p2p::Packet inv{};
  inv.gameId = static_cast<uint8_t>(p2p::GameId::Battleship);
  inv.type = static_cast<uint8_t>(p2p::MsgType::Invite);
  inv.seq = 1;
  uint8_t wire[p2p::PACKET_SIZE];
  p2p::serializePacket(inv, wire);
  link.injectRawFrame(peerMac, wire, sizeof(wire));
  link.poll(100);
  ASSERT_TRUE(link.isConnected());

  // Enqueue two moves back-to-back without dropping the first packet's retry.
  const uint8_t m1[3] = {2, 1, 1};
  const uint8_t m2[3] = {2, 2, 2};
  ASSERT_TRUE(link.sendMove(m1, sizeof(m1)));
  ASSERT_TRUE(link.sendMove(m2, sizeof(m2)));
  EXPECT_EQ(link.pendingSendCount(), 2);

  // ACK first move (seq 1) -> queue advances to second move (seq 2).
  p2p::Packet ack{};
  ack.gameId = static_cast<uint8_t>(p2p::GameId::Battleship);
  ack.type = static_cast<uint8_t>(p2p::MsgType::Ack);
  ack.seq = 1;
  p2p::serializePacket(ack, wire);
  link.injectRawFrame(peerMac, wire, sizeof(wire));
  link.poll(200);
  EXPECT_EQ(link.pendingSendCount(), 1);

  // Never ACK second move -> retries exhaust and report DeliveryFailed.
  for (uint32_t t = 700; t <= 7000; t += 500) {
    link.poll(t);
  }
  EXPECT_EQ(link.state(), p2p::LinkState::Error);
  EXPECT_EQ(link.failure(), p2p::LinkFailure::DeliveryFailed);

  // Fresh link with silent peer -> transitions to PeerLost after heartbeat timeout.
  p2p::P2pLink silentLink;
  ASSERT_TRUE(silentLink.begin(p2p::GameId::Chess));
  inv.gameId = static_cast<uint8_t>(p2p::GameId::Chess);
  p2p::serializePacket(inv, wire);
  silentLink.injectRawFrame(peerMac, wire, sizeof(wire));
  silentLink.poll(100);
  ASSERT_TRUE(silentLink.isConnected());
  silentLink.poll(13000);
  EXPECT_EQ(silentLink.state(), p2p::LinkState::Error);
  EXPECT_EQ(silentLink.failure(), p2p::LinkFailure::PeerLost);
}

TEST(P2pLinkTest, PairingConfirmAndTurnPhaseRematchGuards) {
  p2p::P2pLink guest;
  guest.setRequirePairingConfirm(true);
  ASSERT_TRUE(guest.begin(p2p::GameId::TicTacToe));

  const uint8_t peerMac[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x09};
  p2p::Packet inv{};
  inv.gameId = static_cast<uint8_t>(p2p::GameId::TicTacToe);
  inv.type = static_cast<uint8_t>(p2p::MsgType::Invite);
  inv.seq = 5;
  uint8_t wire[p2p::PACKET_SIZE];
  p2p::serializePacket(inv, wire);

  guest.injectRawFrame(peerMac, wire, sizeof(wire));
  guest.poll(100);
  EXPECT_FALSE(guest.isConnected());
  EXPECT_TRUE(guest.hasPendingInvite());

  // Declining clears the pending invite without connecting.
  guest.declinePendingInvite();
  EXPECT_FALSE(guest.hasPendingInvite());
  EXPECT_FALSE(guest.isConnected());

  // Re-receiving Invite and accepting transitions cleanly to Connected.
  guest.injectRawFrame(peerMac, wire, sizeof(wire));
  guest.poll(200);
  ASSERT_TRUE(guest.hasPendingInvite());
  ASSERT_TRUE(guest.acceptPendingInvite());
  EXPECT_TRUE(guest.isConnected());

  // Turn, phase, and mid-game Rematch guards
  EXPECT_FALSE(p2p::canAcceptRematch(/*localGameOver=*/false));
  EXPECT_TRUE(p2p::canAcceptRematch(/*localGameOver=*/true));

  // Out-of-turn Battleship shot rejected when it is our turn or not playing
  EXPECT_FALSE(p2p::canAcceptBattleshipShot(/*inPlaying=*/true, /*gameOver=*/false, /*isLocalTurn=*/true,
                                            /*awaitingShotReply=*/false));
  EXPECT_FALSE(p2p::canAcceptBattleshipShot(/*inPlaying=*/false, /*gameOver=*/false, /*isLocalTurn=*/false,
                                            /*awaitingShotReply=*/false));
  EXPECT_TRUE(p2p::canAcceptBattleshipShot(/*inPlaying=*/true, /*gameOver=*/false, /*isLocalTurn=*/false,
                                           /*awaitingShotReply=*/false));

  // Unsolicited or wrong-coordinate shot reply rejected
  EXPECT_FALSE(p2p::canAcceptBattleshipShotResult(true, false, true, false, 3, 4, 3, 4));
  EXPECT_FALSE(p2p::canAcceptBattleshipShotResult(true, false, true, true, 1, 2, 3, 4));
  EXPECT_TRUE(p2p::canAcceptBattleshipShotResult(true, false, true, true, 3, 4, 3, 4));

  // Turn-based move rejected during local turn or after game over
  EXPECT_FALSE(p2p::canAcceptTurnBasedMove(true, false, true));
  EXPECT_FALSE(p2p::canAcceptTurnBasedMove(true, true, false));
  EXPECT_TRUE(p2p::canAcceptTurnBasedMove(true, false, false));
}
