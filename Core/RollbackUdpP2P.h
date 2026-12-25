// Copyright (c) 2026- PPSSPP RollbackPSPTekken Project.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "Common/TimeUtil.h"
#include "Core/Tekken6RollbackInput.h"

namespace Tekken6Rollback {

// Host control message (32 bytes, distinct from 20, 24, 40, 80, 96, 116, 144)
// exchanged over the existing TCP relay control channel to establish a direct
// UDP P2P connection (LAN or NAT hole-punched). Older builds ignore it cleanly.
struct UdpEndpointOffer {
	static constexpr size_t BYTES = 32;
	using Packet = std::array<uint8_t, BYTES>;
	uint64_t sessionTag = 0;
	uint32_t publicIP = 0;   // network byte order
	uint16_t publicPort = 0; // network byte order
	uint32_t localIP = 0;    // network byte order
	uint16_t localPort = 0;  // network byte order

	bool Encode(Packet *out) const {
		if (!out || !sessionTag) return false;
		Packet p{};
		p[0] = 'T'; p[1] = '6'; p[2] = 'U'; p[3] = 'P';
		p[4] = 1;
		WriteWord(p.data() + 8, uint32_t(sessionTag));
		WriteWord(p.data() + 12, uint32_t(sessionTag >> 32));
		std::memcpy(p.data() + 16, &publicIP, 4);
		std::memcpy(p.data() + 20, &publicPort, 2);
		std::memcpy(p.data() + 22, &localIP, 4);
		std::memcpy(p.data() + 26, &localPort, 2);
		*out = p;
		return true;
	}

	static bool Decode(const uint8_t *bytes, size_t size, UdpEndpointOffer *out) {
		if (!bytes || !out || size != BYTES) return false;
		if (bytes[0] != 'T' || bytes[1] != '6' || bytes[2] != 'U' || bytes[3] != 'P' || bytes[4] != 1) return false;
		if (bytes[5] || bytes[6] || bytes[7]) return false;
		if (bytes[28] || bytes[29] || bytes[30] || bytes[31]) return false;
		UdpEndpointOffer offer;
		offer.sessionTag = uint64_t(ReadWord(bytes + 8)) | (uint64_t(ReadWord(bytes + 12)) << 32);
		if (!offer.sessionTag) return false;
		std::memcpy(&offer.publicIP, bytes + 16, 4);
		std::memcpy(&offer.publicPort, bytes + 20, 2);
		std::memcpy(&offer.localIP, bytes + 22, 4);
		std::memcpy(&offer.localPort, bytes + 26, 2);
		*out = offer;
		return true;
	}
};

// Direct UDP P2P transport sidecar with RFC 5389 STUN discovery, simultaneous
// LAN + WAN NAT hole-punching, 3-frame input redundancy, and automatic silent
// fallback to the existing TCP relay if UDP is blocked or times out.
class UdpP2P {
public:
	static constexpr size_t MAX_INPUT_PAYLOAD = 320;
	static constexpr size_t MAX_CONTROL_PAYLOAD = 256;
	static constexpr size_t REDUNDANCY_COUNT = 3;
	static constexpr double CONNECT_TIMEOUT_SEC = 1.5;

	struct InputDatagram {
		std::array<uint8_t, MAX_INPUT_PAYLOAD> bytes{};
		size_t size = 0;
	};
	struct ControlDatagram {
		std::array<uint8_t, MAX_CONTROL_PAYLOAD> bytes{};
		size_t size = 0;
	};
	struct Stats {
		bool active = false;
		bool connected = false;
		bool directLan = false;
		bool stunResolved = false;
		uint64_t inputsSent = 0;
		uint64_t inputsReceived = 0;
		uint64_t controlsSent = 0;
		uint64_t controlsReceived = 0;
	};

	static UdpP2P &Global() {
		static UdpP2P instance;
		return instance;
	}

