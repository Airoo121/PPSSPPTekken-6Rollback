// Copyright (c) 2012- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <string>

// Host telemetry is never rewound with emulated state. Only a negotiated rollback
// session may publish here. Ordinary Ad Hoc traffic and offline replay do not start one.
class RollbackMetrics {
public:
	using Clock = std::chrono::steady_clock;
	using Time = Clock::time_point;
	using Session = uint64_t;
	static constexpr auto TIMEOUT = std::chrono::seconds(5);
	static constexpr uint64_t MAX_FRAME_METRIC = 120;

	enum class Transport : uint8_t {
		UNKNOWN = 0,
		TCP = 1,        // relay over TCP
		UDP = 2,        // direct UDP P2P
		UDP_RELAY = 3,  // relay over UDP (ENet)
	};
	enum class PerfStatus : uint8_t {
		UNKNOWN = 0,
		OK = 1,
		LOCAL_SLOW = 2,
		PEER_SLOW = 3,
		BOTH_SLOW = 4,
	};

	struct Snapshot {
		bool active = false;
		std::optional<uint32_t> pingMs;
		std::optional<uint32_t> delayFrames;
		uint32_t rollbackFrames = 0;
		// Rollback profile line (v0.4). Profile -1 = none published.
		int profile = -1;
		std::optional<uint32_t> recommendedDelayFrames;
		std::optional<uint32_t> jitterMs;
		uint32_t correctionsPerMinute = 0;
		Transport transport = Transport::UNKNOWN;
		PerfStatus perfStatus = PerfStatus::UNKNOWN;
	};

	Session BeginSession(uint64_t peer) {
		std::lock_guard<std::mutex> guard(mutex_);
		state_ = {};
		if (peer == 0 || nextSession_ == (std::numeric_limits<Session>::max)()) {
			return 0;
		}
		state_.session = ++nextSession_;
		state_.peer = peer;
		return state_.session;
	}

