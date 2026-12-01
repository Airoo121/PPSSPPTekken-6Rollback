// Copyright (c) 2021- PPSSPP Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

#include <cstdint>
#include <chrono>
#include <map>
#include <array>
#include <cstring>
#include <stdexcept>
#include "Core/GGPORollback.h"
#include "Core/Debugger/WebSocket/ReplaySubscriber.h"
#include "Core/Config.h"
#include "Core/CoreParameter.h"
#include "Core/CoreTiming.h"
#include "Core/RetroAchievements.h"
#include "Core/SaveState.h"
#include "Common/Data/Encoding/Base64.h"
#include "Common/Swap.h"
#include "Common/Data/Text/Parsers.h"
#include "Core/HLE/sceRtc.h"
#include "Core/HLE/sceAtrac.h"
#include "Core/HLE/HLE.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceNet.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HLE/proAdhoc.h"
#include "Core/HLE/NetAdhocCommon.h"
#include "Common/TimeUtil.h"
#include "Core/HLE/ReplaceTables.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/JitCommon/JitCommon.h"
#include "Core/MIPS/JitCommon/JitBlockCache.h"
#include "Core/MemMap.h"
#include "Core/MemMapHelpers.h"
#include "Core/Core.h"
#include "Core/Replay.h"
#include "Core/RollbackSnapshotStore.h"
#include "Core/Tekken6RollbackInput.h"
#include "Core/Tekken6RollbackGame.h"
#include "Core/System.h"

#ifdef OPTIONAL
#undef OPTIONAL
#endif

// One synchronous, loopback-only full-machine restore check. It creates its own
// guest/network fixture in a disposable headless process; no online session uses it.
static void WebSocketPdpControlStatus(DebuggerRequest &req) {
	Core_RunOnCPUThread([&] {
		const auto status = __NetAdhocControlCheckpointStatus();
		auto &json = req.Respond();
		json.writeBool("valid", status.valid);
		json.writeBool("initialized", status.initialized);
		json.writeBool("worker", status.worker);
		json.writeBool("connected", status.connected);
		json.writeBool("matching", status.matching);
		json.writeInt("pendingRequests", (int)status.pendingRequests);
		json.writeInt("pendingEvents", (int)status.pendingEvents);
		json.writeInt("mode", status.mode);
		json.writeInt("callbacks", status.callbacks);
		json.writeBool("busy", status.busy);
		json.writeBool("needsLogin", status.needsLogin);
		json.writeBool("serverConnected", status.serverConnected);
		json.writeBool("controlSocketPresent", status.controlSocketPresent);
		AdhocControlLease lease;
		AdhocPdpCheckpointPtr transport;
		std::string reason;
		const bool eligible = lease.Held() && Memory::IsActive() && currentMIPS &&
			__NetCanRetainPdpTransport() && __NetAdhocCapturePdpCheckpoint(&transport, &reason);
		json.writeBool("transportCheckpointEligible", eligible);
		if (!eligible) json.writeString("transportBlockReason", reason.empty() ? "Control worker busy or retained network prerequisites absent" : reason);
	});
}

