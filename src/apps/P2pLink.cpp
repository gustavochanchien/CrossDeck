#include "P2pLink.h"

#include <cstdio>

#ifndef SIMULATOR
#include <BlePageTurner.h>
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#else
#include <arpa/inet.h>
#include <cstdlib>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace p2p {
namespace {

constexpr uint8_t kMagic[4] = {'C', 'I', 'P', '4'};
constexpr uint8_t kBroadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
#ifndef SIMULATOR
constexpr uint8_t kEspNowChannel = 1;
#endif
constexpr uint32_t kBeaconIntervalMs = 1100;
constexpr uint32_t kRetryIntervalMs = 450;
constexpr uint8_t kMaxRetries = 8;
constexpr uint8_t kMaxHandshakeRetries = 24;
constexpr uint32_t kPairingConfirmTimeoutMs = 15000;
constexpr uint32_t kHeartbeatIntervalMs = 3000;
constexpr uint32_t kPeerLostTimeoutMs = 12000;

int compareMac(const uint8_t a[6], const uint8_t b[6]) {
  return std::memcmp(a, b, 6);
}

}  // namespace

std::atomic<P2pLink*> P2pLink::activeInstance{nullptr};

uint16_t computeCrc16(const uint8_t* data, const size_t len) {
  uint16_t crc = 0xFFFFu;
  for (size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint16_t>(data[i]) << 8;
    for (int b = 0; b < 8; ++b) {
      if (crc & 0x8000u) {
        crc = static_cast<uint16_t>((crc << 1) ^ 0x1021u);
      } else {
        crc = static_cast<uint16_t>(crc << 1);
      }
    }
  }
  return crc;
}

void serializePacket(const Packet& pkt, uint8_t out[PACKET_SIZE]) {
  std::memset(out, 0, PACKET_SIZE);
  std::memcpy(out, kMagic, 4);
  out[4] = pkt.gameId;
  out[5] = pkt.type;
  out[6] = static_cast<uint8_t>(pkt.seq & 0xFFu);
  out[7] = static_cast<uint8_t>((pkt.seq >> 8) & 0xFFu);
  const uint8_t plen = (pkt.payloadLen <= MAX_PAYLOAD) ? pkt.payloadLen : static_cast<uint8_t>(MAX_PAYLOAD);
  out[8] = plen;
  out[9] = 0;  // reserved
  if (plen > 0) {
    std::memcpy(out + 10, pkt.payload, plen);
  }
  const uint16_t crc = computeCrc16(out, 30);
  out[30] = static_cast<uint8_t>(crc & 0xFFu);
  out[31] = static_cast<uint8_t>((crc >> 8) & 0xFFu);
}

bool deserializePacket(const uint8_t in[PACKET_SIZE], const size_t len, Packet& out) {
  if (!in || len != PACKET_SIZE) return false;
  if (std::memcmp(in, kMagic, 4) != 0) return false;
  const uint16_t wantCrc = static_cast<uint16_t>(in[30] | (static_cast<uint16_t>(in[31]) << 8));
  if (computeCrc16(in, 30) != wantCrc) return false;

  const uint8_t plen = in[8];
  if (plen > MAX_PAYLOAD) return false;

  out = Packet{};
  out.gameId = in[4];
  out.type = in[5];
  out.seq = static_cast<uint16_t>(in[6] | (static_cast<uint16_t>(in[7]) << 8));
  out.payloadLen = plen;
  if (plen > 0) {
    std::memcpy(out.payload, in + 10, plen);
  }
  return true;
}

#ifndef SIMULATOR
void P2pLink::onEspNowRecv(const void* recvInfo, const uint8_t* data, const int len) {
  P2pLink* self = activeInstance.load(std::memory_order_acquire);
  if (!self || !recvInfo || !data || len != static_cast<int>(PACKET_SIZE)) return;
  const auto* info = static_cast<const esp_now_recv_info_t*>(recvInfo);
  if (!info->src_addr) return;
  self->injectRawFrame(info->src_addr, data, static_cast<size_t>(len));
}
#endif

