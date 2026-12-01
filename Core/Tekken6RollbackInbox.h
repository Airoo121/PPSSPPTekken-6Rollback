// Copyright (c) 2012- PPSSPP Project.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License 2.0 for more details.
//
// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

#pragma once

#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>
#include <string_view>

#include "Core/Tekken6RollbackInput.h"

namespace Tekken6Rollback {

// Host controls have their own relay socket and framing. They are never native
// Tekken message types, and are never passed to the PSP packet parser.
struct RelayControlDatagram {
	using Room = std::array<uint8_t, 16>;
	static constexpr size_t HEADER_BYTES = 32;
	static constexpr size_t BODY_BYTES = 256;
	using Bytes = std::array<uint8_t, HEADER_BYTES + BODY_BYTES>;
	static bool Encode(const Room &room, uint32_t epoch, const uint8_t *body, size_t size, Bytes *out, size_t *written) {
		if (!out || !written || !body || !size || size > BODY_BYTES || !epoch || room == Room{}) return false;
		Bytes result{};
		WriteWord(result.data(), 0x43523654);  // T6RC, distinct from the ISO's T6GP envelope.
		WriteWord(result.data() + 4, 1);
		std::copy(room.begin(), room.end(), result.begin() + 8);
		WriteWord(result.data() + 24, epoch); WriteWord(result.data() + 28, (uint32_t)size);
		std::copy_n(body, size, result.begin() + HEADER_BYTES);
		*out = result; *written = HEADER_BYTES + size;
		return true;
	}
	static bool Decode(const Room &room, uint32_t epoch, const uint8_t *bytes, size_t size,
		const uint8_t **body, size_t *bodySize) {
		if (!body || !bodySize || !bytes || !epoch || room == Room{} || size <= HEADER_BYTES ||
			size > HEADER_BYTES + BODY_BYTES || ReadWord(bytes) != 0x43523654 || ReadWord(bytes + 4) != 1 ||
			!std::equal(room.begin(), room.end(), bytes + 8) || ReadWord(bytes + 24) != epoch ||
			ReadWord(bytes + 28) != size - HEADER_BYTES) return false;
		*body = bytes + HEADER_BYTES; *bodySize = size - HEADER_BYTES;
		return true;
	}
	// Relay endpoints are scoped by MAC. Tekken can send from a different
	// native socket than it receives on; host controls use one fixed endpoint.
	static constexpr uint16_t CONTROL_PORT = 0xF606;
};

// Host envelope for native inputs after a coordinated round reset. The native
// payload remains byte-identical; the receiver removes this before the PSP parser.
// Scope is bound to an opponent by the transport owner, not authenticated here.
struct RoundInputDatagram {
	using Session = std::array<uint8_t, 16>;
	static constexpr size_t HEADER_BYTES = 32;
	static constexpr size_t MAX_PAYLOAD = WirePacket::MAX_BYTES + 32;
	using Bytes = std::array<uint8_t, HEADER_BYTES + MAX_PAYLOAD>;
	static bool HasInput(const uint8_t *bytes, size_t size) {
		if (!bytes || size > MAX_PAYLOAD) return false;
		if (size >= 32 && ReadWord(bytes) == 0x50473654 && ReadWord(bytes + 4) == 0x2001) {
			if (ReadWord(bytes + 28) != size - 32) return false;
			bytes += 32; size -= 32;
		}
		WirePacket packet;
		if (!WirePacket::Decode(bytes, size, &packet)) return false;
		for (uint32_t i = 0; i < packet.count; ++i)
			if (packet.messages[i].type == 5) return true;
		return false;
	}
	static bool IsEnvelope(const uint8_t *bytes, size_t size) {
		return bytes && size >= 4 && ReadWord(bytes) == 0x49523654;  // T6RI
	}
	static bool Encode(const Session &session, uint32_t epoch, const uint8_t *bytes, size_t size,
		Bytes *out, size_t *written) {
		if (!out || !written || !epoch || session == Session{} || !HasInput(bytes, size)) return false;
		Bytes result{};
		WriteWord(result.data(), 0x49523654); WriteWord(result.data() + 4, 1);
		std::copy(session.begin(), session.end(), result.begin() + 8);
		WriteWord(result.data() + 24, epoch); WriteWord(result.data() + 28, (uint32_t)size);
		std::copy_n(bytes, size, result.begin() + HEADER_BYTES);
		*out = result; *written = HEADER_BYTES + size;
		return true;
	}
	static bool Decode(const Session &session, uint32_t epoch, const uint8_t *bytes, size_t size,
		const uint8_t **payload, size_t *payloadSize) {
		if (!payload || !payloadSize || !epoch || session == Session{} || size <= HEADER_BYTES ||
			size > HEADER_BYTES + MAX_PAYLOAD || !IsEnvelope(bytes, size) || ReadWord(bytes + 4) != 1 ||
			!std::equal(session.begin(), session.end(), bytes + 8) || ReadWord(bytes + 24) != epoch ||
			ReadWord(bytes + 28) != size - HEADER_BYTES || !HasInput(bytes + HEADER_BYTES, size - HEADER_BYTES)) return false;
		*payload = bytes + HEADER_BYTES; *payloadSize = size - HEADER_BYTES;
		return true;
	}
};

// CPU-owner diagnostics for actual successful PDP calls. Never used for input
// admission or retransmission. Retain 32 batch headers per direction so a send
// flood during a stall cannot erase the last successful receive evidence.
class NativeInputWireTrace {
public:
	using Row = std::array<uint64_t, 11>;
	using CallRow = std::array<uint64_t, 6>;
	// Count journal outcomes separately from successful datagrams. A replay
	// never counts as live I/O or replaces the last actual call evidence.
	void ObserveCall(bool send, unsigned kind, uint64_t ticks, uint32_t socket,
		uint32_t pc, uint32_t thread, uint32_t result, uint32_t retry) {
		if (kind > 2) return;
		const unsigned direction = send ? 0 : 1;
		++callCounts_[kind * 2 + direction];
		if (kind == 0) lastLiveCalls_[direction] = {ticks, socket, pc, thread, result, retry};
	}
	const std::array<uint64_t, 6> &CallCounts() const { return callCounts_; }
	const std::array<CallRow, 2> &LastLiveCalls() const { return lastLiveCalls_; }
	void Observe(bool send, uint64_t ticks, uint32_t socket, const uint8_t *bytes, size_t size) {
		const unsigned direction = send ? 0 : 1;
		++counts_[direction];
		const size_t datagramBytes = size;
		if (!bytes || size > WirePacket::MAX_BYTES + 64) return;
		uint32_t roundEpoch = 0, privateEpoch = 0;
		if (RoundInputDatagram::IsEnvelope(bytes, size)) {
			if (size <= 32) return;
			RoundInputDatagram::Session session;
			std::copy_n(bytes + 8, session.size(), session.begin());
			roundEpoch = ReadWord(bytes + 24);
			if (!RoundInputDatagram::Decode(session, roundEpoch, bytes, size, &bytes, &size)) return;
		}
		if (size >= 4 && ReadWord(bytes) == 0x50473654) {
			if (size <= 32 || ReadWord(bytes + 4) != 0x2001 || ReadWord(bytes + 28) != size - 32) return;
			privateEpoch = ReadWord(bytes + 24);
			bytes += 32; size -= 32;
		}
		WirePacket packet;
		if (!WirePacket::Decode(bytes, size, &packet)) return;
		++counts_[2 + direction];
		for (uint32_t i = 0; i < packet.count; ++i) {
			const auto &message = packet.messages[i];
			Batch batch;
			if (message.type != 5 || !Batch::Decode(bytes + message.bodyOffset, message.bodyBytes, &batch)) continue;
			auto &count = counts_[4 + direction];
			rows_[direction][count++ % 32] = {ticks, send ? 1U : 2U, socket, roundEpoch, privateEpoch,
				message.sequence, batch.sequence, batch.count, batch.tag, message.flags, datagramBytes};
		}
	}
	const std::array<uint64_t, 6> &Counts() const { return counts_; }
	std::array<Row, 64> Rows() const {
		std::array<Row, 64> result{};
		for (unsigned direction = 0; direction < 2; ++direction) {
			const uint64_t count = counts_[4 + direction];
			const uint64_t begin = count > 32 ? count - 32 : 0;
			for (uint64_t i = begin; i < count; ++i)
				result[direction * 32 + i - begin] = rows_[direction][i % 32];
		}
		return result;
	}
private:
	std::array<uint64_t, 6> callCounts_{};
	std::array<CallRow, 2> lastLiveCalls_{};
	std::array<uint64_t, 6> counts_{};
	std::array<std::array<Row, 32>, 2> rows_{};
};

// Copies successful native receives only; never drains a socket or changes PSP
// outputs. Host confirmations must survive guest rewind. Socket callbacks may
// run on matching threads, so neither caller borrows the queue's storage.
template <size_t Capacity>
class PacketInbox {
public:
	static_assert(Capacity > 0);
	using MAC = std::array<uint8_t, 6>;
	using PrivateSession = std::array<uint8_t, 16>;
	static constexpr size_t PRIVATE_HEADER_BYTES = 32;
	struct Route {
		uint64_t epoch = 0;
		int socket = 0;
		MAC peer{};
		uint16_t port = 0;
		uint8_t tag = 0;
		PrivateSession privateSession{};  // Explicitly bound T6GP room token, or all zero for native traffic.
		uint32_t matchEpoch = 0;
		// Host control scope is independent of native packet framing. Raw native
		// sessions bind both MACs and the tag; fresh offers identify each attempt.
		PrivateSession controlRoom{};
		uint32_t controlEpoch = 0;
		PrivateSession ControlRoom() const { return controlRoom == PrivateSession{} ? privateSession : controlRoom; }
		uint32_t ControlEpoch() const { return controlEpoch ? controlEpoch : matchEpoch; }
	};
	struct Packet {
		std::array<uint8_t, WirePacket::MAX_BYTES> bytes{};
		size_t size = 0;
		uint64_t receivedUs = 0;  // Host monotonic arrival time, not RTT.
	};
	struct ControlPacket {
		std::array<uint8_t, 256> bytes{};
		size_t size = 0;
		uint64_t receivedUs = 0;
	};
	enum class Fault { None, SessionChanged, Malformed, WrongTag, Full };
	struct FailureSample {
		Packet packet{};
		size_t observedSize = 0;
		bool inputBody = false;
	};
	struct State {
		uint64_t token = 0;
		uint64_t accepted = 0;
		size_t pending = 0;
		bool active = false;
		Fault fault = Fault::None;
		size_t controlPending = 0;
	};
	uint64_t Start(std::string_view discID, const Route &route) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (discID != "ULUS10466" || active_ || route.epoch == 0 || route.socket <= 0 || route.port == 0 ||
			(route.peer[0] & 1) || route.peer == MAC{} ||
			((route.matchEpoch == 0) != (route.privateSession == PrivateSession{})) ||
			((route.controlEpoch == 0) != (route.controlRoom == PrivateSession{})) ||
			nextToken_ == (std::numeric_limits<uint64_t>::max)()) {
			return 0;
		}
		failure_ = {};
		failureAvailable_ = false;
		state_ = {};
		state_.token = ++nextToken_;
		route_ = route;
		first_ = 0;
		controlFirst_ = 0;
		active_ = true;
		return state_.token;
	}
	bool Stop(uint64_t token) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!token || token != state_.token) {
			return false;
		}
		Deactivate();
		return true;
	}
	void Reset() {
		std::lock_guard<std::mutex> lock(mutex_);
		Deactivate();
		state_.token = 0;
	}
	bool MightBeActive() const { return active_.load(std::memory_order_relaxed); }
	uint64_t CaptureToken() {
		if (!MightBeActive()) {
			return 0;
		}
		std::lock_guard<std::mutex> lock(mutex_);
		return active_ ? state_.token : 0;
	}
	void Observe(uint64_t token, uint64_t epoch, int socket, const MAC &peer, uint16_t port, const uint8_t *bytes, size_t size, uint64_t receivedUs) {
		if (!MightBeActive()) {
			return;
		}
		std::lock_guard<std::mutex> lock(mutex_);
		if (!token || token != state_.token || !CheckEpoch(epoch) || socket != route_.socket || peer != route_.peer || port != route_.port) {
			return;
		}
		const uint8_t *const receivedBytes = bytes;
		const size_t receivedSize = size;
		if (route_.matchEpoch) {
			// The modified ISO strips this transport envelope after the native HLE
			// receive. Copy the same inner datagram, without altering guest outputs.
			if (!bytes || size < PRIVATE_HEADER_BYTES || size > PRIVATE_HEADER_BYTES + WirePacket::MAX_BYTES ||
				ReadWord(bytes) != 0x50473654 || ReadWord(bytes + 4) != 0x2001 ||
				ReadWord(bytes + 28) != size - PRIVATE_HEADER_BYTES || size == PRIVATE_HEADER_BYTES) {
				FailPacket(Fault::Malformed, bytes, size, receivedUs, false);
				return;
			}
			// Old-room/rematch packets are ignored just as the ISO ignores them.
			// A packet never changes the bound session implicitly.
			if (!std::equal(route_.privateSession.begin(), route_.privateSession.end(), bytes + 8) ||
				ReadWord(bytes + 24) != route_.matchEpoch) {
				return;
			}
			bytes += PRIVATE_HEADER_BYTES;
			size -= PRIVATE_HEADER_BYTES;
		}
		WirePacket wire;
		if (!WirePacket::Decode(bytes, size, &wire)) {
			FailPacket(Fault::Malformed, receivedBytes, receivedSize, receivedUs, false);
			return;
		}
		bool hasInputs = false;
		for (size_t i = 0; i < wire.count; ++i) {
			const auto &message = wire.messages[i];
			if (message.type != 5) {
				continue;
			}
			Batch batch;
			if (!Batch::Decode(bytes + message.bodyOffset, message.bodyBytes, &batch)) {
				FailPacket(Fault::Malformed, receivedBytes, receivedSize, receivedUs, true);
				return;
			}
			if (batch.tag != route_.tag) {
				FailPacket(Fault::WrongTag, receivedBytes, receivedSize, receivedUs, true);
				return;
			}
			hasInputs |= batch.count != 0;
		}
		if (!hasInputs) {
			return;
		}
		if (state_.pending == Capacity) {
			Fail(Fault::Full);
			return;
		}
		auto &packet = packets_[(first_ + state_.pending) % Capacity];
		std::copy_n(bytes, size, packet.bytes.begin());
		packet.size = size;
		packet.receivedUs = receivedUs;
		++state_.pending;
		++state_.accepted;
	}
	bool Pop(uint64_t token, uint64_t epoch, Packet *out) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!out || !token || token != state_.token || !CheckEpoch(epoch) || !state_.pending) {
			return false;
		}
		*out = packets_[first_];
		packets_[first_] = {};
		first_ = (first_ + 1) % Capacity;
		--state_.pending;
		return true;
	}
	bool PopControl(uint64_t token, uint64_t epoch, ControlPacket *out) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!out || !token || token != state_.token || !CheckEpoch(epoch) || !state_.controlPending) return false;
		*out = controls_[controlFirst_];
		controls_[controlFirst_] = {};
		controlFirst_ = (controlFirst_ + 1) % controls_.size();
		--state_.controlPending;
		return true;
	}
	bool RouteForSend(uint64_t token, uint64_t epoch, Route *out) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!out || !token || token != state_.token || !CheckEpoch(epoch)) return false;
		*out = route_;
		return true;
	}
	bool ObserveControl(uint64_t token, uint64_t epoch, const MAC &peer, const uint8_t *bytes, size_t size, uint64_t receivedUs) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!token || token != state_.token || !CheckEpoch(epoch) || peer != route_.peer) return false;
		const uint8_t *body = nullptr;
		size_t bodySize = 0;
		if (!RelayControlDatagram::Decode(route_.ControlRoom(), route_.ControlEpoch(), bytes, size, &body, &bodySize) ||
			state_.controlPending == controls_.size()) return false;
		auto &packet = controls_[(controlFirst_ + state_.controlPending) % controls_.size()];
		std::copy_n(body, bodySize, packet.bytes.begin());
		packet.size = bodySize; packet.receivedUs = receivedUs;
		++state_.controlPending;
		return true;
	}
	// Bounded, owned evidence of a rejected receive. Never a usable input packet.
	bool CopyFailure(uint64_t token, FailureSample *out) {
		std::lock_guard<std::mutex> lock(mutex_);
		if (!out || !token || token != state_.token || !failureAvailable_ ||
			(state_.fault != Fault::Malformed && state_.fault != Fault::WrongTag)) {
			return false;
		}
		*out = failure_;
		return true;
	}
	State Status(uint64_t epoch) {
		std::lock_guard<std::mutex> lock(mutex_);
		CheckEpoch(epoch);
		auto state = state_;
		state.active = active_;
		return state;
	}