static void WebSocketPdpMachineTest(DebuggerRequest &req) {
	bool activeControl = false, deferredFrames = false;
	if (!req.ParamBool("activeControl", &activeControl, DebuggerParamType::OPTIONAL) ||
		!req.ParamBool("deferredFrames", &deferredFrames, DebuggerParamType::OPTIONAL)) return;
	Core_RunOnCPUThread([&] {
		int depth = -1;
		if (PSP_GetBootState() != BootState::Complete || !PSP_CoreParameter().headLess || !Core_IsStepping() ||
			Achievements::HardcoreModeActive() || !SaveState::IsRollbackGameSupported(g_paramSFO.GetDiscID()) ||
			!g_Config.bEnableWlan || g_netInited || netAdhocInited || netAdhocctlInited ||
			!HLEGetImmediateCallState(&depth) || depth != 0 || Memory::g_MemorySize != 32 * 1024 * 1024) {
			return req.Fail("Requires a fresh stopped supported Tekken headless process, WLAN enabled, 32 MiB RAM and no initialized networking");
		}
		auto call = [](const char *module, u32 nid, std::initializer_list<u32> arguments) {
			size_t index = 0;
			for (u32 value : arguments) {
				currentMIPS->r[MIPS_REG_A0 + index++] = value;
			}
			CallSyscall(MIPSOpcode(GetSyscallOp(module, nid)));
			return (int)currentMIPS->r[MIPS_REG_V0];
		};
		struct Fixture {
			decltype(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) peer = INVALID_SOCKET;
			decltype(peer) controlListener = INVALID_SOCKET;
			decltype(peer) controlPeer = INVALID_SOCKET;
			std::string controlServer = g_Config.sProAdhocServer;
			SockAddrIN4 localhost = g_localhostIP;
			bool localServer = isLocalServer;
			bool upnp = g_Config.bEnableUPnP;
			int relayMode = g_Config.iAdhocServerRelayMode;
			u16 offset = portOffset;
			int mode = adhocctlCurrentMode;
			int pdp = 0;
			u32 scratch = 0;
			bool net = false;
			bool adhoc = false;
			bool active = false;
			SaveState::PdpRollbackSnapshotPtr snapshot;
			SaveState::PdpRollbackTimelinePtr timeline;
			~Fixture() {
				const bool timelineSafe = !timeline || SaveState::EndPdpRollbackTimeline(timeline, nullptr);
				const bool safe = timelineSafe && (!active || SaveState::CancelPdpRollbackSnapshot(snapshot, nullptr));
				if (safe) {
					if (netAdhocctlInited) NetAdhocctl_Term();
					if (pdp > 0) {
						NetAdhocPdp_Delete(pdp, 0);
					}
					if (scratch) {
						userMemory.Free(scratch);
					}
					if (adhoc) {
						CallSyscall(MIPSOpcode(GetSyscallOp("sceNetAdhoc", 0xA62C6F57)));
					}
					if (net) {
						CallSyscall(MIPSOpcode(GetSyscallOp("sceNet", 0x281928A9)));
					}
				}
				if (controlPeer != INVALID_SOCKET) closesocket(controlPeer);
				if (controlListener != INVALID_SOCKET) closesocket(controlListener);
				g_Config.sProAdhocServer = controlServer;
				if (peer != INVALID_SOCKET) {
					closesocket(peer);
				}
				g_localhostIP = localhost;
				isLocalServer = localServer;
				g_Config.bEnableUPnP = upnp;
				g_Config.iAdhocServerRelayMode = relayMode;
				portOffset = offset;
				adhocctlCurrentMode = mode;
			}
		} fixture;
		g_localhostIP.in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		isLocalServer = true;
		g_Config.bEnableUPnP = false;
		g_Config.iAdhocServerRelayMode = (int)AdhocServerRelayMode::AlwaysOff;
		portOffset = 0;
		std::string error;
		const char *stage = "network initialization";
		auto test = [&]() -> bool {
			if (call("sceNet", 0x39AF39A6, {65536, 32, 4096, 32, 4096}) != 0) {
				return false;
			}
			fixture.net = true;
			if (call("sceNetAdhoc", 0xE1D621D7, {}) != 0) {
				return false;
			}
			fixture.adhoc = true;
			adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;
			stage = "loopback socket creation";
			u32 size = 4096;
			fixture.scratch = userMemory.Alloc(size, false, "PDP machine restore test");
			if (!fixture.scratch) {
				return false;
			}
			const u32 base = fixture.scratch;
			SceNetEtherAddr mac{};
			getLocalMac(&mac);
			memcpy(Memory::GetPointerWriteUnchecked(base), &mac, sizeof(mac));
			fixture.pdp = call("sceNetAdhoc", 0x6F92741B, {base, 0, 4096, 1});
			if (fixture.pdp <= 0 || fixture.pdp > MAX_SOCKET) {
				return false;
			}
			const auto hostID = adhocSockets[fixture.pdp - 1]->data.pdp.id;
			sockaddr_in target{};
			socklen_t length = sizeof(target);
			if (getsockname(hostID, reinterpret_cast<sockaddr *>(&target), &length) != 0 || target.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
				return false;
			}
			fixture.peer = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
			sockaddr_in peerAddress{};
			peerAddress.sin_family = AF_INET;
			peerAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			if (fixture.peer == INVALID_SOCKET || bind(fixture.peer, reinterpret_cast<sockaddr *>(&peerAddress), sizeof(peerAddress)) != 0) {
				return false;
			}
			length = sizeof(peerAddress);
			if (getsockname(fixture.peer, reinterpret_cast<sockaddr *>(&peerAddress), &length) != 0) {
				return false;
			}
			auto ready = [](auto socket, int micros) {
				fd_set sockets;
				FD_ZERO(&sockets);
				FD_SET(socket, &sockets);
				timeval wait{0, micros};
				return select((int)socket + 1, &sockets, nullptr, nullptr, &wait) == 1;
			};
			auto inject = [&](const char *packet) {
				return sendto(fixture.peer, packet, 6, MSG_NOSIGNAL, reinterpret_cast<sockaddr *>(&target), sizeof(target)) == 6 && ready(hostID, 50000);
			};
			auto receive = [&](u32 flag = 1) { return call("sceNetAdhoc", 0xDFE53E03, {(u32)fixture.pdp, base + 16, base + 24, base + 64, base + 32, 0, flag}); };
			auto sendPacket = [&]() { return call("sceNetAdhoc", 0xABED3790, {(u32)fixture.pdp, base, ntohs(peerAddress.sin_port), base + 64, 6, 0, 1}); };
			auto userRAM = []() {
				auto replacements = SaveAndClearReplacements();
				std::vector<u32> blocks;
				if (MIPSComp::jit) {
					blocks = MIPSComp::jit->SaveAndClearEmuHackOps();
				}
				const u8 *ram = Memory::GetPointerUnchecked(0x08800000);
				std::vector<u8> result(ram, ram + 24 * 1024 * 1024);
				if (MIPSComp::jit) {
					MIPSComp::jit->RestoreSavedEmuHackOps(blocks);
				}
				RestoreSavedReplacements(replacements);
				return result;
			};
			int controlSocket = (int)INVALID_SOCKET;
			auto controlUntil = [](const std::function<bool()> &condition) {
				// This owned fixture only changes the dispatch flag; it never
				// reenters a CPU loop from the debugger callback.
				Core_Resume();
				bool done = false;
				for (int i = 0; i < 500 && !done; ++i) {
					{ AdhocControlLease lease; if (lease.Held()) done = condition(); }
					if (!done) sleep_ms(1, "control-fixture-progress");
				}
				Core_Break(BreakReason::HLEDebugBreak);
				return done;
			};
			if (activeControl) {
				stage = "owned control TCP server";
				fixture.controlListener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
				sockaddr_in listenAddress{};
				listenAddress.sin_family = AF_INET;
				listenAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
				listenAddress.sin_port = htons(SERVER_PORT);
				if (fixture.controlListener == INVALID_SOCKET ||
					bind(fixture.controlListener, reinterpret_cast<sockaddr *>(&listenAddress), sizeof(listenAddress)) != 0 ||
					listen(fixture.controlListener, 1) != 0) return false;
				g_Config.sProAdhocServer = "127.0.0.1";
				Memory::Memset(base + 256, 0, 32);
				Memory::Memcpy(base + 260, "ULUS10466", 9);
				stage = "native control init and login";
				call("sceNetAdhocctl", 0xE26F226E, {4096, 32, base + 256});
				if (!controlUntil([] { return g_adhocServerConnected; }) || !ready(fixture.controlListener, 50000)) return false;
				fixture.controlPeer = accept(fixture.controlListener, nullptr, nullptr);
				if (fixture.controlPeer == INVALID_SOCKET) return false;
				auto readControl = [&](void *buffer, size_t size) {
					size_t received = 0;
					while (received < size) {
						if (!ready(fixture.controlPeer, 50000)) return false;
						int count = recv(fixture.controlPeer, static_cast<char *>(buffer) + received, (int)(size - received), 0);
						if (count <= 0) return false;
						received += count;
					}
					return true;
				};
				SceNetAdhocctlLoginPacketC2S login{};
				if (!readControl(&login, sizeof(login)) || login.base.opcode != OPCODE_LOGIN) return false;
				auto pumpControl = [&]() {
					CoreTiming::Idle(currentMIPS, (int)usToCycles(10000));
					CoreTiming::Advance(currentMIPS);
					call("ThreadManForUser", 0x369ED59D, {});
				};
				auto noRequests = [] { const auto status = __NetAdhocControlCheckpointStatus(); return status.valid && status.pendingRequests == 0; };
				for (int i = 0; i < 20 && !noRequests(); ++i) pumpControl();
				if (!noRequests()) return false;
				stage = "native control group connection";
				Memory::Memcpy(base + 288, "GGPOCHK", 8);
				call("sceNetAdhocctl", 0x0AD043ED, {base + 288});
				if (!controlUntil([] { return !isAdhocctlNeedLogin; })) return false;
				for (int i = 0; i < 20 && !noRequests(); ++i) pumpControl();
				stage = "owned control CONNECT read";
				SceNetAdhocctlConnectPacketC2S connect{};
				do { if (!readControl(&connect.base, 1)) return false; } while (connect.base.opcode == OPCODE_PING);
				if (connect.base.opcode != OPCODE_CONNECT || !readControl(&connect.group, sizeof(connect.group))) return false;
				stage = "owned control BSSID acknowledgement";
				SceNetAdhocctlConnectBSSIDPacketS2C connected{};
				connected.base.opcode = OPCODE_CONNECT_BSSID;
				connected.mac = mac;
				if (send(fixture.controlPeer, reinterpret_cast<const char *>(&connected), sizeof(connected), MSG_NOSIGNAL) != sizeof(connected) ||
					!controlUntil([] { const auto status = __NetAdhocControlCheckpointStatus(); return status.valid && status.pendingEvents != 0; })) return false;
				stage = "native control callback completion";
				call("sceNetAdhoc", 0x756E6E6F, {});
				const auto controlDeadline = CoreTiming::GetTicks(currentMIPS) + usToCycles(2500000);
				for (int i = 0; i < 100000 && CoreTiming::GetTicks(currentMIPS) < controlDeadline &&
					(adhocctlState != ADHOCCTL_STATE_CONNECTED || isAdhocctlBusy); ++i) pumpControl();
				call("ThreadManForUser", 0x369ED59D, {});
				const auto controlStatus = __NetAdhocControlCheckpointStatus();
				if (!controlStatus.valid || !controlStatus.connected || isAdhocctlBusy || controlStatus.pendingEvents || controlStatus.pendingRequests) {
					error = "state=" + std::to_string(adhocctlState) + " busy=" + std::to_string(isAdhocctlBusy) + " events=" + std::to_string(controlStatus.pendingEvents) + " requests=" + std::to_string(controlStatus.pendingRequests);
					return false;
				}
				controlSocket = metasocket.load();
			}
			Memory::Memset(base + 16, 0, 16);
			Memory::WriteUnchecked_U32(16, base + 32);
			Memory::Memset(base + 64, 0xCC, 16);
			stage = "machine snapshot capture";
			const auto captureBegin = std::chrono::steady_clock::now();
			if (!SaveState::CapturePdpRollbackSnapshot(&fixture.snapshot, &error)) {
				return false;
			}
			const double captureMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - captureBegin).count();
			const size_t snapshotBytes = SaveState::PdpRollbackSnapshotBytes(fixture.snapshot);
			fixture.active = true;
			const auto started = std::chrono::steady_clock::now();
			stage = "live packet recording";
			if (receive() != (int)SCE_NET_ADHOC_ERROR_WOULD_BLOCK || !inject("FIRST1")) {
				return false;
			}
			Memory::WriteUnchecked_U32(2, base + 32);
			if (receive() != (int)SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE || Memory::ReadUnchecked_U32(base + 32) != 6) {
				return false;
			}
			Memory::WriteUnchecked_U32(16, base + 32);
			if (receive() != 0 || sendPacket() != 0 || !ready(fixture.peer, 50000)) {
				return false;
			}
			char packet[16];
			if (recv(fixture.peer, packet, sizeof(packet), 0) != 6 || memcmp(packet, "FIRST1", 6) != 0) {
				return false;
			}
			const auto headRAM = userRAM();
			stage = "sealing the live head";
			std::array<u32, 32> headRegs;
			memcpy(headRegs.data(), currentMIPS->r, sizeof(currentMIPS->r));
			const auto headTicks = CoreTiming::GetTicks(currentMIPS);
			const u32 headPC = currentMIPS->pc;
			if (!SaveState::SealPdpRollbackSnapshot(fixture.snapshot, &error) || !inject("FUTUR1")) {
				return false;
			}
			const auto restoreBegin = std::chrono::steady_clock::now();
			stage = "full-machine restore";
			if (!SaveState::RestorePdpRollbackSnapshot(fixture.snapshot, &error)) {
				return false;
			}
			const double restoreMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - restoreBegin).count();
			stage = "recorded packet replay";
			if (receive() != (int)SCE_NET_ADHOC_ERROR_WOULD_BLOCK) {
				return false;
			}
			Memory::WriteUnchecked_U32(2, base + 32);
			if (receive() != (int)SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE) {
				return false;
			}
			Memory::WriteUnchecked_U32(16, base + 32);
			if (receive() != 0 || sendPacket() != 0) {
				return false;
			}
			stage = "RAM/register/timing comparison and finish";
			if (headTicks != CoreTiming::GetTicks(currentMIPS) || headPC != currentMIPS->pc ||
				memcmp(headRegs.data(), currentMIPS->r, sizeof(currentMIPS->r)) != 0 || headRAM != userRAM() ||
				!SaveState::FinishPdpRollbackSnapshot(fixture.snapshot, &error)) {
				return false;
			}
			fixture.active = false;
			stage = "native queue preservation";
			if (ready(fixture.peer, 0) || adhocSockets[fixture.pdp - 1]->data.pdp.id != hostID) {
				return false;
			}
			Memory::WriteUnchecked_U32(16, base + 32);
			if (receive() != 0 || memcmp(Memory::GetPointerUnchecked(base + 64), "FUTUR1", 6) != 0) {
				return false;
			}
			// Receive arguments point to output storage. Replaying an empty poll must
			// not clobber a speculative branch's bytes; short packets write only their
			// actual prefix. Keep send payload and timing comparisons strict.
			stage = "receive output semantics capture";
			Memory::Memset(base + 16, 0, 16);
			Memory::WriteUnchecked_U32(16, base + 32);
			Memory::Memset(base + 64, 0x11, 16);
			if (!SaveState::CapturePdpRollbackSnapshot(&fixture.snapshot, &error)) return false;
			fixture.active = true;
			if (receive() != (int)SCE_NET_ADHOC_ERROR_WOULD_BLOCK || !inject("TAIL01")) return false;
			Memory::WriteUnchecked_U32(2, base + 32);
			if (receive() != (int)SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE) return false;
			Memory::WriteUnchecked_U32(16, base + 32);
			if (receive() != 0) return false;
			std::array<u8, 6> receivedMAC;
			memcpy(receivedMAC.data(), Memory::GetPointerUnchecked(base + 16), receivedMAC.size());
			const u16 receivedPort = Memory::ReadUnchecked_U16(base + 24);
			if (!SaveState::SealPdpRollbackSnapshot(fixture.snapshot, &error) || !SaveState::RestorePdpRollbackSnapshot(fixture.snapshot, &error)) return false;
			stage = "receive output semantics replay";
			Memory::Memset(base + 64, 0xA5, 16);
			Memory::Memset(base + 16, 0xD3, 6);
			Memory::WriteUnchecked_U16(0x4321, base + 24);
			auto bytesAre = [&](u32 address, u32 length, u8 value) {
				const u8 *data = Memory::GetPointerUnchecked(address);
				return std::all_of(data, data + length, [=](u8 byte) { return byte == value; });
			};
			if (receive() != (int)SCE_NET_ADHOC_ERROR_WOULD_BLOCK || !bytesAre(base + 64, 16, 0xA5) ||
				!bytesAre(base + 16, 6, 0xD3) || Memory::ReadUnchecked_U16(base + 24) != 0x4321 || Memory::ReadUnchecked_U32(base + 32) != 16) return false;
			Memory::WriteUnchecked_U32(2, base + 32);
			if (receive() != (int)SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE || Memory::ReadUnchecked_U32(base + 32) != 6 ||
				memcmp(Memory::GetPointerUnchecked(base + 64), "TA", 2) != 0 || !bytesAre(base + 66, 14, 0xA5)) return false;
			Memory::WriteUnchecked_U32(16, base + 32);
			if (receive() != 0 || Memory::ReadUnchecked_U32(base + 32) != 6 || memcmp(Memory::GetPointerUnchecked(base + 64), "TAIL01", 6) != 0 ||
				!bytesAre(base + 70, 10, 0xA5) || memcmp(receivedMAC.data(), Memory::GetPointerUnchecked(base + 16), 6) != 0 ||
				Memory::ReadUnchecked_U16(base + 24) != receivedPort || !SaveState::FinishPdpRollbackSnapshot(fixture.snapshot, &error)) return false;
			fixture.active = false;
			if (activeControl) {
				stage = "peer-info query recording";
				if (!SaveState::CapturePdpRollbackSnapshot(&fixture.snapshot, &error)) return false;
				fixture.active = true;
				if (call("sceNetAdhocctl", 0x8DB83FDC, {base, sizeof(SceNetAdhocctlPeerInfoEmu), base + 512}) != 0) return false;
				std::array<u8, sizeof(SceNetAdhocctlPeerInfoEmu)> peerInfo;
				memcpy(peerInfo.data(), Memory::GetPointerUnchecked(base + 512), peerInfo.size());
				if (!SaveState::SealPdpRollbackSnapshot(fixture.snapshot, &error) || !SaveState::RestorePdpRollbackSnapshot(fixture.snapshot, &error)) return false;
				const std::string nickname = g_Config.sNickName;
				g_Config.sNickName = "Changed host query data";
				const int result = call("sceNetAdhocctl", 0x8DB83FDC, {base, sizeof(SceNetAdhocctlPeerInfoEmu), base + 512});
				const bool hostPreserved = g_Config.sNickName == "Changed host query data";
				g_Config.sNickName = nickname;
				if (result != 0 || !hostPreserved || memcmp(peerInfo.data(), Memory::GetPointerUnchecked(base + 512), peerInfo.size()) != 0 ||
					!SaveState::FinishPdpRollbackSnapshot(fixture.snapshot, &error)) return false;
				fixture.active = false;
			}
			// Restore an actual PSP WAIT_NET and replay its scheduled notification
			// callbacks through CoreTiming, including empty polls before the packet.
			stage = "pending receive setup";
			const SceUID waitingThread = __KernelGetCurThread();
			Memory::Memset(base + 16, 0, 16);
			Memory::WriteUnchecked_U32(16, base + 32);
			Memory::Memset(base + 64, 0xDD, 16);
			receive(0);
			auto waiting = [&]() {
				u32 error = 0;
				const auto *thread = kernelObjects.Get<PSPThread>(waitingThread, error);
				return thread && !error && thread->isWaitingFor(WAITTYPE_NET, hostID);
			};
			auto pump = [](int count) {
				for (int i = 0; i < count; ++i) {
					CoreTiming::Idle(currentMIPS, (int)usToCycles(100));
					CoreTiming::Advance(currentMIPS);
				}
			};
			const auto pendingCaptureBegin = std::chrono::steady_clock::now();
			if (!waiting() || !SaveState::CapturePdpRollbackSnapshot(&fixture.snapshot, &error)) {
				return false;
			}
			const double pendingCaptureMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pendingCaptureBegin).count();
			fixture.active = true;
			stage = "recording scheduled callbacks";
			pump(8);
			if (!waiting() || !inject("WAIT01")) {
				return false;
			}
			int callbackSteps = 0;
			while (waiting() && callbackSteps < 32) {
				pump(1);
				++callbackSteps;
			}
			if (waiting() || memcmp(Memory::GetPointerUnchecked(base + 64), "WAIT01", 6) != 0) {
				return false;
			}
			const auto callbackRAM = userRAM();
			std::array<u32, 32> callbackRegs;
			memcpy(callbackRegs.data(), currentMIPS->r, sizeof(currentMIPS->r));
			const auto callbackTicks = CoreTiming::GetTicks(currentMIPS);
			const u32 callbackPC = currentMIPS->pc;
			stage = "restoring the waiting PSP thread";
			if (!SaveState::SealPdpRollbackSnapshot(fixture.snapshot, &error) || !inject("WAITF2")) {
				return false;
			}
			const auto pendingRestoreBegin = std::chrono::steady_clock::now();
			if (!SaveState::RestorePdpRollbackSnapshot(fixture.snapshot, &error) || !waiting()) {
				return false;
			}
			const double pendingRestoreMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pendingRestoreBegin).count();
			stage = "replaying scheduled callbacks";
			pump(8);
			if (!waiting()) {
				return false;
			}
			pump(callbackSteps);
			if (waiting() || callbackTicks != CoreTiming::GetTicks(currentMIPS) || callbackPC != currentMIPS->pc ||
				memcmp(callbackRegs.data(), currentMIPS->r, sizeof(currentMIPS->r)) != 0 || callbackRAM != userRAM() ||
				!SaveState::FinishPdpRollbackSnapshot(fixture.snapshot, &error)) {
				return false;
			}
			fixture.active = false;
			stage = "pending callback queue preservation";
			Memory::WriteUnchecked_U32(16, base + 32);
			if (receive() != 0 || memcmp(Memory::GetPointerUnchecked(base + 64), "WAITF2", 6) != 0) {
				return false;
			}
			int ggpoCorrections = 0, ggpoReplayed = 0, livePackets = 0, recoveredHeads = 0;
			size_t peakPdpPages = 0;
			if (g_paramSFO.GetDiscID() == "ULUS10466") {
				stage = "rolling GGPO PDP history creation";
				if (!SaveState::BeginPdpRollbackTimeline(&fixture.timeline, 10, 128 * 1024 * 1024, &error)) return false;
				Memory::WriteUnchecked_U32(1, base + 128);
				Memory::WriteUnchecked_U32(0, base + 132);
				uint64_t nextCapture = 0;
				auto remoteInput = [](u32 frame) {
					GGPORollback::Record record{};
					Tekken6Rollback::WriteWord(record.data(), frame + 3);
					return record;
				};
				auto fold = [](u32 value, u32 local, u32 remote, u32 packet) { return value * 33 + local * 7 + remote + packet; };
				GGPORollback::Callbacks callbacks;
				callbacks.save = [&](int frame, std::vector<u8> &token) {
					if (Memory::ReadUnchecked_U32(base + 132) != (u32)frame) return false;
					const uint64_t id = ++nextCapture;
					if (!SaveState::CapturePdpRollbackTimeline(fixture.timeline, id, &error)) {
						int pendingDepth = -1;
						const bool immediate = HLEGetImmediateCallState(&pendingDepth);
						error += "; frame=" + std::to_string(frame) + " core=" + CoreStateToString(coreState) +
							" immediate=" + std::to_string(immediate) + " depth=" + std::to_string(pendingDepth) +
							" transport=" + std::to_string(__NetCanRetainPdpTransport());
						return false;
					}
					token.resize(sizeof(id)); memcpy(token.data(), &id, sizeof(id));
					peakPdpPages = std::max(peakPdpPages, SaveState::GetPdpRollbackTimelineStats(fixture.timeline).pageBytes);
					return true;
				};
				callbacks.load = [&](const std::vector<u8> &token) {
					uint64_t id; if (token.size() != sizeof(id)) return false;
					memcpy(&id, token.data(), sizeof(id));
					return SaveState::RestorePdpRollbackTimeline(fixture.timeline, id, &error);
				};
				callbacks.release = [&](const std::vector<u8> &token) {
					uint64_t id; if (token.size() != sizeof(id)) throw std::runtime_error("Invalid PDP capture token");
					memcpy(&id, token.data(), sizeof(id));
					std::string releaseError;
					if (!SaveState::ReleasePdpRollbackTimeline(fixture.timeline, id, &releaseError)) throw std::runtime_error(releaseError);
				};
				callbacks.advance = [&](const GGPORollback::Inputs &inputs, bool replay) {
					const u32 frame = Memory::ReadUnchecked_U32(base + 132);
					const char incoming[6] = {'G', 'P', (char)frame, 'I', 'N', '!'};
					if (!replay && !inject(incoming)) return false;
					Memory::WriteUnchecked_U32(16, base + 32);
					if (receive() != 0 || memcmp(Memory::GetPointerUnchecked(base + 64), incoming, 6) != 0 || sendPacket() != 0) return false;
					if (!replay) {
						if (!ready(fixture.peer, 50000) || recv(fixture.peer, packet, sizeof(packet), 0) != 6 || memcmp(packet, incoming, 6) != 0) return false;
						++livePackets;
					} else if (ready(fixture.peer, 0)) return false;
					const u32 value = fold(Memory::ReadUnchecked_U32(base + 128), Tekken6Rollback::ReadWord(inputs[0].data()),
						Tekken6Rollback::ReadWord(inputs[1].data()), Tekken6Rollback::ReadWord((const u8 *)incoming));
					Memory::WriteUnchecked_U32(value, base + 128);
					Memory::WriteUnchecked_U32(frame + 1, base + 132);
					CoreTiming::Idle(currentMIPS, (int)usToCycles(100));
					CoreTiming::Advance(currentMIPS);
					// Timer callbacks can request an HLE epilogue. Complete it through
					// an ordinary clock syscall before the next checkpoint boundary.
					call("ThreadManForUser", 0x369ED59D, {});
					int settledDepth = -1;
					return HLEGetImmediateCallState(&settledDepth) && settledDepth == 0;
				};
				{
					auto advanceModel = callbacks.advance;
					if (deferredFrames) callbacks.advance = {};
					GGPORollback::Session ggpo({"ULUS10466", 0xFFFFFFF0U, 1, 8, 0}, std::move(callbacks));
					auto step = [&](const GGPORollback::Record &local) {
						if (!deferredFrames) return ggpo.Step(local) == GGPORollback::StepResult::Advanced;
						GGPORollback::PreparedFrame frame;
						return ggpo.PrepareFrame(&local, &frame) == GGPORollback::PrepareResult::Ready && !frame.replay &&
							advanceModel(frame.inputs, false) && ggpo.CommitFrame(frame.id);
					};
					auto correct = [&]() {
						if (!deferredFrames) return ggpo.Correct();
						for (int i = 0; i < 17; ++i) {
							GGPORollback::PreparedFrame frame;
							const auto result = ggpo.PrepareFrame(nullptr, &frame);
							if (result == GGPORollback::PrepareResult::Idle) return true;
							if (result != GGPORollback::PrepareResult::Ready || !frame.replay ||
								!advanceModel(frame.inputs, true) || !ggpo.CommitFrame(frame.id)) return false;
						}
						return false;
					};
					u32 expected = 1;
					for (u32 frame = 0; frame < 144; ++frame) {
						stage = "GGPO PDP live input/update";
						GGPORollback::Record local{};
						Tekken6Rollback::WriteWord(local.data(), frame * 2 + 1);
						const char incoming[6] = {'G', 'P', (char)frame, 'I', 'N', '!'};
						expected = fold(expected, frame * 2 + 1, frame + 3, Tekken6Rollback::ReadWord((const u8 *)incoming));
						if (!step(local)) { error += ggpo.Error(); return false; }
						if (frame % 4 == 3) {
							stage = "GGPO PDP late confirmation and four-frame correction";
							if (Memory::ReadUnchecked_U32(base + 128) == expected) return false;
							for (u32 f = frame - 3; f <= frame; ++f) {
								if (ggpo.Receive(0xFFFFFFF0U + f, remoteInput(f)) != GGPORollback::ReceiveResult::Accepted) return false;
							}
							// A packet newer than the sealed head must survive restore
							// and every replayed receive. It is read only after closing.
							if (frame == 143 && !inject("GGFUTR")) return false;
							if (!correct() || !SaveState::FinishPdpRollbackTimelineReplay(fixture.timeline, &error)) { error += ggpo.Error(); return false; }
							if (Memory::ReadUnchecked_U32(base + 128) != expected || Memory::ReadUnchecked_U32(base + 132) != frame + 1 ||
								ggpo.GetStats().lastCorrectionFrames != 4 || ready(fixture.peer, 0)) return false;
						}
					}
					ggpoCorrections = (int)ggpo.GetStats().corrections;
					ggpoReplayed = (int)ggpo.GetStats().replayedFrames;
				}
				stage = "GGPO PDP history retirement and future packet";
				const auto retired = SaveState::GetPdpRollbackTimelineStats(fixture.timeline);
				if (ggpoCorrections != 36 || ggpoReplayed != 144 || livePackets != 144 || retired.count || retired.pageBytes || retired.failed) return false;
				std::string rejected;
				if (SaveState::ReleasePdpRollbackTimeline(fixture.timeline, 0, &rejected) ||
					SaveState::RestorePdpRollbackTimeline(fixture.timeline, 0, &rejected) ||
					SaveState::CapturePdpRollbackTimeline(fixture.timeline, 1, &rejected) ||
					SaveState::GetPdpRollbackTimelineStats(fixture.timeline).failed ||
					!SaveState::EndPdpRollbackTimeline(fixture.timeline, &error)) return false;
				fixture.timeline.reset();
				Memory::WriteUnchecked_U32(16, base + 32);
				if (receive() != 0 || memcmp(Memory::GetPointerUnchecked(base + 64), "GGFUTR", 6) != 0 ||
					adhocSockets[fixture.pdp - 1]->data.pdp.id != hostID) return false;
				for (int scenario = 0; scenario < (activeControl ? 3 : 2); ++scenario) {
					stage = "PDP recovery checkpoint setup";
					const SceUID recoveryThread = __KernelGetCurThread();
					auto recoveryWaiting = [&]() {
						u32 waitError = 0;
						const auto *thread = kernelObjects.Get<PSPThread>(recoveryThread, waitError);
						return thread && !waitError && thread->isWaitingFor(WAITTYPE_NET, hostID);
					};
					Memory::WriteUnchecked_U32(16, base + 32);
					if (scenario == 1) {
						stage = "PDP recovery pending wait setup";
						receive(0);
						if (!recoveryWaiting()) return false;
					}
					stage = "PDP recovery timeline capture";
					if (!SaveState::BeginPdpRollbackTimeline(&fixture.timeline, 4, 64 * 1024 * 1024, &error) ||
						!SaveState::CapturePdpRollbackTimeline(fixture.timeline, 1, &error)) return false;
					std::string rejected;
					if (SaveState::RecoverPdpRollbackTimeline(fixture.timeline, &rejected) ||
						__NetAdhocFinishPdpHeadRecovery({}, &rejected) || SaveState::GetPdpRollbackTimelineStats(fixture.timeline).failed) return false;
					stage = "PDP recovery live receive";
					if (!inject("RECOV1")) return false;
					if (scenario != 1) {
						if (receive() != 0) return false;
					} else {
						int attempts = 0;
						while (recoveryWaiting() && ++attempts < 32) pump(1);
						if (recoveryWaiting()) return false;
						call("ThreadManForUser", 0x369ED59D, {});
					}
					stage = "PDP recovery live send";
					if (sendPacket() != 0 || !ready(fixture.peer, 50000) ||
						recv(fixture.peer, packet, sizeof(packet), 0) != 6 || memcmp(packet, "RECOV1", 6) != 0) return false;
					const auto recoveryRAM = userRAM();
					std::array<u32, 32> recoveryRegs;
					memcpy(recoveryRegs.data(), currentMIPS->r, sizeof(currentMIPS->r));
					const auto recoveryTicks = CoreTiming::GetTicks(currentMIPS);
					const u32 recoveryPC = currentMIPS->pc;
					stage = "PDP recovery branch restore";
					if (!inject("RCVFUT") || !SaveState::RestorePdpRollbackTimeline(fixture.timeline, 1, &error)) return false;
					stage = scenario == 0 ? "abandoning incomplete replay" : "recovering divergent outgoing effect";
					if (scenario == 2) {
						stage = "recovering rejected controller disconnect";
						if (call("sceNetAdhocctl", 0x34401D65, {}) != (int)SCE_NET_ADHOCCTL_ERROR_BUSY ||
							!SaveState::GetPdpRollbackTimelineStats(fixture.timeline).failed) return false;
					}
					if (scenario == 1) {
						// The first recorded effect is a receive callback. A send must
						// fail closed without sending or consuming the future packet.
						if (sendPacket() == 0 || !SaveState::GetPdpRollbackTimelineStats(fixture.timeline).failed || ready(fixture.peer, 0)) return false;
					}
					if (!SaveState::RecoverPdpRollbackTimeline(fixture.timeline, &error) ||
						recoveryTicks != CoreTiming::GetTicks(currentMIPS) || recoveryPC != currentMIPS->pc ||
						memcmp(recoveryRegs.data(), currentMIPS->r, sizeof(currentMIPS->r)) != 0 || recoveryRAM != userRAM() || recoveryWaiting()) return false;
					const auto recovered = SaveState::GetPdpRollbackTimelineStats(fixture.timeline);
					if (recovered.count || recovered.pageBytes || recovered.failed || recovered.replaying ||
						SaveState::CapturePdpRollbackTimeline(fixture.timeline, 2, &rejected) ||
						SaveState::RecoverPdpRollbackTimeline(fixture.timeline, &rejected) ||
						adhocSockets[fixture.pdp - 1]->data.pdp.id != hostID) return false;
					fixture.timeline.reset();
					Memory::WriteUnchecked_U32(16, base + 32);
					if (receive() != 0 || memcmp(Memory::GetPointerUnchecked(base + 64), "RCVFUT", 6) != 0 ||
						sendPacket() != 0 || !ready(fixture.peer, 50000) || recv(fixture.peer, packet, sizeof(packet), 0) != 6 ||
						memcmp(packet, "RCVFUT", 6) != 0 || ready(fixture.peer, 0)) return false;
					++recoveredHeads;
				}
			}
			if (activeControl) {
				stage = "control lease defers and releases queued TCP message";
				int messages;
				{
					AdhocControlLease lease;
					if (!lease.Held() || metasocket.load() != controlSocket || !g_adhocServerConnected) return false;
					messages = GetChatMessageCount();
					SceNetAdhocctlChatPacketS2C chat{};
					chat.base.base.opcode = OPCODE_CHAT;
					memcpy(chat.base.message, "rollback control lease", 23);
					memcpy(chat.name.data, "owned peer", 11);
					if (send(fixture.controlPeer, reinterpret_cast<const char *>(&chat), sizeof(chat), MSG_NOSIGNAL) != sizeof(chat)) return false;
					Core_Resume();
					sleep_ms(30, "control-fixture-held-lease");
					Core_Break(BreakReason::HLEDebugBreak);
					if (GetChatMessageCount() != messages) return false;
				}
				if (!controlUntil([&] { return GetChatMessageCount() == messages + 1; })) return false;
				AdhocControlLease lease;
				if (!lease.Held() || metasocket.load() != controlSocket || !g_adhocServerConnected ||
					adhocctlState != ADHOCCTL_STATE_CONNECTED) return false;
			}
			auto &json = req.Respond();
			json.writeBool("passed", true);
			json.writeBool("activeControl", activeControl);
			json.writeBool("deferredFrames", deferredFrames);
			json.writeBool("controlSocketRetained", activeControl);
			json.writeBool("controlMessageDeferred", activeControl);
			json.writeInt("comparedUserRamBytes", 24 * 1024 * 1024);
			json.writeFloat("snapshotBytes", (double)snapshotBytes);
			json.writeFloat("captureMs", captureMs);
			json.writeFloat("restoreMs", restoreMs);
			json.writeFloat("sequenceElapsedMs", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
			json.writeBool("gprPcTicksMatched", true);
			json.writeBool("nativeSocketRetained", true);
			json.writeBool("noDuplicateSend", true);
			json.writeBool("futurePacketPreserved", true);
			json.writeBool("receiveOutputSemantics", true);
			json.writeBool("peerInfoQueryReplayed", activeControl);
			json.writeBool("pendingWaitRestored", true);
			json.writeInt("recoveredPdpHeads", recoveredHeads);
			json.writeInt("ggpoPdpCorrections", ggpoCorrections);
			json.writeInt("ggpoPdpReplayedFrames", ggpoReplayed);
			json.writeInt("ggpoPdpLivePackets", livePackets);
			json.writeFloat("ggpoPdpPeakPageBytes", (double)peakPdpPages);
			json.writeBool("ggpoPdpHistoryReleased", ggpoCorrections == 36);
			json.writeBool("scheduledCallbacksReplayed", true);
			json.writeFloat("pendingSnapshotBytes", (double)SaveState::PdpRollbackSnapshotBytes(fixture.snapshot));
			json.writeFloat("pendingCaptureMs", pendingCaptureMs);
			json.writeFloat("pendingRestoreMs", pendingRestoreMs);
			return true;
		};
		if (!test()) {
			req.Fail(std::string("PDP full-machine test failed at ") + stage + "; discard this isolated process: " + error);
		}
	});
}