	void Start(uint64_t sessionTag) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!sessionTag) return;
		if (active_ && sessionTag_ == sessionTag && IsValidSock(sock_)) {
			return;
		}
		// Keep the existing bound UDP socket, STUN public endpoint, and NAT pinhole
		// alive across rounds so Direct WAN UDP reconnects immediately instead of
		// opening a new ephemeral port and re-racing STUN on every round.
		if (active_ && IsValidSock(sock_)) {
			sessionTag_ = sessionTag;
			connected_.store(false, std::memory_order_relaxed);
			// Clear peer endpoint state so switching to a new opponent never
			// sends UDP inputs/pings to a stale previous opponent's IP/port.
			peerAddr_ = {};
			peerAddrValid_ = false;
			directLan_ = false;
			peerPublicIP_ = 0;
			peerPublicPort_ = 0;
			peerLocalIP_ = 0;
			peerLocalPort_ = 0;
			lastPeerRx_ = 0.0;
			lastPunchTx_ = 0.0;
			recentInputs_.clear();
			rxInputs_.clear();
			rxControls_.clear();
			inputsSent_ = inputsReceived_ = controlsSent_ = controlsReceived_ = 0;
			const double now = time_now_d();
			if (!publicIP_) {
				for (size_t i = 0; i < 12; ++i) {
					stunTxId_[i] = uint8_t((sessionTag >> ((i % 8) * 8)) ^ (0x5A + i * 17));
				}
				stunAttempts_ = 0;
				SendStunRequestsLocked(now);
			}
			return;
		}
		CloseLocked();

		SockType s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (!IsValidSock(s)) return;
		SetNonBlocking(s);

		sockaddr_in bindAddr{};
		bindAddr.sin_family = AF_INET;
		bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
		bindAddr.sin_port = 0;
		if (::bind(s, reinterpret_cast<sockaddr *>(&bindAddr), sizeof(bindAddr)) != 0) {
			CloseSock(s);
			return;
		}
		sockaddr_in actual{};
		socklen_t actualLen = sizeof(actual);
		if (::getsockname(s, reinterpret_cast<sockaddr *>(&actual), &actualLen) != 0) {
			CloseSock(s);
			return;
		}

		sock_ = s;
		sessionTag_ = sessionTag;
		localPort_ = actual.sin_port;
		localIP_ = DiscoverLocalIPv4();
		publicIP_ = 0;
		publicPort_ = 0;
		peerPublicIP_ = 0;
		peerPublicPort_ = 0;
		peerLocalIP_ = 0;
		peerLocalPort_ = 0;
		peerAddr_ = {};
		peerAddrValid_ = false;
		directLan_ = false;
		connected_.store(false, std::memory_order_relaxed);
		lastPeerRx_ = 0.0;
		lastStunTx_ = 0.0;
		lastPunchTx_ = 0.0;
		stunAttempts_ = 0;
		recentInputs_.clear();
		rxInputs_.clear();
		rxControls_.clear();
		inputsSent_ = inputsReceived_ = controlsSent_ = controlsReceived_ = 0;

		// Deterministic STUN transaction ID from sessionTag.
		for (size_t i = 0; i < 12; ++i) {
			stunTxId_[i] = uint8_t((sessionTag >> ((i % 8) * 8)) ^ (0x5A + i * 17));
		}