void P2pLink::injectRawFrame(const uint8_t senderMac[6], const uint8_t data[PACKET_SIZE], const size_t len) {
  if (!senderMac || !data || len != PACKET_SIZE) return;
  const uint8_t head = rxHead.load(std::memory_order_relaxed);
  const uint8_t nextHead = static_cast<uint8_t>((head + 1) % RX_RING_CAP);
  if (nextHead == rxTail.load(std::memory_order_acquire)) return;  // ring full
  std::memcpy(rxRing[head].mac, senderMac, 6);
  std::memcpy(rxRing[head].data, data, PACKET_SIZE);
  rxHead.store(nextHead, std::memory_order_release);
}

bool P2pLink::addEspNowPeer(const uint8_t mac[6]) {
#ifndef SIMULATOR
  // Prevent ESP-NOW 20-peer table exhaustion from spoofed beacons/invites:
  // evict any previous unicast peer before registering a different one.
  const bool isBroadcast = (compareMac(mac, kBroadcastMac) == 0);
  if (!isBroadcast && peerRegistered && compareMac(peerMac, mac) != 0 && compareMac(peerMac, kBroadcastMac) != 0) {
    esp_now_del_peer(peerMac);
    peerRegistered = false;
  }
  if (esp_now_is_peer_exist(mac)) return true;
  esp_now_peer_info_t info{};
  std::memcpy(info.peer_addr, mac, 6);
  info.channel = kEspNowChannel;
  info.encrypt = false;
  return esp_now_add_peer(&info) == ESP_OK;
#else
  (void)mac;
  return true;
#endif
}

bool P2pLink::sendRaw(const uint8_t mac[6], const Packet& pkt) {
  uint8_t raw[PACKET_SIZE];
  serializePacket(pkt, raw);
#ifndef SIMULATOR
  return esp_now_send(mac, raw, PACKET_SIZE) == ESP_OK;
#else
  (void)mac;
  if (simUdpSock < 0 || simPeerPort == 0) return true;
  uint8_t frame[6 + PACKET_SIZE];
  std::memcpy(frame, selfMac, 6);
  std::memcpy(frame + 6, raw, PACKET_SIZE);
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(simPeerPort);
  dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return ::sendto(simUdpSock, frame, sizeof(frame), 0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst)) ==
         static_cast<ssize_t>(sizeof(frame));
#endif
}