private:
	bool CheckEpoch(uint64_t epoch) {
		if (active_ && (!epoch || epoch != route_.epoch)) {
			Fail(Fault::SessionChanged);
		}
		return active_;
	}
	void Deactivate() {
		active_ = false;
		packets_ = {};
		controls_ = {};
		failure_ = {};
		failureAvailable_ = false;
		state_.pending = 0;
		state_.controlPending = 0;
		first_ = 0;
		controlFirst_ = 0;
	}
	void Fail(Fault fault) {
		Deactivate();
		state_.fault = fault;
	}
	void FailPacket(Fault fault, const uint8_t *bytes, size_t size, uint64_t receivedUs, bool inputBody) {
		Fail(fault);
		failureAvailable_ = true;
		failure_.observedSize = size;
		failure_.inputBody = inputBody;
		failure_.packet.receivedUs = receivedUs;
		// Oversized/null input is not a promise of accessible storage. Keep the size
		// but do not attempt a diagnostic read beyond the validated packet bound.
		if (bytes && size <= WirePacket::MAX_BYTES) {
			std::copy_n(bytes, size, failure_.packet.bytes.begin());
			failure_.packet.size = size;
		}
	}
	mutable std::mutex mutex_;
	std::atomic<bool> active_{false};
	std::array<Packet, Capacity> packets_{};
	std::array<ControlPacket, 8> controls_{};
	Route route_;
	State state_;
	FailureSample failure_{};
	bool failureAvailable_ = false;
	size_t first_ = 0;
	size_t controlFirst_ = 0;
	uint64_t nextToken_ = 0;
};