		active_ = true;
		SendStunRequestsLocked(time_now_d());
	}

	void Stop() {
		std::lock_guard<std::mutex> lock(mutex_);
		CloseLocked();
	}

	bool IsActive() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return active_;
	}

	bool IsConnected() const {
		return connected_.load(std::memory_order_relaxed);
	}

	bool BuildLocalOffer(UdpEndpointOffer *out) const {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!active_ || !out || !sessionTag_) return false;
		out->sessionTag = sessionTag_;
		out->publicIP = publicIP_;
		out->publicPort = publicPort_;
		out->localIP = localIP_;
		out->localPort = localPort_;
		return true;
	}

	void ReceivePeerOffer(const UdpEndpointOffer &offer) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!active_ || offer.sessionTag != sessionTag_) return;
		if (offer.publicIP && offer.publicPort) {
			peerPublicIP_ = offer.publicIP;
			peerPublicPort_ = offer.publicPort;
		}
		if (offer.localIP && offer.localPort) {
			peerLocalIP_ = offer.localIP;
			peerLocalPort_ = offer.localPort;
		}
		SendPunchLocked(time_now_d());
	}

	// Non-blocking poll: drains incoming STUN, hole-punch, input, and control packets.
	void Poll() {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!active_ || !IsValidSock(sock_)) return;
		const double now = time_now_d();

		// Retry STUN up to 4 times while public endpoint is unknown.
		if (!publicIP_ && stunAttempts_ < 4 && now - lastStunTx_ >= 0.4) {
			SendStunRequestsLocked(now);
		}

		// Drain all waiting UDP packets.
		uint8_t buf[1400];
		for (int iter = 0; iter < 64; ++iter) {
			sockaddr_in from{};
			socklen_t fromLen = sizeof(from);
			const int n = ::recvfrom(sock_, reinterpret_cast<char *>(buf), sizeof(buf), 0,
				reinterpret_cast<sockaddr *>(&from), &fromLen);
			if (n <= 0) break;
			HandlePacketLocked(buf, (size_t)n, from, now);
		}

		// Maintain connection liveness / hole-punching.
		if (peerAddrValid_ && lastPeerRx_ > 0.0 && now - lastPeerRx_ > CONNECT_TIMEOUT_SEC) {
			connected_.store(false, std::memory_order_relaxed);
		}
		if (!connected_.load(std::memory_order_relaxed)) {
			if ((peerPublicIP_ || peerLocalIP_) && now - lastPunchTx_ >= 0.10) {
				SendPunchLocked(now);
			}
		} else if (now - lastPunchTx_ >= 0.50) {
			// Lightweight keepalive so NAT pinhole never expires between rounds.
			SendHelloToLocked(peerAddr_, 2);
			lastPunchTx_ = now;
		}
	}

	// Mirror a native Tekken input payload over direct UDP P2P with 3-frame redundancy.
	bool MirrorInput(const uint8_t *bytes, size_t size) {
		if (!bytes || !size || size > MAX_INPUT_PAYLOAD) return false;
		if (!connected_.load(std::memory_order_relaxed)) return false;
		std::lock_guard<std::mutex> lock(mutex_);
		if (!active_ || !IsValidSock(sock_) || !peerAddrValid_ || !connected_.load(std::memory_order_relaxed)) return false;

		InputDatagram item;
		std::memcpy(item.bytes.data(), bytes, size);
		item.size = size;
		recentInputs_.push_back(item);
		while (recentInputs_.size() > REDUNDANCY_COUNT) recentInputs_.pop_front();

		uint8_t pkt[1200];
		size_t pos = 0;
		pkt[0] = 'T'; pkt[1] = '6'; pkt[2] = 'U'; pkt[3] = 'I';
		pkt[4] = (uint8_t)recentInputs_.size();
		pkt[5] = pkt[6] = pkt[7] = 0;
		WriteWord(pkt + 8, uint32_t(sessionTag_));
		WriteWord(pkt + 12, uint32_t(sessionTag_ >> 32));
		pos = 16;
		// Pack oldest -> newest so receiver processes them in chronological order.
		for (const auto &entry : recentInputs_) {
			if (pos + 2 + entry.size > sizeof(pkt)) break;
			pkt[pos] = uint8_t(entry.size & 0xFF);
			pkt[pos + 1] = uint8_t(entry.size >> 8);
			std::memcpy(pkt + pos + 2, entry.bytes.data(), entry.size);
			pos += 2 + entry.size;
		}
		const int sent = ::sendto(sock_, reinterpret_cast<const char *>(pkt), (int)pos, 0,
			reinterpret_cast<const sockaddr *>(&peerAddr_), sizeof(peerAddr_));
		if (sent > 0) {
			++inputsSent_;
			return true;
		}
		return false;
	}

	bool SendControl(const uint8_t *bytes, size_t size) {
		if (!bytes || !size || size > MAX_CONTROL_PAYLOAD) return false;
		if (!connected_.load(std::memory_order_relaxed)) return false;
		std::lock_guard<std::mutex> lock(mutex_);
		if (!active_ || !IsValidSock(sock_) || !peerAddrValid_ || !connected_.load(std::memory_order_relaxed)) return false;

		uint8_t pkt[16 + MAX_CONTROL_PAYLOAD];
		pkt[0] = 'T'; pkt[1] = '6'; pkt[2] = 'U'; pkt[3] = 'C';
		pkt[4] = uint8_t(size & 0xFF);
		pkt[5] = uint8_t(size >> 8);
		pkt[6] = pkt[7] = 0;
		WriteWord(pkt + 8, uint32_t(sessionTag_));
		WriteWord(pkt + 12, uint32_t(sessionTag_ >> 32));
		std::memcpy(pkt + 16, bytes, size);
		const int sent = ::sendto(sock_, reinterpret_cast<const char *>(pkt), (int)(16 + size), 0,
			reinterpret_cast<const sockaddr *>(&peerAddr_), sizeof(peerAddr_));
		if (sent > 0) {
			++controlsSent_;
			return true;
		}
		return false;
	}

	bool PopInput(InputDatagram *out) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!out || rxInputs_.empty()) return false;
		*out = rxInputs_.front();
		rxInputs_.pop_front();
		return true;
	}

	bool PopControl(ControlDatagram *out) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!out || rxControls_.empty()) return false;
		*out = rxControls_.front();
		rxControls_.pop_front();
		return true;
	}

	Stats GetStats() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return {
			active_,
			connected_.load(std::memory_order_relaxed),
			directLan_,
			publicIP_ != 0 && publicPort_ != 0,
			inputsSent_,
			inputsReceived_,
			controlsSent_,
			controlsReceived_,
		};
	}

