#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace p2p {

enum class GameId : uint8_t {
  None = 0,
  TicTacToe = 1,
  Mastermind = 2,
  Battleship = 3,
  Chess = 4,
};

enum class MsgType : uint8_t {
  Beacon = 1,
  Invite = 2,
  Accept = 3,
  Move = 4,
  Ack = 5,
  Resign = 6,
  Rematch = 7,
  Ping = 8,
};

enum class LinkState : uint8_t {
  Idle = 0,
  Searching = 1,
  Connected = 2,
  Error = 3,
};

enum class LinkFailure : uint8_t {
  None = 0,
  InitFailed = 1,
  HandshakeTimeout = 2,
  DeliveryFailed = 3,
  PeerLost = 4,
  PeerResigned = 5,
};

static constexpr size_t PACKET_SIZE = 32;
static constexpr size_t MAX_PAYLOAD = 20;

struct Packet {
  uint8_t gameId = 0;
  uint8_t type = 0;
  uint16_t seq = 0;
  uint8_t payloadLen = 0;
  uint8_t payload[MAX_PAYLOAD] = {0};
};

// Serialize/deserialize 32-byte wire frame with magic ('C','I','P','4') and CRC-16.
void serializePacket(const Packet& pkt, uint8_t out[PACKET_SIZE]);
bool deserializePacket(const uint8_t in[PACKET_SIZE], size_t len, Packet& out);
uint16_t computeCrc16(const uint8_t* data, size_t len);

// Lightweight ESP-NOW peer-to-peer link (channel 1, zero router required).
// On SIMULATOR builds, runs cleanly as an in-memory stub.
class P2pLink {
 public:
  P2pLink() = default;
  ~P2pLink() { end(); }

  P2pLink(const P2pLink&) = delete;
  P2pLink& operator=(const P2pLink&) = delete;

  bool begin(GameId game);
  void end();
  void poll(uint32_t nowMs);

  // When enabled, incoming Invites wait for explicit acceptPendingInvite() /
  // declinePendingInvite() from the user before transitioning to Connected.
  void setRequirePairingConfirm(bool require) { requirePairingConfirm = require; }
  bool hasPendingInvite() const { return pendingInviteFromPeer; }
  bool acceptPendingInvite();
  void declinePendingInvite();

  bool sendMove(const uint8_t* payload, uint8_t len);
  bool sendControl(MsgType type, const uint8_t* payload = nullptr, uint8_t len = 0);
  bool popIncoming(Packet& out);

  LinkState state() const { return linkState; }
  LinkFailure failure() const { return lastFailure; }
  bool consumeStateChanged();
  bool isConnected() const { return linkState == LinkState::Connected; }
  bool isHost() const { return hostRole; }
  bool hasPendingAck() const { return txCount > 0; }
  uint8_t pendingSendCount() const { return txCount; }
  void formatPeerShort(char* buf, size_t bufLen) const;
  void formatSelfShort(char* buf, size_t bufLen) const;

  // Test/simulator hook: inject a raw 32-byte frame as if received from senderMac.
  void injectRawFrame(const uint8_t senderMac[6], const uint8_t data[PACKET_SIZE], size_t len);

 private:
  struct RxEntry {
    uint8_t mac[6] = {0};
    uint8_t data[PACKET_SIZE] = {0};
  };

  static constexpr size_t RX_RING_CAP = 8;
  static constexpr size_t TX_QUEUE_CAP = 6;

  bool addEspNowPeer(const uint8_t mac[6]);
  bool sendRaw(const uint8_t mac[6], const Packet& pkt);
  void handleRxFrame(const uint8_t mac[6], const Packet& pkt, uint32_t nowMs);

  GameId activeGame = GameId::None;
  LinkState linkState = LinkState::Idle;
  LinkFailure lastFailure = LinkFailure::None;
  bool stateChanged = false;
  bool hostRole = false;
  bool requirePairingConfirm = false;
  uint8_t selfMac[6] = {0};
  uint8_t peerMac[6] = {0};
  bool peerRegistered = false;

  // Host-side handshake retry state (prevents deadlock if Guest's Accept is lost)
  bool invitePending = false;
  uint16_t inviteSeq = 0;
  uint32_t inviteSentMs = 0;
  uint8_t inviteRetries = 0;

  // Guest-side pending invite confirmation state
  bool pendingInviteFromPeer = false;
  uint16_t pendingInviteSeq = 0;
  uint32_t pendingInviteMs = 0;

  uint16_t nextSeq = 1;
  uint16_t lastRxSeq = 0;
  bool hasLastRxSeq = false;
  uint32_t lastBeaconMs = 0;
  uint32_t lastPeerRxMs = 0;
  uint32_t lastPingMs = 0;

  // Fixed-size reliable send queue (head=push, tail=in-flight awaiting Ack)
  Packet txQueue[TX_QUEUE_CAP]{};
  uint8_t txHead = 0;
  uint8_t txTail = 0;
  uint8_t txCount = 0;
  uint32_t pendingSentMs = 0;
  uint8_t pendingRetries = 0;

  // Delivered application packets queue
  Packet appQueue[RX_RING_CAP];
  uint8_t appHead = 0;
  uint8_t appTail = 0;

  // ISR / Wi-Fi callback SPSC RX ring buffer (acquire/release synchronized)
  std::atomic<uint8_t> rxHead{0};
  std::atomic<uint8_t> rxTail{0};
  RxEntry rxRing[RX_RING_CAP];

  static std::atomic<P2pLink*> activeInstance;
#ifndef SIMULATOR
  static void onEspNowRecv(const void* recvInfo, const uint8_t* data, int len);
#else
  int simUdpSock = -1;
  uint16_t simPeerPort = 0;
#endif
};

}  // namespace p2p