// Read native CPU state only on the CPU thread. No hook or memory mutation.
struct Tekken6ConsumerMemory {
	bool CanRead(u32 address, u32 size) const { return Memory::IsValidRange(address, size); }
	u32 Word(u32 address) const { return Memory::ReadUnchecked_U32(address); }
	u8 Byte(u32 address) const { return Memory::ReadUnchecked_U8(address); }
	u32 Instruction(u32 address) const { return Memory::Read_Instruction(address, true).encoding; }
};
static bool InspectTekken6Consumer(Tekken6Rollback::InputMode mode, u32 slot, Tekken6Rollback::ConsumerCut *cut) {
	if (!currentMIPS) {
		return false;
	}
	const Tekken6Rollback::ConsumerRegisters regs{currentMIPS->pc, currentMIPS->r[MIPS_REG_S1],
		currentMIPS->r[MIPS_REG_S2], currentMIPS->r[MIPS_REG_V0]};
	return Tekken6Rollback::InspectConsumer(g_paramSFO.GetDiscID(), Memory::g_MemorySize, mode, slot, regs, Tekken6ConsumerMemory{}, cut);
}
static void WebSocketTekken6Consumer(DebuggerRequest &req) {
	std::string mode;
	u32 slot = 0;
	if (!req.ParamString("mode", &mode) || !req.ParamU32("slot", &slot)) {
		return;
	}
	if ((mode != "offline" && mode != "online") || slot < 1 || slot > 2) {
		return req.Fail("Expected offline/online mode and native slot 1/2");
	}
	Core_RunOnCPUThread([&] {
		int depth = -1;
		if (PSP_GetBootState() != BootState::Complete || !PSP_CoreParameter().headLess || !Core_IsStepping() ||
			Achievements::HardcoreModeActive() || !HLEGetImmediateCallState(&depth) || depth != 0) {
			return req.Fail("Consumer inspection requires a stopped isolated headless process without deferred HLE work");
		}
		Tekken6Rollback::ConsumerCut cut;
		if (!InspectTekken6Consumer(mode == "online" ? Tekken6Rollback::InputMode::Online : Tekken6Rollback::InputMode::Offline, slot, &cut)) {
			return req.Fail("Not a verified Tekken 6 input-consumer boundary");
		}
		auto &json = req.Respond();
		json.writeString("mode", mode);
		json.writeUint("manager", cut.manager);
		json.writeUint("slot", cut.slot);
		json.writeUint("localSlot", cut.localSlot);
		json.writeBool("remote", cut.remote);
		json.writeUint("sequence", cut.sequence);
		json.writeUint("producer", cut.producer);
		json.writeUint("ringCapacity", cut.ringCapacity);
		json.writeUint("record", cut.record);
		json.writeUint("flags", cut.flags);
		json.writeString("recordBase64", Base64Encode(Memory::GetPointerUnchecked(cut.record), 76));
	});
}