	bool EndSession(Session session) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session) {
			return false;
		}
		state_ = {};
		return true;
	}

	void Reset() {
		std::lock_guard<std::mutex> guard(mutex_);
		state_ = {};
	}

	bool SetGameplayActive(Session session, bool active) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session) {
			return false;
		}
		state_.gameplay = active;
		if (!active) {
			state_.delayFrames.reset();
			state_.lastAppliedFrame.reset();
			state_.lastCorrectionFrame = 0;
			state_.correctionNext = state_.correctionCount = 0;
			state_.perfStatus = PerfStatus::UNKNOWN;
		}
		return true;
	}

	// Called only for a validated packet from the negotiated opponent.
	bool RecordPeerPacket(Session session, uint64_t peer, Time now = Clock::now()) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (!Matches(session, peer) || (state_.lastPeerPacket && now < *state_.lastPeerPacket)) {
			return false;
		}
		state_.lastPeerPacket = now;
		return true;
	}

	// Timestamp at transport submission. Echoes must traverse the opponent's input
	// transport, including its relay when used. A server ping is not a peer RTT.
	bool RecordProbeSent(Session session, uint64_t peer, uint64_t nonce, Time now = Clock::now()) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (!Matches(session, peer) || nonce <= state_.lastSentNonce) {
			return false;
		}
		for (auto &probe : state_.probes) {
			if (probe.nonce == 0 || (now >= probe.sent && now - probe.sent > TIMEOUT)) {
				probe = {nonce, now};
				state_.lastSentNonce = nonce;
				return true;
			}
		}
		return false;
	}

	bool RecordProbeReply(Session session, uint64_t peer, uint64_t nonce, Time now = Clock::now()) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (!Matches(session, peer) || nonce == 0) {
			return false;
		}
		for (auto &probe : state_.probes) {
			if (probe.nonce == nonce) {
				const Time sent = probe.sent;
				probe = {};
				if (!Fresh(now, sent) || nonce <= state_.lastMeasuredNonce ||
					(state_.lastPeerPacket && now < *state_.lastPeerPacket)) {
					return false;
				}
				const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now - sent).count();
				state_.pingMs = (uint32_t)((us + 500) / 1000);
				state_.lastPing = now;
				state_.lastPeerPacket = now;
				state_.lastMeasuredNonce = nonce;
				return true;
			}
		}
		return false;
	}

	// Report the real sampling and application simulation frames, once on the live
	// timeline. Resimulation and a configured maximum delay are not measurements.
	bool RecordAppliedLocalInput(Session session, uint64_t sampledFrame, uint64_t appliedFrame) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session || !state_.gameplay || appliedFrame < sampledFrame ||
			appliedFrame - sampledFrame > MAX_FRAME_METRIC ||
			(state_.lastAppliedFrame && appliedFrame <= *state_.lastAppliedFrame)) {
			return false;
		}
		state_.delayFrames = (uint32_t)(appliedFrame - sampledFrame);
		state_.lastAppliedFrame = appliedFrame;
		return true;
	}

	// The selected profile and this device's automatic delay recommendation for
	// the current round (the agreed delay is delayFrames, measured per update).
	bool SetDelayController(Session session, int profile, uint32_t recommendedFrames) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session || profile < 0 || profile > 2 ||
			recommendedFrames < 1 || recommendedFrames > 12) return false;
		state_.profile = profile;
		state_.recommendedDelayFrames = recommendedFrames;
		return true;
	}
	bool SetTransport(Session session, Transport transport) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session) return false;
		state_.transport = transport;
		return true;
	}
	bool SetPerfStatus(Session session, PerfStatus status) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session) return false;
		state_.perfStatus = status;
		return true;
	}
	// Smoothed jitter from the probe echoes (only once enough samples exist).
	bool SetJitter(Session session, uint32_t jitterMs) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session) return false;
		state_.jitterMs = jitterMs;
		return true;
	}

	// resumedFrame is the first unexecuted frame after successful catch-up.
	// lateFrames: how late the opponent's input was; the rest of the replay only
	// returns to an earlier save point. Do not publish an attempted, aborted or
	// merely requested correction.
	bool RecordCompletedCorrection(Session session, uint64_t restoredFrame, uint64_t resumedFrame, uint32_t lateFrames, Time now = Clock::now()) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (session == 0 || session != state_.session || !state_.gameplay || resumedFrame <= restoredFrame ||
			resumedFrame - restoredFrame > MAX_FRAME_METRIC || resumedFrame < state_.lastCorrectionFrame ||
			!lateFrames || lateFrames > resumedFrame - restoredFrame) {
			return false;
		}
		state_.lastCorrectionFrame = resumedFrame;
		state_.correctionTimes[state_.correctionNext] = now;
		state_.correctionLate[state_.correctionNext] = lateFrames;
		state_.correctionNext = (state_.correctionNext + 1) % state_.correctionTimes.size();
		if (state_.correctionCount < state_.correctionTimes.size()) ++state_.correctionCount;
		return true;
	}

	Snapshot Read(Time now = Clock::now()) const {
		std::lock_guard<std::mutex> guard(mutex_);
		Snapshot result;
		if (state_.session == 0 || !state_.gameplay || !state_.lastPeerPacket || !Fresh(now, *state_.lastPeerPacket)) {
			return result;
		}
		result.active = true;
		if (state_.lastPing && Fresh(now, *state_.lastPing)) {
			result.pingMs = state_.pingMs;
		}
		result.delayFrames = state_.delayFrames;
		result.profile = state_.profile;
		result.recommendedDelayFrames = state_.recommendedDelayFrames;
		result.transport = state_.transport;
		result.perfStatus = state_.perfStatus;
		if (result.pingMs) result.jitterMs = state_.jitterMs;
		// Completed rollbacks in the last minute (a 128-entry window), and the average
		// depth over the last second, 0 when it had none.
		uint32_t recent = 0, late = 0;
		for (size_t i = 0; i < state_.correctionCount; ++i) {
			const Time at = state_.correctionTimes[i];
			if (now < at) continue;
			if (now - at <= std::chrono::seconds(60)) ++result.correctionsPerMinute;
			if (now - at <= std::chrono::seconds(1)) { ++recent; late += state_.correctionLate[i]; }
		}
		if (recent) result.rollbackFrames = (late * 2 + recent) / (recent * 2);
		return result;
	}

	// Diagnostics for the overlay itself (UI thread writes, reports read).
	void NoteOverlay(bool drawn) {
		overlayCalls_.fetch_add(1, std::memory_order_relaxed);
		if (drawn) overlayDrawn_.fetch_add(1, std::memory_order_relaxed);
	}
	// UI w/h, presenter px w/h, display px w/h, dp w/h, game rect px x/y/w/h,
	// safe area x/y/w/h: enough to place the bar on any phone from a report.
	static constexpr size_t GEOMETRY = 16;
	void NoteOverlayGeometry(const std::array<float, GEOMETRY> &values) {
		for (size_t i = 0; i < GEOMETRY; ++i) geometry_[i].store(values[i], std::memory_order_relaxed);
	}
	std::array<float, GEOMETRY> OverlayGeometry() const {
		std::array<float, GEOMETRY> out{};
		for (size_t i = 0; i < GEOMETRY; ++i) out[i] = geometry_[i].load(std::memory_order_relaxed);
		return out;
	}
	uint32_t OverlayCalls() const { return overlayCalls_.load(std::memory_order_relaxed); }
	uint32_t OverlayDrawn() const { return overlayDrawn_.load(std::memory_order_relaxed); }

	static std::string Format(const Snapshot &snapshot) {
		if (!snapshot.active) {
			return {};
		}
		// Tekken 8 style row. Ping is the peer round trip (RTT) through the input
		// transport; Delay Frames the delay applied to the latest live update;
		// Rollback Frames how late the opponent's inputs were in the rollbacks of the
		// last second, 0 without one; Jitter the typical RTT variation
		// (median deviation of recent probes). Unavailable values show "--".
		// A slow device has no words here: DrawRollbackStats turns the text amber.
		const std::string ping = snapshot.pingMs ? std::to_string(*snapshot.pingMs) + "ms" : "--";
		const std::string delay = snapshot.delayFrames ? std::to_string(*snapshot.delayFrames) + "f" : "--";
		const std::string jitter = snapshot.jitterMs ? std::to_string(*snapshot.jitterMs) + "ms" : "--";
		std::string out = "Ping: " + ping;
		if (snapshot.transport == Transport::UDP) out += " (UDP)";
		else if (snapshot.transport == Transport::UDP_RELAY) out += " (UDP relay)";
		else if (snapshot.transport == Transport::TCP) out += " (TCP)";
		out += "   Delay Frames: " + delay;
		out += "   Rollback Frames: " + std::to_string(snapshot.rollbackFrames) + "f";
		out += "   Jitter: " + jitter;
		return out;
	}