bool P2pLink::begin(const GameId game) {
  end();
  activeGame = game;
  hostRole = false;
  peerRegistered = false;
  lastFailure = LinkFailure::None;
  stateChanged = true;
  invitePending = false;
  inviteSeq = 0;
  inviteSentMs = 0;
  inviteRetries = 0;
  pendingInviteFromPeer = false;
  pendingInviteSeq = 0;
  pendingInviteMs = 0;
  nextSeq = 1;
  lastRxSeq = 0;
  hasLastRxSeq = false;
  lastBeaconMs = 0;
  lastPeerRxMs = 0;
  lastPingMs = 0;
  txHead = txTail = txCount = 0;
  pendingSentMs = 0;
  pendingRetries = 0;
  appHead = appTail = 0;
  rxHead.store(0, std::memory_order_relaxed);
  rxTail.store(0, std::memory_order_relaxed);
  std::memset(peerMac, 0, sizeof(peerMac));

  activeInstance.store(this, std::memory_order_release);

#ifndef SIMULATOR
  // Free BLE stack RAM cleanly before starting ESP-NOW Wi-Fi on ESP32-C3.
  bleturner::stopNow(1000);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  esp_wifi_set_channel(kEspNowChannel, WIFI_SECOND_CHAN_NONE);
  esp_wifi_get_mac(WIFI_IF_STA, selfMac);

  if (esp_now_init() != ESP_OK) {
    linkState = LinkState::Error;
    lastFailure = LinkFailure::InitFailed;
    return false;
  }
  esp_now_register_recv_cb(
      reinterpret_cast<esp_now_recv_cb_t>(&P2pLink::onEspNowRecv));
  if (!addEspNowPeer(kBroadcastMac)) {
    esp_now_deinit();
    linkState = LinkState::Error;
    lastFailure = LinkFailure::InitFailed;
    return false;
  }
#else
  // Deterministic simulator MAC + optional localhost UDP peer loopback (CROSSDECK_SIM_P2P_ID=1 or 2)
  const char* idEnv = std::getenv("CROSSDECK_SIM_P2P_ID");
  const int envId = (idEnv && idEnv[0] != '\0') ? std::atoi(idEnv) : 0;
  const int nodeId = (envId == 2) ? 2 : 1;
  selfMac[0] = 0xC3;
  selfMac[1] = 0x51;
  selfMac[2] = 0x4D;
  selfMac[3] = 0x00;
  selfMac[4] = 0x00;
  selfMac[5] = static_cast<uint8_t>(nodeId);

  if (envId == 1 || envId == 2) {
    const uint16_t localPort = static_cast<uint16_t>(nodeId == 2 ? 19402 : 19401);
    simPeerPort = static_cast<uint16_t>(nodeId == 2 ? 19401 : 19402);
    simUdpSock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (simUdpSock >= 0) {
      int reuse = 1;
      ::setsockopt(simUdpSock, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
      const int flags = ::fcntl(simUdpSock, F_GETFL, 0);
      if (flags >= 0) ::fcntl(simUdpSock, F_SETFL, flags | O_NONBLOCK);
      sockaddr_in addr{};
      addr.sin_family = AF_INET;
      addr.sin_port = htons(localPort);
      addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      if (::bind(simUdpSock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(simUdpSock);
        simUdpSock = -1;
      }
    }
  }
#endif

  linkState = LinkState::Searching;
  return true;
}

void P2pLink::end() {
  // Notify connected peer before tearing down the radio so it does not wait for timeout.
  if (linkState == LinkState::Connected && peerRegistered) {
    Packet resign{};
    resign.gameId = static_cast<uint8_t>(activeGame);
    resign.type = static_cast<uint8_t>(MsgType::Resign);
    resign.seq = nextSeq++;
    sendRaw(peerMac, resign);
  }
  P2pLink* expected = this;
  activeInstance.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
  if (linkState != LinkState::Idle) {
#ifndef SIMULATOR
    esp_now_unregister_recv_cb();
    esp_now_deinit();
    WiFi.mode(WIFI_OFF);
#else
    if (simUdpSock >= 0) {
      ::close(simUdpSock);
      simUdpSock = -1;
    }
    simPeerPort = 0;
#endif
  }
  linkState = LinkState::Idle;
  lastFailure = LinkFailure::None;
  stateChanged = false;
  activeGame = GameId::None;
  peerRegistered = false;
  invitePending = false;
  pendingInviteFromPeer = false;
  txHead = txTail = txCount = 0;
  pendingSentMs = 0;
  pendingRetries = 0;
  hasLastRxSeq = false;
  lastPeerRxMs = 0;
  lastPingMs = 0;
}

bool P2pLink::consumeStateChanged() {
  const bool was = stateChanged;
  stateChanged = false;
  return was;
}

bool P2pLink::acceptPendingInvite() {
  if (linkState != LinkState::Searching || !pendingInviteFromPeer) return false;
  pendingInviteFromPeer = false;
  hostRole = false;
  Packet acc{};
  acc.gameId = static_cast<uint8_t>(activeGame);
  acc.type = static_cast<uint8_t>(MsgType::Accept);
  acc.seq = pendingInviteSeq;
  sendRaw(peerMac, acc);
  linkState = LinkState::Connected;
  lastFailure = LinkFailure::None;
  lastRxSeq = 0;
  hasLastRxSeq = false;
  lastPeerRxMs = 0;
  lastPingMs = 0;
  stateChanged = true;
  return true;
}

void P2pLink::declinePendingInvite() {
  if (!pendingInviteFromPeer) return;
  pendingInviteFromPeer = false;
  peerRegistered = false;
  std::memset(peerMac, 0, sizeof(peerMac));
  stateChanged = true;
}

void P2pLink::handleRxFrame(const uint8_t mac[6], const Packet& pkt, const uint32_t nowMs) {
  if (pkt.gameId != static_cast<uint8_t>(activeGame)) return;
  if (compareMac(mac, selfMac) == 0) return;

  const auto type = static_cast<MsgType>(pkt.type);
  if (linkState == LinkState::Searching) {
    if (type == MsgType::Beacon && !pendingInviteFromPeer) {
      // Deterministic tie-breaker: higher MAC invites and becomes Host (Player 1)
      if (compareMac(selfMac, mac) > 0) {
        if (!invitePending || compareMac(peerMac, mac) != 0) {
          const bool added = addEspNowPeer(mac);
          std::memcpy(peerMac, mac, 6);
          peerRegistered = added;
          hostRole = true;
          invitePending = true;
          inviteSeq = nextSeq++;
          inviteSentMs = nowMs;
          inviteRetries = 0;
          lastFailure = LinkFailure::None;
          stateChanged = true;
        }
        Packet inv{};
        inv.gameId = static_cast<uint8_t>(activeGame);
        inv.type = static_cast<uint8_t>(MsgType::Invite);
        inv.seq = inviteSeq;
        sendRaw(peerMac, inv);
      }
    } else if (type == MsgType::Invite) {
      const bool samePending = pendingInviteFromPeer && compareMac(peerMac, mac) == 0;
      if (!samePending) {
        const bool added = addEspNowPeer(mac);
        std::memcpy(peerMac, mac, 6);
        peerRegistered = added;
        hostRole = false;
        invitePending = false;
      }
      if (requirePairingConfirm) {
        pendingInviteFromPeer = true;
        pendingInviteSeq = pkt.seq;
        pendingInviteMs = nowMs;
        if (!samePending) stateChanged = true;
      } else {
        Packet acc{};
        acc.gameId = static_cast<uint8_t>(activeGame);
        acc.type = static_cast<uint8_t>(MsgType::Accept);
        acc.seq = pkt.seq;
        sendRaw(peerMac, acc);
        linkState = LinkState::Connected;
        lastFailure = LinkFailure::None;
        lastRxSeq = 0;
        hasLastRxSeq = false;
        lastPeerRxMs = nowMs;
        lastPingMs = nowMs;
        stateChanged = true;
      }
    } else if (type == MsgType::Accept && hostRole && peerRegistered && compareMac(mac, peerMac) == 0) {
      invitePending = false;
      inviteRetries = 0;
      linkState = LinkState::Connected;
      lastFailure = LinkFailure::None;
      lastRxSeq = 0;
      hasLastRxSeq = false;
      lastPeerRxMs = nowMs;
      lastPingMs = nowMs;
      stateChanged = true;
    }
    return;
  }

  if (linkState != LinkState::Connected) return;
  if (compareMac(mac, peerMac) != 0) return;

  lastPeerRxMs = nowMs;

  if (type == MsgType::Ping) {
    Packet ack{};
    ack.gameId = static_cast<uint8_t>(activeGame);
    ack.type = static_cast<uint8_t>(MsgType::Ack);
    ack.seq = 0;
    sendRaw(peerMac, ack);
    return;
  }

  if (type == MsgType::Ack) {
    if (txCount > 0 && pkt.seq == txQueue[txTail].seq) {
      txTail = static_cast<uint8_t>((txTail + 1) % TX_QUEUE_CAP);
      txCount--;
      pendingRetries = 0;
      pendingSentMs = 0;
      if (txCount > 0) {
        pendingSentMs = nowMs;
        sendRaw(peerMac, txQueue[txTail]);
      }
    }
    return;
  }

  if (type == MsgType::Invite) {
    // Peer missed our Accept; resend it cleanly
    Packet acc{};
    acc.gameId = static_cast<uint8_t>(activeGame);
    acc.type = static_cast<uint8_t>(MsgType::Accept);
    acc.seq = pkt.seq;
    sendRaw(peerMac, acc);
    return;
  }

  if (type == MsgType::Move || type == MsgType::Resign || type == MsgType::Rematch) {
    // Always ACK immediately
    Packet ack{};
    ack.gameId = static_cast<uint8_t>(activeGame);
    ack.type = static_cast<uint8_t>(MsgType::Ack);
    ack.seq = pkt.seq;
    sendRaw(peerMac, ack);

    // Monotonic replay/duplicate guard (handles 16-bit wraparound cleanly)
    if (hasLastRxSeq && static_cast<int16_t>(pkt.seq - lastRxSeq) <= 0) return;
    lastRxSeq = pkt.seq;
    hasLastRxSeq = true;

    if (type == MsgType::Resign) {
      lastFailure = LinkFailure::PeerResigned;
      stateChanged = true;
    }

    const uint8_t nextApp = static_cast<uint8_t>((appHead + 1) % RX_RING_CAP);
    if (nextApp != appTail) {
      appQueue[appHead] = pkt;
      appHead = nextApp;
    }
  }
}

void P2pLink::poll(const uint32_t nowMs) {
  if (linkState == LinkState::Idle || linkState == LinkState::Error) return;

#ifdef SIMULATOR
  if (simUdpSock >= 0) {
    uint8_t udpBuf[6 + PACKET_SIZE];
    while (true) {
      const ssize_t n = ::recvfrom(simUdpSock, udpBuf, sizeof(udpBuf), 0, nullptr, nullptr);
      if (n != static_cast<ssize_t>(sizeof(udpBuf))) break;
      injectRawFrame(udpBuf, udpBuf + 6, PACKET_SIZE);
    }
  }
#endif

  // Drain incoming raw frames (acquire/release matches producer in injectRawFrame)
  for (;;) {
    const uint8_t tail = rxTail.load(std::memory_order_relaxed);
    if (tail == rxHead.load(std::memory_order_acquire)) break;
    RxEntry entry = rxRing[tail];
    rxTail.store(static_cast<uint8_t>((tail + 1) % RX_RING_CAP), std::memory_order_release);
    Packet pkt{};
    if (deserializePacket(entry.data, PACKET_SIZE, pkt)) {
      handleRxFrame(entry.mac, pkt, nowMs);
    }
  }

  // Periodic discovery beacon & handshake retry/timeout while searching
  if (linkState == LinkState::Searching) {
    if (invitePending) {
      if (inviteSentMs == 0) {
        inviteSentMs = nowMs;
      } else if ((nowMs - inviteSentMs) >= kRetryIntervalMs) {
        if (inviteRetries >= kMaxHandshakeRetries) {
          invitePending = false;
          inviteRetries = 0;
          hostRole = false;
          peerRegistered = false;
          lastFailure = LinkFailure::HandshakeTimeout;
          stateChanged = true;
        } else {
          inviteRetries++;
          inviteSentMs = nowMs;
          Packet inv{};
          inv.gameId = static_cast<uint8_t>(activeGame);
          inv.type = static_cast<uint8_t>(MsgType::Invite);
          inv.seq = inviteSeq;
          sendRaw(peerMac, inv);
        }
      }
    }
    if (pendingInviteFromPeer) {
      if (pendingInviteMs == 0) {
        pendingInviteMs = nowMs;
      } else if ((nowMs - pendingInviteMs) >= kPairingConfirmTimeoutMs) {
        pendingInviteFromPeer = false;
        peerRegistered = false;
        lastFailure = LinkFailure::HandshakeTimeout;
        stateChanged = true;
      }
    }
    if (!pendingInviteFromPeer && (lastBeaconMs == 0 || (nowMs - lastBeaconMs) >= kBeaconIntervalMs)) {
      lastBeaconMs = nowMs;
      Packet b{};
      b.gameId = static_cast<uint8_t>(activeGame);
      b.type = static_cast<uint8_t>(MsgType::Beacon);
      b.seq = nextSeq++;
      sendRaw(kBroadcastMac, b);
    }
    return;
  }

  // Connected maintenance: reliable TX retries + heartbeat + peer-lost detection
  if (linkState == LinkState::Connected) {
    if (lastPeerRxMs == 0) lastPeerRxMs = nowMs;
    if (lastPingMs == 0) lastPingMs = nowMs;

    if (txCount > 0) {
      if (pendingSentMs == 0) {
        pendingSentMs = nowMs;
      } else if ((nowMs - pendingSentMs) >= kRetryIntervalMs) {
        if (pendingRetries >= kMaxRetries) {
          txHead = txTail = txCount = 0;
          pendingRetries = 0;
          pendingSentMs = 0;
          lastFailure = LinkFailure::DeliveryFailed;
          linkState = LinkState::Error;
          stateChanged = true;
          return;
        } else {
          pendingRetries++;
          pendingSentMs = nowMs;
          sendRaw(peerMac, txQueue[txTail]);
        }
      }
    }

    if ((nowMs - lastPeerRxMs) >= kPeerLostTimeoutMs) {
      txHead = txTail = txCount = 0;
      lastFailure = LinkFailure::PeerLost;
      linkState = LinkState::Error;
      stateChanged = true;
      return;
    }

    if ((nowMs - lastPingMs) >= kHeartbeatIntervalMs) {
      lastPingMs = nowMs;
      Packet ping{};
      ping.gameId = static_cast<uint8_t>(activeGame);
      ping.type = static_cast<uint8_t>(MsgType::Ping);
      ping.seq = 0;
      sendRaw(peerMac, ping);
    }
  }
}

bool P2pLink::sendMove(const uint8_t* payload, const uint8_t len) {
  return sendControl(MsgType::Move, payload, len);
}

bool P2pLink::sendControl(const MsgType type, const uint8_t* payload, const uint8_t len) {
  if (linkState != LinkState::Connected || len > MAX_PAYLOAD) return false;
  if (txCount >= TX_QUEUE_CAP) return false;

  Packet pkt{};
  pkt.gameId = static_cast<uint8_t>(activeGame);
  pkt.type = static_cast<uint8_t>(type);
  pkt.seq = nextSeq++;
  pkt.payloadLen = len;
  if (payload && len > 0) std::memcpy(pkt.payload, payload, len);

  const bool wasEmpty = (txCount == 0);
  txQueue[txHead] = pkt;
  txHead = static_cast<uint8_t>((txHead + 1) % TX_QUEUE_CAP);
  txCount++;
  if (wasEmpty) {
    pendingRetries = 0;
    pendingSentMs = 0;
    return sendRaw(peerMac, pkt);
  }
  return true;
}

bool P2pLink::popIncoming(Packet& out) {
  if (appTail == appHead) return false;
  out = appQueue[appTail];
  appTail = static_cast<uint8_t>((appTail + 1) % RX_RING_CAP);
  return true;
}

void P2pLink::formatPeerShort(char* buf, const size_t bufLen) const {
  if (!buf || bufLen == 0) return;
  std::snprintf(buf, bufLen, "%02X:%02X", peerMac[4], peerMac[5]);
}

void P2pLink::formatSelfShort(char* buf, const size_t bufLen) const {
  if (!buf || bufLen == 0) return;
  std::snprintf(buf, bufLen, "%02X:%02X", selfMac[4], selfMac[5]);
}

}  // namespace p2p
