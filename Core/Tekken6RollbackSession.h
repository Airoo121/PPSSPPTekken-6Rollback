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

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace Tekken6Rollback {

// CPU-owner session. It installs verified native input cuts, never runs the CPU
// recursively, and keeps the existing bounded localhost experiment available to
// both headless and interactive entry points.
class NativeSession {
public:
	NativeSession(const std::string &report, bool correction, bool boundary, bool shadow, bool live, bool controller, bool continuous, bool auditOnly = false, bool automatic = false);
	~NativeSession();
	NativeSession(const NativeSession &) = delete;
	NativeSession &operator=(const NativeSession &) = delete;
	bool BeforeRun();
	bool Replaying() const;
	bool OwnsStop() const;
	bool AuthorizesNativePdpSender(uint64_t token, int receiver) const;
	bool Finish();
	bool CanRearmAfterAbort() const;
	bool AuthorizesRoundWire(uint64_t token, const std::array<uint8_t, 16> &session, uint32_t epoch) const;
	bool PinOutgoingInputs(uint8_t *bytes, size_t size);
	void SendEarlyInputs();
private:
	class Impl;
	std::unique_ptr<Impl> impl_;
};

// Published by the CPU owner. UI reads never inspect the live session or guest memory.
enum class NetcodeStatus { DelayBased, RollbackActive, RoundTransition, Stopped };
NetcodeStatus GetNetcodeStatus();
// The match is stopped at the prediction limit until the opponent's inputs arrive, and the
// game runs at a quarter of its speed. For the sound output; any thread.
bool WaitingForOpponent();
// Emu thread, every flip: while a rollback match runs, settings that let the two
// players' games drift apart are held at safe values (the player's own come back
// afterwards, and settings files keep them), and Android holds low-latency Wi-Fi.
void UpdateRollbackMatchState();

// Frameskip, auto frameskip, skip buffer effects, forced depth raster and the
// software renderer change emulated GE cycles or guest VRAM, so two players
// with different values desync. While Tekken 6 rollback is enabled for the
// running game they are held at safe values in memory only; the user's saved
// choice is kept for when rollback is turned off.
bool LocksDeterminismSettings();
// Applies the lock; returns true if any value had to be changed. Cheap enough
// to call every flip, so a change made in the in-game menu is undone at once.
bool EnforceDeterminismSettings();

// CPU owner only. Research uses a launch-only report path; automatic relay
// startup uses the saved network setting and writes its own diagnostic report.
void PollCoreExperiment();
void ResetCoreExperiment();
bool CoreExperimentReplaying();
// Provider permission for the signature-checked coordinator's own CPU callback.
bool OwnsExperimentalCut();
// CPU owner, live sends only: puts back any local input whose record changed
// after it was first sent or used. Returns true if `bytes` was rewritten.
bool PinOutgoingInputs(uint8_t *bytes, size_t size);
// CPU owner, every flip: sends local inputs the game made this frame right away.
void SendEarlyInputs();
// CPU-owner HLE calls, bound to a verified session and exact receive route.
bool OwnsNativePdpSender(uint64_t token, int receiver);
// CPU callback only: authority is bound to the fully acknowledged reset plan.
bool OwnsAgreedRoundReset(uint64_t token, const std::array<uint8_t, 16> &session, uint32_t epoch);

}  // namespace Tekken6Rollback
