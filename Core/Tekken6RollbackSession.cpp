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

#include "ppsspp_config.h"
#include "Core/RollbackMetrics.h"
#include "Core/RollbackRestoreSkip.h"
#include "Core/Tekken6RollbackSession.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <vector>

#if PPSSPP_PLATFORM(WINDOWS)
#include "Common/CommonWindows.h"
#if !defined(__MINGW32__) && !PPSSPP_PLATFORM(UWP)
#include <process.h>
#endif
#else
#include <unistd.h>
#endif

#include "Common/File/FileUtil.h"
#include "Common/File/DirListing.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/Crypto/sha256.h"
#include "Common/Crypto/sha1.h"
#include "Common/Data/Format/JSONWriter.h"
#include "Common/Net/SocketCompat.h"
#include "Common/StringUtils.h"
#include "Common/TimeUtil.h"
#include "Common/System/OSD.h"
#include "Common/System/System.h"
#include "Common/CPUDetect.h"
#include "Common/Thread/ThreadUtil.h"
#include "Core/MIPS/MIPSVFPUUtils.h"
#if PPSSPP_PLATFORM(ANDROID)
#include <sys/system_properties.h>
#endif
#include "Core/Config.h"
#include "Core/Core.h"
#include "Core/CoreTiming.h"
#include "Core/Debugger/Breakpoints.h"
#include "Core/FrameTiming.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/GGPORollback.h"
#include "Core/Tekken6Mods.h"
#include "ext/aemu_postoffice/client/postoffice_client.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/ReplaceTables.h"
#include "Core/HLE/proAdhoc.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/HLE/sceSas.h"
#include "Core/HLE/__sceAudio.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HW/Display.h"
#include "Core/MemMap.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/MIPSAnalyst.h"
#include "Core/MIPS/JitCommon/JitBlockCache.h"
#include "Core/SaveState.h"
#include "GPU/GPUCommon.h"
#include "GPU/Common/TextureCacheCommon.h"
#include "Core/System.h"
#include "Core/Tekken6RollbackGame.h"
#include "Core/RollbackUdpP2P.h"
#include "Core/RollbackReportWriter.h"
#include "Core/RollbackReport.h"
#include "Core/RollbackReplayProfiler.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/RollbackFastCores.h"
#include "Common/CPUDetect.h"
#include "Common/File/DirListing.h"
#include "Common/System/Request.h"
#include "Common/System/System.h"
#include "Common/Thread/ThreadManager.h"
#include "Core/HLE/sceKernelThread.h"

namespace Tekken6Rollback {
static thread_local bool experimentalCut = false;
static bool automaticCoreSession = false;
// Consecutive automatic startups that fell back; sets the retry back-off.
static int automaticFallbackStreak = 0;
struct RoundContinuation {
	GGPORollback::RelayHandshakeMessage plan;
	u32 manager = 0, localSlot = 0;
	Tekken6Rollback::OnlineInbox::MAC peer{};
};
static std::optional<RoundContinuation> pendingRoundContinuation;
static std::atomic<NetcodeStatus> netcodeStatus{NetcodeStatus::DelayBased};
// Lag of the most recent rollback round on this device (CPU owner only). Each
// round's session proposes its input delay from the previous round's sample.
static RoundLagSample lastRoundLag;
static double lastRoundLagAt = -1e9;
// Automatic input delay (v0.4): smoothed RTT/jitter from this opponent's probe
// echoes and the delay this opponent's build supports, kept across rounds.
static NetConditionMeter netMeter;
static uint64_t netMeterPeer = 0;
static double netMeterAt = -1e9;
static uint64_t delayCapabilityPeer = 0;
static int delayCapabilityMax = 0;
static double delayCapabilityAt = -1e9;
NetcodeStatus GetNetcodeStatus() { return netcodeStatus.load(std::memory_order_relaxed); }
static std::atomic<double> opponentWaitAt{-1.0};
bool WaitingForOpponent() {
	// A wait yields to the host at least once a frame. Stops often come in groups with a few
	// frames between them: keep those together.
	const double at = opponentWaitAt.load(std::memory_order_relaxed);
	return at >= 0.0 && time_now_d() - at < 0.1;
}
bool LocksDeterminismSettings() {
	return g_Config.bEnableTekken6Rollback && g_paramSFO.GetDiscID() == "ULUS10466";
}
bool EnforceDeterminismSettings() {
	if (!LocksDeterminismSettings()) return false;
	bool changed = false;
	auto hold = [&changed](auto &setting, auto safe) {
		if (setting == safe) return;
		setting = safe;
		g_Config.DoNotSaveSetting(&setting);  // keep the user's saved value
		changed = true;
	};
	hold(g_Config.iFrameSkip, 0);
	hold(g_Config.bAutoFrameSkip, false);
	hold(g_Config.bSkipBufferEffects, false);
	hold(g_Config.bSoftwareRendering, false);
	if (g_Config.iDepthRasterMode == (int)DepthRasterMode::FORCE_ON)
		hold(g_Config.iDepthRasterMode, (int)DepthRasterMode::DEFAULT);
	if (changed) {
		NOTICE_LOG(Log::sceNet, "Rollback: held frameskip/buffer effects/software rendering/forced depth raster at safe values");
		g_OSD.Show(OSDType::MESSAGE_INFO, "Frameskip, Skip Buffer Effects, software rendering and forced lens flare occlusion stay off while rollback netcode is on", 6.0f, "t6rollbacklock");
	}
	return changed;
}
static const char *PacketReceiveResultName(GGPORollback::PacketReceiveResult result) {
	switch (result) {
	case GGPORollback::PacketReceiveResult::Processed: return "processed";
	case GGPORollback::PacketReceiveResult::NoInputs: return "no inputs";
	case GGPORollback::PacketReceiveResult::Invalid: return "invalid";
	case GGPORollback::PacketReceiveResult::WrongTag: return "wrong tag";
	case GGPORollback::PacketReceiveResult::Faulted: return "faulted";
	}
	return "unknown";
}

static bool rollbackMatchStateHeld = false;
static void SetRollbackMatchState(bool inMatch) {
	const bool skipBuffersBefore = g_Config.bSkipBufferEffects;
	if (inMatch) {
		g_Config.HoldSetting(&g_Config.iFrameSkip, 0);
		g_Config.HoldSetting(&g_Config.bAutoFrameSkip, false);
		g_Config.HoldSetting(&g_Config.bSkipBufferEffects, false);
		if (g_Config.iDepthRasterMode == (int)DepthRasterMode::FORCE_ON)
			g_Config.HoldSetting(&g_Config.iDepthRasterMode, (int)DepthRasterMode::DEFAULT);
	} else {
		g_Config.ReleaseHeldSettings();
	}
	if (skipBuffersBefore != g_Config.bSkipBufferEffects)
		System_PostUIMessage(UIMessage::GPU_CONFIG_CHANGED);
	if (inMatch != rollbackMatchStateHeld) {
		rollbackMatchStateHeld = inMatch;
		INFO_LOG(Log::sceNet, "Rollback match %s: frameskip/buffer effects/forced depth raster %s", inMatch ? "started" : "over",
			inMatch ? "held at safe values" : "back to the player's settings");
#if PPSSPP_PLATFORM(ANDROID)
		System_SetRollbackWifiLock(inMatch);
#endif
		RollbackFastCores::SetMatch(inMatch);
	}
}
void UpdateRollbackMatchState() {
	const NetcodeStatus status = GetNetcodeStatus();
	const bool inMatch = g_Config.bEnableTekken6Rollback &&
		(status == NetcodeStatus::RollbackActive || status == NetcodeStatus::RoundTransition);
	if (inMatch || rollbackMatchStateHeld) SetRollbackMatchState(inMatch);
}

// Device and build identity for every match report, so reports from different
// builds, phones and PCs can be compared (2026-12-16 investigation, R1).
static std::string ReportSystemProperty(const char *name) {
#if PPSSPP_PLATFORM(ANDROID)
	char value[PROP_VALUE_MAX] = {};
	__system_property_get(name, value);
	return value;
#else
	(void)name;
	return "";
#endif
}
static double ReportTotalRamMiB() {
#if PPSSPP_PLATFORM(WINDOWS) && !PPSSPP_PLATFORM(UWP)
	MEMORYSTATUSEX st{};
	st.dwLength = sizeof(st);
	return GlobalMemoryStatusEx(&st) ? (double)st.ullTotalPhys / (1024.0 * 1024.0) : -1.0;
#elif PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(LINUX)
	const long pages = sysconf(_SC_PHYS_PAGES), pageSize = sysconf(_SC_PAGESIZE);
	return pages > 0 && pageSize > 0 ? (double)pages * (double)pageSize / (1024.0 * 1024.0) : -1.0;
#else
	return -1.0;
#endif
}
static void WriteReportDeviceInfo(json::JsonWriter &j) {
	j.writeString("appVersion", ROLLBACK_APP_VERSION);
	j.writeString("buildVersion", PPSSPP_GIT_VERSION);
	j.writeString("deviceName", System_GetProperty(SYSPROP_NAME));
	j.writeInt("systemVersion", System_GetPropertyInt(SYSPROP_SYSTEMVERSION));
	j.writeString("socModel", ReportSystemProperty("ro.soc.model"));
	j.writeString("boardPlatform", ReportSystemProperty("ro.board.platform"));
	j.writeInt("cpuCores", cpu_info.num_cores);
	j.writeFloat("totalRamMiB", ReportTotalRamMiB());
	j.writeInt("gpuBackend", g_Config.iGPUBackend);
	j.writeBool("softwareRendering", g_Config.bSoftwareRendering);
	j.writeFloat("displayRefreshHz", System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE));
	j.writeInt("displayFramerateMode", g_Config.iDisplayFramerateMode);
	j.writeInt("presentMode", (int)g_frameTiming.PresentMode());
	j.writeBool("lowLatencyPresent", g_Config.bLowLatencyPresent);
	j.writeInt("inflightFrames", g_Config.iInflightFrames);
	j.writeInt("rollbackTransportSetting", g_Config.iRollbackTransport);
	j.writeInt("vfpuMultiDotNeon", vfpu_multi_dot_neon_status());
	j.writeBool("determinismSettingsLocked", LocksDeterminismSettings());
	j.writeBool("matchSettingsHeld", rollbackMatchStateHeld);
	// Enhanced Features switches at boot: 1 lobby, 2 selector, 4 stages, 8 rank; -1 = mods not applied.
	j.writeInt("enhancedFeatures", (Tekken6Mods::ActiveFeatures() & 0x80000000u) ? (int)(Tekken6Mods::ActiveFeatures() & Tekken6Mods::FEATURE_ALL) : -1);
	// When in the emulated frame this device's game sends its input (ms after the
	// frame started). A slow device sends later, so its opponent sees deeper rollbacks.
	u64 sends = 0; double sendAvgMs = 0.0, sendMaxMs = 0.0;
	__NetAdhocInputSendTiming(&sends, &sendAvgMs, &sendMaxMs);
	j.writeFloat("inputSendCount", (double)sends);
	// Relay over UDP (ENet): asked for in settings, sessions that used it, falls back to TCP.
	bool relayUdp = false; unsigned relayUdpSessions = 0, relayUdpFallbacks = 0;
	__NetAdhocRelayUdpStats(&relayUdp, &relayUdpSessions, &relayUdpFallbacks);
	j.writeBool("relayUdpRequested", relayUdp);
	j.writeUint("relayUdpSessions", relayUdpSessions);
	j.writeUint("relayUdpFallbacks", relayUdpFallbacks);
	// ENet connections (relay and lobby) the server ended, and that timed out.
	unsigned relayUdpRemoteDisconnects = 0, relayUdpTimeouts = 0;
	aemu_post_office_enet_drops(&relayUdpRemoteDisconnects, &relayUdpTimeouts);
	j.writeUint("relayUdpRemoteDisconnects", relayUdpRemoteDisconnects);
	j.writeUint("relayUdpTimeouts", relayUdpTimeouts);
	// Failed UDP socket calls and what made the relay sessions reconnect.
	struct aemu_post_office_link_health link{};
	aemu_post_office_link_health(&link);
	j.writeString("relayLinkHealthColumns", "serviceErrors,sendErrors,gaveUp,lastError,revivesOnSend,revivesOnReceive,revivesForced,badHeaders");
	j.pushArray("relayLinkHealth");
	for (double value : {(double)link.service_errors, (double)link.send_errors, (double)link.given_up, (double)link.last_error,
		(double)link.revives_send, (double)link.revives_receive, (double)link.revives_forced, (double)link.bad_headers}) j.writeFloat(value);
	j.pop();
	j.writeFloat("inputSendOffsetAvgMs", sendAvgMs);
	j.writeFloat("inputSendOffsetMaxMs", sendMaxMs);
}
static u32 ReportProcessID() {
#if PPSSPP_PLATFORM(UWP)
	return (u32)GetCurrentProcessId();
#elif PPSSPP_PLATFORM(WINDOWS) && !defined(__MINGW32__)
	return (u32)_getpid();
#else
	return (u32)getpid();
#endif
}
static bool IsOwnedResearchServer() {
	return g_Config.sProAdhocServer == "127.0.0.1" || g_Config.sProAdhocServer == "127.0.0.2";
}
// CPU-owner coordinator for bounded research and opt-in relay startup.
class NativeSession::Impl {
	struct HostWorkTiming {
		u64 count = 0;
		double totalUs = 0, maximumUs = 0, lastUs = 0;
		void Add(double started) {
			lastUs = std::max(0.0, (time_now_d() - started) * 1000000.0);
			++count; totalUs += lastUs; maximumUs = std::max(maximumUs, lastUs);
		}
	};
	struct MeasureHostWork {
		HostWorkTiming &timing;
		double started = time_now_d();
		~MeasureHostWork() { timing.Add(started); }
	};
public:
	explicit Impl(const std::string &report, bool correction, bool boundary, bool shadow, bool live, bool controller, bool continuous, bool auditOnly, bool automatic) : automatic_(automatic), correction_(correction), boundary_(boundary), shadow_(shadow), live_(live), controller_(controller), continuous_(continuous), auditOnly_(auditOnly), report_(report) {
		auditReset_ = auditOnly_ && g_Config.bTekken6RollbackAuditReset;
		// Freeze the diagnostic policy for this session. Research and terminal
		// qualification always retain their independent comparison replay.
		verifyContinuousCorrections_ = !automatic_ || g_Config.bTekken6RollbackTerminalProbe || g_Config.bTekken6RollbackVerifyCorrections;
		oneFrameRequested_ = automatic_ || !g_Config.sTekken6RollbackOneFrame.empty();
		if (automatic_ && pendingRoundContinuation) {
			inheritedRound_ = std::move(pendingRoundContinuation); pendingRoundContinuation.reset();
		}
		RecordRoundHandover(1);
		if (!report_.empty()) {
			WriteReport();
		}
	}
	~Impl() {
		EndNetworkStats(); __DisplaySetRollbackSpeedFactor(1.0); shuttingDown_ = true; ggpo_.reset(); RemoveBreakpoint();
		if (inboxToken_) __NetAdhocStopTekkenInputInbox(inboxToken_);
		// A failed session that could not close its history keeps it open
		// (v1.0.3 crash, 2026-11-10). Close it while guest memory and the
		// controller module still exist, not later from a shared_ptr release.
		if (timeline_ && !SaveState::IsPdpRollbackTimelineReplaying(timeline_)) {
			std::string closeError;
			if (!SaveState::EndPdpRollbackTimeline(timeline_, &closeError))
				WARN_LOG(Log::sceNet, "Tekken6 rollback: open history not closed at shutdown: %s", closeError.c_str());
		}
		timeline_.reset();
	}
	bool PinOutgoingInputs(u8 *bytes, size_t size) {
		if (!automatic_ || !continuous_ || !ggpo_ || !delayConfigReady_ || done_ || Replaying()) return false;
		return localLedger_.PinPacket(bytes, size, continuousTag_, first_) > 0;
	}
	// See GGPORollback::EarlyInputMessage. Called right after the game adds a record
	// (SHADOW_COPY_PC), and at each flip and input cut for one that could not go
	// then; sends once per new record. The ledger pins the record, so this side's own
	// game, the native packet that follows and any resend all carry the same input.
	void SendEarlyInputs(bool atFlip = true) {
		if (!automatic_ || !continuous_ || !ggpo_ || !delayConfigReady_ || done_ || !inboxToken_ || Replaying() ||
			!g_Config.bRollbackEarlyInputs || phase_ != "continuous" || roundDrainSequence_ || !continuousManager_ ||
			(localSlot_ != 1 && localSlot_ != 2) || !Memory::IsValidRange(continuousManager_, 112)) return;
		const u32 local = localSlot_ - 1;
		if (Memory::ReadUnchecked_U32(continuousManager_ + 16) != 1) return;  // Not online any more.
		const u32 newest = Memory::ReadUnchecked_U32(continuousManager_ + 88 + 4 * local) - 1;
		if (newest - first_ >= 0x40000000U) return;
		if (earlySent_ && (s32)(newest - earlyNewest_) <= 0) {
			if (atFlip && earlySentTime_ > 0.0) {  // How long it would have waited for this flip.
				earlyLeadMs_ += (time_now_d() - earlySentTime_) * 1000.0; ++earlyLeads_; earlySentTime_ = 0.0;
			}
			return;
		}
		const u32 base = Memory::ReadUnchecked_U32(continuousManager_ + 28 + 16 * local);
		const u32 flags = Memory::ReadUnchecked_U32(continuousManager_ + 60 + 16 * local);
		if (!Memory::IsValidRange(base, 300 * 76) || !Memory::IsValidRange(flags, 300)) return;
		GGPORollback::EarlyInputMessage message;
		message.session = delaySession_; message.roundEpoch = delayRoundEpoch_;
		message.firstSequence = first_; message.slot = localSlot_;
		const u32 count = std::min<u32>((u32)GGPORollback::EarlyInputMessage::MAX_INPUTS, newest - first_ + 1);
		message.batch.tag = continuousTag_; message.batch.count = (u8)count; message.batch.sequence = newest - count + 1;
		for (u32 i = 0; i < count; ++i) {
			const u32 sequence = message.batch.sequence + i;
			if (!(Memory::ReadUnchecked_U8(flags + sequence % 300) & 1)) return;
			const u8 *raw = Memory::GetPointerUnchecked(base + sequence % 300 * 76);
			auto &input = message.batch.inputs[i];
			for (size_t w = 0; w < input.words.size(); ++w) input.words[w] = ReadWord(raw + 4 * w);
			input.auxiliary = ReadWord(raw + 72);
			localLedger_.Pin(sequence, &input);
		}
		GGPORollback::EarlyInputMessage::Packet packet;
		if (!message.Encode(&packet)) return;
		const bool udp = g_Config.iRollbackTransport == 0 && UdpP2P::Global().SendControl(packet.data(), packet.size());
		// A busy session is not an error: the native packet carries the input anyway.
		if (!udp && __NetAdhocSendTekkenEarlyInputs(inboxToken_, packet.data(), packet.size()) != TekkenRollbackControlSend::Sent) return;
		earlyNewest_ = newest; ++earlySent_;
		if (atFlip) ++earlySentAtFlip_;
		else earlySentTime_ = time_now_d();
	}
	// The opponent's early inputs, taken like its direct UDP inputs.
	void ReceiveEarlyInputs(const u8 *bytes, size_t size) {
		GGPORollback::EarlyInputMessage message;
		if (!ggpo_ || Replaying() || done_ || phase_ != "continuous" || !delayConfigReady_ ||
			!GGPORollback::EarlyInputMessage::Decode(bytes, size, &message) || message.session != delaySession_ ||
			message.roundEpoch != delayRoundEpoch_ || message.firstSequence != first_ ||
			message.slot != 3 - localSlot_ || message.batch.tag != continuousTag_) return;
		++earlyReceived_;
		bool any = false;
		for (u32 i = 0; i < message.batch.count; ++i) {
			GGPORollback::Record record;
			if (!message.batch.inputs[i].ToNormalized(record.data(), record.size())) return;
			// A GGPO fault is sticky: the next native packet or frame reports it with
			// its cause, where handing the match to the game is safe.
			const auto result = ggpo_->ReceiveNativeSample(message.batch.sequence + i, record);
			if (result == GGPORollback::ReceiveResult::Faulted) return;
			if (result == GGPORollback::ReceiveResult::Accepted) { ++continuousAccepted_; ++earlyFirst_; any = true; }
		}
		if (any && relayStartup_) relayStartup_->NoteLiveRemoteInput();
	}
	bool Replaying() const {
		return !done_ && timeline_ && SaveState::IsPdpRollbackTimelineReplaying(timeline_);
	}
	bool BeforeRun() {
		if (done_) EndNetworkStats();  // Round ended, failed or handed to the game.
		if (report_.empty() || done_) {
			if (automatic_ && done_ && Memory::IsValidRange(INPUT_MANAGER_POINTER, 4)) {
				const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
				if (!Memory::IsValidRange(manager, 112) || Memory::ReadUnchecked_U32(manager + 16) != 1) automaticWentOffline_ = true;
			}
			return true;
		}
		// Recovery no longer owns a relay channel. Do not retry the failed
		// startup/readiness sender before the native error path can run.
		if (nativeAborting_) return PollNativeAbort();
		if (nativeDisconnectPending_) {
			if (!Core_IsExecutionBoundary() && !Core_IsStepping()) return true;
			nativeDisconnectPending_ = false;
			return Fail(nativeDisconnectReason_);
		}
		if (inheritedRound_ && !timeline_ && !roundRetired_ && !delayConfigReady_ && !RoundContinuationValid()) {
			CaptureRoundContinuationFailure();
			if (HandOfflineRoundToGame()) return true;
			return Fail("Agreed round continuation lost its reset manager or input generation");
		}
		if (roundRetired_) {
			if (RoundResumeEnabled() && !roundReturnHook_ && !Core_IsExecutionBoundary()) {
				auto addresses = boundaryAddresses_;
				auto route = std::find(addresses.begin(), addresses.end(), ROUTE_PC);
				if (route == addresses.end() || Reader{}.Instruction(RoundResetReturnPC()) != (roundTerminalPhase_ == 7 ? 0x8E629D70 : 0x3C0208C0) ||
					!Core_ClearExecutionBoundary(boundaryToken_)) return Fail("Owned reset-return hook could not replace its retired receive hook");
				boundaryToken_ = 0; *route = RoundResetReturnPC();
				boundaryToken_ = Core_SetExecutionBoundaries(addresses, [this](u32 pc) { OnBoundary(pc); });
				if (!boundaryToken_) return Fail("Owned reset-return hook could not acquire its execution cut");
				boundaryAddresses_ = std::move(addresses); roundReturnHook_ = true;
			}
			if (roundRetireDeadline_ && time_now_d() >= roundRetireDeadline_)
				return Fail("Owned retirement observation expired before the native reset fence");
			if (roundNextDeadline_ && time_now_d() >= roundNextDeadline_)
				return Fail("Owned next-round reset agreement timed out");
			if (!PumpRelayStartup()) return Fail("Owned retired round lost its bound relay control channel");
			if (!SendRoundDrainAgreement()) return Fail("Owned retired round could not retransmit its terminal agreement");
			if (!DrainWarmupInbox()) return Fail("Owned retired round lost its native input observer");
			return true;
		}
		if (relayStartup_ && timeline_ && !Replaying() && !PumpRelayStartup()) return Fail("Relay rollback control connection failed after activation");
		if (!SendDelayReady()) return Fail("Owned 1F readiness send failed");
		// Keep the verified receive cut to drain packet bursts between input cuts.
		// Install both reset barriers outside the receive callback.
		if (continuous_ && installed_ && inboxToken_ && (!automatic_ || timeline_) && !resetFenceInstalled_ && !Core_IsExecutionBoundary()) {
			for (u32 i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i)
				if (Reader{}.Instruction(INPUT_RESET_PC + i * 4) != INPUT_RESET_SIGNATURE[i])
					return Fail("Unsupported native reset fence instructions");
			for (u32 i = 0; i < INPUT_MODE_RESET_SIGNATURE.size(); ++i)
				if (Reader{}.Instruction(INPUT_MODE_RESET_PC + i * 4) != INPUT_MODE_RESET_SIGNATURE[i])
					return Fail("Unsupported native mode-reset fence instructions");
			if (g_breakpoints.IsAddressBreakPoint(INPUT_MODE_RESET_PC) || g_breakpoints.IsAddressBreakPoint(INPUT_RESET_PC))
				return Fail("Native reset barriers would replace a debugger breakpoint");
			auto replacement = boundaryAddresses_;
			auto route = std::find(replacement.begin(), replacement.end(), ROUTE_PC);
			if (route == replacement.end() || !Core_ClearExecutionBoundary(boundaryToken_)) return Fail("Native reset fence lost its route cut");
			boundaryToken_ = 0; replacement.push_back(INPUT_RESET_PC);
			replacement.push_back(INPUT_MODE_RESET_PC);
			boundaryToken_ = Core_SetExecutionBoundaries(replacement, [this](u32 pc) { OnBoundary(pc); });
			if (!boundaryToken_) return Fail("Native reset fence could not acquire its execution cuts");
			boundaryAddresses_ = std::move(replacement); resetFenceInstalled_ = true; WriteReport();
		}
		if (auditResetDeadline_ && time_now_d() >= auditResetDeadline_)
			return RejectNativeAudit("Native reset audit timed out before resumed input consumption");
		if (timeline_) {
			const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
			if (history.failed) {
				if (!history.effectFailureReason.empty()) {
					NoteDivergenceContext();
					return Fail("Native PDP replay failed: " + history.effectFailureReason);
				}
				if (!history.controllerFailureReason.empty()) return Fail("Native controller history failed: " + history.controllerFailureReason);
				if (!history.timelineFailureReason.empty()) return Fail("Native rollback timeline failed: " + history.timelineFailureReason);
				return Fail("Native PDP or controller history diverged before the next input cut");
			}
		}
		if (terminalReplayActive_) {
			if (time_now_d() >= terminalDeadline_) return Fail("Terminal reset replay exceeded its observation deadline");
			if (Core_IsExecutionBoundary() && currentMIPS->pc == READINESS_PC) return ReplayTerminalPoll();
			return true;
		}
		if (!installed_) {
			if (g_paramSFO.GetDiscID() != "ULUS10466" || Memory::g_MemorySize != 32 * 1024 * 1024 ||
				!Memory::IsValidRange(Tekken6Rollback::INPUT_MANAGER_POINTER, 4)) {
				return true;
			}
			const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
			if (!Memory::IsValidRange(manager, 112) || Memory::ReadUnchecked_U32(manager + 8) != 1 ||
				Memory::ReadUnchecked_U32(manager + 16) != 1) {
				return true;
			}
			if (g_breakpoints.IsAddressBreakPoint(Tekken6Rollback::READINESS_PC)) {
				return Fail("The probe does not replace an existing readiness breakpoint");
			}
			for (size_t i = 0; i < Tekken6Rollback::READINESS_SIGNATURE.size(); ++i) {
				if (Memory::Read_Instruction(Tekken6Rollback::READINESS_PC - 16 + (u32)i * 4, true).encoding !=
					Tekken6Rollback::READINESS_SIGNATURE[i]) {
					return Fail("Unsupported native readiness instructions");
				}
			}
			if (boundary_) {
				std::vector<u32> addresses{Tekken6Rollback::READINESS_PC};
				if (continuous_ || auditOnly_) {
					for (u32 i = 0; i < FIGHTER_CLOCK_SIGNATURE.size(); ++i)
						if (Reader{}.Instruction(FIGHTER_CLOCK_PC + i * 4) != FIGHTER_CLOCK_SIGNATURE[i])
							return Fail("Unsupported fighter clock audit instructions");
					if (auditOnly_) addresses.push_back(FIGHTER_CLOCK_PC);
					if (continuous_) {
						for (u32 i = 0; i < RECOVERY_SEND_SIGNATURE.size(); ++i)
							if (Reader{}.Instruction(RECOVERY_SEND_PC - 20 + i * 4) != RECOVERY_SEND_SIGNATURE[i])
								return Fail("Unsupported native recovery sender");
						addresses.push_back(RECOVERY_SEND_PC);
						for (u32 i = 0; i < SIMULATION_SIGNATURE.size(); ++i)
							if (Reader{}.Instruction(SIMULATION_PC + i * 4) != SIMULATION_SIGNATURE[i])
								return Fail("Unsupported native simulation wait path");
						for (size_t i = 0; i < SIMULATION_CALLERS.size(); ++i) {
							const u32 caller = SIMULATION_CALLERS[i];
							if (Reader{}.Instruction(caller - 8) != 0x0E237468 ||
								Reader{}.Instruction(caller) != SIMULATION_RETURNS[i] ||
								Reader{}.Instruction(caller + 4) != SIMULATION_DELAY[i])
								return Fail("Unsupported native simulation return path");
						}
						addresses.push_back(SIMULATION_PC);
						for (u32 i = 0; i < SCENE_READY_SIGNATURE.size(); ++i)
							if (Reader{}.Instruction(SCENE_READY_PC - 16 + i * 4) != SCENE_READY_SIGNATURE[i])
								return Fail("Unsupported online scene readiness path");
						addresses.push_back(SCENE_READY_PC);
						for (u32 i = 0; i < SYNC_SCENE_READY_SIGNATURE.size(); ++i)
							if (Reader{}.Instruction(SYNC_SCENE_READY_PC - 16 + i * 4) != SYNC_SCENE_READY_SIGNATURE[i])
								return Fail("Unsupported online scene synchronization monitor");
						addresses.push_back(SYNC_SCENE_READY_PC);
					}
				}
				if (auditReset_) {
					for (u32 i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i)
						if (Reader{}.Instruction(INPUT_RESET_PC + i * 4) != INPUT_RESET_SIGNATURE[i])
							return RejectNativeAudit("Unsupported native input reset instructions");
					addresses.push_back(INPUT_RESET_PC);
				}
				if (shadow_) {
					if (!Tekken6Rollback::ValidateShadowInstructions(Reader{})) return Fail("Unsupported native shadow input instructions");
					addresses.insert(addresses.end(), {Tekken6Rollback::SHADOW_COPY_PC, Tekken6Rollback::SHADOW_CONSUME_PC, Tekken6Rollback::SHADOW_FINISH_PC});
				}
				if (continuous_) {
					if (!automatic_ && !IsOwnedResearchServer()) return Fail("Continuous research requires its owned localhost server");
					for (u32 i = 0; i < ROUTE_SIGNATURE.size(); ++i)
						if (Reader{}.Instruction(ROUTE_PC + i * 4) != ROUTE_SIGNATURE[i]) return Fail("Native route signature is unsupported");
					addresses.push_back(ROUTE_PC);
				}
				boundaryAddresses_ = addresses;
				boundaryToken_ = Core_SetExecutionBoundaries(addresses, [this](u32 pc) { OnBoundary(pc); });
				if (!boundaryToken_) return Fail("Could not acquire the internal execution cut");
			} else {
				g_breakpoints.AddBreakPoint(Tekken6Rollback::READINESS_PC);
			}
			installed_ = true;
			return true;
		}
		if ((boundary_ ? !Core_IsExecutionBoundary() : coreState != CORE_STEPPING_CPU) || currentMIPS->pc != Tekken6Rollback::READINESS_PC) {
			return true;
		}
		Tekken6Rollback::ReadinessCut cut;
		const Tekken6Rollback::ReadinessRegisters regs{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]};
		if (!ReadCut(&cut)) {
			if (auditOnly_) {
				Tekken6Rollback::ReadinessCut skewed;
				if (ReadSkewedCut(regs, &skewed) && Tekken6Rollback::HasTransientSequenceSkew(skewed)) return true;
				return RejectNativeAudit("Native baseline left its verified readiness cut");
			}
			// A live peer can briefly reach the readiness branch before the
			// remote PDP queue has inserted the same sequence.  Keep the native
			// loop waiting for that bounded skew to catch up; treating it as a
			// malformed cut tears down both peers and loses the session.
			Tekken6Rollback::ReadinessCut skewed;
			if (continuous_ && (!automatic_ || timeline_ || relayOriginHeld_) && !Replaying() &&
				ReadSkewedCut(regs, &skewed) && Tekken6Rollback::HasTransientSequenceSkew(skewed)) {
				HoldNativeUpdate(skewed);
				++transientSequenceWaits_;
				if ((transientSequenceWaits_ % 60) == 1) WriteReport();
				return true;
			}
			// Before rollback owns the round, the game passes this cut while its
			// input manager is still offline (mode 0, counters near 0) on the way
			// into an online fight. That is the game's own state, not a broken cut:
			// keep waiting instead of giving the round to native lockstep.
			if (automatic_ && !timeline_ && !relayOriginHeld_ && Memory::IsValidRange(regs.manager, 112) &&
				Memory::ReadUnchecked_U32(regs.manager + 16) == 0) {
				++offlineCutsBeforeStart_;
				return true;
			}
			rejectedReadyValue_ = regs.ready;
			if (Memory::IsValidRange(regs.manager, 112)) {
				rejectedNativeReady_ = Memory::ReadUnchecked_U32(regs.manager + 12);
				for (u32 i = 0; i < 28; ++i) rejectedManager_[i] = Memory::ReadUnchecked_U32(regs.manager + i * 4);
				for (u32 slot = 0; slot < 2; ++slot) {
					const u32 flag = rejectedManager_[15 + slot * 4] + rejectedManager_[24 + slot] % 300;
					if (Memory::IsValidRange(flag, 1)) rejectedFlags_[slot] = Memory::ReadUnchecked_U8(flag);
				}
			}
			return Fail("Stopped outside the verified native online readiness cut");
		}
		if (auditOnly_) return ObserveNativeInputs(cut);
		if (continuous_) {
			if (timeline_ && !Replaying()) ObserveFighterWait(cut);
			else waitAuditValid_ = false;
			return ContinuousNativeInputs(cut);
		}
		if (live_) return LiveShadowInputs(cut);
		if (!cut.nativeReady) { Resume(); return true; }
		if (correction_)
			return CorrectNativeInputs(cut);
		if (!timeline_) {
			if (!warmed_) { warmupFirst_ = cut.slots[0].sequence; warmed_ = true; }
			if (cut.slots[0].sequence - warmupFirst_ < 120 || __CtrlPeekButtons() != 0) {
				Resume();
				return true;
			}
			if (!SaveState::BeginPdpRollbackTimeline(&timeline_, 4, 128 * 1024 * 1024, &error_)) {
				Resume(); return true;  // A busy controller is a retry, not a restore.
			}
			if (!SaveState::CapturePdpRollbackTimeline(timeline_, 1, &error_)) {
				return Fail(error_);
			}
			first_ = cut.slots[0].sequence;
			localSlot_ = cut.localSlot;
			phase_ = "recording";
			error_.clear();
			WriteReport();
		} else {
			const u32 updates = cut.slots[0].sequence - first_;
			if (updates > 2) {
				return Fail("Native update sequence skipped the expected two-input head");
			}
			if (updates == 2) {
				if (phase_ == "recording") {
					expected_ = Fingerprint();
					effects_ = SaveState::GetPdpRollbackTimelineStats(timeline_).effectPosition;
					if (!effects_) {
						return Fail("No native PDP operations were recorded in the update interval");
					}
					if (!SaveState::RestorePdpRollbackTimeline(timeline_, 1, &error_)) {
						return Fail(error_);
					}
					phase_ = "replaying";
					WriteReport();
				} else {
					const auto actual = Fingerprint();
					ramMatched_ = actual.ram == expected_.ram;
					actualButtons_ = actual.buttons;
					for (size_t offset = 0; offset < actual.ram.size(); offset += 4) {
						const u32 before = Tekken6Rollback::ReadWord(expected_.ram.data() + offset);
						const u32 after = Tekken6Rollback::ReadWord(actual.ram.data() + offset);
						if (before != after) {
							++differentWords_;
							if (differences_.size() < 64) differences_.push_back({0x08800000 + (u32)offset, before, after});
						}
					}
					registersMatched_ = actual.registers == expected_.registers;
					ticksMatched_ = actual.ticks == expected_.ticks && actual.us == expected_.us;
					if (!ramMatched_ || !registersMatched_ || !ticksMatched_) {
						return Fail("Native replay did not match the recorded machine head");
					}
					if (!HistoryCaughtUp() ||
						!SaveState::FinishPdpRollbackTimelineReplay(timeline_, &error_)) {
						return Fail("Native replay did not reach the complete PDP effect head: " + error_);
					}
					if (!SaveState::EndPdpRollbackTimeline(timeline_, &error_)) {
						return Fail(error_);
					}
					released_ = SaveState::GetPdpRollbackTimelineStats(timeline_).count == 0;
					timeline_.reset();
					RemoveBreakpoint();
					done_ = passed_ = true;
					phase_ = "passed";
					WriteReport();
				}
			}
		}
		Resume();
		return true;
	}
	bool AuthorizesNativePdpSender(uint64_t token, int receiver) const {
		return automatic_ && continuous_ && shadow_ && oneFrameRequested_ && !done_ && !failureRequiresStop_ &&
			token && token == inboxToken_ && receiver == continuousSocket_ && relayStartup_ && relayStartup_->Valid();
	}
	bool OwnsStop() const {
		return !boundary_ && installed_ && currentMIPS && currentMIPS->pc == Tekken6Rollback::READINESS_PC;
	}
	bool CanRearmAfterAbort() const {
		if (roundResetReturned_ && !Core_IsExecutionBoundary()) return true;
		if (automatic_ && done_ && automaticWentOffline_ && released_ && !failureRequiresStop_) return true;
		// A declined or expired startup leaves play delay-based but stays online,
		// so nothing above ever replaced it: rollback came back only after an
		// app restart (users saw it work just after installing a build). Retry
		// with back-off; a new start still needs fresh offers from both peers.
		if (automatic_ && done_ && released_ && !failureRequiresStop_ && phase_ == "native-fallback" &&
			fallbackAt_ > 0 && !Core_IsExecutionBoundary()) {
			const int streak = std::max(1, automaticFallbackStreak);
			const double pause = std::min(60.0, 3.0 * (double)(1 << std::min(streak - 1, 5)));
			if (time_now_d() - fallbackAt_ >= pause) return true;
		}
		if (!continuous_ || !done_ || !nativeAbortExitedOnline_ || failureRequiresStop_ ||
			!released_ || timeline_ || ggpo_ || inboxToken_ || shadowArena_ || installed_ ||
			shadowTransaction_.active || Core_IsExecutionBoundary() ||
			!Memory::IsValidRange(Tekken6Rollback::INPUT_MANAGER_POINTER, 4)) {
			return false;
		}
		const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112) || Memory::ReadUnchecked_U32(manager + 8) != 1 ||
			Memory::ReadUnchecked_U32(manager + 16) != 1) {
			return false;
		}
		const auto control = __NetAdhocControlCheckpointStatus();
		return control.valid && control.initialized && control.worker && control.connected &&
			control.serverConnected && control.controlSocketPresent && !control.matching &&
			!control.busy && !control.needsLogin && control.mode == ADHOCCTL_MODE_NORMAL &&
			control.pendingRequests == 0 && control.pendingEvents == 0 && control.callbacks == 0;
	}
	bool AuthorizesRoundWire(u64 token, const std::array<u8, 16> &session, u32 epoch) const {
		return automatic_ && RoundResumeEnabled() && roundRetired_ && roundReturnHook_ &&
			resetFenceValid_ && currentMIPS->pc == INPUT_MODE_RESET_PC &&
			roundNextAgreement_ && roundNextAgreement_->Ready() && !roundModeAuthorized_ &&
			!timeline_ && !ggpo_ && !shadowArena_ && token == inboxToken_ &&
			session == roundNextPlan_.session && epoch == roundNextPlan_.roundEpoch;
	}
	bool Finish() {
		if (report_.empty()) {
			return true;
		}
		if (!done_) {
			Fail("Run ended before the native online replay proof completed");
		}
		return passed_;
	}
private:
	struct Reader {
		bool CanRead(u32 address, u32 size) const { return Memory::IsValidRange(address, size); }
		u32 Word(u32 address) const { return Memory::ReadUnchecked_U32(address); }
		u8 Byte(u32 address) const { return Memory::ReadUnchecked_U8(address); }
		u32 Instruction(u32 address) const { return Memory::Read_Instruction(address, true).encoding; }
		bool WriteBytes(u32 address, const u8 *source, u32 size) {
			if (!Memory::IsValidRange(address, size)) return false;
			Memory::MemcpyUnchecked(address, source, size);
			return true;
		}
	};
	void OnBoundary(u32 pc) {
		struct OwnedCut {
			bool previous = experimentalCut;
			OwnedCut() { experimentalCut = true; }
			~OwnedCut() { experimentalCut = previous; }
		} ownedCut;
		++boundaryCalls_;
		if (pc == READINESS_PC) { RecordStartupScene(1); RecordRoundTransition(); }
		else if (pc == SHADOW_FINISH_PC) { RecordStartupScene(2); RecordWarmupConsumption(); }
		else if (pc == SIMULATION_PC) RecordStartupScene(3);
		else if (pc == SCENE_READY_PC) RecordStartupScene(4);
		if (pc == RoundResetReturnPC() && roundReturnHook_) { FinishRoundReset(); return; }
		if (pc == INPUT_RESET_PC) {
			if (auditReset_) ObserveInputReset();
			else if (continuous_ && resetFenceInstalled_) FenceDirectInputReset();
			return;
		}
		if (pc == INPUT_MODE_RESET_PC) {
			if (continuous_ && resetFenceInstalled_) FenceInputReset();
			return;
		}
		if (pc == FIGHTER_CLOCK_PC) { ObserveFighterClockWriter(); return; }
		if (pc == SIMULATION_PC) { GateSimulationUpdate(); return; }
		if (pc == SCENE_READY_PC || pc == SYNC_SCENE_READY_PC) { ReadyConsumedScene(); return; }
		if (pc == RECOVERY_SEND_PC) { SelectRecoverySend(); return; }
		if (continuous_ && pc == ROUTE_PC) {
			if (inboxToken_ && timeline_ && ggpo_ && !Replaying()) {
				++continuousRouteDrains_;
				// Receive only queues confirmed inputs. Restoration remains deferred
				// to PrepareFrame at the verified simulation input boundary.
				if (DrainContinuousInbox() == ContinuousDrainResult::Stop) Core_Stop();
			} else {
				ObserveContinuousRoute();
			}
			return;
		}
		if (pc == Tekken6Rollback::READINESS_PC) {
			if (!BeforeRun() && failureRequiresStop_) Core_Stop();
			return;
		}
		if (!shadowTransaction_.active) return;
		Reader memory;
		u32 selected = 0;
		bool ok = false;
		if (pc == Tekken6Rollback::SHADOW_COPY_PC) {
			ok = Tekken6Rollback::RouteShadowCopy(&shadowTransaction_, currentMIPS->r[MIPS_REG_A1], currentMIPS->r[MIPS_REG_A3], memory, &selected);
			if (ok) {
				currentMIPS->r[MIPS_REG_A1] = selected; ++shadowCopies_;
				// The game added this player's new record just before this call
				// (088ab7cc). The rest of the frame, 4-10 ms, does not change it.
				SendEarlyInputs(false);
			}
		} else if (pc == Tekken6Rollback::SHADOW_CONSUME_PC) {
			ok = Tekken6Rollback::RouteShadowConsume(&shadowTransaction_, currentMIPS->r[MIPS_REG_A0], memory, &selected);
			if (ok) currentMIPS->r[MIPS_REG_A0] = selected;
		} else if (pc == Tekken6Rollback::SHADOW_FINISH_PC) {
			if (live_ && (phase_ == "live-predicting" || (continuous_ && !SaveState::IsPdpRollbackTimelineReplaying(timeline_)))) {
				const u32 remote = 2 - shadowTransaction_.localSlot;
				const u32 producer = Memory::ReadUnchecked_U32(shadowTransaction_.manager + 88 + 4 * remote);
				const u32 flagBase = Memory::ReadUnchecked_U32(shadowTransaction_.manager + 60 + 16 * remote);
				const u32 distance = producer - shadowTransaction_.sequence;
				if (!distance || distance > 300 || !(Memory::ReadUnchecked_U8(flagBase + shadowTransaction_.sequence % 300) & 1))
					++consumedWhileRemoteAbsent_;
			}
			for (u32 slot = 0; slot < 2; ++slot) {
				if (originalPresent_[slot] && memcmp(originalInputs_[slot].data(), Memory::GetPointerUnchecked(originalRecordAddresses_[slot]), 76) != 0)
					shadowBytesPreserved_ = false;
			}
			ok = shadowBytesPreserved_ && Tekken6Rollback::FinishShadowInputs(&shadowTransaction_, currentMIPS->r[MIPS_REG_S0], memory);
			if (ok) ++shadowUpdates_;
			if (ok) RecordSceneOrder(2);
		}
		if (!ok) {
			Fail("Native shadow input transaction rejected at " + StringFromFormat("%08x", pc));
			Core_Stop();
		}
	}
	bool ApplyPair(const Tekken6Rollback::ReadinessCut &cut, const GGPORollback::Inputs &inputs) {
		// Test 81 (PC): replayed frames still issued ~6900 draw calls each.
		// Only the last replayed update can reach the screen (the next live
		// flip); earlier ones drop their draws at the backend flush.
		{
			const bool replaying = continuous_ && timeline_ && SaveState::IsPdpRollbackTimelineReplaying(timeline_);
			const u32 sequence = cut.slots[0].sequence;
			__DisplaySetRollbackReplayDrawDiscard(replaying && sequence >= continuousReplayWindow_.first &&
				continuousReplayWindow_.head > sequence && continuousReplayWindow_.head - sequence >= 2);
		}
		if (!shadow_) {
			for (size_t slot = 0; slot < 2; ++slot) Memory::MemcpyUnchecked(cut.slots[slot].record, inputs[slot].data(), 76);
			return true;
		}
		if (shadowTransaction_.active)
			return shadowTransaction_.manager == cut.manager && shadowTransaction_.sequence == cut.slots[0].sequence;
		for (u32 slot = 0; slot < 2; ++slot) {
			originalRecordAddresses_[slot] = cut.slots[slot].record;
			originalPresent_[slot] = cut.slots[slot].present;
			if (originalPresent_[slot]) memcpy(originalInputs_[slot].data(), Memory::GetPointerUnchecked(cut.slots[slot].record), 76);
		}
		if (continuous_ && simulationTicket_) return false;
		Reader memory;
		const int delayFrames = continuous_ && ggpo_ ? ggpo_->GetStats().localDelayFrames : 0;
		const Tekken6Rollback::NativeDelayWindow delay{first_, (u32)std::max(1, delayFrames), nativeSampleLead_};
		const bool staged = Tekken6Rollback::StageShadowInputs("ULUS10466", Memory::g_MemorySize,
			{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]}, memory, shadowArena_, inputs, &shadowTransaction_,
			continuous_ && SaveState::IsPdpRollbackTimelineReplaying(timeline_) ? &continuousReplayWindow_ : nullptr,
			delayFrames >= 1 && delayFrames <= GGPORollback::MAX_RELAY_DELAY_FRAMES ? &delay : nullptr, automatic_ ? &localLedger_ : nullptr);
		if (staged && shadowTransaction_.localKept) ++localRecordsKept_;
		if (staged && continuous_) simulationTicket_ = true;
		return staged;
	}
	struct State {
		std::vector<u8> ram;
		bool ramMatched = false;
		u32 differentWords = 0;
		std::vector<std::array<u32, 3>> differences;
		std::vector<u32> registers;
		KernelRollbackThreadRuntime runtime;
		bool runtimeValid = false;
		u64 ticks = 0, us = 0;
		u32 buttons = 0;
	};
	static State Fingerprint(const State *expected = nullptr, std::vector<u8> *reuse = nullptr) {
		// The SAS worker writes PSP RAM even while the CPU is stopped. Snapshot
		// capture already drains it; reference comparisons must use the same cut.
		__SasWaitForMix();
		State state;
		// Allocate before temporarily removing JIT/replacement instructions. The
		// reference pass compares the same complete range in place, avoiding a
		// second 24 MiB copy and allocation on every correction.
		constexpr size_t RAM_BYTES = 24 * 1024 * 1024;
		if (expected) state.differences.reserve(64);
		else {
			if (reuse) state.ram.swap(*reuse);
			state.ram.resize(RAM_BYTES);
		}
		const auto replacements = SaveAndClearReplacements();
		const auto emuhacks = MIPSComp::jit ? MIPSComp::jit->SaveAndClearEmuHackOps() : std::vector<u32>{};
		const auto *ram = Memory::GetPointerUnchecked(0x08800000);
		if (!expected) {
			memcpy(state.ram.data(), ram, RAM_BYTES);
		} else if (expected->ram.size() == RAM_BYTES) {
			state.ramMatched = memcmp(ram, expected->ram.data(), RAM_BYTES) == 0;
			if (!state.ramMatched) {
				for (size_t offset = 0; offset < RAM_BYTES; offset += 4) {
					const u32 before = Tekken6Rollback::ReadWord(expected->ram.data() + offset);
					const u32 after = Tekken6Rollback::ReadWord(ram + offset);
					if (before != after) {
						++state.differentWords;
						if (state.differences.size() < 64) state.differences.push_back({0x08800000 + (u32)offset, before, after});
					}
				}
			}
		}
		if (MIPSComp::jit) {
			MIPSComp::jit->RestoreSavedEmuHackOps(emuhacks);
		}
		RestoreSavedReplacements(replacements);
		auto append = [&](const auto &r) { state.registers.insert(state.registers.end(), std::begin(r), std::end(r)); };
		append(currentMIPS->r); append(currentMIPS->fi); append(currentMIPS->vi); append(currentMIPS->vfpuCtrl);
		for (u32 value : {currentMIPS->pc, currentMIPS->lo, currentMIPS->hi, currentMIPS->fcr31, currentMIPS->fpcond}) {
			state.registers.push_back(value);
		}
		state.ticks = CoreTiming::GetTicks(currentMIPS); state.us = CoreTiming::GetGlobalTimeUs();
		state.runtimeValid = __KernelCaptureRollbackThreadRuntime(&state.runtime);
		state.buttons = __CtrlPeekButtons();
		return state;
	}
	State MeasuredFingerprint(const State *expected = nullptr, std::vector<u8> *reuse = nullptr) {
		MeasureHostWork measurement{fingerprintTiming_};
		return Fingerprint(expected, reuse);
	}
	// Record only replay endpoints, never every poll. Comparing host duration,
	// retained PSP time and withheld presents separates copies from long waits.
	void RecordReplayCost(u32 event) {
		if (!continuous_ || !timeline_ || !currentMIPS) return;
		const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		const auto index = replayCostCount_++ % replayCost_.size();
		replayMathPolicy_[index] = {event, continuousReplayWindow_.head,
			MIPSComp::jit ? MIPSComp::jit->GetRollbackCompilerPolicy() : 0xFFFFFFFF,
			currentMIPS->fcr31, currentMIPS->vfpuCtrl[0], currentMIPS->vfpuCtrl[1], currentMIPS->vfpuCtrl[2],
			currentMIPS->HasDefaultPrefix() ? 1U : 0U};
		replayCost_[index] = {event,
			(u64)(time_now_d() * 1000000.0), CoreTiming::GetTicks(currentMIPS), CoreTiming::GetGlobalTimeUs(),
			(u32)continuousHeadFrame_, continuousReplayWindow_.first, continuousReplayWindow_.head,
			history.effectPosition, history.controllerPosition, history.controllerEnd, __DisplayRollbackSuppressedPresents()};
	}
	static_assert(GGPORollback::MAX_RELAY_DELAY_FRAMES == (int)Tekken6Rollback::MAX_HIGH_PING_DELAY);
	u32 RemoteLag() const {
		return ggpo_ ? Tekken6Rollback::NativeRemoteLag((u32)std::max(0, ggpoDelay_), nativeSampleLead_) : Tekken6Rollback::BASE_REMOTE_LAG;
	}
	bool ReadCut(Tekken6Rollback::ReadinessCut *cut) {
		if (continuous_ && timeline_ && SaveState::IsPdpRollbackTimelineReplaying(timeline_))
			return Tekken6Rollback::InspectReplayReadiness("ULUS10466", Memory::g_MemorySize,
				{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]}, Reader{}, continuousReplayWindow_, cut);
		return Tekken6Rollback::InspectReadinessWithRemoteLag("ULUS10466", Memory::g_MemorySize,
			{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]}, Reader{}, live_ ? RemoteLag() : 0, cut);
	}
	bool ReadSkewedCut(const Tekken6Rollback::ReadinessRegisters &regs, Tekken6Rollback::ReadinessCut *cut) {
		return Tekken6Rollback::InspectReadinessWithRemoteLagAndSequenceSkew("ULUS10466", Memory::g_MemorySize,
			regs, Reader{}, RemoteLag(), cut);
	}
	bool StartGgpo() {
		GGPORollback::Callbacks callbacks;
		callbacks.save = [this](int frame, std::vector<u8> &token) {
			MeasureHostWork measurement{captureTiming_};
			if (continuous_ && simulationTicket_) return false;
			Tekken6Rollback::ReadinessCut cut;
			if (!ReadCut(&cut) || cut.slots[0].sequence - first_ != (u32)frame)
				return false;
			const uint64_t id = ++nextCapture_;
			if (!SaveState::CapturePdpRollbackTimeline(timeline_, id, &error_))
				return false;
			const double captured = time_now_d();
			perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::CAPTURE, (u64)(captured * 1000000.0), (u32)frame,
				Replaying() ? 1 : 0, 0, (captured - measurement.started) * 1000000.0);
			if (!Replaying()) g_frameTiming.NoteFrameEvent(FrameTiming::FRAME_CAPTURE);
			if (continuous_ && SaveState::IsPdpRollbackTimelineReplaying(timeline_) &&
				!continuousAdmissionRebase_.Captured(cut.slots[0].sequence)) return false;
			if (continuous_ && g_Config.bTekken6RollbackTerminalProbe) terminalPolls_.Reset(id, cut.slots[0].sequence);
			token.resize(sizeof(id));
			memcpy(token.data(), &id, sizeof(id));
			return true;
		};
		callbacks.load = [this](const std::vector<u8> &token) {
			MeasureHostWork measurement{restoreTiming_};
			uint64_t id;
			if (token.size() != sizeof(id))
				return false;
			memcpy(&id, token.data(), sizeof(id));
			if (continuous_ && !SaveState::IsPdpRollbackTimelineReplaying(timeline_)) {
				correctionStartedWall_ = time_now_d();
				RollbackReplayProfiler::SetCorrectionActive(true);
				continuousHeadFrame_ = ggpo_->GetStats().frame;
				const auto headHistory = SaveState::GetPdpRollbackTimelineStats(timeline_);
				effects_ = headHistory.effectPosition;
				correctionHeadBoundary_ = {CoreTiming::GetTicks(currentMIPS), headHistory.controllerPosition,
					headHistory.controllerEnd, headHistory.effectPosition};
				continuousRootCapture_ = id;
				for (u32 slot = 0; slot < 2; ++slot)
					correctionHeadClocks_[slot] = Memory::ReadUnchecked_U32(0x08C07860 + 0x930 * slot + 0x440);
				correctionWaitMarkAtStart_ = predictionWaitPolls_ + hostSleeps_;
				replayedFramesAtStart_ = ggpo_ ? ggpo_->GetStats().replayedFrames : 0;
				replayGpuAtStart_ = ReplayGpuCounters();
				perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::CORRECTION_START, (u64)(correctionStartedWall_ * 1000000.0),
					(u32)continuousHeadFrame_, (u32)id, 0, 0);
			}
			const bool restarting = SaveState::IsPdpRollbackTimelineReplaying(timeline_);
			const bool loaded = restarting ? SaveState::RestartPdpRollbackTimelineReplay(timeline_, id, &error_) :
				SaveState::RestorePdpRollbackTimeline(timeline_, id, &error_, automatic_ && oneFrameRequested_ && delayConfigReady_);
			if (loaded) {
				const double restored = time_now_d();
				perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::RESTORE, (u64)(restored * 1000000.0),
					(u32)continuousHeadFrame_, restarting ? 1 : 0, 0, (restored - measurement.started) * 1000000.0);
				if (!restarting) replayGuestStartUs_ = CoreTiming::GetGlobalTimeUs();
			}
			if (loaded && continuous_) {
				const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
				continuousRestoreMarks_ = {history.effectPosition, history.controllerPosition};
				continuousRestoreTicks_ = CoreTiming::GetTicks(currentMIPS); replayAdmissionTraceCount_ = 0;
				simulationTicket_ = false;
				Tekken6Rollback::ReadinessCut root;
				if (!Tekken6Rollback::InspectReadinessWithRemoteLag("ULUS10466", Memory::g_MemorySize,
					{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]}, Reader{}, RemoteLag(), &root)) return false;
				// A replay root may lie up to replay spacing - 1 frames before the first missing input.
				continuousReplayWindow_ = {root.slots[0].sequence, first_ + (u32)continuousHeadFrame_, localSlot_, (u32)continuousReplayCheckpointInterval_, RemoteLag()};
				if (!restarting && !continuousAdmissionRebase_.Begin(root.slots[0].sequence,
					first_ + (u32)continuousHeadFrame_, (u32)continuousReplayCheckpointInterval_, verifyContinuousCorrections_)) return false;
				RecordReplayCost(1);
			}
			return loaded;
		};
		callbacks.release = [this](const std::vector<u8> &token) {
			MeasureHostWork measurement{releaseTiming_};
			if (shuttingDown_) return;
			uint64_t id;
			if (token.size() != sizeof(id))
				throw std::runtime_error("Invalid native GGPO capture token");
			memcpy(&id, token.data(), sizeof(id));
			std::string detail;
			if (!SaveState::ReleasePdpRollbackTimeline(timeline_, id, &detail)) {
				if (checkpointReleaseError_.empty()) checkpointReleaseError_ = detail;
				throw std::runtime_error("Native GGPO checkpoint release failed: " + detail);
			}
		};
		// Intentionally no advance callback: deferred tickets drive the outer CPU loop.
		callbacks.confirmed = [this] {
			return SaveState::RetireUnreferencedPdpRollbackTimeline(timeline_, &error_);
		};
		GGPORollback::Config config{"ULUS10466", first_, (int)localSlot_, CORRECTION_UPDATES, 0};
		if (oneFrameRequested_) {
			if (!continuous_ || !delayConfigReady_ || delayConfig_.firstSequence != first_ || delayConfig_.localSlot != (int)localSlot_)
				return false;
			config = delayConfig_;
		}
		// Keep the terminal probe on its per-frame checkpoint identity. Gameplay
		// and input selection still run on every frame in the automatic session.
		config.checkpointInterval = automatic_ && !g_Config.bTekken6RollbackTerminalProbe ? 2 : 1;
		// v1.0.5: the PC uses this too. Its every-second-frame captures (~6 ms
		// each) made Ultra Low-Latency presents alternate ~11/22 ms in a fight
		// (2026-11-12 trace: 47.5% of fight frames captured; phone 4.4%).
		// Bound mobile recovery work rather than accumulating eight speculative
		// updates and replaying a long tail twice. A closer root reduces the
		// confirmed prefix repeated by each correction. Keep the same three
		// complete buffers and 128MiB budget. Input delay remains exactly 1F;
		// a long network hitch may reach the smaller prediction barrier sooner.
		if (UseDemandCheckpoints()) {
			// Test 80 (Samsung on ~100 ms mobile data): 1F delay + 4 predicted
			// frames left ~12 ms of slack for a one-way input path of ~70 ms
			// (link + two-frame batching + relay tick), so ordinary jitter hit
			// the barrier: 3-25 prediction waits per round, 0.5-7.6 s in total.
			// Replayed frames now cost ~14 ms (+~15 ms restore), so a late
			// input is cheaper as a correction than as a freeze. Six frames
			// matched the old desktop window; four stride-two roots covered it.
			// v1.0.3: eight frames, like the desktop. Samsung 2026-11-09: 13% of
			// 187 input waits were under two frames past the six-frame barrier
			// and now become a correction instead of a freeze; the rest are
			// ~33 ms shorter. Five stride-two roots cover eight frames.
			// v1.0.6 fix (2026-11-14): this was std::min(predictionFrames, 8), which
			// kept the default 6 - every report since v1.0.3 shows a 6-frame window.
			// At 200+ ms RTT the game then waited instead of correcting. 0 (confirmed
			// inputs only) stays 0.
			if (config.predictionFrames > 0) config.predictionFrames = 8;
			// Test 67 chose every fourth frame while replayed frames cost ~24ms.
			// Since render targets survive restores (Test 68) they cost ~12ms, and
			// Test 71 (Vivo) replayed four frames in nearly every correction
			// (80-118ms) while demand captures ran only ~0.4/s. Every second frame
			// shortens each replay by about two frames.
			const bool verySlowLocal = localPerfValid_ && localPerfTier_ >= 2;
			config.checkpointInterval = verySlowLocal ? 4 : 2;
			config.checkpointCapacity = 5;
			config.demandCheckpoints = true;
			config.pruneConfirmedReplayCheckpoints = !verifyContinuousCorrections_;
			// v1.0.5: deep spike corrections spent ~21 ms of ~69 ms capturing
			// replay roots every second frame. Stride 4 halves those captures;
			// GGPO Sync::SetReplayCheckpointInterval only accepts 2 or 4 (and >= checkpointInterval),
			// so VERY_SLOW devices (checkpointInterval=4) must also use 4 rather than 6.
			// 2026-12-16: a FAST device now captures in ~1 ms (PC: RAM copy ~0.8 ms + strip
			// ~0.25 ms), so stride 4 only made each correction replay up to three frames
			// it did not need (PC↔PC at 17 ms: ~3.7 frames replayed per correction, up to
			// 10). FAST devices use stride 2; SLOW/VERY_SLOW keep 4. Roots are local
			// captures only: game state, inputs and the peer are unaffected.
			const bool fastLocal = localPerfValid_ && localPerfTier_ == 0;
			if ((g_Config.iRollbackReplayCheckpointStride != 2 && !fastLocal) || verySlowLocal) config.replayCheckpointInterval = 4;
		}
		continuousPruneConfirmedCheckpoints_ = config.pruneConfirmedReplayCheckpoints;
		continuousCheckpointInterval_ = config.checkpointInterval;
		continuousReplayCheckpointInterval_ = config.replayCheckpointInterval ? config.replayCheckpointInterval : config.checkpointInterval;
		continuousPredictionLimit_ = config.predictionFrames;
		// v1.0.7 2.0 (profile v14, so both peers agree): at 1F each update applies the
		// newest record at its cut (sampled last frame), with no extra GGPO delay.
		if (automatic_ && continuous_ && oneFrameRequested_ && config.localDelayFrames >= 1)
			config.nativeSampleLead = (int)Tekken6Rollback::NATIVE_SAMPLE_LEAD;
		nativeSampleLead_ = (u32)config.nativeSampleLead;
		ggpoDelay_ = config.localDelayFrames;
		ggpo_ = std::make_unique<GGPORollback::Session>(config, std::move(callbacks));
		ggpoStats_ = ggpo_->GetStats();
		return !ggpo_->GetStats().faulted && (!continuous_ || ggpo_->SeedNativeDelay());
	}
	bool UsePredictionIngressGrace() const {
		// Native retries can span a correction before returning to this cut.
		// Keep future-input grace disabled until its net pacing benefit is proven.
		return false;
	}
	static bool DemandCheckpointsEnabled() {
#if defined(__ANDROID__)
		return true;  // Android has always used demand checkpoints.
#else
		return g_Config.bRollbackDemandCheckpoints;
#endif
	}
	bool UseDemandCheckpoints() const {
		return DemandCheckpointsEnabled() && automatic_ && continuous_ && oneFrameRequested_ && delayConfigReady_ && !g_Config.bTekken6RollbackTerminalProbe;
	}
	// R17: Auto-select Paged (128 MiB cap) on <= 4 GB RAM or 32-bit Android to prevent
	// Android lmkd/zRAM kills and Windows 4 GB HDD pagefile freezes.
	static bool IsLowRamDevice() {
#if defined(__ANDROID__) && PPSSPP_ARCH(ARM)
		return true;
#elif defined(_WIN32)
		MEMORYSTATUSEX st{};
		st.dwLength = sizeof(st);
		if (GlobalMemoryStatusEx(&st)) {
			return st.ullTotalPhys <= (uint64_t)4600ULL * 1024ULL * 1024ULL;
		}
		return false;
#elif defined(__ANDROID__) || defined(__linux__)
		const long pages = sysconf(_SC_PHYS_PAGES);
		const long pageSize = sysconf(_SC_PAGESIZE);
		if (pages > 0 && pageSize > 0) {
			return (uint64_t)pages * (uint64_t)pageSize <= (uint64_t)4600ULL * 1024ULL * 1024ULL;
		}
		return false;
#else
		return false;
#endif
	}
	// The round's checkpoint memory, one step per call; true when done. It used to
	// run after both sides had lined up: ~140-190 ms on a phone, ~30 on a PC, so the
	// phone began a session's first round up to 8 frames late (2026-12-24).
	bool PrepareRollbackMemory() {
		if (memoryPrepared_) return true;
		const double started = time_now_d();
		memoryPrepared_ = !automatic_ || !DemandCheckpointsEnabled() || g_Config.bTekken6RollbackTerminalProbe ||
			IsLowRamDevice() || SaveState::PreparePdpRollbackMemoryStep();
		memorySetupMs_ += (time_now_d() - started) * 1000.0;
		++memorySetupSteps_;
		return memoryPrepared_;
	}
	bool SendDelayReady() {
		if (!delayReadyPublished_ || !delayPeerPort_) return true;
		const double now = time_now_d();
		if (now >= delaySendDeadline_ || now < delayNextSend_) return true;
		if (!delayChannel_.Send(delayReady_)) return false;
		delayNextSend_ = now + 0.05; ++delayReadySends_;
		return true;
	}
	bool RoundResumeEnabled() const {
		return automaticRoundHandover_ || (g_Config.bTekken6RollbackRoundResumeProbe && IsOwnedResearchServer());
	}
	bool RoundRetireEnabled() const {
		return automaticRoundHandover_ || (g_Config.bTekken6RollbackRoundRetireProbe && IsOwnedResearchServer());
	}
	bool RoundDrainEnabled() const {
		return automaticRoundHandover_ || (g_Config.bTekken6RollbackRoundDrainProbe && IsOwnedResearchServer());
	}
	enum class DelayStartResult { Waiting, Ready, Failed };
	// The game was booted with the mods but without all match-changing features.
	static bool MatchFeaturesReduced() {
		const uint32_t active = Tekken6Mods::ActiveFeatures();
		return (active & 0x80000000u) && (active & Tekken6Mods::MATCH_FEATURES) != Tekken6Mods::MATCH_FEATURES;
	}
	bool OneFrameProfile(std::array<u8, 32> *out) const {
		if (!out) return false;
		sha256_context hash; sha256_starts(&hash);
		static constexpr char domain[] = "ULUS10466:held-input-countdown-round-tail:v14";
		sha256_update(&hash, reinterpret_cast<const u8 *>(domain), sizeof(domain));
		auto words = [&](u32 address, const auto &signature) {
			u8 bytes[4]; WriteWord(bytes, address); sha256_update(&hash, bytes, 4);
			for (size_t i = 0; i < signature.size(); ++i) {
				const u32 value = Reader{}.Instruction(address + (u32)i * 4);
				if (value != signature[i]) return false;
				WriteWord(bytes, value); sha256_update(&hash, bytes, 4);
			}
			return true;
		};
		if (!words(READINESS_PC - 16, READINESS_SIGNATURE) || !words(READINESS_GETTER, READINESS_GETTER_SIGNATURE) ||
			!words(SHADOW_COPY_PC, SHADOW_COPY_PC_SIGNATURE) || !words(SHADOW_CONSUME_PC, SHADOW_CONSUME_PC_SIGNATURE) ||
			!words(SHADOW_FINISH_PC, SHADOW_FINISH_PC_SIGNATURE) || !words(SIMULATION_PC, SIMULATION_SIGNATURE) ||
			!words(SCENE_READY_PC - 16, SCENE_READY_SIGNATURE) ||
			!words(SYNC_SCENE_READY_PC - 16, SYNC_SCENE_READY_SIGNATURE) ||
			!words(INPUT_RESET_PC, INPUT_RESET_SIGNATURE) || !words(INPUT_MODE_RESET_PC, INPUT_MODE_RESET_SIGNATURE) ||
			!words(ONLINE_RESET_CALLER, std::array<u32, 1>{0x3C0208C0}) ||
			!words(OFFLINE_RESET_CALLER, std::array<u32, 1>{0x8E629D70})) return false;
		sha256_finish(&hash, out->data()); return true;
	}
	bool PumpRelayStartup() {
		if (!relayStartup_ || !inboxToken_ || Replaying()) return true;
		const u64 nowMs = (u64)(time_now_d() * 1000.0);
		OnlineInbox::ControlPacket control;
		for (int budget = 0; budget < 16 && __NetAdhocPopTekkenRollbackControl(inboxToken_, &control); ++budget) {
			if (control.size == GGPORollback::RelayStartOffer::BYTES) {
				if (relayStartup_->ReceiveOffer(control.bytes.data(), control.size, nowMs)) ++relayOfferReceives_;
			} else if (control.size == PingMessage::BYTES) {
				PingMessage ping;
				if (PingMessage::Decode(control.bytes.data(), control.size, &ping)) {
					NoteStatsPeerActivity();
					if (ping.kind == PingMessage::PING) {
						// Echo at once so the opponent can time the round trip.
						PingMessage pong; pong.kind = PingMessage::PONG; pong.nonce = ping.nonce;
						PingMessage::Packet packet;
						if (pong.Encode(&packet)) __NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size());
					} else if (statsSession_) {
						if (GetRollbackMetrics().RecordProbeReply(statsSession_, statsPeer_, ping.nonce)) NoteRttSample();
					}
				}
			} else if (control.size == DelayCapabilityMessage::BYTES) {
				DelayCapabilityMessage capability;
				if (DelayCapabilityMessage::Decode(control.bytes.data(), control.size, &capability)) {
					NoteStatsPeerActivity();
					const uint64_t key = PeerKey();
					if (key) {
						delayCapabilityPeer = key; delayCapabilityMax = capability.maxDelayFrames;
						delayCapabilityAt = time_now_d(); peerProfile_ = capability.profile;
					}
				}
			} else if (control.size == DevicePerfMessage::BYTES) {
				DevicePerfMessage perfMsg;
				if (DevicePerfMessage::Decode(control.bytes.data(), control.size, &perfMsg)) {
					peerPerfValid_ = true;
					peerPerfTier_ = perfMsg.tier;
					peerPerfCapFps_ = perfMsg.capFpsX100 / 100.0;
					peerPerfP90WorkMs_ = perfMsg.p90WorkMsX10 / 10.0;
					peerPerfAt_ = time_now_d();
					NoteStatsPeerActivity();
				}
			} else if (control.size == UdpEndpointOffer::BYTES) {
				UdpEndpointOffer udpOffer;
				if (g_Config.iRollbackTransport == 0 && UdpEndpointOffer::Decode(control.bytes.data(), control.size, &udpOffer)) {
					UdpP2P::Global().ReceivePeerOffer(udpOffer);
					NoteStatsPeerActivity();
				}
			} else if (control.size == PaceReport::BYTES) {
				NoteDepthReport(control.bytes.data(), control.size);
				PaceReport report;
				if (PaceReport::Decode(control.bytes.data(), control.size, &report)) {
					const double rxNow = time_now_d();
					peerPaceFps_ = report.fpsX100 / 100.0; peerPaceAt_ = rxNow; ++paceReportsReceived_;
					if (report.hasAdvantage) {
						peerAdvantageFrames_ = report.advantageX100 / 100.0;
						peerAdvantageAt_ = rxNow;
						peerAdvantageValid_ = true;
					}
					NoteStatsPeerActivity();
				}
			} else if (control.size == GGPORollback::RoundTailInputMessage::BYTES) {
				if (!ReceiveRoundTailInput(control)) return false;
			} else if (control.size == GGPORollback::EarlyInputMessage::BYTES) {
				ReceiveEarlyInputs(control.bytes.data(), control.size);
			} else if (control.size == GGPORollback::RelayHandshakeMessage::BYTES) {
				// The post-round probe uses a distinct end sequence/checkpoint in
				// the established scope. Startup retransmissions cannot match it.
				if (roundNextAgreement_ && roundNextAgreement_->Receive(control.bytes.data(), control.size)) {
					if (++roundNextReceives_ == 1) RecordRoundHandover(10);
				}
				else if (roundDrainAgreement_ && roundDrainAgreement_->Receive(control.bytes.data(), control.size))
					++roundDrainPeerMessages_;
				else if (relayStartup_->ReceiveReady(control.bytes.data(), control.size, nowMs)) ++delayReadyReceives_;
			}
		}
		if (!relayStartup_->Valid()) return false;
		const double now = time_now_d();
		// Direct UDP P2P sidecar (Auto mode = 0; TCP Relay Only = 1).
		if (g_Config.iRollbackTransport == 0) {
			OnlineInbox::PrivateSession room{};
			u32 ctrlEpoch = 0;
			if (__NetAdhocTekkenControlScope(inboxToken_, &room, &ctrlEpoch)) {
				const uint64_t udpTag = (uint64_t(ReadWord(room.data())) | (uint64_t(ReadWord(room.data() + 4)) << 32)) ^
					(uint64_t(ReadWord(room.data() + 8)) | (uint64_t(ReadWord(room.data() + 12)) << 32));
				if (udpTag) UdpP2P::Global().Start(udpTag);
			}
			UdpP2P::Global().Poll();
			// Drain direct UDP control packets (Ping/Pace) with zero TCP delay.
			UdpP2P::ControlDatagram udpCtrl;
			for (int budget = 0; budget < 16 && UdpP2P::Global().PopControl(&udpCtrl); ++budget) {
				if (udpCtrl.size == PingMessage::BYTES) {
					PingMessage ping;
					if (PingMessage::Decode(udpCtrl.bytes.data(), udpCtrl.size, &ping)) {
						NoteStatsPeerActivity();
						if (ping.kind == PingMessage::PING) {
							PingMessage pong; pong.kind = PingMessage::PONG; pong.nonce = ping.nonce;
							PingMessage::Packet packet;
							if (pong.Encode(&packet)) {
								if (!UdpP2P::Global().SendControl(packet.data(), packet.size()))
									__NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size());
							}
						} else if (statsSession_) {
							if (GetRollbackMetrics().RecordProbeReply(statsSession_, statsPeer_, ping.nonce)) NoteRttSample();
						}
					}
				} else if (udpCtrl.size == DevicePerfMessage::BYTES) {
					DevicePerfMessage perfMsg;
					if (DevicePerfMessage::Decode(udpCtrl.bytes.data(), udpCtrl.size, &perfMsg)) {
						peerPerfValid_ = true;
						peerPerfTier_ = perfMsg.tier;
						peerPerfCapFps_ = perfMsg.capFpsX100 / 100.0;
						peerPerfP90WorkMs_ = perfMsg.p90WorkMsX10 / 10.0;
						peerPerfAt_ = time_now_d();
						NoteStatsPeerActivity();
					}
				} else if (udpCtrl.size == GGPORollback::EarlyInputMessage::BYTES) {
					ReceiveEarlyInputs(udpCtrl.bytes.data(), udpCtrl.size);
				} else if (udpCtrl.size == PaceReport::BYTES) {
					NoteDepthReport(udpCtrl.bytes.data(), udpCtrl.size);
					PaceReport report;
					if (PaceReport::Decode(udpCtrl.bytes.data(), udpCtrl.size, &report)) {
						const double rxNow = time_now_d();
						peerPaceFps_ = report.fpsX100 / 100.0; peerPaceAt_ = rxNow; ++paceReportsReceived_;
						if (report.hasAdvantage) {
							peerAdvantageFrames_ = report.advantageX100 / 100.0;
							peerAdvantageAt_ = rxNow;
							peerAdvantageValid_ = true;
						}
						NoteStatsPeerActivity();
					}
				}
			}
			const double offerInterval = UdpP2P::Global().IsConnected() ? 2.0 : 0.5;
			if (now >= udpOfferSendAt_) {
				udpOfferSendAt_ = now + offerInterval;
				UdpEndpointOffer udpOffer;
				UdpEndpointOffer::Packet udpPacket;
				if (UdpP2P::Global().BuildLocalOffer(&udpOffer) && udpOffer.Encode(&udpPacket))
					__NetAdhocSendTekkenRollbackControl(inboxToken_, udpPacket.data(), udpPacket.size());
			}
		} else if (UdpP2P::Global().IsActive()) {
			UdpP2P::Global().Stop();
		}
		if (statsSession_ && !Replaying()) {
			const auto tr = (g_Config.iRollbackTransport == 0 && UdpP2P::Global().IsConnected()) ? RollbackMetrics::Transport::UDP :
				__NetAdhocTekkenRelayOverEnet() ? RollbackMetrics::Transport::UDP_RELAY : RollbackMetrics::Transport::TCP;
			GetRollbackMetrics().SetTransport(statsSession_, tr);
			UpdateRoundStartPerfIndicator(now);
		}
		if (statsSession_ && !Replaying() && now >= pingSendAt_) {
			// Overlay RTT: fast probes (0.25 s) until netMeter has 3 samples, then 1.0 s.
			pingSendAt_ = now + (netMeter.Valid() ? 1.0 : 0.25);
			PingMessage ping; ping.kind = PingMessage::PING; ping.nonce = ++pingNonce_;
			PingMessage::Packet packet;
			if (ping.Encode(&packet) && GetRollbackMetrics().RecordProbeSent(statsSession_, statsPeer_, ping.nonce)) {
				const bool udpSent = g_Config.iRollbackTransport == 0 && UdpP2P::Global().SendControl(packet.data(), packet.size());
				if (!udpSent || !netMeter.Valid())
					__NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size());
			}
			// Tell the opponent this build's delay limit: 4F.
			DelayCapabilityMessage capability;
			capability.maxDelayFrames = (uint8_t)LocalMaxDelayFrames(ToRollbackProfile(g_Config.iRollbackProfile));
			capability.profile = (uint8_t)selectedProfile_;
			DelayCapabilityMessage::Packet capabilityPacket;
			if (capability.Encode(&capabilityPacket))
				__NetAdhocSendTekkenRollbackControl(inboxToken_, capabilityPacket.data(), capabilityPacket.size());
			// Share our ~0.5 s device performance assessment so both HUDs show accurate slow-device indicators.
			int pTier = 0, pUnstable = 0, pSamples = 0;
			double pCapFps = 60.0, pWorkMs = 0.0;
			if (__DisplayGetDevicePerf(&pTier, &pCapFps, &pWorkMs, &pUnstable, &pSamples)) {
				DevicePerfMessage perfMsg;
				perfMsg.tier = (uint8_t)std::max(0, std::min(2, pTier));
				perfMsg.unstablePct = (uint8_t)std::max(0, std::min(100, pUnstable));
				perfMsg.capFpsX100 = (uint16_t)std::max(1000.0, std::min(6000.0, pCapFps * 100.0));
				perfMsg.p90WorkMsX10 = (uint16_t)std::max(0.0, std::min(1000.0, pWorkMs * 10.0));
				DevicePerfMessage::Packet perfPacket;
				if (perfMsg.Encode(&perfPacket)) {
					if (g_Config.iRollbackTransport != 0 || !UdpP2P::Global().SendControl(perfPacket.data(), perfPacket.size()))
						__NetAdhocSendTekkenRollbackControl(inboxToken_, perfPacket.data(), perfPacket.size());
				}
			}
		}
		if (timeline_ && !Replaying() && now >= paceSendAt_) {
			// Tell the opponent our speed and smoothed frame advantage (GGPO time sync).
			paceSendAt_ = now + 0.15;
			PaceReport report;
			report.sequence = ++paceReportSequence_;
			report.fpsX100 = (uint16_t)std::max(1000.0, std::min(6000.0, __DisplayRollbackCapabilityFps() * 100.0));
			if (advantageSync_.HasLocalLead()) {
				report.hasAdvantage = true;
				const double clamped = std::max(-20.0, std::min(20.0, advantageSync_.LocalSmoothedLead()));
				report.advantageX100 = (int16_t)(clamped >= 0.0 ? clamped * 100.0 + 0.5 : clamped * 100.0 - 0.5);
			}
			PaceReport::Packet packet;
			if (report.Encode(&packet)) {
				const bool sentUdp = g_Config.iRollbackTransport == 0 && UdpP2P::Global().SendControl(packet.data(), packet.size());
				if (sentUdp || __NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size()) == TekkenRollbackControlSend::Sent)
					++paceReportsSent_;
			}
			// D6b: this side's smoothed rollback depth.
			DepthReport depth;
			depth.sequence = paceReportSequence_;
			depth.depthX100 = (uint16_t)std::max(0.0, std::min(3000.0, advantageHold_.LocalDepth() * 100.0 + 0.5));
			DepthReport::Packet depthPacket;
			if (depth.Encode(&depthPacket)) {
				const bool sentUdp = g_Config.iRollbackTransport == 0 && UdpP2P::Global().SendControl(depthPacket.data(), depthPacket.size());
				if (!sentUdp) __NetAdhocSendTekkenRollbackControl(inboxToken_, depthPacket.data(), depthPacket.size());
			}
		}
		if (now < relayHandshakeNextSend_) return true;
		relayHandshakeNextSend_ = now + 0.05;
		GGPORollback::RelayStartOffer::Packet offer;
		if (relayStartup_->LocalOffer(&offer)) {
			const auto sent = __NetAdhocSendTekkenRollbackControl(inboxToken_, offer.data(), offer.size());
			if (sent == TekkenRollbackControlSend::Unavailable) return false;
			if (sent == TekkenRollbackControlSend::Sent) ++relayOfferSends_;
		}
		GGPORollback::RelayHandshakeMessage::Packet ready;
		if (relayStartup_->LocalReady(&ready, nowMs)) {
			const auto sent = __NetAdhocSendTekkenRollbackControl(inboxToken_, ready.data(), ready.size());
			if (sent == TekkenRollbackControlSend::Unavailable) return false;
			if (sent == TekkenRollbackControlSend::Sent) {
				if (!relayStartup_->ReadySent(ready, nowMs)) return false;
				++delayReadySends_;
			}
		}
		return relayStartup_->Valid();
	}
	bool ReadRelaySceneAnchor(std::array<u32, 4> *out) const {
		if (!out || !Memory::IsValidRange(0x08C07860, 2 * 0x930)) return false;
		*out = {Memory::ReadUnchecked_U32(0x08C07860 + 0x440), Memory::ReadUnchecked_U32(0x08C08190 + 0x440),
			Memory::ReadUnchecked_U32(0x08C07860 + 0xC4), Memory::ReadUnchecked_U32(0x08C08190 + 0xC4)};
		return true;
	}
	bool RelaySceneHoldValid() const {
		std::array<u32, 4> scene;
		return relayOriginHeld_ && Memory::IsValidRange(INPUT_MANAGER_POINTER, 4) &&
			Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER) == relayHoldManager_ && Memory::IsValidRange(relayHoldManager_, 112) &&
			Memory::ReadUnchecked_U32(relayHoldManager_ + 8) == 1 && Memory::ReadUnchecked_U32(relayHoldManager_ + 16) == 1 &&
			Memory::ReadUnchecked_U32(relayHoldManager_ + 20) == relayHoldSlot_ &&
			Memory::ReadUnchecked_U32(relayHoldManager_ + 96) == relayHoldSequence_ &&
			Memory::ReadUnchecked_U32(relayHoldManager_ + 100) == relayHoldSequence_ &&
			__KernelGetCurThread() == relayHoldThread_ && ReadRelaySceneAnchor(&scene) && scene == relaySceneAnchor_;
	}
	DelayStartResult StartRelayOneFrame(const ReadinessCut &cut) {
		auto reject = [&](const char *error) { const bool safe = Fail(error); return automatic_ && safe ? DelayStartResult::Waiting : DelayStartResult::Failed; };
		if (!inboxToken_ || !continuousRelayRoute_ || continuousPrivateSession_ == OnlineInbox::PrivateSession{} || !continuousMatchEpoch_)
			return DelayStartResult::Waiting;
		const u64 nowMs = (u64)(time_now_d() * 1000.0);
		if (inheritedRound_ && (cut.manager != inheritedRound_->manager || cut.localSlot != inheritedRound_->localSlot ||
			continuousPrivateSession_ != inheritedRound_->plan.session || continuousMatchEpoch_ != inheritedRound_->plan.roundEpoch))
			return reject("Agreed round continuation did not bind its new relay scope");
		if (!relayStartup_) {
			// Before the first message: the opponent's ping test counts only echoes sent
			// after it has heard from this side.
			if (!PrepareRollbackMemory()) return DelayStartResult::Waiting;
			// Pre-Round 1 fast ping + capability probe (0.85 s, up to 2 s on a slow link; ends once five
			// counted replies and the peer capability arrive) so high-ping matches (140-250+ ms
			// over ENet UDP or TCP relay) measure real RTT BEFORE locking Round 1 input delay
			// instead of starting blind at 1F.
			const double preNow = time_now_d();
			const uint64_t preKey = PeerKey();
			const bool haveFreshRtt = CanReusePing(inheritedRound_.has_value(), !preKey || preKey == netMeterPeer,
				preNow - netMeterAt, netMeter.Samples());
			const bool havePeerCap = preKey && preKey == delayCapabilityPeer && preNow - delayCapabilityAt < 120.0;
			if (!haveFreshRtt || !havePeerCap) {
				if (preProbeStartAt_ == 0.0) {
					preProbeStartAt_ = preNow;
					preProbeSendAt_ = preProbePingAt_ = 0.0;
					preProbeTracker_.Reset();
					preProbeOfferValid_ = false;
					if (!haveFreshRtt) {
						netMeter.Reset();  // Without a reply the profile's own start is used.
						delayCapabilityPeer = 0;  // The opponent may have changed its profile since the last match.
					}
				}
				if (!preProbeTracker_.TimeUp(preNow - preProbeStartAt_, haveFreshRtt || (preKey && preKey == delayCapabilityPeer))) {
					// Start Direct UDP P2P punch during pre-probe so LAN/nearby peers measure real UDP ping
					// (e.g. 2 ms -> 1F) instead of the matchmaking relay ping (e.g. 160 ms -> 4F).
					if (g_Config.iRollbackTransport == 0) {
						OnlineInbox::PrivateSession room{};
						u32 ctrlEpoch = 0;
						if (__NetAdhocTekkenControlScope(inboxToken_, &room, &ctrlEpoch)) {
							const uint64_t udpTag = (uint64_t(ReadWord(room.data())) | (uint64_t(ReadWord(room.data() + 4)) << 32)) ^
								(uint64_t(ReadWord(room.data() + 8)) | (uint64_t(ReadWord(room.data() + 12)) << 32));
							if (udpTag) UdpP2P::Global().Start(udpTag);
						}
						UdpP2P::Global().Poll();
						UdpP2P::ControlDatagram udpCtrl;
						for (int budget = 0; budget < 16 && UdpP2P::Global().PopControl(&udpCtrl); ++budget) {
							preProbeTracker_.NotePeer(preNow);
							if (udpCtrl.size == PingMessage::BYTES) {
								PingMessage ping;
								if (PingMessage::Decode(udpCtrl.bytes.data(), udpCtrl.size, &ping)) {
									if (ping.kind == PingMessage::PING) {
										PingMessage pong; pong.kind = PingMessage::PONG; pong.nonce = ping.nonce;
										PingMessage::Packet pongPacket;
										if (pong.Encode(&pongPacket)) {
											if (!UdpP2P::Global().SendControl(pongPacket.data(), pongPacket.size()))
												__NetAdhocSendTekkenRollbackControl(inboxToken_, pongPacket.data(), pongPacket.size());
										}
									} else {
										double rttMs = 0.0;
										if (preProbeTracker_.MatchReply(ping.nonce, time_now_d(), &rttMs)) {
											if (!preProbeGotUdpRtt_) preProbeTracker_.KeepOnlyNewestReply();
											preProbeGotUdpRtt_ = true;
										}
									}
								}
							}
						}
					}
					if (preNow >= preProbeSendAt_) {
						preProbeSendAt_ = preNow + 0.15;
						if (g_Config.iRollbackTransport == 0) {
							UdpEndpointOffer udpOffer;
							UdpEndpointOffer::Packet udpPacket;
							if (UdpP2P::Global().BuildLocalOffer(&udpOffer) && udpOffer.Encode(&udpPacket))
								__NetAdhocSendTekkenRollbackControl(inboxToken_, udpPacket.data(), udpPacket.size());
						}
						DelayCapabilityMessage cap;
						cap.maxDelayFrames = (uint8_t)LocalMaxDelayFrames(ToRollbackProfile(g_Config.iRollbackProfile));
						cap.profile = (uint8_t)ToRollbackProfile(g_Config.iRollbackProfile);
						DelayCapabilityMessage::Packet capPacket;
						if (cap.Encode(&capPacket))
							__NetAdhocSendTekkenRollbackControl(inboxToken_, capPacket.data(), capPacket.size());
						int pTier = 0, pUnstable = 0, pSamples = 0;
						double pCapFps = 60.0, pWorkMs = 0.0;
						if (__DisplayGetDevicePerf(&pTier, &pCapFps, &pWorkMs, &pUnstable, &pSamples)) {
							DevicePerfMessage perfMsg;
							perfMsg.tier = (uint8_t)std::max(0, std::min(2, pTier));
							perfMsg.unstablePct = (uint8_t)std::max(0, std::min(100, pUnstable));
							perfMsg.capFpsX100 = (uint16_t)std::max(1000.0, std::min(6000.0, pCapFps * 100.0));
							perfMsg.p90WorkMsX10 = (uint16_t)std::max(0.0, std::min(1000.0, pWorkMs * 10.0));
							DevicePerfMessage::Packet perfPacket;
							if (perfMsg.Encode(&perfPacket))
								__NetAdhocSendTekkenRollbackControl(inboxToken_, perfPacket.data(), perfPacket.size());
						}
					}
					if (preNow >= preProbePingAt_) {
						preProbePingAt_ = preNow + PreProbeTracker::SendIntervalSeconds;
						PingMessage ping; ping.kind = PingMessage::PING; ping.nonce = ++pingNonce_;
						PingMessage::Packet pingPacket;
						if (ping.Encode(&pingPacket)) {
							preProbeTracker_.RecordSent(ping.nonce, preNow);
							const bool udpSent = g_Config.iRollbackTransport == 0 && UdpP2P::Global().SendControl(pingPacket.data(), pingPacket.size());
							if (!udpSent)
								__NetAdhocSendTekkenRollbackControl(inboxToken_, pingPacket.data(), pingPacket.size());
						}
					}
					OnlineInbox::ControlPacket control;
					for (int budget = 0; budget < 32 && __NetAdhocPopTekkenRollbackControl(inboxToken_, &control); ++budget) {
						preProbeTracker_.NotePeer(preNow);
						if (control.size == PingMessage::BYTES) {
							PingMessage ping;
							if (PingMessage::Decode(control.bytes.data(), control.size, &ping)) {
								if (ping.kind == PingMessage::PING) {
									PingMessage pong; pong.kind = PingMessage::PONG; pong.nonce = ping.nonce;
									PingMessage::Packet pongPacket;
									if (pong.Encode(&pongPacket))
										__NetAdhocSendTekkenRollbackControl(inboxToken_, pongPacket.data(), pongPacket.size());
								} else if (!preProbeGotUdpRtt_) {
									double rttMs = 0.0;
									preProbeTracker_.MatchReply(ping.nonce, time_now_d(), &rttMs);
								}
							}
						} else if (control.size == DelayCapabilityMessage::BYTES) {
							DelayCapabilityMessage cap;
							if (DelayCapabilityMessage::Decode(control.bytes.data(), control.size, &cap) && preKey) {
								delayCapabilityPeer = preKey;
								delayCapabilityMax = cap.maxDelayFrames;
								delayCapabilityAt = time_now_d();
								peerProfile_ = cap.profile;
							}
						} else if (control.size == DevicePerfMessage::BYTES) {
							DevicePerfMessage perfMsg;
							if (DevicePerfMessage::Decode(control.bytes.data(), control.size, &perfMsg)) {
								peerPerfValid_ = true;
								peerPerfTier_ = perfMsg.tier;
								peerPerfCapFps_ = perfMsg.capFpsX100 / 100.0;
								peerPerfP90WorkMs_ = perfMsg.p90WorkMsX10 / 10.0;
								peerPerfAt_ = time_now_d();
							}
						} else if (control.size == UdpEndpointOffer::BYTES) {
							UdpEndpointOffer udpOffer;
							if (g_Config.iRollbackTransport == 0 && UdpEndpointOffer::Decode(control.bytes.data(), control.size, &udpOffer))
								UdpP2P::Global().ReceivePeerOffer(udpOffer);
						} else if (control.size == GGPORollback::RelayStartOffer::BYTES) {
							preProbeOffer_ = control;
							preProbeOfferValid_ = true;
						}
					}
					const bool udpReady = g_Config.iRollbackTransport != 0 || preProbeGotUdpRtt_;
					const bool readyNow = udpReady && (haveFreshRtt || preProbeTracker_.Counted() >= PreProbeTracker::WantedReplies) &&
						preKey && preKey == delayCapabilityPeer && time_now_d() - delayCapabilityAt < 120.0;
					if (!readyNow) return DelayStartResult::Waiting;
				}
				if (!haveFreshRtt && preProbeTracker_.Fill(&netMeter)) {
					netMeterPeer = preKey; netMeterAt = time_now_d();
					roundOneRttMs_ = netMeter.RttMs(); roundOneJitterMs_ = netMeter.JitterMs();
				}
			}
			preProbeStartAt_ = 0.0;
			preProbeGotUdpRtt_ = false;
			GGPORollback::RelayStartOffer offer;
			offer.room = continuousPrivateSession_; offer.epoch = continuousMatchEpoch_;
			offer.sequence = cut.slots[0].sequence; offer.slot = (u8)cut.localSlot;
			offer.startLeadFrames = automatic_ ? 60 : 180;
			// Automatic input delay for the selected rollback profile, from this
			// opponent's measured RTT/jitter and the previous round's rollbacks.
			// Both sides apply the larger proposal at this round's verified start.
			relayDelayProposal_ = RecommendRoundDelay();
			offer.delayFrames = (u8)relayDelayProposal_;
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(IOS)
			offer.mobile = true;
#endif
			if (!OneFrameProfile(&offer.profile)) return reject("Relay rollback executable profile is unsupported");
			if (MatchFeaturesReduced()) {
				// v1.0.6.2: stages or rank progress switched off changes the match, so only a
				// player with the same switches matches this offer (others stay delay-based).
				// With every switch on the profile is unchanged: v1.0.6.1 players still match.
				sha256_context hash; sha256_starts(&hash);
				static constexpr char domain[] = "ULUS10466:enhanced-features:v1";
				sha256_update(&hash, reinterpret_cast<const u8 *>(domain), sizeof(domain));
				const u8 features = (u8)(Tekken6Mods::ActiveFeatures() & Tekken6Mods::MATCH_FEATURES);
				sha256_update(&hash, &features, 1);
				sha256_update(&hash, offer.profile.data(), offer.profile.size());
				sha256_finish(&hash, offer.profile.data());
			}
			if (g_Config.bTekken6RollbackRoundResumeProbe) {
				sha256_context hash; sha256_starts(&hash);
				static constexpr char domain[] = "ULUS10466:owned-round-wire:v14";
				sha256_update(&hash, reinterpret_cast<const u8 *>(domain), sizeof(domain));
				sha256_update(&hash, offer.profile.data(), offer.profile.size());
				sha256_finish(&hash, offer.profile.data());
			}
			try {
				std::random_device entropy;
				for (size_t i = 0; i < offer.nonce.size(); i += 4) WriteWord(offer.nonce.data() + i, entropy());
			} catch (const std::exception &) { return reject("Relay rollback could not create a fresh startup attempt"); }
			relayStartup_ = std::make_unique<GGPORollback::RelayStartup>(offer, nowMs);
			if (preProbeOfferValid_) {
				if (relayStartup_->ReceiveOffer(preProbeOffer_.bytes.data(), preProbeOffer_.size, nowMs)) ++relayOfferReceives_;
				preProbeOfferValid_ = false;
			}
			WriteReport();
		}
		if (!PumpRelayStartup()) return reject(MatchFeaturesReduced() ?
			"Relay rollback startup expired (All multiplayer stages or Rank progress is off here; rollback needs both players on the same Enhanced Features switches, so the match stays delay-based)" :
			"Relay rollback startup expired, was cancelled or lost its control connection");
		const auto action = relayStartup_->AtSequence(cut.slots[0].sequence, (u64)(time_now_d() * 1000.0));
		if (action == GGPORollback::RelayStartup::Cut::Failed) return reject("Relay rollback missed its negotiated starting frame");
		if (action == GGPORollback::RelayStartup::Cut::Native) return DelayStartResult::Waiting;
		if (ObserveInitialWarmup() && !initialWarmupObservationValid_)
			return reject("Initial native scene observation lost its input identity");
		if ((WarmupSceneEnabled() || ObserveInitialWarmup()) && warmupScene_.Pending()) {
			if (!warmupScene_.Matches(cut.manager, cut.slots[0].sequence)) return reject("Warmup origin lost its preceding consumed scene");
			HoldNativeUpdate(cut); return DelayStartResult::Waiting;
		}
		if (!relayOriginHeld_) {
			if (!ReadRelaySceneAnchor(&relaySceneAnchor_)) return reject("Relay rollback cannot inspect its held scene");
			relayHeldRoundGlobalsValid_ = ReadRoundGlobals(&relayHeldRoundGlobals_);
			relayOriginalReady_ = cut.nativeReady;
			relayHoldManager_ = cut.manager; relayHoldSequence_ = cut.slots[0].sequence; relayHoldSlot_ = cut.localSlot;
			relayHoldThread_ = __KernelGetCurThread();
		}
		HoldNativeUpdate(cut); relayOriginHeld_ = true;
		if (!RelaySceneHoldValid()) return reject("Relay rollback held scene changed before startup");
		RecordStartupScene(5);
		if (!cut.slots[0].present || !cut.slots[1].present) return DelayStartResult::Waiting;
		DelayStartupInputs samples;
		if (!InspectDelayStartupInputs(cut, Reader{}, &samples)) return reject("Relay rollback startup input history is absent or malformed");
		const auto checkpoint = GGPORollback::RelayInputSceneCheckpoint(cut.slots[0].sequence, relaySceneAnchor_, samples);
		if (!relayStartup_->Hold(cut.slots[0].sequence, checkpoint, (u64)(time_now_d() * 1000.0)))
			return reject("Relay rollback could not hold its verified input checkpoint");
		if (!PumpRelayStartup()) return reject("Relay rollback readiness could not be published");
		if (!relayStartup_->ConfigAtHold(cut.slots[0].sequence, (u64)(time_now_d() * 1000.0), &delayConfig_)) return DelayStartResult::Waiting;
		// Round-start alignment: both sides start when the later of the two ACCEPTs
		// has arrived (RelayHandshakeAgreement::AcceptSentAt), so PC and Android
		// start even whichever way the handshake finished.
		if (relayStartup_->AcceptSentAt() > 0.0 && netMeter.Valid()) {
			const double now = time_now_d();
			if (startAlignUntil_ <= 0.0) {
				const double oneWay = std::min(0.1, std::max(0.0, netMeter.RttMs()) / 2000.0);
				startAlignUntil_ = relayStartup_->AcceptSentAt() + oneWay;
				startAlignMs_ = std::max(0.0, startAlignUntil_ - now) * 1000.0;
				startedFirst_ = startAlignUntil_ > now;
			}
			if (now < startAlignUntil_) return DelayStartResult::Waiting;
		}
		GGPORollback::DelayStartPlan plan;
		if (!relayStartup_->Plan(&plan)) return reject("Relay rollback lost its startup plan");
		delayLocalSlot_ = cut.localSlot; delaySession_ = plan.session; delayRoundEpoch_ = plan.roundEpoch; delayFirstSequence_ = plan.firstSequence;
		delayConfigReady_ = true; relayHandshakeVerified_ = true; automaticFallbackStreak = 0;
		// Profile v4 commits both peers to confirmed terminal retirement and a
		// fresh input generation. No round behavior changes before agreement.
		automaticRoundHandover_ = automatic_;
		WriteReport();
		return DelayStartResult::Ready;
	}
	DelayStartResult StartOneFrame(const ReadinessCut &cut) {
		auto reject = [&](const char *error) { const bool safe = Fail(error); return automatic_ && safe ? DelayStartResult::Waiting : DelayStartResult::Failed; };
		if (automatic_ && (!inboxToken_ || !continuousRelayRoute_)) return DelayStartResult::Waiting;
		if (delayConfigReady_) return DelayStartResult::Ready;
		if (continuousRelayRoute_) return StartRelayOneFrame(cut);
		const uint64_t now = (uint64_t)(time_now_d() * 1000.0);
		if (!delayAgreement_) {
			GGPORollback::DelayStartPlan plan;
			if (!GGPORollback::ParseDelayControlOption(g_Config.sTekken6RollbackOneFrame, &plan.session, &delayControlPath_) ||
				!delayChannel_.Open()) return reject("Owned 1F startup control could not initialize");
			plan.firstSequence = cut.slots[0].sequence; plan.roundEpoch = 1;
			delaySession_ = plan.session; delayRoundEpoch_ = plan.roundEpoch; delayFirstSequence_ = plan.firstSequence;
			sha256_context profile; sha256_starts(&profile);
			auto words = [&](u32 address, size_t count) {
				u8 bytes[4]; WriteWord(bytes, address); sha256_update(&profile, bytes, 4);
				for (size_t i = 0; i < count; ++i) {
					WriteWord(bytes, Reader{}.Instruction(address + (u32)i * 4)); sha256_update(&profile, bytes, 4);
				}
			};
			words(READINESS_PC - 16, READINESS_SIGNATURE.size()); words(READINESS_GETTER, READINESS_GETTER_SIGNATURE.size());
			words(SHADOW_COPY_PC, SHADOW_COPY_PC_SIGNATURE.size()); words(SHADOW_CONSUME_PC, SHADOW_CONSUME_PC_SIGNATURE.size());
			words(SHADOW_FINISH_PC, SHADOW_FINISH_PC_SIGNATURE.size()); words(SIMULATION_PC, SIMULATION_SIGNATURE.size());
			words(SCENE_READY_PC - 16, SCENE_READY_SIGNATURE.size());
			sha256_finish(&profile, plan.profileDigest.data());
			// This digest identifies the input checkpoint, not equality of the
			// role-dependent full emulator state. Strict peer audits remain separate.
			sha256_context inputs; sha256_starts(&inputs);
			static constexpr char domain[] = "ULUS10466:input-checkpoint:neutral-prefix-1:v1";
			sha256_update(&inputs, reinterpret_cast<const u8 *>(domain), sizeof(domain));
			u8 sequence[4]; WriteWord(sequence, plan.firstSequence); sha256_update(&inputs, sequence, 4);
			for (u32 slot = 0; slot < 2; ++slot) {
				GGPORollback::Record wire{};
				const u8 *raw = Memory::GetPointerUnchecked(cut.slots[slot].record);
				memcpy(wire.data(), raw, 24); memcpy(wire.data() + 72, raw + 72, 4);
				Input decoded;
				if (!Input::FromNormalized(wire.data(), wire.size(), &decoded)) return reject("Owned 1F input checkpoint was not a valid native record");
				if (wire != GGPORollback::Record{}) return reject("Owned 1F startup requires both current inputs to be neutral");
				const u32 previous = plan.firstSequence - 1, distance = cut.slots[slot].producer - previous;
				const u32 flags = Memory::ReadUnchecked_U32(cut.manager + 60 + 16 * slot);
				const u8 previousFlags = Memory::ReadUnchecked_U8(flags + previous % 300);
				if (!distance || distance > 300 || (previousFlags & 7) != 7 || (previousFlags & ~0x0F))
					return reject("Owned 1F startup lost its preceding consumed input");
				const u32 base = Memory::ReadUnchecked_U32(cut.manager + 28 + 16 * slot);
				const u8 *before = Memory::GetPointerUnchecked(base + previous % 300 * 76);
				GGPORollback::Record neutral{};
				memcpy(neutral.data(), before, 24); memcpy(neutral.data() + 72, before + 72, 4);
				if (neutral != GGPORollback::Record{}) return reject("Owned 1F startup requires preceding neutral inputs");
				sha256_update(&inputs, wire.data(), (u32)wire.size());
			}
			sha256_finish(&inputs, plan.checkpointDigest.data());
			delayLocalSlot_ = cut.localSlot;
			delayAgreement_ = std::make_unique<GGPORollback::DelayStartAgreement>(plan, (int)cut.localSlot, now, 30000);
			if (!delayAgreement_->HoldLocal(plan.firstSequence, now) || !delayAgreement_->LocalReadyPacket(now, &delayReady_))
				return reject("Owned 1F readiness could not publish its held input checkpoint");
			delayReadyPublished_ = true; delaySendDeadline_ = time_now_d() + 30.0;
			WriteReport();
		}
		if (!delayAgreement_->HoldLocal(cut.slots[0].sequence, now) || cut.localSlot != delayLocalSlot_)
			return reject("Owned 1F held origin changed or startup expired");
		if (!delayPeerPort_) {
			if (time_now_d() < delayNextPortPoll_) return DelayStartResult::Waiting;
			delayNextPortPoll_ = time_now_d() + 0.05;
			const Path path(delayControlPath_);
			if (!File::Exists(path)) return DelayStartResult::Waiting;
			std::string bytes;
			if (File::GetFileSize(path) != 2 || !File::ReadBinaryFileToString(path, &bytes) || bytes.size() != 2)
				return reject("Owned 1F peer-port control file must contain exactly two bytes");
			const u16 port = (u8)bytes[0] | (u16)(u8)bytes[1] << 8;
			if (!delayChannel_.BindPeer(port)) return reject("Owned 1F peer endpoint could not bind");
			delayPeerPort_ = port;
		}
		if (!SendDelayReady()) return reject("Owned 1F readiness send failed");
		for (int budget = 0; budget < 16; ++budget) {
			GGPORollback::DelayReadyMessage::Packet message;
			const auto received = delayChannel_.Receive(&message);
			if (received == GGPORollback::DelayLoopbackChannel::ReceiveResult::Empty) break;
			if (received == GGPORollback::DelayLoopbackChannel::ReceiveResult::Failed)
				return reject("Owned 1F readiness receive failed");
			if (!delayAgreement_->ReceiveReadyPacket(message.data(), message.size(), now))
				return reject("Owned 1F peer did not match the held profile/input checkpoint");
			++delayReadyReceives_;
		}
		if (!delayAgreement_->TakeConfig(now, &delayConfig_)) return DelayStartResult::Waiting;
		delayConfigReady_ = true; WriteReport();
		return DelayStartResult::Ready;
	}
	bool PollOneFrameCompletion() {
		if (!delayConfigReady_ || !delayPeerPort_) return false;
		const double now = time_now_d();
		if (!delayCompletionPublished_ || now >= delayCompletionNextSend_) {
			GGPORollback::DelayCompletionMessage message;
			message.session = delaySession_; message.roundEpoch = delayRoundEpoch_; message.firstSequence = delayFirstSequence_;
			message.completedFrame = (u32)ggpoStats_.frame; message.slot = (int)delayLocalSlot_;
			if (!message.Encode(&delayCompletion_)) return false;
			if (!delayChannel_.SendCompletion(delayCompletion_)) return false;
			delayCompletionPublished_ = true; delayCompletionNextSend_ = now + 0.05;
		}
		for (int budget = 0; budget < 16; ++budget) {
			GGPORollback::DelayCompletionMessage::Packet packet;
			const auto received = delayChannel_.ReceiveCompletion(&packet);
			if (received == GGPORollback::DelayLoopbackChannel::ReceiveResult::Empty) break;
			if (received == GGPORollback::DelayLoopbackChannel::ReceiveResult::Failed)
				return false;
			GGPORollback::DelayCompletionMessage peer;
			if (!GGPORollback::DelayCompletionMessage::Decode(packet.data(), packet.size(), &peer) ||
				peer.slot != 3 - (int)delayLocalSlot_ || peer.session != delaySession_ ||
				peer.roundEpoch != delayRoundEpoch_ || peer.firstSequence != delayFirstSequence_ ||
				peer.completedFrame < (u32)g_Config.iTekken6RollbackCoreFrames) return false;
			delayCompletionPeer_ = true;
		}
		return delayCompletionPeer_;
	}
	bool DeliverRecordedConfirmation(int frame) {
		Tekken6Rollback::Batch batch;
		batch.count = 1;
		batch.sequence = first_ + frame;
		const auto &record = records_[frame][2 - localSlot_];
		if (!Tekken6Rollback::Input::FromNormalized(record.data(), record.size(), &batch.inputs[0])) return false;
		// Re-encode the real recorded remote input in native datagram framing.
		// This is a packet-bridge check, not a newly received network packet.
		std::array<u8, 58> packet{};
		auto half = [&](size_t at, u16 value) { packet[at] = (u8)value; packet[at + 1] = (u8)(value >> 8); };
		Tekken6Rollback::WriteWord(packet.data(), (u32)packet.size());
		half(4, 0x100); half(10, 1); half(12, 44); half(16, 5);
		half(54, 0xBEAF); half(56, 0xDEAD);
		size_t written = 0;
		if (!batch.Encode(packet.data() + 22, 32, &written) || written != 32) return false;
		GGPORollback::PacketReceiveStats counts;
		return ggpo_->ReceiveNativePacket(packet.data(), packet.size(), batch.tag, &counts) == GGPORollback::PacketReceiveResult::Processed &&
			counts.accepted == 1 && counts.duplicates == 0 && counts.outsideWindow == 0;
	}
	bool AllocateShadowArena() {
		if (shadowArena_) return true;
		u32 bytes = Tekken6Rollback::SHADOW_BYTES;
		shadowArena_ = userMemory.Alloc(bytes, true, "Rollback input shadow");
		if (shadowArena_ == (u32)-1 || !Memory::IsValidRange(shadowArena_, bytes)) {
			shadowArena_ = 0;
			return false;
		}
		memset(Memory::GetPointerWriteUnchecked(shadowArena_), 0, bytes);
		return true;
	}
	bool HarvestNativeInputs(const Tekken6Rollback::ReadinessCut &cut) {
		const u32 remote = 2 - localSlot_;
		const u32 first = Memory::ReadUnchecked_U32(cut.manager + 28 + 16 * remote);
		const u32 flags = Memory::ReadUnchecked_U32(cut.manager + 60 + 16 * remote);
		for (u32 frame = 0; frame < CORRECTION_UPDATES; ++frame) {
			const u32 sequence = first_ + frame;
			const u32 distance = cut.slots[remote].producer - sequence;
			if (!distance || distance > 300 || !(Memory::ReadUnchecked_U8(flags + sequence % 300) & 1)) continue;
			GGPORollback::Record record;
			memcpy(record.data(), Memory::GetPointerUnchecked(first + sequence % 300 * 76), 76);
			Tekken6Rollback::Input input;
			if (!Tekken6Rollback::Input::FromNormalized(record.data(), 76, &input) ||
				(liveConfirmed_[frame] && record != records_[frame][remote])) return false;
			if (!liveConfirmed_[frame] && cut.slots[remote].sequence - sequence > 0 && cut.slots[remote].sequence - sequence <= 8)
				++lateNativeInputs_;
			records_[frame][remote] = record;
			liveConfirmed_[frame] = true;
		}
		return true;
	}
	void HoldNativeUpdate(const Tekken6Rollback::ReadinessCut &cut) {
		// The native wait path rechecks this cached bit after the branch. Holding
		// only V0 can let an unprepared ninth update consume stale ring records.
		if (continuous_ && g_Config.bTekken6RollbackTerminalProbe && timeline_ && !continuousReference_ && !terminalReplayActive_) {
			const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
			terminalPolls_.Record(cut.slots[0].sequence, history.effectPosition, history.controllerPosition);
		}
		Memory::WriteUnchecked_U32(0, cut.manager + 12);
		currentMIPS->r[MIPS_REG_V0] = 0;
		++nativeWaitClamps_;
	}
	void ReadyNativeHead(Tekken6Rollback::ReadinessCut *cut) {
		Memory::WriteUnchecked_U32(1, cut->manager + 12);
		currentMIPS->r[MIPS_REG_V0] = 1;
		cut->nativeReady = true;
	}
	void ObserveContinuousRoute() {
		if (!continuousRouteArmed_ || inboxToken_ || timeline_ || currentMIPS->r[MIPS_REG_V0] != 0) return;
		const u32 sp = currentMIPS->r[MIPS_REG_SP], buffer = currentMIPS->r[MIPS_REG_S0];
		const u32 socketPointer = currentMIPS->r[MIPS_REG_S2];
		if (!Memory::IsValidRange(sp, 16) || !Memory::IsValidRange(socketPointer, 4)) return;
		// s1 is the offered capacity; sceNetAdhocPdpRecv writes the received
		// byte count to sp+4. The pinned caller at ROUTE_PC uses that result.
		u32 bytes = Memory::ReadUnchecked_U32(sp + 4);
		if (bytes < 34 || bytes > currentMIPS->r[MIPS_REG_S1] || bytes > Tekken6Rollback::OnlineInbox::PRIVATE_HEADER_BYTES + Tekken6Rollback::WirePacket::MAX_BYTES ||
			!Memory::IsValidRange(buffer, bytes)) return;
		const u8 *packet = Memory::GetPointerUnchecked(buffer);
		const u32 privateBytes = Tekken6Rollback::OnlineInbox::PRIVATE_HEADER_BYTES;
		Tekken6Rollback::OnlineInbox::PrivateSession privateSession{};
		u32 matchEpoch = 0;
		if (bytes >= privateBytes && Tekken6Rollback::ReadWord(packet) == 0x50473654 &&
			Tekken6Rollback::ReadWord(packet + 4) == 0x2001 &&
			Tekken6Rollback::ReadWord(packet + 28) == bytes - privateBytes) {
			std::copy_n(packet + 8, privateSession.size(), privateSession.begin());
			matchEpoch = Tekken6Rollback::ReadWord(packet + 24);
			packet += privateBytes;
			bytes -= privateBytes;
		}
		Tekken6Rollback::WirePacket wire;
		if (!Tekken6Rollback::WirePacket::Decode(packet, bytes, &wire)) return;
		bool found = false;
		for (u32 i = 0; i < wire.count; ++i) {
			if (wire.messages[i].type != 5) continue;
			Tekken6Rollback::Batch batch;
			if (!Tekken6Rollback::Batch::Decode(packet + wire.messages[i].bodyOffset, wire.messages[i].bodyBytes, &batch) || !batch.count) return;
			if (found && continuousTag_ != batch.tag) return;
			continuousTag_ = batch.tag; found = true;
		}
		if (!found) return;
		++continuousRouteObservations_;
		continuousSocket_ = (int)Memory::ReadUnchecked_U32(socketPointer);
		continuousPort_ = Memory::ReadUnchecked_U16(sp);
		memcpy(continuousPeer_.data(), Memory::GetPointerUnchecked(sp + 8), 6);
		if (!matchEpoch) __NetAdhocResolveTekkenPrivateReceive(continuousSocket_, continuousPeer_, continuousPort_,
			packet, bytes, &privateSession, &matchEpoch);
		continuousPrivateSession_ = privateSession;
		continuousMatchEpoch_ = matchEpoch;
		AdhocControlLease lease;
		if (!lease.Held()) return;
		// This explicit headless experiment is restricted to the owned loopback pair.
		SceNetEtherAddr mac; memcpy(&mac, continuousPeer_.data(), 6);
		const auto *peer = findFriend(&mac);
		continuousPeerIP_ = peer ? peer->ip_addr : 0;
		const auto control = __NetAdhocControlCheckpointStatus();
		continuousRelayRoute_ = control.valid && control.relay;
		if (continuousRelayRoute_ && g_Config.bEnableTekken6Rollback && matchEpoch && privateSession != Tekken6Rollback::OnlineInbox::PrivateSession{}) oneFrameRequested_ = true;
		if (!peer || (!continuousRelayRoute_ && (ntohl(continuousPeerIP_) >> 24) != 127)) {
			if (continuousRouteObservations_ % 60 == 1) WriteReport();
			return;
		}
		++continuousBindAttempts_;
		continuousNativePrivateFraming_ = matchEpoch != 0;
		__NetAdhocMuteRollbackPeer(nullptr);  // a new match: nobody is muted
		inboxToken_ = __NetAdhocStartTekkenInputInbox("ULUS10466", continuousSocket_, continuousPeer_, continuousPort_, continuousTag_, privateSession, matchEpoch);
		if (inboxToken_) {
			if (continuousRelayRoute_ && automatic_ && !__NetAdhocTekkenControlScope(inboxToken_, &continuousPrivateSession_, &continuousMatchEpoch_)) {
				Fail("Relay rollback could not bind its native opponent control scope");
			}
			WriteReport();
		}
	}
	enum class ContinuousDrainResult { Ready, Yield, Stop };
	ContinuousDrainResult DrainContinuousInbox() {
		if (!inboxToken_) return ContinuousDrainResult::Stop;
		// Fail() returning true authorizes native recovery, not more rollback
		// work. It may have destroyed ggpo_ and timeline_. Keep that handoff
		// distinct from a successfully drained inbox at every call site.
		auto fail = [&](const char *reason) {
			return Fail(reason) ? ContinuousDrainResult::Yield : ContinuousDrainResult::Stop;
		};
		const auto status = __NetAdhocTekkenInputInboxStatus();
		if (status.token != inboxToken_ || !status.active || status.fault != Tekken6Rollback::OnlineInbox::Fault::None) {
			continuousInboxFailure_ = status;
			inboxFailureSampleValid_ = __NetAdhocTekkenInputFailure(inboxToken_, &inboxFailureSample_);
			return fail("Continuous native inbox binding changed or faulted");
		}
		const bool polledInRelay = relayStartup_ != nullptr;
		// Input-arrival diagnostics (live only): when this drain takes inputs in.
		const bool timedDrain = !Replaying() && ggpo_ && !done_;
		const double drainNow = time_now_d();
		const u32 acceptedBeforeDrain = continuousAccepted_;
		if (relayStartup_ && !PumpRelayStartup()) return fail("Relay rollback startup/control session was cancelled");
		if (g_Config.iRollbackTransport == 0) {
			// R27: Avoid redundant second UdpP2P::Poll() when PumpRelayStartup() just polled.
			if (!polledInRelay) UdpP2P::Global().Poll();
			UdpP2P::InputDatagram udpIn;
			while (UdpP2P::Global().PopInput(&udpIn)) {
				GGPORollback::PacketReceiveStats counts;
				const auto accepted = ggpo_->ReceiveNativeSamplePacket(udpIn.bytes.data(), udpIn.size, continuousTag_, &counts);
				// A stale or malformed datagram is dropped, but a GGPO fault is final:
				// report it here, with its cause, instead of at the next relay packet.
				if (accepted == GGPORollback::PacketReceiveResult::Faulted) {
					const std::string reason = "Continuous GGPO faulted on a direct UDP input packet: " + ggpo_->Error();
					return fail(reason.c_str());
				}
				if (accepted == GGPORollback::PacketReceiveResult::Processed) {
					continuousAccepted_ += counts.accepted;
					if (counts.accepted > 0 && relayStartup_) relayStartup_->NoteLiveRemoteInput();
					if (statsSession_) GetRollbackMetrics().RecordPeerPacket(statsSession_, statsPeer_);
				}
			}
		}
		Tekken6Rollback::OnlineInbox::Packet packet;
		while (__NetAdhocPopTekkenInput(inboxToken_, &packet)) {
			++continuousPackets_;
			if (timedDrain && packet.receivedUs)
				relayInboxWait_.Add((drainNow * 1000000.0 - (double)packet.receivedUs) / 1000.0);
			GGPORollback::PacketReceiveStats counts;
			const auto accepted = ggpo_->ReceiveNativeSamplePacket(packet.bytes.data(), packet.size, continuousTag_, &counts);
			if (accepted != GGPORollback::PacketReceiveResult::Processed && accepted != GGPORollback::PacketReceiveResult::NoInputs) {
				// Say why: a GGPO fault (e.g. conflicting confirmed input = the peer's
				// replay re-sent a different record) reads very differently from a bad packet.
				const std::string reason = "Continuous GGPO rejected a packet from its native bound inbox (" +
					std::string(PacketReceiveResultName(accepted)) + (ggpo_->Error().empty() ? "" : ": " + ggpo_->Error()) + ")";
				return fail(reason.c_str());
			}
			continuousAccepted_ += counts.accepted;
			if (counts.accepted > 0 && relayStartup_) relayStartup_->NoteLiveRemoteInput();
			if (statsSession_) GetRollbackMetrics().RecordPeerPacket(statsSession_, statsPeer_);
		}
		if (timedDrain && continuousAccepted_ != acceptedBeforeDrain) {
			const double start = __DisplayRollbackFrameStart();
			if (start > 0.0 && drainNow >= start && drainNow - start < 0.25) inputTakeInPhase_.Add((drainNow - start) * 1000.0);
		}
		return ContinuousDrainResult::Ready;
	}
	// Input-arrival diagnostics for the round report (see GGPORollback::Stats).
	void WriteInputArrival(json::JsonWriter &j, const GGPORollback::Stats &stats) const {
		auto writeList = [&](const char *name, const auto &values) {
			j.pushArray(name);
			for (auto value : values) j.writeFloat((double)value);
			j.pop();
		};
		j.writeString("inputArrivalNote", "late lists: index = frames + 8; ms lists: 2 ms per entry, last = 18+ ms");
		j.writeFloat("inputArrivals", (double)stats.arrivals);
		j.writeFloat("inputArrivalLateAvg", stats.arrivals ? (double)stats.arrivalLateSum / (double)stats.arrivals : 0.0);
		writeList("inputArrivalLate", stats.arrivalLate);
		writeList("correctionLate", stats.correctionLate);
		writeList("correctionRootGap", stats.correctionRootGap);
		j.writeFloat("inputTakeInPhaseAvgMs", inputTakeInPhase_.count ? inputTakeInPhase_.sumMs / inputTakeInPhase_.count : 0.0);
		writeList("inputTakeInPhaseMs", inputTakeInPhase_.buckets);
		j.writeFloat("relayInboxWaitAvgMs", relayInboxWait_.count ? relayInboxWait_.sumMs / relayInboxWait_.count : 0.0);
		j.writeFloat("relayInboxWaitMaxMs", relayInboxWait_.maxMs);
		writeList("relayInboxWaitMs", relayInboxWait_.buckets);
	}
	bool DrainWarmupInbox() {
		if (!inboxToken_) return true;
		const auto status = __NetAdhocTekkenInputInboxStatus();
		if (status.token != inboxToken_ || !status.active || status.fault != OnlineInbox::Fault::None) {
			continuousInboxFailure_ = status;
			inboxFailureSampleValid_ = __NetAdhocTekkenInputFailure(inboxToken_, &inboxFailureSample_);
			return Fail("Owned 1F warmup inbox changed or faulted");
		}
		// The native game has already received these packets. Before activation,
		// its real input ring remains the authority; startup seeds read that ring.
		// Retire observer copies rather than filling an undrained host inbox.
		OnlineInbox::Packet packet;
		while (__NetAdhocPopTekkenInput(inboxToken_, &packet)) ++delayWarmupPackets_;
		const auto after = __NetAdhocTekkenInputInboxStatus();
		if (after.token != inboxToken_ || !after.active || after.fault != OnlineInbox::Fault::None) {
			continuousInboxFailure_ = after;
			inboxFailureSampleValid_ = __NetAdhocTekkenInputFailure(inboxToken_, &inboxFailureSample_);
			return Fail("Owned 1F warmup inbox changed while retiring observer copies");
		}
		return true;
	}
	bool AdmitContinuousFrame(Tekken6Rollback::ReadinessCut cut) {
		if (!prepared_.replay && !Tekken6Rollback::HasNativeRemoteBudget(cut, RemoteLag())) { HoldNativeUpdate(cut); return true; }
		const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		const u32 sequence = first_ + (u32)prepared_.frame;
		if (prepared_.replay) {
			using Admission = Tekken6Rollback::AdmissionHistory<32>;
			const auto strictAdmission = continuousAdmissions_.Inspect(sequence, history.effectPosition, history.controllerPosition);
			const auto expected = continuousAdmissions_.Recorded(sequence);
			const bool timedProfile = oneFrameRequested_ && delayConfigReady_ && history.replaying && !history.failed;
			const auto admission = timedProfile ? continuousAdmissions_.InspectTimed(sequence, history.effectPosition,
				history.controllerPosition, CoreTiming::GetTicks(currentMIPS),
				{history.lastReplayedSamplePosition, history.lastReplayedSampleTicks, history.lastReplayedSampleValid,
				history.nextReplayedSampleTicks, history.nextReplayedSampleValid}) : strictAdmission;
			if (strictAdmission == Admission::Result::Wait && admission == Admission::Result::Ready) ++earlyTimedAdmissions_;
			if (strictAdmission == Admission::Result::Passed && admission == Admission::Result::Ready) {
				++timedAdmissions_[continuousReference_ ? 1 : 0];
				timedAdmissionProof_[timedAdmissionProofCount_++ % timedAdmissionProof_.size()] = {sequence,
					history.effectPosition, history.controllerPosition, expected.controls, expected.ticks,
					CoreTiming::GetTicks(currentMIPS), history.lastReplayedSamplePosition, history.lastReplayedSampleTicks,
					continuousReference_ ? 1U : 0U};
			}
			// Host-only last-poll evidence. Never used to authorize or delay admission.
			replayAdmissionTrace_[replayAdmissionTraceCount_++ % replayAdmissionTrace_.size()] = {sequence,
				history.effectPosition, history.controllerPosition, CoreTiming::GetTicks(currentMIPS),
				expected.sequence, expected.effects, expected.controls, expected.ticks, expected.valid ? 1U : 0U, (u32)admission,
				history.lastReplayedSamplePosition, history.lastReplayedSampleTicks, history.lastReplayedSampleValid ? 1U : 0U};
			if (admission == Admission::Result::Missing || admission == Admission::Result::Passed) {
				admissionFailureObserved_ = true; admissionFailureReference_ = continuousReference_;
				admissionFailureResult_ = (u32)admission; admissionFailureSequence_ = sequence;
				admissionFailureMark_ = continuousAdmissions_.Recorded(sequence);
				admissionFailureActual_ = {history.effectPosition, history.controllerPosition};
				admissionFailureTicks_ = CoreTiming::GetTicks(currentMIPS);
				return Fail("Continuous replay passed or lost its retained native admission point");
			}
			if (admission == Admission::Result::Wait) { HoldNativeUpdate(cut); return true; }
			if (!continuousAdmissionRebase_.Observe(continuousReference_, {sequence, history.effectPosition,
				history.controllerPosition, true, CoreTiming::GetTicks(currentMIPS)}))
				return Fail("Corrected admission trace changed before correction completion");
			if (!continuousReference_) continuousReplayInputs_[(u32)prepared_.frame % continuousReplayInputs_.size()] = {prepared_.frame, prepared_.inputs};
		} else {
			continuousAdmissions_.Record(sequence, history.effectPosition, history.controllerPosition, CoreTiming::GetTicks(currentMIPS));
		}
		if (prepared_.replay && nativeSampleLead_ && ggpo_) {
			const u32 dly = (u32)std::max(1, ggpo_->GetStats().localDelayFrames);
			const u32 sample = Tekken6Rollback::NativeSampleForUpdate(cut.slots[0].sequence, dly, nativeSampleLead_);
			const u32 dist = cut.slots[localSlot_ - 1].producer - sample;
			if (dist == 0 || dist > 300) { HoldNativeUpdate(cut); return true; }
		}
		if (!ApplyPair(cut, prepared_.inputs)) return Fail("Continuous native admission could not stage its prepared input pair");
		if (!prepared_.replay && !cut.slots[2 - localSlot_].present) ++missingNativeUpdates_;
		if (!cut.nativeReady) { currentMIPS->r[MIPS_REG_V0] = 1; ++waitBypasses_; }
		continuousAdmitted_ = true;
		return true;
	}
	bool ContinueContinuousReference(Tekken6Rollback::ReadinessCut cut) {
		if (framePending_) {
			if (cut.slots[0].sequence - first_ == (u32)prepared_.frame) {
				if (!continuousAdmitted_) return AdmitContinuousFrame(cut);
				ReadyNativeHead(&cut); return true;
			}
			if (!continuousAdmitted_ || cut.slots[0].sequence - first_ != (u32)prepared_.frame + 1 || shadowTransaction_.active)
				return Fail("Continuous literal reference did not advance exactly one native update");
			if (simulationTicket_) { HoldNativeUpdate(cut); return true; }
			framePending_ = false; continuousAdmitted_ = false; ++continuousReferenceFrame_;
		}
		if (continuousReferenceFrame_ == continuousHeadFrame_) {
			if (!HistoryCaughtUp()) {
				if (automatic_ && oneFrameRequested_ && !SaveState::ArmPdpRollbackControllerTailAtInputCut(timeline_, first_ + continuousHeadFrame_, localSlot_, &error_))
					return Fail("Continuous reference could not arm its bounded controller head: " + error_);
				HoldNativeUpdate(cut); return true;
			}
			RecordReplayCost(4);
			const auto actual = MeasuredFingerprint(&expected_);
			ramMatched_ = actual.ramMatched;
			registersMatched_ = actual.registers == expected_.registers;
			ticksMatched_ = actual.ticks == expected_.ticks && actual.us == expected_.us;
			referenceRuntime_ = actual.runtime;
			runtimeMatched_ = actual.runtimeValid && expected_.runtimeValid &&
				actual.runtime.thread == expected_.runtime.thread && actual.runtime.ticks == expected_.runtime.ticks &&
				actual.runtime.timeUs == expected_.runtime.timeUs && actual.runtime.lastSwitchUs == expected_.runtime.lastSwitchUs;
			if (!ramMatched_ || !registersMatched_ || !ticksMatched_ || !runtimeMatched_) {
				differentWords_ = actual.differentWords;
				differences_ = actual.differences;
				return Fail("Continuous GGPO correction disagreed with its independent literal-input replay");
			}
			u32 rebased = 0;
			if (!continuousAdmissionRebase_.Commit(&continuousAdmissions_, true, &rebased))
				return Fail("Replacement checkpoint admissions disagreed with their verified reference");
			continuousAdmissionRebases_ += rebased;
			if (!SaveState::FinishPdpRollbackTimelineAtInputCut(timeline_, first_ + continuousHeadFrame_, localSlot_, &error_))
				return Fail("Continuous verified reference could not return to live I/O: " + error_);
			// The wait pacer did not run during either replay. Do not charge their
			// wall time to the next live wait at this unchanged input sequence.
			nativePollPacer_.RebaseAfterReplay(); ++nativePollReplayRebases_;
			referenceTiming_.Add(referenceStartedWall_);
			++continuousReferences_; ++continuousReturns_; continuousReference_ = false;
			return true;
		}
		const auto &pair = continuousReplayInputs_[(u32)continuousReferenceFrame_ % continuousReplayInputs_.size()];
		if (pair.frame != continuousReferenceFrame_) return Fail("Continuous literal reference lost its bounded input pair");
		prepared_.frame = pair.frame; prepared_.inputs = pair.inputs; prepared_.replay = true;
		framePending_ = true; continuousAdmitted_ = false;
		return AdmitContinuousFrame(cut);
	}
	// Bounded read-only evidence; these words never authorize a transition.
	static bool ReadRoundGlobals(std::array<u32, 32> *words) {
		constexpr std::array<u32, 2> starts{0x08C140A0, 0x08C00E30};
		for (size_t block = 0; block < starts.size(); ++block) {
			if (!Memory::IsValidRange(starts[block], 64)) return false;
			for (u32 i = 0; i < 16; ++i)
				(*words)[block * 16 + i] = Memory::ReadUnchecked_U32(starts[block] + i * 4);
		}
		return true;
	}
	void RecordPeerAuditSample() {
		// R20: Skip expensive 9.4 KB hex formatting during normal release play.
		if (automatic_ && !verifyContinuousCorrections_ && !auditOnly_) return;
		const u32 sequence = first_ + (u32)prepared_.frame;
		// The native wire sequence identifies the consumed input pair even when
		// local rollback sessions begin at different points in the same fight.
		if (prepared_.frame < 0 || sequence % 30 != 0) return;
		if (!Memory::IsValidRange(0x08C07860, 2 * 0x930)) { ++peerAuditRejected_; return; }
		auto &sample = peerAudit_[(sequence / 30) % peerAudit_.size()];
		if (sample.frame >= 0 && sample.sequence == sequence) ++peerAuditRevisions_;
		sample.frame = prepared_.frame;
		sample.sequence = sequence;
		sample.roundGlobalsValid = ReadRoundGlobals(&sample.roundGlobals);
		for (size_t slot = 0; slot < 2; ++slot) {
			// Only wire-carried words: local records additionally contain analog data.
			for (size_t word = 0; word < 6; ++word)
				sample.inputs[slot][word] = Tekken6Rollback::ReadWord(prepared_.inputs[slot].data() + 4 * word);
			sample.inputs[slot][6] = Tekken6Rollback::ReadWord(prepared_.inputs[slot].data() + 72);
		}
		memcpy(sample.fighters.data(), Memory::GetPointerUnchecked(0x08C07860), sample.fighters.size());
		// Reports are emitted repeatedly while the bounded audit ring is live. Cache
		// the two bounded fighter strings when a sample is recorded so report writes
		// do not reformat 32 * 2 * 0x930 bytes on every update.
		for (size_t slot = 0; slot < 2; ++slot)
			DataToHexString(sample.fighters.data() + slot * 0x930, 0x930, &sample.fighterHex[slot], false);
	}
	// Host-only diagnostic: how much this side's player pressed this round.
	// Words 0 and 3 of the consumed record are the held buttons/directions
	// (the same pair hold-last prediction keeps). The peer's report has its own.
	void NoteLocalInputActivity() {
		if (Replaying() || prepared_.replay || prepared_.frame < 0 || (localSlot_ != 1 && localSlot_ != 2)) return;
		const uint8_t *record = prepared_.inputs[localSlot_ - 1].data();
		const u32 held[2] = { Tekken6Rollback::ReadWord(record), Tekken6Rollback::ReadWord(record + 12) };
		++localInputFrames_;
		if (held[0] | held[1]) ++localInputActiveFrames_;
		if (localInputSeen_ && (held[0] != lastLocalHeld_[0] || held[1] != lastLocalHeld_[1])) ++localInputChanges_;
		lastLocalHeld_[0] = held[0]; lastLocalHeld_[1] = held[1]; localInputSeen_ = true;
	}
	void SelectRecoverySend() {
		if (!continuous_ || !timeline_ || !ggpo_ || nativeAborting_ || done_) return;
		const int addedDelay = ggpo_->GetStats().localDelayFrames;
		if (oneFrameRequested_ ? (!delayConfigReady_ || addedDelay < 1 || addedDelay > GGPORollback::MAX_RELAY_DELAY_FRAMES) : addedDelay != 0) return;
		const u32 manager = currentMIPS->r[MIPS_REG_S2], sender = currentMIPS->r[MIPS_REG_S5];
		if (!Memory::IsValidRange(manager, 112) || !Memory::IsValidRange(sender, 112) ||
			currentMIPS->r[MIPS_REG_RA] != RECOVERY_SEND_PC) return;
		ReadinessCut cut;
		if (!InspectReadinessWithRemoteLag("ULUS10466", Memory::g_MemorySize,
			{READINESS_PC, manager, Memory::ReadUnchecked_U32(manager + 12)}, Reader{}, RemoteLag(), &cut) ||
			cut.localSlot != localSlot_ || currentMIPS->r[MIPS_REG_S1] != localSlot_) return;
		const u32 local = localSlot_ - 1;
		NativeRecoverySendPlan plan;
		// Round-end sweep inputs are guest state only (phase, guest time) so a
		// replayed poll selects the same batch as the live one.
		const bool postFight = automatic_ && RoundDrainEnabled() && Memory::ReadUnchecked_U32(0x08C140B4) == 5;
		const u64 ticks = CoreTiming::GetTicks(currentMIPS);
		const u32 sweep = postFight ? (u32)(ticks / 40000000) % 4 + 1 : 0;
		if (!PlanNativeRecoverySend(cut, currentMIPS->r[MIPS_REG_V0],
			Memory::ReadUnchecked_U32(manager + 104 + 4 * local), Memory::ReadUnchecked_U32(sender + 104), &plan,
			addedDelay - (int)nativeSampleLead_, continuousPredictionLimit_, nativeSampleLead_,
			sweep)) return;
		const u32 flags = Memory::ReadUnchecked_U32(manager + 60 + 16 * local);
		// All selected records must still be real, present ring generations.
		for (u32 i = 0; i < 8; ++i)
			if (!(Memory::ReadUnchecked_U8(flags + (plan.cursor + i) % 300) & 1)) return;
		// The native writer marks each selected record sent and advances this
		// cursor normally. Guest RAM retains the recovery position across rewind.
		Memory::WriteUnchecked_U32(plan.cursor, manager + 104 + 4 * local);
		currentMIPS->r[MIPS_REG_V0] = plan.pending;
		++recoverySendSelections_;
		if (sweep && !Replaying()) ++roundPostludeSweeps_;
	}
	// Host-only startup evidence. Retain the last native input/scene boundaries
	// through the negotiated hold; never change guest state or authorize startup.
	void RecordRoundTransition() {
		if ((!automatic_ && !auditOnly_) || done_ || !currentMIPS ||
			!Memory::IsValidRange(0x08C140B0, 12)) return;
		const u32 phase = Memory::ReadUnchecked_U32(0x08C140B4);
		const u32 next = Memory::ReadUnchecked_U32(0x08C140B8);
		if (!roundTransitions_.empty() && roundTransitions_.back()[3] == phase && roundTransitions_.back()[4] == next) return;
		const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112) || Memory::ReadUnchecked_U32(manager + 16) != 1 ||
			!Memory::IsValidRange(0x08C07860, 2 * 0x930) || roundTransitions_.size() >= 32) return;
		roundTransitions_.push_back({Memory::ReadUnchecked_U32(manager + 96),
			Memory::ReadUnchecked_U32(manager + 100), Memory::ReadUnchecked_U32(0x08C140B0), phase, next,
			Memory::ReadUnchecked_U32(0x08C00E54), Memory::ReadUnchecked_U32(0x08C07CA0),
			Memory::ReadUnchecked_U32(0x08C085D0), simulationTicket_ ? 1U : 0U,
			framePending_ ? 1U : 0U, continuousAdmitted_ ? 1U : 0U, currentMIPS->r[MIPS_REG_RA]});
	}
	void RecordStartupScene(u32 event) {
		if (!automatic_ || timeline_ || done_ || !currentMIPS ||
			!Memory::IsValidRange(INPUT_MANAGER_POINTER, 4) ||
			!Memory::IsValidRange(0x08C07860, 2 * 0x930)) return;
		const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112) || Memory::ReadUnchecked_U32(manager + 8) != 1 ||
			Memory::ReadUnchecked_U32(manager + 16) != 1) return;
		std::array<u32, 48> row{event, Memory::ReadUnchecked_U32(manager + 96),
			Memory::ReadUnchecked_U32(manager + 100), Memory::ReadUnchecked_U32(0x08C07860 + 0x440),
			Memory::ReadUnchecked_U32(0x08C08190 + 0x440), Memory::ReadUnchecked_U32(0x08C07860 + 0xC4),
			Memory::ReadUnchecked_U32(0x08C08190 + 0xC4), currentMIPS->pc, currentMIPS->r[MIPS_REG_RA],
			currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0], relayOriginHeld_ ? 1U : 0U,
			Memory::ReadUnchecked_U32(manager + 12), Memory::ReadUnchecked_U32(manager + 20),
			(u32)__KernelGetCurThread(), currentMIPS->r[MIPS_REG_S0]};
		std::array<u32, 32> globals{};
		if (ReadRoundGlobals(&globals)) std::copy(globals.begin(), globals.end(), row.begin() + 16);
		if (startupSceneCount_ && startupScene_[(startupSceneCount_ - 1) % startupScene_.size()] == row) return;
		startupScene_[startupSceneCount_++ % startupScene_.size()] = row;
	}
	void RecordSceneOrder(u32 event) {
		if (!continuous_ || !timeline_) return;
		// R20: Skip diagnostic scene-order recording during normal release play.
		if (automatic_ && !verifyContinuousCorrections_ && !auditOnly_) return;
		const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112)) return;
		if (history.replaying) {
			const std::array<u64, 16> row{event, Memory::ReadUnchecked_U32(manager + 96), Memory::ReadUnchecked_U32(manager + 100),
				(u32)prepared_.frame, simulationTicket_ ? 1U : 0U, Memory::ReadUnchecked_U32(manager + 12),
				shadowTransaction_.active ? 1U : 0U, framePending_ ? 1U : 0U, currentMIPS->pc, currentMIPS->r[MIPS_REG_RA],
				continuousReference_ ? 1U : 0U, ggpo_ ? (u32)ggpo_->GetStats().frame : 0U, CoreTiming::GetTicks(currentMIPS),
				history.effectPosition, history.controllerPosition, history.controllerEnd};
			bool same = replayProgressCount_ != 0;
			if (same) {
				const auto &previous = replayProgress_[(replayProgressCount_ - 1) % replayProgress_.size()];
				for (size_t i = 0; i < row.size(); ++i) if (i != 12 && i != 13 && row[i] != previous[i]) same = false;
			}
			if (!same) replayProgress_[replayProgressCount_++ % replayProgress_.size()] = row;
		}
		if (!sceneOrderArmed_ || history.replaying || sceneOrder_.size() >= 256) return;
		const u32 sequence = Memory::ReadUnchecked_U32(manager + 96);
		const u32 ready = Memory::ReadUnchecked_U32(manager + 12);
		// Collapse repeated polls, retaining changes in readiness or sequence.
		if (!sceneOrder_.empty() && event == 1 && sceneOrder_.back()[0] == event &&
			sceneOrder_.back()[1] == sequence && sceneOrder_.back()[5] == ready) return;
		sceneOrder_.push_back({event, sequence, Memory::ReadUnchecked_U32(manager + 100),
			(u32)prepared_.frame, simulationTicket_ ? 1U : 0U, ready,
			Memory::ReadUnchecked_U32(manager + 88), Memory::ReadUnchecked_U32(manager + 92),
			currentMIPS->pc, currentMIPS->r[MIPS_REG_RA], shadowTransaction_.active ? 1U : 0U});
	}
	void RecordRoundHandover(u32 event) {
		for (u32 i = 0; i < roundHandoverCount_; ++i) if (roundHandoverTimes_[i][0] == event) return;
		if (roundHandoverCount_ == roundHandoverTimes_.size()) return;
		const auto utc = std::chrono::system_clock::now().time_since_epoch();
		roundHandoverTimes_[roundHandoverCount_++] = {event, (u64)(time_now_d() * 1000000.0),
			(u64)std::chrono::duration_cast<std::chrono::milliseconds>(utc).count(), CoreTiming::GetTicks(currentMIPS)};
	}
	void CaptureRoundContinuationFailure() {
		if (!inheritedRound_) return;
		const u32 manager = Memory::IsValidRange(INPUT_MANAGER_POINTER, 4) ? Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER) : 0;
		const bool readable = Memory::IsValidRange(manager, 112);
		roundContinuationFailure_ = {inheritedRound_->plan.roundEpoch, (u32)__NetAdhocTekkenRoundWireStats()[0],
			inheritedRound_->manager, manager, inheritedRound_->localSlot, readable ? 1U : 0U};
		constexpr std::array<u32, 10> offsets{8, 12, 16, 20, 88, 92, 96, 100, 104, 108};
		if (readable) for (size_t i = 0; i < offsets.size(); ++i)
			roundContinuationFailure_[6 + i] = Memory::ReadUnchecked_U32(manager + offsets[i]);
		roundContinuationFailure_[16] = currentMIPS->pc;
		roundContinuationFailure_[17] = currentMIPS->r[MIPS_REG_RA];
		roundContinuationFailure_[18] = currentMIPS->r[MIPS_REG_SP];
		roundContinuationFailure_[19] = __KernelGetCurThread();
		roundContinuationFailureTicks_ = CoreTiming::GetTicks(currentMIPS);
	}
	bool RoundContinuationManagerValid() const {
		return inheritedRound_ && inheritedRound_->plan.roundEpoch &&
			inheritedRound_->localSlot >= 1 && inheritedRound_->localSlot <= 2 &&
			Memory::IsValidRange(INPUT_MANAGER_POINTER, 4) &&
			Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER) == inheritedRound_->manager &&
			Memory::IsValidRange(inheritedRound_->manager, 112) &&
			Memory::ReadUnchecked_U32(inheritedRound_->manager + 8) == 1 &&
			Memory::ReadUnchecked_U32(inheritedRound_->manager + 20) == inheritedRound_->localSlot;
	}
	// v0.6: the game itself left online play between rounds (the opponent
	// dropped as the round ended). v0.4 stopped emulation here (a crash back to
	// the menu). This round has no rollback state yet (no timeline, no GGPO, no
	// agreed delay, nothing held or staged), so the game is already running its
	// own state: let it handle the disconnect. Rollback re-arms once offline.
	bool HandOfflineRoundToGame() {
		if (!automatic_ || !continuous_ || timeline_ || ggpo_ || delayConfigReady_ || relayOriginHeld_ || framePending_ ||
			simulationTicket_ || warmupScene_.Pending() || shadowTransaction_.active || continuousReference_ || Replaying())
			return false;
		if (!Memory::IsValidRange(INPUT_MANAGER_POINTER, 4)) return false;
		const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112) || Memory::ReadUnchecked_U32(manager + 16) != 0) return false;
		if (relayStartup_ && inboxToken_) {
			GGPORollback::RelayHandshakeMessage::Packet cancel;
			if (relayStartup_->CancelPacket(&cancel)) __NetAdhocSendTekkenRollbackControl(inboxToken_, cancel.data(), cancel.size());
		}
		if (inboxToken_) { __NetAdhocStopTekkenInputInbox(inboxToken_); inboxToken_ = 0; }
		if (shadowArena_) {
			if (!userMemory.Free(shadowArena_)) return false;
			shadowArena_ = 0;
		}
		RemoveBreakpoint();
		done_ = released_ = true; nativeAbortExitedOnline_ = true;
		phase_ = "native-aborted";
		cleanupError_ = "Game went offline between rounds; match handed to the game";
		++offlineRoundHandoffs_;
		WriteReport();
		if (Core_IsStepping()) Resume();
		return true;
	}
	bool RoundContinuationValid() const {
		return RoundContinuationManagerValid() &&
			__NetAdhocTekkenRoundWireStats()[0] == inheritedRound_->plan.roundEpoch &&
			Memory::ReadUnchecked_U32(inheritedRound_->manager + 16) == 1;
	}
	bool ObserveInitialWarmup() const {
		return automatic_ && warmed_ && !inheritedRound_ && !timeline_ && !relayOriginHeld_ && !roundRetired_ && !done_;
	}
	bool WarmupSceneEnabled() const {
		// Initial observation is passive until matching offers select this cut.
		// Only the preceding consumed input may finish before the origin is held.
		GGPORollback::DelayStartPlan plan;
		const u32 manager = Memory::IsValidRange(INPUT_MANAGER_POINTER, 4) ? Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER) : 0;
		const bool agreedOrigin = ObserveInitialWarmup() && initialWarmupObservationValid_ && relayStartup_ && relayStartup_->Plan(&plan) &&
			Memory::IsValidRange(manager, 112) && Memory::ReadUnchecked_U32(manager + 96) == plan.firstSequence &&
			Memory::ReadUnchecked_U32(manager + 100) == plan.firstSequence;
		const bool agreedRound = inheritedRound_ && RoundContinuationValid();
		return automatic_ && warmed_ && (agreedOrigin || agreedRound || (g_Config.bTekken6RollbackRoundResumeProbe && IsOwnedResearchServer())) &&
			!timeline_ && !relayOriginHeld_ && !roundRetired_ && !done_;
	}
	void RecordWarmupConsumption() {
		const bool gated = WarmupSceneEnabled();
		if (!gated && !ObserveInitialWarmup()) return;
		const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112) || currentMIPS->r[MIPS_REG_S0] != manager ||
			Memory::ReadUnchecked_U32(manager + 8) != 1 || Memory::ReadUnchecked_U32(manager + 16) != 1) return;
		const u32 sequence = Memory::ReadUnchecked_U32(manager + 96);
		if (sequence != Memory::ReadUnchecked_U32(manager + 100) || !warmupScene_.Consumed(manager, sequence)) {
			initialWarmupObservationValid_ = false;
			if (gated) { Fail("Native warmup consumed another input before completing its scene"); Core_Stop(); }
		}
	}
	void ReadyConsumedScene() {
		const bool syncMonitor = currentMIPS->pc == SYNC_SCENE_READY_PC;
		if (syncMonitor) ++syncMonitorVisits_;
		if (WarmupSceneEnabled() && warmupScene_.Pending()) {
			const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
			if (!Memory::IsValidRange(manager, 112) || currentMIPS->r[MIPS_REG_A0] != manager ||
				!warmupScene_.Matches(manager, Memory::ReadUnchecked_U32(manager + 96)) ||
				Memory::ReadUnchecked_U32(manager + 96) != Memory::ReadUnchecked_U32(manager + 100) || currentMIPS->r[MIPS_REG_V0] > 1) {
				Fail("Native warmup scene readiness lost its consumed input pair"); Core_Stop(); return;
			}
			if (!currentMIPS->r[MIPS_REG_V0]) { currentMIPS->r[MIPS_REG_V0] = 1; ++warmupReadyBypasses_; }
			return;
		}
		if (!timeline_ || nativeAborting_ || done_ || !simulationTicket_ ||
			!framePending_ || !continuousAdmitted_ || shadowTransaction_.active) return;
		const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
		const u32 next = first_ + (u32)prepared_.frame + 1;
		if (!InspectConsumedSceneReadiness({currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]},
			manager, localSlot_, next, Reader{})) {
			Fail("Consumed scene readiness lost its input identity"); Core_Stop(); return;
		}
		RecordSceneOrder(4);
		// This caller tests the next queue entry after consuming the current pair.
		// Only its branch result changes; the input manager's cached ready bit
		// continues to guard subsequent input consumption.
		if (!currentMIPS->r[MIPS_REG_V0]) {
			currentMIPS->r[MIPS_REG_V0] = 1;
			if (syncMonitor) ++syncMonitorOwnedScenes_;
			else ++consumedSceneReadyBypasses_;
		}
	}
	void GateSimulationUpdate() {
		if (nativeAborting_ || done_ || roundRetired_) return;
		const bool gatedWarmup = WarmupSceneEnabled();
		if ((gatedWarmup || ObserveInitialWarmup()) && currentMIPS->r[MIPS_REG_RA] == SIMULATION_CALLERS[2]) {
			const u32 manager = Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER);
			if (!Memory::IsValidRange(manager, 112) || currentMIPS->r[MIPS_REG_A0] > 1 ||
				Memory::ReadUnchecked_U32(manager + 16) != 1 ||
				Memory::ReadUnchecked_U32(manager + 96) != Memory::ReadUnchecked_U32(manager + 100)) {
				initialWarmupObservationValid_ = false;
				if (gatedWarmup) { Fail("Native warmup scene lost its online manager"); Core_Stop(); }
				return;
			}
			if (warmupScene_.Pending()) {
				if (!warmupScene_.Complete(manager, Memory::ReadUnchecked_U32(manager + 96))) {
					initialWarmupObservationValid_ = false;
					if (gatedWarmup) { Fail("Native warmup scene did not match its consumed input"); Core_Stop(); }
					return;
				}
				if (gatedWarmup) ++warmupScenesAdmitted_;
				return;
			}
			if (!gatedWarmup) return;
			currentMIPS->r[MIPS_REG_V0] = 0; currentMIPS->pc = SIMULATION_CALLERS[2]; ++warmupScenesDeferred_; return;
		}
		if (automatic_ && relayOriginHeld_ && !timeline_) {
			// The same online task completed the preceding scene before entering
			// its held readiness cut. Further calls would advance physics without
			// consuming another input pair, even with A0=0.
			if (currentMIPS->r[MIPS_REG_RA] != SIMULATION_CALLERS[2] || currentMIPS->r[MIPS_REG_A0] > 1 ||
				!RelaySceneHoldValid()) {
				Fail("Relay rollback scene hold lost its verified caller or input boundary"); Core_Stop(); return;
			}
			currentMIPS->r[MIPS_REG_V0] = 0;
			currentMIPS->pc = SIMULATION_CALLERS[2];
			++relayHeldSceneDeferrals_; return;
		}
		if (!timeline_) return;
		RecordSceneOrder(3);
		const u32 requested = currentMIPS->r[MIPS_REG_A0];
		const u32 caller = currentMIPS->r[MIPS_REG_RA];
		if (requested > 1 || (std::find(SIMULATION_CALLERS.begin(), SIMULATION_CALLERS.end(), caller) == SIMULATION_CALLERS.end())) {
			Fail("Unsupported native simulation caller or update argument"); Core_Stop(); return;
		}
		if (!requested) ++simulationZeroArguments_;
		// These pinned callers discard V0. Defer the whole scene update until
		// one staged input pair owns it; native polling continues in other tasks.
		// A0=0 is not a wait in online mode: it rejoins the same physics path.
		if (!simulationTicket_) {
			currentMIPS->r[MIPS_REG_V0] = 0;
			currentMIPS->pc = caller;
			++simulationDeferred_; return;
		}
		simulationTicket_ = false;
		++simulationAdmitted_;
		++simulationLiveReplay_[Replaying() ? 1 : 0];
	}
	void ObserveFighterClockWriter() {
		// S5 is the fighter's nested structure at +0x3D4; +0x6C is +0x440.
		// Observe before the load/increment/store sequence, without changing it.
		const u32 fighter = currentMIPS->r[MIPS_REG_S4];
		if ((fighter != 0x08C07860 && fighter != 0x08C08190) ||
			currentMIPS->r[MIPS_REG_S5] != fighter + 0x3D4 ||
			!Memory::IsValidRange(fighter, 0x930)) return;
		if ((!auditOnly_ && !timeline_) || (auditOnly_ && phase_ != "observing")) return;
		const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
		if (!Memory::IsValidRange(manager, 112)) return;
		const bool replaying = Replaying();
		++fighterWriterVisits_[replaying ? 1 : 0];
		// Retain the first live visits after an explicit input hold, and ordinary
		// baseline visits, so replay traffic cannot consume the diagnostic budget.
		if (!replaying && (auditOnly_ || nativeWaitClamps_ != writerLastClamp_) && fighterWriterSamples_.size() < 128) {
			fighterWriterSamples_.push_back({Memory::ReadUnchecked_U32(manager + 96),
				Memory::ReadUnchecked_U32(manager + 100), fighter,
				Memory::ReadUnchecked_U32(fighter + 0x440),
				Memory::ReadUnchecked_U32(manager + 12), nativeWaitClamps_});
			writerLastClamp_ = nativeWaitClamps_;
		}
	}
	void ObserveFighterWait(const Tekken6Rollback::ReadinessCut &cut) {
		if (!Memory::IsValidRange(0x08C07860, 2 * 0x930)) { ++peerAuditRejected_; return; }
		std::array<u32, 2> clocks;
		for (u32 slot = 0; slot < 2; ++slot) clocks[slot] = Memory::ReadUnchecked_U32(0x08C07860 + 0x930 * slot + 0x440);
		if (waitAuditValid_ && waitAuditSequence_ == cut.slots[0].sequence && clocks != waitAuditClocks_) {
			++sameSequenceClockChanges_;
			if (sameSequenceClockChanges_ == 1)
				firstWaitClockChange_ = {cut.slots[0].sequence, waitAuditClocks_[0], clocks[0], waitAuditClocks_[1], clocks[1]};
		}
		waitAuditValid_ = true; waitAuditSequence_ = cut.slots[0].sequence; waitAuditClocks_ = clocks;
	}
	bool RejectNativeAudit(const std::string &error) {
		++peerAuditRejected_; error_ = error; phase_ = "failed"; done_ = true;
		RemoveBreakpoint(); WriteReport(); return true;  // Observation never changes native wait/error handling.
	}
	// 2026-11-12 15:06: the opponent quit mid-round; this side waited, Tekken
	// noticed the disconnect itself and began its own online reset, and the
	// fence below stopped emulation (back to the PPSSPP menu). When the
	// opponent is gone, the match is over anyway: close rollback's history and
	// let Tekken run its own disconnect handling, as the opponent-gone
	// watchdog does after GoneSeconds.
	bool HandResetToGameAfterDisconnect() {
		if (!automatic_ || !continuous_ || phase_ != "continuous" || roundRetired_ || Replaying() ||
			continuousReference_ || shadowTransaction_.active) return false;
		const bool silent = opponentGone_.SilentSeconds(time_now_d()) >= RESET_DISCONNECT_SILENT_SECONDS;
		if (!silent && !PeerRetired()) return false;
		++nativeResetDisconnectHandoffs_;
		Fail(NATIVE_RESET_DISCONNECT_ERROR);
		if (nativeAborting_ || phase_ == "native-aborted" || phase_ == "native-aborting") return true;
		// The handoff was refused (unsafe history): keep the original stop guard.
		failureRequiresStop_ = true; WriteReport(); Core_Stop();
		return true;
	}
	void StopResetFence(const std::string &reason) {
		Fail(reason);
		// If Fail() already handed the match end back to Tekken 6 cleanly,
		// stay inside Tekken's menu/lobby instead of calling Core_Stop().
		if (automatic_ && g_Config.bRollbackEndMatchOnFailure &&
			(phase_ == "match-ended" || nativeAborting_ || phase_ == "native-aborted" || phase_ == "native-aborting")) {
			WriteReport();
			return;
		}
		failureRequiresStop_ = true; WriteReport(); Core_Stop();
	}
	bool ReplayTerminalPoll() {
		ReadinessCut cut;
		if (!InspectReadinessWithRemoteLag("ULUS10466", Memory::g_MemorySize,
			{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]}, Reader{}, RemoteLag(), &cut) ||
			cut.manager != resetBefore_.manager || cut.localSlot != resetBefore_.localSlot ||
			cut.slots[0].sequence != resetBefore_.sequence[0] || cut.slots[1].sequence != resetBefore_.sequence[1])
			return Fail("Terminal replay left its saved zero-input readiness sequence");
		const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		const std::array<u64, 4> marks{history.effectPosition, history.controllerPosition,
			terminalPolls_.ExpectedEffects(), terminalPolls_.ExpectedControls()};
		if (!terminalPolls_.ReplayPoll(cut.slots[0].sequence, history.effectPosition, history.controllerPosition)) {
			terminalMismatchMarks_ = marks;
			return Fail("Terminal readiness hold did not match its recorded I/O positions");
		}
		HoldNativeUpdate(cut); return true;
	}
	void FinishTerminalReplay(const InputResetCut &cut) {
		const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		if (cut.kind != InputResetKind::OnlineSetup || cut.manager != resetBefore_.manager ||
			cut.localSlot != resetBefore_.localSlot || cut.modeBefore != resetBefore_.modeBefore ||
			cut.modeAfter != resetBefore_.modeAfter || cut.sequence != resetBefore_.sequence || !terminalPolls_.Complete() ||
			history.effectPosition != terminalEffectHead_ || history.controllerPosition != terminalControlHead_ ||
			history.controllerPosition != history.controllerEnd) {
			StopResetFence("Terminal reset replay did not reach its complete recorded boundary"); return;
		}
		const auto actual = Fingerprint();
		terminalRamMatched_ = actual.ram == terminalExpected_.ram;
		terminalRegistersMatched_ = actual.registers == terminalExpected_.registers;
		terminalTicksMatched_ = actual.ticks == terminalExpected_.ticks && actual.us == terminalExpected_.us;
		for (size_t offset = 0; offset < actual.ram.size(); offset += 4) {
			const u32 before = ReadWord(terminalExpected_.ram.data() + offset), after = ReadWord(actual.ram.data() + offset);
			if (before != after) {
				++terminalDifferentWords_;
				if (terminalDifferences_.size() < 16) terminalDifferences_.push_back({0x08800000 + (u32)offset, before, after});
			}
		}
		if (!terminalRamMatched_ || !terminalRegistersMatched_ || !terminalTicksMatched_) {
			StopResetFence("Terminal reset replay disagreed with its complete recorded machine head"); return;
		}
		if (!SaveState::FinishPdpRollbackTimelineReplay(timeline_, &error_)) {
			StopResetFence("Terminal reset replay could not return to its exact live I/O head: " + error_); return;
		}
		terminalReplayActive_ = false; terminalReplayVerified_ = true;
		StopResetFence("Terminal reset tail verified; shared wire epoch is still fenced");
	}
	void FenceDirectInputReset() {
		// Unknown/direct reset routes must remain fenced even when they do not
		// pass the earlier mode setter. Never resume them on old queue evidence.
		InputResetCut cut;
		resetFencePC_ = currentMIPS->pc; resetFenceObserved_ = true;
		resetFenceValid_ = InspectInputReset(g_paramSFO.GetDiscID(), Memory::g_MemorySize,
			{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_RA]}, Reader{}, &cut) &&
			cut.manager == continuousManager_ && cut.localSlot == localSlot_;
		if (resetFenceValid_) resetBefore_ = cut;
		if (RoundResumeEnabled() && roundRetired_ && roundModeAuthorized_ && !roundDirectAuthorized_ &&
			resetFenceValid_ && cut.kind == roundNextReset_.kind &&
			cut.sequence == (cut.kind == InputResetKind::OfflineCleanup ? std::array<u32, 2>{} : roundNextReset_.sequence) &&
			cut.producer == (cut.kind == InputResetKind::OfflineCleanup ? std::array<u32, 2>{} : roundNextReset_.producer)) {
			roundDirectAuthorized_ = true; WriteReport(); return;
		}
		StopResetFence("Native reset reached its direct-call fallback barrier before queue clearing");
	}
	void FenceInputReset() {
		for (u32 i = 0; i < resetFenceRegisters_.size(); ++i) resetFenceRegisters_[i] = currentMIPS->r[i];
		const u32 sp = currentMIPS->r[MIPS_REG_SP];
		resetFenceStackValid_ = !(sp & 3) && Memory::IsValidRange(sp, sizeof(resetFenceStack_));
		if (resetFenceStackValid_) {
			for (u32 i = 0; i < resetFenceStack_.size(); ++i) resetFenceStack_[i] = Memory::ReadUnchecked_U32(sp + 4 * i);
		}
		const u32 scene = currentMIPS->r[MIPS_REG_S2];
		resetNetworkSceneValid_ = !(scene & 3) && Memory::IsValidRange(scene + 0x390, sizeof(resetNetworkScene_));
		if (resetNetworkSceneValid_) {
			for (u32 i = 0; i < resetNetworkScene_.size(); ++i) resetNetworkScene_[i] = Memory::ReadUnchecked_U32(scene + 0x390 + 4 * i);
		}
		resetFencePC_ = currentMIPS->pc;
		resetRoundGlobalsValid_ = ReadRoundGlobals(&resetRoundGlobals_);
		InputResetCut cut;
		const InputModeResetRegisters regs{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_RA], currentMIPS->r[MIPS_REG_A1]};
		if (terminalReplayActive_) {
			if (!InspectInputModeReset(g_paramSFO.GetDiscID(), Memory::g_MemorySize, regs, Reader{}, &cut))
				StopResetFence("Terminal replay encountered an unsupported reset");
			else FinishTerminalReplay(cut);
			return;
		}
		resetFenceObserved_ = true;
		resetFenceValid_ = InspectInputModeReset(g_paramSFO.GetDiscID(), Memory::g_MemorySize, regs, Reader{}, &cut) &&
			cut.modeBefore == 1 && cut.manager == continuousManager_ && cut.localSlot == localSlot_;
		if (resetFenceValid_) resetBefore_ = cut;
		if (RoundResumeEnabled() && roundRetired_) { NegotiateRoundReset(cut); return; }
		if (g_Config.bTekken6RollbackTerminalProbe && resetFenceValid_ && !Replaying()) {
			terminalTailInspected_ = true;
			const auto inbox = __NetAdhocTekkenInputInboxStatus();
			terminalTailBound_ = inboxToken_ && inbox.token == inboxToken_ && inbox.active && inbox.fault == OnlineInbox::Fault::None;
			terminalTailValid_ = terminalTailBound_ && InspectRetainedLocalTailAtModeReset(g_paramSFO.GetDiscID(), Memory::g_MemorySize,
				regs, Reader{}, continuousManager_, localSlot_, first_, (u32)g_Config.iTekken6RollbackCoreFrames, &terminalTail_);
		}
		resetFenceState_ = {framePending_ ? 1U : 0U, continuousAdmitted_ ? 1U : 0U, simulationTicket_ ? 1U : 0U,
			shadowTransaction_.active ? 1U : 0U, Replaying() ? 1U : 0U, continuousReference_ ? 1U : 0U,
			ggpo_ && ggpo_->CanRetire() ? 1U : 0U};
		if (g_Config.bTekken6RollbackTerminalProbe && resetFenceValid_ && cut.kind == InputResetKind::OnlineSetup &&
			cut.sequence[0] == cut.sequence[1] && ggpo_ && ggpo_->CanRetire() && !framePending_ &&
			!continuousAdmitted_ && !simulationTicket_ && !shadowTransaction_.active && !Replaying() && !continuousReference_) {
			terminalReplayAttempted_ = true; terminalRootCapture_ = nextCapture_;
			if (!terminalPolls_.BeginReplay(terminalRootCapture_, cut.sequence[0])) {
				StopResetFence("Terminal reset has no complete retained zero-input poll trace"); return;
			}
			terminalExpected_ = Fingerprint();
			const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
			terminalEffectHead_ = history.effectPosition; terminalControlHead_ = history.controllerPosition;
			if (!SaveState::RestorePdpRollbackTimeline(timeline_, terminalRootCapture_, &error_)) {
				StopResetFence("Terminal reset could not restore its retained readiness root: " + error_); return;
			}
			terminalReplayActive_ = true; terminalDeadline_ = time_now_d() + 10.0;
			phase_ = "terminal-replay"; WriteReport(); return;
		}
		if (resetFenceValid_ && HandResetToGameAfterDisconnect()) return;
		// Do not execute a native clear while rollback still owns the old epoch.
		// A confirmed adapter tail alone cannot authorize a new shared wire epoch.
		StopResetFence(resetFenceValid_ ? "Native reset reached the rollback epoch fence before queue clearing" :
			"Native reset fence encountered an unsupported caller or manager");
	}
	void ObserveInputReset() {
		InputResetCut cut;
		const InputResetRegisters regs{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_RA]};
		if (!InspectInputReset(g_paramSFO.GetDiscID(), Memory::g_MemorySize, regs, Reader{}, &cut)) {
			RejectNativeAudit("Native reset audit encountered an unsupported reset caller or manager"); return;
		}
		if (auditFrames_ < 600) return;  // Initial setup is not a between-round reset.
		if (resetObserved_ || cut.kind != InputResetKind::OnlineSetup || cut.localSlot != localSlot_ ||
			cut.sequence[0] != cut.sequence[1] || cut.sequence[0] < first_ + 600) {
			RejectNativeAudit("Native reset did not follow the completed online baseline"); return;
		}
		resetBefore_ = cut; resetObserved_ = true; framePending_ = false;
		phase_ = "reset-observed"; WriteReport();
	}
	bool ObserveNativeInputs(const Tekken6Rollback::ReadinessCut &cut) {
		if (resetObserved_) {
			if (cut.manager != resetBefore_.manager || cut.localSlot != resetBefore_.localSlot)
				return RejectNativeAudit("Native reset changed the input manager or local role");
			if (!resetResuming_) {
				if (cut.slots[0].sequence >= resetBefore_.sequence[0])
					return RejectNativeAudit("Native reset did not restart its consumption sequence");
				resetResumeFirst_ = cut.slots[0].sequence; resetResuming_ = true;
			}
			resetResumeFrames_ = cut.slots[0].sequence - resetResumeFirst_;
			if (resetResumeFrames_ > 120) return RejectNativeAudit("Native reset resume sequence skipped its bounded window");
			if (resetResumeFrames_ >= 60 && cut.nativeReady && cut.slots[0].present && cut.slots[1].present) {
				RemoveBreakpoint(); released_ = true; done_ = passed_ = true; phase_ = "passed"; WriteReport();
			}
			return true;
		}
		if (auditReset_ && auditFrames_ >= 600) return true;
		if (!warmed_) { warmed_ = true; warmupFirst_ = cut.slots[0].sequence; }
		if (cut.slots[0].sequence - warmupFirst_ < 120) return true;
		if (phase_ == "waiting") {
			if (!cut.nativeReady || !cut.slots[0].present || !cut.slots[1].present) return true;
			first_ = cut.slots[0].sequence; localSlot_ = cut.localSlot; phase_ = "observing";
		}
		ObserveFighterWait(cut);
		if (framePending_ && cut.slots[0].sequence != first_ + (u32)prepared_.frame) {
			if (cut.slots[0].sequence != first_ + (u32)prepared_.frame + 1)
				return RejectNativeAudit("Native baseline skipped its pending input update");
			RecordPeerAuditSample(); framePending_ = false;
			auditFrames_ = prepared_.frame + 1;
			if (auditFrames_ >= 600) {
				if (auditReset_) { auditResetDeadline_ = time_now_d() + 180.0; phase_ = "awaiting-native-reset"; WriteReport(); return true; }
				RemoveBreakpoint(); released_ = true; done_ = passed_ = true; phase_ = "passed"; WriteReport(); return true;
			}
			if (auditFrames_ % 30 == 0) WriteReport();
		}
		if (!framePending_ && cut.nativeReady && cut.slots[0].present && cut.slots[1].present) {
			prepared_.frame = (int)(cut.slots[0].sequence - first_);
			for (u32 slot = 0; slot < 2; ++slot)
				memcpy(prepared_.inputs[slot].data(), Memory::GetPointerUnchecked(cut.slots[slot].record), 76);
			framePending_ = true;
		}
		return true;
	}
	bool AtRoundDrainProbeCut(const ReadinessCut &cut) const {
		if (!automatic_ || !RoundDrainEnabled() ||
			Replaying() || roundTransitions_.size() < 2) return false;
		const auto &now = roundTransitions_.back();
		const auto &before = roundTransitions_[roundTransitions_.size() - 2];
		return before[3] == 5 && before[4] == 5 && (now[3] == 10 || now[3] == 7) && now[4] == now[3] &&
			now[0] == cut.slots[0].sequence && now[1] == cut.slots[1].sequence &&
			now[2] == 0 && now[5] == 0 && now[6] == 1 && now[7] == 1 &&
			Memory::ReadUnchecked_U32(0x08C140B0) == 0 && Memory::ReadUnchecked_U32(0x08C140B4) == now[3] &&
			Memory::ReadUnchecked_U32(0x08C140B8) == now[3] && Memory::ReadUnchecked_U32(0x08C00E54) == 0 &&
			Memory::ReadUnchecked_U32(0x08C07CA0) == 1 && Memory::ReadUnchecked_U32(0x08C085D0) == 1;
	}
	bool ReceiveRoundTailInput(const OnlineInbox::ControlPacket &control) {
		GGPORollback::RoundTailInputMessage message;
		if (!roundDrainSequence_ || !ggpo_ || Replaying() ||
			!GGPORollback::RoundTailInputMessage::Decode(control.bytes.data(), control.size, &message) ||
			message.session != delaySession_ || message.roundEpoch != delayRoundEpoch_ ||
			message.firstSequence != first_ || message.endSequence != roundDrainSequence_ || message.slot != 3 - localSlot_) return true;
		const auto received = ggpo_->Receive(message.sequence, message.input);
		if (received == GGPORollback::ReceiveResult::Faulted)
			return Fail("Peer round-tail input conflicted with a real confirmation: " + ggpo_->Error());
		if (received == GGPORollback::ReceiveResult::Accepted) ++roundTailReceives_;
		return true;
	}
	// Puts the first-used version of a local record back into this host copy.
	void PinLocalRecord(u32 sequence, u8 *record) {
		Tekken6Rollback::Input input;
		for (size_t i = 0; i < input.words.size(); ++i) input.words[i] = ReadWord(record + 4 * i);
		input.auxiliary = ReadWord(record + 72);
		if (sequence - first_ >= 0x40000000U || !localLedger_.Pin(sequence, &input)) return;
		for (size_t i = 0; i < input.words.size(); ++i) WriteWord(record + 4 * i, input.words[i]);
		WriteWord(record + 72, input.auxiliary);
	}
	bool SendRoundTailInputs(const ReadinessCut &cut) {
		if (time_now_d() < roundTailNextSend_) return true;
		roundTailNextSend_ = time_now_d() + 0.05;
		const u32 local = localSlot_ - 1;
		const u32 base = Reader{}.Word(cut.manager + 28 + 16 * local);
		const u32 flags = Reader{}.Word(cut.manager + 60 + 16 * local);
		if (!Memory::IsValidRange(base, 300 * 76) || !Memory::IsValidRange(flags, 300)) return false;
		const u32 delay = (u32)std::max(1, ggpo_ ? ggpo_->GetStats().localDelayFrames : 1);
		const u32 lead = nativeSampleLead_;
		for (u32 distance = 1; distance <= 8 && distance + delay - (lead ? 1 : 0) <= roundDrainSequence_ - first_; ++distance) {
			const u32 applied = roundDrainSequence_ - distance;
			// The input delay and sample mapping agreed for this round.
			const u32 sample = Tekken6Rollback::NativeSampleForUpdate(applied, delay, lead);
			const u32 age = cut.slots[local].producer - sample;
			const u8 state = Reader{}.Byte(flags + sample % 300);
			const bool consumed = (s32)(cut.slots[0].sequence - sample) > 0;
			if (!age || age > 300 || (consumed ? (state & 7) != 7 : !(state & 1)) || (state & ~0x0F)) return false;
			const u8 *raw = Memory::GetPointerUnchecked(base + sample % 300 * 76);
			GGPORollback::RoundTailInputMessage message;
			message.session = delaySession_; message.roundEpoch = delayRoundEpoch_;
			message.firstSequence = first_; message.endSequence = roundDrainSequence_;
			message.sequence = applied; message.slot = localSlot_;
			// Exactly the fields carried by the native wire protocol; no analog or
			// predicted remote fields are used as a confirmation.
			memcpy(message.input.data(), raw, 24); memcpy(message.input.data() + 72, raw + 72, 4);
			PinLocalRecord(sample, message.input.data());
			GGPORollback::RoundTailInputMessage::Packet packet;
			if (!message.Encode(&packet)) return false;
			const auto sent = __NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size());
			if (sent == TekkenRollbackControlSend::Unavailable) return false;
			if (sent == TekkenRollbackControlSend::WouldBlock) break;
			++roundTailSends_;
		}
		return true;
	}
	bool SendRoundDrainAgreement() {
		if (!roundDrainAgreement_) {
			if (!relayStartup_ || !OneFrameProfile(&roundDrainPlan_.profileDigest)) return false;
			roundDrainPlan_.roomToken = continuousPrivateSession_; roundDrainPlan_.session = delaySession_;
			roundDrainPlan_.roundEpoch = delayRoundEpoch_; roundDrainPlan_.firstSequence = roundDrainSequence_;
			roundDrainPlan_.slot = (u8)localSlot_; roundDrainPlan_.delayFrames = 1;
			roundDrainPlan_.kind = GGPORollback::RelayHandshakeMessage::HELLO;
			sha256_context hash; sha256_starts(&hash);
			static constexpr char domain[] = "ULUS10466:owned-post-round-probe:v1";
			sha256_update(&hash, reinterpret_cast<const u8 *>(domain), sizeof(domain));
			u8 word[4];
			for (u32 value : roundDrainGlobals_) { WriteWord(word, value); sha256_update(&hash, word, sizeof(word)); }
			for (u32 value : roundDrainSceneAnchor_) { WriteWord(word, value); sha256_update(&hash, word, sizeof(word)); }
			sha256_finish(&hash, roundDrainPlan_.checkpointDigest.data());
			roundDrainAgreement_ = std::make_unique<GGPORollback::RelayHandshakeAgreement>(roundDrainPlan_);
		}
		if (time_now_d() < roundDrainNextSend_) return true;
		roundDrainNextSend_ = time_now_d() + 0.05;
		auto message = roundDrainPlan_; message.kind = roundDrainAgreement_->NextKind();
		GGPORollback::RelayHandshakeMessage::Packet packet;
		if (!message.Encode(&packet)) return false;
		const auto sent = __NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size());
		if (sent == TekkenRollbackControlSend::Unavailable) return false;
		if (sent == TekkenRollbackControlSend::Sent) { roundDrainAgreement_->Sent(message.kind); ++roundDrainSends_; }
		return true;
	}
	u32 RoundResetReturnPC() const { return roundTerminalPhase_ == 7 ? OFFLINE_RESET_CALLER : ONLINE_RESET_CALLER; }
	void NegotiateRoundReset(const InputResetCut &cut) {
		const auto expectedKind = roundTerminalPhase_ == 7 ? InputResetKind::OfflineCleanup : InputResetKind::OnlineSetup;
		std::array<u32, 4> scene{};
		std::array<u32, 32> globals{};
		if (!resetFenceValid_ || cut.kind != expectedKind || !roundReturnHook_ ||
			!RetiredResetCursor(roundDrainSequence_, cut) || !ReadRelaySceneAnchor(&scene) || scene != roundDrainSceneAnchor_ ||
			!ReadRoundGlobals(&globals) || globals != roundDrainGlobals_ ||
			!roundDrainPeerAgreed_ || timeline_ || ggpo_ || shadowArena_ || shadowTransaction_.active ||
			framePending_ || simulationTicket_ || continuousReference_ || cut.sequence[0] != cut.sequence[1] ||
			!inboxToken_ || roundModeAuthorized_ || delayRoundEpoch_ == UINT32_MAX) {
			StopResetFence("Owned next-round reset preflight rejected"); return;
		}
		if (!roundNextAgreement_) {
			roundNextDeadline_ = time_now_d() + 10.0;
			roundNextReset_ = cut; roundNextTicks_ = CoreTiming::GetTicks(currentMIPS); roundNextThread_ = __KernelGetCurThread();
			if (!GGPORollback::RelayNextRoundPlan(roundDrainPlan_, cut.modeAfter, &roundNextPlan_)) {
				StopResetFence("Owned next-round identity could not bind its confirmed terminal plan"); return;
			}
			roundNextAgreement_ = std::make_unique<GGPORollback::RelayHandshakeAgreement>(roundNextPlan_);
			RecordRoundHandover(2);
		}
		if (cut.manager != roundNextReset_.manager || cut.sequence != roundNextReset_.sequence ||
			cut.producer != roundNextReset_.producer || __KernelGetCurThread() != roundNextThread_ ||
			CoreTiming::GetTicks(currentMIPS) != roundNextTicks_ || !PumpRelayStartup()) {
			StopResetFence("Owned next-round agreement lost its unchanged reset cut"); return;
		}
		// The game is held here, so it cannot answer the opponent's last "ready for the next
		// round". Unanswered, the opponent sat on "syncing" for 6 s and this side stood still
		// (3 of 29 rounds, 2026-12-25; message 5 ms after the hold in the reproduction).
		if (time_now_d() >= roundSyncAnswerAt_) {
			__NetAdhocAnswerTekkenRoundSync(inboxToken_, &roundSyncAnswers_);
			roundSyncAnswerAt_ = time_now_d() + 0.01;
		}
		if (time_now_d() >= roundNextSend_) {
			auto message = roundNextPlan_; message.kind = roundNextAgreement_->NextKind();
			GGPORollback::RelayHandshakeMessage::Packet packet;
			if (!message.Encode(&packet)) { StopResetFence("Owned next-round message was invalid"); return; }
			const auto sent = __NetAdhocSendTekkenRollbackControl(inboxToken_, packet.data(), packet.size());
			if (sent == TekkenRollbackControlSend::Unavailable) { StopResetFence("Owned next-round relay channel failed"); return; }
			if (sent == TekkenRollbackControlSend::Sent) { roundNextAgreement_->Sent(message.kind, time_now_d()); ++roundNextSends_; }
			roundNextSend_ = time_now_d() + 0.05;
		}
		if (roundNextAgreement_->Ready()) {
			// Round-start alignment for Round 2+: same rule as round 1.
			if (roundNextAgreement_->AcceptSentAt() > 0.0 && netMeter.Valid()) {
				const double now = time_now_d();
				if (roundNextAlignUntil_ <= 0.0) {
					const double oneWay = std::min(0.1, std::max(0.0, netMeter.RttMs()) / 2000.0);
					roundNextAlignUntil_ = roundNextAgreement_->AcceptSentAt() + oneWay;
					startAlignMs_ = std::max(0.0, roundNextAlignUntil_ - now) * 1000.0;
					startedFirst_ = roundNextAlignUntil_ > now;
				}
				if (now < roundNextAlignUntil_) {
					++hostSleeps_;
					__DisplayNoteRollbackWait();
					sleep_ms(1, "owned-next-round-start-align");
					if (!Core_NextFrame()) StopResetFence("Owned next-round alignment could not yield at its reset cut");
					return;
				}
			}
			if (!__NetAdhocArmTekkenRoundWire(inboxToken_, roundNextPlan_.session, roundNextPlan_.roundEpoch)) {
				StopResetFence("Owned next-round wire scope could not be armed"); return;
			}
			RecordRoundHandover(3);
			roundModeAuthorized_ = true; phase_ = "round-reset-authorized"; WriteReport(); return;
		}
		++hostSleeps_;
		__DisplayNoteRollbackWait();
		sleep_ms(1, "owned-next-round-peer-wait");
		if (!Core_NextFrame()) StopResetFence("Owned next-round agreement could not yield at its reset cut");
	}
	void FinishRoundReset() {
		if (!roundDirectAuthorized_ || roundResetReturned_ || !Memory::IsValidRange(continuousManager_, 112) ||
			Memory::ReadUnchecked_U32(INPUT_MANAGER_POINTER) != continuousManager_ ||
			Memory::ReadUnchecked_U32(continuousManager_ + 16) != roundNextReset_.modeAfter || Memory::ReadUnchecked_U32(continuousManager_ + 20) != localSlot_)
			{ StopResetFence("Owned reset returned without its authorized native manager"); return; }
		for (u32 offset = 88; offset < 112; offset += 4)
			if (Memory::ReadUnchecked_U32(continuousManager_ + offset) != 0)
				{ StopResetFence("Owned reset did not clear every native input counter"); return; }
		if (!__NetAdhocActivateTekkenRoundWire(inboxToken_)) { StopResetFence("Owned reset could not enable its new input generation"); return; }
		if (roundNextReset_.modeAfter == 1) {
			if (pendingRoundContinuation) { StopResetFence("Agreed round continuation was not consumed"); return; }
			pendingRoundContinuation = RoundContinuation{roundNextPlan_, continuousManager_, localSlot_, continuousPeer_};
		}
		RecordRoundHandover(4);
		roundResetReturned_ = true; phase_ = "round-reset-complete-rearm"; WriteReport();
	}
	bool RetireAgreedRound(const ReadinessCut &cut) {
		RecordRoundHandover(9);
		if (!automatic_ || !RoundRetireEnabled() ||
			!roundDrainConfirmed_ || !roundDrainPeerAgreed_ || !ggpo_ || !ggpo_->CanRetire() ||
			!timeline_ || Replaying() || framePending_ || continuousAdmitted_ || simulationTicket_ ||
			shadowTransaction_.active || continuousReference_) return Fail("Owned round retirement preflight rejected");
		// End the provider only after GGPO has released its checkpoint handles.
		// Native input bytes/flags, registers and time must survive retirement.
		std::array<u8, 112> manager{};
		memcpy(manager.data(), Memory::GetPointerUnchecked(cut.manager), manager.size());
		std::array<std::array<u8, 300 * 76 + 300>, 2> queues{};
		std::array<u32, 2> recordBases{}, flagBases{};
		for (u32 slot = 0; slot < 2; ++slot) {
			recordBases[slot] = Memory::ReadUnchecked_U32(cut.manager + 28 + 16 * slot);
			flagBases[slot] = Memory::ReadUnchecked_U32(cut.manager + 60 + 16 * slot);
			if (!Memory::IsValidRange(recordBases[slot], 300 * 76) || !Memory::IsValidRange(flagBases[slot], 300))
				return Fail("Owned round retirement could not inspect its native queues");
			memcpy(queues[slot].data(), Memory::GetPointerUnchecked(recordBases[slot]), 300 * 76);
			memcpy(queues[slot].data() + 300 * 76, Memory::GetPointerUnchecked(flagBases[slot]), 300);
		}
		std::array<u32, 32> registers{}; std::copy_n(currentMIPS->r, registers.size(), registers.begin());
		const auto pc = currentMIPS->pc;
		const auto ticks = CoreTiming::GetTicks(currentMIPS);
		ggpoStats_ = ggpo_->GetStats(); ggpo_.reset();
		if (!SaveState::EndPdpRollbackTimeline(timeline_, &error_))
			return Fail("Owned confirmed round could not close its history: " + error_);
		timeline_.reset();
		if (currentMIPS->pc != pc || CoreTiming::GetTicks(currentMIPS) != ticks ||
			!std::equal(registers.begin(), registers.end(), currentMIPS->r) ||
			memcmp(manager.data(), Memory::GetPointerUnchecked(cut.manager), manager.size()) != 0)
			return Fail("Owned round retirement changed the native input cut");
		for (u32 slot = 0; slot < 2; ++slot)
			if (memcmp(queues[slot].data(), Memory::GetPointerUnchecked(recordBases[slot]), 300 * 76) ||
				memcmp(queues[slot].data() + 300 * 76, Memory::GetPointerUnchecked(flagBases[slot]), 300))
				return Fail("Owned round retirement changed native queued inputs");
		if (shadowArena_) {
			if (!userMemory.Free(shadowArena_)) return Fail("Owned round retirement could not free its unused input scratch arena");
			shadowArena_ = 0;
		}
		roundRetired_ = true;
		// A confirmed result screen can wait for the user. Time only the peer
		// protocol once the native reset is actually requested.
		roundRetireDeadline_ = RoundResumeEnabled() ? 0.0 : time_now_d() + 15.0;
		phase_ = "round-retired-awaiting-reset";
		WriteReport();
		// Keep the bound control channel alive and retransmit terminal agreement
		// through native loading. Both reset entry points remain fenced.
		if (RoundResumeEnabled() && !Core_NextFrame())
			return Fail("Owned retirement could not yield for reset-return hook installation");
		return true;
	}
	bool HoldRoundDrainProbe(const ReadinessCut &cut) {
		std::array<u32, 32> globals{};
		std::array<u32, 4> scene{};
		// Which part of the held post-round cut changed, for the failure report.
		const u64 ticks = CoreTiming::GetTicks(currentMIPS);
		const bool sceneRead = ReadRelaySceneAnchor(&scene), globalsRead = ReadRoundGlobals(&globals);
		u32 changed =
			(!sceneRead || scene != roundDrainSceneAnchor_ ? 1u : 0u) |
			(!AtRoundDrainProbeCut(cut) ? 2u : 0u) |
			(cut.manager != continuousManager_ || cut.localSlot != localSlot_ ? 4u : 0u) |
			(cut.slots[0].sequence != roundDrainSequence_ || cut.slots[1].sequence != roundDrainSequence_ ? 8u : 0u) |
			(__KernelGetCurThread() != roundDrainThread_ ? 16u : 0u) |
			(ticks != roundDrainTicks_ ? 32u : 0u) |
			(!globalsRead || globals != roundDrainGlobals_ ? 64u : 0u) |
			(framePending_ || continuousAdmitted_ || simulationTicket_ || shadowTransaction_.active ? 128u : 0u) |
			(Replaying() ? 256u : 0u) | (continuousReference_ ? 512u : 0u);
		constexpr u32 REPLAY_MAY_CHANGE = 1u | 32u | 64u;
		if (changed && roundDrainReplayed_ && !(changed & ~REPLAY_MAY_CHANGE) && sceneRead && globalsRead) {
			roundDrainReplayed_ = false; ++roundDrainRebases_;
			roundDrainTicks_ = ticks; roundDrainGlobals_ = globals; roundDrainSceneAnchor_ = scene;
			changed = 0;
		}
		if (changed) {
			StopResetFence(StringFromFormat("Owned round-drain probe lost its unchanged post-round cut (changed 0x%x, ticks %+lld, seq %u/%u vs %u)",
				changed, (long long)(ticks - roundDrainTicks_), cut.slots[0].sequence, cut.slots[1].sequence, roundDrainSequence_));
			return false;
		}
		RecordRoundHandover(6);
		if (!SendRoundTailInputs(cut)) {
			StopResetFence("Owned post-round tail could not retransmit its actual local inputs"); return false;
		}
		const bool confirmed = ggpo_->CanRetire();
		if (confirmed) RecordRoundHandover(7);
		if (confirmed != roundDrainConfirmed_) { roundDrainConfirmed_ = confirmed; WriteReport(); }
		if (confirmed && !SendRoundDrainAgreement()) {
			StopResetFence("Owned post-round confirmation could not use its bound relay control channel"); return false;
		}
		const bool agreed = confirmed && roundDrainAgreement_ && roundDrainAgreement_->Ready();
		if (agreed) RecordRoundHandover(8);
		if (agreed != roundDrainPeerAgreed_) { roundDrainPeerAgreed_ = agreed; WriteReport(); }
		if (agreed && RoundRetireEnabled()) return RetireAgreedRound(cut);
		if (time_now_d() >= roundDrainDeadline_) {
			StopResetFence(agreed ? "Owned post-round agreement observed; next-round release remains fenced" : confirmed ?
				"Owned post-round tail confirmed; peer agreement was not completed" :
				"Owned post-round tail did not receive all real confirmations before its deadline");
			return !failureRequiresStop_;
		}
		++roundDrainPolls_;
		if (roundDrainPolls_ == 1 || roundDrainPolls_ % 100 == 0) WriteReport();
		// Yield at the same PC, without another PSP instruction, sample or I/O
		// operation. Only the host receiver/control workers continue running.
		++hostSleeps_;
		__DisplayNoteRollbackWait();
		sleep_ms(1, "owned-post-round-confirmation-wait");
		if (!Core_NextFrame()) { StopResetFence("Owned post-round probe could not yield"); return false; }
		return true;
	}
	// Diagnostics for waits a player sees as a freeze: what each side had at the
	// first and the last poll of the wait. Host-only reads; no guest effect.
	struct FreezeSnapshot {
		u32 localPresent = 0, remotePresent = 0, localProducer = 0, localCursor = 0, remoteProducer = 0;
	};
	struct FreezeRecord {
		double atSec = 0; u32 sequence = 0, durationMs = 0, waits = 0, sleeps = 0, guestMs = 0;
		FreezeSnapshot first, last;
		u32 recoverySends = 0, udpSent = 0, udpReceived = 0, holds = 0, relayRoute = 0, udpConnected = 0, sendQueue = 0, unpacedPolls = 0;
		Tekken6Rollback::FreezeLinkProbe link;
		u32 pingMs = 0, side = 0;
	};
	FreezeSnapshot TakeFreezeSnapshot(const ReadinessCut &cut) const {
		FreezeSnapshot s;
		if (localSlot_ != 1 && localSlot_ != 2) return s;
		const u32 local = localSlot_ - 1, remote = 1 - local;
		s.localPresent = cut.slots[local].present; s.remotePresent = cut.slots[remote].present;
		s.localProducer = cut.slots[local].producer; s.remoteProducer = cut.slots[remote].producer;
		if (Memory::IsValidRange(cut.manager + 104 + 4 * local, 4)) s.localCursor = Memory::ReadUnchecked_U32(cut.manager + 104 + 4 * local);
		return s;
	}
	void NoteFreezePoll(const ReadinessCut &cut, bool started, double now) {
		if (Replaying()) return;
		const auto udp = UdpP2P::Global().GetStats();
		if (started || !freezeOpen_) {
			freezeOpen_ = true; freezeSentQueue_ = false;
			freezeStart_ = {};
			freezeStart_.atSec = now;
			freezeStart_.link.Start(now);
			freezeStart_.first = TakeFreezeSnapshot(cut);
			freezeStart_.recoverySends = recoverySendSelections_;
			freezeStart_.udpSent = (u32)udp.inputsSent; freezeStart_.udpReceived = (u32)udp.inputsReceived;
			freezeStart_.holds = (u32)advantageHold_.Holds();
			freezeStart_.unpacedPolls = nativeSendQueueUnpaced_[0] + nativeSendQueueUnpaced_[1];
		}
		{
			void *sender = automatic_ && continuousRelayRoute_ ? __NetAdhocTekkenSenderRelaySession() : nullptr;
			uint64_t acked = 0; uint32_t inflight = 0;
			const bool known = sender && aemu_post_office_pdp_tx_progress(sender, &acked, &inflight);
			freezeStart_.link.Poll(now, known, acked, inflight, sender ? aemu_post_office_pdp_server_silent_ms(sender) : -1);
		}
		freezeStart_.last = TakeFreezeSnapshot(cut);
		freezeStart_.relayRoute = continuousRelayRoute_; freezeStart_.udpConnected = udp.connected;
		// One send-queue look once the wait is long enough to be felt.
		if (!freezeSentQueue_ && now - freezeStart_.atSec >= 0.2) {
			freezeSentQueue_ = true;
			freezeStart_.sendQueue = 1 + (u32)InspectNativeSendQueues("ULUS10466", Memory::g_MemorySize, Reader{});
		}
	}
	void RecordPredictionWaitEnd() {
		const auto &last = predictionWait_.Last();
		if (freezeOpen_ && last.durationUs >= 100000) {  // 250 ms before 2026-12-24.
			const auto udp = UdpP2P::Global().GetStats();
			FreezeRecord r = freezeStart_;
			r.sequence = last.sequence; r.durationMs = (u32)(last.durationUs / 1000); r.waits = last.waits; r.sleeps = last.sleeps;
			r.guestMs = (u32)(last.guestUs / 1000);
			r.pingMs = netMeter.Valid() ? (u32)(netMeter.RttMs() + 0.5) : 0;
			r.side = (u32)r.link.Judge(r.atSec + last.durationUs / 1000000.0, r.pingMs);
			r.recoverySends = recoverySendSelections_ - r.recoverySends;
			r.udpSent = (u32)udp.inputsSent - r.udpSent; r.udpReceived = (u32)udp.inputsReceived - r.udpReceived;
			r.holds = (u32)advantageHold_.Holds() - r.holds;
			r.unpacedPolls = nativeSendQueueUnpaced_[0] + nativeSendQueueUnpaced_[1] - r.unpacedPolls;
			freezeRecords_[freezeCount_ % freezeRecords_.size()] = r;
			++freezeCount_;
		}
		freezeOpen_ = false;
		// Single-poll waits are routine; keep the fixed log for waits a frame can feel.
		if (last.durationUs >= 2000 || last.sleeps)
			perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::PREDICTION_WAIT, (u64)(time_now_d() * 1000000.0),
				last.sequence, last.waits, last.sleeps, (double)last.durationUs, last.guestUs);
	}
	bool PaceNativeWait(const ReadinessCut &cut, bool allowConfirmedWait = false) {
		HoldNativeUpdate(cut);
		// This frame waits for the opponent: it measures the network, not this device.
		__DisplayNoteRollbackWait();
		g_frameTiming.NoteFrameEvent(FrameTiming::FRAME_WAIT);
		const double now = time_now_d();
		++predictionWaitPolls_;
		const bool waitEnded = predictionWait_.Observe(cut.slots[0].sequence, (u64)(now * 1000000.0), CoreTiming::GetGlobalTimeUs());
		if (waitEnded) RecordPredictionWaitEnd();
		NoteFreezePoll(cut, waitEnded, now);
		if (!nativeWaitReportAt_ || nativeWaitReportSequence_ != cut.slots[0].sequence) {
			nativeWaitReportSequence_ = cut.slots[0].sequence;
			nativeWaitReportAt_ = now + 2.0;
		} else if (now >= nativeWaitReportAt_) {
			// Frame-based reports stop updating during a stall. Preserve the live
			// queue/transport evidence without an external memory-read recorder.
			for (u32 i = 0; i < nativeWaitManager_.size(); ++i)
				nativeWaitManager_[i] = Memory::ReadUnchecked_U32(cut.manager + i * 4);
			nativeWaitReportAt_ = now + 2.0;
			++nativeWaitReports_;
			nativeWaitClock_ = {(u64)(now * 1000000.0), CoreTiming::GetGlobalTimeUs()};
			// Preserve one full report before a timeout/retirement resets the socket
			// and ingress counters. The normal report uses a different file and may
			// continue updating without overwriting this first stalled transport cut.
			if (automatic_ && continuous_ && !nativeStallReportWritten_ && !Replaying()) {
				nativeStallReportWritten_ = true;
				const std::string path = report_ + ".first-stall.json";
				WriteReport(&path);
			}
			WriteReport();
		}
		if (automatic_ && continuous_ && delayConfigReady_ && phase_ == "continuous" && !Replaying() && !done_ &&
			continuousSocket_ >= 1 && continuousSocket_ <= MAX_SOCKET) {
			const auto *gs = adhocSockets[continuousSocket_ - 1];
			void *handle = gs && gs->type == SOCK_PDP ? gs->postofficeHandle : nullptr;
			if (opponentGone_.Observe(cut.slots[0].sequence, handle != nullptr,
					handle ? aemu_post_office_pdp_bytes_received(handle) : 0, now)) {
				NOTICE_LOG(Log::sceNet, "Tekken6 rollback: opponent silent %.0fs at sequence %u, handing the match to the game",
					Tekken6Rollback::OpponentGoneWatchdog::GoneSeconds, cut.slots[0].sequence);
				++opponentGoneHandoffs_;
				return Fail(OPPONENT_GONE_ERROR);
			}
		}
		if (!oneFrameRequested_ || Replaying() || framePending_ || simulationTicket_ ||
			!cut.slots[localSlot_ - 1].present || (!allowConfirmedWait && cut.slots[2 - localSlot_].present) ||
			!__NetAdhocPdpRequestsQuiescent()) return true;
		// Flush real unqueued input batches before pacing empty polls. Native
		// serialization advances this cursor before the queued packet is sent.
		if (cut.slots[localSlot_ - 1].producer != Memory::ReadUnchecked_U32(cut.manager + 104 + 4 * (localSlot_ - 1))) return true;
		if (continuousSocket_ < 1 || continuousSocket_ > MAX_SOCKET) return true;
		const auto *socket = adhocSockets[continuousSocket_ - 1];
		if (!socket || socket->type != SOCK_PDP) return true;
		// Relay peeking fills only its retained host TCP reassembly queue. The
		// native receive still consumes and journals the real packet afterward.
		const int ready = socket->postofficeHandle ? pdp_peek_next_size(socket->postofficeHandle) :
			IsSocketReady(socket->data.pdp.id, true, false);
		if (ready < 0) return Fail("Owned prediction wait lost its native receive socket");
		if (ready == 0 && socket->postofficeHandle && automatic_ && continuousRelayRoute_) {
			const double watchNow = time_now_d();
			if (relaySilence_.Observe(cut.slots[0].sequence, aemu_post_office_pdp_bytes_received(socket->postofficeHandle), watchNow)) {
				// No PDP request is in flight (quiescent above). The session keeps
				// its identity, so transport pins and checkpoints stay valid.
				const bool reconnected = aemu_post_office_pdp_force_revive(socket->postofficeHandle);
				relaySilence_.Kicked(time_now_d(), reconnected);
				NOTICE_LOG(Log::sceNet, "Tekken6 rollback: relay receive silent %.1fs at sequence %u, reconnect %s",
					Tekken6Rollback::RelaySilenceWatchdog::SilenceSeconds, cut.slots[0].sequence, reconnected ? "ok" : "failed");
				WriteReport();
				return true;
			}
		}
		if (automatic_ && continuousRelayRoute_) {
			if (void *sender = __NetAdhocTekkenSenderRelaySession()) {
				uint64_t acked = 0; uint32_t inflight = 0;
				const bool known = aemu_post_office_pdp_tx_progress(sender, &acked, &inflight);
				const double watchNow = time_now_d();
				if (relaySendStall_.Observe(cut.slots[0].sequence, known, acked, inflight, watchNow)) {
					// Unsent and unacknowledged datagrams on the old stream are
					// lost; the native recovery send repeats the retained inputs.
					const bool reconnected = aemu_post_office_pdp_force_revive(sender);
					relaySendStall_.Kicked(time_now_d(), reconnected);
					NOTICE_LOG(Log::sceNet, "Tekken6 rollback: relay upload unacknowledged %.1fs (%u bytes) at sequence %u, reconnect %s",
						Tekken6Rollback::RelaySendStallWatchdog::StallSeconds, inflight, cut.slots[0].sequence, reconnected ? "ok" : "failed");
					WriteReport();
					return true;
				}
			}
			// The main relay stream (the game socket) carries the opponent's data
			// and the game's own sends on one TCP connection. Samsung, 2026-11-08:
			// five 3-4 s freezes where this stream had lost, unacknowledged
			// segments and received nothing for 2.2 s, while the separate sender
			// stream was healthy, so only the 2.5 s unacknowledged-data timeout
			// recovered it. Kick it after the same 1 s without acknowledgements.
			void *mainStream = socket->postofficeHandle;
			if (ready == 0 && mainStream && mainStream != __NetAdhocTekkenSenderRelaySession()) {
				uint64_t acked = 0; uint32_t inflight = 0;
				const bool known = aemu_post_office_pdp_tx_progress(mainStream, &acked, &inflight);
				const double watchNow = time_now_d();
				if (relayMainStall_.Observe(cut.slots[0].sequence, known, acked, inflight, watchNow)) {
					// Same reconnect the transport timeout would do later; the
					// session keeps its identity, and lost inputs are resent.
					const bool reconnected = aemu_post_office_pdp_force_revive(mainStream);
					relayMainStall_.Kicked(time_now_d(), reconnected);
					NOTICE_LOG(Log::sceNet, "Tekken6 rollback: relay stream unacknowledged %.1fs (%u bytes) at sequence %u, reconnect %s",
						Tekken6Rollback::RelaySendStallWatchdog::StallSeconds, inflight, cut.slots[0].sequence, reconnected ? "ok" : "failed");
					WriteReport();
					return true;
				}
			}
		}
		// Only a negotiated relay session already blocked at the prediction
		// barrier may slow idle guest work. Pending or unknown native send queues
		// below still run without host sleeping; LAN timing remains unchanged.
		const bool relayWait = automatic_ && continuousRelayRoute_ && delayConfigReady_;
		if (nativePollPacer_.Hold(cut.slots[0].sequence, (u64)(time_now_d() * 1000000.0), CoreTiming::GetGlobalTimeUs(), ready > 0, relayWait)) {
			const auto sends = InspectNativeSendQueues("ULUS10466", Memory::g_MemorySize, Reader{});
			if (sends != NativeSendQueueState::Empty) {
				++nativeSendQueueUnpaced_[sends == NativeSendQueueState::Pending ? 0 : 1];
				return true;
			}
			++nativePollHostYields_; ++hostSleeps_; predictionWait_.AddSleep();
			__DisplayNoteRollbackWait();
			if (relayWait) opponentWaitAt.store(time_now_d(), std::memory_order_relaxed);
			// Return to host event handling at the same PC. No PSP instruction,
			// clock, controller sample or empty PDP effect is produced by this yield.
			sleep_ms(1, "owned-rollback-prediction-wait");
			if (!Core_NextFrame()) return Fail("Owned prediction wait could not yield its CPU boundary");
		}
		return true;
	}
	bool ContinuousNativeInputs(Tekken6Rollback::ReadinessCut cut) {
		SendEarlyInputs(false);  // Anything the last flip missed.
		if (!Replaying() && automatic_ && continuous_ && ggpo_ && !done_) {
			// Network statistics overlay. Starts on either side as soon as the
			// online match runs live, whatever path bound the route.
			BeginNetworkStats();
			// Peer activity: any remote input accepted since the last live update,
			// however the inbox was drained, or the opponent's native input
			// producer advancing (the game only gets it from the opponent).
			if (continuousAccepted_ != statsAcceptedSeen_) { statsAcceptedSeen_ = continuousAccepted_; NoteStatsPeerActivity(); }
			if (cut.localSlot == 1 || cut.localSlot == 2) {
				const u32 producer = cut.slots[2 - cut.localSlot].producer;
				if (producer != statsRemoteProducer_) { statsRemoteProducer_ = producer; NoteStatsPeerActivity(); }
			}
			// The delay actually applied to this update, once per live update.
			const u32 applied = cut.slots[0].sequence;
			const int delay = ggpo_->GetStats().localDelayFrames;
			if (statsSession_ && delayConfigReady_ && delay >= 0 && applied >= (u32)delay)
				GetRollbackMetrics().RecordAppliedLocalInput(statsSession_, (uint64_t)(applied - (u32)delay), (uint64_t)applied);
		}
		if (!Replaying()) {
			// Time sync: pace frames to a slower peer, near the prediction barrier, or
			// (v1.0.7, 2026-12-20) when this side runs ahead in wall-clock phase.
			// The frame-advantage balancer used to only measure: its PredictionLead
			// gauge read ~0.1 frame and, applied, it slowed the game to ~58 FPS
			// (2026-12-17 PC logs). It now uses the measured arrival lateness of the
			// opponent's inputs (FrameAdvantageSync).
			const bool live = automatic_ && continuous_ && continuousRelayRoute_ && delayConfigReady_ && ggpo_ && !done_;
			const double paceNow = time_now_d();
			const int currentLead = ggpo_ ? ggpo_->PredictionLead() : -1;
			// Only pace for a genuinely CPU-bound peer: if the peer's clean DevicePerfMessage
			// confirms FAST (tier 0), never slow down for noisy/legacy PaceReports, and never
			// stack peer pacing on top of active local AdaptiveDrawThinning.
			const bool peerPerfFresh = peerPerfValid_ && peerPerfAt_ > 0.0 && paceNow - peerPerfAt_ <= 5.0;
			const bool peerConfirmedFast = peerPerfFresh && peerPerfTier_ == 0;
			const bool localThinning = (__DisplayRollbackAdaptiveDrawStats()[2] % 10ULL) != 0ULL;
			const double effectivePeerFps = (peerConfirmedFast || localThinning) ? 60.0 : peerPaceFps_;
			// Where this side stands against the opponent (frames ahead, negative =
			// behind), from both sides' measured arrival lateness.
			const bool phaseKnown = advantageSync_.HasLocalLead() && peerAdvantageValid_ && peerAdvantageAt_ > 0.0 &&
				paceNow >= peerAdvantageAt_ && paceNow - peerAdvantageAt_ <= FrameAdvantageSync::StaleSeconds;
			const double phaseAhead = phaseKnown ? (advantageSync_.LocalSmoothedLead() - peerAdvantageFrames_) * 0.5 : 0.0;
			// Slowing the side that is already behind only pushes the opponent further
			// ahead (2026-12-21 round 6: 27 s at ~55 FPS with no rollback at all).
			const bool alreadyBehind = phaseKnown && phaseAhead < -0.5;
			const double peerFactor = paceSync_.Update(paceNow, alreadyBehind ? 60.0 : effectivePeerFps, peerPaceAt_, live);
			const double leadFactor = leadPacer_.Update(paceNow, currentLead,
				ggpo_ ? ggpo_->PredictionFrames() : 0, live && g_Config.bRollbackSoftPacing);
			// Average lateness of the remote inputs received since the last poll.
			bool arrivalValid = false;
			double arrivalLate = 0.0;
			if (ggpo_) {
				const auto &ggpoStats = ggpo_->GetStats();
				if (ggpoStats.arrivals < paceArrivals_) paceArrivals_ = paceArrivalLateSum_ = 0;  // new round's session
				if (ggpoStats.arrivals > paceArrivals_) {
					arrivalLate = (double)(ggpoStats.arrivalLateSum - paceArrivalLateSum_) / (double)(ggpoStats.arrivals - paceArrivals_);
					arrivalValid = true;
				}
				paceArrivals_ = ggpoStats.arrivals;
				paceArrivalLateSum_ = ggpoStats.arrivalLateSum;
			}
			const double advFactor = advantageSync_.Update(paceNow, arrivalValid, arrivalLate,
				peerAdvantageValid_, peerAdvantageFrames_, peerAdvantageAt_, live);
			// D6: the side running ahead in phase waits one frame now and then.
			if (advantageHold_.Update(paceNow, peerDepthValid_, peerDepth_, peerDepthAt_, live, g_Config.bRollbackAdvantageHold))
				__DisplayRequestRollbackHoldFrame();
			// Narrow balancer (2026-12-21): only when the opponent is a slower device
			// ("Peer: SLOW"). The faster side then stops running far ahead of it
			// (8-frame rollbacks on the PC vs the Vivo on TCP); equal devices never pace.
			advSyncSlowerPeer_ = peerPerfValid_ && peerPerfTier_ > (localPerfValid_ ? localPerfTier_ : 0);
			const double highPing = highPingPacer_.Update(paceNow, netMeter.Valid(), netMeter.RttMs(), netMeter.JitterMs(),
				ggpoDelay_, live && UsesHighPingRules((RollbackProfile)selectedProfile_, peerProfile_));
			const double slowFactor = std::max({peerFactor, leadFactor, highPing,
				g_Config.bRollbackAdvantageSync && advSyncSlowerPeer_ ? advFactor : 1.0});
			// Only a fast device can run a little faster. With vsync on a 60 Hz display
			// the extra pictures would queue up as input lag, so that one does not.
			const bool canSpeedUp = localPerfValid_ && localPerfTier_ == 0 && localPerfP90WorkMs_ < 12.0 &&
				(System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE) >= 62.0f || g_frameTiming.PresentMode() != Draw::PresentMode::FIFO);
			const double nudge = phaseNudge_.Update(paceNow, phaseKnown, phaseAhead, canSpeedUp, live && g_Config.bRollbackPhaseNudge);
			// At the connection's own speed the two sides still have to line up.
			const double factor = highPing > 1.0 ? std::min(HighPingPacer::MaxFactor, slowFactor * nudge) :
				slowFactor > 1.0 ? std::max(slowFactor, nudge) : nudge;
			__DisplaySetRollbackSpeedFactor(factor);
			if (live && factor != 1.0) g_frameTiming.NoteFrameEvent(FrameTiming::FRAME_PACED);
			if (live) perfEvents_.NotePace((u64)(paceNow * 1000000.0), factor);
		}
		if (timeline_ && !Replaying() && simulationTicket_ &&
			cut.slots[localSlot_ - 1].present && !cut.slots[2 - localSlot_].present)
			sceneOrderArmed_ = true;
		RecordSceneOrder(1);
		if (timeline_ && !SaveState::IsPdpRollbackTimelineReplaying(timeline_)) {
			// Poll counts, not frame counts: distinguish input availability from
			// waits imposed by the coordinator before changing capture timing.
			const u32 available = (cut.slots[localSlot_ - 1].present ? 1U : 0U) |
				(cut.slots[2 - localSlot_].present ? 2U : 0U);
			++continuousInputAvailability_[available];
		}
		if (!timeline_) {
			if (!warmed_) {
				// This verified input cut is outside generated code, after loading.
				// Retain the fight cache when continuing an agreed later round.
				if (automatic_ && !inheritedRound_ && MIPSComp::jit && MIPSComp::jit->GetBlockCache()) {
					jitWarmupPurgedBlocks_ = MIPSComp::jit->GetBlockCache()->GetNumBlocks();
					MIPSComp::jit->ClearCache();
				}
				warmed_ = true; warmupFirst_ = cut.slots[0].sequence;
			}
			// Automatic peers negotiate during the native round countdown.
			// Bounded research keeps its existing warmup interval.
			if (!automatic_ && cut.slots[0].sequence - warmupFirst_ < 120) return true;
			// A planned start must not accumulate packets for hundreds of native
			// updates in the bounded host inbox before GGPO can drain it.
			continuousRouteArmed_ = oneFrameRequested_ || !g_Config.iTekken6RollbackCoreStart ||
				cut.slots[0].sequence == (u32)g_Config.iTekken6RollbackCoreStart;
			if (oneFrameRequested_ && !DrainWarmupInbox()) return false;
			// A handled disconnect can return true to keep the native error path
			// running. Do not start another handshake in that same callback.
			if (done_ || nativeAborting_ || nativeDisconnectPending_) return true;
			phase_ = "continuous-route";
			if (g_Config.iTekken6RollbackCoreStart) {
				const u32 start = (u32)g_Config.iTekken6RollbackCoreStart;
				if (cut.slots[0].sequence < start) return true;
				if (cut.slots[0].sequence != start) return Fail("Missed the planned common native starting sequence");
				if (!plannedStartDeadline_) plannedStartDeadline_ = time_now_d() + 30.0;
				if (time_now_d() >= plannedStartDeadline_) return Fail("Planned native startup timed out before its receiver/checkpoint became ready");
				// Preserve the origin while the real receiver and checkpoint provider
				// become ready. Native network/controller tasks continue polling.
				HoldNativeUpdate(cut);
			}
			if (oneFrameRequested_) {
				if (!continuousRelayRoute_ && (!cut.slots[0].present || !cut.slots[1].present)) return true;
				const auto startup = StartOneFrame(cut);
				if (startup == DelayStartResult::Failed) return false;
				if (startup == DelayStartResult::Waiting) return true;
				continuousRouteArmed_ = true;
			}
			const bool ownedStartHold = g_Config.iTekken6RollbackCoreStart && plannedStartDeadline_ &&
				cut.slots[0].sequence == (u32)g_Config.iTekken6RollbackCoreStart;
			if (!inboxToken_ || (!cut.nativeReady && !ownedStartHold && !relayOriginHeld_) || !cut.slots[0].present || !cut.slots[1].present) return true;
			if (!AllocateShadowArena()) return Fail("No scratch arena for continuous input selection");
			// Five 40MiB buffers cover the eight-update mobile prediction window
			// at stride two. Recycle complete buffers instead of comparing thousands
			// of shared pages on every mobile checkpoint (200MiB for the five).
			const bool demandFlat = UseDemandCheckpoints() && !IsLowRamDevice();
			const double timelineStarted = time_now_d();
			if (!SaveState::BeginPdpRollbackTimeline(&timeline_, demandFlat ? 5 : 16,
				demandFlat ? 200U * 1024 * 1024 : 128U * 1024 * 1024, &error_,
				demandFlat ? SaveState::PdpRollbackStorage::OwnedFlat : SaveState::PdpRollbackStorage::Paged)) {
				if (++continuousHeadAttempts_ % 60 == 1) WriteReport();
				return true;
			}
			timelineBeginMs_ = (time_now_d() - timelineStarted) * 1000.0;
			first_ = cut.slots[0].sequence; localSlot_ = cut.localSlot; nextCapture_ = 0; continuousManager_ = cut.manager;
			steppingAtCapture_ = Core_GetSteppingCounter();
			if (!StartGgpo()) return Fail("Continuous GGPO session did not start");
			localLedger_ = {};
			earlySent_ = earlySentAtFlip_ = earlyReceived_ = earlyFirst_ = 0;
			if (relayStartup_) {
				relayStartup_->Started();
				// No activation popup: the network statistics bar shows instead.
			}
			const u32 remote = 2 - localSlot_;
			const u32 queued = std::min(cut.slots[remote].producer - first_, 65U - (u32)ggpo_->GetStats().localDelayFrames);
			const u32 records = Memory::ReadUnchecked_U32(cut.manager + 28 + 16 * remote);
			const u32 flags = Memory::ReadUnchecked_U32(cut.manager + 60 + 16 * remote);
			// Records sampled before the origin are applied by neither side.
			for (u32 offset = nativeSampleLead_ ? nativeSampleLead_ - 1 : 0; offset < queued; ++offset) {
				const u32 sequence = first_ + offset;
				if (!(Memory::ReadUnchecked_U8(flags + sequence % 300) & 1)) return Fail("Initial native input prefix has a missing record");
				GGPORollback::Record seed;
				memcpy(seed.data(), Memory::GetPointerUnchecked(records + sequence % 300 * 76), seed.size());
				if (ggpo_->ReceiveNativeSample(sequence, seed) != GGPORollback::ReceiveResult::Accepted) return Fail("Continuous initial confirmed prefix was rejected");
				++continuousSeeded_;
			}
			phase_ = "continuous";
		}
		if (continuousReference_) {
			const bool continued = ContinueContinuousReference(cut);
			if (!continued || continuousReference_) return continued;
			if (!ReadCut(&cut)) return Fail("Continuous reference returned outside the verified live input cut");
		}
		if (framePending_) {
			if (cut.slots[0].sequence - first_ == (u32)prepared_.frame) {
				if (!continuousAdmitted_) return AdmitContinuousFrame(cut);
				ReadyNativeHead(&cut); return true;
			}
			if (!continuousAdmitted_ || cut.slots[0].sequence - first_ != (u32)prepared_.frame + 1 || shadowTransaction_.active)
				return Fail(StringFromFormat("Continuous native update did not advance exactly once: sequence=%u prepared=%d admitted=%d shadow=%d",
					cut.slots[0].sequence - first_, prepared_.frame, continuousAdmitted_, shadowTransaction_.active));
			// A consumed pair is not a completed simulation frame until the scene
			// task has used its ticket. Keep network polling alive at this cut.
			if (simulationTicket_) { ++continuousSceneWaits_; HoldNativeUpdate(cut); return true; }
			// Host lock contention must not execute another guest wait cycle. Its
			// timing is unrelated to retained controller/network history.
			// The worker can hold the lock through an adhocctl update; 100 ms ended
			// a match in Test 77. Waiting here only delays this already-run frame.
			AdhocControlLease commitLease(3000);
			if (commitLease.Waited()) ++continuousCommitHostWaits_[Replaying() ? 1 : 0];
			if (!commitLease.Held()) return Fail("Continuous checkpoint host lock timed out before commit");
			if (!ggpo_->CommitFrame(prepared_.id))
				return Fail("Continuous GGPO commit failed: " + ggpo_->Error() + " " + error_);
			// Host-only diagnostics at the completed native input cut. Replays replace
			// speculative samples; export marks only the confirmed prefix comparable.
			RecordPeerAuditSample();
			NoteLocalInputActivity();
			framePending_ = false; continuousAdmitted_ = false;
		}
		if (!roundDrainSequence_ && AtRoundDrainProbeCut(cut)) {
			roundDrainSequence_ = cut.slots[0].sequence; roundTerminalPhase_ = roundTransitions_.back()[3];
			roundDrainThread_ = __KernelGetCurThread(); roundDrainTicks_ = CoreTiming::GetTicks(currentMIPS);
			roundDrainDeadline_ = time_now_d() + 10.0;
			if (!ReadRoundGlobals(&roundDrainGlobals_) || !ReadRelaySceneAnchor(&roundDrainSceneAnchor_))
				return Fail("Owned post-round evidence is unreadable");
			WriteReport();
		}
		auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		if (history.replaying && ggpo_->GetStats().frame == continuousHeadFrame_) {
			if (!HistoryCaughtUp()) {
				if (automatic_ && oneFrameRequested_ && !SaveState::ArmPdpRollbackControllerTailAtInputCut(timeline_, first_ + continuousHeadFrame_, localSlot_, &error_))
					return Fail("Continuous correction could not arm its bounded controller head: " + error_);
				HoldNativeUpdate(cut); return true;
			}
			correctionTiming_.Add(correctionStartedWall_);
			{
				// D6b gauge: frames this correction replayed.
				const uint64_t replayed = ggpo_->GetStats().replayedFrames;
				if (replayed >= lastDepthReplayedFrames_)
					advantageHold_.NoteCorrection(time_now_d(), (uint32_t)std::min<uint64_t>(replayed - lastDepthReplayedFrames_, 1000));
				lastDepthReplayedFrames_ = replayed;
			}
			RollbackReplayProfiler::SetCorrectionActive(false);
			{
				// A correction runs inside one host frame, so per-frame GPU stats
				// are not reset between its start and end.
				const auto now = ReplayGpuCounters();
				for (size_t i = 0; i < now.size(); ++i)
					if (now[i] >= replayGpuAtStart_[i]) replayGpuTotals_[i] += now[i] - replayGpuAtStart_[i];
			}
			g_frameTiming.NoteFrameEvent(FrameTiming::FRAME_CORRECTION);
			perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::CORRECTION_END, (u64)(time_now_d() * 1000000.0),
				(u32)continuousHeadFrame_, (u32)(ggpo_->GetStats().replayedFrames - replayedFramesAtStart_),
				(u32)(predictionWaitPolls_ + hostSleeps_ - correctionWaitMarkAtStart_), correctionTiming_.lastUs,
				CoreTiming::GetGlobalTimeUs() >= replayGuestStartUs_ ? CoreTiming::GetGlobalTimeUs() - replayGuestStartUs_ : 0);
			RecordReplayCost(2);
			if (!verifyContinuousCorrections_) {
				const u32 head = first_ + (u32)continuousHeadFrame_;
				if (!continuousAdmissionRebase_.CanCommitCorrected(&continuousAdmissions_, head))
					return Fail("Corrected checkpoint admissions failed normal-play preflight");
				// This still checks the exact input cut, role, controller tail and
				// complete network-effect journal before releasing replay ownership.
				if (!SaveState::FinishPdpRollbackTimelineAtInputCut(timeline_, head, localSlot_, &error_, false))
					return Fail("Continuous correction could not return to live I/O: " + error_);
				// Overlay: how late the opponent's input was. The replay itself may start
				// a few frames earlier, at the nearest save point.
				const u64 replayed = ggpo_->GetStats().replayedFrames - replayedFramesAtStart_;
				if (statsSession_ && replayed > 0 && replayed <= head)
					GetRollbackMetrics().RecordCompletedCorrection(statsSession_, head - replayed, head, (u32)std::max(0, ggpo_->GetStats().lastCorrectionLate));
				u32 rebased = 0;
				if (!continuousAdmissionRebase_.CommitCorrected(&continuousAdmissions_, head, &rebased))
					return Fail("Corrected checkpoint admissions changed during normal-play completion");
				continuousAdmissionRebases_ += rebased;
				nativePollPacer_.RebaseAfterReplay(); ++nativePollReplayRebases_;
				++continuousNormalReturns_; ++continuousReturns_;
				// Re-enter the normal preparation below at this same input cut.
				// Returning now would let the guest consume an unprepared pair.
				history = SaveState::GetPdpRollbackTimelineStats(timeline_);
			} else {
				// Replace the previous comparison image without reallocating or clearing
				// its complete RAM buffer before the canonical byte copy.
				expected_ = MeasuredFingerprint(nullptr, &expected_.ram);
				if (correctionAudits_.size() < 64) {
					std::array<u32, 5> audit{first_ + (u32)continuousHeadFrame_, correctionHeadClocks_[0], 0, correctionHeadClocks_[1], 0};
					for (u32 slot = 0; slot < 2; ++slot)
						audit[2 + 2 * slot] = Memory::ReadUnchecked_U32(0x08C07860 + 0x930 * slot + 0x440);
					correctionAudits_.push_back(audit);
				}
				referenceStartedWall_ = time_now_d();
				if (!SaveState::RestartPdpRollbackTimelineReplay(timeline_, continuousRootCapture_, &error_) || !ReadCut(&cut))
					return Fail("Continuous literal reference could not restore its retained root: " + error_);
				const auto rootHistory = SaveState::GetPdpRollbackTimelineStats(timeline_);
				continuousRestoreMarks_ = {rootHistory.effectPosition, rootHistory.controllerPosition};
				continuousRestoreTicks_ = CoreTiming::GetTicks(currentMIPS); replayAdmissionTraceCount_ = 0;
				RecordReplayCost(3);
				continuousReference_ = true;
				continuousReferenceFrame_ = (int)(continuousReplayWindow_.first - first_);
				return ContinueContinuousReference(cut);
			}
		}
		// R27: Skip inbox draining during synchronous rollback replay loops.
		if (!history.replaying) {
			const auto drained = DrainContinuousInbox();
			if (drained != ContinuousDrainResult::Ready) {
				if (drained == ContinuousDrainResult::Yield) { ++continuousDrainHandoffs_; WriteReport(); }
				return drained == ContinuousDrainResult::Yield;
			}
		}
		// R21: Skip acquiring AdhocControlLease during replay cuts (SaveState already owns it during Save/Load).
		std::optional<AdhocControlLease> lease;
		if (!history.replaying) {
			lease.emplace(100);
			if (lease->Waited()) ++continuousPrepareHostWaits_[0];
			if (!lease->Held()) {
				// Test 77 (PC instance 26): the control worker held the lock for over
				// 100 ms while handling an adhocctl update, ending the match. Nothing
				// is prepared yet, so hold this cut and retry like a network wait.
				const double now = time_now_d();
				if (!prepareLeaseDeadline_) prepareLeaseDeadline_ = now + 3.0;
				if (now >= prepareLeaseDeadline_)
					return Fail("Continuous checkpoint host lock timed out before preparation");
				++continuousPrepareLeaseRetries_;
				if (roundDrainSequence_) return HoldRoundDrainProbe(cut);
				HoldNativeUpdate(cut); return true;
			}
			prepareLeaseDeadline_ = 0.0;
		}
		if (!history.replaying && !__NetAdhocPdpRequestsQuiescent()) {
			if (roundDrainSequence_ && !history.replaying) return HoldRoundDrainProbe(cut);
			++continuousNetworkWaits_;
			if (cut.slots[localSlot_ - 1].present && !cut.slots[2 - localSlot_].present)
				++continuousNetworkWaitsWithLocalOnly_;
			HoldNativeUpdate(cut); return true;
		}
		// The automatic 1F profile defers a future controller event until the
		// correction completes. Other profiles still retain the next real sample.
		if (oneFrameRequested_ && (!automatic_ || !delayConfigReady_) && !roundDrainSequence_ && !history.replaying && ggpo_->CorrectionPending()) {
			// Preserve one actual upcoming sample before sealing the live head.
			// Corrected instruction timing can cross the next sampling event while
			// completing the last retained scene. No sample is synthesized in replay.
			if (!correctionTailPending_) {
				correctionTailPending_ = true; correctionTailControls_ = history.controllerPosition;
				correctionTailDeadline_ = time_now_d() + 2.0;
			}
			if (history.controllerPosition == correctionTailControls_) {
				if (time_now_d() >= correctionTailDeadline_)
					return Fail("Correction head did not record its next real controller sample");
				++correctionTailWaits_; HoldNativeUpdate(cut); return true;
			}
			correctionTailPending_ = false; ++correctionTailsRecorded_;
		}
		if (automatic_ && oneFrameRequested_ && continuousRelayRoute_ && !roundDrainSequence_ && !history.replaying && ggpo_->CorrectionPending() &&
			continuousSocket_ >= 1 && continuousSocket_ <= MAX_SOCKET) {
			const auto *socket = adhocSockets[continuousSocket_ - 1];
			// Peeking fills only the retained host reassembly buffer. Let the
			// original receiver consume/journal it and feed the bound inbox.
			const bool readable = socket && socket->type == SOCK_PDP && socket->postofficeHandle &&
				pdp_peek_next_size(socket->postofficeHandle) > 0;
			if (correctionIngressBudget_.Hold(cut.slots[0].sequence, (u64)(time_now_d() * 1000000.0), readable)) {
				++correctionIngressDeferrals_;
				HoldNativeUpdate(cut); return true;
			}
		}
		correctionIngressBudget_.Reset();
		// Complete corrections before admitting a fresh local input. This also
		// advances GGPO's confirmed cursor without starting another native frame.
		const auto correction = ggpo_->PrepareFrame(nullptr, &prepared_);
		if (correction == GGPORollback::PrepareResult::Ready) {
			if (!ReadCut(&cut) || cut.slots[0].sequence - first_ != (u32)prepared_.frame)
				return Fail("Continuous replay ticket does not match its restored native cut");
			if (roundDrainSequence_) roundDrainReplayed_ = true;
			framePending_ = true; continuousAdmitted_ = false;
			// Correction reports are already emitted on the bounded periodic cadence
			// and on failure. Avoid serializing the large diagnostic report inside
			// every replay handoff, where it extends the visible correction pause.
			return AdmitContinuousFrame(cut);
		}
		if (correction != GGPORollback::PrepareResult::Idle) return Fail("Continuous correction failed: " + ggpo_->Error() + " " + error_);
		ggpoStats_ = ggpo_->GetStats();
		if (roundDrainSequence_) return HoldRoundDrainProbe(cut);
		if (automatic_ && RoundDrainEnabled() &&
			!history.replaying && !roundTransitions_.empty() && roundTransitions_.back()[3] == 5 &&
			Memory::ReadUnchecked_U32(0x08C140B4) == 5 &&
			(!ggpo_->CanRetire() || !cut.slots[2 - localSlot_].present)) {
			// Stop adding speculative post-round work while native network tasks
			// can still deliver the actual final samples. The scene has no ticket.
			if (!roundPostludeDeadline_ || roundPostludeSequence_ != cut.slots[0].sequence) {
				roundPostludeSequence_ = cut.slots[0].sequence; roundPostludeDeadline_ = time_now_d() + 10.0;
			}
			RecordRoundHandover(5);
			if (time_now_d() >= roundPostludeDeadline_) {
				StopResetFence("Owned post-round animation timed out waiting for real confirmations"); return false;
			}
			++roundPostludeWaits_;
			HoldNativeUpdate(cut); return true;
		}
		if (!automatic_ && ggpoStats_.frame >= g_Config.iTekken6RollbackCoreFrames && ggpo_->CanRetire() && ggpoStats_.corrections >= 3 &&
			!SaveState::IsPdpRollbackTimelineReplaying(timeline_)) {
			if (oneFrameRequested_ && !PollOneFrameCompletion()) {
				HoldNativeUpdate(cut); return true;
			}
			ggpo_.reset();
			if (!SaveState::EndPdpRollbackTimeline(timeline_, &error_)) return Fail(error_);
			timeline_.reset(); __NetAdhocStopTekkenInputInbox(inboxToken_); inboxToken_ = 0;
			if (!userMemory.Free(shadowArena_)) return Fail("Continuous scratch arena did not release");
			shadowArena_ = 0; RemoveBreakpoint();
			stopsDuringCorrection_ = Core_GetSteppingCounter() - steppingAtCapture_;
			// A 1F qualification window cannot silently return to native 0F play.
			// Retire local resources and stop until shared round handover is verified.
			released_ = done_ = true; passed_ = !oneFrameRequested_; failureRequiresStop_ = oneFrameRequested_;
			phase_ = oneFrameRequested_ ? "one-frame-window-complete" : "passed"; WriteReport();
			if (oneFrameRequested_) Core_Stop();
			return !oneFrameRequested_;
		}
		if (!automatic_ && ggpoStats_.frame >= g_Config.iTekken6RollbackCoreFrames) {
			// Stop adding speculative work at the requested head. Native network
			// tasks still run to deliver real confirmations; PrepareFrame(nullptr)
			// above applies any corrections before the retirement check is retried.
			if (!continuousDrainDeadline_) continuousDrainDeadline_ = time_now_d() + 30.0;
			if (ggpo_->CanRetire()) return Fail("Bounded native window completed without the required correction coverage");
			if (time_now_d() >= continuousDrainDeadline_) return Fail("Bounded native window timed out waiting for final confirmations");
			++continuousDrainPolls_;
			HoldNativeUpdate(cut); return true;
		}
		if (!Tekken6Rollback::HasNativeRemoteBudget(cut, RemoteLag())) return PaceNativeWait(cut);
		GGPORollback::Record local;
		const GGPORollback::Record *localPtr = nullptr;
		// v1.0.7 2.0: the newest local record at this cut, S + lead - 1 (the sample
		// taken last frame); older rounds add record S. A missing one waits a frame.
		const u32 localSequence = cut.slots[0].sequence + (nativeSampleLead_ ? nativeSampleLead_ - 1 : 0);
		const u32 localAhead = cut.slots[localSlot_ - 1].producer - localSequence;
		if (cut.slots[localSlot_ - 1].present && localAhead >= 1 && localAhead <= 300) {
			const u32 base = Memory::ReadUnchecked_U32(cut.manager + 28 + 16 * (localSlot_ - 1));
			memcpy(local.data(), Memory::GetPointerUnchecked(base + localSequence % 300 * 76), local.size()); localPtr = &local;
			// This game must use the same version the opponent was sent.
			if (automatic_) PinLocalRecord(localSequence, local.data());
		}
		if (localPtr && UsePredictionIngressGrace() &&
			!history.replaying && continuousSocket_ >= 1 && continuousSocket_ <= MAX_SOCKET) {
			const auto *socket = adhocSockets[continuousSocket_ - 1];
			const bool needed = ggpo_->PredictionCheckpointNeeded();
			++predictionIngressGraceProbe_[0];
			if (needed) ++predictionIngressGraceProbe_[1];
			// Holding native readiness leaves the guest wait/send/receive tasks
			// running. A newly sampled record can still await serialization here;
			// it must not disqualify the handoff which lets that sender run.
			if (socket && socket->type == SOCK_PDP && socket->postofficeHandle) {
				if (needed) ++predictionIngressGraceProbe_[2];
				if (predictionIngressGrace_.Hold(cut.slots[0].sequence, (u64)(time_now_d() * 1000000.0), CoreTiming::GetGlobalTimeUs(), needed)) {
					if (cut.slots[localSlot_ - 1].producer != Memory::ReadUnchecked_U32(cut.manager + 104 + 4 * (localSlot_ - 1)))
						++predictionIngressGraceUnqueuedPolls_;
					HoldNativeUpdate(cut); return true;
				}
			} else predictionIngressGrace_.Reset();
		} else predictionIngressGrace_.Reset();
		if (localPtr && automatic_ && !verifyContinuousCorrections_ && UseDemandCheckpoints() && continuousRelayRoute_ &&
			ggpo_->PredictionCheckpointNeeded() && continuousSocket_ >= 1 && continuousSocket_ <= MAX_SOCKET) {
			// 2026-12-22: this used to hold the frame (2 ms or 16 polls) when a datagram
			// was already waiting, to save one snapshot. The game only reads its socket
			// at the next vblank, so every hold cost a whole game frame: 1-2.4 lost
			// frames per second, matching the lost game speed one for one over 26
			// rounds, and it locked both games into a lopsided phase. A snapshot costs
			// ~1 ms (PC) to ~4 ms (Vivo). Count the case, never wait.
			const auto *socket = adhocSockets[continuousSocket_ - 1];
			const bool readable = socket && socket->type == SOCK_PDP && socket->postofficeHandle &&
				pdp_peek_next_size(socket->postofficeHandle) > 0;
			if (readable) ++predictionCheckpointIngressSkips_;
		}
		const auto prepared = ggpo_->PrepareFrame(localPtr, &prepared_);
		// GGPO confirmation can wait while both native ring flags are present.
		if (prepared == GGPORollback::PrepareResult::Waiting) return PaceNativeWait(cut, true);
		if (prepared == GGPORollback::PrepareResult::Idle) { HoldNativeUpdate(cut); return true; }
		if (prepared != GGPORollback::PrepareResult::Ready || !ReadCut(&cut) ||
			cut.slots[0].sequence - first_ != (u32)prepared_.frame)
			return Fail("Continuous input preparation failed: " + ggpo_->Error() + " " + error_);
		framePending_ = true; continuousAdmitted_ = false;
		if (!prepared_.replay) {
			const double liveAt = time_now_d();
			perfEvents_.NoteLiveFrame((u64)(liveAt * 1000000.0), RollbackFastCores::NoteFrame());
			if (liveAt >= nextTimelineSampleAt_) {
				nextTimelineSampleAt_ = liveAt + 0.5;
				const double dropped = __DisplayRollbackDroppedMs();
				if (droppedMsSeen_ >= 0.0 && dropped > droppedMsSeen_) perfEvents_.NoteDropped((u64)(liveAt * 1000000.0), dropped - droppedMsSeen_);
				droppedMsSeen_ = dropped;
				float vps = 0, fps = 0, actualFps = 0;
				__DisplayGetFPS(&vps, &fps, &actualFps);
				perfEvents_.NoteSample((u64)(liveAt * 1000000.0), actualFps, vps,
					netMeter.Valid() ? netMeter.RttMs() : 0.0, netMeter.Valid() ? netMeter.JitterMs() : 0.0, __NetAdhocNetSimDelayMs());
			}
		}
		if (predictionWait_.Finish((u64)(time_now_d() * 1000000.0), CoreTiming::GetGlobalTimeUs())) RecordPredictionWaitEnd();
		// Large research reports must not stall normal play twice per second.
		// Building one inside a correction adds its full JSON cost to that
		// correction's single host frame, so defer it to the next live frame.
		const bool periodicReport = ggpo_->GetStats().frame % (automatic_ ? 120 : 30) == 0;
		if (periodicReport && Replaying()) {
			reportDeferredByReplay_ = true; ++deferredReplayReports_;
		} else if (periodicReport || (reportDeferredByReplay_ && !Replaying())) {
			reportDeferredByReplay_ = false;
			WriteReport();
		}
		return AdmitContinuousFrame(cut);
	}
	bool NewPhysicalInputPreserved() const {
		if (__CtrlPeekButtons() != (CTRL_SQUARE | CTRL_RIGHT)) return false;
		float x, y;
		__CtrlPeekAnalog(0, &x, &y);
		if (x != 1.0f || y != -1.0f) return false;
		__CtrlPeekAnalog(1, &x, &y);
		return x == -1.0f && y == 1.0f;
	}
	bool HistoryCaughtUp() const {
		const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
		return !history.failed && history.controllerTailMatched && history.effectPosition == effects_ && history.controllerPosition == history.controllerEnd;
	}
	bool LiveShadowInputs(Tekken6Rollback::ReadinessCut cut) {
		if (!timeline_) {
			if (!warmed_) { warmupFirst_ = cut.slots[0].sequence; warmed_ = true; }
			const u32 remote = 2 - cut.localSlot;
			if (cut.slots[remote].present) {
				Tekken6Rollback::Input input;
				if (!Tekken6Rollback::Input::FromNormalized(Memory::GetPointerUnchecked(cut.slots[remote].record), 76, &input))
					return Fail("Invalid native confirmation during wait-bypass warmup");
				liveSawRemoteInput_ |= (input.words[0] | input.words[3]) != 0;
			}
			if (cut.slots[0].sequence - warmupFirst_ < 600 || cut.nativeReady || cut.slots[remote].present ||
				!cut.slots[cut.localSlot - 1].present || !liveSawRemoteInput_ ||
				(controller_ ? __CtrlPeekButtons() == 0 : __CtrlPeekButtons() != 0)) return true;
			if (!AllocateShadowArena()) return Fail("No game memory for live shadow inputs");
			if (!SaveState::BeginPdpRollbackTimeline(&timeline_, 16, 128 * 1024 * 1024, &error_)) return true;
			if (!SaveState::CapturePdpRollbackTimeline(timeline_, 1, &error_)) return Fail(error_);
			first_ = cut.slots[0].sequence; localSlot_ = cut.localSlot;
			initialPhysical_ = __CtrlPeekButtons();
			steppingAtCapture_ = Core_GetSteppingCounter();
			if (!StartGgpo()) return Fail("Could not start the owned live shadow GGPO window");
			phase_ = "live-predicting";
		}
		if (phase_ == "live-predicting" && !HarvestNativeInputs(cut)) return Fail("Native live confirmations conflict or are malformed");
		if (framePending_) {
			if (cut.slots[0].sequence - first_ == (u32)prepared_.frame) {
				++skippedPolls_;
				if (!cut.nativeReady) { currentMIPS->r[MIPS_REG_V0] = 1; ++waitBypasses_; }
				return true;
			}
			if (cut.slots[0].sequence - first_ != (u32)prepared_.frame + 1 || shadowTransaction_.active || !ggpo_->CommitFrame(prepared_.id))
				return Fail("Live shadow native update was not committed exactly once");
			framePending_ = false;
		}
		if (phase_ == "live-predicting" && ggpo_->GetStats().frame == CORRECTION_UPDATES) {
			if (!std::all_of(liveConfirmed_.begin(), liveConfirmed_.end(), [](bool present) { return present; }) ||
				!cut.slots[0].present || !cut.slots[1].present) {
				HoldNativeUpdate(cut);
				return true;
			}
			ReadyNativeHead(&cut);
			liveHeadTicks_ = CoreTiming::GetTicks(currentMIPS);
			effects_ = SaveState::GetPdpRollbackTimelineStats(timeline_).effectPosition;
			for (u32 slot = 0; slot < 2; ++slot)
				memcpy(liveWrongFighters_[slot].data(), Memory::GetPointerUnchecked(0x08C07860 + 0x930 * slot), 0x930);
			// The first update began with no native remote record. Keep confirmations
			// out of GGPO until this bounded window ends, to exercise a correction.
			for (int frame = CORRECTION_UPDATES - 1; frame >= 0; --frame) {
				if (!DeliverRecordedConfirmation(frame)) return Fail("Real native late confirmation was rejected");
			}
			phase_ = "live-correcting";
		}
		if (phase_ == "live-correcting" && liveCorrectionStarted_ && ggpo_->GetStats().frame == CORRECTION_UPDATES) {
			const u64 ticks = CoreTiming::GetTicks(currentMIPS);
			liveCorrectionTicks_ = ticks;
			liveCorrectionEffects_ = SaveState::GetPdpRollbackTimelineStats(timeline_).effectPosition;
			if (!HistoryCaughtUp()) { HoldNativeUpdate(cut); return true; }
			if (!cut.slots[0].present || !cut.slots[1].present) return Fail("Corrected head lacks its confirmed next input pair");
			ReadyNativeHead(&cut);
			expected_ = Fingerprint();
			for (u32 slot = 0; slot < 2; ++slot)
				wrongFighter_ |= memcmp(liveWrongFighters_[slot].data(), expected_.ram.data() + (0x08C07860 + 0x930 * slot - 0x08800000), 0x930) != 0;
			ggpoStats_ = ggpo_->GetStats();
			GGPORollback::PreparedFrame idle;
			if (!wrongFighter_ || ggpoStats_.corrections != 1 || ggpoStats_.replayedFrames != CORRECTION_UPDATES ||
				ggpo_->PrepareFrame(nullptr, &idle) != GGPORollback::PrepareResult::Idle ||
				!HistoryCaughtUp())
				return Fail("Live missing-input correction did not finish its eight-frame effect window");
			const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
			controllerSamples_ = history.controllerEnd;
			controllerReplayed_ = history.controllerReplayed;
			if (controller_ && (!controllerInjected_ || !controllerSamples_ || !controllerReplayed_ ||
				!NewPhysicalInputPreserved()))
				return Fail("Local sample history or newly supplied physical input was not retained");
			ggpo_.reset();
			if (!SaveState::RestartPdpRollbackTimelineReplay(timeline_, 1, &error_) || !ReadCut(&cut)) return Fail(error_);
			phase_ = "live-confirmed-reference";
		}
		if (phase_ == "live-confirmed-reference") {
			const u32 frame = cut.slots[0].sequence - first_;
			if (frame > CORRECTION_UPDATES) return Fail("Live confirmed reference skipped its final input cut");
			if (frame == CORRECTION_UPDATES) {
				const u64 ticks = CoreTiming::GetTicks(currentMIPS);
				if (!HistoryCaughtUp()) { HoldNativeUpdate(cut); return true; }
				if (!cut.slots[0].present || !cut.slots[1].present) return Fail("Confirmed reference lacks its next input pair");
				ReadyNativeHead(&cut);
				const auto actual = Fingerprint();
				actualButtons_ = actual.buttons;
				controllerReplayed_ = SaveState::GetPdpRollbackTimelineStats(timeline_).controllerReplayed;
				physicalPreserved_ = NewPhysicalInputPreserved();
				if (controller_ && (!physicalPreserved_ || controllerReplayed_ != 2 * controllerSamples_))
					return Fail("Independent reference lost retained samples or the new physical controls");
				ramMatched_ = actual.ram == expected_.ram;
				registersMatched_ = actual.registers == expected_.registers;
				ticksMatched_ = actual.ticks == expected_.ticks && actual.us == expected_.us;
				if (!ramMatched_ || !registersMatched_ || !ticksMatched_ || !missingNativeUpdates_ || !consumedWhileRemoteAbsent_ || !waitBypasses_ ||
					Core_GetSteppingCounter() != steppingAtCapture_ ||
					!HistoryCaughtUp() ||
					!SaveState::FinishPdpRollbackTimelineAtInputCut(timeline_, first_ + CORRECTION_UPDATES, localSlot_, &error_))
					return Fail("Live correction/reference mismatch: " + error_);
				stopsDuringCorrection_ = Core_GetSteppingCounter() - steppingAtCapture_;
				if (!SaveState::EndPdpRollbackTimeline(timeline_, &error_)) return Fail(error_);
				released_ = SaveState::GetPdpRollbackTimelineStats(timeline_).count == 0;
				timeline_.reset(); RemoveBreakpoint();
				if (shadowTransaction_.active || !userMemory.Free(shadowArena_)) return Fail("Live shadow arena did not release");
				shadowArena_ = 0; done_ = passed_ = true; phase_ = "passed"; WriteReport();
				return true;
			}
			if (!ApplyPair(cut, records_[frame])) return Fail("Could not apply the independent confirmed input pair");
			if (!cut.nativeReady) { currentMIPS->r[MIPS_REG_V0] = 1; ++waitBypasses_; }
			return true;
		}
		// In the live branch only, retain the actual local record before GGPO
		// selects prediction. The local controller is never predicted.
		if (phase_ == "live-predicting") {
			if (!cut.slots[localSlot_ - 1].present) { HoldNativeUpdate(cut); return true; }
			memcpy(records_[ggpo_->GetStats().frame][localSlot_ - 1].data(), Memory::GetPointerUnchecked(cut.slots[localSlot_ - 1].record), 76);
		}
		AdhocControlLease lease;
		if (!lease.Held()) { HoldNativeUpdate(cut); return true; }
		const auto &local = records_[std::min(ggpo_->GetStats().frame, CORRECTION_UPDATES - 1)][localSlot_ - 1];
		if (ggpo_->PrepareFrame(phase_ == "live-predicting" ? &local : nullptr, &prepared_) != GGPORollback::PrepareResult::Ready ||
			!ReadCut(&cut) || cut.slots[0].sequence - first_ != (u32)prepared_.frame || !ApplyPair(cut, prepared_.inputs))
			return Fail("Could not prepare a live shadow frame: " + ggpo_->Error() + " " + error_);
		if (phase_ == "live-correcting") {
			liveCorrectionStarted_ = true;
			if (controller_ && !controllerInjected_) {
				// Change physical input after restore. Old samples must still reproduce
				// the saved head; this new input must survive for subsequent live play.
				__CtrlUpdateButtons(CTRL_SQUARE | CTRL_RIGHT, CTRL_MASK_USER);
				__CtrlSetAnalogXY(0, 1.0f, -1.0f);
				__CtrlSetAnalogXY(1, -1.0f, 1.0f);
				controllerInjected_ = true;
			}
		}
		if (phase_ == "live-predicting" && !cut.slots[2 - localSlot_].present) ++missingNativeUpdates_;
		if (!cut.nativeReady) { currentMIPS->r[MIPS_REG_V0] = 1; ++waitBypasses_; }
		framePending_ = true; WriteReport();
		return true;
	}
	bool CorrectNativeInputs(Tekken6Rollback::ReadinessCut cut) {
		if (!timeline_) {
			if (!warmed_) { warmupFirst_ = cut.slots[0].sequence; warmed_ = true; }
			const auto &remote = cut.slots[2 - cut.localSlot];
			Tekken6Rollback::Input input;
			if (!remote.present || !Tekken6Rollback::Input::FromNormalized(Memory::GetPointerUnchecked(remote.record), 76, &input))
				return Fail("Native GGPO fixture requires a normalized confirmed remote record");
			// Wait for an actual held remote direction/button, so neutral prediction is wrong.
			if (cut.slots[0].sequence - warmupFirst_ < 600 || __CtrlPeekButtons() != 0 || !(input.words[0] | input.words[3])) {
				Resume();
				return true;
			}
			if (shadow_ && !AllocateShadowArena()) return Fail("No game memory available for owned shadow inputs");
			if (!SaveState::BeginPdpRollbackTimeline(&timeline_, 16, 128 * 1024 * 1024, &error_)) {
				Resume();
				return true;
			}
			if (!SaveState::CapturePdpRollbackTimeline(timeline_, 1, &error_))
				return Fail(error_);
			first_ = cut.slots[0].sequence;
			localSlot_ = cut.localSlot;
			steppingAtCapture_ = Core_GetSteppingCounter();
			phase_ = "recording-reference";
			error_.clear();
			WriteReport();
		}
		if (phase_ == "recording-reference") {
			const u32 index = cut.slots[0].sequence - first_;
			if (index > CORRECTION_UPDATES)
				return Fail("Native reference skipped the expected update boundary");
			if (index < CORRECTION_UPDATES) {
				for (size_t slot = 0; slot < 2; ++slot)
					memcpy(records_[index][slot].data(), Memory::GetPointerUnchecked(cut.slots[slot].record), 76);
				if (!ApplyPair(cut, records_[index])) return Fail("Could not stage the native reference input pair");
				Resume();
				return true;
			}
			expected_ = Fingerprint();
			effects_ = SaveState::GetPdpRollbackTimelineStats(timeline_).effectPosition;
			if (!effects_ || !SaveState::RestorePdpRollbackTimeline(timeline_, 1, &error_) || !StartGgpo())
				return Fail("Native GGPO reference setup failed: " + error_);
			phase_ = "predicting";
		}
		if (framePending_) {
			// Readiness can be polled repeatedly before the native input is consumed.
			// A poll is not another simulation update and must never commit a ticket.
			if (cut.slots[0].sequence - first_ == (u32)prepared_.frame) {
				++skippedPolls_;
				Resume();
				return true;
			}
			if (cut.slots[0].sequence - first_ != (u32)prepared_.frame + 1 || !ggpo_->CommitFrame(prepared_.id))
				return Fail("Native GGPO update commit failed: " + ggpo_->Error());
			framePending_ = false;
		}
		if (ggpo_->GetStats().frame == CORRECTION_UPDATES) {
			const auto actual = Fingerprint();
			if (phase_ == "predicting") {
				for (u32 address : {0x08C07860U, 0x08C08190U}) {
					const size_t offset = address - 0x08800000;
					wrongFighter_ |= memcmp(actual.ram.data() + offset, expected_.ram.data() + offset, 0x930) != 0;
				}
				if (!wrongFighter_)
					return Fail("Wrong prediction did not change fighter state");
				if (!HistoryCaughtUp())
					return Fail("Prediction branch did not consume the complete PDP effect head");
				// Deliver the real captured inputs late, and out of order, to GGPO.
				for (int frame = CORRECTION_UPDATES - 1; frame >= 0; --frame) {
					if (!DeliverRecordedConfirmation(frame))
						return Fail("Native GGPO late confirmation rejected");
				}
				phase_ = "correcting";
			} else {
				ramMatched_ = actual.ram == expected_.ram;
				for (size_t offset = 0; offset < actual.ram.size(); offset += 4) {
					const u32 before = Tekken6Rollback::ReadWord(expected_.ram.data() + offset);
					const u32 after = Tekken6Rollback::ReadWord(actual.ram.data() + offset);
					if (before != after) {
						++differentWords_;
						if (differences_.size() < 64) differences_.push_back({0x08800000 + (u32)offset, before, after});
					}
				}
				registersMatched_ = actual.registers == expected_.registers;
				ticksMatched_ = actual.ticks == expected_.ticks && actual.us == expected_.us;
				ggpoStats_ = ggpo_->GetStats();
				if (!ramMatched_ || !registersMatched_ || !ticksMatched_ || ggpoStats_.corrections != 1 || ggpoStats_.replayedFrames != CORRECTION_UPDATES ||
					(boundary_ && Core_GetSteppingCounter() != steppingAtCapture_))
					return Fail("Native GGPO correction did not match the confirmed reference");
				GGPORollback::PreparedFrame idle;
				if (ggpo_->PrepareFrame(nullptr, &idle) != GGPORollback::PrepareResult::Idle ||
					!HistoryCaughtUp() || !SaveState::FinishPdpRollbackTimelineReplay(timeline_, &error_))
					return Fail("Native GGPO correction did not finish at the complete effect head: " + error_);
				stopsDuringCorrection_ = boundary_ ? Core_GetSteppingCounter() - steppingAtCapture_ : 0;
				ggpo_.reset();
				if (!SaveState::EndPdpRollbackTimeline(timeline_, &error_))
					return Fail(error_);
				released_ = SaveState::GetPdpRollbackTimelineStats(timeline_).count == 0;
				timeline_.reset();
				RemoveBreakpoint();
				if (shadowArena_) {
					if (shadowTransaction_.active || !userMemory.Free(shadowArena_)) return Fail("Shadow input arena was not released");
					shadowArena_ = 0;
				}
				done_ = passed_ = true;
				phase_ = "passed";
				WriteReport();
				Resume();
				return true;
			}
		}
		const auto &local = records_[std::min(ggpo_->GetStats().frame, CORRECTION_UPDATES - 1)][localSlot_ - 1];
		if (ggpo_->PrepareFrame(phase_ == "predicting" ? &local : nullptr, &prepared_) != GGPORollback::PrepareResult::Ready)
			return Fail("Native GGPO frame preparation failed: " + ggpo_->Error());
		// Preparing a correction can restore the machine: refresh all native pointers.
		if (!ReadCut(&cut) || !cut.nativeReady || cut.slots[0].sequence - first_ != (u32)prepared_.frame)
			return Fail("Native GGPO prepared frame does not match the restored readiness cut");
		if (!ApplyPair(cut, prepared_.inputs)) return Fail("Could not stage the GGPO native input pair");
		framePending_ = true;
		WriteReport();
		Resume();
		return true;
	}
	void Resume() {
		if (!Core_IsExecutionBoundary()) Core_Resume();
	}
	void RemoveBreakpoint() {
		if (boundaryToken_) {
			Core_ClearExecutionBoundary(boundaryToken_);
			boundaryToken_ = 0;
		} else if (installed_ && !boundary_) {
			g_breakpoints.RemoveBreakPoint(Tekken6Rollback::READINESS_PC);
		}
		installed_ = false;
	}
	bool PeerRetired() const {
		AdhocControlLease lease;
		// The next round can lose its peer before binding a fresh inbox. Carry
		// only the exact peer witnessed by the previous agreed round.
		const auto peerMAC = continuousPeer_ == OnlineInbox::MAC{} && inheritedRound_ ? inheritedRound_->peer : continuousPeer_;
		if (!lease.Held() || peerMAC == OnlineInbox::MAC{}) return false;
		std::unique_lock<std::recursive_mutex> lock(peerlock, std::try_to_lock);
		if (!lock.owns_lock()) return false;
		SceNetEtherAddr mac; memcpy(&mac, peerMAC.data(), sizeof(mac));
		const auto *peer = findFriend(&mac);
		return !peer || peer->last_recv == 0;
	}
	// v1.0.6 (2026-11-12 PC two-instance match): a correction's replay failed
	// mid-match and its pre-correction head could not be recovered, so emulation
	// stopped. The match cannot continue (the machine is not the opponent's),
	// but the game can: close rollback history where it is (or keep the
	// recovered head), mute this opponent in both directions and let Tekken run
	// its own disconnect. The opponent's watchdog sees the silence and hands its
	// side to Tekken the same way. Both players land back in the lobby.
	bool EndMatchInsteadOfStop(const std::string &failurePhase) {
		if (!g_Config.bRollbackEndMatchOnFailure || !automatic_ || !continuous_ || shadowTransaction_.active || continuousReference_)
			return false;
		if (failurePhase != "continuous" && failurePhase != "correcting" && failurePhase != "replaying" && failurePhase != "predicting")
			return false;
		if (!Core_IsStepping() && !Core_IsExecutionBoundary()) return false;
		const auto peerMAC = continuousPeer_ == OnlineInbox::MAC{} && inheritedRound_ ? inheritedRound_->peer : continuousPeer_;
		if (peerMAC == OnlineInbox::MAC{}) return false;
		if (timeline_) {
			std::string detail;
			if (!SaveState::AbandonPdpRollbackTimeline(timeline_, &detail)) {
				cleanupError_ += cleanupError_.empty() ? detail : "; abandon: " + detail;
				return false;
			}
			matchEndAbandonedReplay_ = true;
			timeline_.reset();
		}
		if (shadowArena_ && !userMemory.Free(shadowArena_)) return false;
		shadowArena_ = 0;
		__NetAdhocMuteRollbackPeer(peerMAC.data());
		++failureMatchEnds_;
		matchEndRecoveredHead_ = recovered_;
		released_ = true;
		failureRequiresStop_ = false;
		RemoveBreakpoint();
		done_ = true; phase_ = "match-ended";
		WriteReport();
		// A PDP effect failure pauses the CPU outside the cut; release that stop.
		if (Core_IsStepping()) {
			if (Core_BreakReason() == BreakReason::HLEDebugBreak && !Core_IsExecutionBoundary()) Core_Resume();
			else Resume();
		}
		return true;
	}
	bool PollNativeAbort() {
		// PdpEffectsFailure pauses the CPU. The journal is now closed, so only
		// that specific stop may be released to run the native error handler.
		if (Core_IsStepping() && Core_BreakReason() == BreakReason::HLEDebugBreak && !Core_IsExecutionBoundary())
			Core_Resume();
		if (time_now_d() >= nativeAbortDeadline_ || !PeerRetired()) {
			// Test 86 (Vivo): the opponent's mobile link died, Tekken retired it,
			// and the peer check then failed (a busy lock, or the peer briefly
			// reconnecting), so this stopped emulation: back to the menu. History
			// is already closed and every checkpoint released (native abort is only
			// entered that way), so the game runs its own real state. Hand the match
			// to Tekken instead: rollback stays off for this round, Tekken handles
			// the disconnect, and the next match re-arms once the game goes offline.
			nativeAborting_ = false;
			done_ = true; phase_ = "native-aborted";
			cleanupError_ = time_now_d() >= nativeAbortDeadline_ ?
				"Native abort deadline passed; match handed to the game" :
				"Peer retirement not verified; match handed to the game";
			WriteReport(); return true;
		}
		if (!Memory::IsValidRange(nativeAbortManager_, 112) ||
			Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER) != nativeAbortManager_) {
			nativeAborting_ = false;
			failureRequiresStop_ = true; done_ = true; phase_ = "failed";
			cleanupError_ = "Native abort input manager changed before its offline transition";
			WriteReport(); return false;
		}
		if (Memory::ReadUnchecked_U32(nativeAbortManager_ + 16) == 0) {
			nativeAborting_ = false; nativeAbortExitedOnline_ = true;
			done_ = true; phase_ = "native-aborted";
			WriteReport();
		}
		return true;
	}
	bool DeclineAutomatic(const std::string &reason) {
		if (timeline_ || ggpo_ || relayHeldSceneDeferrals_ || warmupScenesDeferred_ || warmupReadyBypasses_ ||
			(relayStartup_ && relayStartup_->CommitPublished())) return false;
		if (relayOriginHeld_) {
			ReadinessCut cut;
			if (!Core_IsExecutionBoundary() || currentMIPS->pc != READINESS_PC || !ReadCut(&cut)) return false;
			// Restore the cached decision we replaced, rather than inferring native
			// readiness from record presence during a declined attempt.
			Memory::WriteUnchecked_U32(relayOriginalReady_ ? 1 : 0, cut.manager + 12);
			currentMIPS->r[MIPS_REG_V0] = relayOriginalReady_ ? 1 : 0;
		}
		if (relayStartup_ && inboxToken_) {
			GGPORollback::RelayHandshakeMessage::Packet cancel;
			if (relayStartup_->CancelPacket(&cancel)) __NetAdhocSendTekkenRollbackControl(inboxToken_, cancel.data(), cancel.size());
		}
		if (inboxToken_) { __NetAdhocStopTekkenInputInbox(inboxToken_); inboxToken_ = 0; }
		if (shadowArena_) { if (!userMemory.Free(shadowArena_)) return false; shadowArena_ = 0; }
		RemoveBreakpoint(); done_ = released_ = true; error_ = reason; phase_ = "native-fallback";
		if (automatic_) { fallbackAt_ = time_now_d(); ++automaticFallbackStreak; }
		WriteReport();
		return true;
	}
	// The two divergences seen so far (2026-12-15) differed from the recording by
	// about one frame of emulated ticks; record what replay was doing at the time.
	void NoteDivergenceContext() {
		const auto stats = ggpo_ ? ggpo_->GetStats() : GGPORollback::Stats{};
		divergenceContextAtFailure_ = StringFromFormat(
			"replaying=%d window=%u..%u ggpoFrame=%d confirmed=%d lastCorrection=%d corrections=%llu replayedFrames=%llu "
			"delay=%d checkpoint=%d replayStride=%d pace=%.3f soft=%.3f adv=%.3f tier=%d",
			Replaying() ? 1 : 0, (unsigned)continuousReplayWindow_.first, (unsigned)continuousReplayWindow_.head,
			stats.frame, stats.confirmedFrame, stats.lastCorrectionFrames,
			(unsigned long long)stats.corrections, (unsigned long long)stats.replayedFrames,
			stats.localDelayFrames, (int)continuousCheckpointInterval_, continuousReplayCheckpointInterval_,
			paceSync_.Factor(), leadPacer_.Factor(), advantageSync_.Factor(), localPerfTier_);
		WARN_LOG(Log::sceNet, "Rollback replay divergence context: %s", divergenceContextAtFailure_.c_str());
	}
	bool Fail(const std::string &error) {
		if (automatic_ && DeclineAutomatic(error)) return true;
		if (automatic_ && !timeline_ && relayStartup_ && inboxToken_) {
			GGPORollback::RelayHandshakeMessage::Packet cancel;
			if (relayStartup_->CancelPacket(&cancel)) __NetAdhocSendTekkenRollbackControl(inboxToken_, cancel.data(), cancel.size());
		}
		error_ = error;
		const std::string failurePhase = phase_;
		timelineFailureAtFailure_ = SaveState::GetPdpRollbackTimelineStats(timeline_).timelineFailureReason;
		transportInvalidationAtFailure_ = __NetAdhocPdpInvalidationReason();
		transportRetirementAtFailure_ = __NetAdhocPdpRetirementContext();
		const bool continuationFailure = error == "Agreed round continuation lost its reset manager or input generation" &&
			inheritedRound_ && phase_ == "waiting" && RoundContinuationManagerValid();
		bool nativeOffline = false;
		if ((error == "Stopped outside the verified native online readiness cut" || continuationFailure) &&
			Core_IsExecutionBoundary() && currentMIPS->pc == Tekken6Rollback::READINESS_PC &&
			currentMIPS->r[MIPS_REG_V0] == 1 &&
			Memory::IsValidRange(Tekken6Rollback::INPUT_MANAGER_POINTER, 4)) {
			const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
			nativeOffline = !(manager & 3) && manager >= 0x08800000 && manager <= 0x0A000000 - 112 &&
				manager == currentMIPS->r[MIPS_REG_A0] && Memory::IsValidRange(manager, 112) &&
				Memory::ReadUnchecked_U32(manager + 8) == 1 && Memory::ReadUnchecked_U32(manager + 16) == 0;
		}
		const bool transportFailure = error == "Native PDP replay failed: PDP transport epoch changed during the retained window" ||
			error == "Relay rollback control connection failed after activation" ||
			error == "Continuous native inbox binding changed or faulted" ||
			error == "Owned prediction wait lost its native receive socket" ||
			error == OPPONENT_GONE_ERROR ||
			(error == "Native PDP or controller history diverged before the next input cut" &&
				SaveState::GetPdpRollbackTimelineStats(timeline_).effectFailureReason == "PDP transport epoch changed during the retained window");
		// Test 40 reached native offline mode at the next-round cut with no
		// new timeline or delayed inputs. A peer-side exit may retire its wire
		// first; neither case makes a changed manager or live replay runnable.
		const bool continuationTransportFailure = continuationFailure && __NetAdhocTekkenRoundWireStats()[0] == 0;
		const bool startupTransportFailure = continuationTransportFailure ||
			((error == "Owned 1F warmup inbox changed or faulted" ||
			  error == "Owned 1F warmup inbox changed while retiring observer copies") &&
			 continuousInboxFailure_.fault == OnlineInbox::Fault::SessionChanged);
		// No restored machine state or staged input may escape to native I/O.
		// A live branch with its shadow closed can let Tekken handle a disconnect,
		// including automatic 1F sessions; later rearm negotiates a fresh epoch.
		// An opponent silent for OpponentGoneWatchdog::GoneSeconds has quit even
		// when the lobby has not yet dropped it: let Tekken handle the disconnect.
		const bool retiredPeer = error == OPPONENT_GONE_ERROR || error == NATIVE_RESET_DISCONNECT_ERROR ||
			((transportFailure || startupTransportFailure) && PeerRetired());
		NativeStartupAbortState startupAbort{
			automatic_, continuous_, phase_ == "continuous-route" || continuationFailure, startupTransportFailure, retiredPeer,
			bool(timeline_), bool(ggpo_), delayConfigReady_, framePending_, simulationTicket_, warmupScene_.Pending(),
			shadowTransaction_.active, continuousReference_, Replaying()};
		startupAbort.nativeOffline = continuationFailure && nativeOffline;
		auto waitingForStartupPeer = startupAbort;
		waitingForStartupPeer.peerRetired = true;
		const bool startupAbortScope = CanAbortNativeStartup(waitingForStartupPeer);
		if (automatic_ && continuous_ && ((phase_ == "continuous" && transportFailure) || startupAbortScope) && !retiredPeer &&
			!Replaying() && !continuousReference_ && !shadowTransaction_.active) {
			// Route retirement invalidates the epoch before publishing the peer
			// list change. Yield without guest work so its worker can finish.
			if (!nativeDisconnectWaitDeadline_) nativeDisconnectWaitDeadline_ = time_now_d() + 2.0;
			if (time_now_d() < nativeDisconnectWaitDeadline_) {
				nativeDisconnectReason_ = error;
				nativeDisconnectPending_ = true;
				++nativeDisconnectRetirementWaits_;
				if (Core_IsExecutionBoundary()) {
					++hostSleeps_;
					sleep_ms(1, "rollback-peer-retirement");
					return Core_NextFrame();
				}
				return true;
			}
		}
		nativeDisconnectPreflight_ = {automatic_ ? 1U : 0U, oneFrameRequested_ ? 1U : 0U,
			phase_ == "continuous" ? 1U : 0U, Replaying() ? 1U : 0U, continuousReference_ ? 1U : 0U,
			shadowTransaction_.active ? 1U : 0U, simulationTicket_ ? 1U : 0U, retiredPeer ? 1U : 0U,
			transportFailure ? 1U : 0U, nativeOffline ? 1U : 0U, Core_IsExecutionBoundary() ? 1U : 0U,
			Core_IsStepping() ? 1U : 0U};
		const bool abortUnstarted = CanAbortNativeStartup(startupAbort);
		const bool nativeAbortCandidate = abortUnstarted || ((automatic_ || !oneFrameRequested_) && continuous_ && phase_ == "continuous" &&
			!Replaying() && !continuousReference_ && !shadowTransaction_.active && (nativeOffline || retiredPeer));
		if (nativeAbortCandidate && !Core_IsExecutionBoundary() && !Core_IsStepping()) {
			nativeDisconnectReason_ = error;
			nativeDisconnectPending_ = true;
			return true;
		}
		if (abortUnstarted && relayOriginHeld_) {
			// Only release the exact cached native decision at its unchanged cut.
			// Missing/malformed inputs or a changed scene are never made runnable.
			if (currentMIPS->pc != READINESS_PC || !Core_IsExecutionBoundary() || !RelaySceneHoldValid()) {
				failureRequiresStop_ = done_ = true;
				phase_ = "failed"; cleanupError_ = "Disconnected startup lost its original held input cut";
				RemoveBreakpoint(); WriteReport(); return false;
			}
			Memory::WriteUnchecked_U32(relayOriginalReady_ ? 1 : 0, relayHoldManager_ + 12);
			currentMIPS->r[MIPS_REG_V0] = relayOriginalReady_ ? 1 : 0;
			relayOriginHeld_ = false;
		}
		nativeDisconnectPending_ = false;
		const bool discardCorrection = correction_ && (phase_ == "correcting" || live_);
		if (ggpo_) ggpoStats_ = ggpo_->GetStats();
		if (continuous_ && Memory::IsValidRange(Tekken6Rollback::INPUT_MANAGER_POINTER, 4)) {
			const u32 manager = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
			if (Memory::IsValidRange(manager, 112))
				for (u32 i = 0; i < 28; ++i) continuousFailureManager_[i] = Memory::ReadUnchecked_U32(manager + i * 4);
			const auto history = SaveState::GetPdpRollbackTimelineStats(timeline_);
			continuousFailureEffect_ = history.effectPosition;
		}
		ggpo_.reset();  // Release callback handles before recovering/closing their provider.
		// A failed session must not keep harvesting packets for its retired match.
		// This does not make a speculative checkpoint safe to resume.
		if (inboxToken_) {
			__NetAdhocStopTekkenInputInbox(inboxToken_);
			inboxToken_ = 0;
		}
		bool safe = true;
		if (abortUnstarted) released_ = true;  // This attempt never created timeline/callback state.
		if (timeline_) {
			// A failed live recording has no rewind to undo. Close it without
			// restoring a checkpoint across a retired transport. End still rejects
			// an unfinished network/controller replay; the stop guard below remains.
			if (phase_ == "replaying" || phase_ == "predicting" || phase_ == "correcting" || SaveState::IsPdpRollbackTimelineReplaying(timeline_)) {
				recovered_ = (Core_IsStepping() || Core_IsExecutionBoundary()) && SaveState::RecoverPdpRollbackTimeline(timeline_, &cleanupError_);
				safe = recovered_;
			} else {
				safe = SaveState::EndPdpRollbackTimeline(timeline_, &cleanupError_);
			}
			if (safe) {
				released_ = SaveState::GetPdpRollbackTimelineStats(timeline_).count == 0;
				timeline_.reset();
			}
		}
		// A retired opponent or verified native offline transition may use the
		// game's error path after closing live history. Never resume a replay.
		if (nativeAbortCandidate && safe && released_ && !timeline_ &&
			Memory::IsValidRange(Tekken6Rollback::INPUT_MANAGER_POINTER, 4)) {
			nativeAbortManager_ = Memory::ReadUnchecked_U32(Tekken6Rollback::INPUT_MANAGER_POINTER);
			if (Memory::IsValidRange(nativeAbortManager_, 112) &&
				(!shadowArena_ || userMemory.Free(shadowArena_))) {
				shadowArena_ = 0;
				RemoveBreakpoint();
				nativeStartupAborted_ = abortUnstarted;
				nativeAborting_ = !nativeOffline; nativeAbortDeadline_ = time_now_d() + 30.0;
				nativeAbortExitedOnline_ = nativeOffline;
				done_ = nativeOffline;
				phase_ = nativeOffline ? "native-aborted" : "native-aborting"; WriteReport();
				return true;
			}
		}
		// A failed correction may recover a speculative head. Discard this owned
		// test process instead of resuming that state against the real peer.
		if (discardCorrection || shadowTransaction_.active || oneFrameRequested_) safe = false;
		// v1.0.6: never resume against the peer, but end the match rather than
		// stopping emulation (2026-11-12 PC: back to the PPSSPP menu).
		if (!safe && EndMatchInsteadOfStop(failurePhase)) return true;
		failureRequiresStop_ = !safe;
		RemoveBreakpoint();
		done_ = true; phase_ = "failed"; WriteReport();
		if (safe && Core_IsStepping()) {
			Resume();
		}
		return safe;
	}
	// Hybrid netcode state, in both the compact and the full round report.
	void WriteHybridFields(json::JsonWriter &j) const {
		j.writeUint("nativeSampleLead", nativeSampleLead_);
		j.writeUint("offlineCutsBeforeStart", offlineCutsBeforeStart_);
		j.writeUint("roundDrainRebases", roundDrainRebases_);
		j.writeBool("roundStartedFirst", startedFirst_);
		j.writeFloat("roundStartAlignMs", startAlignMs_);
		j.writeFloat("rollbackMemorySetupMs", memorySetupMs_);  // Before the start agreement...
		j.writeUint("rollbackMemorySetupSteps", memorySetupSteps_);
		j.writeFloat("rollbackTimelineBeginMs", timelineBeginMs_);  // ...and after it.
		j.writeInt("relayDelayProposal", relayDelayProposal_);
		j.writeString("rollbackProfile", RollbackProfileName((RollbackProfile)selectedProfile_));
		j.writeInt("peerRollbackProfile", peerProfile_);
		j.writeInt("delayMaxAllowed", delayMaxAllowed_);
		j.writeInt("failureMatchEnds", failureMatchEnds_);
		j.writeBool("matchEndAbandonedReplay", matchEndAbandonedReplay_);
		j.writeBool("matchEndRecoveredHead", matchEndRecoveredHead_);
		{
			const auto muted = __NetAdhocMutedPeerStats();
			j.writeString("mutedPeerColumns", "active,droppedReceives,droppedSends");
			j.pushArray("mutedPeer");
			for (uint64_t value : muted) j.writeFloat((double)value);
			j.pop();
		}
		j.writeBool("delayUsedNetwork", delayNetUsed_);
		j.writeBool("delayUsedPreviousRound", delayLagUsed_);
		// This session's own ping test before round 1 (empty when an earlier ping was reused).
		j.writeString("roundOnePingColumns", "ms,counted");
		std::string roundOnePings;
		for (size_t i = 0; i < preProbeTracker_.Replies(); ++i)
			roundOnePings += StringFromFormat("%s%.1f,%d", i ? ";" : "", preProbeTracker_.At(i).rttMs, (int)preProbeTracker_.At(i).counted);
		j.writeString("roundOnePings", roundOnePings);
		j.writeFloat("roundOnePingRttMs", roundOneRttMs_);
		j.writeFloat("roundOnePingJitterMs", roundOneJitterMs_);
		j.writeFloat("netRttSmoothedMs", netMeter.RttMs());
		j.writeFloat("netRttSteadyMs", netMeter.RttFor(Tekken6Rollback::RollbackProfile::STANDARD));
		j.writeFloat("netJitterMs", netMeter.JitterMs());
		j.writeUint("netRttSamples", netMeter.Samples());
		j.writeInt("peerMaxDelayFrames", delayCapabilityMax);
		j.writeFloat("timeSyncFactor", paceSync_.Factor());
		j.writeFloat("timeSyncTarget", paceSync_.Target());
		j.writeFloat("timeSyncMaxFactor", paceSync_.MaxFactorSeen());
		j.writeBool("softPacingEnabled", g_Config.bRollbackSoftPacing);
		j.writeFloat("ownedSenderOtherPlayerSends", (double)__NetAdhocOwnedSenderOtherPlayerSends());
		j.writeFloat("ignoredOtherPeerChanges", (double)__NetAdhocIgnoredOtherPeerChanges());
		j.writeUint("nativeResetDisconnectHandoffs", nativeResetDisconnectHandoffs_);
		j.writeInt("replayCheckpointStride", continuousReplayCheckpointInterval_);
		j.writeFloat("softPacingFactor", leadPacer_.Factor());
		j.writeFloat("softPacingMaxFactor", leadPacer_.MaxFactorSeen());
		j.writeFloat("softPacingFrames", (double)leadPacer_.PacedFrames());
		j.writeFloat("advSyncFactor", advantageSync_.Factor());
		j.writeFloat("advSyncMaxFactor", advantageSync_.MaxFactorSeen());
		j.writeFloat("advSyncLocalLead", advantageSync_.LocalSmoothedLead());
		j.writeFloat("advSyncPeerLead", peerAdvantageValid_ ? peerAdvantageFrames_ : -1.0);
		j.writeFloat("advSyncPacedFrames", (double)advantageSync_.PacedFrames());
		j.writeBool("advHoldEnabled", g_Config.bRollbackAdvantageHold);
		j.writeString("advHoldGauge", "rollback-depth");
		j.writeFloat("advHoldLocalDepth", advantageHold_.LocalDepth());
		j.writeFloat("advHoldPeerDepth", peerDepthValid_ ? peerDepth_ : -1.0);
		j.writeFloat("advHoldDepthReports", (double)depthReportsReceived_);
		{
			// Each hold: gap (frames) when taken and FrameAdvantageHold::TraceAfterSeconds later.
			j.writeString("advHoldTraceColumns", "atSec,gapBefore,localDepth,peerDepth,gapAfter(-99 = not yet)");
			std::string out;
			for (const auto &e : advantageHold_.Trace()) {
				char row[96];
				snprintf(row, sizeof(row), "%.2f,%.2f,%.2f,%.2f,%.2f;", e.at, e.before, e.localDepth, e.peerDepth, e.measured ? e.after : -99.0);
				out += row;
			}
			j.writeString("advHoldTrace", out);
		}
		j.writeFloat("advHoldCount", (double)advantageHold_.Holds());
		j.writeFloat("advHoldAhead", advantageHold_.Ahead());
		j.writeFloat("advHoldAheadMax", advantageHold_.AheadMax());
		j.writeFloat("advHoldAheadAvg", advantageHold_.AheadAverage());
		// Phase nudge, real game speed and input ledger (2026-12-22).
		j.writeBool("phaseNudgeEnabled", g_Config.bRollbackPhaseNudge);
		j.writeFloat("highPingPaceSeconds", highPingPacer_.Seconds());
		j.writeFloat("highPingPaceMaxFactor", highPingPacer_.MaxFactorSeen());
		j.writeFloat("phaseNudgeFactor", phaseNudge_.Factor());
		j.writeFloat("phaseNudgeSeconds", phaseNudge_.NudgedSeconds());
		j.writeFloat("phaseNudgeStrongSeconds", phaseNudge_.StrongNudgeSeconds());
		j.writeFloat("phaseGapAvgFrames", phaseNudge_.GapAverage());
		j.writeFloat("phaseGapOver1Pct", phaseNudge_.OverOnePercent());
		j.writeFloat("phaseGapOver2Pct", phaseNudge_.OverTwoPercent());
		{
			std::string out;
			for (int16_t v : phaseNudge_.Timeline()) out += std::to_string(v) + ",";
			j.writeString("phaseAheadX10PerSecond", out);
		}
		j.writeFloat("gameSpeedFps", perfEvents_.GameSpeedFps());
		j.writeFloat("hostDroppedMsSinceLaunch", __DisplayRollbackDroppedMs());
		const auto cores = RollbackFastCores::GetStats();
		j.writeString("fastCoresColumns", "mask(0 = not used),errno,liveFramesOnFastCores,liveFramesOnSlowCores,averageMHz,hottestThermalStatus,awakeMs");
		j.pushArray("fastCores");
		for (double value : {(double)cores.mask, (double)cores.error, (double)cores.fastFrames, (double)cores.slowFrames,
			cores.averageMHz, (double)cores.hottest, (double)cores.awakeUs / 1000.0}) j.writeFloat(value);
		j.pop();
		j.writeFloat("replayVblanksSinceLaunch", (double)__DisplayRollbackReplayVblanks());
		j.writeFloat("localInputsRestored", (double)localLedger_.Restored());
		j.writeString("earlyInputColumns", "sent,sentAtFlip,received,inputsThatArrivedFirst");
		j.pushArray("earlyInputs");
		for (u64 value : {earlySent_, earlySentAtFlip_, earlyReceived_, earlyFirst_}) j.writeFloat((double)value);
		j.pop();
		j.writeFloat("earlyInputLeadAvgMs", earlyLeads_ ? earlyLeadMs_ / (double)earlyLeads_ : 0.0);  // Sent this long before the flip.
		j.writeUint("localInputLastRestored", localLedger_.LastRestored());
		j.writeUint("localRecordsKept", localRecordsKept_);  // Updates whose replayed pad sample differed from the first one.
		j.writeBool("advSyncApplied", g_Config.bRollbackAdvantageSync);  // v1.0.7: arrival-lateness gauge
		j.writeBool("advSyncSlowerPeer", advSyncSlowerPeer_);  // narrow balancer active against this peer
		const auto udpStats = UdpP2P::Global().GetStats();
		j.writeBool("udpP2pEnabled", g_Config.iRollbackTransport == 0);
		j.writeBool("udpP2pConnected", udpStats.connected);
		j.writeBool("udpP2pDirectLan", udpStats.directLan);
		j.writeBool("udpP2pStunResolved", udpStats.stunResolved);
		j.writeFloat("udpP2pInputsSent", (double)udpStats.inputsSent);
		j.writeFloat("udpP2pInputsReceived", (double)udpStats.inputsReceived);
		j.writeFloat("udpP2pControlsReceived", (double)udpStats.controlsReceived);
		j.writeFloat("peerCapabilityFps", peerPaceFps_);
		j.writeFloat("peerCapabilityAgeMs", peerPaceAt_ > 0.0 ? (time_now_d() - peerPaceAt_) * 1000.0 : -1.0);
		j.writeFloat("localCapabilityFps", __DisplayRollbackCapabilityFps());
		j.writeUint("paceReportsSent", paceReportsSent_);
		j.writeUint("paceReportsReceived", paceReportsReceived_);
		j.writeFloat("adaptiveDrawSkippedWaitFrames", (double)__DisplayRollbackSkippedWaitFrames());
		// Network statistics overlay diagnostics.
		const auto stats = GetRollbackMetrics().Read();
		j.writeBool("netStatsSession", statsSession_ != 0);
		j.writeBool("netStatsPeerKnown", continuousPeer_ != OnlineInbox::MAC{});
		j.writeBool("netStatsActive", stats.active);
		j.writeInt("netStatsRttMs", stats.pingMs ? (int)*stats.pingMs : -1);
		j.writeInt("netStatsDelayFrames", stats.delayFrames ? (int)*stats.delayFrames : -1);
		j.writeInt("netStatsRollbackFrames", (int)stats.rollbackFrames);
		j.writeInt("netStatsTransport", (int)stats.transport);
		j.writeInt("netStatsPerfStatus", (int)stats.perfStatus);
		j.writeBool("localPerfValid", localPerfValid_);
		j.writeInt("localPerfTier", localPerfTier_);
		j.writeFloat("localPerfCapFps", localPerfCapFps_);
		j.writeFloat("localPerfP90WorkMs", localPerfP90WorkMs_);
		WriteReportDeviceInfo(j);
		j.writeInt("localPerfUnstablePct", localPerfUnstablePct_);
		j.writeBool("peerPerfValid", peerPerfValid_);
		j.writeInt("peerPerfTier", peerPerfTier_);
		j.writeFloat("peerPerfCapFps", peerPerfCapFps_);
		j.writeUint("netStatsOverlayCalls", GetRollbackMetrics().OverlayCalls());
		j.writeUint("netStatsOverlayDrawn", GetRollbackMetrics().OverlayDrawn());
		j.writeInt("netStatsPosition", g_Config.iRollbackStatsPosition);
		{
			std::string geometry;
			for (float v : GetRollbackMetrics().OverlayGeometry()) {
				if (!geometry.empty()) geometry += ",";
				geometry += std::to_string((int)v);
			}
			j.writeString("netStatsGeometry", geometry);  // ui w,h presenter w,h display w,h dp w,h rect x,y,w,h safe x,y,w,h
		}
	}
	void WritePerformanceReportFields(json::JsonWriter &j) const {
		const auto copy = SaveState::GetPdpRollbackMemoryCopyStats();
		j.writeString("ramCopyPolicy", copy.bytes ? "measured-owner-or-helpers" : "inactive");
		const auto storage = SaveState::GetPdpRollbackTimelineStats(timeline_);
		j.writeString("snapshotSerialization", storage.ownedFlatStorage && Memory::g_MemorySize == 32 * 1024 * 1024 &&
			g_Config.bEnableTekken6Rollback && !g_Config.bTekken6RollbackVerifyCorrections &&
			!g_Config.bTekken6RollbackTerminalProbe && g_paramSFO.GetDiscID() == "ULUS10466" ?
			"bounded-single-pass40MiB" : "measure-and-save");
		// Restores that write only changed RAM blocks: how much changed, how long it took.
		const auto restore = SaveState::GetPdpRollbackRestoreCopyStats();
		j.writeString("ramRestoreDeltaColumns", "restores,bytes,changedBytes,totalUs");
		j.pushArray("ramRestoreDelta");
		for (double value : {(double)restore.count, (double)restore.bytes, (double)restore.changedBytes, (double)restore.totalUs}) j.writeFloat(value);
		j.pop();
		{
			const auto delta = SaveState::GetPdpRollbackCaptureDeltaStats();
			j.writeString("ramCaptureDeltaColumns", "compared,changedPages,totalPages,maxChangedPages,captureIdGap,compareUs");
			j.pushArray("ramCaptureDelta");
			for (double value : {(double)delta.compared, (double)delta.changedPages, (double)delta.totalPages, (double)delta.maxChangedPages,
				(double)delta.captureIdGap, (double)delta.compareUs}) j.writeFloat(value);
			j.pop();
		}
		{
			const auto track = SaveState::GetPdpRollbackWriteTrackerStats();
			j.writeBool("ramWriteTrackingEnabled", g_Config.bRollbackWriteTracking);
			j.writeString("ramWriteTrackerColumns", "attached,attachFailures,intervals,faults,prepares,markerOpens,verified,trackedPages,actualPages,missedPages,pageSize,"
				"partialCaptures,fullCaptures,copiedPages,captureRepairs,partialRestores,skippedRestorePages");
			j.pushArray("ramWriteTracker");
			for (double value : {track.attached ? 1.0 : 0.0, (double)track.attachFailures, (double)track.intervals, (double)track.faults,
				(double)track.prepares, (double)track.markerOpens, (double)track.verified, (double)track.trackedPages,
				(double)track.actualPages, (double)track.missedPages, (double)track.pageSize,
				(double)track.partialCaptures, (double)track.fullCaptures, (double)track.copiedPages, (double)track.captureRepairs,
				(double)track.partialRestores, (double)track.skippedRestorePages}) j.writeFloat(value);
			j.pop();
			// v1.0.7 sampled write-granularity diagnostics (see PdpRollbackWriteTrackerStats).
			j.writeString("snapshotDiffColumns", "samples,copiedBlocks,diff4K,diff16K,diff32K,vramDiff4K");
			j.pushArray("snapshotDiff");
			for (double value : {(double)track.diagSamples, (double)track.diagCopiedBlocks, (double)track.diagDiff4K,
				(double)track.diagDiff16K, (double)track.diagDiff32K, (double)track.diagVramDiff4K}) j.writeFloat(value);
			j.pop();
			j.writeFloat("ramPins", (double)track.pins);
			j.writeFloat("ramPinnedBlocks", (double)track.pinnedBlocks);
			j.writeString("vramWriteTrackerColumns", "attached,faults,partialCaptures,capturePages,partialRestores,restorePages,repairs");
			j.pushArray("vramWriteTracker");
			for (double value : {track.vramAttached ? 1.0 : 0.0, (double)track.vramFaults, (double)track.vramPartialCaptures,
				(double)track.vramCapturePages, (double)track.vramPartialRestores, (double)track.vramRestorePages, (double)track.vramRepairs}) j.writeFloat(value);
			j.pop();
		}
		j.writeString("ramCopyPolicyColumns", "revision,bytes,parts,preferOwner,calibrating,ownerSamples,helperSamples,ownerMedianUs,helperMedianUs");
		j.pushArray("ramCopyPolicyStats");
		for (double value : {(double)copy.revision, (double)copy.bytes, (double)copy.parts, copy.preferOwner ? 1.0 : 0.0,
			copy.calibrating ? 1.0 : 0.0, (double)copy.ownerSamples, (double)copy.helperSamples, copy.ownerMedianUs, copy.helperMedianUs}) j.writeFloat(value);
		j.pop();
		j.writeString("hostWorkTimingRows", "capture,restore,release,fingerprint,correction,reference");
		j.writeString("hostWorkTimingColumns", "count,totalUs,maximumUs,lastUs");
		j.pushArray("hostWorkTiming");
		for (const auto *timing : {&captureTiming_, &restoreTiming_, &releaseTiming_, &fingerprintTiming_, &correctionTiming_, &referenceTiming_}) {
			j.pushArray(); j.writeFloat((double)timing->count); j.writeFloat(timing->totalUs);
			j.writeFloat(timing->maximumUs); j.writeFloat(timing->lastUs); j.pop();
		}
		j.pop();
		j.writeString("captureStageTimingColumns", "count,totalUs,maximumUs,lastUs");
		j.pushArray("captureStageTiming");
		// The timeline (and its timings) ends at the round reset, before the
		// round's last report; keep the latest non-empty set for that report.
		{
			auto current = SaveState::GetPdpRollbackCaptureTimings(timeline_);
			if (!current.empty()) lastStageTimings_ = std::move(current);
		}
		for (const auto &stage : lastStageTimings_) {
			j.pushDict(); j.writeString("stage", stage.name);
			j.writeString("pass", stage.mode == PointerWrap::MODE_MEASURE ? "measure" : stage.mode == PointerWrap::MODE_WRITE ? "write" : stage.mode == PointerWrap::MODE_READ ? "read" : "native");
			j.pushArray("timing"); j.writeFloat((double)stage.count); j.writeFloat(stage.totalUs);
			j.writeFloat(stage.maximumUs); j.writeFloat(stage.lastUs); j.pop(); j.pop();
		}
		j.pop();
		j.pushArray("reportTiming"); j.writeFloat((double)reportTiming_.count); j.writeFloat(reportTiming_.totalUs);
		j.writeFloat(reportTiming_.maximumUs); j.writeFloat(reportTiming_.lastUs); j.pop();
		const auto io = normalReportWriter_ ? normalReportWriter_->GetStats() : RollbackReportWriter::Stats{};
		j.writeString("reportWriterColumns", "submitted,completed,coalesced,failures");
		j.pushArray("reportWriter");
		for (u64 value : {io.submitted, io.completed, io.coalesced, io.failures}) j.writeFloat((double)value);
		j.pop();
		j.writeString("reportWriterTimingColumns", "count,totalUs,maximumUs,lastUs");
		j.pushArray("reportWriterTiming"); j.writeFloat((double)io.completed); j.writeFloat(io.totalUs);
		j.writeFloat(io.maximumUs); j.writeFloat(io.lastUs); j.pop();
		j.writeUint("relayPdpRevives", aemu_post_office_pdp_revives());
		j.writeUint("relaySilenceKicks", relaySilence_.Kicks());
		j.writeUint("opponentGoneHandoffs", opponentGoneHandoffs_);
		j.writeUint("offlineRoundHandoffs", offlineRoundHandoffs_);
		j.writeUint("relaySilenceKickFailures", relaySilence_.Failures());
		j.writeUint("relaySendStallKicks", relaySendStall_.Kicks());
		j.writeUint("relaySendStallKickFailures", relaySendStall_.Failures());
		j.writeUint("relayMainStallKicks", relayMainStall_.Kicks());
		j.writeUint("relayMainStallKickFailures", relayMainStall_.Failures());
		j.writeString("replayGpuColumns", "fbosCreated,texturesDecoded,uploads,blockingReadbacks,readbacks,blockTransfers,drawCalls");
		j.pushArray("replayGpu"); for (u64 value : replayGpuTotals_) j.writeFloat((double)value); j.pop();
		RollbackReplayProfiler::SetCorrectionActive(false);
		RollbackReplayProfiler::WriteReport(j);
		j.writeString("rollbackRenderTargets", "retained-across-owned-restores");
		j.writeFloat("predictionWaitPolls", (double)predictionWaitPolls_);
		j.writeFloat("hostSleeps", (double)hostSleeps_);
		j.writeUint("deferredReplayReports", deferredReplayReports_);
		// hostUs uses the same clock as the events; unixUs aligns them with
		// external FPS recorders.
		j.pushArray("performanceEventClock");
		j.writeFloat(time_now_d() * 1000000.0); j.writeFloat(time_now_unix_utc() * 1000000.0); j.pop();
		j.writeFloat("performanceEventCount", (double)perfEvents_.Count());
		j.writeString("performanceEventKinds", "1correctionStart,2restore,3capture,4correctionEnd,5predictionWait,6reportBuild,7fps");
		j.writeString("performanceEventColumns", "hostUs,kind,frame,a,b,durationUs,guestUs");
		j.writeString("performanceEvents", FormatPerformanceEvents());
		j.writeString("spikeTimelineColumns", "second,liveFrames,fps100,vps100,corrections,maxDepth,correctionUs,maxCorrectionUs,"
			"waits,waitUs,maxWaitUs,captureUs,rttMs,jitterMs,simDelayMs,maxPace1000,droppedMs,slowCoreFrames");
		j.writeString("spikeTimeline", FormatSpikeTimeline());
		WriteFreezeWaits(j);
	}
	void WriteFreezeWaits(json::JsonWriter &j) const {
		// sendQueue: 0 not looked, 1 unknown, 2 empty, 3 pending. Producer/cursor:
		// a local cursor behind its producer means local input not yet sent.
		j.writeString("freezeWaitsColumns", "atSec,sequence,durationMs,waits,sleeps,guestMs,"
			"firstLocalPresent,firstRemotePresent,firstLocalProducer,firstLocalCursor,firstRemoteProducer,"
			"lastLocalPresent,lastRemotePresent,lastLocalProducer,lastLocalCursor,lastRemoteProducer,"
			"recoverySends,udpSent,udpReceived,holds,relayRoute,udpConnected,sendQueue,unpacedPolls,"
			"pollGapMs,unconfirmedMs,confirms,serverSilentMs,pingMs,side");
		// side: what stopped, as seen from here. If both devices say other-side, the
		// server between them did.
		j.writeString("freezeSides", "0 unknown,1 this device,2 this device's connection,3 the other side or the server");
		j.writeUint("freezeWaitCount", freezeCount_);
		std::string out;
		const size_t n = std::min<size_t>(freezeCount_, freezeRecords_.size());
		for (size_t i = freezeCount_ - n; i < freezeCount_; ++i) {
			const FreezeRecord &r = freezeRecords_[i % freezeRecords_.size()];
			char row[400];
			snprintf(row, sizeof(row), "%.2f,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%d,%u,%u;",
				r.atSec, r.sequence, r.durationMs, r.waits, r.sleeps, r.guestMs,
				r.first.localPresent, r.first.remotePresent, r.first.localProducer, r.first.localCursor, r.first.remoteProducer,
				r.last.localPresent, r.last.remotePresent, r.last.localProducer, r.last.localCursor, r.last.remoteProducer,
				r.recoverySends, r.udpSent, r.udpReceived, r.holds, r.relayRoute, r.udpConnected, r.sendQueue, r.unpacedPolls,
				r.link.PollGapMs(), r.link.UnconfirmedMs(), r.link.Confirms(), r.link.ServerSilentMs(), r.pingMs, r.side);
			out += row;
		}
		j.writeString("freezeWaits", out);
	}
	std::string FormatSpikeTimeline() const {
		const auto &timeline = perfEvents_.Timeline();
		std::string out;
		out.reserve(timeline.Size() * 64);
		char row[192];
		for (size_t i = 0; i < timeline.Size(); ++i) {
			const auto &s = timeline.Index(i);
			snprintf(row, sizeof(row), "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u;", s.second, s.liveFrames, s.fps100, s.vps100,
				s.corrections, s.maxDepth, s.correctionUs, s.maxCorrectionUs, s.waits, s.waitUs, s.maxWaitUs, s.captureUs,
				s.rttMs, s.jitterMs, s.simDelayMs, s.maxPace1000, s.droppedMs, s.slowCoreFrames);
			out += row;
		}
		return out;
	}
	std::string FormatPerformanceEvents() const {
		std::string out;
		out.reserve(perfEvents_.Size() * 48);
		char row[96];
		for (size_t i = 0; i < perfEvents_.Size(); ++i) {
			const auto &e = perfEvents_.At(i);
			snprintf(row, sizeof(row), "%llu,%u,%u,%u,%u,%u,%u;", (unsigned long long)e.hostUs, e.kind, e.frame, e.a, e.b, e.durationUs, e.guestUs);
			out += row;
		}
		return out;
	}
	void FinishReport(json::JsonWriter &j, bool background = false, const std::string *diagnosticPath = nullptr) const {
		j.end();
		if (diagnosticPath) {
			// The background worker only owns report_. This separate, bounded stall
			// artifact cannot race an older normal report or require flushing it.
			if (!File::WriteStringToFile(true, j.str(), Path(*diagnosticPath)))
				fprintf(stderr, "Could not preserve first stalled rollback transport report.\n");
			return;
		}
		if (background) {
			if (!normalReportWriter_) {
				try {
					normalReportWriter_ = std::make_unique<RollbackReportWriter>([path = Path(report_)](const std::string &text) {
						const bool written = File::WriteStringToFile(true, text, path);
						if (!written) fprintf(stderr, "Could not write background rollback report.\n");
						return written;
					});
				} catch (...) { /* Retain synchronous diagnostics if worker creation fails. */ }
			}
			if (normalReportWriter_) {
				normalReportWriter_->Submit(j.str());
				return;
			}
		}
		// Final/failure reports must never be overwritten by an older queued
		// normal report. All submissions are serialized by the emulation owner.
		if (normalReportWriter_) normalReportWriter_->Flush();
		if (!File::WriteStringToFile(true, j.str(), Path(report_)))
			fprintf(stderr, "Could not write native PDP replay report.\n");
	}
	void WriteNormalPlayReport(json::JsonWriter &j) const {
		// Keep timing/correctness counters, without formatting the large bounded
		// diagnostic traces or scanning the JIT block cache on the game thread.
		// Their source rings remain intact for full failure/retirement reports.
		const auto stats = ggpo_ ? ggpo_->GetStats() : ggpoStats_;
		j.writeString("reportDetail", "normal-play-performance");
		j.writeBool("automaticRelayRequested", automatic_);
		j.writeBool("automaticRollbackActive", delayConfigReady_ && ggpo_ && !done_);
		j.writeUint("firstSequence", first_);
		j.writeInt("continuousFrame", stats.frame);
		j.writeInt("continuousConfirmedFrame", stats.confirmedFrame);
		j.writeInt("addedInputDelayFrames", stats.localDelayFrames);
		WriteHybridFields(j);
		j.writeFloat("ggpoCorrections", (double)stats.corrections);
		j.writeFloat("ggpoReplayedFrames", (double)stats.replayedFrames);
		j.writeFloat("ggpoSaves", (double)stats.saves);
		j.writeFloat("ggpoLoads", (double)stats.loads);
		j.writeBool("ggpoFaulted", stats.faulted);
		WriteInputArrival(j, stats);
		j.writeUint("continuousLiveReturns", continuousReturns_);
		j.writeUint("continuousLiteralReferences", continuousReferences_);
		j.writeString("continuousCorrectionVerification", "normal-play");
		j.writeBool("continuousIndependentComparisonPassed", false);
		j.writeUint("continuousNormalReturns", continuousNormalReturns_);
		j.writeFloat("continuousAdmissionRebases", (double)continuousAdmissionRebases_);
		j.writeBool("continuousAdmissionFailureObserved", admissionFailureObserved_);
		j.writeUint("nativeWaitReports", nativeWaitReports_);
		j.pushArray("nativeWaitManager"); for (u32 word : nativeWaitManager_) j.writeUint(word); j.pop();
		j.writeBool("failureRequiresStop", failureRequiresStop_);
		j.writeBool("nativeAborting", nativeAborting_);
		j.writeBool("nativeDisconnectPending", nativeDisconnectPending_);
		j.writeUint("nativePollReplayRebases", nativePollReplayRebases_);
		j.writeString("normalReportFileIO", normalReportWriter_ ? "background-latest-only" : "starting-background");
		WritePerformanceReportFields(j);
		FinishReport(j, true);
	}
	void WriteReport(const std::string *diagnosticPath = nullptr) const {
		if (automatic_ && continuous_ && ggpo_) {
			// Latest lag of this round; the next round proposes its delay from it.
			const auto stats = ggpo_->GetStats();
			if (stats.frame > 0) {
				lastRoundLag = {(uint64_t)stats.frame, stats.corrections, stats.replayedFrames, nativePollHostYields_,
					std::max(1, stats.localDelayFrames)};
				lastRoundLagAt = time_now_d();
			}
		}
		if (automatic_) {
			const NetcodeStatus status = failureRequiresStop_ ? NetcodeStatus::Stopped :
				done_ ? NetcodeStatus::DelayBased : roundRetired_ || roundDrainSequence_ ? NetcodeStatus::RoundTransition :
				delayConfigReady_ && ggpo_ ? NetcodeStatus::RollbackActive : NetcodeStatus::DelayBased;
			netcodeStatus.store(status, std::memory_order_relaxed);
		}
		// R18: Skip periodic mid-fight JSON disk flushes on ALL tiers during live automatic
		// gameplay (eliminates 1.0 s/round SAF flash stalls & Windows Defender AV scans),
		// while still writing full reports at round end, round transition, or any failure.
		if (automatic_ && !diagnosticPath && !verifyContinuousCorrections_ &&
			phase_ == "continuous" && !done_ && !failureRequiresStop_ && !roundRetired_ && !roundDrainSequence_) {
			return;
		}
		{
			float vps = 0, fps = 0, actualFps = 0;
			__DisplayGetFPS(&vps, &fps, &actualFps);
			perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::FPS, (u64)(time_now_d() * 1000000.0),
				ggpo_ ? (u32)ggpo_->GetStats().frame : 0, (u32)std::max(0.0f, actualFps * 100.0f), (u32)std::max(0.0f, vps * 100.0f), 0);
		}
		// Destroyed after `measurement` below, so it sees this build's duration.
		struct ReportBuildEvent {
			const Impl &impl;
			bool replaying;
			~ReportBuildEvent() {
				impl.perfEvents_.Record(Tekken6Rollback::PerformanceEventLog::REPORT_BUILD, (u64)(time_now_d() * 1000000.0),
					0, replaying ? 1 : 0, 0, impl.reportTiming_.lastUs);
			}
		} buildEvent{*this, Replaying()};
		MeasureHostWork measurement{reportTiming_};
		json::JsonWriter j(json::JsonWriter::PRETTY); j.begin();
		j.writeString("scope", automatic_ ? "Experimental automatic relay startup for the verified Tekken 6 profile; full-round/device qualification still pending" : auditOnly_ ? "Read-only owned native input/fighter baseline; no GGPO, shadow input, wait bypass or checkpoint" : continuous_ ? "Opt-in localhost continuous native GGPO session using a bound real receive inbox, checked against literal-input recorded-I/O replay; no production activation or WAN/Android claim" : live_ ? "Owned live native wait bypass; confirmations harvested from the native receiver, intentionally withheld from GGPO until eight updates, checked against an independent recorded-I/O reference; no production session activation" : correction_ ? "GGPO correction over a recorded native online window; withheld confirmations, no automatic live prediction or production activation" : "Owned headless native online checkpoint replay; unchanged inputs, no GGPO prediction or production activation");
		j.writeUint("processId", ReportProcessID());
		j.writeString("reportReason", diagnosticPath ? "first-native-input-stall" : "session-update");
		j.writeBool("firstStallReportPreserved", nativeStallReportWritten_);
		j.writeUint("jitWarmupPurgedBlocks", jitWarmupPurgedBlocks_);
		if (MIPSComp::jit && MIPSComp::jit->GetBlockCache()) {
			const auto retained = MIPSComp::jit->GetBlockCache()->LastRollbackRetention();
			j.writeUint("jitLastRetainedBlocks", retained.first); j.writeUint("jitLastCandidateBlocks", retained.second);
			const auto raw = MIPSComp::jit->GetBlockCache()->LastRollbackRawSourceProofs();
			j.writeUint("jitLastRawSourceMatches", raw.first); j.writeUint("jitLastRawSourceCandidates", raw.second);
			{
				const auto &kept = RollbackRestoreSkip::Counters();
				j.writeString("keptCodeColumns", "keptBlocks16K,verifiedTags,fallbacks,fastJitBlocks,provenJitBlocks");
				j.pushArray("keptCode");
				for (double value : {(double)kept.keptBlocks.load(), (double)kept.verifiedTags.load(), (double)kept.fallbacks.load(),
					(double)kept.fastJitBlocks.load(), (double)kept.provenJitBlocks.load()}) j.writeFloat(value);
				j.pop();
			}
			j.writeString("literalReferenceJitCache", g_Config.bEnableTekken6Rollback ? "validated-instructions" : "cold");
		}
		j.writeString("phase", phase_); j.writeBool("passed", passed_); j.writeString("error", error_);
		WriteReportDeviceInfo(j);
		const auto storage = SaveState::GetPdpRollbackTimelineStats(timeline_);
		if (timeline_) lastOwnedFlatStorage_ = storage.ownedFlatStorage;
		j.writeString("snapshotStorage", (timeline_ ? storage.ownedFlatStorage : lastOwnedFlatStorage_) ? "owned-flat" : "paged");
		j.writeUint("snapshotCheckpointInterval", continuousCheckpointInterval_);
		j.writeInt("replayCheckpointStride", continuousReplayCheckpointInterval_);
		j.writeBool("pruneConfirmedReplayCheckpoints", continuousPruneConfirmedCheckpoints_);
		j.writeFloat("ggpoSkippedReplayCheckpoints", (double)(ggpo_ ? ggpo_->GetStats().skippedReplayCheckpoints : ggpoStats_.skippedReplayCheckpoints));
		j.writeUint("predictionWindowFrames", continuousPredictionLimit_);
		j.writeString("nativeRecoverySendPolicy", "retained-real-prefix-at-active-prediction-barrier");
		j.writeUint("recoverySendSelections", recoverySendSelections_);
		j.writeString("predictionIngressGraceColumns", "started,heldPolls,confirmedBeforeCapture,expired,elapsedUs,maximumUs");
		j.pushArray("predictionIngressGrace");
		for (u64 value : predictionIngressGrace_.Counts()) j.writeFloat((double)value);
		j.pop();
		j.writeString("predictionIngressGracePolicy", UsePredictionIngressGrace() ? "native-send-receive-handoff-1ms-host-or-guest-or16-polls" : "disabled");
		j.writeUint("predictionIngressGraceUnqueuedPolls", predictionIngressGraceUnqueuedPolls_);
		j.writeString("predictionIngressGraceProbeColumns", "eligibleChecks,checkpointNeeded,validSocketWhenNeeded");
		j.pushArray("predictionIngressGraceProbe");
		for (u64 value : predictionIngressGraceProbe_) j.writeFloat((double)value);
		j.pop();
		j.writeUint("predictionCheckpointIngressDeferrals", 0);  // removed 2026-12-22: each cost a game frame
		j.writeUint("predictionCheckpointIngressSkips", predictionCheckpointIngressSkips_);
		j.writeString("predictionCheckpointIngressPolicy", automatic_ && !verifyContinuousCorrections_ && UseDemandCheckpoints() && continuousRelayRoute_ ? "count-only-never-hold" : "disabled");
		j.writeBool("snapshotDemandCheckpoints", UseDemandCheckpoints());
		j.writeFloat("snapshotRetainedCount", (double)storage.count);
		j.writeFloat("snapshotRetainedBytes", (double)storage.pageBytes);
		j.writeFloat("snapshotRetainedCapacityBytes", (double)storage.retainedCapacityBytes);
		j.writeFloat("snapshotSpareBytes", (double)storage.spareBytes);
		j.writeFloat("snapshotScratchBytes", (double)storage.scratchBytes);
		j.writeFloat("snapshotRoundRecycledBytes", (double)storage.roundRecycledBytes);
		if (storage.prefaultedBuffers) lastPrefaultedBuffers_ = storage.prefaultedBuffers;
		j.writeUint("snapshotPrefaultedBuffers", (u32)lastPrefaultedBuffers_);
		j.writeFloat("snapshotIdleCachedBytes", (double)SaveState::GetPdpRollbackCachedBufferBytes());
		j.writeString("recoveryHeadBufferPolicy", storage.reuseRecoveryBuffer ? "recycled-initialized-and-reserved40MiB" : "existing");
		j.writeFloat("recoveryHeadCapacityBytes", (double)storage.recoveryCapacityBytes);
		j.writeFloat("spareRecoveryHeadCapacityBytes", (double)storage.spareRecoveryCapacityBytes);
		j.writeString("cleanupError", cleanupError_);
		// Test 70 (Vivo): each activation and round-end phase change built the
		// full ~640KB report and wrote it synchronously, 30-130ms apiece, right
		// as rollback switched on. Healthy automatic phases use the compact
		// background report; failures, final and stall reports stay full.
		const bool healthyPhase = phase_ == "continuous" || phase_ == "waiting" || phase_ == "continuous-route" ||
			phase_ == "round-retired-awaiting-reset" || phase_ == "round-reset-authorized";
		if (!diagnosticPath && automatic_ && continuous_ && !verifyContinuousCorrections_ && healthyPhase &&
			!done_ && !failureRequiresStop_ && error_.empty() && !Replaying()) {
			WriteNormalPlayReport(j);
			return;
		}
		j.writeString("reportDetail", "full-diagnostics");
		j.writeString("timelineFailureAtFailure", timelineFailureAtFailure_);
		j.writeString("checkpointReleaseError", checkpointReleaseError_);
		j.writeString("transportInvalidationAtFailure", transportInvalidationAtFailure_);
		j.writeString("divergenceContextAtFailure", divergenceContextAtFailure_);
		j.writeString("ownedSenderColumns", "owner,sender,receiver,retirements,reconnections");
		j.pushArray("ownedSender"); for (u64 value : __NetAdhocOwnedRelaySenderStats()) j.writeFloat((double)value); j.pop();
		j.writeString("transportRetirementColumns", "socket,localPort,pc,roundWireSocket");
		j.pushArray("transportRetirementAtFailure");
		for (u32 value : transportRetirementAtFailure_) j.writeUint(value);
		j.pop();
		const auto worker = GetAdhocControlWorkerWaitStats();
		j.writeFloat("controlWorkerLockRequests", (double)worker.requests);
		j.writeFloat("controlWorkerMaximumWaitUs", (double)worker.maximumUs);
		j.writeFloat("controlWorkerCurrentWaitUs", (double)worker.currentUs);
		j.writeFloat("controlWorkerReplayPings", (double)worker.replayPings);
		j.writeFloat("controlWorkerReplayPingFailures", (double)worker.replayPingFailures);
		j.writeFloat("rollbackSuppressedPresents", (double)__DisplayRollbackSuppressedPresents());
		j.writeFloat("rollbackDiscardedReplayFlushes", (double)__DisplayRollbackDiscardedFlushes());
		j.writeString("adaptiveDrawColumns", "activations,thinnedFrames,level+10*escalations,holdMs");
		j.pushArray("adaptiveDraw"); for (u64 value : __DisplayRollbackAdaptiveDrawStats()) j.writeUint(value); j.pop();
		j.writeUint("continuousReceiveBoundaryDrains", continuousRouteDrains_);
		j.writeUint("continuousInboxDrainHandoffs", continuousDrainHandoffs_);
		j.writeUint("correctionIngressDeferrals", correctionIngressDeferrals_);
		j.writeUint("nativePollHostYields", nativePollHostYields_);
		j.writeUint("nativePollReplayRebases", nativePollReplayRebases_);
		j.writeUint("nativePollGuestClockDivisor", nativePollPacer_.GuestClockDivisor());
		j.writeUint("audioRollbackSuppressedHostBlocks", __AudioRollbackSuppressedHostBlocks());
		j.writeUint("audioRollbackDeclicks", __AudioRollbackDeclicks());
		j.writeString("rollbackTextureCacheColumns", "restores,retained,dropped,identicalSourceBytes");
		const auto *textures = gpu ? gpu->GetTextureCacheCommon() : nullptr;
		const auto textureStats = textures ? textures->RollbackRestoreStats() : std::array<u64, 4>{};
		j.pushArray("rollbackTextureCache"); for (u64 value : textureStats) j.writeFloat((double)value); j.pop();
		j.writeFloat("nativePollGuestCatchups", (double)nativePollPacer_.GuestCatchups());
		j.writeString("nativeWaitClockColumns", "hostUs,guestUs");
		j.pushArray("nativeWaitClock"); for (u64 value : nativeWaitClock_) j.writeFloat((double)value); j.pop();
		j.writeString("nativeSendQueueUnpacedColumns", "pending,unknown");
		j.pushArray("nativeSendQueueUnpaced"); for (u32 count : nativeSendQueueUnpaced_) j.writeUint(count); j.pop();
		const auto wireTrace = __NetAdhocTekkenNativeWireTrace();
		j.writeString("nativePdpCallCountColumns", "liveSend,liveRecv,replayedSend,replayedRecv,faultedSend,faultedRecv");
		j.pushArray("nativePdpCallCounts"); for (u64 value : wireTrace.CallCounts()) j.writeFloat((double)value); j.pop();
		j.writeString("nativePdpLastLiveCallColumns", "ticks,socket,pc,thread,resultBits,retryBits");
		j.pushArray("nativePdpLastLiveCalls");
		for (const auto &row : wireTrace.LastLiveCalls()) {
			j.pushArray(); for (u64 value : row) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		j.writeString("nativeWireCountColumns", "sent,received,parsedSent,parsedReceived,inputBatchesSent,inputBatchesReceived");
		j.pushArray("nativeWireCounts"); for (u64 count : wireTrace.Counts()) j.writeFloat((double)count); j.pop();
		j.writeString("nativeWireTraceColumns", "ticks,direction1send2recv,socket,roundEpoch,privateEpoch,messageSequence,inputSequence,inputCount,tag,messageFlags,datagramBytes");
		j.pushArray("nativeWireTrace");
		for (const auto &row : wireTrace.Rows()) {
			if (!row[1]) continue;
			j.pushArray(); for (u64 value : row) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		j.writeString("replayMathPolicyColumns", "event1root2corrected3referenceRoot4referenceHead,headSequence,compilerPolicyBit0DefaultPrefixBit1RoundingUnknownFFFFFFFF,fcr31,prefixS,prefixT,prefixD,guestDefaultPrefix");
		j.pushArray("replayMathPolicy");
		for (u32 i = replayCostCount_ > replayCost_.size() ? replayCostCount_ - (u32)replayCost_.size() : 0; i < replayCostCount_; ++i) {
			j.pushArray(); for (u32 value : replayMathPolicy_[i % replayMathPolicy_.size()]) j.writeUint(value); j.pop();
		}
		j.pop();
		j.writeString("replayCostColumns", "event1root2corrected3referenceRoot4referenceHead,hostUs,ticks,guestUs,headFrame,firstSequence,headSequence,effects,controls,controlEnd,suppressedPresents");
		j.pushArray("replayCost");
		for (u32 i = replayCostCount_ > replayCost_.size() ? replayCostCount_ - (u32)replayCost_.size() : 0; i < replayCostCount_; ++i) {
			j.pushArray(); for (u64 value : replayCost_[i % replayCost_.size()]) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		j.writeUint("nativeWaitReports", nativeWaitReports_);
		j.pushArray("nativeWaitManager"); for (u32 word : nativeWaitManager_) j.writeUint(word); j.pop();
		// Low-frequency diagnostics only; never used to skip state validation.
		int jitBlocks = 0, validJitBlocks = 0;
		if (MIPSComp::jit) {
			const auto *cache = MIPSComp::jit->GetBlockCacheDebugInterface();
			if (cache) {
				jitBlocks = cache->GetNumBlocks();
				for (int i = 0; i < jitBlocks; ++i) if (cache->IsValidBlock(i)) ++validJitBlocks;
			}
		}
		j.writeInt("jitBlockCount", jitBlocks); j.writeInt("jitValidBlockCount", validJitBlocks);
		const auto hashCache = MIPSAnalyst::GetFunctionHashCacheStats();
		j.writeString("functionHashCacheColumns", "functions,sources,sourceBytes,hits,decodedFunctions,decodedBytes,mapRebuilds,mapEntries,bulkHits,bulkBytes,bulkRanges");
		j.pushArray("functionHashCache");
		for (size_t value : {hashCache.functions, hashCache.sources, hashCache.sourceBytes, hashCache.sourceHits,
			hashCache.decodedFunctions, hashCache.decodedBytes, hashCache.mapRebuilds, hashCache.mapEntries,
			hashCache.bulkHits, hashCache.bulkBytes, hashCache.bulkRanges}) {
			j.writeFloat((double)value);
		}
		j.pop();
		WritePerformanceReportFields(j);
		j.writeBool("failureRequiresStop", failureRequiresStop_);
		j.writeBool("nativeAbortExitedOnline", nativeAbortExitedOnline_);
		j.writeBool("nativeStartupAborted", nativeStartupAborted_);
		j.writeBool("nativeAborting", nativeAborting_);
		j.writeBool("nativeDisconnectPending", nativeDisconnectPending_);
		j.writeUint("nativeDisconnectRetirementWaits", nativeDisconnectRetirementWaits_);
		j.writeString("nativeDisconnectPreflightColumns", "automatic,oneFrame,continuousPhase,replay,reference,shadow,sceneTicket,retiredPeer,transportFailure,nativeOffline,boundary,stepping");
		j.pushArray("nativeDisconnectPreflight"); for (u32 value : nativeDisconnectPreflight_) j.writeUint(value); j.pop();
		j.writeBool("interactiveApp", !PSP_CoreParameter().headLess);
		j.writeBool("automaticRelayRequested", automatic_);
		j.writeBool("automaticRollbackActive", automatic_ && delayConfigReady_ && ggpo_ && !done_);
		j.writeBool("relayOriginHeld", relayOriginHeld_);
		j.writeUint("relayHeldSceneDeferrals", relayHeldSceneDeferrals_);
		j.pushArray("relaySceneAnchor"); for (u32 word : relaySceneAnchor_) j.writeUint(word); j.pop();
		j.writeString("roundTransitionColumns", "sequence0,sequence1,phaseCounter,phase,nextPhase,phaseTotal,clock0,clock1,scenePending,framePending,admitted,ra");
		j.pushArray("roundTransitions");
		for (const auto &row : roundTransitions_) { j.pushArray(); for (u32 word : row) j.writeUint(word); j.pop(); }
		j.pop();
		j.writeString("roundGlobalsLayout", "16 u32 at 08C140A0, then 16 u32 at 08C00E30; read-only diagnostic, semantics incomplete");
		j.writeBool("relayHeldRoundGlobalsValid", relayHeldRoundGlobalsValid_);
		j.pushArray("relayHeldRoundGlobals"); for (u32 word : relayHeldRoundGlobals_) j.writeUint(word); j.pop();
		j.writeBool("resetRoundGlobalsValid", resetRoundGlobalsValid_);
		j.pushArray("resetRoundGlobals"); for (u32 word : resetRoundGlobals_) j.writeUint(word); j.pop();
		j.writeString("startupSceneEvents", "1=input-readiness,2=input-finish,3=scene-entry,4=scene-readiness,5=held-input");
		j.writeString("startupSceneColumns", "event,sequence0,sequence1,clock0,clock1,moveCounter0,moveCounter1,pc,ra,a0,v0,held,nativeReady,localSlot,thread,s0,roundGlobals[32]");
		j.writeFloat("startupSceneObserved", (double)startupSceneCount_);
		j.pushArray("startupScene");
		const size_t startupRows = automatic_ && !done_ && timeline_ ? std::min<size_t>(128, startupScene_.size()) : startupScene_.size();
		const u64 startupFirst = startupSceneCount_ > startupRows ? startupSceneCount_ - startupRows : 0;
		for (u64 i = startupFirst; i < startupSceneCount_; ++i) {
			j.pushArray(); for (u32 word : startupScene_[i % startupScene_.size()]) j.writeUint(word); j.pop();
		}
		j.pop();
		j.writeUint("relayOfferSends", relayOfferSends_); j.writeUint("relayOfferReceives", relayOfferReceives_);
		j.writeString("relayInbandControlColumns", "sent,received,dropped,rejected,behindNative");
		j.pushArray("relayInbandControl"); for (u64 count : __NetAdhocTekkenInbandControlStats()) j.writeUint(count); j.pop();
		j.writeBool("coreCoordinator", !g_Config.sTekken6RollbackCoreProbe.empty() || automatic_);
		j.writeUint("firstSequence", first_); j.writeUint("localSlot", localSlot_);
		j.writeInt("plannedFirstSequence", g_Config.iTekken6RollbackCoreStart);
		j.writeBool("oneFrameRequested", oneFrameRequested_);
		j.writeBool("oneFrameStartupAgreed", delayConfigReady_);
		j.writeUint("oneFrameLocalPort", delayChannel_.Port());
		j.writeUint("oneFramePeerPort", delayPeerPort_);
		j.writeUint("oneFrameLocalSlot", delayLocalSlot_);
		j.writeUint("oneFrameReadySends", delayReadySends_);
		j.writeUint("oneFrameReadyReceives", delayReadyReceives_);
		j.writeFloat("oneFrameWarmupObserverCopiesRetired", (double)delayWarmupPackets_);
		std::string delayReadyHex;
		if (delayReadyPublished_) DataToHexString(delayReady_.data(), delayReady_.size(), &delayReadyHex, false);
		j.writeString("oneFrameReadiness", delayReadyHex);
		j.writeInt("targetInputUpdates", continuous_ ? g_Config.iTekken6RollbackCoreFrames : auditOnly_ ? 600 : correction_ ? CORRECTION_UPDATES : 2); j.writeFloat("effectOperations", (double)effects_);
		j.writeBool("wrongPredictionChangedFighter", wrongFighter_);
		j.writeUint("ggpoCorrections", (u32)ggpoStats_.corrections); j.writeUint("ggpoReplayedFrames", (u32)ggpoStats_.replayedFrames);
		j.writeInt("addedInputDelayFrames", ggpoStats_.localDelayFrames);
		WriteInputArrival(j, ggpo_ ? ggpo_->GetStats() : ggpoStats_);
		WriteHybridFields(j);
		j.writeBool("nativePacketBridge", correction_);
		j.writeBool("shadowSimulationInputs", shadow_);
		j.writeBool("liveNativeWaitProbe", live_);
		j.writeBool("localControllerHistoryProbe", controller_);
		j.writeBool("continuousNativeInboxProbe", continuous_);
		j.writeBool("continuousRelayRoute", continuousRelayRoute_);
		j.writeBool("relayHandshakeVerified", relayHandshakeVerified_);
		j.writeInt("continuousFrame", ggpoStats_.frame);
		j.writeInt("continuousConfirmedFrame", ggpoStats_.confirmedFrame);
		j.writeString("peerAuditProfile", continuous_ || auditOnly_ ? "ULUS10466:readiness:fighter-blocks:v2" : "");
		j.writeBool("peerAuditOnly", auditOnly_);
		j.writeInt("continuousTargetFrames", g_Config.iTekken6RollbackCoreFrames);
		j.writeBool("roundResumeProbe", g_Config.bTekken6RollbackRoundResumeProbe);
		j.writeBool("automaticRoundHandover", automaticRoundHandover_);
		j.writeBool("inheritedRoundContinuation", inheritedRound_.has_value());
		j.writeString("roundHandoverEvents", "1=session-created,2=agreement-created (this side's game reached the next-round reset),3=reset-authorized,4=reset-returned,5=fight-over-waiting-for-final-inputs,6=round-end-handshake-started,7=final-inputs-confirmed,8=round-end-handshake-agreed,9=round-retired (between-round screens start),10=first-next-round-message-from-peer");
		j.writeString("roundHandoverColumns", "event,monotonic_us,utc_ms,psp_ticks; device UTC clocks may differ");
		j.pushArray("roundHandoverTimes");
		for (u32 i = 0; i < roundHandoverCount_; ++i) {
			j.pushArray(); for (u64 value : roundHandoverTimes_[i]) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		j.writeString("roundContinuationFailureColumns", "expected_epoch,live_epoch,expected_manager,current_manager,expected_slot,readable,manager_8,12,16,20,88,92,96,100,104,108,pc,ra,sp,thread");
		j.pushArray("roundContinuationFailure"); for (u32 value : roundContinuationFailure_) j.writeUint(value); j.pop();
		j.writeFloat("roundContinuationFailureTicks", (double)roundContinuationFailureTicks_);
		j.writeBool("roundResetAuthorized", roundModeAuthorized_);
		j.writeBool("roundResetReturned", roundResetReturned_);
		j.writeBool("initialWarmupObservationValid", initialWarmupObservationValid_);
		j.writeUint("warmupScenesAdmitted", warmupScenesAdmitted_); j.writeUint("warmupScenesDeferred", warmupScenesDeferred_);
		j.writeUint("warmupReadyBypasses", warmupReadyBypasses_);
		j.writeUint("roundTerminalPhase", roundTerminalPhase_);
		j.writeUint("roundNextEpoch", roundNextPlan_.roundEpoch);
		j.writeUint("roundSyncAnswers", roundSyncAnswers_);  // "syncing" messages answered while held
		j.writeUint("roundNextSends", roundNextSends_); j.writeUint("roundNextReceives", roundNextReceives_);
		j.pushArray("roundWireStats"); for (u64 value : __NetAdhocTekkenRoundWireStats()) j.writeFloat((double)value); j.pop();
		j.writeString("relayPdpSocketColumns", "socket,roundReceiver,ownedSender,hostFD,wirePort,dead,abort,sending,receiving,ringStart,ringUsed,bufferedPayload,payloadRemaining,lastBlockBytes,osReadableBytes,frontPayloadBytes");
		j.pushArray("relayPdpSockets");
		for (const auto &row : __NetAdhocTekkenRelaySocketDiagnostics()) {
			j.pushArray(); for (s64 value : row) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		if (diagnosticPath) {
			j.writeString("relayTcpColumns", "socket,hostFD,infoBytesNegativeUnsupported,state,unackedSegments,lostSegments,retransmittedSegments,totalRetransmissions,rttUs,lastDataSentMs,lastDataReceivedMs,lastAckReceivedMs,sendQueueBytes,bytesAcked,bytesReceived,notSentBytes");
			j.pushArray("relayTcp");
			for (const auto &row : __NetAdhocTekkenRelayTCPDiagnostics()) {
				j.pushArray(); for (s64 value : row) j.writeFloat((double)value); j.pop();
			}
			j.pop();
		}
		const auto ingress = __NetAdhocTekkenRoundWireIngressDiagnostics();
		j.pushDict("roundWireIngress");
		j.writeFloat("liveEpoch", (double)ingress.liveEpoch);
		j.writeFloat("selectedSocket", (double)ingress.selectedSocket);
		j.writeFloat("lastReceiveSocket", (double)ingress.lastReceiveSocket);
		j.writeFloat("lastPeekStatus", (double)ingress.lastPeekStatus);
		j.writeFloat("lastUnwrapStatus", (double)ingress.lastUnwrapStatus);
		j.writeFloat("lastDiscardStatus", (double)ingress.lastDiscardStatus);
		j.writeFloat("lastErrorStage", (double)ingress.lastErrorStage);
		j.writeFloat("lastErrorStatus", (double)ingress.lastErrorStatus);
		j.writeFloat("lastBufferedBytes", (double)ingress.lastBufferedBytes);
		j.writeFloat("lastPeekBytes", (double)ingress.lastPeekBytes);
		j.writeFloat("lastUnwrapBytes", (double)ingress.lastUnwrapBytes);
		j.writeFloat("lastCapacity", (double)ingress.lastCapacity);
		j.writeFloat("statCalls", (double)ingress.statCalls);
		j.writeFloat("statNonempty", (double)ingress.statNonempty);
		j.writeFloat("statHandleUnavailable", (double)ingress.statHandleUnavailable);
		j.writeFloat("blockingRecvCalls", (double)ingress.blockingRecvCalls);
		j.writeFloat("nonblockingRecvCalls", (double)ingress.nonblockingRecvCalls);
		j.writeFloat("blockingRecvPolls", (double)ingress.blockingRecvPolls);
		j.writeFloat("peekCalls", (double)ingress.peekCalls);
		j.writeFloat("peekDisabled", (double)ingress.peekDisabled);
		j.writeFloat("peekWouldBlock", (double)ingress.peekWouldBlock);
		j.writeFloat("peekErrors", (double)ingress.peekErrors);
		j.writeFloat("peekHandleUnavailable", (double)ingress.peekHandleUnavailable);
		j.writeFloat("peekAccepted", (double)ingress.peekAccepted);
		j.writeFloat("peekWrongPeer", (double)ingress.peekWrongPeer);
		j.writeFloat("peekDecodeRejected", (double)ingress.peekDecodeRejected);
		j.writeFloat("peekRawRejected", (double)ingress.peekRawRejected);
		j.writeFloat("discardErrors", (double)ingress.discardErrors);
		j.writeFloat("unwrapCalls", (double)ingress.unwrapCalls);
		j.writeFloat("unwrapDisabled", (double)ingress.unwrapDisabled);
		j.writeFloat("unwrapWouldBlock", (double)ingress.unwrapWouldBlock);
		j.writeFloat("unwrapErrors", (double)ingress.unwrapErrors);
		j.writeFloat("unwrapHandleUnavailable", (double)ingress.unwrapHandleUnavailable);
		j.writeFloat("unwrapWrongPeer", (double)ingress.unwrapWrongPeer);
		j.writeFloat("unwrapDecodeRejected", (double)ingress.unwrapDecodeRejected);
		j.writeFloat("unwrapRawRejected", (double)ingress.unwrapRawRejected);
		j.writeFloat("unwrapAccepted", (double)ingress.unwrapAccepted);
		j.writeFloat("oversized", (double)ingress.oversized);
		j.pop();
		j.writeBool("roundRetireProbe", g_Config.bTekken6RollbackRoundRetireProbe);
		j.writeBool("roundRetired", roundRetired_);
		j.writeBool("roundHistoryReleased", roundRetired_ && !timeline_ && !ggpo_);
		j.writeBool("roundDrainProbe", g_Config.bTekken6RollbackRoundDrainProbe);
		j.writeUint("roundDrainSequence", roundDrainSequence_);
		j.pushArray("roundDrainSceneAnchor"); for (u32 value : roundDrainSceneAnchor_) j.writeUint(value); j.pop();
		j.writeUint("roundTailSends", roundTailSends_);
		j.writeUint("roundTailReceives", roundTailReceives_);
		j.writeUint("roundDrainPolls", roundDrainPolls_);
		j.writeUint("roundPostludeWaits", roundPostludeWaits_);
		j.writeUint("roundPostludeSweeps", roundPostludeSweeps_);
		j.writeBool("roundDrainConfirmed", roundDrainConfirmed_);
		j.writeBool("roundDrainPeerAgreed", roundDrainPeerAgreed_);
		j.writeUint("roundDrainSends", roundDrainSends_); j.writeUint("roundDrainPeerMessages", roundDrainPeerMessages_);
		j.writeBool("terminalReplayProbe", g_Config.bTekken6RollbackTerminalProbe);
		j.writeBool("terminalReplayAttempted", terminalReplayAttempted_);
		j.writeBool("terminalReplayActive", terminalReplayActive_);
		j.writeBool("terminalReplayVerified", terminalReplayVerified_);
		j.writeUint("terminalRootCapture", terminalRootCapture_);
		j.writeUint("terminalPollCapacity", (u32)TERMINAL_POLL_CAPACITY);
		j.writeUint("terminalPollCount", (u32)terminalPolls_.Count());
		j.writeUint("terminalPollCursor", (u32)terminalPolls_.Cursor());
		j.pushArray("terminalMismatchMarks"); for (u64 mark : terminalMismatchMarks_) j.writeFloat((double)mark); j.pop();
		j.writeBool("terminalRamMatched", terminalRamMatched_);
		j.writeBool("terminalRegistersMatched", terminalRegistersMatched_);
		j.writeBool("terminalTicksMatched", terminalTicksMatched_);
		j.writeUint("terminalDifferentRamWords", terminalDifferentWords_);
		j.pushArray("terminalRamDifferences");
		for (const auto &difference : terminalDifferences_) {
			j.pushArray(); for (u32 word : difference) j.writeUint(word); j.pop();
		}
		j.pop();
		j.writeBool("terminalTailInspected", terminalTailInspected_);
		j.writeBool("terminalTailBound", terminalTailBound_);
		j.writeBool("terminalTailValid", terminalTailValid_);
		j.pushArray("terminalTailPosition");
		for (u32 value : {terminalTail_.manager, terminalTail_.localSlot, terminalTail_.consumed,
			terminalTail_.producer, terminalTail_.sent, terminalTail_.count}) j.writeUint(value);
		j.pop();
		j.pushArray("terminalTailRecords");
		for (u32 i = 0; i < terminalTail_.count; ++i) {
			const auto &record = terminalTail_.records[i];
			j.pushArray(); j.writeUint(record.sequence); j.writeUint(record.flags);
			for (u32 word : record.input.words) j.writeUint(word);
			j.writeUint(record.input.auxiliary); j.pop();
		}
		j.pop();
		j.pushArray("terminalTailRawRecords");
		for (u32 i = 0; i < terminalTail_.count; ++i) {
			const auto &record = terminalTail_.records[i];
			j.pushArray(); j.writeUint(record.sequence);
			for (u32 offset = 0; offset < record.raw.size(); offset += 4) j.writeUint(ReadWord(record.raw.data() + offset));
			j.pop();
		}
		j.pop();
		j.writeBool("nativeResetFenceInstalled", resetFenceInstalled_);
		j.writeUint("nativeResetFencePC", resetFencePC_);
		j.writeUint("nativeResetFencePrimaryPC", INPUT_MODE_RESET_PC);
		j.writeUint("nativeResetModeBefore", resetBefore_.modeBefore);
		j.writeUint("nativeResetModeAfter", resetBefore_.modeAfter);
		j.writeBool("nativeResetFenceObserved", resetFenceObserved_);
		j.writeBool("nativeResetFenceValid", resetFenceValid_);
		j.writeBool("nativeResetFenceOnline", resetFenceValid_ && resetBefore_.kind == InputResetKind::OnlineSetup);
		j.pushArray("nativeResetFenceState"); for (u32 state : resetFenceState_) j.writeUint(state); j.pop();
		j.pushArray("nativeResetRegisters"); for (u32 value : resetFenceRegisters_) j.writeUint(value); j.pop();
		j.writeBool("nativeResetNetworkSceneValid", resetNetworkSceneValid_);
		j.pushArray("nativeResetNetworkScene390"); for (u32 value : resetNetworkScene_) j.writeUint(value); j.pop();
		j.writeBool("nativeResetStackValid", resetFenceStackValid_);
		j.pushArray("nativeResetStack"); for (u32 value : resetFenceStack_) j.writeUint(value); j.pop();
		j.writeBool("nativeResetAudit", auditReset_);
		j.writeBool("nativeResetObserved", resetObserved_);
		j.writeUint("nativeResetManager", resetBefore_.manager);
		j.writeUint("nativeResetLocalSlot", resetBefore_.localSlot);
		j.writeUint("nativeResetSequence", resetBefore_.sequence[0]);
		j.writeUint("nativeResetResumeFirst", resetResumeFirst_);
		j.writeUint("nativeResetResumeFrames", resetResumeFrames_);
		j.writeInt("peerAuditCompletedFrames", auditOnly_ ? auditFrames_ : ggpoStats_.frame);
		j.writeInt("peerAuditConfirmedFrame", auditOnly_ ? auditFrames_ - 1 : ggpoStats_.confirmedFrame);
		j.writeBool("simulationCompletionRequired", continuous_);
		j.writeUint("simulationAdmitted", simulationAdmitted_);
		j.writeUint("simulationDeferred", simulationDeferred_);
		j.writeUint("simulationZeroArguments", simulationZeroArguments_);
		j.writeUint("consumedSceneReadyBypasses", consumedSceneReadyBypasses_);
		j.writeUint("syncMonitorVisits", syncMonitorVisits_);
		j.writeUint("syncMonitorOwnedScenes", syncMonitorOwnedScenes_);
		j.writeBool("fighterClockWriterObserver", auditOnly_);
		j.pushArray("simulationLiveReplay"); for (u32 count : simulationLiveReplay_) j.writeUint(count); j.pop();
		j.pushArray("fighterWriterVisits"); for (u32 count : fighterWriterVisits_) j.writeUint(count); j.pop();
		j.pushArray("fighterWriterSamples");
		for (const auto &sample : fighterWriterSamples_) {
			j.pushArray(); for (u32 word : sample) j.writeUint(word); j.pop();
		}
		j.pop();
		j.writeUint("sameSequenceClockChanges", sameSequenceClockChanges_);
		j.pushArray("firstWaitClockChange"); for (u32 word : firstWaitClockChange_) j.writeUint(word); j.pop();
		j.pushArray("correctionHeadClocks");
		for (const auto &audit : correctionAudits_) {
			j.pushArray(); for (u32 word : audit) j.writeUint(word); j.pop();
		}
		j.pop();
		j.writeUint("peerAuditRejected", peerAuditRejected_);
		j.writeUint("peerAuditRevisions", peerAuditRevisions_);
		// Keep all 32 samples in memory and export them on transitions/failure.
		// Ordinary live reports need only the recent window; repeatedly writing
		// older fighter hex strings added 40-90 ms pauses on the tested Vivo.
		const bool compactPeerAudit = automatic_ && phase_ == "continuous" && !failureRequiresStop_ && !Replaying();
		j.writeUint("peerAuditReportWindowFrames", compactPeerAudit ? 120U : 0U);
		j.pushArray("peerAuditSamples");
		for (const auto &sample : peerAudit_) {
			if (sample.frame < 0 || (compactPeerAudit && sample.frame < ggpoStats_.frame - 120)) continue;
			j.pushDict(); j.writeInt("frame", sample.frame); j.writeUint("inputSequence", sample.sequence);
			j.writeBool("confirmed", sample.frame <= (auditOnly_ ? auditFrames_ - 1 : ggpoStats_.confirmedFrame));
			j.pushArray("inputs");
			for (const auto &input : sample.inputs) {
				j.pushArray(); for (u32 word : input) j.writeUint(word); j.pop();
			}
			j.pop();
			j.writeBool("roundGlobalsValid", sample.roundGlobalsValid);
			j.pushArray("roundGlobals"); for (u32 word : sample.roundGlobals) j.writeUint(word); j.pop();
			j.pushArray("fighters");
			for (size_t slot = 0; slot < 2; ++slot) {
				j.writeString(sample.fighterHex[slot]);
			}
			j.pop(); j.pop();
		}
		j.pop();
		j.writeUint("continuousInitialNativeInputs", continuousSeeded_);
		j.writeFloat("continuousFailureEffectPosition", (double)continuousFailureEffect_);
		j.pushArray("continuousFailureManager"); for (u32 word : continuousFailureManager_) j.writeUint(word); j.pop();
		j.writeUint("continuousNativePackets", continuousPackets_);
		j.writeUint("continuousAcceptedInputs", continuousAccepted_);
		j.pushArray("continuousInputAvailabilityPolls");
		for (u32 count : continuousInputAvailability_) j.writeUint(count);
		j.pop();
		j.writeUint("continuousSceneWaitPolls", continuousSceneWaits_);
		j.writeUint("continuousCommitLeaseWaitPolls", continuousCommitLeaseWaits_);
		j.writeUint("continuousPrepareLeaseWaitPolls", continuousPrepareLeaseWaits_);
		j.pushArray("continuousCommitHostWaits"); for (u32 count : continuousCommitHostWaits_) j.writeUint(count); j.pop();
		j.pushArray("continuousPrepareHostWaits"); for (u32 count : continuousPrepareHostWaits_) j.writeUint(count); j.pop();
		j.writeUint("continuousPrepareLeaseRetries", continuousPrepareLeaseRetries_);
		j.writeUint("continuousNetworkWaitPolls", continuousNetworkWaits_);
		j.writeUint("continuousNetworkWaitWithLocalOnlyPolls", continuousNetworkWaitsWithLocalOnly_);
		j.pushArray("sceneOrder");
		for (const auto &event : sceneOrder_) {
			j.pushArray(); for (u32 word : event) j.writeUint(word); j.pop();
		}
		j.pop();
		j.writeString("correctionHeadBoundaryColumns", "ticks,controls,end,effects");
		j.pushArray("correctionHeadBoundary"); for (u64 word : correctionHeadBoundary_) j.writeFloat((double)word); j.pop();
		j.writeString("replayProgressColumns", "event,seq0,seq1,prepared,ticket,ready,shadow,pending,pc,ra,reference,ggpoFrame,ticks,effects,controls,end");
		j.writeFloat("replayProgressObserved", (double)replayProgressCount_);
		j.pushArray("replayProgress");
		const u64 replayBegin = replayProgressCount_ > replayProgress_.size() ? replayProgressCount_ - replayProgress_.size() : 0;
		for (u64 i = replayBegin; i < replayProgressCount_; ++i) {
			j.pushArray(); for (u64 word : replayProgress_[i % replayProgress_.size()]) j.writeFloat((double)word); j.pop();
		}
		j.pop();
		j.writeUint("continuousLiveReturns", continuousReturns_);
		j.writeUint("continuousLiteralReferences", continuousReferences_);
		j.writeString("continuousCorrectionVerification", verifyContinuousCorrections_ ? "independent-replay" : "normal-play");
		j.writeBool("continuousIndependentComparisonPassed", continuousReferences_ != 0);
		j.writeUint("continuousNormalReturns", continuousNormalReturns_);
		j.writeFloat("continuousAdmissionRebases", (double)continuousAdmissionRebases_);
		j.writeFloat("correctionTailsRecorded", (double)correctionTailsRecorded_);
		j.writeFloat("correctionTailWaits", (double)correctionTailWaits_);
		j.writeUint("continuousTargetDrainPolls", continuousDrainPolls_);
		j.writeInt("continuousHeadFrame", continuousHeadFrame_);
		j.writeUint("continuousReplayFirst", continuousReplayWindow_.first);
		j.writeUint("continuousReplayHead", continuousReplayWindow_.head);
		j.writeBool("continuousAdmissionFailureObserved", admissionFailureObserved_);
		j.writeBool("continuousAdmissionFailureReference", admissionFailureReference_);
		j.writeUint("continuousAdmissionFailureResult", admissionFailureResult_);
		j.writeUint("continuousAdmissionFailureSequence", admissionFailureSequence_);
		j.writeInt("continuousAdmissionFailureFrame", admissionFailureObserved_ ? (int)(admissionFailureSequence_ - first_) : -1);
		j.writeFloat("continuousAdmissionRootCapture", (double)continuousRootCapture_);
		j.writeFloat("continuousLatestCapture", (double)nextCapture_);
		j.writeUint("continuousAdmissionRetainedSequence", admissionFailureMark_.sequence);
		j.writeBool("continuousAdmissionRetainedValid", admissionFailureMark_.valid);
		j.pushArray("continuousAdmissionActualMarks"); for (u64 mark : admissionFailureActual_) j.writeFloat((double)mark); j.pop();
		j.pushArray("continuousAdmissionExpectedMarks");
		j.writeFloat((double)admissionFailureMark_.effects); j.writeFloat((double)admissionFailureMark_.controls); j.pop();
		j.pushArray("continuousRestoreMarks"); for (u64 mark : continuousRestoreMarks_) j.writeFloat((double)mark); j.pop();
		j.writeFloat("continuousAdmissionFailureTicks", (double)admissionFailureTicks_);
		j.writeFloat("continuousAdmissionExpectedTicks", (double)admissionFailureMark_.ticks);
		j.writeFloat("continuousRestoreTicks", (double)continuousRestoreTicks_);
		j.pushArray("continuousTimedAdmissions"); for (u64 value : timedAdmissions_) j.writeFloat((double)value); j.pop();
		j.writeFloat("earlyTimedAdmissions", (double)earlyTimedAdmissions_);
		j.writeString("continuousTimedAdmissionColumns", "sequence,effects,controls,expectedControls,expectedTicks,ticks,samplePosition,sampleTicks,reference");
		j.pushArray("continuousTimedAdmissionProof");
		for (u64 i = timedAdmissionProofCount_ > timedAdmissionProof_.size() ? timedAdmissionProofCount_ - timedAdmissionProof_.size() : 0; i < timedAdmissionProofCount_; ++i) {
			j.pushArray(); for (u64 value : timedAdmissionProof_[i % timedAdmissionProof_.size()]) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		j.writeFloat("continuousReplayAdmissionAttempts", (double)replayAdmissionTraceCount_);
		j.writeString("continuousReplayAdmissionColumns", "sequence,effects,controls,ticks,expectedSequence,expectedEffects,expectedControls,expectedTicks,retainedValid,result,samplePosition,sampleTicks,sampleValid");
		j.pushArray("continuousReplayAdmissionTrace");
		for (u64 i = replayAdmissionTraceCount_ > replayAdmissionTrace_.size() ? replayAdmissionTraceCount_ - replayAdmissionTrace_.size() : 0; i < replayAdmissionTraceCount_; ++i) {
			j.pushArray(); for (u64 value : replayAdmissionTrace_[i % replayAdmissionTrace_.size()]) j.writeFloat((double)value); j.pop();
		}
		j.pop();
		j.writeUint("continuousRouteObservations", continuousRouteObservations_);
		j.writeUint("continuousPeerIP", continuousPeerIP_);
		j.writeUint("continuousBindAttempts", continuousBindAttempts_);
		j.writeUint("continuousHeadAttempts", continuousHeadAttempts_);
		j.writeBool("continuousInboxBound", inboxToken_ != 0);
		j.writeBool("continuousNativePrivateFraming", continuousNativePrivateFraming_);
		j.writeBool("continuousRejectedPacketValid", inboxFailureSampleValid_);
		if (inboxFailureSampleValid_) {
			j.writeFloat("continuousRejectedPacketSize", (double)inboxFailureSample_.observedSize);
			j.writeBool("continuousRejectedInputBody", inboxFailureSample_.inputBody);
			std::string rejected;
			DataToHexString(inboxFailureSample_.packet.bytes.data(), inboxFailureSample_.packet.size, &rejected, false);
			j.writeString("continuousRejectedPacketHex", rejected);
		}
		j.writeInt("continuousInboxFailure", (int)continuousInboxFailure_.fault);
		j.writeFloat("continuousInboxFailureAccepted", (double)continuousInboxFailure_.accepted);
		j.writeUint("continuousInboxFailurePending", (u32)continuousInboxFailure_.pending);
		j.writeInt("continuousSocket", continuousSocket_); j.writeUint("continuousPeerPort", continuousPort_); j.writeUint("continuousTag", continuousTag_);
		j.writeBool("physicalInputChangedDuringReplay", controllerInjected_);
		j.writeBool("newPhysicalControlsPreserved", physicalPreserved_);
		j.writeUint("initialPhysicalButtons", initialPhysical_);
		j.writeFloat("controllerSamples", (double)controllerSamples_);
		j.writeFloat("controllerSamplesReplayed", (double)controllerReplayed_);
		j.writeFloat("liveHeadTicks", (double)liveHeadTicks_);
		j.writeFloat("liveCorrectionTicks", (double)liveCorrectionTicks_);
		j.writeFloat("liveCorrectionEffects", (double)liveCorrectionEffects_);
		j.writeUint("missingNativeUpdates", missingNativeUpdates_); j.writeUint("waitBypasses", waitBypasses_);
		j.writeUint("nativeInputsArrivedAfterConsumption", lateNativeInputs_);
		j.writeUint("consumedWhileRemoteAbsent", consumedWhileRemoteAbsent_);
		j.writeUint("localInputFrames", localInputFrames_);
		j.writeUint("localInputActiveFrames", localInputActiveFrames_);
		j.writeUint("localInputChanges", localInputChanges_);
		j.writeUint("nativeWaitClamps", nativeWaitClamps_);
		j.writeUint("transientSequenceWaits", transientSequenceWaits_);
		j.writeUint("rejectedReadyValue", rejectedReadyValue_); j.writeUint("rejectedNativeReady", rejectedNativeReady_);
		j.pushArray("rejectedManagerWords"); for (u32 word : rejectedManager_) j.writeUint(word); j.pop();
		j.pushArray("rejectedFlags"); for (u32 flag : rejectedFlags_) j.writeUint(flag); j.pop();
		j.writeBool("realInputPayloadPreserved", shadowBytesPreserved_);
		j.writeUint("shadowCopies", shadowCopies_); j.writeUint("shadowUpdates", shadowUpdates_);
		j.writeBool("internalExecutionBoundary", boundary_);
		j.writeUint("boundaryCalls", boundaryCalls_);
		j.writeInt("debuggerStopsDuringCorrection", boundary_ && timeline_ ? Core_GetSteppingCounter() - steppingAtCapture_ : stopsDuringCorrection_);
		j.writeBool("advanceCallbackUsed", false);
		j.writeUint("duplicateReadinessPolls", skippedPolls_);
		j.writeBool("ramMatched", ramMatched_); j.writeBool("registersMatched", registersMatched_); j.writeBool("ticksMatched", ticksMatched_);
		j.writeBool("continuousThreadRuntimeMatched", runtimeMatched_);
		j.pushArray("continuousExpectedThreadRuntime");
		for (u64 value : {u64(expected_.runtime.thread), expected_.runtime.ticks, expected_.runtime.timeUs, expected_.runtime.lastSwitchUs}) j.writeFloat((double)value);
		j.pop();
		j.pushArray("continuousReferenceThreadRuntime");
		for (u64 value : {u64(referenceRuntime_.thread), referenceRuntime_.ticks, referenceRuntime_.timeUs, referenceRuntime_.lastSwitchUs}) j.writeFloat((double)value);
		j.pop();
		j.writeBool("recoveredHead", recovered_); j.writeBool("checkpointsReleased", released_);
		j.writeUint("recordedPhysicalButtons", expected_.buttons); j.writeUint("replayedPhysicalButtons", actualButtons_);
		j.writeUint("differentRamWords", differentWords_); j.pushArray("ramDifferences");
		for (const auto &difference : differences_) {
			j.pushDict(); j.writeUint("address", difference[0]); j.writeUint("recorded", difference[1]); j.writeUint("replayed", difference[2]); j.pop();
		}
		j.pop();
		FinishReport(j, false, diagnosticPath);
	}
	static constexpr int CORRECTION_UPDATES = 8;
	bool automatic_ = false, automaticWentOffline_ = false;
	double fallbackAt_ = 0.0;
	u32 jitWarmupPurgedBlocks_ = 0;
	std::optional<RoundContinuation> inheritedRound_;
	std::array<std::array<u64, 4>, 10> roundHandoverTimes_{};
	u32 roundHandoverCount_ = 0;
	std::array<u32, 20> roundContinuationFailure_{};
	u64 roundContinuationFailureTicks_ = 0;
	bool correction_ = false, boundary_ = false, shadow_ = false, live_ = false, wrongFighter_ = false, framePending_ = false;
	bool liveSawRemoteInput_ = false, liveCorrectionStarted_ = false;
	bool controller_ = false, controllerInjected_ = false, physicalPreserved_ = false;
	bool continuous_ = false, continuousRouteArmed_ = false;
	u32 continuousCheckpointInterval_ = 1;
	u32 continuousPredictionLimit_ = 0;
	bool continuousRelayRoute_ = false;
	bool relayHandshakeVerified_ = false, automaticRoundHandover_ = false;
	bool relayOriginHeld_ = false, relayOriginalReady_ = false;
	bool startedFirst_ = false;
	double startAlignUntil_ = 0.0, startAlignMs_ = 0.0;
	bool memoryPrepared_ = false;
	u32 memorySetupSteps_ = 0;
	double memorySetupMs_ = 0.0, timelineBeginMs_ = 0.0;
	u32 nativeSampleLead_ = 0;  // GGPORollback::Config::nativeSampleLead of this round
	u32 relayHoldManager_ = 0, relayHoldSequence_ = 0, relayHoldSlot_ = 0, relayHeldSceneDeferrals_ = 0;
	SceUID relayHoldThread_ = 0;
	std::array<u32, 4> relaySceneAnchor_{};
	std::array<u32, 32> relayHeldRoundGlobals_{}, resetRoundGlobals_{};
	std::vector<std::array<u32, 12>> roundTransitions_;
	u32 roundDrainSequence_ = 0, roundDrainPolls_ = 0, roundPostludeWaits_ = 0;
	u32 roundPostludeSequence_ = 0, roundPostludeSweeps_ = 0;
	double roundPostludeDeadline_ = 0;
	SceUID roundDrainThread_ = 0;
	u64 roundDrainTicks_ = 0;
	bool roundDrainReplayed_ = false;
	u32 roundDrainRebases_ = 0;
	double roundDrainDeadline_ = 0;
	bool roundDrainConfirmed_ = false;
	std::array<u32, 32> roundDrainGlobals_{};
	std::array<u32, 4> roundDrainSceneAnchor_{};
	GGPORollback::RelayHandshakeMessage roundDrainPlan_;
	std::unique_ptr<GGPORollback::RelayHandshakeAgreement> roundDrainAgreement_;
	double roundDrainNextSend_ = 0, roundTailNextSend_ = 0;
	u32 roundTailSends_ = 0, roundTailReceives_ = 0;
	u32 roundDrainSends_ = 0, roundDrainPeerMessages_ = 0;
	bool roundDrainPeerAgreed_ = false;
	GGPORollback::RelayHandshakeMessage roundNextPlan_;
	std::unique_ptr<GGPORollback::RelayHandshakeAgreement> roundNextAgreement_;
	InputResetCut roundNextReset_;
	u64 roundNextTicks_ = 0;
	SceUID roundNextThread_ = 0;
	double roundNextSend_ = 0, roundNextDeadline_ = 0, roundSyncAnswerAt_ = 0;
	u32 roundSyncAnswers_ = 0;  // opponent messages answered while the game was held
	u32 roundNextSends_ = 0, roundNextReceives_ = 0;
	bool roundReturnHook_ = false, roundModeAuthorized_ = false, roundDirectAuthorized_ = false, roundResetReturned_ = false;
	ConsumedSceneTicket warmupScene_;
	bool initialWarmupObservationValid_ = true;
	u32 warmupScenesAdmitted_ = 0, warmupScenesDeferred_ = 0, warmupReadyBypasses_ = 0;
	u32 roundTerminalPhase_ = 0;
	bool roundRetired_ = false;
	double roundRetireDeadline_ = 0;
	bool relayHeldRoundGlobalsValid_ = false, resetRoundGlobalsValid_ = false;
	u32 relayOfferSends_ = 0, relayOfferReceives_ = 0;
	std::array<std::array<u32, 48>, 512> startupScene_{};
	u64 startupSceneCount_ = 0;
	std::unique_ptr<GGPORollback::RelayStartup> relayStartup_;
	double relayHandshakeNextSend_ = 0.0;
	Tekken6Rollback::OnlineInbox::PrivateSession continuousPrivateSession_{};
	u32 continuousMatchEpoch_ = 0;
	bool continuousNativePrivateFraming_ = false;
	bool auditOnly_ = false, auditReset_ = false;
	bool resetObserved_ = false, resetResuming_ = false;
	InputResetCut resetBefore_;
	u32 resetResumeFirst_ = 0, resetResumeFrames_ = 0;
	double auditResetDeadline_ = 0.0;
	int auditFrames_ = 0;
	bool shuttingDown_ = false;
	bool oneFrameRequested_ = false, delayConfigReady_ = false, delayReadyPublished_ = false;
	std::string delayControlPath_;
	std::string transportInvalidationAtFailure_;
	std::string timelineFailureAtFailure_, checkpointReleaseError_;
	// Rollback state when a replay diverged from its recording (diagnosis only).
	std::string divergenceContextAtFailure_;
	std::array<u32, 4> transportRetirementAtFailure_{};
	HostWorkTiming captureTiming_, restoreTiming_, releaseTiming_, fingerprintTiming_, correctionTiming_, referenceTiming_;
	mutable HostWorkTiming reportTiming_;
	mutable std::unique_ptr<RollbackReportWriter> normalReportWriter_;
	double correctionStartedWall_ = 0, referenceStartedWall_ = 0;
	// Timestamped host performance events; fixed storage, safe during replay.
	mutable Tekken6Rollback::PerformanceEventLog perfEvents_;
	double nextTimelineSampleAt_ = 0.0;
	Tekken6Rollback::PredictionWaitEpisode predictionWait_;
	u64 predictionWaitPolls_ = 0, hostSleeps_ = 0, correctionWaitMarkAtStart_ = 0, replayedFramesAtStart_ = 0, replayGuestStartUs_ = 0;
	u32 deferredReplayReports_ = 0;
	mutable std::vector<SaveState::PdpRollbackCaptureTiming> lastStageTimings_;
	mutable size_t lastPrefaultedBuffers_ = 0;
	// fbosCreated, texturesDecoded, uploads, blockingReadbacks, readbacks, blockTransfers, drawCalls
	static std::array<u64, 7> ReplayGpuCounters() {
		const auto &s = gpuStats.perFrame;
		return {(u64)s.numFBOsCreated, (u64)s.numTexturesDecoded, (u64)s.numUploads, (u64)s.numBlockingReadbacks,
			(u64)s.numReadbacks, (u64)s.numBlockTransfers, (u64)s.numDrawCalls};
	}
	std::array<u64, 7> replayGpuAtStart_{}, replayGpuTotals_{};
	bool reportDeferredByReplay_ = false;
	u16 delayPeerPort_ = 0;
	u32 delayLocalSlot_ = 0, delayReadySends_ = 0, delayReadyReceives_ = 0;
	u64 delayWarmupPackets_ = 0;
	double delayNextSend_ = 0.0, delaySendDeadline_ = 0.0, delayNextPortPoll_ = 0.0;
	GGPORollback::Config delayConfig_;
	GGPORollback::DelayReadyMessage::Packet delayReady_{};
	GGPORollback::DelayCompletionMessage::Packet delayCompletion_{};
	GGPORollback::DelayLoopbackChannel delayChannel_;
	std::unique_ptr<GGPORollback::DelayStartAgreement> delayAgreement_;
	std::array<u8, 16> delaySession_{};
	u32 delayRoundEpoch_ = 0, delayFirstSequence_ = 0;
	bool delayCompletionPublished_ = false, delayCompletionPeer_ = false;
	double delayCompletionNextSend_ = 0.0;
	OnlineInbox::State continuousInboxFailure_{};
	OnlineInbox::FailureSample inboxFailureSample_{};
	bool inboxFailureSampleValid_ = false;
	u64 inboxToken_ = 0;
	u32 continuousPackets_ = 0, continuousAccepted_ = 0, continuousReturns_ = 0;
	std::array<u32, 4> continuousInputAvailability_{};
	std::vector<std::array<u32, 11>> sceneOrder_;
	std::array<u64, 4> correctionHeadBoundary_{};
	std::array<std::array<u64, 11>, 64> replayCost_{};
	std::array<std::array<u32, 8>, 64> replayMathPolicy_{};
	u32 replayCostCount_ = 0;
	std::array<std::array<u64, 16>, 64> replayProgress_{};
	u64 replayProgressCount_ = 0;
	bool sceneOrderArmed_ = false;
	u32 continuousSceneWaits_ = 0, continuousCommitLeaseWaits_ = 0, continuousPrepareLeaseWaits_ = 0;
	std::array<u32, 2> continuousCommitHostWaits_{}, continuousPrepareHostWaits_{};
	u32 continuousPrepareLeaseRetries_ = 0;
	double prepareLeaseDeadline_ = 0.0;
	u32 continuousNetworkWaits_ = 0, continuousNetworkWaitsWithLocalOnly_ = 0;
	u32 continuousSeeded_ = 0;
	u64 continuousFailureEffect_ = 0;
	std::array<u32, 28> continuousFailureManager_{};
	Tekken6Rollback::AdmissionHistory<32> continuousAdmissions_;
	Tekken6Rollback::AdmissionRebase<32> continuousAdmissionRebase_;
	u64 continuousAdmissionRebases_ = 0;
	bool correctionTailPending_ = false;
	u64 correctionTailControls_ = 0, correctionTailWaits_ = 0, correctionTailsRecorded_ = 0;
	double correctionTailDeadline_ = 0;
	Tekken6Rollback::AdmissionHistory<32>::Mark admissionFailureMark_;
	bool admissionFailureObserved_ = false, admissionFailureReference_ = false;
	u32 admissionFailureSequence_ = 0, admissionFailureResult_ = 0;
	std::array<u64, 2> admissionFailureActual_{}, continuousRestoreMarks_{};
	std::array<u64, 2> timedAdmissions_{};
	u64 earlyTimedAdmissions_ = 0;  // Replays admitted just before their last due controller sample.
	std::array<std::array<u64, 9>, 16> timedAdmissionProof_{};
	u64 timedAdmissionProofCount_ = 0;
	u64 admissionFailureTicks_ = 0, continuousRestoreTicks_ = 0, replayAdmissionTraceCount_ = 0;
	std::array<std::array<u64, 13>, 8> replayAdmissionTrace_{};
	struct PeerAuditSample {
		int frame = -1;
		u32 sequence = 0;
		bool roundGlobalsValid = false;
		std::array<u32, 32> roundGlobals{};
		std::array<std::array<u32, 7>, 2> inputs{};
		std::array<u8, 2 * 0x930> fighters{};
		std::array<std::string, 2> fighterHex{};
	};
	std::array<PeerAuditSample, 32> peerAudit_{};
	u32 peerAuditRejected_ = 0, peerAuditRevisions_ = 0;
	bool waitAuditValid_ = false;
	u32 waitAuditSequence_ = 0, sameSequenceClockChanges_ = 0;
	std::array<u32, 2> waitAuditClocks_{};
	std::array<u32, 5> firstWaitClockChange_{};
	std::array<u32, 2> correctionHeadClocks_{};
	std::vector<std::array<u32, 5>> correctionAudits_;
	static constexpr u32 FIGHTER_CLOCK_PC = 0x088D2444;
	static constexpr std::array<u32, 4> FIGHTER_CLOCK_SIGNATURE{0x8EA2006C, 0x24420001, 0x1040018A, 0xAEA2006C};
	std::array<u32, 2> fighterWriterVisits_{};
	std::vector<std::array<u32, 6>> fighterWriterSamples_;
	u32 writerLastClamp_ = 0;
	static constexpr u32 SIMULATION_PC = 0x088DD1A0;
	static constexpr u32 RECOVERY_SEND_PC = 0x089C4788;
	static constexpr std::array<u32, 8> RECOVERY_SEND_SIGNATURE{
		0x00402021, 0x8EF10064, 0x00409021, 0x0E26DE72, 0x02202821, 0x00408021, 0x8EA20068, 0x24420001};
	u32 recoverySendSelections_ = 0;
	u32 continuousRouteDrains_ = 0, continuousDrainHandoffs_ = 0;
	NativePollPacer nativePollPacer_;
	CorrectionIngressBudget correctionIngressBudget_;
	PredictionIngressGrace predictionIngressGrace_;
	u32 predictionIngressGraceUnqueuedPolls_ = 0;
	std::array<u64, 3> predictionIngressGraceProbe_{};
	u32 predictionCheckpointIngressSkips_ = 0;
	u32 correctionIngressDeferrals_ = 0;
	u32 nativePollHostYields_ = 0, nativePollReplayRebases_ = 0;
	int relayDelayProposal_ = 1;
	// Rollback profile captured when this round's delay was chosen.
	int selectedProfile_ = (int)ToRollbackProfile(g_Config.iRollbackProfile), peerProfile_ = -1, delayMaxAllowed_ = 3;
	bool delayNetUsed_ = false, delayLagUsed_ = false;
	// The opponent's MAC as one key (0 if not known yet).
	uint64_t PeerKey() const {
		const auto mac = continuousPeer_ == OnlineInbox::MAC{} && inheritedRound_ ? inheritedRound_->peer : continuousPeer_;
		uint64_t key = 0;
		for (uint8_t byte : mac) key = (key << 8) | byte;
		return key;
	}
	int RecommendRoundDelay() {
		const double now = time_now_d();
		const uint64_t key = PeerKey();
		selectedProfile_ = (int)ToRollbackProfile(g_Config.iRollbackProfile);
		DelayControllerInputs in;
		in.profile = (RollbackProfile)selectedProfile_;
		// A match's first round has just measured its own ping (StartRelayOneFrame);
		// it may not know the opponent's address yet.
		delayNetUsed_ = (!key || key == netMeterPeer) && now - netMeterAt < 600.0 && netMeter.HasSamples();
		in.netValid = delayNetUsed_;
		in.rttMs = netMeter.RttFor(in.profile); in.jitterMs = netMeter.JitterFor(in.profile);
		const bool udpLive = g_Config.iRollbackTransport == 0 && UdpP2P::Global().IsConnected();
		// Don't carry over stale previous-round delay/lag if we switched from high-ping relay to fast UDP.
		const bool networkImprovedDrastically = in.netValid && udpLive && in.rttMs < 35.0 && lastRoundLag.delayFrames >= 3;
		// An earlier match may have used another server or connection type.
		delayLagUsed_ = inheritedRound_ && now - lastRoundLagAt < 120.0 && !networkImprovedDrastically;
		in.lagValid = delayLagUsed_;
		in.lag = lastRoundLag;
		in.previousDelay = delayLagUsed_ ? lastRoundLag.delayFrames : 0;
		const bool peerAnnounced = key && key == delayCapabilityPeer && now - delayCapabilityAt < 120.0;
		delayMaxAllowed_ = AgreedMaxDelayFrames(LocalMaxDelayFrames(ToRollbackProfile(g_Config.iRollbackProfile)), peerAnnounced, delayCapabilityMax);
		in.maxFrames = delayMaxAllowed_;
		const int frames = RecommendRelayDelayFrames(in);
		// Pre-round ~0.5 s (30-frame) device performance assessment (network-wait independent).
		// Measured only; it no longer changes the delay.
		int pTier = 0, pUnstable = 0, pSamples = 0;
		double pCapFps = 60.0, pWorkMs = 0.0;
		localPerfValid_ = __DisplayGetDevicePerf(&pTier, &pCapFps, &pWorkMs, &pUnstable, &pSamples);
		localPerfTier_ = localPerfValid_ ? pTier : 0;
		localPerfCapFps_ = pCapFps;
		localPerfP90WorkMs_ = pWorkMs;
		localPerfUnstablePct_ = pUnstable;
		// v1.0.6.2 behaviour: the delay follows the Rollback Profile only. The v1.0.7
		// ping table (2F from 40 ms on the relay) overrode the profile; the device
		// assessment above stays for reports and the statistics overlay.
		return frames;
	}
	void NoteRttSample() {
		const auto snapshot = GetRollbackMetrics().Read();
		if (!snapshot.pingMs) return;
		const double now = time_now_d();
		const uint64_t key = PeerKey();
		if (!key) return;
		if (key != netMeterPeer || now - netMeterAt > 600.0) netMeter.Reset();
		netMeterPeer = key; netMeterAt = now;
		netMeter.AddRtt((double)*snapshot.pingMs);
		if (netMeter.Valid()) GetRollbackMetrics().SetJitter(statsSession_, (uint32_t)(netMeter.JitterMs() + 0.5));
	}
	Tekken6Rollback::PeerPaceSync paceSync_;
	Tekken6Rollback::PredictionLeadPacer leadPacer_;
	Tekken6Rollback::FrameAdvantageSync advantageSync_;
	Tekken6Rollback::FrameAdvantageHold advantageHold_;
	Tekken6Rollback::PhaseNudge phaseNudge_;
	Tekken6Rollback::HighPingPacer highPingPacer_;
	Tekken6Rollback::LocalInputLedger localLedger_;
	u32 localRecordsKept_ = 0;
	u32 earlyNewest_ = 0;
	u64 earlySent_ = 0, earlySentAtFlip_ = 0, earlyReceived_ = 0, earlyFirst_ = 0;
	u64 earlyLeads_ = 0;
	double earlySentTime_ = 0.0, earlyLeadMs_ = 0.0;
	std::array<FreezeRecord, 64> freezeRecords_{};
	double droppedMsSeen_ = -1.0;
	u32 freezeCount_ = 0;
	FreezeRecord freezeStart_{};
	bool freezeOpen_ = false, freezeSentQueue_ = false;
	int continuousReplayCheckpointInterval_ = 0;
	// Network statistics overlay session (RollbackMetrics); 0 when not published.
	RollbackMetrics::Session statsSession_ = 0;
	u32 statsAcceptedSeen_ = 0, statsRemoteProducer_ = 0;
	void NoteStatsPeerActivity() { if (statsSession_) GetRollbackMetrics().RecordPeerPacket(statsSession_, statsPeer_); }
	// D6b: the opponent's smoothed rollback depth (same size as PaceReport, own tag).
	void NoteDepthReport(const uint8_t *bytes, size_t size) {
		DepthReport report;
		if (!DepthReport::Decode(bytes, size, &report)) return;
		peerDepth_ = report.depthX100 / 100.0;
		peerDepthAt_ = time_now_d();
		peerDepthValid_ = true;
		++depthReportsReceived_;
		NoteStatsPeerActivity();
	}
	uint64_t statsPeer_ = 0, pingNonce_ = 0;
	double pingSendAt_ = 0.0;
	int ggpoDelay_ = 0;  // The agreed delay ggpo_ was started with.
	double preProbeStartAt_ = 0.0, preProbeSendAt_ = 0.0, preProbePingAt_ = 0.0;
	double roundOneRttMs_ = 0.0, roundOneJitterMs_ = 0.0;
	PreProbeTracker preProbeTracker_;
	OnlineInbox::ControlPacket preProbeOffer_{};
	bool preProbeOfferValid_ = false;
	bool preProbeGotUdpRtt_ = false;
	mutable bool lastOwnedFlatStorage_ = false;
	void BeginNetworkStats() {
		if (statsSession_) return;
		// A continued round may not rebind its inbox, so its peer can come from
		// the previous agreed round. The overlay must not depend on which side
		// bound the route: fall back to a fixed non-zero id for this session.
		const auto mac = continuousPeer_ == OnlineInbox::MAC{} && inheritedRound_ ? inheritedRound_->peer : continuousPeer_;
		uint64_t peer = 0;
		for (uint8_t byte : mac) peer = (peer << 8) | byte;
		if (peer == 0) peer = 1;
		statsPeer_ = peer;
		statsSession_ = GetRollbackMetrics().BeginSession(peer);
		if (statsSession_) {
			const auto tr = (g_Config.iRollbackTransport == 0 && UdpP2P::Global().IsConnected()) ? RollbackMetrics::Transport::UDP :
				__NetAdhocTekkenRelayOverEnet() ? RollbackMetrics::Transport::UDP_RELAY : RollbackMetrics::Transport::TCP;
			GetRollbackMetrics().SetTransport(statsSession_, tr);
			GetRollbackMetrics().SetDelayController(statsSession_, selectedProfile_, (uint32_t)std::max(1, relayDelayProposal_));
			if (netMeter.Valid() && PeerKey() == netMeterPeer)
				GetRollbackMetrics().SetJitter(statsSession_, (uint32_t)(netMeter.JitterMs() + 0.5));
			roundStartPerfLatchAt_ = time_now_d() + 0.8;
			roundPerfLatched_ = false;
			if (localPerfValid_) {
				UpdateRoundStartPerfIndicator(time_now_d(), true);
			}
		}
		if (statsSession_) GetRollbackMetrics().SetGameplayActive(statsSession_, true);
		__NetAdhocResetInputSendTiming();
	}
	void UpdateRoundStartPerfIndicator(double now, bool initial = false) {
		if (!statsSession_) return;
		if (!initial && (roundPerfLatched_ || now < roundStartPerfLatchAt_)) return;
		int pTier = 0, pUnstable = 0, pSamples = 0;
		double pCapFps = 60.0, pWorkMs = 0.0;
		if (__DisplayGetDevicePerf(&pTier, &pCapFps, &pWorkMs, &pUnstable, &pSamples)) {
			localPerfValid_ = true;
			localPerfTier_ = pTier;
			localPerfCapFps_ = pCapFps;
			localPerfP90WorkMs_ = pWorkMs;
			localPerfUnstablePct_ = pUnstable;
		}
		const bool localSlow = localPerfValid_ && localPerfTier_ >= 1;
		const bool peerFresh = peerPerfValid_ && peerPerfAt_ > 0.0 && now - peerPerfAt_ <= 5.0;
		const bool peerPaceSlow = peerPaceAt_ > 0.0 && now - peerPaceAt_ <= 3.0 && peerPaceFps_ < 57.0;
		// When fresh clean DevicePerfMessage is available, trust it directly so legacy/noisy
		// PaceReports cannot falsely show Peer: SLOW / BOTH_SLOW on high-ping fast devices.
		const bool peerSlow = peerFresh ? (peerPerfTier_ >= 1) : peerPaceSlow;
		RollbackMetrics::PerfStatus status = RollbackMetrics::PerfStatus::OK;
		if (localSlow && peerSlow) status = RollbackMetrics::PerfStatus::BOTH_SLOW;
		else if (localSlow) status = RollbackMetrics::PerfStatus::LOCAL_SLOW;
		else if (peerSlow) status = RollbackMetrics::PerfStatus::PEER_SLOW;
		GetRollbackMetrics().SetPerfStatus(statsSession_, status);
		if (!initial) roundPerfLatched_ = true;
	}
	void EndNetworkStats() {
		if (!statsSession_) return;
		GetRollbackMetrics().EndSession(statsSession_);
		statsSession_ = 0;
	}
	double peerPaceFps_ = 60.0, peerPaceAt_ = 0.0, paceSendAt_ = 0.0;
	bool peerAdvantageValid_ = false;
	bool peerDepthValid_ = false;
	double peerDepth_ = 0.0, peerDepthAt_ = 0.0;
	uint64_t depthReportsReceived_ = 0, lastDepthReplayedFrames_ = 0;
	double peerAdvantageFrames_ = 0.0, peerAdvantageAt_ = 0.0;
	double roundNextAlignUntil_ = 0.0;
	double udpOfferSendAt_ = 0.0;
	bool localPerfValid_ = false;
	int localPerfTier_ = 0, localPerfUnstablePct_ = 0;
	double localPerfCapFps_ = 60.0, localPerfP90WorkMs_ = 0.0;
	bool peerPerfValid_ = false;
	int peerPerfTier_ = 0;
	bool advSyncSlowerPeer_ = false;
	double peerPerfCapFps_ = 60.0, peerPerfP90WorkMs_ = 0.0, peerPerfAt_ = 0.0;
	double roundStartPerfLatchAt_ = 0.0;
	bool roundPerfLatched_ = false;
	uint32_t paceReportSequence_ = 0, paceReportsSent_ = 0, paceReportsReceived_ = 0;
	Tekken6Rollback::RelaySilenceWatchdog relaySilence_;
	Tekken6Rollback::OpponentGoneWatchdog opponentGone_;
	u32 opponentGoneHandoffs_ = 0, offlineRoundHandoffs_ = 0;
	static constexpr const char *OPPONENT_GONE_ERROR = "Opponent stopped responding during a rollback wait";
	static constexpr const char *NATIVE_RESET_DISCONNECT_ERROR = "Tekken ended the round after the opponent disconnected";
	static constexpr double RESET_DISCONNECT_SILENT_SECONDS = 1.0;
	u32 nativeResetDisconnectHandoffs_ = 0;
	Tekken6Rollback::RelaySendStallWatchdog relaySendStall_;
	// Same rule for the main relay stream (game socket), see the prediction wait.
	Tekken6Rollback::RelaySendStallWatchdog relayMainStall_;
	std::array<u32, 2> nativeSendQueueUnpaced_{};
	bool nativeStallReportWritten_ = false;
	double nativeWaitReportAt_ = 0;
	u32 nativeWaitReportSequence_ = 0, nativeWaitReports_ = 0;
	std::array<u32, 28> nativeWaitManager_{};
	std::array<u64, 2> nativeWaitClock_{};
	static constexpr u32 SCENE_READY_PC = 0x08A2C414;
	static constexpr std::array<u32, 6> SCENE_READY_SIGNATURE{
		0x0E221F1C, 0, 0x0E26DE61, 0x00402021, 0x5040FF96, 0x8E020408};
	u32 consumedSceneReadyBypasses_ = 0;
	u32 syncMonitorVisits_ = 0, syncMonitorOwnedScenes_ = 0;
	static constexpr std::array<u32, 8> SIMULATION_SIGNATURE{
		0x27BDFFE0, 0xAFB20008, 0x3C1208C1, 0xAFB10004, 0xAFBF0014, 0xAFB40010, 0xAFB3000C, 0xAFB00000};
	static constexpr std::array<u32, 3> SIMULATION_CALLERS{0x0888361C, 0x08883664, 0x08A2C440};
	static constexpr std::array<u32, 3> SIMULATION_RETURNS{0x0A220D0A, 0x0A220D0A, 0x0A28B09C};
	static constexpr std::array<u32, 3> SIMULATION_DELAY{0, 0, 0x8E020408};
	u32 simulationAdmitted_ = 0, simulationDeferred_ = 0, simulationZeroArguments_ = 0;
	bool simulationTicket_ = false;
	std::array<u32, 2> simulationLiveReplay_{};
	struct ContinuousReplayPair { int frame = -1; GGPORollback::Inputs inputs{}; };
	std::array<ContinuousReplayPair, 32> continuousReplayInputs_{};
	bool continuousAdmitted_ = false, continuousReference_ = false;
	bool verifyContinuousCorrections_ = true, continuousPruneConfirmedCheckpoints_ = false;
	int continuousReferenceFrame_ = 0;
	u32 continuousReferences_ = 0, continuousNormalReturns_ = 0;
	u64 continuousRootCapture_ = 0;
	u32 continuousRouteObservations_ = 0, continuousPeerIP_ = 0, continuousBindAttempts_ = 0, continuousHeadAttempts_ = 0;
	int continuousHeadFrame_ = 0, continuousSocket_ = 0;
	u32 continuousDrainPolls_ = 0;
	double continuousDrainDeadline_ = 0.0;
	u16 continuousPort_ = 0;
	u8 continuousTag_ = 0;
	Tekken6Rollback::OnlineInbox::MAC continuousPeer_{};
	Tekken6Rollback::ReplayReadinessWindow continuousReplayWindow_{};
	static constexpr u32 ROUTE_PC = 0x089FF390;
	static constexpr std::array<u32, 8> ROUTE_SIGNATURE{0x27A6000E, 0x02602021, 0x00C02821, 0x0440FFF1, 0x240BFFFF, 0x8FA30008, 0x97A2000C, 0xA7A00014};
	u32 initialPhysical_ = 0;
	u64 controllerSamples_ = 0, controllerReplayed_ = 0;
	std::array<bool, 2> originalPresent_{};
	std::array<bool, 8> liveConfirmed_{};
	std::array<std::array<u8, 0x930>, 2> liveWrongFighters_{};
	u64 liveHeadTicks_ = 0, liveCorrectionTicks_ = 0, liveCorrectionEffects_ = 0;
	u32 missingNativeUpdates_ = 0, waitBypasses_ = 0, lateNativeInputs_ = 0, consumedWhileRemoteAbsent_ = 0, nativeWaitClamps_ = 0;
	u32 localInputFrames_ = 0, localInputActiveFrames_ = 0, localInputChanges_ = 0;
	// v1.0.7 (2026-12-19) input-arrival diagnostics: where in this side's frame new
	// remote inputs were taken in (ms after the frame started), and how long relay
	// packets waited in the inbox before that. 2 ms buckets, the last is 18+ ms.
	struct MsHistogram {
		std::array<u32, 10> buckets{};
		u64 count = 0;
		double sumMs = 0.0, maxMs = 0.0;
		void Add(double ms) {
			if (!(ms >= 0.0)) return;
			++buckets[std::min<size_t>(buckets.size() - 1, (size_t)(ms / 2.0))];
			++count; sumMs += ms; maxMs = std::max(maxMs, ms);
		}
	};
	MsHistogram inputTakeInPhase_, relayInboxWait_;
	// Frame-advantage balancer: GGPO arrival totals at the previous pacing poll.
	uint64_t paceArrivals_ = 0;
	int64_t paceArrivalLateSum_ = 0;
	u32 lastLocalHeld_[2] = {};
	bool localInputSeen_ = false;
	u32 rejectedReadyValue_ = 0, rejectedNativeReady_ = 0;
	u32 offlineCutsBeforeStart_ = 0;
	u32 transientSequenceWaits_ = 0;
	std::array<u32, 28> rejectedManager_{};
	std::array<u32, 2> rejectedFlags_{};
	bool shadowBytesPreserved_ = true;
	u32 shadowArena_ = 0, shadowCopies_ = 0, shadowUpdates_ = 0;
	Tekken6Rollback::ShadowInputTransaction shadowTransaction_;
	GGPORollback::Inputs originalInputs_;
	std::array<u32, 2> originalRecordAddresses_{};
	std::vector<u32> boundaryAddresses_;
	u32 resetFencePC_ = 0;
	bool resetFenceInstalled_ = false, resetFenceObserved_ = false, resetFenceValid_ = false;
	// pending input, admitted input, scene ticket, shadow, replay, reference, confirmed tail.
	std::array<u32, 7> resetFenceState_{};
	std::array<u32, 32> resetFenceRegisters_{};
	std::array<u32, 64> resetFenceStack_{};
	bool resetFenceStackValid_ = false;
	std::array<u32, 36> resetNetworkScene_{};
	bool resetNetworkSceneValid_ = false;
	u64 boundaryToken_ = 0;
	u32 boundaryCalls_ = 0;
	int steppingAtCapture_ = 0, stopsDuringCorrection_ = 0;
	u32 skippedPolls_ = 0;
	uint64_t nextCapture_ = 1;
	std::array<GGPORollback::Inputs, CORRECTION_UPDATES> records_{};
	GGPORollback::PreparedFrame prepared_;
	GGPORollback::Stats ggpoStats_;
	std::string report_, error_, cleanupError_, phase_ = "waiting";
	bool failureRequiresStop_ = false;
	bool nativeAborting_ = false, nativeAbortExitedOnline_ = false;
	// v1.0.6 failure -> match end (EndMatchInsteadOfStop).
	uint32_t failureMatchEnds_ = 0;
	bool matchEndAbandonedReplay_ = false, matchEndRecoveredHead_ = false;
	bool nativeStartupAborted_ = false;
	bool nativeDisconnectPending_ = false;
	std::string nativeDisconnectReason_;
	std::array<u32, 12> nativeDisconnectPreflight_{};
	double nativeDisconnectWaitDeadline_ = 0;
	u32 nativeDisconnectRetirementWaits_ = 0;
	double nativeAbortDeadline_ = 0.0;
	u32 nativeAbortManager_ = 0;
	SaveState::PdpRollbackTimelinePtr timeline_;
	// Release callback handles while their provider is still alive during unwinding.
	std::unique_ptr<GGPORollback::Session> ggpo_;
	static constexpr size_t TERMINAL_POLL_CAPACITY = 4096;
	TerminalPollTrace<TERMINAL_POLL_CAPACITY> terminalPolls_;
	bool terminalReplayAttempted_ = false, terminalReplayActive_ = false, terminalReplayVerified_ = false;
	bool terminalRamMatched_ = false, terminalRegistersMatched_ = false, terminalTicksMatched_ = false;
	u64 terminalRootCapture_ = 0, terminalEffectHead_ = 0, terminalControlHead_ = 0;
	u32 terminalDifferentWords_ = 0;
	std::array<u64, 4> terminalMismatchMarks_{};
	double terminalDeadline_ = 0.0;
	std::vector<std::array<u32, 3>> terminalDifferences_;
	State terminalExpected_;
	u32 continuousManager_ = 0;
	RetainedLocalTail terminalTail_;
	bool terminalTailInspected_ = false, terminalTailBound_ = false, terminalTailValid_ = false;
	State expected_;
	KernelRollbackThreadRuntime referenceRuntime_;
	bool runtimeMatched_ = false;
	double plannedStartDeadline_ = 0.0;
	u32 first_ = 0, localSlot_ = 0, warmupFirst_ = 0, actualButtons_ = 0, differentWords_ = 0;
	bool warmed_ = false;
	std::vector<std::array<u32, 3>> differences_;
	u64 effects_ = 0;
	bool installed_ = false, done_ = false, passed_ = false, ramMatched_ = false, registersMatched_ = false, ticksMatched_ = false;
	bool recovered_ = false, released_ = false;
};

NativeSession::NativeSession(const std::string &report, bool correction, bool boundary, bool shadow, bool live, bool controller, bool continuous, bool auditOnly, bool automatic)
	: impl_(std::make_unique<Impl>(report, correction, boundary, shadow, live, controller, continuous, auditOnly, automatic)) {}
NativeSession::~NativeSession() = default;
bool NativeSession::BeforeRun() { return impl_->BeforeRun(); }
bool NativeSession::Replaying() const { return impl_->Replaying(); }
bool NativeSession::OwnsStop() const { return impl_->OwnsStop(); }
bool NativeSession::AuthorizesNativePdpSender(uint64_t token, int receiver) const { return impl_->AuthorizesNativePdpSender(token, receiver); }
bool NativeSession::Finish() { return impl_->Finish(); }
bool NativeSession::CanRearmAfterAbort() const { return impl_->CanRearmAfterAbort(); }
bool NativeSession::AuthorizesRoundWire(uint64_t token, const std::array<u8, 16> &session, u32 epoch) const {
	return impl_->AuthorizesRoundWire(token, session, epoch);
}
bool NativeSession::PinOutgoingInputs(uint8_t *bytes, size_t size) { return impl_->PinOutgoingInputs(bytes, size); }
void NativeSession::SendEarlyInputs() { impl_->SendEarlyInputs(); }

static std::unique_ptr<NativeSession> coreExperiment;
static unsigned coreExperimentGeneration = 0;
void PollCoreExperiment() {
	if (PSP_GetBootState() != BootState::Complete || g_paramSFO.GetDiscID() != "ULUS10466" || Memory::g_MemorySize != 32 * 1024 * 1024) return;
	const bool research = !g_Config.sTekken6RollbackCoreProbe.empty();
	if (!coreExperiment) {
		if (research) { if (!IsOwnedResearchServer()) return; }
		else {
			// Log each change of the activation gate. Unlike report files this
			// needs no memory-stick access, so a silent non-start is diagnosable.
			static int lastGate = -1;
			const auto control = __NetAdhocControlCheckpointStatus();
			const int gate = (g_Config.bEnableTekken6Rollback ? 1 : 0) | (control.valid ? 2 : 0) |
				(control.connected ? 4 : 0) | (control.relay ? 8 : 0);
			if (gate != lastGate) {
				lastGate = gate;
				NOTICE_LOG(Log::sceNet, "Tekken6 rollback activation gate: setting=%d control=%d connected=%d relay=%d",
					gate & 1, (gate >> 1) & 1, (gate >> 2) & 1, (gate >> 3) & 1);
			}
			if (gate != 15) return;
		}
	}
	if (coreExperiment && coreExperiment->CanRearmAfterAbort()) coreExperiment.reset();
	if (!coreExperiment) {
		const unsigned generation = ++coreExperimentGeneration;
		automaticCoreSession = !research;
		std::string report;
		if (automaticCoreSession) {
			const Path directory = GetSysDirectory(DIRECTORY_SYSTEM);
			File::CreateFullPath(directory);
			// Once per app launch, delete old match reports (keeps the newest 30, more
			// than Report a Problem packs) on a background I/O thread.
			static std::atomic<bool> prunedOnce{false};
			if (!prunedOnce.exchange(true, std::memory_order_relaxed) && g_threadManager.IsInitialized()) {
				class PruneRollbackLogsTask : public Task {
				public:
					explicit PruneRollbackLogsTask(Path dir) : dir_(std::move(dir)) {}
					TaskType Type() const override { return TaskType::IO_BLOCKING; }
					TaskPriority Priority() const override { return TaskPriority::LOW; }
					void Run() override {
						constexpr size_t KEEP = 30;
						std::vector<File::FileInfo> existing;
						if (!File::GetFilesInDir(dir_, &existing, "json")) return;
						std::vector<File::FileInfo> autoLogs;
						for (const auto &entry : existing) {
							if (!entry.isDirectory && entry.name.rfind("tekken6-rollback-auto-", 0) == 0)
								autoLogs.push_back(entry);
						}
						if (autoLogs.size() <= KEEP) return;
						std::sort(autoLogs.begin(), autoLogs.end(), [](const File::FileInfo &a, const File::FileInfo &b) {
							return a.mtime > b.mtime;
						});
						for (size_t i = KEEP; i < autoLogs.size(); ++i)
							File::Delete(autoLogs[i].fullName);
					}
				private:
					Path dir_;
				};
				g_threadManager.EnqueueTask(new PruneRollbackLogsTask(directory));
			}
			report = (directory / ("tekken6-rollback-auto-" + std::to_string(ReportProcessID()) + "-" + std::to_string(generation) + ".json")).ToString();
		} else {
			report = g_Config.sTekken6RollbackCoreProbe + (generation == 1 ? std::string() : ".session-" + std::to_string(generation) + ".json");
		}
		const bool auditOnly = research && g_Config.bTekken6RollbackAuditOnly;
		RollbackReplayProfiler::ResetRound();
		coreExperiment = std::make_unique<NativeSession>(report, !auditOnly, true, !auditOnly, !auditOnly, false, !auditOnly, auditOnly, automaticCoreSession);
	}
	if (!coreExperiment->BeforeRun()) Core_Stop();
}
void ResetCoreExperiment() {
	// Keep report names unique for the process. Reloading a guest must not
	// overwrite a failed session (or its first-stall sidecar) with "waiting".
	coreExperiment.reset(); pendingRoundContinuation.reset(); automaticCoreSession = false;
	SaveState::ClearPdpRollbackBufferCache();
	netcodeStatus.store(NetcodeStatus::DelayBased, std::memory_order_relaxed);
	UpdateRollbackMatchState();  // the game is closing: the player's settings come back now
}
bool CoreExperimentReplaying() { return coreExperiment && coreExperiment->Replaying(); }
void SendEarlyInputs() { if (coreExperiment) coreExperiment->SendEarlyInputs(); }
bool PinOutgoingInputs(uint8_t *bytes, size_t size) { return coreExperiment && coreExperiment->PinOutgoingInputs(bytes, size); }
bool OwnsExperimentalCut() {
	return experimentalCut && Core_IsExecutionBoundary() && coreExperiment &&
		g_paramSFO.GetDiscID() == "ULUS10466" && Memory::g_MemorySize == 32 * 1024 * 1024 &&
		((automaticCoreSession && g_Config.bEnableTekken6Rollback) || (!g_Config.sTekken6RollbackCoreProbe.empty() && IsOwnedResearchServer()));
}
bool OwnsNativePdpSender(uint64_t token, int receiver) {
	return coreExperiment && g_Config.bEnableTekken6Rollback && g_paramSFO.GetDiscID() == "ULUS10466" &&
		Memory::g_MemorySize == 32 * 1024 * 1024 && coreExperiment->AuthorizesNativePdpSender(token, receiver);
}
bool OwnsAgreedRoundReset(uint64_t token, const std::array<u8, 16> &session, u32 epoch) {
	return OwnsExperimentalCut() && coreExperiment->AuthorizesRoundWire(token, session, epoch);
}
}  // namespace Tekken6Rollback