private:
#ifdef _WIN32
	using SockType = SOCKET;
	static constexpr SockType kInvalidSock = INVALID_SOCKET;
	static bool IsValidSock(SockType s) { return s != INVALID_SOCKET; }
	static void CloseSock(SockType s) { ::closesocket(s); }
	static void SetNonBlocking(SockType s) {
		u_long nb = 1;
		::ioctlsocket(s, FIONBIO, &nb);
	}
#else
	using SockType = int;
	static constexpr SockType kInvalidSock = -1;
	static bool IsValidSock(SockType s) { return s >= 0; }
	static void CloseSock(SockType s) { ::close(s); }
	static void SetNonBlocking(SockType s) {
		const int flags = ::fcntl(s, F_GETFL, 0);
		if (flags >= 0) ::fcntl(s, F_SETFL, flags | O_NONBLOCK);
	}
#endif

	static uint32_t DiscoverLocalIPv4() {
		SockType probe = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (!IsValidSock(probe)) return 0;
		sockaddr_in dst{};
		dst.sin_family = AF_INET;
		dst.sin_port = htons(53);
		dst.sin_addr.s_addr = htonl(0x08080808u); // 8.8.8.8 (no packet sent)
		uint32_t ip = 0;
		if (::connect(probe, reinterpret_cast<sockaddr *>(&dst), sizeof(dst)) == 0) {
			sockaddr_in local{};
			socklen_t len = sizeof(local);
			if (::getsockname(probe, reinterpret_cast<sockaddr *>(&local), &len) == 0) {
				ip = local.sin_addr.s_addr;
			}
		}
		CloseSock(probe);
		return ip;
	}

	static bool IsPrivateIPv4(uint32_t ipNetOrder) {
		const uint32_t ip = ntohl(ipNetOrder);
		const uint8_t a = uint8_t(ip >> 24);
		const uint8_t b = uint8_t((ip >> 16) & 0xFF);
		return a == 10 || a == 127 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168);
	}

	void CloseLocked() {
		if (IsValidSock(sock_)) {
			CloseSock(sock_);
			sock_ = kInvalidSock;
		}
		active_ = false;
		connected_.store(false, std::memory_order_relaxed);
		peerAddrValid_ = false;
		directLan_ = false;
		sessionTag_ = 0;
		recentInputs_.clear();
		rxInputs_.clear();
		rxControls_.clear();
	}

	void SendStunRequestsLocked(double now) {
		// RFC 5389 STUN Binding Request (20 bytes).
		uint8_t req[20]{};
		req[0] = 0x00; req[1] = 0x01; // Binding Request
		req[2] = 0x00; req[3] = 0x00; // Length 0
		req[4] = 0x21; req[5] = 0x12; req[6] = 0xA4; req[7] = 0x42; // Magic Cookie
		std::memcpy(req + 8, stunTxId_, 12);

		// Well-known public STUN IPv4 endpoints (Google & Cloudflare) — zero blocking DNS.
		struct StunHost { uint32_t ipHostOrder; uint16_t port; };
		static constexpr StunHost kStunHosts[] = {
			{ 0x4A7DFA81u, 19302 }, // 74.125.250.129 (stun.l.google.com)
			{ 0x8EFA527Fu, 19302 }, // 142.250.82.127 (stun1.l.google.com)
			{ 0xA29FCF00u, 3478  }, // 162.159.207.0  (stun.cloudflare.com)
		};
		for (const auto &h : kStunHosts) {
			sockaddr_in dst{};
			dst.sin_family = AF_INET;
			dst.sin_addr.s_addr = htonl(h.ipHostOrder);
			dst.sin_port = htons(h.port);
			::sendto(sock_, reinterpret_cast<const char *>(req), sizeof(req), 0,
				reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
		}
		lastStunTx_ = now;
		++stunAttempts_;
	}

	void SendHelloToLocked(const sockaddr_in &dst, uint8_t kind) {
		uint8_t pkt[16]{};
		pkt[0] = 'T'; pkt[1] = '6'; pkt[2] = 'U'; pkt[3] = 'H';
		pkt[4] = kind;
		WriteWord(pkt + 8, uint32_t(sessionTag_));
		WriteWord(pkt + 12, uint32_t(sessionTag_ >> 32));
		::sendto(sock_, reinterpret_cast<const char *>(pkt), sizeof(pkt), 0,
			reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
	}

	void SendPunchLocked(double now) {
		if (peerLocalIP_ && peerLocalPort_) {
			sockaddr_in dst{};
			dst.sin_family = AF_INET;
			dst.sin_addr.s_addr = peerLocalIP_;
			dst.sin_port = peerLocalPort_;
			SendHelloToLocked(dst, 1);
		}
		if (peerPublicIP_ && peerPublicPort_ &&
			(peerPublicIP_ != peerLocalIP_ || peerPublicPort_ != peerLocalPort_)) {
			sockaddr_in dst{};
			dst.sin_family = AF_INET;
			dst.sin_addr.s_addr = peerPublicIP_;
			dst.sin_port = peerPublicPort_;
			SendHelloToLocked(dst, 1);
		}
		lastPunchTx_ = now;
	}

	void HandlePacketLocked(const uint8_t *buf, size_t n, const sockaddr_in &from, double now) {
		// 1. Check RFC 5389 STUN Binding Response (0x0101 + magic cookie 0x2112A442).
		if (n >= 20 && buf[0] == 0x01 && buf[1] == 0x01 &&
			buf[4] == 0x21 && buf[5] == 0x12 && buf[6] == 0xA4 && buf[7] == 0x42 &&
			std::memcmp(buf + 8, stunTxId_, 12) == 0) {
			ParseStunResponseLocked(buf, n);
			return;
		}
		if (n < 16 || buf[0] != 'T' || buf[1] != '6' || buf[2] != 'U') return;
		const uint64_t tag = uint64_t(ReadWord(buf + 8)) | (uint64_t(ReadWord(buf + 12)) << 32);
		if (tag != sessionTag_) return;

		// Lock/prefer direct LAN address if both LAN and WAN arrive.
		const bool fromLan = IsPrivateIPv4(from.sin_addr.s_addr);
		if (!peerAddrValid_ || (fromLan && !directLan_)) {
			peerAddr_ = from;
			peerAddrValid_ = true;
			directLan_ = fromLan;
		}
		lastPeerRx_ = now;

		if (buf[3] == 'H') {
			// Hole-punch Hello (1) or Ack (2).
			// Only mark connected_ on Ack (2) (proving bidirectional UDP works),
			// not on an unacked Hello (1) which can arrive over one-way UDP.
			if (buf[4] == 1) {
				SendHelloToLocked(from, 2);
			} else if (buf[4] == 2) {
				connected_.store(true, std::memory_order_relaxed);
			}
		} else if (buf[3] == 'I') {
			connected_.store(true, std::memory_order_relaxed);
			const uint8_t count = buf[4];
			size_t pos = 16;
			for (uint8_t i = 0; i < count && i < 6 && pos + 2 <= n; ++i) {
				const size_t len = size_t(buf[pos]) | (size_t(buf[pos + 1]) << 8);
				pos += 2;
				if (!len || len > MAX_INPUT_PAYLOAD || pos + len > n) break;
				// R27: Deduplicate 3x redundant UDP inputs before queuing/decoding.
				uint64_t sig = 14695981039346656037ULL ^ (uint64_t)len;
				for (size_t b = 0; b < len; ++b) {
					sig ^= (uint64_t)buf[pos + b];
					sig *= 1099511628211ULL;
				}
				bool duplicate = false;
				for (uint64_t prev : recentInputSigs_) {
					if (prev == sig && sig != 0) { duplicate = true; break; }
				}
				if (!duplicate) {
					recentInputSigs_[recentInputSigPos_++ & 31] = sig;
					if (rxInputs_.size() < 128) {
						InputDatagram item;
						std::memcpy(item.bytes.data(), buf + pos, len);
						item.size = len;
						rxInputs_.push_back(item);
					}
					++inputsReceived_;
				}
				pos += len;
			}
		} else if (buf[3] == 'C') {
			connected_.store(true, std::memory_order_relaxed);
			const size_t len = size_t(buf[4]) | (size_t(buf[5]) << 8);
			if (len > 0 && len <= MAX_CONTROL_PAYLOAD && 16 + len <= n && rxControls_.size() < 64) {
				ControlDatagram item;
				std::memcpy(item.bytes.data(), buf + 16, len);
				item.size = len;
				rxControls_.push_back(item);
				++controlsReceived_;
			}
		}
	}

	void ParseStunResponseLocked(const uint8_t *buf, size_t n) {
		size_t pos = 20;
		while (pos + 4 <= n) {
			const uint16_t attrType = uint16_t((buf[pos] << 8) | buf[pos + 1]);
			const uint16_t attrLen = uint16_t((buf[pos + 2] << 8) | buf[pos + 3]);
			pos += 4;
			if (pos + attrLen > n) break;
			if ((attrType == 0x0020 || attrType == 0x0001) && attrLen >= 8 && buf[pos + 1] == 0x01) {
				uint16_t port = uint16_t((buf[pos + 2] << 8) | buf[pos + 3]);
				uint32_t ip = (uint32_t(buf[pos + 4]) << 24) | (uint32_t(buf[pos + 5]) << 16) |
					(uint32_t(buf[pos + 6]) << 8) | uint32_t(buf[pos + 7]);
				if (attrType == 0x0020) { // XOR-MAPPED-ADDRESS
					port ^= 0x2112u;
					ip ^= 0x2112A442u;
				}
				publicIP_ = htonl(ip);
				publicPort_ = htons(port);
				return;
			}
			pos += (attrLen + 3u) & ~3u;
		}
	}

	mutable std::mutex mutex_;
	SockType sock_ = kInvalidSock;
	bool active_ = false;
	std::atomic<bool> connected_{false};
	bool peerAddrValid_ = false;
	bool directLan_ = false;
	uint64_t sessionTag_ = 0;
	uint32_t localIP_ = 0, publicIP_ = 0;
	uint16_t localPort_ = 0, publicPort_ = 0;
	uint32_t peerLocalIP_ = 0, peerPublicIP_ = 0;
	uint16_t peerLocalPort_ = 0, peerPublicPort_ = 0;
	sockaddr_in peerAddr_{};
	uint8_t stunTxId_[12]{};
	double lastPeerRx_ = 0.0, lastStunTx_ = 0.0, lastPunchTx_ = 0.0;
	int stunAttempts_ = 0;
	std::deque<InputDatagram> recentInputs_;
	uint64_t recentInputSigs_[32]{};
	uint32_t recentInputSigPos_ = 0;
	std::deque<InputDatagram> rxInputs_;
	std::deque<ControlDatagram> rxControls_;
	uint64_t inputsSent_ = 0, inputsReceived_ = 0;
	uint64_t controlsSent_ = 0, controlsReceived_ = 0;
};

}  // namespace Tekken6Rollback