static void WebSocketTekken6Readiness(DebuggerRequest &req) {
	Core_RunOnCPUThread([&] {
		int depth = -1;
		if (PSP_GetBootState() != BootState::Complete || !PSP_CoreParameter().headLess || !Core_IsStepping() ||
			!currentMIPS || Achievements::HardcoreModeActive() || !HLEGetImmediateCallState(&depth) || depth != 0) {
			return req.Fail("Readiness inspection requires a stopped isolated headless process without deferred HLE work");
		}
		const Tekken6Rollback::ReadinessRegisters regs{currentMIPS->pc, currentMIPS->r[MIPS_REG_A0], currentMIPS->r[MIPS_REG_V0]};
		Tekken6Rollback::ReadinessCut cut;
		if (!Tekken6Rollback::InspectReadiness(g_paramSFO.GetDiscID(), Memory::g_MemorySize, regs, Tekken6ConsumerMemory{}, &cut)) {
			return req.Fail("Not a verified Tekken 6 pre-update readiness boundary");
		}
		auto &json = req.Respond();
		json.writeUint("manager", cut.manager);
		json.writeUint("localSlot", cut.localSlot);
		json.writeBool("nativeReady", cut.nativeReady);
		json::JsonWriter::ArrayScope slotsScope(json, "slots");
		for (const auto &slot : cut.slots) {
			json::JsonWriter::DictScope slotScope(json);
			json.writeUint("sequence", slot.sequence);
			json.writeUint("producer", slot.producer);
			json.writeUint("record", slot.record);
			json.writeUint("flags", slot.flags);
			json.writeBool("present", slot.present);
			if (slot.present) {
				json.writeString("recordBase64", Base64Encode(Memory::GetPointerUnchecked(slot.record), 76));
			} else {
				json.writeNull("recordBase64");
			}
		}
	});
}