using OnlineInbox = PacketInbox<32>;

// Keep the last native receive per socket so a game hook can identify framing
// even when an ISO unwraps its private transport before returning to the caller.
// Resolution requires the exact delivered inner bytes and the same transport
// generation, socket, opponent and port. Receipts never rebind an active inbox.
template <size_t SocketCount>
class PrivateReceiveFraming {
public:
	using MAC = OnlineInbox::MAC;
	using Session = OnlineInbox::PrivateSession;
	void Observe(uint64_t epoch, int socket, const MAC &peer, uint16_t port, const uint8_t *bytes, size_t size) {
		if (socket < 1 || size_t(socket) > SocketCount) return;
		std::lock_guard<std::mutex> lock(mutex_);
		auto &receipt = receipts_[socket - 1];
		receipt.epoch = 0;
		if (!epoch || !bytes || size <= 32 || size > 32 + WirePacket::MAX_BYTES ||
			ReadWord(bytes) != 0x50473654 || ReadWord(bytes + 4) != 0x2001 ||
			ReadWord(bytes + 28) != size - 32 || !ReadWord(bytes + 24)) return;
		Session session;
		std::copy_n(bytes + 8, session.size(), session.begin());
		WirePacket wire;
		if (session == Session{} || !WirePacket::Decode(bytes + 32, size - 32, &wire)) return;
		receipt.epoch = epoch; receipt.peer = peer; receipt.port = port;
		receipt.session = session; receipt.matchEpoch = ReadWord(bytes + 24);
		receipt.size = size - 32;
		std::copy_n(bytes + 32, receipt.size, receipt.bytes.begin());
	}
	bool Resolve(uint64_t epoch, int socket, const MAC &peer, uint16_t port, const uint8_t *inner, size_t size,
		Session *session, uint32_t *matchEpoch) const {
		if (!epoch || socket < 1 || size_t(socket) > SocketCount || !inner || !session || !matchEpoch) return false;
		std::lock_guard<std::mutex> lock(mutex_);
		const auto &receipt = receipts_[socket - 1];
		if (receipt.epoch != epoch || receipt.peer != peer || receipt.port != port || receipt.size != size ||
			!std::equal(receipt.bytes.begin(), receipt.bytes.begin() + size, inner)) return false;
		*session = receipt.session; *matchEpoch = receipt.matchEpoch;
		return true;
	}
private:
	struct Receipt {
		uint64_t epoch = 0;
		MAC peer{};
		uint16_t port = 0;
		Session session{};
		uint32_t matchEpoch = 0;
		std::array<uint8_t, WirePacket::MAX_BYTES> bytes{};
		size_t size = 0;
	};
	mutable std::mutex mutex_;
	std::array<Receipt, SocketCount> receipts_{};
};

}  // namespace Tekken6Rollback