private:
	struct Probe {
		uint64_t nonce = 0;
		Time sent{};
	};
	struct State {
		Session session = 0;
		uint64_t peer = 0;
		bool gameplay = false;
		std::optional<Time> lastPeerPacket;
		std::optional<Time> lastPing;
		std::optional<uint32_t> pingMs;
		std::optional<uint32_t> delayFrames;
		std::optional<uint64_t> lastAppliedFrame;
		uint64_t lastCorrectionFrame = 0;
		uint64_t lastSentNonce = 0;
		uint64_t lastMeasuredNonce = 0;
		std::array<Probe, 8> probes{};
		int profile = -1;
		std::optional<uint32_t> recommendedDelayFrames;
		std::optional<uint32_t> jitterMs;
		Transport transport = Transport::UNKNOWN;
		PerfStatus perfStatus = PerfStatus::UNKNOWN;
		std::array<Time, 128> correctionTimes{};
		std::array<uint32_t, 128> correctionLate{};
		size_t correctionNext = 0, correctionCount = 0;
	};
	bool Matches(Session session, uint64_t peer) const {
		return session != 0 && session == state_.session && peer == state_.peer;
	}
	static bool Fresh(Time now, Time then) {
		return now >= then && now - then <= TIMEOUT;
	}
	mutable std::mutex mutex_;
	std::atomic<uint32_t> overlayCalls_{0}, overlayDrawn_{0};
	std::array<std::atomic<float>, GEOMETRY> geometry_{};
	Session nextSession_ = 0;
	State state_;
};

inline RollbackMetrics &GetRollbackMetrics() {
	static RollbackMetrics metrics;
	return metrics;
}