// Explicitly requested offline experiments only. No automatic hook, packet I/O or
// live session uses this connection-owned input/snapshot coordinator.
class Tekken6InputExperiment {
public:
	void Handle(DebuggerRequest &req) {
		std::string action;
		if (!req.ParamString("action", &action)) {
			return;
		}
		uint32_t slot = 0, tag = 0, predictionLimit = 8;
		std::string encoded, mode = "offline";
		bool packet = false;
		if (action == "configure") {
			if (!req.ParamU32("slot", &slot) || !req.ParamU32("tag", &tag) ||
				(req.HasParam("predictionLimit") && !req.ParamU32("predictionLimit", &predictionLimit))) {
				return;
			}
			if (req.HasParam("mode") && !req.ParamString("mode", &mode)) {
				return;
			}
			if (slot < 1 || slot > 2 || tag > 255 || predictionLimit > 16 || (mode != "offline" && mode != "online")) {
				return req.Fail("Expected slot 1/2, byte tag, prediction limit 0..16 and offline/online input mode");
			}
		} else if (action == "ingest") {
			packet = req.HasParam("packet");
			if (packet == req.HasParam("body") || !req.ParamString(packet ? "packet" : "body", &encoded)) {
				return req.Fail("Provide exactly one base64 packet or body");
			}
			if (encoded.size() > (packet ? 1368 : 268)) {
				return req.Fail("Encoded input exceeds the verified format bound");
			}
		} else if (action != "apply" && action != "capture" && action != "restore" && action != "status" && action != "clear") {
			return req.Fail("Expected configure, ingest, apply, capture, restore, status or clear");
		}
		Core_RunOnCPUThread([&] {
			int depth = -1;
			if (PSP_GetBootState() != BootState::Complete || !PSP_CoreParameter().headLess || !Core_IsStepping() ||
				g_Config.bEnableWlan || g_netInited || netAdhocInited || Achievements::HardcoreModeActive() ||
				g_paramSFO.GetDiscID() != "ULUS10466" || Memory::g_MemorySize != 32 * 1024 * 1024 ||
				!HLEGetImmediateCallState(&depth) || depth != 0) {
				return req.Fail("Requires a stopped offline ULUS10466 headless process with no networking or deferred HLE work");
			}
			if (failed_) {
				return req.Fail("Input experiment restore failed; discard this isolated emulator process");
			}
			if (action == "clear") {
				inputs_.Deactivate();
				state_.clear();
				decoders_ = {};
				active_ = false;
			} else if (action == "configure") {
				Cut cut;
				const auto nativeMode = mode == "online" ? Tekken6Rollback::InputMode::Online : Tekken6Rollback::InputMode::Offline;
				if (active_ || !InspectCut(nativeMode, slot, &cut)) {
					return req.Fail("Configure once at the verified player input-consumer return; clear before reconfiguring");
				}
				if (!inputs_.Reset("ULUS10466", cut.sequence, (uint8_t)tag, predictionLimit)) {
					return req.Fail("Input timeline configuration rejected");
				}
				manager_ = cut.manager;
				mode_ = nativeMode;
				slot_ = slot;
				active_ = true;
			} else if (action != "status") {
				if (!active_) {
					return req.Fail("Configure the input experiment first");
				}
				if (action == "ingest") {
					const auto bytes = Base64Decode(encoded.data(), encoded.size());
					const auto result = packet ? inputs_.ReceivePacket(bytes.data(), bytes.size()) : inputs_.ReceiveBody(bytes.data(), bytes.size());
					using Result = Inputs::ReceiveResult;
					if (result != Result::Accepted && result != Result::Duplicate && result != Result::Empty) {
						return req.Fail("Input rejected: malformed, wrong tag, outside retained window or conflicting confirmation");
					}
				} else if (action == "restore") {
					if (state_.empty()) {
						return req.Fail("No input-consumer checkpoint captured");
					}
					ReplayAbort();
					CoreTiming::SetBreakDeadlineUs(0);
					std::string error;
					if (SaveState::LoadFromRam(state_, &error) != CChunkFileReader::ERROR_NONE ||
						!__AtracRestoreRollbackDecoders(decoders_) || !inputs_.RewindAfterRestore(capturedFrame_)) {
						failed_ = true;
						return req.Fail("Input-consumer restore failed; discard this isolated process: " + error);
					}
					Core_ResetException();
					Cut cut;
					if (!InspectCut(mode_, slot_, &cut) || cut.manager != manager_ || cut.sequence != (uint32_t)capturedFrame_) {
						failed_ = true;
						return req.Fail("Restored input-consumer identity changed; discard this isolated process");
					}
				} else {
					Cut cut;
					if (!InspectCut(mode_, slot_, &cut) || cut.manager != manager_ || cut.sequence != (uint32_t)inputs_.NextFrame()) {
						return req.Fail("Expected the next verified input-consumer boundary for this manager and player");
					}
					if (action == "capture") {
						if (!state_.empty()) {
							return req.Fail("This experiment retains one immutable baseline checkpoint");
						}
						if (SaveState::SaveToRam(state_) != CChunkFileReader::ERROR_NONE || !__AtracCaptureRollbackDecoders(&decoders_)) {
							state_.clear();
							decoders_ = {};
							return req.Fail("Input-consumer checkpoint capture failed");
						}
						capturedFrame_ = inputs_.NextFrame();
					} else {
						auto candidate = inputs_;
						Tekken6Rollback::Input chosen;
						std::array<uint8_t, 76> bytes{};
						if (!candidate.TakeNext(&chosen) || !chosen.ToNormalized(bytes.data(), bytes.size())) {
							return req.Fail("Input application stalled: confirmation/correction required or prediction budget exhausted");
						}
						Memory::Memcpy(cut.record, bytes.data(), (u32)bytes.size(), "Tekken6OfflineInput");
						inputs_ = std::move(candidate);
					}
				}
			}
			auto &json = req.Respond();
			json.writeBool("active", active_);
			json.writeString("mode", mode_ == Tekken6Rollback::InputMode::Online ? "online" : "offline");
			json.writeUint("slot", slot_);
			json.writeFloat("nextFrame", (double)inputs_.NextFrame());
			json.writeFloat("confirmedEnd", (double)inputs_.ConfirmedEnd());
			if (auto frame = inputs_.CorrectionFrame()) {
				json.writeFloat("correctionFrame", (double)*frame);
			} else {
				json.writeNull("correctionFrame");
			}
			json.writeFloat("snapshotBytes", (double)state_.size());
			json.writeFloat("capturedFrame", (double)capturedFrame_);
		});
	}

private:
	struct Cut { u32 manager; u32 sequence; u32 record; };
	static bool InspectCut(Tekken6Rollback::InputMode mode, u32 slot, Cut *cut) {
		Tekken6Rollback::ConsumerCut native;
		if (!InspectTekken6Consumer(mode, slot, &native)) {
			return false;
		}
		*cut = {native.manager, native.sequence, native.record};
		return true;
	}
	using Inputs = Tekken6Rollback::RemoteInputs<64>;
	Inputs inputs_;
	std::vector<u8> state_;
	AtracRollbackDecoders decoders_;
	u64 capturedFrame_ = 0;
	u32 manager_ = 0;
	u32 slot_ = 0;
	Tekken6Rollback::InputMode mode_ = Tekken6Rollback::InputMode::Offline;
	bool active_ = false;
	bool failed_ = false;
};

// Passive, explicitly bound native receive copies. No game input is injected and
// no socket is read/sent by these commands. One debugger connection owns the token.
class Tekken6LiveInputInbox {
public:
	~Tekken6LiveInputInbox() { __NetAdhocStopTekkenInputInbox(token_); }
	void Handle(DebuggerRequest &req) {
		std::string action, mac, privateSessionEncoded;
		uint32_t socket = 0, port = 0, tag = 0, limit = 8, matchEpoch = 0;
		Tekken6Rollback::OnlineInbox::MAC peer{};
		Tekken6Rollback::OnlineInbox::PrivateSession privateSession{};
		if (!req.ParamString("action", &action)) {
			return;
		}
		if (action == "start") {
			if (!req.ParamU32("socket", &socket) || !req.ParamU32("port", &port) || !req.ParamU32("tag", &tag) ||
				!req.ParamString("peer", &mac)) {
				return;
			}
			if (!socket || socket > MAX_SOCKET || !port || port > 65535 || tag > 255 || !ParseMacAddress(mac, peer.data())) {
				return req.Fail("Expected PDP socket, peer MAC, port 1..65535 and byte tag");
			}
			if (req.HasParam("privateSession") || req.HasParam("matchEpoch")) {
				if (!req.ParamString("privateSession", &privateSessionEncoded) || !req.ParamU32("matchEpoch", &matchEpoch)) {
					return;
				}
				const auto decoded = Base64Decode(privateSessionEncoded.data(), privateSessionEncoded.size());
				if (decoded.size() != privateSession.size() || !matchEpoch ||
					std::all_of(decoded.begin(), decoded.end(), [](uint8_t b) { return b == 0; })) {
					return req.Fail("Expected nonzero 16-byte privateSession and matchEpoch for T6GP capture");
				}
				std::copy(decoded.begin(), decoded.end(), privateSession.begin());
			}
		} else if (action == "drain") {
			if (req.HasParam("limit") && !req.ParamU32("limit", &limit)) {
				return;
			}
			if (!limit || limit > 32) {
				return req.Fail("Expected packet limit 1..32");
			}
		} else if (action != "status" && action != "stop") {
			return req.Fail("Expected start, drain, status or stop");
		}
		Core_RunOnCPUThread([&] {
			if (action == "stop") {
				__NetAdhocStopTekkenInputInbox(token_);
				token_ = 0;
				req.Respond();
				return;
			}
			if (PSP_GetBootState() != BootState::Complete || g_paramSFO.GetDiscID() != "ULUS10466" ||
				Achievements::HardcoreModeActive() || !g_Config.bEnableWlan || !g_netInited || !netAdhocInited ||
				Memory::g_MemorySize != 32 * 1024 * 1024) {
				return req.Fail("Requires online ULUS10466 with 32 MiB RAM; no input capture started");
			}
			if (action == "start") {
				if (token_ && __NetAdhocTekkenInputInboxStatus().token == token_ && __NetAdhocTekkenInputInboxStatus().active) {
					return req.Fail("Stop this connection's input inbox before starting another");
				}
				const u32 manager = Memory::ReadUnchecked_U32(0x08C19CCC);
				if (manager < 0x08800000 || manager > 0x0A000000 - 112 || !Memory::IsValidRange(manager, 112) ||
					Memory::ReadUnchecked_U32(manager + 8) != 1 || Memory::ReadUnchecked_U32(manager + 16) != 1 ||
					Memory::ReadUnchecked_U32(manager + 20) < 1 || Memory::ReadUnchecked_U32(manager + 20) > 2) {
					return req.Fail("Tekken's online fight input manager is not active");
				}
				token_ = __NetAdhocStartTekkenInputInbox("ULUS10466", (int)socket, peer, (u16)port, (u8)tag, privateSession, matchEpoch);
				if (!token_) {
					return req.Fail("PDP input inbox is owned, or the route/socket is invalid");
				}
			}
			const auto state = __NetAdhocTekkenInputInboxStatus();
			if (!token_ || token_ != state.token) {
				return req.Fail("No input inbox owned by this connection");
			}
			auto &json = req.Respond();
			json.writeFloat("token", (double)token_);
			json.writeBool("active", state.active);
			json.writeUint("fault", (u32)state.fault);
			json.writeFloat("acceptedPackets", (double)state.accepted);
			json.writeUint("pendingPackets", (u32)state.pending);
			Tekken6Rollback::OnlineInbox::FailureSample failure;
			if (__NetAdhocTekkenInputFailure(token_, &failure)) {
				json.pushDict("rejectedPacket");
				json.writeFloat("observedBytes", (double)failure.observedSize);
				json.writeBool("inputBody", failure.inputBody);
				json.writeFloat("receivedUs", (double)failure.packet.receivedUs);
				json.writeString("base64", Base64Encode(failure.packet.bytes.data(), failure.packet.size));
				json.pop();
			}
			if (action == "drain") {
				json.pushArray("packets");
				Tekken6Rollback::OnlineInbox::Packet packet;
				for (u32 i = 0; i < limit && __NetAdhocPopTekkenInput(token_, &packet); ++i) {
					json.pushDict();
					json.writeString("base64", Base64Encode(packet.bytes.data(), packet.size));
					json.writeFloat("receivedUs", (double)packet.receivedUs);
					json.pop();
				}
				json.pop();
			}
		});
	}
private:
	u64 token_ = 0;
};

// A single offline checkpoint per debugger connection. This uses ordinary savestate
// semantics; it must never be exposed as an online rollback operation.
class OfflineReplayCheckpoint : public DebuggerSubscriber {
public:
	void HandleTekkenInput(DebuggerRequest &req) { inputExperiment_.Handle(req); }
	void HandleTekkenOnlineInput(DebuggerRequest &req) { liveInbox_.Handle(req); }
	void Handle(DebuggerRequest &req) {
		std::string action;
		if (!req.ParamString("action", &action))
			return;
		if (action != "capture" && action != "restore" && action != "clear")
			return req.Fail("Expected capture, restore or clear");
		Core_RunOnCPUThread([&] {
			if (action == "clear") {
				std::vector<u8>().swap(state_);
				req.Respond();
				return;
			}
			if (PSP_GetBootState() != BootState::Complete || !PSP_CoreParameter().headLess ||
				!Core_IsStepping() || g_Config.bEnableWlan || Achievements::HardcoreModeActive()) {
				req.Fail("Requires stopped offline headless emulation without hardcore mode");
				return;
			}
			if (action == "restore" && state_.empty()) {
				req.Fail("No checkpoint captured on this connection");
				return;
			}
			const auto begin = std::chrono::steady_clock::now();
			std::string error;
			std::vector<SaveState::RestoreStageTiming> timings;
			CChunkFileReader::Error result;
			if (action == "capture") {
				state_.clear();
				result = SaveState::SaveToRam(state_);
			} else {
				// Replay cursors are host-side and are not part of the savestate.
				// The caller must submit its recorded segment again after restore.
				ReplayAbort();
				CoreTiming::SetBreakDeadlineUs(0);
				result = SaveState::LoadFromRam(state_, &error, &timings);
				Core_ResetException();
			}
			const double elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
			if (result != CChunkFileReader::ERROR_NONE) {
				state_.clear();
				req.Fail("Checkpoint operation failed: " + error);
				return;
			}
			JsonWriter &json = req.Respond();
			json.writeFloat("bytes", (double)state_.size());
			json.writeFloat("elapsedMs", elapsedMs);
			json.pushDict("stagesMs");
			for (const auto &stage : timings)
				json.writeFloat(stage.name, stage.milliseconds);
			json.pop();
			json.writeFloat("us", (double)CoreTiming::GetGlobalTimeUs());
		});
	}
	void HandleHistory(DebuggerRequest &req) {
		std::string action;
		if (!req.ParamString("action", &action)) {
			return;
		}
		const bool needsFrame = action == "capture" || action == "restore" || action == "discardBefore" || action == "discardAfter" || action == "release";
		uint32_t frame = 0;
		uint32_t maxSnapshots = 9;
		uint32_t budgetMiB = 128;
		if (needsFrame && !req.ParamU32("frame", &frame)) {
			return;
		}
		if (action == "configure") {
			if (!req.ParamU32("maxSnapshots", &maxSnapshots) || !req.ParamU32("pageBudgetMiB", &budgetMiB)) {
				return;
			}
			if (maxSnapshots < 2 || maxSnapshots > 32 || budgetMiB < 32 || budgetMiB > 512) {
				return req.Fail("Expected 2..32 snapshots and a 32..512 MiB page budget");
			}
		} else if (!needsFrame && action != "clear" && action != "status") {
			return req.Fail("Expected configure, capture, restore, release, discardBefore, discardAfter, clear or status");
		}
		Core_RunOnCPUThread([&] {
			if (action == "clear") {
				History().Clear();
				decoderHistory_.clear();
				std::vector<u8>().swap(historyScratch_);
				WriteHistoryStats(req, 0, 0);
				return;
			}
			if (historyFailed_) {
				req.Fail("A history restore failed; discard this isolated emulator process");
				return;
			}
			if (PSP_GetBootState() != BootState::Complete || !PSP_CoreParameter().headLess ||
				!Core_IsStepping() || g_Config.bEnableWlan || Achievements::HardcoreModeActive()) {
				req.Fail("Requires stopped offline headless emulation without hardcore mode");
				return;
			}
			const auto begin = std::chrono::steady_clock::now();
			auto &scratch = historyScratch_;
			if (action == "configure") {
				history_.Clear();
				decoderHistory_.clear();
				// Limits cannot change in place; replace the connection's store.
				historyOwner_ = std::make_unique<RollbackSnapshotStore>(maxSnapshots, (size_t)budgetMiB * 1024 * 1024);
			} else if (action == "release") {
				if (!History().ReleaseFrame(frame)) {
					req.Fail("No retained snapshot with this capture ID");
					return;
				}
				decoderHistory_.erase(frame);
			} else if (action == "discardBefore") {
				History().DiscardBefore(frame);
				decoderHistory_.erase(decoderHistory_.begin(), decoderHistory_.lower_bound(frame));
			} else if (action == "discardAfter") {
				History().DiscardAfter(frame);
				decoderHistory_.erase(decoderHistory_.upper_bound(frame), decoderHistory_.end());
			} else if (action == "capture") {
				if (History().Count() && frame <= History().LastFrame()) {
					req.Fail("History capture rejected: frame order");
					return;
				}
				if (History().Count() == History().MaxSnapshots()) {
					req.Fail("History capture rejected: snapshot limit");
					return;
				}
				if (SaveState::SaveToRam(scratch) != CChunkFileReader::ERROR_NONE) {
					req.Fail("History serialization failed");
					return;
				}
				AtracRollbackDecoders decoders;
				if (!__AtracCaptureRollbackDecoders(&decoders)) {
					req.Fail("A native audio decoder cannot be checkpointed");
					return;
				}
				const auto result = History().Capture(frame, scratch);
				if (result != RollbackSnapshotStore::Result::Stored) {
					const char *reason = result == RollbackSnapshotStore::Result::Full ? "snapshot limit" :
						result == RollbackSnapshotStore::Result::BudgetExceeded ? "page budget" :
						result == RollbackSnapshotStore::Result::FrameOrder ? "frame order" : "empty state";
					req.Fail(std::string("History capture rejected: ") + reason);
					return;
				}
				decoderHistory_.emplace(frame, std::move(decoders));
			} else if (action == "restore") {
				auto decoders = decoderHistory_.find(frame);
				if (decoders == decoderHistory_.end() || !History().Restore(frame, &scratch)) {
					req.Fail("Frame is not retained in checkpoint history");
					return;
				}
				ReplayAbort();
				CoreTiming::SetBreakDeadlineUs(0);
				std::string error;
				if (SaveState::LoadFromRam(scratch, &error) != CChunkFileReader::ERROR_NONE) {
					History().Clear();
					decoderHistory_.clear();
					historyFailed_ = true;
					req.Fail("History restore failed; discard this process: " + error);
					return;
				}
				if (!__AtracRestoreRollbackDecoders(decoders->second)) {
					History().Clear();
					decoderHistory_.clear();
					historyFailed_ = true;
					req.Fail("Native audio restore failed; discard this isolated process");
					return;
				}
				Core_ResetException();
			}
			const double elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
			WriteHistoryStats(req, scratch.size(), elapsed);
		});
	}

private:
	Tekken6InputExperiment inputExperiment_;
	Tekken6LiveInputInbox liveInbox_;
	RollbackSnapshotStore &History() { return historyOwner_ ? *historyOwner_ : history_; }
	void WriteHistoryStats(DebuggerRequest &req, size_t bytes, double elapsed) {
		auto &store = History();
		JsonWriter &json = req.Respond();
		json.writeFloat("bytes", (double)bytes);
		json.writeFloat("elapsedMs", elapsed);
		json.writeFloat("us", (double)CoreTiming::GetGlobalTimeUs());
		json.writeInt("count", (int)store.Count());
		json.writeInt("maxSnapshots", (int)store.MaxSnapshots());
		json.writeFloat("firstFrame", (double)store.FirstFrame());
		json.writeFloat("lastFrame", (double)store.LastFrame());
		json.writeFloat("pageBytes", (double)store.PageBytes());
		json.writeFloat("pageBudgetBytes", (double)store.PageBudgetBytes());
		json.writeFloat("pageTableBytes", (double)store.PageTableBytes());
		json.writeFloat("unsharedBytes", (double)store.UnsharedBytes());
		json.writeFloat("scratchCapacityBytes", (double)historyScratch_.capacity());
		json.writeInt("nativeDecoderSnapshots", (int)decoderHistory_.size());
	}
	std::vector<u8> state_;
	RollbackSnapshotStore history_{9, 128 * 1024 * 1024};
	std::unique_ptr<RollbackSnapshotStore> historyOwner_;
	std::map<uint32_t, AtracRollbackDecoders> decoderHistory_;
	std::vector<u8> historyScratch_;
	bool historyFailed_ = false;
};

DebuggerSubscriber *WebSocketReplayInit(DebuggerEventHandlerMap &map) {
	auto checkpoint = new OfflineReplayCheckpoint();
	map["replay.checkpoint"] = [checkpoint](DebuggerRequest &req) { checkpoint->Handle(req); };
	map["replay.checkpointHistory"] = [checkpoint](DebuggerRequest &req) { checkpoint->HandleHistory(req); };
	map["replay.tekken6Input"] = [checkpoint](DebuggerRequest &req) { checkpoint->HandleTekkenInput(req); };
	map["replay.tekken6OnlineInput"] = [checkpoint](DebuggerRequest &req) { checkpoint->HandleTekkenOnlineInput(req); };
	map["replay.tekken6Consumer"] = &WebSocketTekken6Consumer;
	map["replay.tekken6Readiness"] = &WebSocketTekken6Readiness;
	map["replay.pdpMachineTest"] = &WebSocketPdpMachineTest;
	map["replay.pdpControlStatus"] = &WebSocketPdpControlStatus;
	map["replay.begin"] = &WebSocketReplayBegin;
	map["replay.abort"] = &WebSocketReplayAbort;
	map["replay.flush"] = &WebSocketReplayFlush;
	map["replay.execute"] = &WebSocketReplayExecute;
	map["replay.status"] = &WebSocketReplayStatus;
	map["replay.time.get"] = &WebSocketReplayTimeGet;
	map["replay.time.set"] = &WebSocketReplayTimeSet;

	return checkpoint;
}

// Begin or resume recording of replay data (replay.begin)
//
// If a replay was previously being played back, this will keep any executed replay data up to
// this point for the next flush.  To discard, break the CPU, abort, and then begin.
//
// No parameters.
//
// Response (same event name) with no extra data.
void WebSocketReplayBegin(DebuggerRequest &req) {
	// Replay state is consumed by the CPU thread as it runs, so mutate it over there rather than
	// from this WebSocket handler thread - see Core_RunOnCPUThread() in Core.h. Same for the rest
	// of the handlers below.
	Core_RunOnCPUThread([&] {
		ReplayBeginSave();
	});
	req.Respond();
}

// Abort any replay execution or recording (replay.abort)
//
// This stops executing any replay and discards any in progress recording.
//
// No parameters.
//
// Response (same event name) with no extra data.
void WebSocketReplayAbort(DebuggerRequest &req) {
	Core_RunOnCPUThread([&] {
		ReplayAbort();
	});
	req.Respond();
}

// Flush current recording data (replay.flush)
//
// Flushes event data and returns it.  Note when combining, you must decode first.
//
// No parameters.
//
// Response (same event name):
//  - version: unsigned integer, version number of data.
//  - base64: base64 encode of binary data.
void WebSocketReplayFlush(DebuggerRequest &req) {
	bool running = false;
	std::vector<uint8_t> data;
	Core_RunOnCPUThread([&] {
		running = PSP_GetBootState() == BootState::Complete;
		if (running)
			ReplayFlushBlob(&data);
	});
	if (!running)
		return req.Fail("Game not running");

	JsonWriter &json = req.Respond();
	json.writeInt("version", ReplayVersion());
	json.writeString("base64", Base64Encode(data.data(), data.size()));
}

// Begin executing a replay (replay.execute)
//
// Parameters:
//  - version: unsigned integer, same version from replay.flush.
//  - base64: base64 encoded replay data.
//
// Response (same event name) with no extra data.
void WebSocketReplayExecute(DebuggerRequest &req) {
	uint32_t version = -1;
	if (!req.ParamU32("version", &version))
		return;
	std::string encoded;
	if (!req.ParamString("base64", &encoded))
		return;

	std::vector<uint8_t> data = Base64Decode(encoded.data(), encoded.size());
	bool running = false;
	bool ok = false;
	Core_RunOnCPUThread([&] {
		running = PSP_GetBootState() == BootState::Complete;
		if (running)
			ok = ReplayExecuteBlob(version, data);
	});
	if (!running)
		return req.Fail("Game not running");
	if (!ok)
		return req.Fail("Invalid replay data or version");

	req.Respond();
}

// Get replay status (replay.status)
//
// No parameters.
//
// Response (same event name):
//  - executing: boolean if a replay is being executed.
//  - saving: boolean if a replay is being recorded.
void WebSocketReplayStatus(DebuggerRequest &req) {
	bool executing = false, saving = false;
	Core_RunOnCPUThread([&] {
		executing = ReplayIsExecuting();
		saving = ReplayIsSaving();
	});

	JsonWriter &json = req.Respond();
	json.writeBool("executing", executing);
	json.writeBool("saving", saving);
}

// Get the base RTC (real time clock) time for replay data (replay.time.get)
//
// The base time is constant during a game session, and represents the "power on" time of the
// emulated PSP.
//
// No parameters.
//
// Response (same event name):
//  - value: unsigned integer, may have more than 32 integer bits.
void WebSocketReplayTimeGet(DebuggerRequest &req) {
	bool running = false;
	uint32_t baseTime = 0;
	Core_RunOnCPUThread([&] {
		running = PSP_GetBootState() == BootState::Complete;
		if (running)
			baseTime = RtcBaseTime();
	});
	if (!running)
		return req.Fail("Game not running");

	JsonWriter &json = req.Respond();
	json.writeUint("value", baseTime);
}

// Overwrite the base RTC time (replay.time.set)
//
// Parameters:
//  - value: unsigned integer.
//
// Response (same event name) with no extra data.
void WebSocketReplayTimeSet(DebuggerRequest &req) {
	uint32_t value;
	if (!req.ParamU32("value", &value, false)) {
		return;
	}

	bool running = false;
	Core_RunOnCPUThread([&] {
		running = PSP_GetBootState() == BootState::Complete;
		if (running)
			RtcSetBaseTime((int32_t)value);
	});
	if (!running)
		return req.Fail("Game not running");

	req.Respond();
}
