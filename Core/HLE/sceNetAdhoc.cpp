// Copyright (c) 2013- PPSSPP Project.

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
// sceNetAdhoc

// This is a direct port of Coldbird's code from http://code.google.com/p/aemu/
// All credit goes to him!


#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <atomic>
#include <array>
#include <limits>
#include <string>
#include <tuple>
#include <random>
#include <vector>
#include <ctime>
#include <thread>

#include "Common/Net/SocketCompat.h"
#include "Common/Data/Format/JSONReader.h"
#include "Common/Data/Format/JSONWriter.h"
#include "Common/Data/Text/I18n.h"
#include "Common/File/FileUtil.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Serialize/SerializeMap.h"
#include "Common/System/OSD.h"
#include "Common/System/System.h"
#include "Common/File/VFS/VFS.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/TimeUtil.h"
#include "Common/Net/HTTPRequest.h"

#include "Core/MIPS/MIPSCodeUtils.h"
#include "Core/Util/PortManager.h"
#include "Core/Config.h"
#include "Core/CoreTiming.h"
#include "Core/Core.h"
#include "Core/Tekken6RollbackGame.h"
#include "Core/Tekken6RollbackSession.h"
#include "Core/HLE/sceDisplay.h"
#include "Core/RollbackUdpP2P.h"
#include "Core/Tekken6Chat.h"
#include "Core/RollbackBuildInfo.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/GGPORollback.h"
#include "Core/CoreParameter.h"
#include "Core/RollbackEffectJournal.h"
#include "Core/RollbackWriteTracker.h"
#include "Core/System.h"
#include "Core/Reporting.h"
#include "Core/MemMapHelpers.h"

#include "Core/HLE/HLEHelperThread.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/HLE/FunctionWrappers.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernel.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/sceKernelModule.h"
#include "Core/HLE/sceKernelInterrupt.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HLE/sceNetAdhocMatching.h"
#include "Core/HLE/sceNet.h"
#include "Core/HLE/proAdhocServer.h"
#include "Core/HLE/KernelWaitHelpers.h"
#include "Core/HLE/NetAdhocCommon.h"

#include "ext/aemu_postoffice/client/postoffice_client.h"
#include "ext/aemu_postoffice/client/postoffice_mem.h"

#ifdef _WIN32
#undef errno
#define errno WSAGetLastError()
#endif

// shared in sceNetAdhoc.h since it need to be used from sceNet.cpp also
// TODO: Make accessor functions instead, and throw all this state in a struct.
bool netAdhocInited;
bool netAdhocctlInited;

#define DISCOVER_DURATION_US	2000000 // 2 seconds is probably the normal time it takes for PSP to connect to a group (ie. similar to NetconfigDialog time)
u64 netAdhocDiscoverStartTime = 0;
s32 netAdhocDiscoverStatus = NET_ADHOC_DISCOVER_STATUS_NONE;
bool netAdhocDiscoverIsStopping = false;
SceNetAdhocDiscoverParam* netAdhocDiscoverParam = nullptr;
u32 netAdhocDiscoverBufAddr = 0;

bool netAdhocGameModeEntered = false;

SceUID threadAdhocID;

std::deque<std::pair<u32, u32>> adhocctlEvents;
std::map<int, AdhocctlHandler> adhocctlHandlers;
int adhocctlNotifyEvent = -1;
int adhocctlStateEvent = -1;
int adhocSocketNotifyEvent = -1;
std::map<int, AdhocctlRequest> adhocctlRequests;
std::map<u64, AdhocSocketRequest> adhocSocketRequests;
std::map<u64, AdhocSendTargets> sendTargetPeers;
bool serverHasRelay = false;
static std::atomic<u64> pdpCheckpointEpoch{1};
static std::atomic<const char *> pdpInvalidationReason{"initial"};
static std::atomic<u64> pdpRetirementContext{0};
static std::atomic<u32> pdpRetirementRoundSocket{0};
static Tekken6Rollback::OnlineInbox tekkenInputInbox;
static Tekken6Rollback::PrivateReceiveFraming<MAX_SOCKET> tekkenPrivateReceipts;
struct TekkenRoundWire {
	u64 transportEpoch = 0, token = 0;
	Tekken6Rollback::RoundInputDatagram::Session session{};
	Tekken6Rollback::OnlineInbox::MAC peer{};
	u32 epoch = 0;
	int socket = 0;
	bool receiveEnabled = false;
	u64 sent = 0, received = 0, discarded = 0;
	TekkenRoundWireIngressDiagnostics ingress;
	bool Live() const { return transportEpoch && transportEpoch == pdpCheckpointEpoch.load(); }
};
static TekkenRoundWire tekkenRoundWire;  // CPU-thread owner, never serialized.
static TekkenRoundWireIngressDiagnostics *RoundWireIngressForSocket(int socket) {
	return tekkenRoundWire.Live() && tekkenRoundWire.socket == socket ? &tekkenRoundWire.ingress : nullptr;
}
static void StopTekkenRollbackControl(uint64_t token = 0);
static void StopOwnedRelaySender(uint64_t token);

uint64_t __NetAdhocStartTekkenInputInbox(std::string_view discID, int socket, const Tekken6Rollback::OnlineInbox::MAC &peer, u16 port, u8 tag,
	const Tekken6Rollback::OnlineInbox::PrivateSession &privateSession, u32 matchEpoch) {
	if (!g_Config.bEnableWlan || !netAdhocInited || socket < 1 || socket > MAX_SOCKET ||
		!adhocSockets[socket - 1] || adhocSockets[socket - 1]->type != SOCK_PDP) {
		return 0;
	}
	std::lock_guard<std::recursive_mutex> controlLock(adhocEvtMtx);
	if (isAdhocctlBusy || !adhocctlEvents.empty() || !adhocctlRequests.empty() || IsAdhocctlInCallback() > 0 ||
		(netAdhocctlInited && !__NetAdhocConnected())) {
		return 0;
	}
	Tekken6Rollback::OnlineInbox::Route route{pdpCheckpointEpoch.load(), socket, peer, port, tag, privateSession, matchEpoch};
	if (!matchEpoch && serverHasRelay && g_Config.bEnableTekken6Rollback) {
		SceNetEtherAddr local; getLocalMac(&local);
		SceNetEtherAddr fixedPeer; memcpy(&fixedPeer, peer.data(), sizeof(fixedPeer)); fixGameMac(&fixedPeer);
		GGPORollback::RelayControlChannel::MAC localMAC, peerMAC;
		memcpy(localMAC.data(), &local, sizeof(local)); memcpy(peerMAC.data(), &fixedPeer, sizeof(fixedPeer));
		route.controlRoom = GGPORollback::NativeRelayControlRoom(localMAC, peerMAC);
		route.controlEpoch = (u32)tag + 1;
	}
	if (tekkenRoundWire.Live() && route.socket == tekkenRoundWire.socket && route.peer == tekkenRoundWire.peer) {
		route.controlRoom = tekkenRoundWire.session; route.controlEpoch = tekkenRoundWire.epoch;
	}
	return tekkenInputInbox.Start(discID, route);
}

bool __NetAdhocTekkenControlScope(uint64_t token, Tekken6Rollback::OnlineInbox::PrivateSession *room, u32 *epoch) {
	Tekken6Rollback::OnlineInbox::Route route;
	if (!room || !epoch || !tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route) || !route.ControlEpoch()) return false;
	*room = route.ControlRoom(); *epoch = route.ControlEpoch(); return true;
}
bool __NetAdhocStopTekkenInputInbox(uint64_t token) {
	const bool stopped = tekkenInputInbox.Stop(token);
	if (stopped) { StopTekkenRollbackControl(token); StopOwnedRelaySender(token); }
	return stopped;
}

bool __NetAdhocPopTekkenInput(uint64_t token, Tekken6Rollback::OnlineInbox::Packet *out) {
	return tekkenInputInbox.Pop(token, pdpCheckpointEpoch.load(), out);
}

Tekken6Rollback::OnlineInbox::State __NetAdhocTekkenInputInboxStatus() {
	return tekkenInputInbox.Status(pdpCheckpointEpoch.load());
}

bool __NetAdhocTekkenInputFailure(uint64_t token, Tekken6Rollback::OnlineInbox::FailureSample *out) {
	return tekkenInputInbox.CopyFailure(token, out);
}

bool __NetAdhocResolveTekkenPrivateReceive(int socket, const Tekken6Rollback::OnlineInbox::MAC &peer, u16 port,
	const uint8_t *inner, size_t size, Tekken6Rollback::OnlineInbox::PrivateSession *session, u32 *matchEpoch) {
	return g_Config.bEnableTekken6Rollback && tekkenPrivateReceipts.Resolve(pdpCheckpointEpoch.load(), socket, peer, port,
		inner, size, session, matchEpoch);
}

// v0.8 Tekken 6 room chat (defined with the in-band controls below).
static std::atomic<bool> tekkenRoomChatGame{false};
static void NoteTekkenRoomChatReceive(int socket, const void *source);
static void PumpTekkenRoomChat();
static void ResetTekkenRoomChat();
static void QueueTekkenRoomChat(const Tekken6Rollback::OnlineInbox::MAC &peer, const u8 *bytes, int length);
static void NoteTekkenRoomChatSend(const SceNetEtherAddr *to, u16 port);
static void ObserveNativeTekkenInput(uint64_t token, int socket, const void *source, const void *port, const void *buffer, int size) {
	NoteTekkenRoomChatReceive(socket, source);
	const bool active = tekkenInputInbox.MightBeActive();
	if (!active && !g_Config.bEnableTekken6Rollback) return;
	Tekken6Rollback::OnlineInbox::MAC peer{};
	memcpy(peer.data(), source, peer.size());
	const u16 peerPort = *static_cast<const u16_le *>(port);
	const auto *bytes = static_cast<const uint8_t *>(buffer);
	const u64 epoch = pdpCheckpointEpoch.load();
	if (g_Config.bEnableTekken6Rollback) tekkenPrivateReceipts.Observe(epoch, socket, peer, peerPort, bytes, size);
	if (active) tekkenInputInbox.Observe(token, epoch, socket, peer, peerPort, bytes, size, (uint64_t)(time_now_d() * 1000000.0));
}

const char *__NetAdhocPdpInvalidationReason() { return pdpInvalidationReason.load(); }
static std::atomic<u64> inputSendCount{0}, inputSendSumUs{0}, inputSendMaxUs{0};
void __NetAdhocResetInputSendTiming() {
	inputSendCount.store(0); inputSendSumUs.store(0); inputSendMaxUs.store(0);
}
void __NetAdhocInputSendTiming(u64 *count, double *avgMs, double *maxMs) {
	const u64 n = inputSendCount.load(), sum = inputSendSumUs.load(), mx = inputSendMaxUs.load();
	if (count) *count = n;
	if (avgMs) *avgMs = n ? (double)sum / (double)n / 1000.0 : 0.0;
	if (maxMs) *maxMs = (double)mx / 1000.0;
}
std::array<u32, 4> __NetAdhocPdpRetirementContext() {
	const u64 context = pdpRetirementContext.load();
	return {(u32)(context & 0xFFFF), (u32)((context >> 16) & 0xFFFF), (u32)(context >> 32), pdpRetirementRoundSocket.load()};
}

void __NetAdhocInvalidatePdpCheckpoints(const char *reason) {
	const char *label = reason ? reason : "unspecified";
	pdpInvalidationReason.store(label);
	WARN_LOG(Log::sceNet, "PDP transport checkpoint invalidated by %s", label);
	u64 epoch = pdpCheckpointEpoch.load();
	while (epoch != 0 && !pdpCheckpointEpoch.compare_exchange_weak(epoch,
		epoch == (std::numeric_limits<u64>::max)() ? 0 : epoch + 1)) {
	}
}

static bool PdpCheckpointError(std::string *error, const char *message) {
	if (error) {
		*error = message;
	}
	return false;
}

static bool PdpGuestAddress(const void *pointer, u32 bytes, u32 *address) {
	if (!pointer || !Memory::IsActive()) {
		return false;
	}
	const uintptr_t host = reinterpret_cast<uintptr_t>(pointer);
	const uintptr_t base = reinterpret_cast<uintptr_t>(Memory::base);
	if (host < base || host - base > (std::numeric_limits<u32>::max)()) {
		return false;
	}
	const u32 candidate = (u32)(host - base);
	if (!Memory::IsValidRange(candidate, std::max(1U, bytes)) || Memory::GetPointerUnchecked(candidate) != pointer) {
		return false;
	}
	*address = candidate;
	return true;
}

bool __NetAdhocFreezePdpRequest(const AdhocSocketRequest &request, u32 bufferBytes, u64 nowUs, AdhocPdpRequestCheckpoint *out, std::string *error) {
	if (!out || request.id < 1 || request.id > MAX_SOCKET ||
		(request.type != PDP_SEND && request.type != PDP_RECV) || nowUs < request.startTime) {
		return PdpCheckpointError(error, "Unsupported PDP request or invalid capture time");
	}
	AdhocPdpRequestCheckpoint state;
	state.type = request.type;
	state.id = request.id;
	state.bufferBytes = bufferBytes;
	state.timeout = request.timeout;
	state.elapsedUs = nowUs - request.startTime;
	if (!PdpGuestAddress(request.buffer, bufferBytes, &state.buffer)) {
		return PdpCheckpointError(error, "PDP buffer is not a valid guest memory range");
	}
	if (request.type == PDP_RECV) {
		if (!PdpGuestAddress(request.length, sizeof(s32_le), &state.length) ||
			!PdpGuestAddress(request.remoteMAC, sizeof(SceNetEtherAddr), &state.remoteMAC) ||
			!PdpGuestAddress(request.remotePort, sizeof(u16_le), &state.remotePort) ||
			*request.length < 0 || (u32)*request.length != bufferBytes) {
			return PdpCheckpointError(error, "PDP receive outputs or buffer capacity are invalid");
		}
	} else if (request.length || request.remoteMAC || request.remotePort) {
		return PdpCheckpointError(error, "PDP send has unsupported output pointers");
	}
	*out = state;
	return true;
}

bool __NetAdhocThawPdpRequest(const AdhocPdpRequestCheckpoint &state, u64 nowUs, AdhocSocketRequest *out, std::string *error) {
	if (!out || !Memory::IsActive() || state.id < 1 || state.id > MAX_SOCKET ||
		(state.type != PDP_SEND && state.type != PDP_RECV) || nowUs < state.elapsedUs ||
		!Memory::IsValidRange(state.buffer, std::max(1U, state.bufferBytes))) {
		return PdpCheckpointError(error, "Invalid PDP request checkpoint or restore time");
	}
	AdhocSocketRequest request{};
	request.type = state.type;
	request.id = state.id;
	request.buffer = Memory::GetPointerWriteUnchecked(state.buffer);
	request.timeout = state.timeout;
	request.startTime = nowUs - state.elapsedUs;
	if (state.type == PDP_RECV) {
		if (!Memory::IsValidRange(state.length, sizeof(s32_le)) ||
			!Memory::IsValidRange(state.remoteMAC, sizeof(SceNetEtherAddr)) ||
			!Memory::IsValidRange(state.remotePort, sizeof(u16_le))) {
			return PdpCheckpointError(error, "PDP output addresses are not valid guest ranges");
		}
		request.length = reinterpret_cast<s32_le *>(Memory::GetPointerWriteUnchecked(state.length));
		request.remoteMAC = reinterpret_cast<SceNetEtherAddr *>(Memory::GetPointerWriteUnchecked(state.remoteMAC));
		request.remotePort = reinterpret_cast<u16_le *>(Memory::GetPointerWriteUnchecked(state.remotePort));
		if (*request.length < 0 || (u32)*request.length != state.bufferBytes) {
			return PdpCheckpointError(error, "PDP capacity does not match restored guest memory");
		}
	} else if (state.length || state.remoteMAC || state.remotePort) {
		return PdpCheckpointError(error, "PDP send checkpoint has output addresses");
	}
	*out = request;
	return true;
}

// A verified Tekken receive route can explicitly pin its reciprocal native
// transmitting socket before recording begins. Only this logical PDP endpoint
// may reconnect; the authoritative receiver remains physically pinned.
struct OwnedRelaySenderPin {
	u64 token = 0;
	Tekken6Rollback::OnlineInbox::Route route;
	uintptr_t senderIdentity = 0, receiverIdentity = 0, receiverHandle = 0;
	int sender = 0, senderHostID = -1, receiverHostID = -1, receiverSocketID = -1;
	SceNetEtherAddr receiverMAC{};
	u16 receiverPort = 0;
	SceNetEtherAddr localMAC{};
	u16 localPort = 0, wirePort = 0;
	int offset = 0, controlSocket = -1;
	SceNetAdhocctlGroupName group{};
	aemu_post_office_sock_addr endpoint{};
};
static std::shared_ptr<const OwnedRelaySenderPin> ownedRelaySender;
static void *ownedSenderHandle = nullptr;
static int ownedSenderHostID = -1;
static u64 ownedSenderRetirements = 0, ownedSenderRecoveries = 0;
// v1.0.5: sends from the owned socket to other lobby players (not the opponent).
static std::atomic<u64> ownedSenderOtherPlayerSends{0};
u64 __NetAdhocOwnedSenderOtherPlayerSends() { return ownedSenderOtherPlayerSends.load(); }
static std::atomic<u64> ignoredOtherPeerChanges{0};
// Round wire opponent, published for the friend-finder thread (0 = none).
static std::atomic<u64> roundWirePeerMac{0}, roundWirePeerEpoch{0};
static u64 PackMac(const uint8_t *mac) {
	u64 packed = 0;
	for (int i = 0; i < 6; ++i) packed |= (u64)mac[i] << (8 * i);
	return packed | (1ULL << 63);
}
u64 __NetAdhocIgnoredOtherPeerChanges() { return ignoredOtherPeerChanges.load(); }
bool __NetAdhocPeerChangeAffectsRollback(const SceNetEtherAddr *mac, bool endpointChanged) {
	if (!mac) return true;
	// Runs on the friend-finder thread: only the locked inbox and the atomics
	// published by the CPU thread are read here. The bound opponent is the live
	// input inbox route, else the round wire that carries the round handover.
	// Neither bound: keep the old behavior.
	bool bound = false, opponent = false;
	const u64 epoch = pdpCheckpointEpoch.load();
	const auto inbox = tekkenInputInbox.Status(epoch);
	Tekken6Rollback::OnlineInbox::Route route;
	if (inbox.active && tekkenInputInbox.RouteForSend(inbox.token, epoch, &route)) {
		bound = true;
		opponent = !memcmp(mac, route.peer.data(), route.peer.size());
	}
	const u64 wireEpoch = roundWirePeerEpoch.load();
	if (wireEpoch && wireEpoch == epoch) {
		bound = true;
		opponent = opponent || PackMac(mac->data) == roundWirePeerMac.load();
	}
	if (!bound) return true;
	// A relay routes every datagram by MAC through the relay server; a peer's
	// lobby IP/port entry is never used for it. 2026-11-12 14:37: the lobby
	// server dropped and re-announced both players (deleteFriendByIP/addFriend
	// for the opponent) mid-round and the match stopped although the relay
	// route was unchanged. An opponent who really leaves stops sending inputs,
	// and the opponent-gone watchdog hands the match back to the game. A real
	// endpoint change of the opponent still retires the binding.
	if (opponent && (endpointChanged || !serverHasRelay)) return true;
	ignoredOtherPeerChanges.fetch_add(1, std::memory_order_relaxed);
	return false;
}
static bool OwnedRelaySenderValid(const std::shared_ptr<const OwnedRelaySenderPin> &pin, int idx);
static uint16_t offset_port_simple(uint16_t port);
static void PrepareOwnedRelaySender();
struct NativeSenderWitness {
	u64 epoch = 0;
	uintptr_t socket = 0;
	int hostFD = -1;
	SceNetEtherAddr peer{};
	u16 destination = 0;
};
static std::array<NativeSenderWitness, MAX_SOCKET> nativeSenderWitness;
static void StopOwnedRelaySender(uint64_t token) {
	if (!token) nativeSenderWitness.fill({});
	if (ownedRelaySender && (!token || token == ownedRelaySender->token)) {
		ownedRelaySender.reset(); ownedSenderHandle = nullptr; ownedSenderHostID = -1;
	}
}
std::array<u64, 5> __NetAdhocOwnedRelaySenderStats() {
	return {ownedRelaySender ? ownedRelaySender->token : 0, ownedRelaySender ? (u64)ownedRelaySender->sender : 0,
		ownedRelaySender ? (u64)ownedRelaySender->route.socket : 0, ownedSenderRetirements, ownedSenderRecoveries};
}

class AdhocPdpCheckpoint {
public:
	struct SocketState {
		uintptr_t identity = 0;
		int hostID = -1;
		uintptr_t relayIdentity = 0;
		int relayHostID = -1;
		SceNetEtherAddr localMAC{};
		u16 port = 0;
		s32 flags = 0;
		s32 alerted = 0;
		s32 nonblocking = 0;
		u32 buffered = 0;
		u32 sendTimeout = 0;
		u32 recvTimeout = 0;
		std::shared_ptr<const OwnedRelaySenderPin> relaySender;
	};
	u64 epoch = 0;
	u64 ticks = 0;
	int controlState = 0;
	int controlMode = ADHOCCTL_MODE_NONE;
	bool controlInited = false;
	bool controlWorker = false;
	int controlSocket = (int)INVALID_SOCKET;
	SceUID controlThread = 0;
	SceNetEtherAddr bssid{};
	std::map<int, AdhocctlHandler> controlHandlers;
	bool relay = false;
	SceNetAdhocctlGroupName group{};
	int offset = 0;
	std::array<SocketState, MAX_SOCKET> sockets{};
	std::map<u64, AdhocPdpRequestCheckpoint> requests;
	std::map<u64, AdhocSendTargets> targets;
};

// Read the pinned relay client's lifetime flags without peeking/draining its TCP
// socket. All PDP operations and this checkpoint API must run on the CPU thread.
static bool PdpRelayTransportID(const AdhocSocket *socket, int *hostID) {
	for (int i = 0; i < NUM_PDP_SESSIONS; ++i) {
		const auto &session = pdp_sessions[i];
		if (socket->postofficeHandle == &session) {
			if (session.sock < 0 || session.dead || session.abort || session.sending || session.recving) {
				return false;
			}
			// A revived relay session keeps its identity even where its native
			// socket handle had to change (Windows).
			*hostID = session.identity;
			return true;
		}
	}
	return false;
}

static const pdp_session *RelaySessionInfo(const AdhocSocket *socket) {
	for (int i = 0; i < NUM_PDP_SESSIONS; ++i)
		if (socket->postofficeHandle == &pdp_sessions[i]) return &pdp_sessions[i];
	return nullptr;
}
static bool RelayEndpoint(int fd, aemu_post_office_sock_addr *out) {
	sockaddr_in address{}; socklen_t size = sizeof(address);
	if (getpeername(fd, reinterpret_cast<sockaddr *>(&address), &size) || address.sin_family != AF_INET) return false;
	*out = {address.sin_addr.s_addr, address.sin_port}; return true;
}
static bool SameRoute(const Tekken6Rollback::OnlineInbox::Route &a, const Tekken6Rollback::OnlineInbox::Route &b) {
	return a.epoch == b.epoch && a.socket == b.socket && a.peer == b.peer && a.port == b.port && a.tag == b.tag &&
		a.privateSession == b.privateSession && a.matchEpoch == b.matchEpoch && a.controlRoom == b.controlRoom && a.controlEpoch == b.controlEpoch;
}
static bool OwnsRelaySender(uint64_t token, int receiver) {
	// The unit fixture constructs stopped HLE state without booting a PSP. A
	// running headless game needs the same verified NativeSession as the UI.
	const bool fixture = PSP_CoreParameter().headLess && Core_IsStepping() && PSP_GetBootState() != BootState::Complete;
	return Tekken6Rollback::OwnsNativePdpSender(token, receiver) || fixture;
}
static bool OwnedRelaySenderValid(const std::shared_ptr<const OwnedRelaySenderPin> &pin, int idx) {
	if (!pin || pin != ownedRelaySender || idx + 1 != pin->sender || !serverHasRelay || !g_Config.bEnableTekken6Rollback ||
		!g_Config.bEnableWlan || !OwnsRelaySender(pin->token, pin->route.socket) ||
		idx < 0 || idx >= MAX_SOCKET || pin->route.socket < 1 || pin->route.socket > MAX_SOCKET ||
		portOffset != pin->offset || AdhocServerLinkId() != pin->controlSocket || memcmp(&parameter.group_name, &pin->group, sizeof(pin->group))) return false;
	Tekken6Rollback::OnlineInbox::Route route;
	if (!tekkenInputInbox.RouteForSend(pin->token, pdpCheckpointEpoch.load(), &route) || !SameRoute(route, pin->route)) return false;
	const auto *sender = adhocSockets[idx], *receiver = adhocSockets[route.socket - 1];
	int receiverFD = -1;
	if (!sender || !receiver || sender->type != SOCK_PDP || receiver->type != SOCK_PDP ||
		(uintptr_t)sender != pin->senderIdentity || sender->data.pdp.id != pin->senderHostID ||
		sender->data.pdp.lport != pin->localPort || memcmp(&sender->data.pdp.laddr, &pin->localMAC, sizeof(pin->localMAC)) ||
		(uintptr_t)receiver != pin->receiverIdentity || (uintptr_t)receiver->postofficeHandle != pin->receiverHandle ||
		receiver->data.pdp.id != pin->receiverSocketID || receiver->data.pdp.lport != pin->receiverPort ||
		memcmp(&receiver->data.pdp.laddr, &pin->receiverMAC, sizeof(pin->receiverMAC)) ||
		!PdpRelayTransportID(receiver, &receiverFD) || receiverFD != pin->receiverHostID || sender->postofficeHandle != ownedSenderHandle) return false;
	if (!sender->postofficeHandle) return ownedSenderHostID == -1;
	const auto *session = RelaySessionInfo(sender);
	if (!session || session->identity != ownedSenderHostID || session->sending || session->recving ||
		memcmp(session->pdp_mac, &pin->localMAC, sizeof(pin->localMAC)) || (u16)session->pdp_port != pin->wirePort) return false;
	// A known retired sender can have no usable fd. No checkpoint reads or
	// drains the host queue; only a successful owned replacement changes it.
	if (session->dead || session->abort) return true;
	aemu_post_office_sock_addr endpoint;
	return RelayEndpoint(session->sock, &endpoint) && endpoint.addr == pin->endpoint.addr && endpoint.port == pin->endpoint.port;
}

static bool PdpKernelWaitMatches(u64 key) {
	u32 error = 0;
	const auto *thread = kernelObjects.Get<PSPThread>((SceUID)(key >> 32), error);
	return thread && error == 0 && thread->isWaitingFor(WAITTYPE_NET, (SceUID)key);
}

template <typename Request>
static bool PdpKernelWaitSetMatches(const std::map<u64, Request> &requests) {
	bool matches = true;
	kernelObjects.Iterate<PSPThread>([&](SceUID id, const PSPThread *thread) {
		if (thread->isWaitingFor(WAITTYPE_NET, thread->nt.waitID)) {
			const u64 key = ((u64)id << 32) | (u32)thread->nt.waitID;
			matches = requests.find(key) != requests.end();
		}
		return matches;
	});
	return matches;
}

bool __NetAdhocPdpRequestsQuiescent() {
	return (PSP_CoreParameter().headLess || Tekken6Rollback::OwnsExperimentalCut()) && (Core_IsStepping() || Core_IsExecutionBoundary()) &&
		AdhocControlLease::HeldOnCurrentThread() && adhocSocketRequests.empty() && sendTargetPeers.empty() &&
		PdpKernelWaitSetMatches(adhocSocketRequests);
}

AdhocControlCheckpointStatus __NetAdhocControlCheckpointStatus() {
	AdhocControlLease lease;
	if (!lease.Held()) return {};
	std::lock_guard<std::recursive_mutex> guard(adhocEvtMtx);
	return {true, netAdhocctlInited, friendFinderRunning.load(), __NetAdhocConnected(), netAdhocMatchingInited,
		adhocctlRequests.size(), adhocctlEvents.size(), adhocctlCurrentMode, IsAdhocctlInCallback(),
		isAdhocctlBusy, isAdhocctlNeedLogin, g_adhocServerConnected, AdhocServerLinkId() != (int)INVALID_SOCKET, serverHasRelay};
}

static bool PdpControlQuiescent(std::string *error = nullptr) {
	if (!netAdhocctlInited) return !friendFinderRunning.load() || PdpCheckpointError(error, "controller stopped with discovery worker running");
	if (!AdhocControlLease::HeldOnCurrentThread()) return PdpCheckpointError(error, "controller lease is not held");
	if (!AdhocControlLease::RetainedServerHeartbeatHealthy()) return PdpCheckpointError(error, "retained server heartbeat failed");
	std::lock_guard<std::recursive_mutex> guard(adhocEvtMtx);
	if (!friendFinderRunning.load()) return PdpCheckpointError(error, "discovery worker stopped");
	if (!g_adhocServerConnected || AdhocServerLinkId() == (int)INVALID_SOCKET) return PdpCheckpointError(error, "control server disconnected");
	if (adhocctlState != ADHOCCTL_STATE_CONNECTED || adhocctlCurrentMode != ADHOCCTL_MODE_NORMAL) return PdpCheckpointError(error, "controller left connected normal mode");
	if (isAdhocctlBusy || isAdhocctlNeedLogin) return PdpCheckpointError(error, "controller busy or login pending");
	if (!adhocctlRequests.empty() || !adhocctlEvents.empty() || IsAdhocctlInCallback() != 0) return PdpCheckpointError(error, "controller requests, events or callback pending");
	return true;
}

bool __NetAdhocCapturePdpCheckpoint(AdhocPdpCheckpointPtr *out, std::string *error) {
	if (!out || !Memory::IsActive() || !currentMIPS || !netAdhocInited) {
		return PdpCheckpointError(error, "PDP or guest state is not initialized");
	}
	if (!PdpControlQuiescent()) {
		return PdpCheckpointError(error, "Ad Hoc controller is not quiescent in a connected normal group");
	}
	if (netAdhocMatchingInited) {
		return PdpCheckpointError(error, "Ad Hoc matching lifetimes are unsupported");
	}
	if (adhocSocketRequests.size() > 256 || sendTargetPeers.size() > 256) {
		return PdpCheckpointError(error, "PDP request or send-target bound exceeded");
	}
	auto state = std::make_shared<AdhocPdpCheckpoint>();
	state->epoch = pdpCheckpointEpoch.load();
	if (state->epoch == 0) {
		return PdpCheckpointError(error, "PDP checkpoint generation exhausted");
	}
	state->ticks = CoreTiming::GetTicks(currentMIPS);
	state->controlState = adhocctlState;
	state->controlMode = adhocctlCurrentMode;
	state->controlInited = netAdhocctlInited;
	state->controlWorker = friendFinderRunning.load();
	state->controlSocket = AdhocServerLinkId();
	state->controlThread = threadAdhocID;
	state->bssid = parameter.bssid.mac_addr;
	state->controlHandlers = adhocctlHandlers;
	state->relay = serverHasRelay;
	state->group = parameter.group_name;
	state->offset = portOffset;
	for (int i = 0; i < MAX_SOCKET; ++i) {
		const auto *socket = adhocSockets[i];
		if (!socket) {
			continue;
		}
		if (socket->type != SOCK_PDP) {
			return PdpCheckpointError(error, "PTP sockets require a separate rollback transport lifetime policy");
		}
		int relayHostID = -1;
		const auto senderPin = OwnedRelaySenderValid(ownedRelaySender, i) ? ownedRelaySender : nullptr;
		if (!senderPin && (serverHasRelay ? !PdpRelayTransportID(socket, &relayHostID) : socket->postofficeHandle != nullptr)) {
			return PdpCheckpointError(error, "PDP relay session is absent, dead, busy or inconsistent with transport mode");
		}
		state->sockets[i] = {reinterpret_cast<uintptr_t>(socket), socket->data.pdp.id,
			reinterpret_cast<uintptr_t>(socket->postofficeHandle), relayHostID, socket->data.pdp.laddr,
			socket->data.pdp.lport, socket->flags, socket->alerted_flags, socket->nonblocking,
			socket->data.pdp.rcv_sb_cc, socket->send_timeout, socket->recv_timeout, senderPin};
	}
	const u64 nowUs = (u64)(time_now_d() * 1000000.0);
	for (const auto &entry : adhocSocketRequests) {
		const auto &request = entry.second;
		if (!PdpKernelWaitMatches(entry.first)) {
			return PdpCheckpointError(error, "Pending PDP request does not match its kernel wait");
		}
		u32 bytes = 0;
		const auto targets = sendTargetPeers.find(entry.first);
		if (request.type == PDP_SEND) {
			if (targets == sendTargetPeers.end() || targets->second.length < 0 || targets->second.peers.size() > MAX_SOCKET) {
				return PdpCheckpointError(error, "Pending PDP send targets are missing or unsupported");
			}
			bytes = targets->second.length;
		} else if (request.type == PDP_RECV) {
			u32 address;
			if (!PdpGuestAddress(request.length, sizeof(s32_le), &address) || *request.length < 0) {
				return PdpCheckpointError(error, "Invalid PDP receive capacity pointer");
			}
			bytes = *request.length;
		} else {
			return PdpCheckpointError(error, "Only PDP send/receive waits can be checkpointed");
		}
		AdhocPdpRequestCheckpoint frozen;
		if (!__NetAdhocFreezePdpRequest(request, bytes, nowUs, &frozen, error)) {
			return false;
		}
		if (!adhocSockets[request.id - 1] || (u32)entry.first != (u32)adhocSockets[request.id - 1]->data.pdp.id) {
			return PdpCheckpointError(error, "Pending PDP request socket identity differs from its wait key");
		}
		state->requests.emplace(entry.first, frozen);
	}
	for (const auto &targets : sendTargetPeers) {
		const auto request = state->requests.find(targets.first);
		if (request == state->requests.end() || request->second.type != PDP_SEND) {
			return PdpCheckpointError(error, "Orphan or unsupported network send targets");
		}
	}
	if (!PdpKernelWaitSetMatches(state->requests)) {
		return PdpCheckpointError(error, "A kernel network wait has no checkpointable PDP request");
	}
	state->targets = sendTargetPeers;
	*out = std::move(state);
	return true;
}

static bool PdpTransportMatches(const AdhocPdpCheckpointPtr &state, std::string *error) {
	const auto changed = [&](const char *reason) {
		return PdpCheckpointError(error, (std::string("PDP transport or session has changed: ") + reason).c_str());
	};
	if (!state || !state->epoch || state->epoch != pdpCheckpointEpoch.load()) return changed("checkpoint generation");
	if (!Memory::IsActive() || !currentMIPS || !netAdhocInited) return changed("guest or PDP shutdown");
	std::string controlError;
	if (!PdpControlQuiescent(&controlError)) return changed(controlError.c_str());
	if (netAdhocMatchingInited) return changed("matching initialized");
	if (state->controlWorker != friendFinderRunning.load()) return changed("discovery worker lifetime");
	if (state->controlSocket != AdhocServerLinkId()) return changed("control socket");
	if (state->controlThread != threadAdhocID) return changed("controller thread");
	if (memcmp(&state->bssid, &parameter.bssid.mac_addr, sizeof(state->bssid))) return changed("BSSID");
	if (state->controlHandlers.size() != adhocctlHandlers.size()) return changed("controller handler count");
	if (state->relay != serverHasRelay) return changed("relay mode");
	if (state->controlState != adhocctlState || state->controlMode != adhocctlCurrentMode || state->controlInited != netAdhocctlInited)
		return changed("controller state");
	if (state->offset != portOffset) return changed("port offset");
	if (memcmp(&state->group, &parameter.group_name, sizeof(state->group))) return changed("group");
	for (const auto &handler : state->controlHandlers) {
		const auto current = adhocctlHandlers.find(handler.first);
		if (current == adhocctlHandlers.end() || current->second.entryPoint != handler.second.entryPoint ||
			current->second.argument != handler.second.argument) return PdpCheckpointError(error, "PDP controller handlers changed");
	}
	for (int i = 0; i < MAX_SOCKET; ++i) {
		const auto &saved = state->sockets[i];
		const auto *socket = adhocSockets[i];
		if (saved.identity != reinterpret_cast<uintptr_t>(socket) || (socket &&
			(socket->type != SOCK_PDP || saved.hostID != socket->data.pdp.id || saved.port != socket->data.pdp.lport ||
			memcmp(&saved.localMAC, &socket->data.pdp.laddr, sizeof(saved.localMAC)) != 0))) {
			return PdpCheckpointError(error, "PDP socket topology changed; live transport cannot be rewound");
		}
		if (socket) {
			if (saved.relaySender) {
				if (!OwnedRelaySenderValid(saved.relaySender, i)) return PdpCheckpointError(error, "Owned native sender lifetime changed");
				continue;
			}
			int relayHostID = -1;
			if (saved.relayIdentity != reinterpret_cast<uintptr_t>(socket->postofficeHandle) ||
				(serverHasRelay && (!PdpRelayTransportID(socket, &relayHostID) || relayHostID != saved.relayHostID))) {
				return PdpCheckpointError(error, "PDP relay connection changed or is no longer live and idle");
			}
		}
	}
	return true;
}

bool __NetAdhocRestorePdpCheckpoint(const AdhocPdpCheckpointPtr &state, std::string *error) {
	if (!PdpTransportMatches(state, error)) {
		return false;
	}
	if (state->ticks != CoreTiming::GetTicks(currentMIPS)) {
		return PdpCheckpointError(error, "Restored PDP emulated time has changed");
	}
	if (!PdpKernelWaitSetMatches(state->requests)) {
		return PdpCheckpointError(error, "An uncheckpointed kernel network wait is still active");
	}
	std::map<u64, AdhocSocketRequest> requests;
	auto targets = state->targets;
	const u64 nowUs = (u64)(time_now_d() * 1000000.0);
	for (const auto &entry : state->requests) {
		if (!PdpKernelWaitMatches(entry.first)) {
			return PdpCheckpointError(error, "Restored PDP kernel wait does not match checkpoint");
		}
		AdhocSocketRequest request;
		if (!__NetAdhocThawPdpRequest(entry.second, nowUs, &request, error)) {
			return false;
		}
		requests.emplace(entry.first, request);
	}
	// All validation and allocations precede mutation. No host I/O occurs here.
	for (int i = 0; i < MAX_SOCKET; ++i) {
		auto *socket = adhocSockets[i];
		if (!socket) {
			continue;
		}
		const auto &saved = state->sockets[i];
		socket->flags = saved.flags;
		socket->alerted_flags = saved.alerted;
		socket->nonblocking = saved.nonblocking;
		socket->data.pdp.rcv_sb_cc = saved.buffered;
		socket->send_timeout = saved.sendTimeout;
		socket->recv_timeout = saved.recvTimeout;
	}
	adhocSocketRequests.swap(requests);
	sendTargetPeers.swap(targets);
	return true;
}

// TEST 50 receives private-room packets into a 4 KiB guest buffer.
static constexpr size_t PDP_EFFECT_BYTES = 4096;
static constexpr size_t PDP_PEER_LIST_BYTES = 4096;
static constexpr size_t PDP_EFFECT_TARGETS = 16;
// A blocking PDP wait can be polled once per emulated callback before its
// packet arrives. Keep those WOULD_BLOCK results in the ordered journal while
// leaving bounded space for a long wait before the first snapshot cut.
// Each entry owns at most one packet/query payload. Empty polls own none;
// 16384 entries retain at most 64 MiB of payload bytes plus entry metadata.
static constexpr size_t PDP_EFFECT_JOURNAL_CAPACITY = 16384;

class PdpEffectPayload {
public:
	bool Capture(const void *source, size_t bytes) noexcept {
		if (bytes > PDP_EFFECT_BYTES || (bytes && !source)) return false;
		if (!bytes) { bytes_.reset(); return true; }
		try {
			const auto *first = static_cast<const u8 *>(source);
			bytes_ = std::make_shared<const std::vector<u8>>(first, first + bytes);
			return true;
		} catch (const std::bad_alloc &) {
			return false;
		}
	}
	size_t size() const { return bytes_ ? bytes_->size() : 0; }
	const u8 *data() const { return bytes_ ? bytes_->data() : nullptr; }
	u8 operator[](size_t offset) const { return (*bytes_)[offset]; }
	bool operator==(const PdpEffectPayload &other) const {
		return bytes_ == other.bytes_ || (size() == other.size() && (!size() || *bytes_ == *other.bytes_));
	}
private:
	std::shared_ptr<const std::vector<u8>> bytes_;
};

struct PdpEffectTargets {
	int length = 0;
	bool broadcast = false;
	size_t count = 0;
	std::array<AdhocSendTarget, PDP_EFFECT_TARGETS> peers{};
	bool operator==(const PdpEffectTargets &other) const {
		if (length != other.length || broadcast != other.broadcast || count != other.count) {
			return false;
		}
		for (size_t i = 0; i < count; ++i) {
			const auto &a = peers[i];
			const auto &b = other.peers[i];
			if (a.ip != b.ip || a.port != b.port || a.portOffset != b.portOffset || memcmp(&a.mac, &b.mac, sizeof(a.mac)) != 0) {
				return false;
			}
		}
		return true;
	}
	void Capture(const AdhocSendTargets &targets) {
		length = targets.length;
		broadcast = targets.isBroadcast;
		count = targets.peers.size();
		std::copy(targets.peers.begin(), targets.peers.end(), peers.begin());
	}
};

struct PdpEffectRequest {
	bool peerInfo = false;
	bool peerList = false;
	u32 queryThread = 0;
	u32 queryPC = 0;
	u32 queryCaller = 0;
	int queryClockHz = 0;
	AdhocPdpRequestCheckpoint memory;
	u32 destination = 0;
	int syscallFlag = 0;
	int logStackDepth = 0;
	s32 nonblocking = 0;
	u64 ticks = 0;
	s64 initialResult = 0;
	s32 flags = 0;
	s32 alerted = 0;
	SceNetEtherAddr sender{};
	u16 port = 0;
	PdpEffectTargets targets;
	PdpEffectPayload payload;
	bool operator==(const PdpEffectRequest &other) const {
		auto fields = [](const PdpEffectRequest &value) {
			const auto &m = value.memory;
			return std::make_tuple(value.peerInfo, value.peerList, value.queryThread, value.queryPC, value.queryCaller, value.queryClockHz, m.type, m.id, m.buffer, m.length, m.remoteMAC, m.remotePort, m.bufferBytes,
				m.timeout, value.destination, value.syscallFlag, value.nonblocking,
				value.initialResult, value.flags, value.alerted, !value.peerInfo && m.type == PDP_RECV ? 0 : value.port);
		};
		if (fields(*this) != fields(other) || !(targets == other.targets))
			return false;
		if (logStackDepth != other.logStackDepth) {
			// Immediate sends/receives can leave the host log stack untouched. Permit
			// only top-level bookkeeping differences; validate the recorded result below.
			if (peerInfo || peerList || (memory.type != PDP_SEND && memory.type != PDP_RECV) || syscallFlag <= 0 ||
				logStackDepth < 0 || logStackDepth > 1 || other.logStackDepth < 0 || other.logStackDepth > 1 ||
				!queryThread || !queryPC || !queryCaller)
				return false;
		}
		if (ticks != other.ticks) {
			const AdhocGuestCallReplayPoint actual{queryThread, queryPC, queryCaller, queryClockHz, ticks};
			const AdhocGuestCallReplayPoint recorded{other.queryThread, other.queryPC, other.queryCaller, other.queryClockHz, other.ticks};
			const bool timedCall = peerList || (!peerInfo && syscallFlag > 0 && (memory.type == PDP_SEND || memory.type == PDP_RECV));
			if (!timedCall || !actual.Matches(recorded))
				return false;
		}
		// Receive payload/MAC/port are output buffers, not request arguments.
		// Replayed Tekken PDP_SEND datagrams are never transmitted; accept payload-only
		// differences (e.g. batch first-sequence offset 56/58) when size and fields match.
		const bool tekkenSend = !peerInfo && !peerList && memory.type == PDP_SEND && payload.size() == other.payload.size();
		return (!peerInfo && memory.type == PDP_RECV) ||
			(memcmp(&sender, &other.sender, sizeof(sender)) == 0 && (payload == other.payload || tekkenSend));
	}
};

struct PdpEffectResult {
	int retry = 0;
	int cycles = 0;
	int logLeaves = 0;
	bool immediate = true;
	s64 value = 0;
	s32 alerted = 0;
	s32 nonblocking = 0;
	s32 length = 0;
	u32 receiveBytes = 0;
	bool writeLength = false;
	bool writeSender = false;
	bool writePort = false;
	SceNetEtherAddr sender{};
	u16 port = 0;
	PdpEffectTargets targets;
	PdpEffectPayload payload;
	PdpEffectPayload peerListPayload;
};

static_assert(sizeof(PdpEffectRequest) + sizeof(PdpEffectResult) < 2048);

class AdhocPdpEffectWindow {
public:
	using Journal = RollbackEffectJournal<PdpEffectRequest, PdpEffectResult, PDP_EFFECT_JOURNAL_CAPACITY>;
	enum class Phase { Recording, Sealed, Restoring, Replaying, Finished, Failed };
	Journal journal;
	Journal::Position start = journal.Mark();
	AdhocPdpCheckpointPtr baseline;
	AdhocPdpCheckpointPtr head;
	AdhocPdpEffectMarkPtr restorePoint;
	std::unique_ptr<AdhocControlLease> controlLease;
	Phase phase = Phase::Recording;
	bool replayed = false;
	std::string failureReason;
	std::string effectMismatch;
	bool restarting = false;
};

class AdhocPdpEffectMark {
public:
	std::weak_ptr<AdhocPdpEffectWindow> owner;
	AdhocPdpEffectWindow::Journal::Position position{};
	AdhocPdpCheckpointPtr checkpoint;
};

static AdhocPdpEffectWindowPtr pdpEffects;

static bool PdpEffectsFailure(const char *message, std::string *error = nullptr) {
	if (pdpEffects && pdpEffects->phase != AdhocPdpEffectWindow::Phase::Failed) {
		pdpEffects->failureReason = message;
		if (!pdpEffects->effectMismatch.empty())
			pdpEffects->failureReason += ": " + pdpEffects->effectMismatch;
		pdpEffects->phase = AdhocPdpEffectWindow::Phase::Failed;
		ERROR_LOG(Log::sceNet, "PDP effect replay stopped: %s", message);
		Core_Break(BreakReason::HLEDebugBreak);
	}
	return PdpCheckpointError(error, message);
}

static void PdpEffectsQueryMismatch(AdhocPdpEffectWindow &window, const PdpEffectRequest &input,
	AdhocPdpEffectWindow::Journal::Status status, s64 result) {
	const auto *expected = window.journal.NextReplayRequest();
	auto withoutTicks = input;
	if (expected) withoutTicks.ticks = expected->ticks;
	window.effectMismatch = StringFromFormat("status=%d effect=%llu ticks=%llu expectedTicks=%llu onlyTicksDiffer=%d thread=%08x/%08x pc=%08x/%08x caller=%08x/%08x clockHz=%d/%d",
		(int)status, (unsigned long long)window.journal.Mark().index,
		(unsigned long long)input.ticks, (unsigned long long)(expected ? expected->ticks : 0),
		expected && input.ticks != expected->ticks && withoutTicks == *expected,
		input.queryThread, expected ? expected->queryThread : 0, input.queryPC, expected ? expected->queryPC : 0,
		input.queryCaller, expected ? expected->queryCaller : 0, input.queryClockHz, expected ? expected->queryClockHz : 0);
	ERROR_LOG(Log::sceNet, "PDP query mismatch: status=%d result=%lld position=%llu ticks=%llu/%llu list=%d/%d info=%d/%d type=%d/%d destination=%08x/%08x length=%08x/%08x bytes=%u/%u depth=%d/%d",
		(int)status, (long long)result, (unsigned long long)window.journal.Mark().index,
		(unsigned long long)input.ticks, (unsigned long long)(expected ? expected->ticks : 0),
		input.peerList, expected && expected->peerList, input.peerInfo, expected && expected->peerInfo,
		input.memory.type, expected ? expected->memory.type : -1, input.destination, expected ? expected->destination : 0,
		input.memory.length, expected ? expected->memory.length : 0, input.memory.bufferBytes, expected ? expected->memory.bufferBytes : 0,
		input.logStackDepth, expected ? expected->logStackDepth : -1);
}

static bool PdpEffectsBlockUnrecorded(const char *operation) {
	if (!pdpEffects) {
		return false;
	}
	PdpEffectsFailure(operation);
	return true;
}

static Tekken6Rollback::NativeInputWireTrace nativeInputWireTrace;
Tekken6Rollback::NativeInputWireTrace __NetAdhocTekkenNativeWireTrace() { return nativeInputWireTrace; }

bool __NetAdhocStartPdpEffects(AdhocPdpEffectWindowPtr *out, std::string *error) {
	if (!out || pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || (!PSP_CoreParameter().headLess && !Tekken6Rollback::OwnsExperimentalCut()) ||
		contexts || netAdhocGameModeEntered || !adhocctlRequests.empty() || !adhocctlEvents.empty()) {
		return PdpCheckpointError(error, "Requires an isolated stopped headless PDP callback experiment");
	}
	PrepareOwnedRelaySender();
	auto window = std::make_shared<AdhocPdpEffectWindow>();
	if (!__NetAdhocCapturePdpCheckpoint(&window->baseline, error)) {
		return false;
	}
	pdpEffects = window;
	nativeInputWireTrace = {};
	*out = std::move(window);
	return true;
}

bool __NetAdhocSealPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || window->phase != AdhocPdpEffectWindow::Phase::Recording ||
		window->baseline->epoch != pdpCheckpointEpoch.load()) {
		return PdpCheckpointError(error, "PDP effect window cannot be sealed");
	}
	if (!__NetAdhocCapturePdpCheckpoint(&window->head, error)) {
		return false;
	}
	window->phase = AdhocPdpEffectWindow::Phase::Sealed;
	return true;
}

bool __NetAdhocReplayPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) ||
		(window->phase != AdhocPdpEffectWindow::Phase::Sealed && window->phase != AdhocPdpEffectWindow::Phase::Restoring)) {
		return PdpCheckpointError(error, "PDP replay requires its restored guest baseline and unchanged transport");
	}
	window->replayed = true;
	const auto &checkpoint = window->restorePoint ? window->restorePoint->checkpoint : window->baseline;
	if (!__NetAdhocRestorePdpCheckpoint(checkpoint, error)) {
		const std::string detail = error ? *error : std::string{};
		return PdpEffectsFailure(("PDP replay baseline validation failed; discard the isolated process: " + detail).c_str(), error);
	}
	const auto position = window->restorePoint ? window->restorePoint->position : window->start;
	const bool started = window->restarting ? window->journal.RestartReplay(position) : window->journal.BeginReplay(position);
	if (!started) {
		return PdpEffectsFailure("PDP journal baseline is no longer retained", error);
	}
	window->restarting = false;
	window->phase = AdhocPdpEffectWindow::Phase::Replaying;
	return true;
}

bool __NetAdhocFinishPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || window->phase != AdhocPdpEffectWindow::Phase::Replaying ||
		window->baseline->epoch != pdpCheckpointEpoch.load() || !currentMIPS ||
		CoreTiming::GetTicks(currentMIPS) != window->head->ticks || !window->journal.FinishReplay()) {
		return PdpCheckpointError(error, "PDP replay has not completed at the recorded live head");
	}
	window->phase = AdhocPdpEffectWindow::Phase::Finished;
	return true;
}

bool __NetAdhocStopPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary())) {
		return PdpCheckpointError(error, "PDP effect window is not the stopped active owner");
	}
	if (window->replayed && (window->phase != AdhocPdpEffectWindow::Phase::Finished ||
		!__NetAdhocRestorePdpCheckpoint(window->head, error))) {
		return PdpCheckpointError(error, "PDP replay did not finish safely; discard the isolated emulator process");
	}
	window->journal.AbortReplay();
	window->controlLease.reset();
	pdpEffects.reset();
	return true;
}

bool __NetAdhocAbandonPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary())) {
		return PdpCheckpointError(error, "PDP effect window to abandon is not the stopped active owner");
	}
	// A replay never performs host I/O, so host sockets are still at the live
	// head. The guest continues from the current (replayed) machine and its
	// later PDP calls run live; the opponent is muted by the caller.
	window->journal.AbortReplay();
	window->phase = AdhocPdpEffectWindow::Phase::Finished;
	window->controlLease.reset();
	pdpEffects.reset();
	return true;
}

static constexpr double MUTED_PEER_SECONDS = 120.0;
static std::mutex mutedPeerLock;
static SceNetEtherAddr mutedPeer{};
static bool mutedPeerActive = false;
static double mutedPeerUntil = 0.0;
static std::atomic<uint64_t> mutedPeerRecvDrops{0}, mutedPeerSendDrops{0};

void __NetAdhocMuteRollbackPeer(const uint8_t *mac) {
	std::lock_guard<std::mutex> guard(mutedPeerLock);
	mutedPeerActive = mac != nullptr;
	if (mac) {
		memcpy(&mutedPeer, mac, sizeof(mutedPeer));
		mutedPeerUntil = time_now_d() + MUTED_PEER_SECONDS;
		mutedPeerRecvDrops.store(0); mutedPeerSendDrops.store(0);
		NOTICE_LOG(Log::sceNet, "Rollback match ended: muting opponent %s", mac2str(&mutedPeer).c_str());
	}
}

bool __NetAdhocRollbackPeerMuted(const uint8_t *mac) {
	if (!mac) return false;
	std::lock_guard<std::mutex> guard(mutedPeerLock);
	if (!mutedPeerActive) return false;
	if (time_now_d() >= mutedPeerUntil) { mutedPeerActive = false; return false; }
	return memcmp(&mutedPeer, mac, sizeof(mutedPeer)) == 0;
}

std::array<uint64_t, 3> __NetAdhocMutedPeerStats() {
	std::lock_guard<std::mutex> guard(mutedPeerLock);
	return {mutedPeerActive ? 1ULL : 0ULL, mutedPeerRecvDrops.load(), mutedPeerSendDrops.load()};
}

static bool DropMutedReceive(const SceNetEtherAddr *mac) {
	if (!__NetAdhocRollbackPeerMuted(reinterpret_cast<const uint8_t *>(mac))) return false;
	mutedPeerRecvDrops.fetch_add(1);
	return true;
}

bool __NetAdhocPdpEffectsFailed(const AdhocPdpEffectWindowPtr &window) {
	return window && window->phase == AdhocPdpEffectWindow::Phase::Failed;
}

std::string __NetAdhocPdpEffectsFailureReason(const AdhocPdpEffectWindowPtr &window) {
	return window ? window->failureReason : std::string{};
}

bool __NetAdhocBeginPdpRestore(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	auto controlLease = std::make_unique<AdhocControlLease>();
	if (!controlLease->Held()) return PdpCheckpointError(error, "Ad Hoc control worker is busy; restore was not started");
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || (!PSP_CoreParameter().headLess && !Tekken6Rollback::OwnsExperimentalCut()) ||
		window->phase != AdhocPdpEffectWindow::Phase::Sealed || !__NetCanRetainPdpTransport() ||
		!PdpTransportMatches(window->baseline, error)) {
		return PdpCheckpointError(error, "PDP full restore preflight rejected; guest state was not changed");
	}
	if (Tekken6Rollback::OwnsExperimentalCut() && !controlLease->RetainServerHeartbeat())
		return PdpCheckpointError(error, "Owned replay could not retain its control heartbeat");
	window->controlLease = std::move(controlLease);
	window->restorePoint.reset();
	window->replayed = true;
	window->phase = AdhocPdpEffectWindow::Phase::Restoring;
	return true;
}

bool __NetAdhocMarkPdpEffects(const AdhocPdpEffectWindowPtr &window, AdhocPdpEffectMarkPtr *out, std::string *error) {
	if (!out || !window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) ||
		(window->phase != AdhocPdpEffectWindow::Phase::Recording && window->phase != AdhocPdpEffectWindow::Phase::Replaying)) {
		return PdpCheckpointError(error, "PDP save point requires the stopped active recording/replay owner");
	}
	auto mark = std::make_shared<AdhocPdpEffectMark>();
	if (!__NetAdhocCapturePdpCheckpoint(&mark->checkpoint, error) || mark->checkpoint->epoch != window->baseline->epoch) {
		return false;
	}
	mark->owner = window;
	mark->position = window->journal.Mark();
	*out = std::move(mark);
	return true;
}

u64 __NetAdhocPdpEffectPosition(const AdhocPdpEffectWindowPtr &window) {
	return window && window == pdpEffects ? window->journal.Mark().index : 0;
}

bool __NetAdhocPdpMarkPosition(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &mark, u64 *position) {
	if (!position || !mark || !window || window != pdpEffects || mark->owner.lock() != window ||
		!window->journal.IsRetained(mark->position)) return false;
	*position = mark->position.index;
	return true;
}

bool __NetAdhocRetirePdpEffects(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &oldest, std::string *error) {
	u64 unused;
	if (!window || window != pdpEffects)
		return PdpCheckpointError(error, "PDP history retirement lost its active owner");
	if (!Core_IsStepping() && !Core_IsExecutionBoundary())
		return PdpCheckpointError(error, "PDP history retirement requires an execution boundary");
	if (window->phase != AdhocPdpEffectWindow::Phase::Recording)
		return PdpCheckpointError(error, "PDP history retirement requires recording phase");
	if (oldest && !__NetAdhocPdpMarkPosition(window, oldest, &unused))
		return PdpCheckpointError(error, "PDP history retirement save point is no longer retained");
	if (!window->journal.DiscardBefore(oldest ? oldest->position : window->journal.Mark()))
		return PdpCheckpointError(error, "PDP journal rejected retirement of the selected save point");
	return true;
}

bool __NetAdhocBeginPdpRestoreAt(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &mark, std::string *error) {
	u64 unused;
	if (!__NetAdhocPdpMarkPosition(window, mark, &unused) || !currentMIPS ||
		mark->checkpoint->ticks > CoreTiming::GetTicks(currentMIPS) || !PdpTransportMatches(mark->checkpoint, error)) {
		return PdpCheckpointError(error, "PDP save point is foreign, retired, in the future, or its transport changed");
	}
	if (!__NetAdhocBeginPdpRestore(window, error)) return false;
	window->restorePoint = mark;
	return true;
}

bool __NetAdhocBeginPdpReplayRestart(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &mark, std::string *error) {
	u64 position;
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || (!PSP_CoreParameter().headLess && !Tekken6Rollback::OwnsExperimentalCut()) ||
		window->phase != AdhocPdpEffectWindow::Phase::Replaying || !window->head || !currentMIPS ||
		!window->journal.IsReplaying() || window->journal.HasDiverged() || window->journal.NextReplayRequest() ||
		!__NetAdhocPdpMarkPosition(window, mark, &position) || mark->checkpoint->ticks > CoreTiming::GetTicks(currentMIPS) ||
		!__NetCanRetainPdpTransport() || !PdpTransportMatches(mark->checkpoint, error)) {
		return PdpCheckpointError(error, "PDP replay restart requires its complete effect head, retained capture and unchanged stopped transport");
	}
	// Keep the original confirmed recovery head and block guest network I/O
	// throughout the restore. Only the pinned server heartbeat may be sent.
	window->restorePoint = mark;
	window->restarting = true;
	window->phase = AdhocPdpEffectWindow::Phase::Restoring;
	return true;
}

bool __NetAdhocResumePdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!__NetAdhocFinishPdpEffects(window, error)) return false;
	if (!__NetAdhocRestorePdpCheckpoint(window->head, error)) {
		return PdpEffectsFailure("PDP rolling replay did not restore its kernel wait head; discard this process", error);
	}
	window->restorePoint.reset();
	window->head.reset();
	window->replayed = false;
	window->phase = AdhocPdpEffectWindow::Phase::Recording;
	window->controlLease.reset();
	return true;
}

bool __NetAdhocResumePdpEffectsAtQuiescentCut(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || (!PSP_CoreParameter().headLess && !Tekken6Rollback::OwnsExperimentalCut()) ||
		window->phase != AdhocPdpEffectWindow::Phase::Replaying || !window->head || !currentMIPS ||
		!window->journal.IsReplaying() || window->journal.HasDiverged() || window->journal.NextReplayRequest() ||
		!window->head->requests.empty() || !window->head->targets.empty() || !adhocSocketRequests.empty() || !sendTargetPeers.empty() ||
		!PdpKernelWaitSetMatches(window->head->requests) || !__NetCanRetainPdpTransport() || !PdpTransportMatches(window->head, error)) {
		return PdpCheckpointError(error, "Logical PDP cut requires complete effects, unchanged transport and no network waits at either head");
	}
	const u64 ticks = CoreTiming::GetTicks(currentMIPS);
	const u64 difference = ticks > window->head->ticks ? ticks - window->head->ticks : window->head->ticks - ticks;
	if (difference > (u64)usToCycles(12000)) {
		return PdpCheckpointError(error, "Logical PDP cut exceeds its 12 ms execution-cost bound");
	}
	// The caller has verified its simulation boundary. No pending request needs a
	// wall-clock age rebased, and no timer or guest clock is adjusted here. Keep the
	// original recovery head until the replacement checkpoint has been validated.
	auto logicalHead = std::make_shared<AdhocPdpCheckpoint>(*window->head);
	logicalHead->ticks = ticks;
	if (!__NetAdhocRestorePdpCheckpoint(logicalHead, error)) return false;
	if (!window->journal.FinishReplay()) {
		return PdpEffectsFailure("Logical PDP cut lost its complete effect cursor; discard this process", error);
	}
	window->restorePoint.reset();
	window->head.reset();
	window->replayed = false;
	window->phase = AdhocPdpEffectWindow::Phase::Recording;
	window->controlLease.reset();
	return true;
}

bool __NetAdhocBeginPdpHeadRecovery(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects || (!Core_IsStepping() && !Core_IsExecutionBoundary()) || (!PSP_CoreParameter().headLess && !Tekken6Rollback::OwnsExperimentalCut()) ||
		!window->replayed || !window->head || !__NetCanRetainPdpTransport() ||
		!PdpTransportMatches(window->head, error)) {
		return PdpCheckpointError(error, "PDP head recovery requires its unchanged stopped transport and sealed head");
	}
	// Failed replay never performs host I/O. Keep the journal blocked until the
	// caller has restored the complete machine, native decoders and kernel waits.
	window->phase = AdhocPdpEffectWindow::Phase::Restoring;
	return true;
}

bool __NetAdhocFinishPdpHeadRecovery(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects) {
		return PdpCheckpointError(error, "PDP recovery owner is no longer active");
	}
	if ((!Core_IsStepping() && !Core_IsExecutionBoundary()) ||
		window->phase != AdhocPdpEffectWindow::Phase::Restoring || !window->head ||
		!__NetAdhocRestorePdpCheckpoint(window->head, error)) {
		return PdpEffectsFailure("PDP head recovery failed; discard the isolated process", error);
	}
	window->journal.AbortReplay();
	window->phase = AdhocPdpEffectWindow::Phase::Finished;
	return __NetAdhocStopPdpEffects(window, error);
}

bool __NetAdhocFailPdpRestore(const AdhocPdpEffectWindowPtr &window, std::string *error) {
	if (!window || window != pdpEffects) {
		return PdpCheckpointError(error, "PDP restore owner is no longer active");
	}
	return PdpEffectsFailure("Full PDP restore failed; discard the isolated emulator process", error);
}

static int DoBlockingPdpRecvLive(AdhocSocketRequest &request, s64 &result);
static int DoBlockingPdpSendLive(AdhocSocketRequest &request, s64 &result, AdhocSendTargets &targets);
static int NetAdhocPdpSendLive(int id, const char *mac, u32 port, void *data, int len, int timeout, int flag);
static int NetAdhocPdpRecvLive(int id, void *addr, void *port, void *buf, void *dataLength, u32 timeout, int flag);

struct PdpEffectSyscall {
	int flag;
	u32 destination = 0;
};

static int PdpEffectCall(AdhocSocketRequest &request, s64 &result, AdhocSendTargets *targets, const PdpEffectSyscall *syscall = nullptr) {
	auto &window = *pdpEffects;
	const char *lifetimeFailure = nullptr;
	if (window.phase != AdhocPdpEffectWindow::Phase::Recording && window.phase != AdhocPdpEffectWindow::Phase::Replaying)
		lifetimeFailure = "PDP effect window is no longer recording or replaying";
	else if (window.baseline->epoch != pdpCheckpointEpoch.load())
		lifetimeFailure = "PDP transport epoch changed during the retained window";
	else if (window.baseline->controlInited != netAdhocctlInited)
		lifetimeFailure = "PDP controller lifetime changed during the retained window";
	else if (netAdhocMatchingInited || contexts)
		lifetimeFailure = "PDP matching became active during the retained window";
	else if (!currentMIPS || request.id < 1 || request.id > MAX_SOCKET ||
		request.type != (targets ? PDP_SEND : PDP_RECV) ||
		!adhocSockets[request.id - 1] || adhocSockets[request.id - 1]->type != SOCK_PDP)
		lifetimeFailure = "PDP effect CPU, request or socket is no longer valid";
	if (lifetimeFailure) {
		PdpEffectsFailure(lifetimeFailure);
		return -1;
	}
	PdpEffectRequest input;
	if (syscall) {
		if (!syscall->flag || !HLEGetImmediateCallState(&input.logStackDepth)) {
			PdpEffectsFailure("PDP syscall requires nonblocking operation without deferred HLE actions");
			return -1;
		}
#ifdef PDP_DIRTY_MAGIC
		PdpEffectsFailure("PDP nonblocking simulator cannot be replayed as an immediate syscall");
		return -1;
#endif
		input.syscallFlag = syscall->flag;
		input.destination = syscall->destination;
		input.queryThread = __KernelGetCurThread();
		input.queryPC = currentMIPS->pc;
		input.queryCaller = currentMIPS->r[MIPS_REG_RA];
		input.queryClockHz = CoreTiming::GetClockFrequencyHz();
	}
	u32 capacityAddress;
	u32 bytes = 0;
	if (targets) {
		if (targets->length < 0 || targets->length > PDP_EFFECT_BYTES || targets->peers.size() > PDP_EFFECT_TARGETS) {
			PdpEffectsFailure("PDP effect send exceeds bounded packet/target capacity");
			return -1;
		}
		bytes = targets->length;
		input.targets.Capture(*targets);
	} else if (!PdpGuestAddress(request.length, sizeof(s32_le), &capacityAddress) ||
		*request.length < 0 || *request.length > PDP_EFFECT_BYTES) {
		PdpEffectsFailure(StringFromFormat("PDP effect receive capacity is invalid or too large: capacity=%d bound=%zu pc=%08x",
			PdpGuestAddress(request.length, sizeof(s32_le), &capacityAddress) ? (int)*request.length : -1,
			PDP_EFFECT_BYTES, currentMIPS->pc).c_str());
		return -1;
	} else {
		bytes = *request.length;
	}
	std::string error;
	if (!__NetAdhocFreezePdpRequest(request, bytes, (u64)(time_now_d() * 1000000.0), &input.memory, &error)) {
		PdpEffectsFailure("PDP effect contains an invalid guest memory range");
		return -1;
	}
	input.memory.elapsedUs = 0;
	input.ticks = CoreTiming::GetTicks(currentMIPS);
	input.initialResult = result;
	auto *socket = adhocSockets[request.id - 1];
	input.flags = socket->flags;
	input.alerted = socket->alerted_flags;
	input.nonblocking = socket->nonblocking;
	// A receive's prior bytes belong only to this live call. They are not
	// replay arguments and must not occupy every retained empty-poll entry.
	std::array<u8, PDP_EFFECT_BYTES> receiveBefore;
	if (targets) {
		if (!input.payload.Capture(request.buffer, bytes)) {
			PdpEffectsFailure("PDP send payload allocation failed");
			return -1;
		}
	} else if (!window.journal.IsReplaying()) {
		memcpy(receiveBefore.data(), request.buffer, bytes);
	}
	if (!targets) {
		input.sender = *request.remoteMAC;
		input.port = *request.remotePort;
	}
	PdpEffectResult output;
	const auto inboxToken = tekkenInputInbox.CaptureToken();
	const auto *recorded = window.journal.NextReplayRequest();
	const int recordedLogStackDepth = recorded ? recorded->logStackDepth : input.logStackDepth;
	if (syscall && recorded && input.ticks != recorded->ticks && input == *recorded) {
		WARN_LOG(Log::sceNet, "PDP %s replay execution drift: ticks=%llu/%llu thread=%08x pc=%08x",
			targets ? "send" : "receive", (unsigned long long)input.ticks, (unsigned long long)recorded->ticks, input.queryThread, input.queryPC);
	}
	const auto status = window.journal.Call(input, &output, [&]() noexcept {
		PdpEffectResult live;
		if (syscall) {
			const int before = currentMIPS->downcount;
			result = targets ? NetAdhocPdpSendLive(request.id, reinterpret_cast<const char *>(Memory::GetPointerUnchecked(syscall->destination)),
				targets->peers.front().port, request.buffer, targets->length, (int)request.timeout, syscall->flag) :
				NetAdhocPdpRecvLive(request.id, request.remoteMAC, request.remotePort, request.buffer, request.length, request.timeout, syscall->flag);
			int depth = 0;
			const s64 cycles = (s64)before - currentMIPS->downcount;
			live.immediate = HLEGetImmediateCallState(&depth) && cycles >= 0 && cycles <= INT_MAX &&
				depth <= input.logStackDepth && depth >= input.logStackDepth - 1;
			if (live.immediate) {
				live.cycles = (int)cycles;
				live.logLeaves = input.logStackDepth - depth;
			}
		} else {
			live.retry = targets ? DoBlockingPdpSendLive(request, result, *targets) : DoBlockingPdpRecvLive(request, result);
		}
		live.value = result;
		live.alerted = socket->alerted_flags;
		live.nonblocking = socket->nonblocking;
		if (targets) {
			live.targets.Capture(*targets);
		} else {
			live.length = *request.length;
			live.sender = *request.remoteMAC;
			live.port = *request.remotePort;
			const bool received = live.retry == 0 && live.value == 0;
			const bool tooSmall = live.retry == 0 && (int)live.value == (int)SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE;
			if (received) {
				if (live.length < 0 || (u32)live.length > bytes)
					live.immediate = false;
				else
					live.receiveBytes = live.length;
			} else if (tooSmall && !serverHasRelay) {
				// Direct PDP peeks copy the available prefix; relay size checks do not.
				live.receiveBytes = bytes;
			} else if (memcmp(request.buffer, receiveBefore.data(), bytes) != 0) {
				// An unusual failure partially wrote data. Do not guess its write extent.
				live.immediate = false;
			}
			if (live.receiveBytes && !live.payload.Capture(request.buffer, live.receiveBytes))
				live.immediate = false;
			live.writeLength = received || tooSmall || live.length != (s32)bytes;
			live.writeSender = received || (tooSmall && !serverHasRelay) || memcmp(&live.sender, &input.sender, sizeof(live.sender)) != 0;
			live.writePort = received || (tooSmall && !serverHasRelay) || live.port != input.port;
		}
		return live;
	});
	if (inboxToken) {
		const unsigned kind = status == AdhocPdpEffectWindow::Journal::Status::Live ? 0U :
			status == AdhocPdpEffectWindow::Journal::Status::Replayed ? 1U : 2U;
		nativeInputWireTrace.ObserveCall(targets != nullptr, kind, input.ticks, request.id,
			input.queryPC, input.queryThread, (u32)output.value, (u32)output.retry);
	}
	if (window.baseline->epoch != pdpCheckpointEpoch.load()) {
		PdpEffectsFailure("PDP connection changed during the recorded operation");
		return -1;
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Replayed &&
		input.logStackDepth != recordedLogStackDepth) {
		const bool emptyReceive = input.memory.type == PDP_RECV &&
			output.value == (int)SCE_NET_ADHOC_ERROR_WOULD_BLOCK && output.cycles == 0 &&
			output.receiveBytes == 0 && !output.writeLength && !output.writeSender && !output.writePort;
		if (!output.immediate || output.retry != 0 || (output.value != 0 && !emptyReceive) || output.logLeaves != 0) {
			PdpEffectsFailure("PDP replay log context differs for an operation with unsafe effects");
			return -1;
		}
		WARN_LOG(Log::sceNet, "PDP immediate operation replay log context: depth=%d/%d thread=%08x pc=%08x",
			input.logStackDepth, recordedLogStackDepth, input.queryThread, input.queryPC);
	}
	if (status != AdhocPdpEffectWindow::Journal::Status::Live && status != AdhocPdpEffectWindow::Journal::Status::Replayed) {
		ERROR_LOG(Log::sceNet, "PDP journal stopped: status=%d replay=%d position=%llu",
			(int)status, window.journal.IsReplaying(), (unsigned long long)window.journal.Mark().index);
		if (const auto *expected = window.journal.NextReplayRequest()) {
			// Bounded diagnostics only: never dump packet contents or peer identities.
			size_t payloadOffset = 0;
			while (payloadOffset < std::min(input.payload.size(), expected->payload.size()) && input.payload[payloadOffset] == expected->payload[payloadOffset]) ++payloadOffset;
			auto describe = [&](const PdpEffectRequest &request) {
				Tekken6Rollback::WirePacket packet;
				if (request.memory.type != PDP_SEND || request.targets.length < 0 ||
					!Tekken6Rollback::WirePacket::Decode(request.payload.data(), request.targets.length, &packet))
					return std::string("wire=unparsed");
				for (u32 i = 0; i < packet.count; ++i) {
					const auto &message = packet.messages[i];
					if (payloadOffset >= message.bodyOffset - 10U && payloadOffset < message.bodyOffset + message.bodyBytes + 2U) {
						return StringFromFormat("wireCount=%u message=%u type=%u sequence=%u bodyBytes=%u relativeOffset=%d",
							packet.count, i, message.type, message.sequence, message.bodyBytes, (int)payloadOffset - message.bodyOffset);
					}
				}
				return StringFromFormat("wireCount=%u field=packet-header-or-trailer", packet.count);
			};
			std::string fields;
			auto field = [&](const char *name, auto actual, auto recorded) {
				if (actual != recorded)
					fields += StringFromFormat(" %s=%lld/%lld", name, (long long)actual, (long long)recorded);
			};
			field("type", input.memory.type, expected->memory.type);
			field("socket", input.memory.id, expected->memory.id);
			field("buffer", input.memory.buffer, expected->memory.buffer);
			field("length", input.memory.length, expected->memory.length);
			field("remoteMACAddress", input.memory.remoteMAC, expected->memory.remoteMAC);
			field("remotePortAddress", input.memory.remotePort, expected->memory.remotePort);
			field("capacity", input.memory.bufferBytes, expected->memory.bufferBytes);
			field("timeout", input.memory.timeout, expected->memory.timeout);
			field("destination", input.destination, expected->destination);
			field("syscallFlag", input.syscallFlag, expected->syscallFlag);
			field("logDepth", input.logStackDepth, expected->logStackDepth);
			field("nonblocking", input.nonblocking, expected->nonblocking);
			field("initialResult", input.initialResult, expected->initialResult);
			field("flags", input.flags, expected->flags);
			field("alerted", input.alerted, expected->alerted);
			window.effectMismatch = StringFromFormat("status=%d effect=%llu ticks=%llu expectedTicks=%llu payloadOffset=%zu targetsEqual=%d actual={%s} recorded={%s}",
				(int)status, (unsigned long long)window.journal.Mark().index, (unsigned long long)input.ticks,
				(unsigned long long)expected->ticks, payloadOffset, input.targets == expected->targets,
				describe(input).c_str(), describe(*expected).c_str());
			window.effectMismatch += fields;
			ERROR_LOG(Log::sceNet, "PDP replay mismatch: ticks=%llu/%llu type=%d/%d buffer=%08x/%08x payloadOffset=%zu targetsEqual=%d",
				(unsigned long long)input.ticks, (unsigned long long)expected->ticks, (int)input.memory.type, (int)expected->memory.type,
				input.memory.buffer, expected->memory.buffer, payloadOffset, input.targets == expected->targets);
		}
		const char *reason = status == AdhocPdpEffectWindow::Journal::Status::Full ?
			"PDP effect history capacity exhausted while recording" :
			status == AdhocPdpEffectWindow::Journal::Status::Exhausted ?
			"PDP replay reached an unrecorded effect" :
			status == AdhocPdpEffectWindow::Journal::Status::Diverged ?
			"PDP replay request diverged from retained history" : "PDP effect output is invalid";
		PdpEffectsFailure(reason);
		return -1;
	}
	if (!output.immediate) {
		PdpEffectsFailure("PDP syscall changed unsupported HLE scheduling state");
		return -1;
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Live && inboxToken && output.retry == 0 && output.value == 0 &&
		!g_Config.sTekken6RollbackCoreProbe.empty()) {
		Tekken6Rollback::WirePacket wire;
		const auto *packet = targets ? input.payload.data() : output.payload.data();
		const u32 size = targets ? bytes : output.length;
		if (Tekken6Rollback::WirePacket::Decode(packet, size, &wire)) {
			for (u32 i = 0; i < wire.count; ++i) {
				const auto &message = wire.messages[i];
				if (message.type != 5) continue;
				Tekken6Rollback::Batch batch;
				if (Tekken6Rollback::Batch::Decode(packet + message.bodyOffset, message.bodyBytes, &batch))
					WARN_LOG(Log::sceNet, "Native input trace %s: effect=%llu sequence=%u count=%u message=%u ticks=%llu",
						targets ? "send" : "recv", (unsigned long long)window.journal.Mark().index,
						batch.sequence, batch.count, message.sequence, (unsigned long long)input.ticks);
			}
		}
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Live && inboxToken && output.retry == 0 && output.value == 0) {
		const auto *packet = targets ? input.payload.data() : output.payload.data();
		nativeInputWireTrace.Observe(targets != nullptr, input.ticks, request.id, packet, targets ? bytes : output.length);
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Live && !targets && output.retry == 0 && output.value == 0) {
		ObserveNativeTekkenInput(inboxToken, request.id, request.remoteMAC, request.remotePort, request.buffer, output.length);
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Replayed) {
		// Allocate send destinations before mutating logical state or guest outputs.
		AdhocSendTargets replayTargets{output.targets.length, {}, output.targets.broadcast};
		if (targets) {
			replayTargets.peers.assign(output.targets.peers.begin(), output.targets.peers.begin() + output.targets.count);
			targets->peers.swap(replayTargets.peers);
			targets->length = replayTargets.length;
			targets->isBroadcast = replayTargets.isBroadcast;
		} else {
			// Reproduce only writes performed by the receive. In particular an empty
			// poll leaves outputs alone and a short packet leaves the tail alone.
			if (output.receiveBytes != output.payload.size()) {
				PdpEffectsFailure("PDP replay payload does not match its recorded write extent");
				return -1;
			}
			if (output.receiveBytes) memcpy(request.buffer, output.payload.data(), output.receiveBytes);
			if (output.writeLength) *request.length = output.length;
			if (output.writeSender) *request.remoteMAC = output.sender;
			if (output.writePort) *request.remotePort = output.port;
		}
		socket->alerted_flags = output.alerted;
		socket->nonblocking = output.nonblocking;
		result = output.value;
		if (syscall) {
			hleEatCycles(output.cycles);
			if (output.logLeaves) {
				result = hleNoLog(result);
			}
		}
	}
	return output.retry;
}

int DoBlockingPdpRecv(AdhocSocketRequest &request, s64 &result) {
	if (pdpEffects) {
		return PdpEffectCall(request, result, nullptr);
	}
	const auto inboxToken = tekkenInputInbox.CaptureToken();
	PumpTekkenRoomChat();
	const int retry = DoBlockingPdpRecvLive(request, result);
	if (!retry && result == 0) {
		ObserveNativeTekkenInput(inboxToken, request.id, request.remoteMAC, request.remotePort, request.buffer, *request.length);
	}
	return retry;
}

int DoBlockingPdpSend(AdhocSocketRequest &request, s64 &result, AdhocSendTargets &targets) {
	return pdpEffects ? PdpEffectCall(request, result, &targets) : DoBlockingPdpSendLive(request, result, targets);
}

int sceNetAdhocPdpSend(int id, const char *mac, u32 port, void *data, int len, int timeout, int flag) {
	if (!pdpEffects) {
		return NetAdhocPdpSendLive(id, mac, port, data, len, timeout, flag);
	}
	u32 destination;
	if (!flag || !PdpGuestAddress(mac, sizeof(SceNetEtherAddr), &destination) || port == 0 || port > 65535 ||
		isZeroMAC(reinterpret_cast<const SceNetEtherAddr *>(mac)) || isBroadcastMAC(reinterpret_cast<const SceNetEtherAddr *>(mac))) {
		PdpEffectsFailure("PDP syscall replay requires a mapped nonblocking unicast destination");
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}
	AdhocSocketRequest request{PDP_SEND, id, data, nullptr, (u32)timeout, 0, nullptr, nullptr};
	AdhocSendTargets targets{len, {}, false};
	targets.peers.push_back({0, (u16)port, 0, *reinterpret_cast<const SceNetEtherAddr *>(mac)});
	PdpEffectSyscall syscall{flag, destination};
	s64 result = 0;
	return PdpEffectCall(request, result, &targets, &syscall) == 0 ? (int)result : SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
}

int sceNetAdhocPdpRecv(int id, void *addr, void *port, void *buf, void *dataLength, u32 timeout, int flag) {
	if (!pdpEffects) {
		const auto inboxToken = tekkenInputInbox.CaptureToken();
		const int result = NetAdhocPdpRecvLive(id, addr, port, buf, dataLength, timeout, flag);
		if (result == 0) {
			ObserveNativeTekkenInput(inboxToken, id, addr, port, buf, *static_cast<const s32_le *>(dataLength));
		}
		return result;
	}
	AdhocSocketRequest request{PDP_RECV, id, buf, static_cast<s32_le *>(dataLength), timeout, 0,
		static_cast<SceNetEtherAddr *>(addr), static_cast<u16_le *>(port)};
	PdpEffectSyscall syscall{flag};
	s64 result = 0;
	return PdpEffectCall(request, result, nullptr, &syscall) == 0 ? (int)result : SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
}

std::chrono::time_point<std::chrono::steady_clock> relayLastFailure;
bool trackingRelayFailure = false;
bool relayDisabled = false;
static void StartRelayPump();
static void StopRelayPump();
static void StopRelayEnet();
bool relayFirstConnect = true;
bool g_serverListLoaded = false;

int gameModeNotifyEvent = -1;

#define AEMU_POSTOFFICE_PORT 27313
#define AEMU_POSTOFFICE_ID_BASE 2048
#define RELAY_FAILURE_DISABLE_THRESHOLD_SEC 15

static const char *AdhocDataModeToString(AdhocDataMode mode) {
	switch (mode) {
	case AdhocDataMode::P2P:
		return "AdhocDataMode::P2P";
	case AdhocDataMode::AemuPostoffice:
		return "AdhocDataMode::AemuPostoffice";
	default:
		break;
	}
	return "unknown";
}

// We download the list and cache it on disk.
// The URL can also be a local file path, in which case the download doesn't happen. This is only
// for power users / debugging.
std::mutex g_proAdhocServerListMutex;
std::vector<AdhocServerListEntry> g_proAdhocServerList;

// TODO: Should convert this to use rapidjson
static bool ParseServerListEntriesJSON(std::string_view json) {
	using namespace json;

	// Use our JSONReader to parse json into a list of AdhocServerListEntry.
	json::JsonReader reader(json.data(), json.length());

	if (!reader.ok() || !reader.root()) {
		ERROR_LOG(Log::IO, "Error parsing adhoc server list JSON");
		return false;
	}

	const JsonGet root = reader.root();

	const JsonNode *servers = root.getArray("servers");

	std::vector<AdhocServerListEntry> newList;

	for (const JsonNode *iter : servers->value) {
		JsonGet server = iter->value;
		AdhocServerListEntry entry;
		entry.hidden = server.getBoolOr("hidden", false);
		entry.name = server.getStringOr("name", "");
		entry.discord = server.getStringOr("discord", "");
		entry.host = server.getStringOr("host", "");
		entry.web = server.getStringOr("web", "");
		entry.ip = server.getStringOr("ip", "");
		entry.location = server.getStringOr("location", "");
		if (entry.location == "Unknown") {
			entry.location.clear();
		}
		entry.description = server.getStringOr("description", "");
		entry.mode = equals(server.getStringOr("data_mode", ""), "AemuPostoffice") ? AdhocDataMode::AemuPostoffice : AdhocDataMode::P2P;
		entry.dataJsonUrl = server.getStringOr("status_data_json", "");
		if (entry.dataJsonUrl.empty()) {
			// This second field has a different name because it's more tolerant of int vs string in the json.
			// Allowing these to get into old clients causes a crash. This will be removed after a while.
			entry.dataJsonUrl = server.getStringOr("status_data_json_2", "");
		}
		entry.statusXmlUrl = server.getStringOr("status_xml", "");
		entry.statusWebUrl = server.getStringOr("status_web", "");

		if (entry.host.empty()) {
			// Skipping invalid entry.
			continue;
		}
		newList.push_back(entry);
	}

	{
		std::lock_guard<std::mutex> guard(g_proAdhocServerListMutex);
		g_proAdhocServerList = newList;
	}
	System_PostUIMessage(UIMessage::ADHOC_SERVER_LIST_CHANGED);
	return true;
}

static void LoadFallbackServerList() {
	// Fall back to the asset file. Don't bother doing it on a thread.
	size_t jsonSize;
	std::unique_ptr<uint8_t[]> jsonStr(g_VFS.ReadFile("adhoc-servers.json", &jsonSize));
	if (!jsonStr) {
		ERROR_LOG(Log::sceNet, "Failed to load adhoc server list from assets! Something is badly wrong.");
		_dbg_assert_(false);
		// Something went wrong. This shouldn't happen.
		return;
	}
	ParseServerListEntriesJSON(std::string_view((char*)jsonStr.get(), jsonSize));
	g_serverListLoaded = true;
}

void AdhocLoadServerList(AdhocLoadListMode loadMode) {
	if (loadMode == AdhocLoadListMode::CacheOnlySync) {
		std::lock_guard<std::mutex> guard(g_proAdhocServerListMutex);
		if (!g_proAdhocServerList.empty()) {
			return;
		}
	}

	// NOTE: If you want to load from a local file, set g_Config.sAdhocServerListUrl directly to the local path.
	// There's currently no file:// support, as far as I remember.

	if (startsWith(g_Config.sAdhocServerListUrl, "http")) {
		if (loadMode == AdhocLoadListMode::CacheOnlySync) {
			std::string json;
			if (g_DownloadManager.ReadFileFromCache(g_Config.sAdhocServerListUrl, &json)) {
				if (ParseServerListEntriesJSON(std::string_view(json.data(), json.size()))) {
					g_serverListLoaded = true;
					return;
				}
			}
			INFO_LOG(Log::sceNet, "Failed to load cached adhoc server list %s from cache, falling back.", g_Config.sAdhocServerListUrl.c_str());
			LoadFallbackServerList();
			return;
		}

		// Download the list.
		auto dl = g_DownloadManager.StartDownload(g_Config.sAdhocServerListUrl, Path(), http::RequestFlags::Cached24H, nullptr, "adhoc-servers", [url = g_Config.sAdhocServerListUrl](http::Request &request) {
			if (request.Failed()) {
				ERROR_LOG(Log::sceNet, "Failed to download adhoc server list from %s, falling back.", url.c_str());
				LoadFallbackServerList();
				return;
			}

			INFO_LOG(Log::sceNet, "Successfully downloaded adhoc server list from %s", url.c_str());

			std::string json;
			request.buffer().TakeAll(&json);
			if (!ParseServerListEntriesJSON(std::string_view(json.data(), json.size()))) {
				LoadFallbackServerList();
				return;
			}
		});
		g_serverListLoaded = true;
	} else if (!g_Config.sAdhocServerListUrl.empty()) {
		// Try to read local file.
		std::string json;
		Path path(g_Config.sAdhocServerListUrl);
		if (!File::ReadTextFileToString(path, &json)) {
			ERROR_LOG(Log::sceNet, "Failed to load list from %s, falling back.", path.ToVisualString().c_str());
			LoadFallbackServerList();
			return;
		}
		if (!ParseServerListEntriesJSON(std::string_view(json.data(), json.size()))) {
			LoadFallbackServerList();
		}
	} else {
		LoadFallbackServerList();
	}
}

std::vector<AdhocServerListEntry> AdhocGetServerList(AdhocLoadListMode loadMode) {
	if (!g_serverListLoaded) {
		// We're probably in-game - so we don't want to do a download and risk blocking.
		// Instead we read out of cache, it should be good enough.
		AdhocLoadServerList(loadMode);
	}

	std::lock_guard<std::mutex> guard(g_proAdhocServerListMutex);
	return g_proAdhocServerList;
}

bool AdhocGetServerByHost(std::string_view host, AdhocServerListEntry *dest) {
	std::vector<AdhocServerListEntry> entries = AdhocGetServerList(AdhocLoadListMode::CacheOnlySync);
	for (auto &entry : entries) {
		if (equals(host, entry.host)) {
			*dest = entry;
			return true;
		}
	}
	return false;
}

static AdhocDataMode AdhocGetServerDataMode(std::string_view server) {
	std::vector<AdhocServerListEntry> list = AdhocGetServerList(AdhocLoadListMode::CacheOnlySync);
	for (const auto &item : list) {
		if (equals(server, item.host)) {
			INFO_LOG(Log::sceNet, "server %.*s is in known list, using data mode %s", STR_VIEW(server), AdhocDataModeToString(item.mode));
			return item.mode;
		}
	}

	for (const auto &item : g_Config.vCustomAdhocServerList) {
		if (equals(server, item)) {
			INFO_LOG(Log::sceNet, "server %.*s is in custom list without relay, using data mode %s", STR_VIEW(server), AdhocDataModeToString(AdhocDataMode::P2P));
			return AdhocDataMode::P2P;
		}
	}

	for (const auto &item : g_Config.vCustomAdhocServerListWithRelay) {
		if (equals(server, item)) {
			INFO_LOG(Log::sceNet, "server %.*s is in custom list with relay, using data mode %s", STR_VIEW(server), AdhocDataModeToString(AdhocDataMode::AemuPostoffice));
			return AdhocDataMode::AemuPostoffice;
		}
	}

	INFO_LOG(Log::sceNet, "server %.*s is not in known list, using data mode %s", STR_VIEW(server), AdhocDataModeToString(AdhocDataMode::P2P));
	return AdhocDataMode::P2P;
}

int AcceptPtpSocket(int ptpId, int newsocket, sockaddr_in& peeraddr, SceNetEtherAddr* addr, u16_le* port);
int PollAdhocSocket(SceNetAdhocPollSd* sds, int count, int timeout, int nonblock);
int FlushPtpSocket(int socketId);
int RecreatePtpSocket(int ptpId);
int NetAdhocGameMode_DeleteMaster();
int NetAdhocctl_ExitGameMode();
int NetAdhocPtp_Connect(int id, int timeout, int flag, bool allowForcedConnect = true);

// Forward declarations for the savestate mechanism (the matching is sadly not inside its own section)
void deleteMatchingEvents(const int matchingId = -1);
void discardMatchingEvents();
void DoNetAdhocMatchingInited(PointerWrap &p);
void DoNetAdhocMatchingThreads(PointerWrap &p);
void ZeroNetAdhocMatchingThreads();
void SaveNetAdhocMatchingInited();
void RestoreNetAdhocMatchingInited();

bool __NetAdhocConnected() {
	return netAdhocInited && netAdhocctlInited && (adhocctlState == ADHOCCTL_STATE_CONNECTED || adhocctlState == ADHOCCTL_STATE_GAMEMODE);
}

void __NetAdhocShutdown() {
	ResetTekkenRoomChat();
	tekkenRoomChatGame = false;
	tekkenRoundWire = {};
	roundWirePeerEpoch.store(0); roundWirePeerMac.store(0);
	tekkenInputInbox.Reset();
	StopTekkenRollbackControl();
	StopOwnedRelaySender(0);
	StopRelayPump();
	StopRelayEnet();
	if (pdpEffects) pdpEffects->controlLease.reset();
	pdpEffects.reset();
	// Kill AdhocServer Thread
	adhocServerRunning = false;
	if (adhocServerThread.joinable()) {
		adhocServerThread.join();
	}
	StopBuiltInAdhocRelay();

	NetAdhocctl_Term();

	if (netAdhocInited) {
		NetAdhoc_Term();
	}
	if (dummyThreadHackAddr) {
		kernelMemory.Free(dummyThreadHackAddr);
		dummyThreadHackAddr = 0;
	}
	if (matchingThreadHackAddr) {
		kernelMemory.Free(matchingThreadHackAddr);
		matchingThreadHackAddr = 0;
	}
}

bool IsGameModeActive() {
	return netAdhocGameModeEntered && masterGameModeArea.data;
}

static void __GameModeNotify(u64 userdata, int cyclesLate) {
	SceUID threadID = userdata >> 32;
	u32 error;

	if (IsGameModeActive()) {
		// Need to make sure all replicas have been created before we start syncing data
		if (replicaGameModeAreas.size() == (gameModeMacs.size() - 1)) {
			// Socket's buffer size should fit the largest size from master/replicas, so we waited until Master & all Replicas to be created first before creating the socket, since there are games (ie. Fading Shadows) that use different buffer size for Master and Replica.
			if (gameModeSocket < 0 && !isZeroMAC(&masterGameModeArea.mac)) {
				u8* buf = (u8*)realloc(gameModeBuffer, gameModeBuffSize);
				if (buf)
					gameModeBuffer = buf;

				if ((gameModeSocket = sceNetAdhocPdpCreate((const char*)&masterGameModeArea.mac, ADHOC_GAMEMODE_PORT, gameModeBuffSize, 0)) < 0) {
					ERROR_LOG(Log::sceNet, "GameMode: Failed to create socket (Error %08x)", gameModeSocket);
					__KernelResumeThreadFromWait(threadID, gameModeSocket);
					return;
				}
				else
					INFO_LOG(Log::sceNet, "GameMode: Synchronizer (%d, %d) has started", gameModeSocket, gameModeBuffSize);
			}
			if (gameModeSocket < 0) {
				// ReSchedule
				CoreTiming::ScheduleEvent(usToCycles(GAMEMODE_UPDATE_INTERVAL) - cyclesLate, gameModeNotifyEvent, userdata);
				return;
			}
			auto sock = adhocSockets[gameModeSocket - 1];
			if (!sock) {
				WARN_LOG(Log::sceNet, "GameMode: Socket (%d) got deleted", gameModeSocket);
				u32 waitVal = __KernelGetWaitValue(threadID, error);
				if (error == 0) {
					__KernelResumeThreadFromWait(threadID, waitVal);
				}
				return;
			}

			// Send Master data
			if (masterGameModeArea.dataUpdated) {
				int sentcount = 0;
				for (auto& gma : replicaGameModeAreas) {
					if (!gma.dataSent && (serverHasRelay || IsSocketReady(sock->data.pdp.id, false, true) > 0)) {
						u16_le port = ADHOC_GAMEMODE_PORT;
						auto it = gameModePeerPorts.find(gma.mac);
						if (it != gameModePeerPorts.end())
							port = it->second;

						int sent = hleCall(sceNetAdhoc, int, sceNetAdhocPdpSend, gameModeSocket, (const char*)&gma.mac, port, masterGameModeArea.data, masterGameModeArea.size, 0, ADHOC_F_NONBLOCK);
						if (sent != SCE_NET_ADHOC_ERROR_WOULD_BLOCK) {
							gma.dataSent = 1;
							DEBUG_LOG(Log::sceNet, "GameMode: Master data Sent %d bytes to Area #%d [%s]", masterGameModeArea.size, gma.id, mac2str(&gma.mac).c_str());
							sentcount++;
						}
					}
					else if (gma.dataSent) sentcount++;
				}
				if (sentcount == replicaGameModeAreas.size())
					masterGameModeArea.dataUpdated = 0;
			}
			// Need to sync (send + recv) all players initial data (data from CreateMaster) after Master + All Replicas are created, and before the first UpdateMaster / UpdateReplica is called for Star Wars The Force Unleashed to show the correct players color on minimap (also prevent Starting issue on other GameMode games)
			else {
				SceUID waitID = __KernelGetWaitID(threadID, WAITTYPE_NET, error);
				if (error == 0 && waitID == GAMEMODE_WAITID) {
					// Resume thread after all replicas data have been received
					int recvd = 0;
					for (auto& gma : replicaGameModeAreas) {
						// Either replicas new data has been received or that player has been disconnected
						if (gma.dataUpdated || gma.updateTimestamp == 0) {
							recvd++;
							// Since we're able to receive data, now we're certain that remote player is listening and ready to receive data, so we send initial data one more time in case they're not listening yet on previous attempt (ie. Pocket Pool)
							if (gma.dataUpdated) {
								u16_le port = ADHOC_GAMEMODE_PORT;
								auto it = gameModePeerPorts.find(gma.mac);
								if (it != gameModePeerPorts.end())
									port = it->second;

								hleCall(sceNetAdhoc, int, sceNetAdhocPdpSend, gameModeSocket, (const char*)&gma.mac, port, masterGameModeArea.data, masterGameModeArea.size, 0, ADHOC_F_NONBLOCK);
							}
						}
					}
					// Resume blocked thread
					u64 now = CoreTiming::GetGlobalTimeUsScaled();
					if (recvd == replicaGameModeAreas.size()) {
						u32 waitVal = __KernelGetWaitValue(threadID, error);
						if (error == 0) {
							DEBUG_LOG(Log::sceNet, "GameMode: Resuming Thread %d after Master data Synced (Result = %08x)", threadID, waitVal);
							__KernelResumeThreadFromWait(threadID, waitVal);
						}
						else
							ERROR_LOG(Log::sceNet, "GameMode: Error (%08x) on WaitValue %d ThreadID %d", error, waitVal, threadID);
					}
					// Attempt to Re-Send initial Master data (in case previous packets were lost)
					else if (static_cast<s64>(now - masterGameModeArea.updateTimestamp) > GAMEMODE_SYNC_TIMEOUT) {
						DEBUG_LOG(Log::sceNet, "GameMode: Attempt to Re-Send Master data after Sync Timeout (%d us)", GAMEMODE_SYNC_TIMEOUT);
						// Reset Sent marker on players who haven't replied yet (except disconnected players)
						for (auto& gma : replicaGameModeAreas)
							if (!gma.dataUpdated && gma.updateTimestamp != 0)
								gma.dataSent = 0;
						masterGameModeArea.updateTimestamp = now;
						masterGameModeArea.dataUpdated = 1;
					}
				}
			}

			// Recv new Replica data when available
			if (serverHasRelay || IsSocketReady(sock->data.pdp.id, true, false) > 0) {
				SceNetEtherAddr sendermac;
				s32_le senderport = ADHOC_GAMEMODE_PORT;
				s32_le bufsz = gameModeBuffSize;
				int ret = sceNetAdhocPdpRecv(gameModeSocket, &sendermac, &senderport, gameModeBuffer, &bufsz, 0, ADHOC_F_NONBLOCK);
				if (ret >= 0 && bufsz > 0) {
					// Shows a warning if the sender/source port is different than what it supposed to be.
					if (senderport != ADHOC_GAMEMODE_PORT && senderport != gameModePeerPorts[sendermac]) {
						char name[9] = {};
						auto n = GetI18NCategory(I18NCat::NETWORKING);
						peerlock.lock();
						SceNetAdhocctlPeerInfo* peer = findFriend(&sendermac);
						if (peer != NULL)
							truncate_cpy(name, sizeof(name), (const char*)peer->nickname.data);
						WARN_LOG(Log::sceNet, "GameMode: Unknown Source Port from [%s][%s:%u -> %u] (Result=%i, Size=%i)", name, mac2str(&sendermac).c_str(), senderport, ADHOC_GAMEMODE_PORT, ret, bufsz);
						g_OSD.Show(OSDType::MESSAGE_WARNING, std::string(n->T("GM: Data from Unknown Port")) + std::string(" [") + std::string(name) + std::string("]:") + std::to_string(senderport) + std::string(" -> ") + std::to_string(ADHOC_GAMEMODE_PORT) + std::string(" (") + std::to_string(portOffset) + std::string(")"), 0.0f, "unknownport");
						peerlock.unlock();
					}
					// Keeping track of the source port for further communication, in case it was re-mapped by router or ISP for some reason.
					gameModePeerPorts[sendermac] = senderport;

					for (auto& gma : replicaGameModeAreas) {
						if (IsMatch(gma.mac, sendermac)) {
							DEBUG_LOG(Log::sceNet, "GameMode: Replica data Received %d bytes for Area #%d [%s]", bufsz, gma.id, mac2str(&sendermac).c_str());
							memcpy(gma.data, gameModeBuffer, std::min(gma.size, bufsz));
							gma.dataUpdated = 1;
							gma.updateTimestamp = CoreTiming::GetGlobalTimeUsScaled();
							break;
						}
					}
				}
			}
		}

		// ReSchedule
		CoreTiming::ScheduleEvent(usToCycles(GAMEMODE_UPDATE_INTERVAL) - cyclesLate, gameModeNotifyEvent, userdata);
		return;
	}
	INFO_LOG(Log::sceNet, "GameMode Scheduler (%d, %d) has ended", gameModeSocket, gameModeBuffSize);
	u32 waitVal = __KernelGetWaitValue(threadID, error);
	if (error == 0) {
		DEBUG_LOG(Log::sceNet, "GameMode: Resuming Thread %d after Master Deleted (Result = %08x)", threadID, waitVal);
		__KernelResumeThreadFromWait(threadID, waitVal);
	}
}

static void __AdhocctlNotify(u64 userdata, int cyclesLate) {
	SceUID threadID = userdata >> 32;
	int uid = (int)(userdata & 0xFFFFFFFF);

	s64 result = 0;
	u32 error = 0;

	SceUID waitID = __KernelGetWaitID(threadID, WAITTYPE_NET, error);
	if (waitID == 0 || error != 0) {
		WARN_LOG(Log::sceNet, "sceNetAdhocctl Socket WaitID(%i) on Thread(%i) already woken up? (error: %08x)", uid, threadID, error);
		return;
	}

	// Socket not found?! Should never happen! But if it ever happened (ie. loaded from an old SaveState, which didn't keep adhocctlRequests) return BUSY and let the game try again.
	if (adhocctlRequests.find(uid) == adhocctlRequests.end()) {
		WARN_LOG(Log::sceNet, "sceNetAdhocctl Socket WaitID(%i) not found!", uid);
		__KernelResumeThreadFromWait(threadID, SCE_NET_ADHOCCTL_ERROR_BUSY);
		return;
	}

	AdhocctlRequest& req = adhocctlRequests[uid];
	int len = 0;

	SceNetAdhocctlConnectPacketC2S packet;
	memset(&packet, 0, sizeof(packet));
	packet.base.opcode = req.opcode;
	packet.group = req.group;

	// Don't send any packets not in these cases (by setting the len to 0)
	switch (req.opcode)
	{
	case OPCODE_CONNECT:
		len = sizeof(packet);
		break;
	case OPCODE_SCAN:
	case OPCODE_DISCONNECT:
		len = 1;
		break;
	}

	if (g_Config.bEnableWlan) {
		// Send Packet if it wasn't succesfully sent before
		int ret = 0;
		int sockerr = 0;
		if (len > 0) {
			ret = SOCKET_ERROR;
			sockerr = EAGAIN;
			// Don't send anything yet if connection to Adhoc Server is still in progress
			const bool udp = AdhocServerUdpLinked();
			if (!isAdhocctlNeedLogin && (udp || IsSocketReady((int)metasocket, false, true) > 0)) {
				if (udp) {
					ret = AdhocServerUdpSend(&packet, len, &sockerr);
				} else {
					ret = send((int)metasocket, (const char*)&packet, len, MSG_NOSIGNAL);
					sockerr = socket_errno;
				}
				// Successfully Sent or Connection has been closed or Connection failure occurred
				if (ret >= 0 || (ret == SOCKET_ERROR && sockerr != EAGAIN && sockerr != EWOULDBLOCK)) {
					// Prevent from sending again
					req.opcode = 0;
					if (ret == SOCKET_ERROR)
						DEBUG_LOG(Log::sceNet, "sceNetAdhocctl[%i]: Socket Error (%i)", uid, sockerr);
				}
			}
		}

		// Retry until successfully sent. Login packet sent after successfully connected to Adhoc Server (indicated by networkInited), so we're not sending Login again here
		// A login stops waiting early once the friend finder has tried and failed to connect.
		if ((req.opcode == OPCODE_LOGIN && !g_adhocServerConnected && !g_adhocServerLoginFailed) || (ret == SOCKET_ERROR && (sockerr == EAGAIN || sockerr == EWOULDBLOCK))) {
			u64 now = (u64)(time_now_d() * 1000000.0);
			if (now - adhocctlStartTime <= static_cast<u64>(adhocDefaultTimeout) + 500) {
				// Try again in another 0.5ms until timedout.
				CoreTiming::ScheduleEvent(usToCycles(500) - cyclesLate, adhocctlNotifyEvent, userdata);
				return;
			}
			else if (req.opcode != OPCODE_LOGIN)
				result = SCE_NET_ADHOCCTL_ERROR_BUSY;
		}
	}
	else
		result = SCE_NET_ADHOCCTL_ERROR_WLAN_SWITCH_OFF;

	u32 waitVal = __KernelGetWaitValue(threadID, error);
	__KernelResumeThreadFromWait(threadID, result);
	DEBUG_LOG(Log::sceNet, "Returning (WaitID: %d, error: %08x) Result (%08x) of sceNetAdhocctl - Opcode: %d, State: %d", waitID, error, (int)result, waitVal, adhocctlState);

	// We are done with this request
	adhocctlRequests.erase(uid);
}

static void __AdhocctlState(u64 userdata, int cyclesLate) {
	SceUID threadID = userdata >> 32;
	int uid = (int)(userdata & 0xFFFFFFFF);
	int event = uid - 1;

	s64 result = 0;
	u32 error = 0;

	SceUID waitID = __KernelGetWaitID(threadID, WAITTYPE_NET, error);
	if (waitID == 0 || error != 0) {
		WARN_LOG(Log::sceNet, "sceNetAdhocctl State WaitID(%i) on Thread(%i) already woken up? (error: %08x)", uid, threadID, error);
		return;
	}

	u32 waitVal = __KernelGetWaitValue(threadID, error);
	if (error == 0) {
		adhocctlState = waitVal;
		// FIXME: It seems Adhocctl is still busy within the Adhocctl Handler function (ie. during callbacks),
		// so we should probably set isAdhocctlBusy to false after mispscall are fully executed (ie. in afterAction).
		// But since Adhocctl Handler is optional, there might be cases where there are no handler thus no callback/mipcall being triggered,
		// so we should probably need to set isAdhocctlBusy to false here too as a workaround (or may be there is internal handler by default?)
		if (adhocctlHandlers.empty())
			isAdhocctlBusy = false;
	}

	__KernelResumeThreadFromWait(threadID, result);
	DEBUG_LOG(Log::sceNet, "Returning (WaitID: %d, error: %08x) Result (%08x) of sceNetAdhocctl - Event: %d, State: %d", waitID, error, (int)result, event, adhocctlState);
}

// Used to simulate blocking on metasocket when send OP code to AdhocServer
int WaitBlockingAdhocctlSocket(AdhocctlRequest request, int usec, const char* reason) {
	const int link = AdhocServerLinkId();
	int uid = (link <= 0) ? 1 : link;

	if (adhocctlRequests.find(uid) != adhocctlRequests.end()) {
		WARN_LOG(Log::sceNet, "sceNetAdhocctl - WaitID[%d] already existed, Socket is busy!", uid);
		return SCE_NET_ADHOCCTL_ERROR_BUSY;
	}

	u64 param = ((u64)__KernelGetCurThread()) << 32 | uid;
	adhocctlStartTime = (u64)(time_now_d() * 1000000.0);
	adhocctlRequests[uid] = request;
	CoreTiming::ScheduleEvent(usToCycles(usec), adhocctlNotifyEvent, param);
	__KernelWaitCurThread(WAITTYPE_NET, uid, request.opcode, 0, false, reason);

	// Always returning a success when waiting for callback, since error code returned via callback?
	return 0;
}

// Used to change Adhocctl State after a delay and before executing callback mipscall (since we don't have beforeAction)
int ScheduleAdhocctlState(int event, int newState, int usec, const char* reason) {
	int uid = event + 1;

	u64 param = ((u64)__KernelGetCurThread()) << 32 | uid;
	CoreTiming::ScheduleEvent(usToCycles(usec), adhocctlStateEvent, param);
	__KernelWaitCurThread(WAITTYPE_NET, uid, newState, 0, false, reason);

	return 0;
}

int StartGameModeScheduler() {
	INFO_LOG(Log::sceNet, "Initiating GameMode Scheduler");
	if (CoreTiming::IsScheduled(gameModeNotifyEvent)) {
		WARN_LOG(Log::sceNet, "GameMode Scheduler is already running!");
		return -1;
	}
	u64 param = ((u64)__KernelGetCurThread()) << 32;
	CoreTiming::ScheduleEvent(usToCycles(GAMEMODE_INIT_DELAY), gameModeNotifyEvent, param);
	return 0;
}

static uint16_t offset_port_simple(uint16_t port) {
	if (port == 0) {
		return 0;
	}
	port += portOffset;
	if (port == 0) {
		return 65535;
	}
	return port;
}

static uint16_t reverse_port_simple(uint16_t port) {
	return port - portOffset;
}

// Independent host connection: no guest memory, HLE journal entries or PSP
// socket IDs. Serialize access because postoffice permits one sender/receiver.
struct TekkenRollbackRelayControl {
	std::mutex mutex;
	std::unique_ptr<GGPORollback::RelayControlChannel> channel;
	u64 token = 0, epoch = 0;
	void Close() { channel.reset(); token = epoch = 0; }
};
static TekkenRollbackRelayControl tekkenRelayControl;

// The same T6RC host controls, carried inside the game's own relay receive
// session. Some relays (e.g. relay-asia.arenaanywhere.site, seen live
// 2026-11-05) accept only the game's sessions and reset any extra connection
// after 5 s, so the dedicated control port above never reaches the peer
// there. T6RC is never a Tekken T6GP packet: it is lifted out before the
// native receive or size preflight can see it, and never journaled.
struct TekkenInbandControl {
	std::mutex mutex;
	std::deque<std::pair<Tekken6Rollback::OnlineInbox::MAC, Tekken6Rollback::RelayControlDatagram::Bytes>> queue;
	std::deque<size_t> sizes;
	u64 sent = 0, received = 0, dropped = 0, rejected = 0, behindNative = 0;
};
static TekkenInbandControl tekkenInbandControl;
static constexpr size_t TEKKEN_INBAND_QUEUE = 64;

static bool IsTekkenInbandControl(const u8 *bytes, int length) {
	return bytes && length > (int)Tekken6Rollback::RelayControlDatagram::HEADER_BYTES &&
		length <= (int)(Tekken6Rollback::RelayControlDatagram::HEADER_BYTES + Tekken6Rollback::RelayControlDatagram::BODY_BYTES) &&
		Tekken6Rollback::ReadWord(bytes) == 0x43523654;
}

enum class InbandHead { Native, Empty, Error };
// Move every T6RC datagram at the head of a relay receive session into the
// host queue. Returns what is left at the head: a native datagram, nothing,
// or an error the caller's own receive path must handle (dead session).
static InbandHead DivertTekkenInbandControl(void *pdp_sock) {
	if (!pdp_sock) return InbandHead::Error;
	for (int budget = 0; budget < 32; ++budget) {
		Tekken6Rollback::RelayControlDatagram::Bytes bytes;
		Tekken6Rollback::OnlineInbox::MAC peer{};
		int port = 0, length = (int)bytes.size();
		const int status = pdp_peek_packet(pdp_sock, reinterpret_cast<char *>(peer.data()), &port, reinterpret_cast<char *>(bytes.data()), &length);
		if (status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) return InbandHead::Empty;
		if (status == AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC) return InbandHead::Native;  // Larger than any control.
		if (status != AEMU_POSTOFFICE_CLIENT_OK) return InbandHead::Error;
		if (!IsTekkenInbandControl(bytes.data(), length)) return InbandHead::Native;
		length = (int)bytes.size();
		if (pdp_recv(pdp_sock, reinterpret_cast<char *>(peer.data()), &port, reinterpret_cast<char *>(bytes.data()), &length, true) != AEMU_POSTOFFICE_CLIENT_OK)
			return InbandHead::Error;
		if (Tekken6Chat::Wire::IsChat(bytes.data(), (size_t)length)) { QueueTekkenRoomChat(peer, bytes.data(), length); continue; }
		std::lock_guard<std::mutex> lock(tekkenInbandControl.mutex);
		if (tekkenInbandControl.queue.size() >= TEKKEN_INBAND_QUEUE) {
			tekkenInbandControl.queue.pop_front(); tekkenInbandControl.sizes.pop_front(); ++tekkenInbandControl.dropped;
		}
		tekkenInbandControl.queue.emplace_back(peer, bytes);
		tekkenInbandControl.sizes.push_back((size_t)length);
		++tekkenInbandControl.received;
	}
	return InbandHead::Native;  // Bounded per call; the rest waits for the next poll.
}

// v0.6: host controls queued BEHIND native datagrams. At a round end both games
// are frozen and read nothing, so the post-round agreement waited behind the
// opponent's last native packets until both sides failed (crash to menu). Take
// them out wherever they are; native datagrams stay exactly in order.
static void TakeQueuedTekkenInbandControl(void *pdp_sock) {
	if (!pdp_sock) return;
	for (int budget = 0; budget < 32; ++budget) {
		Tekken6Rollback::RelayControlDatagram::Bytes bytes;
		Tekken6Rollback::OnlineInbox::MAC peer{};
		int port = 0, length = (int)bytes.size();
		static const char magic[4] = {'T', '6', 'R', 'C'};
		if (aemu_post_office_pdp_take_marked(pdp_sock, magic, reinterpret_cast<char *>(peer.data()), &port,
				reinterpret_cast<char *>(bytes.data()), &length) != AEMU_POSTOFFICE_CLIENT_OK) return;
		if (Tekken6Chat::Wire::IsChat(bytes.data(), (size_t)length)) { QueueTekkenRoomChat(peer, bytes.data(), length); continue; }
		std::lock_guard<std::mutex> lock(tekkenInbandControl.mutex);
		if (!IsTekkenInbandControl(bytes.data(), length)) { ++tekkenInbandControl.rejected; continue; }
		if (tekkenInbandControl.queue.size() >= TEKKEN_INBAND_QUEUE) {
			tekkenInbandControl.queue.pop_front(); tekkenInbandControl.sizes.pop_front(); ++tekkenInbandControl.dropped;
		}
		tekkenInbandControl.queue.emplace_back(peer, bytes);
		tekkenInbandControl.sizes.push_back((size_t)length);
		++tekkenInbandControl.received;
		++tekkenInbandControl.behindNative;
	}
}

// v0.8 LOBBY room chat (Tekken 6 only; see Core/Tekken6Chat.h). The CPU thread
// owns every relay send and receive; the UI thread only queues text and reads
// the history and status under the mutex.
struct TekkenRoomChatRuntime {
	std::mutex mutex;
	Tekken6Chat::RoomTracker tracker;
	Tekken6Chat::RoomChat room;
	std::deque<std::pair<Tekken6Chat::MAC, std::vector<uint8_t>>> inbound;
	double nextEvaluate = 0.0, reportAt = 0.0;
	u64 diverted = 0, sendFailures = 0;
	int reportedState = -1, reportedRooms = -1;
	bool reportDirty = false;
};
static TekkenRoomChatRuntime tekkenRoomChat;
static constexpr size_t TEKKEN_ROOM_CHAT_INBOUND = 32;

// Off: Tekken 6 rooms turned out to be their own Ad Hoc groups, so LOBBY is
// the server's chat for that group (proAdhoc.cpp), which also reaches players
// on original PPSSPP. The direct peer-to-peer path stays only as tested code;
// the T6RC lift below still keeps any such datagram away from the game.
static constexpr bool TEKKEN_PEER_ROOM_CHAT = false;
static bool TekkenRoomChatTransport() {
	return TEKKEN_PEER_ROOM_CHAT && tekkenRoomChatGame.load(std::memory_order_relaxed) && serverHasRelay && netAdhocInited;
}
// Any T6RC datagram is lifted out of the game's receive path: with rollback on
// (host controls), or in Tekken 6 at all (room chat), whatever the settings.
static bool TekkenInbandLiftEnabled() {
	return (g_Config.bEnableTekken6Rollback || tekkenRoomChatGame.load(std::memory_order_relaxed)) && serverHasRelay;
}
static void QueueTekkenRoomChat(const Tekken6Rollback::OnlineInbox::MAC &peer, const u8 *bytes, int length) {
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	++tekkenRoomChat.diverted;
	if (tekkenRoomChat.inbound.size() >= TEKKEN_ROOM_CHAT_INBOUND) tekkenRoomChat.inbound.pop_front();
	Tekken6Chat::MAC from; memcpy(from.data(), peer.data(), from.size());
	tekkenRoomChat.inbound.emplace_back(from, std::vector<uint8_t>(bytes, bytes + length));
}
static void NoteTekkenRoomChatSend(const SceNetEtherAddr *to, u16 port) {
	if (!to || !TekkenRoomChatTransport() || isZeroMAC(to) || isBroadcastMAC(to) || isLocalMAC(to)) return;
	SceNetEtherAddr fixed = *to; fixGameMac(&fixed);
	Tekken6Chat::MAC mac; memcpy(mac.data(), &fixed, mac.size());
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	tekkenRoomChat.tracker.NoteSent(mac, port, time_now_d());
}
static void NoteTekkenRoomChatReceive(int socket, const void *source) {
	if (!source || !TekkenRoomChatTransport()) return;
	SceNetEtherAddr fixed; memcpy(&fixed, source, sizeof(fixed)); fixGameMac(&fixed);
	if (isZeroMAC(&fixed) || isBroadcastMAC(&fixed) || isLocalMAC(&fixed)) return;
	Tekken6Chat::MAC mac; memcpy(mac.data(), &fixed, mac.size());
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	tekkenRoomChat.tracker.NoteReceived(mac, socket, time_now_d());
}
static uint64_t TekkenRoomChatNonce() {
	static std::mt19937_64 random(((uint64_t)std::random_device{}() << 32) ^ (uint64_t)(time_now_d() * 1000000.0) ^ (uint64_t)time(nullptr));
	uint64_t value = 0;
	while (!value) value = random();
	return value;
}
// The relay delivers this datagram only to that MAC. It goes out through the
// game's own receive session for the room partner (relays such as relay-asia
// reset any extra connection), to the port the game itself sends that peer to.
static int SendTekkenRoomChat(int socket, const Tekken6Chat::MAC &to, u16 port, const u8 *bytes, size_t size) {
	if (socket < 1 || socket > MAX_SOCKET || !port) return AEMU_POSTOFFICE_CLIENT_UNKNOWN;
	AdhocSocket *internal = adhocSockets[socket - 1];
	if (!internal || internal->type != SOCK_PDP || !internal->postofficeHandle || OwnedRelaySenderValid(ownedRelaySender, socket - 1))
		return AEMU_POSTOFFICE_CLIENT_UNKNOWN;
	const auto *session = static_cast<const pdp_session *>(internal->postofficeHandle);
	if (session->dead || session->abort) return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	if (session->sending || session->recving) return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	SceNetEtherAddr peer; memcpy(&peer, to.data(), sizeof(peer)); fixGameMac(&peer);
	return pdp_send_ex(internal->postofficeHandle, reinterpret_cast<const char *>(&peer), offset_port_simple(port),
		reinterpret_cast<const char *>(bytes), (int)size, true, true);
}
static void WriteTekkenRoomChatReport(double now) {
	json::JsonWriter j;
	j.begin();
	{
		std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
		const auto status = tekkenRoomChat.room.Status(now);
		const auto &stats = tekkenRoomChat.room.GetStats();
		const auto peer = tekkenRoomChat.room.Peer();
		SceNetEtherAddr mac; memcpy(&mac, peer.data(), sizeof(mac));
		j.writeString("app", ROLLBACK_APP_NAME " " ROLLBACK_APP_VERSION);
		j.writeString("discID", g_paramSFO.GetDiscID());
		{
			const auto *group = reinterpret_cast<const char *>(parameter.group_name.data);
			j.writeString("group", std::string(group, strnlen(group, ADHOCCTL_GROUPNAME_LEN)));
		}
		j.writeInt("lobbyState", (int)status.state);
		j.writeString("peer", tekkenRoomChat.room.InRoom() ? mac2str(&mac) : std::string());
		j.writeString("peerName", status.peerName);
		j.writeUint("rooms", (u32)stats.rooms);
		j.writeUint("confirmedRooms", (u32)stats.confirmedRooms);
		j.writeUint("sent", (u32)stats.sent);
		j.writeUint("received", (u32)stats.received);
		j.writeUint("rejected", (u32)stats.rejected);
		j.writeUint("rateLimited", (u32)stats.rateLimited);
		j.writeUint("hellosSent", (u32)stats.hellosSent);
		j.writeUint("hellosReceived", (u32)stats.hellosReceived);
		j.writeUint("diverted", (u32)tekkenRoomChat.diverted);
		j.writeUint("sendFailures", (u32)tekkenRoomChat.sendFailures);
		j.pushArray("trackedPeers");
		for (const auto &row : tekkenRoomChat.tracker.Stats(now)) {
			SceNetEtherAddr tracked; memcpy(&tracked, row.peer.data(), sizeof(tracked));
			j.pushDict();
			j.writeString("mac", mac2str(&tracked));
			j.writeUint("sent3s", (u32)row.sent);
			j.writeUint("received3s", (u32)row.received);
			j.writeFloat("twoWaySeconds", row.twoWaySeconds);
			j.pop();
		}
		j.pop();
	}
	j.end();
	File::WriteStringToFile(true, j.str(), GetSysDirectory(DIRECTORY_SYSTEM) / "tekken6-room-chat.json");
}
// CPU thread, from the game's own receive calls (live only, never a replay).
static void PumpTekkenRoomChat() {
	if (!TekkenRoomChatTransport()) return;
	const double now = time_now_d();
	const int64_t wall = (int64_t)time(nullptr);
	Tekken6Chat::RoomTracker::Room room;
	bool evaluate = false;
	{
		std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
		while (!tekkenRoomChat.inbound.empty()) {
			const auto entry = std::move(tekkenRoomChat.inbound.front());
			tekkenRoomChat.inbound.pop_front();
			tekkenRoomChat.room.Receive(entry.first, entry.second.data(), entry.second.size(), now, wall);
		}
		if (now >= tekkenRoomChat.nextEvaluate) {
			tekkenRoomChat.nextEvaluate = now + 0.25;
			room = tekkenRoomChat.tracker.Evaluate(now);
			evaluate = true;
		}
	}
	if (evaluate) {
		bool onServer = false;
		std::string name;
		if (room.kind == Tekken6Chat::RoomTracker::Room::Kind::One) {
			std::lock_guard<std::recursive_mutex> guard(peerlock);
			SceNetEtherAddr mac; memcpy(&mac, room.peer.data(), sizeof(mac));
			if (const SceNetAdhocctlPeerInfo *peer = findFriend(&mac)) {
				onServer = true;
				const char *nick = reinterpret_cast<const char *>(peer->nickname.data);
				name.assign(nick, strnlen(nick, ADHOCCTL_NICKNAME_LEN));
			}
		}
		std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
		tekkenRoomChat.room.SetLocalName(g_Config.sNickName);
		tekkenRoomChat.room.Update(room, onServer, name, now, wall, TekkenRoomChatNonce());
	}
	bool report = false;
	{
		std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
		for (int budget = 0; budget < 2; ++budget) {
			Tekken6Chat::Wire::Bytes bytes; size_t size = 0;
			Tekken6Chat::MAC to; int socket = 0; u16 port = 0;
			if (!tekkenRoomChat.room.Next(now, &bytes, &size, &to, &socket, &port)) break;
			if (SendTekkenRoomChat(socket, to, port, bytes.data(), size) != AEMU_POSTOFFICE_CLIENT_OK) {
				++tekkenRoomChat.sendFailures;
				break;
			}
			tekkenRoomChat.room.Commit(now, wall);
		}
		// A small diagnostics file when the room state changes (never per frame).
		const int state = (int)tekkenRoomChat.room.Status(now).state;
		const int rooms = (int)tekkenRoomChat.room.GetStats().rooms;
		if (state != tekkenRoomChat.reportedState || rooms != tekkenRoomChat.reportedRooms) {
			if (tekkenRoomChat.reportedState >= 0) {
				INFO_LOG(Log::sceNet, "Tekken 6 room chat: state %d -> %d (rooms %d)", tekkenRoomChat.reportedState, state, rooms);
			}
			tekkenRoomChat.reportedState = state; tekkenRoomChat.reportedRooms = rooms;
			tekkenRoomChat.reportDirty = true;
		}
		if (tekkenRoomChat.reportDirty && now >= tekkenRoomChat.reportAt) {
			tekkenRoomChat.reportDirty = false;
			tekkenRoomChat.reportAt = now + 2.0;
			report = true;
		}
	}
	if (report) WriteTekkenRoomChatReport(now);
}
static void ResetTekkenRoomChat() {
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	tekkenRoomChat.room.Reset((int64_t)time(nullptr));
	tekkenRoomChat.tracker.Reset();
	tekkenRoomChat.inbound.clear();
}

bool __NetAdhocTekkenRoomChatGame() {
	return tekkenRoomChatGame.load(std::memory_order_relaxed);
}
TekkenLobbyChatStatus __NetAdhocTekkenLobbyStatus() {
	TekkenLobbyChatStatus out;
	out.relay = serverHasRelay;
	out.adhoc = netAdhocInited && tekkenRoomChatGame.load(std::memory_order_relaxed);
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	out.status = tekkenRoomChat.room.Status(time_now_d());
	out.canSend = out.relay && out.adhoc && tekkenRoomChat.room.CanSend();
	return out;
}
Tekken6Chat::SendResult __NetAdhocTekkenSendLobby(std::string_view text) {
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	const auto result = tekkenRoomChat.room.Queue(text, time_now_d());
	const int64_t wall = (int64_t)time(nullptr);
	if (result == Tekken6Chat::SendResult::RATE_LIMITED)
		tekkenRoomChat.room.AddInfo("Slow down: wait a moment before sending again.", wall);
	else if (result == Tekken6Chat::SendResult::NO_ROOM || result == Tekken6Chat::SendResult::NOT_READY)
		tekkenRoomChat.room.AddInfo("Not sent: you are not in a confirmed match room.", wall);
	return result;
}
std::vector<ChatLogEntry> __NetAdhocTekkenLobbyLog() {
	std::vector<ChatLogEntry> out;
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	for (const auto &entry : tekkenRoomChat.room.Log()) out.push_back(ChatLogEntry{entry.text, (time_t)entry.timestamp});
	return out;
}
int __NetAdhocTekkenLobbyChangeID() {
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	return tekkenRoomChat.room.ChangeID();
}
void __NetAdhocTekkenServerChat(std::string_view name, std::string_view text) {
	if (!tekkenRoomChatGame.load(std::memory_order_relaxed)) return;
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	tekkenRoomChat.room.MirrorServerChat(name, text, (int64_t)time(nullptr));
}
int __NetAdhocTekkenLobbyIncoming() {
	std::lock_guard<std::mutex> lock(tekkenRoomChat.mutex);
	return tekkenRoomChat.room.IncomingCount();
}

void *__NetAdhocTekkenSenderRelaySession() {
	if (ownedSenderHandle) return ownedSenderHandle;
	for (int i = 0; i < MAX_SOCKET; ++i) {
		const auto &witness = nativeSenderWitness[i];
		const AdhocSocket *socket = adhocSockets[i];
		if (witness.socket && socket && (uintptr_t)socket == witness.socket && socket->type == SOCK_PDP && socket->postofficeHandle)
			return socket->postofficeHandle;
	}
	return nullptr;
}

bool __NetAdhocTekkenRelayOverEnet() {
	if (!serverHasRelay) return false;
	if (void *sender = __NetAdhocTekkenSenderRelaySession()) return aemu_post_office_pdp_is_enet(sender);
	const int socket = tekkenRoundWire.socket;
	if (!tekkenRoundWire.Live() || socket < 1 || socket > MAX_SOCKET) return false;
	const AdhocSocket *receiver = adhocSockets[socket - 1];
	return receiver && receiver->type == SOCK_PDP && aemu_post_office_pdp_is_enet(receiver->postofficeHandle);
}

std::array<u64, 5> __NetAdhocTekkenInbandControlStats() {
	std::lock_guard<std::mutex> lock(tekkenInbandControl.mutex);
	return {tekkenInbandControl.sent, tekkenInbandControl.received, tekkenInbandControl.dropped, tekkenInbandControl.rejected,
		tekkenInbandControl.behindNative};
}
static void StopTekkenRollbackControl(uint64_t token) {
	std::lock_guard<std::mutex> lock(tekkenRelayControl.mutex);
	if (!token || token == tekkenRelayControl.token) tekkenRelayControl.Close();
}
static bool OpenTekkenRollbackControl(uint64_t token, const Tekken6Rollback::OnlineInbox::Route &route) {
	auto &control = tekkenRelayControl;
	if (!g_Config.bEnableTekken6Rollback || !g_Config.bEnableWlan || !serverHasRelay || !netAdhocInited ||
		route.socket < 1 || route.socket > MAX_SOCKET || !adhocSockets[route.socket - 1] ||
		adhocSockets[route.socket - 1]->type != SOCK_PDP || !route.ControlEpoch()) return false;
	if (control.channel && (control.token != token || control.epoch != route.epoch)) control.Close();
	if (control.channel) return control.channel->MaintainConnection();
	const u16 localPort = Tekken6Rollback::RelayControlDatagram::CONTROL_PORT;
	const u16 peerPort = localPort;
	if (!localPort || !peerPort) return false;
	for (const auto *socket : adhocSockets) {
		if (socket && ((socket->type == SOCK_PDP && offset_port_simple(socket->data.pdp.lport) == localPort) ||
			(socket->type == SOCK_PTP && offset_port_simple(socket->data.ptp.lport) == localPort))) return false;
	}
	SceNetEtherAddr local; getLocalMac(&local);
	SceNetEtherAddr peer; memcpy(&peer, route.peer.data(), sizeof(peer)); fixGameMac(&peer);
	GGPORollback::RelayControlChannel::MAC localMAC, peerMAC;
	memcpy(localMAC.data(), &local, sizeof(local)); memcpy(peerMAC.data(), &peer, sizeof(peer));
	auto channel = std::make_unique<GGPORollback::RelayControlChannel>();
	if (!channel->Open(g_adhocServerIP.in.sin_addr.s_addr, htons(AEMU_POSTOFFICE_PORT), localMAC, localPort,
		peerMAC, peerPort, route.ControlRoom(), route.ControlEpoch())) return false;
	control.channel = std::move(channel); control.token = token; control.epoch = route.epoch;
	return true;
}
static void *TekkenInbandSession(const Tekken6Rollback::OnlineInbox::Route &route) {
	if (!g_Config.bEnableTekken6Rollback || !serverHasRelay || route.socket < 1 || route.socket > MAX_SOCKET) return nullptr;
	const AdhocSocket *socket = adhocSockets[route.socket - 1];
	if (!socket || socket->type != SOCK_PDP || !socket->postofficeHandle) return nullptr;
	const auto *session = static_cast<const pdp_session *>(socket->postofficeHandle);
	if (session->dead || session->abort || session->sending || session->recving) return nullptr;
	return socket->postofficeHandle;
}
static Tekken6Rollback::OnlineInbox::MAC TekkenControlPeer(const Tekken6Rollback::OnlineInbox::Route &route) {
	SceNetEtherAddr peer; memcpy(&peer, route.peer.data(), sizeof(peer)); fixGameMac(&peer);
	Tekken6Rollback::OnlineInbox::MAC out; memcpy(out.data(), &peer, out.size());
	return out;
}
// Send through the game's receive session to the peer's same receive port.
static TekkenRollbackControlSend SendTekkenInbandControl(const Tekken6Rollback::OnlineInbox::Route &route, const uint8_t *bytes, size_t size,
	bool enetReliable = true) {
	void *handle = TekkenInbandSession(route);
	if (!handle) return TekkenRollbackControlSend::Unavailable;
	Tekken6Rollback::RelayControlDatagram::Bytes packet;
	size_t written = 0;
	if (!Tekken6Rollback::RelayControlDatagram::Encode(route.ControlRoom(), route.ControlEpoch(), bytes, size, &packet, &written))
		return TekkenRollbackControlSend::Unavailable;
	const auto peer = TekkenControlPeer(route);
	const u16 port = (u16)static_cast<const pdp_session *>(handle)->pdp_port;
	const int status = pdp_send_ex(handle, reinterpret_cast<const char *>(peer.data()), port,
		reinterpret_cast<const char *>(packet.data()), (int)written, true, enetReliable);
	if (status == AEMU_POSTOFFICE_CLIENT_OK) {
		std::lock_guard<std::mutex> lock(tekkenInbandControl.mutex);
		++tekkenInbandControl.sent;
		return TekkenRollbackControlSend::Sent;
	}
	return status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK ? TekkenRollbackControlSend::WouldBlock : TekkenRollbackControlSend::Unavailable;
}
TekkenRollbackControlSend __NetAdhocSendTekkenEarlyInputs(uint64_t token, const uint8_t *bytes, size_t size) {
	Tekken6Rollback::OnlineInbox::Route route;
	if (!tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route)) return TekkenRollbackControlSend::Unavailable;
	return SendTekkenInbandControl(route, bytes, size, false);
}
TekkenRollbackControlSend __NetAdhocSendTekkenRollbackControl(uint64_t token, const uint8_t *bytes, size_t size) {
	Tekken6Rollback::OnlineInbox::Route route;
	if (!tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route)) return TekkenRollbackControlSend::Unavailable;
	// Every relay forwards the game's own sessions; the dedicated port is a
	// second path for relays that allow it (and for older builds). Always send
	// both: Test 79 skipped the in-game copy after any dedicated delivery, but
	// a relay that keeps the dedicated session for ~5 s at a time delivers one
	// way only, and a carried-over round then missed its start (back to menu).
	const auto inband = SendTekkenInbandControl(route, bytes, size);
	std::lock_guard<std::mutex> lock(tekkenRelayControl.mutex);
	auto dedicated = TekkenRollbackControlSend::Unavailable;
	if (OpenTekkenRollbackControl(token, route) && tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route)) {
		const auto status = tekkenRelayControl.channel->Send(bytes, size);
		dedicated = status == GGPORollback::RelayControlChannel::SendResult::Sent ? TekkenRollbackControlSend::Sent :
			status == GGPORollback::RelayControlChannel::SendResult::WouldBlock ? TekkenRollbackControlSend::WouldBlock : TekkenRollbackControlSend::Unavailable;
	}
	if (inband == TekkenRollbackControlSend::Sent || dedicated == TekkenRollbackControlSend::Sent) return TekkenRollbackControlSend::Sent;
	if (inband == TekkenRollbackControlSend::WouldBlock || dedicated == TekkenRollbackControlSend::WouldBlock) return TekkenRollbackControlSend::WouldBlock;
	return TekkenRollbackControlSend::Unavailable;
}
void __NetAdhocAnswerTekkenRoundSync(uint64_t token, u32 *answered) {
	Tekken6Rollback::OnlineInbox::Route route;
	if (!answered || !tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route)) return;
	void *receiver = TekkenInbandSession(route);
	if (!receiver) return;
	const auto peer = TekkenControlPeer(route);
	const int receivePort = static_cast<const pdp_session *>(receiver)->pdp_port;
	u32 seen = 0;
	for (int index = 0; index < 256; ++index) {
		std::array<u8, 256> bytes;
		Tekken6Rollback::OnlineInbox::MAC from{};
		int port = 0, length = (int)bytes.size();
		const int status = aemu_post_office_pdp_peek_at(receiver, index, reinterpret_cast<char *>(from.data()), &port, reinterpret_cast<char *>(bytes.data()), &length);
		if (status == AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC) continue;
		if (status != AEMU_POSTOFFICE_CLIENT_OK) return;
		if (from != peer) continue;
		for (u16 number : Tekken6Rollback::RoundSyncPacket::ReadyNumbers(bytes.data(), (size_t)length)) {
			if (++seen <= *answered) continue;
			// Both games send from the same port, so answer from ours. The message stays
			// queued: the game still reads it, and answers again, when it goes on.
			for (const AdhocSocket *socket : adhocSockets) {
				if (!socket || socket->type != SOCK_PDP || !socket->postofficeHandle) continue;
				const auto *sender = static_cast<const pdp_session *>(socket->postofficeHandle);
				if (sender->pdp_port != port || sender->dead || sender->abort || sender->sending) continue;
				const auto answer = Tekken6Rollback::RoundSyncPacket::AnswerTo(number);
				if (pdp_send_ex(socket->postofficeHandle, reinterpret_cast<const char *>(peer.data()), receivePort,
						reinterpret_cast<const char *>(answer.data()), (int)answer.size(), true, true) != AEMU_POSTOFFICE_CLIENT_OK) return;
				*answered = seen;
				break;
			}
			if (*answered != seen) return;  // Could not be sent now: try the same one again.
		}
	}
}
bool __NetAdhocPopTekkenRollbackControl(uint64_t token, Tekken6Rollback::OnlineInbox::ControlPacket *out) {
	if (!out) return false;
	const u64 epoch = pdpCheckpointEpoch.load();
	Tekken6Rollback::OnlineInbox::Route route;
	if (!tekkenInputInbox.RouteForSend(token, epoch, &route)) return false;
	if (void *handle = TekkenInbandSession(route)) {
		if (DivertTekkenInbandControl(handle) == InbandHead::Native) TakeQueuedTekkenInbandControl(handle);
	}
	{
		const auto peer = TekkenControlPeer(route);
		std::lock_guard<std::mutex> lock(tekkenInbandControl.mutex);
		while (!tekkenInbandControl.queue.empty()) {
			const auto entry = tekkenInbandControl.queue.front();
			const size_t length = tekkenInbandControl.sizes.front();
			tekkenInbandControl.queue.pop_front(); tekkenInbandControl.sizes.pop_front();
			const uint8_t *body = nullptr; size_t bodySize = 0;
			if (entry.first != peer || !Tekken6Rollback::RelayControlDatagram::Decode(route.ControlRoom(), route.ControlEpoch(),
				entry.second.data(), length, &body, &bodySize) || bodySize > out->bytes.size()) {
				++tekkenInbandControl.rejected;  // Stale scope or another opponent.
				continue;
			}
			Tekken6Rollback::OnlineInbox::ControlPacket result;
			std::copy_n(body, bodySize, result.bytes.begin()); result.size = bodySize;
			result.receivedUs = (uint64_t)(time_now_d() * 1000000.0);
			*out = result;
			return true;
		}
	}
	std::lock_guard<std::mutex> lock(tekkenRelayControl.mutex);
	if (!OpenTekkenRollbackControl(token, route)) return false;
	Tekken6Rollback::OnlineInbox::ControlPacket result;
	if (tekkenRelayControl.channel->Receive(&result.bytes, &result.size) != GGPORollback::RelayControlChannel::ReceiveResult::Packet) return false;
	if (!tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route)) return false;
	result.receivedUs = (uint64_t)(time_now_d() * 1000000.0);
	*out = result;
	return true;
}

static void handle_relay_connect_failure() {
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	if (!trackingRelayFailure) {
		trackingRelayFailure = true;
		relayLastFailure = std::chrono::steady_clock::now();
	}
	int been_failing_since_sec = (std::chrono::steady_clock::now() - relayLastFailure) / std::chrono::seconds(1);
	if (been_failing_since_sec < RELAY_FAILURE_DISABLE_THRESHOLD_SEC) {
		g_OSD.Show(OSDType::MESSAGE_ERROR, g_Config.bEnableTekken6Rollback && tekkenRoomChatGame.load(std::memory_order_relaxed) ?
			std::string(n->T("Failed connecting to relay server")) + "\nRollback needs the relay (port 27313). On LAN/VPN the host needs \"Enable built-in ad hoc server\" ON." :
			std::string(n->T("Failed connecting to relay server")), 4.0f, "relay_status");
	} else {
		g_OSD.Show(OSDType::MESSAGE_ERROR, ApplySafeSubstitutions(n->T("Failed connecting to relay server for %1 seconds, relay disabled"), RELAY_FAILURE_DISABLE_THRESHOLD_SEC), 10.0f, "relay_status");
		relayDisabled = true;
	}
}

static void handle_relay_connect_success() {
	auto n = GetI18NCategory(I18NCat::NETWORKING);
	if (trackingRelayFailure) {
		g_OSD.Show(OSDType::MESSAGE_SUCCESS, n->T("Connection to relay has recovered"), 2.0f, "relay_status");
	}
	if (relayFirstConnect) {
		g_OSD.Show(OSDType::MESSAGE_SUCCESS, n->T("Connected to relay"), 2.0f, "relay_status");
		relayFirstConnect = false;
	}
	trackingRelayFailure = false;
}

bool __NetAdhocArmTekkenRoundWire(uint64_t token, const Tekken6Rollback::RoundInputDatagram::Session &session, u32 epoch) {
	if (!Core_IsExecutionBoundary() || pdpEffects || !serverHasRelay ||
		!Tekken6Rollback::OwnsAgreedRoundReset(token, session, epoch) ||
		!epoch || session == Tekken6Rollback::RoundInputDatagram::Session{}) return false;
	Tekken6Rollback::OnlineInbox::Route route;
	if (!tekkenInputInbox.RouteForSend(token, pdpCheckpointEpoch.load(), &route) ||
		epoch != route.ControlEpoch() + 1 || !epoch) return false;
	tekkenRoundWire = {};
	tekkenRoundWire.transportEpoch = pdpCheckpointEpoch.load(); tekkenRoundWire.token = token;
	tekkenRoundWire.session = session; tekkenRoundWire.peer = route.peer;
	tekkenRoundWire.epoch = epoch; tekkenRoundWire.socket = route.socket;
	roundWirePeerMac.store(PackMac(route.peer.data())); roundWirePeerEpoch.store(tekkenRoundWire.transportEpoch);
	return true;
}
bool __NetAdhocActivateTekkenRoundWire(uint64_t token) {
	if (!Core_IsExecutionBoundary() || !tekkenRoundWire.Live() ||
		tekkenRoundWire.token != token || tekkenRoundWire.receiveEnabled) return false;
	tekkenRoundWire.receiveEnabled = true; return true;
}
std::array<u64, 4> __NetAdhocTekkenRoundWireStats() {
	return {tekkenRoundWire.Live() ? tekkenRoundWire.epoch : 0,
		tekkenRoundWire.sent, tekkenRoundWire.received, tekkenRoundWire.discarded};
}
TekkenRoundWireIngressDiagnostics __NetAdhocTekkenRoundWireIngressDiagnostics() {
	auto diagnostics = tekkenRoundWire.ingress;
	diagnostics.liveEpoch = tekkenRoundWire.Live() ? tekkenRoundWire.epoch : 0;
	diagnostics.selectedSocket = tekkenRoundWire.socket;
	return diagnostics;
}

std::vector<std::array<s64, 16>> __NetAdhocTekkenRelaySocketDiagnostics() {
	std::vector<std::array<s64, 16>> rows;
	for (int i = 0; i < MAX_SOCKET; ++i) {
		const auto *socket = adhocSockets[i];
		if (!socket || socket->type != SOCK_PDP) continue;
		const auto *session = RelaySessionInfo(socket);
		if (!session) continue;
		s64 availableBytes = -1;
		if (session->sock >= 0 && !session->dead && !session->abort) {
#if PPSSPP_PLATFORM(WINDOWS)
			u_long available = 0;
			if (!ioctlsocket(session->sock, FIONREAD, &available)) availableBytes = available;
#else
			int available = 0;
			if (!ioctl(session->sock, FIONREAD, &available)) availableBytes = available;
#endif
		}
		s64 frontPayloadBytes = -1;
		const int capacity = sizeof(session->recv_ring_buf);
		if (session->recv_ring_buf_start >= 0 && session->recv_ring_buf_start < capacity &&
			session->recv_ring_buf_used >= (int)sizeof(aemu_postoffice_pdp) && session->recv_ring_buf_used <= capacity) {
			aemu_postoffice_pdp header{};
			for (size_t j = 0; j < sizeof(header); ++j)
				reinterpret_cast<char *>(&header)[j] = session->recv_ring_buf[(session->recv_ring_buf_start + j) % capacity];
			frontPayloadBytes = header.size;
		}
		rows.push_back({i + 1, tekkenRoundWire.socket == i + 1 ? 1 : 0,
			OwnedRelaySenderValid(ownedRelaySender, i) ? 1 : 0, session->sock, (u16)session->pdp_port,
			session->dead ? 1 : 0, session->abort ? 1 : 0, session->sending ? 1 : 0, session->recving ? 1 : 0,
			session->recv_ring_buf_start, session->recv_ring_buf_used, session->buffered_data,
			session->bytes_till_next_header, session->last_block_size, availableBytes, frontPayloadBytes});
	}
	return rows;
}

std::vector<std::array<s64, 16>> __NetAdhocTekkenRelayTCPDiagnostics() {
	std::vector<std::array<s64, 16>> rows;
	for (int i = 0; i < MAX_SOCKET; ++i) {
		const auto *socket = adhocSockets[i];
		if (!socket || socket->type != SOCK_PDP) continue;
		const auto *session = RelaySessionInfo(socket);
		if (!session) continue;
		std::array<s64, 16> row;
		row.fill(-1);
		row[0] = i + 1; row[1] = session->sock;
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(LINUX)
		if (session->sock >= 0 && !session->dead && !session->abort) {
			tcp_info info{};
			socklen_t size = sizeof(info);
			if (!getsockopt(session->sock, IPPROTO_TCP, TCP_INFO, &info, &size)) {
				row[2] = size;
				if (size >= offsetof(tcp_info, tcpi_total_retrans) + sizeof(info.tcpi_total_retrans)) {
					row[3] = info.tcpi_state; row[4] = info.tcpi_unacked;
					row[5] = info.tcpi_lost; row[6] = info.tcpi_retrans;
					row[7] = info.tcpi_total_retrans; row[8] = info.tcpi_rtt;
					row[9] = info.tcpi_last_data_sent; row[10] = info.tcpi_last_data_recv;
					row[11] = info.tcpi_last_ack_recv;
				}
#if PPSSPP_PLATFORM(ANDROID)
				// Older kernels may return only the original TCP_INFO prefix.
				if (size >= offsetof(tcp_info, tcpi_bytes_received) + sizeof(info.tcpi_bytes_received)) {
					row[13] = info.tcpi_bytes_acked; row[14] = info.tcpi_bytes_received;
				}
				if (size >= offsetof(tcp_info, tcpi_notsent_bytes) + sizeof(info.tcpi_notsent_bytes))
					row[15] = info.tcpi_notsent_bytes;
#endif
			} else {
				row[2] = -2;
			}
#ifdef TIOCOUTQ
			int queued = 0;
			if (!ioctl(session->sock, TIOCOUTQ, &queued)) row[12] = queued;
#endif
		}
#endif
		rows.push_back(row);
	}
	return rows;
}

// v1.0.4 crowded Battle Lobby. The relay closes a session once ~500 KB waits
// for it, and in a full lobby every player sends to every other several times
// a second. The game reads relay data only through its own receive calls, so
// while it is busy (or reads slower than a crowded lobby sends) the data piled
// up on the relay until it dropped us. This thread keeps every relay session
// read into the client buffer; a full buffer drops the oldest queued lobby
// datagrams instead (see aemu_post_office_pdp_pump). It also writes
// tekken6-relay-lobby.json so a crowded-lobby test shows what happened.
struct RelayPumpEvent {
	double atSeconds;
	std::string time;
	u16 port;
	std::string what;
};
static std::thread relayPumpThread;
static std::atomic<bool> relayPumpRunning{false};
static std::mutex relayPumpStartMutex;

static std::atomic<int> netSimDelayMs{0};

int __NetAdhocNetSimDelayMs() {
	return netSimDelayMs.load();
}

static std::string RelayPumpClock() {
	const time_t now = time(nullptr);
	struct tm local{};
#ifdef _WIN32
	localtime_s(&local, &now);
#else
	localtime_r(&now, &local);
#endif
	char text[32];
	strftime(text, sizeof(text), "%Y-%m-%d %H:%M:%S", &local);
	return text;
}

static void RelayPumpLoop() {
	SetCurrentThreadName("RelayPump");
	// Writing tekken6-relay-lobby.json goes through Android scoped storage
	// (JNI) when the memory stick is a content URI; an unattached thread aborts
	// in getEnv() (v1.0.5 test crash on entering the Battle Lobby, 2026-11-11).
	AndroidJNIThreadContext jniContext;
	struct Seen { bool live = false; struct aemu_post_office_pdp_stats stats{}; };
	std::vector<Seen> seen(NUM_PDP_SESSIONS);
	std::deque<RelayPumpEvent> events;
	const double started = time_now_d();
	double nextReport = started + 5.0;
	u64 pumpCalls = 0, lockBusy = 0;
	bool wroteIdle = false;
	int simDelay = -1, simLoss = -1;
	while (relayPumpRunning.load()) {
		const int pumped = aemu_post_office_pdp_pump();
		aemu_post_office_netsim_tick();
		++pumpCalls;
		if (pumped < 0) ++lockBusy;
		const double now = time_now_d();
		{
			// Network test simulator (off unless ppsspp.ini sets NetSim*).
			const int base = std::clamp(g_Config.iNetSimBaseMs, 0, 2000);
			const int spike = std::clamp(g_Config.iNetSimSpikeMs, 0, 2000);
			const int period = std::max(1, g_Config.iNetSimPeriodSeconds);
			const int spikeSeconds = std::clamp(g_Config.iNetSimSpikeSeconds, 0, period);
			const bool inSpike = spike > 0 && fmod(now - started, (double)period) < spikeSeconds;
			const int delay = base + (inSpike ? spike : 0);
			const int loss = std::clamp(g_Config.iNetSimLossPermille, 0, 1000);
			if (delay != simDelay || loss != simLoss) {
				aemu_post_office_set_send_netsim(delay, loss);
				if (simDelay >= 0 || delay != 0 || loss != 0) {
					NOTICE_LOG(Log::sceNet, "Network test simulator: send delay %d ms, resend %d per mille", delay, loss);
					events.push_back({now - started, RelayPumpClock(), 0, StringFromFormat("network test simulator: send delay %d ms, resend %d per mille", delay, loss)});
					while (events.size() > 64) events.pop_front();
				}
				simDelay = delay;
				simLoss = loss;
				netSimDelayMs.store(delay);
			}
		}
		if (now >= nextReport) {
			nextReport = now + 5.0;
			auto addEvent = [&](u16 port, std::string what) {
				NOTICE_LOG(Log::sceNet, "Relay lobby: port %u %s", (unsigned)port, what.c_str());
				events.push_back({now - started, RelayPumpClock(), port, std::move(what)});
				while (events.size() > 64) events.pop_front();
			};
			json::JsonWriter j;
			j.begin();
			j.writeString("app", ROLLBACK_APP_NAME " " ROLLBACK_APP_VERSION);
			j.writeString("time", RelayPumpClock());
			j.writeFloat("uptimeSeconds", now - started);
			j.writeUint("pumpCalls", (u32)pumpCalls);
			j.writeUint("lockBusy", (u32)lockBusy);
			j.writeUint("revives", aemu_post_office_pdp_revives());
			int live = 0;
			j.pushArray("sessions");
			for (int i = 0; i < NUM_PDP_SESSIONS; ++i) {
				struct aemu_post_office_pdp_stats stats{};
				const bool isLive = aemu_post_office_pdp_stats_at(i, &stats);
				Seen &before = seen[i];
				if (isLive) {
					++live;
					if (!before.live) {
						addEvent(stats.port, "opened");
					} else {
						if (stats.dropped_datagrams > before.stats.dropped_datagrams)
							addEvent(stats.port, StringFromFormat("buffer full: dropped %u old lobby datagrams (%u bytes) in 5 s",
								stats.dropped_datagrams - before.stats.dropped_datagrams, stats.dropped_bytes - before.stats.dropped_bytes));
						if (stats.failures > before.stats.failures)
							addEvent(stats.port, StringFromFormat("relay connection closed or broke (%u so far)", stats.failures));
						if (stats.dead && !before.stats.dead)
							addEvent(stats.port, "session ended");
					}
					j.pushDict();
					j.writeInt("slot", i);
					j.writeUint("port", stats.port);
					j.writeBool("dead", stats.dead);
					j.writeInt("queuedBytes", stats.queued_bytes);
					j.writeInt("peakQueuedBytes", stats.peak_queued_bytes);
					j.writeInt("limitBytes", stats.limit_bytes);
					j.writeUint("droppedDatagrams", stats.dropped_datagrams);
					j.writeUint("droppedBytes", stats.dropped_bytes);
					j.writeUint("receivedBytes", stats.received_bytes);
					j.writeUint("pumpedBytes", stats.pumped_bytes);
					j.writeUint("failures", stats.failures);
					j.pop();
				} else if (before.live) {
					addEvent(before.stats.port, "closed by the game");
				}
				before.live = isLive;
				if (isLive) before.stats = stats;
			}
			j.pop();
			j.writeInt("liveSessions", live);
			j.pushArray("events");
			for (const auto &event : events) {
				j.pushDict();
				j.writeString("time", event.time);
				j.writeFloat("atSeconds", event.atSeconds);
				j.writeUint("port", event.port);
				j.writeString("what", event.what);
				j.pop();
			}
			j.pop();
			j.end();
			// Only while relay sessions exist, plus once after the last closes.
			if (live > 0 || !wroteIdle) {
				File::WriteStringToFile(true, j.str(), GetSysDirectory(DIRECTORY_SYSTEM) / "tekken6-relay-lobby.json");
				wroteIdle = live == 0;
			}
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	}
}

static void StartRelayPump() {
	std::lock_guard<std::mutex> guard(relayPumpStartMutex);
	if (relayPumpRunning.load()) return;
	if (relayPumpThread.joinable()) relayPumpThread.join();
	// T6RC host controls (rollback round agreement, chat) are never dropped.
	static const char keepMagic[4] = {'T', '6', 'R', 'C'};
	aemu_post_office_set_pdp_keep_magic(keepMagic);
	relayPumpRunning.store(true);
	relayPumpThread = std::thread(RelayPumpLoop);
}

// v1.0.7 (2026-12-21): PPSSPP v2.0's relay over UDP (ENet), settings
// "Connect to adhoc server using UDP (ENet) instead of TCP" and "Reliable
// datagram packet delivery on packet relay in UDP mode". Match datagrams (PDP)
// and the lobby (proAdhoc.cpp) use it; PTP stays on TCP. A relay without ENet
// falls back to TCP (postoffice.c); the lobby does not, like PPSSPP v2.0.
// ENet needs servicing about every millisecond, on its own thread, which the
// relay and the lobby share: it runs while either holds it.
static std::mutex enetUsersMutex;
static int enetUsers = 0;
static std::thread enetPumpThread;
static std::atomic<bool> enetPumping{false};
bool __NetAdhocAcquireEnet() {
	std::lock_guard<std::mutex> guard(enetUsersMutex);
	if (enetUsers > 0) {
		++enetUsers;
		return true;
	}
	if (aemu_post_office_enable_enet(true) != 0) return false;
	enetUsers = 1;
	enetPumping.store(true);
	enetPumpThread = std::thread([] {
		SetCurrentThreadName("RelayEnet");
		while (enetPumping.load()) {
			const double begin = time_now_d();
			const int status = aemu_post_office_pump_enet();
			if (status == -1) {
				ERROR_LOG(Log::sceNet, "UDP (ENet) pumping failed");
				return;
			}
			if (status == 1) {
				const double spent = time_now_d() - begin;
				if (spent < 0.001) {
#ifdef _WIN32
					// sleep_us(0..999) divides by 1000 -> Sleep(0) on Windows, spinning 100% CPU
					// and starving enet_mutex/drain_mutex. Sleep 1 ms (TimeInit sets 1 ms period).
					sleep_ms(1, "relay enet pump");
#else
					sleep_us((int)((0.001 - spent) * 1000000.0), "relay enet pump");
#endif
				}
			}
		}
	});
	return true;
}
void __NetAdhocReleaseEnet() {
	std::lock_guard<std::mutex> guard(enetUsersMutex);
	if (enetUsers <= 0 || --enetUsers > 0) return;
	enetPumping.store(false);
	if (enetPumpThread.joinable()) enetPumpThread.join();
	// One more pump so closed sessions send their disconnect to the server.
	aemu_post_office_pump_enet();
	aemu_post_office_enable_enet(false);
}

static bool relayUseUdp = false, relayEnetReliable = true, relayHoldsEnet = false;
static void StartRelayEnet() {
	relayUseUdp = g_Config.bAdhocUseUdp;
	relayEnetReliable = g_Config.bAdhocRelayModeEnetPdpReliable;
	if (!relayUseUdp || relayHoldsEnet) return;
	if (!__NetAdhocAcquireEnet()) {
		ERROR_LOG(Log::sceNet, "Relay: could not start UDP (ENet), using TCP");
		relayUseUdp = false;
		return;
	}
	relayHoldsEnet = true;
	INFO_LOG(Log::sceNet, "Relay: UDP (ENet) enabled, reliable datagrams %s", relayEnetReliable ? "on" : "off");
}
static void StopRelayEnet() {
	if (!relayHoldsEnet) return;
	relayHoldsEnet = false;
	__NetAdhocReleaseEnet();
}
void __NetAdhocRelayUdpStats(bool *requested, unsigned *sessions, unsigned *fallbacks) {
	if (requested) *requested = relayUseUdp;
	if (sessions) *sessions = aemu_post_office_enet_sessions();
	if (fallbacks) *fallbacks = aemu_post_office_enet_fallbacks();
}

static void StopRelayPump() {
	std::lock_guard<std::mutex> guard(relayPumpStartMutex);
	relayPumpRunning.store(false);
	if (relayPumpThread.joinable()) relayPumpThread.join();
}

// Quitting without an emulator shutdown (or a test that only created relay
// sockets) must not leave a joinable thread behind: that ends the process.
static struct RelayPumpExitGuard {
	~RelayPumpExitGuard() { StopRelayPump(); }
} relayPumpExitGuard;

static void *pdp_postoffice_recover(int idx) {
	if (relayDisabled) {
		return NULL;
	}

	AdhocSocket *internal = adhocSockets[idx];
	if (internal->postofficeHandle != NULL) {
		return internal->postofficeHandle;
	}

	INFO_LOG(Log::sceNet, "%s: recovering pdp socket id %d", __func__, idx + 1);

	struct aemu_post_office_sock_addr addr;
	addr.addr = g_adhocServerIP.in.sin_addr.s_addr;
	addr.port = htons(AEMU_POSTOFFICE_PORT);

	SceNetEtherAddr local_mac;
	getLocalMac(&local_mac);

	int state;
	const bool owned = OwnedRelaySenderValid(ownedRelaySender, idx);
	if (!owned) __NetAdhocInvalidatePdpCheckpoints(__func__);
	else { addr = ownedRelaySender->endpoint; local_mac = ownedRelaySender->localMAC; }
	internal->postofficeHandle = pdp_create_v4_transport(&addr, (const char *)&local_mac,
		owned ? ownedRelaySender->wirePort : offset_port_simple(internal->data.pdp.lport), relayUseUdp, relayEnetReliable, &state);
	if (owned) {
		ownedSenderHandle = internal->postofficeHandle;
		const auto *session = RelaySessionInfo(internal);
		ownedSenderHostID = session ? session->identity : -1;
		if (!OwnedRelaySenderValid(ownedRelaySender, idx)) __NetAdhocInvalidatePdpCheckpoints("Owned sender replacement identity changed");
		else if (state == AEMU_POSTOFFICE_CLIENT_OK) ++ownedSenderRecoveries;
	}
	if (state != AEMU_POSTOFFICE_CLIENT_OK) {
		ERROR_LOG(Log::sceNet, "%s: failed creating pdp socket on aemu postoffice library, %d", __func__, state);
		handle_relay_connect_failure();
	} else {
		handle_relay_connect_success();
	}

	INFO_LOG(Log::sceNet, "%s: pdp recovery for id %d: %p", __func__, idx + 1, internal->postofficeHandle);
	return internal->postofficeHandle;
}

static void pdp_postoffice_retire(int idx, const char *operation) {
	AdhocSocket *socket = adhocSockets[idx];
	const u32 pc = currentMIPS ? currentMIPS->pc : 0;
	pdpRetirementRoundSocket.store(tekkenRoundWire.socket);
	pdpRetirementContext.store((u64)pc << 32 | (u64)socket->data.pdp.lport << 16 | (u32)(idx + 1));
	ERROR_LOG(Log::sceNet, "Relay PDP retired by %s: socket=%d port=%u pc=%08x roundSocket=%d epoch=%llu",
		operation, idx + 1, (unsigned)socket->data.pdp.lport, pc, tekkenRoundWire.socket, (unsigned long long)pdpCheckpointEpoch.load());
	const bool owned = OwnedRelaySenderValid(ownedRelaySender, idx);
	if (!owned) __NetAdhocInvalidatePdpCheckpoints(operation);
	pdp_delete(socket->postofficeHandle);
	socket->postofficeHandle = nullptr;
	if (owned) { ownedSenderHandle = nullptr; ownedSenderHostID = -1; ++ownedSenderRetirements; }
}

static int pdp_peek_next_size_postoffice(int idx) {
	auto *diagnostics = RoundWireIngressForSocket(idx + 1);
	if (diagnostics) ++diagnostics->peekCalls;
	if (OwnedRelaySenderValid(ownedRelaySender, idx)) {
		if (diagnostics) ++diagnostics->peekErrors;
		__NetAdhocInvalidatePdpCheckpoints("Owned transmitting socket used for receive preflight");
		return 0;
	}
	AdhocSocket *internal = adhocSockets[idx];
	void *pdp_sock = pdp_postoffice_recover(idx);
	if (pdp_sock == NULL) {
		if (diagnostics) ++diagnostics->peekHandleUnavailable;
		return 0;
	}
	const bool inband = TekkenInbandLiftEnabled();
	if (inband && DivertTekkenInbandControl(pdp_sock) == InbandHead::Empty) {
		if (diagnostics) ++diagnostics->peekWouldBlock;
		return 0;
	}
	if (tekkenRoundWire.transportEpoch) {
		const bool bound = tekkenRoundWire.Live() && tekkenRoundWire.socket == idx + 1;
		if (bound && !tekkenRoundWire.receiveEnabled) {
			if (diagnostics) ++diagnostics->peekDisabled;
			return 0;
		}
		for (int budget = 0; budget < 16; ++budget) {
			// A discard below can expose a host control at the head.
			if (inband && budget && DivertTekkenInbandControl(pdp_sock) == InbandHead::Empty) {
				if (diagnostics) ++diagnostics->peekWouldBlock;
				return 0;
			}
			std::array<u8, AEMU_POSTOFFICE_PDP_BLOCK_MAX> bytes;
			Tekken6Rollback::OnlineInbox::MAC peer{}; int port = 0, length = (int)bytes.size();
			const int status = pdp_peek_packet(pdp_sock, reinterpret_cast<char *>(peer.data()), &port,
				reinterpret_cast<char *>(bytes.data()), &length);
			if (diagnostics) {
				diagnostics->lastPeekStatus = status;
				diagnostics->lastPeekBytes = status == AEMU_POSTOFFICE_CLIENT_OK ? length : 0;
			}
			if (status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) {
				if (diagnostics) ++diagnostics->peekWouldBlock;
				return 0;
			}
			if (status != AEMU_POSTOFFICE_CLIENT_OK) {
				if (diagnostics) {
					++diagnostics->peekErrors; diagnostics->lastErrorStage = 1; diagnostics->lastErrorStatus = status;
				}
				pdp_postoffice_retire(idx, __func__); return 0;
			}
			const u8 *payload = nullptr; size_t payloadSize = 0;
			const bool envelope = Tekken6Rollback::RoundInputDatagram::IsEnvelope(bytes.data(), length);
			if (bound && peer == tekkenRoundWire.peer && envelope) {
				if (Tekken6Rollback::RoundInputDatagram::Decode(
					tekkenRoundWire.session, tekkenRoundWire.epoch, bytes.data(), length, &payload, &payloadSize)) {
					if (diagnostics) ++diagnostics->peekAccepted;
					return (int)payloadSize;
				}
				if (diagnostics) ++diagnostics->peekDecodeRejected;
			} else if (bound && envelope && diagnostics) {
				++diagnostics->peekWrongPeer;
			}
			if (!envelope && (!bound || peer != tekkenRoundWire.peer || !Tekken6Rollback::RoundInputDatagram::HasInput(bytes.data(), length))) {
				if (diagnostics) ++diagnostics->peekAccepted;
				return length;
			}
			if (!envelope && diagnostics) ++diagnostics->peekRawRejected;
			// Old raw inputs, wrong generations and foreign host envelopes cannot
			// enter the PSP parser. Bounded draining keeps native polling responsive.
			const int discardStatus = pdp_recv(pdp_sock, reinterpret_cast<char *>(peer.data()), &port, reinterpret_cast<char *>(bytes.data()), &length, true);
			if (diagnostics) diagnostics->lastDiscardStatus = discardStatus;
			if (discardStatus != AEMU_POSTOFFICE_CLIENT_OK) {
				if (diagnostics) {
					++diagnostics->discardErrors; diagnostics->lastErrorStage = 2; diagnostics->lastErrorStatus = discardStatus;
				}
				return 0;
			}
			++tekkenRoundWire.discarded;
		}
		return 0;
	}
	int peek_status = pdp_peek_next_size(pdp_sock);
	if (peek_status == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
		pdp_postoffice_retire(idx, __func__);
		return 0;
	}
	return peek_status;
}

static int pdp_recv_postoffice(int idx, SceNetEtherAddr *saddr, uint16_t *sport, void *data, int *len) {
	auto *diagnostics = RoundWireIngressForSocket(idx + 1);
	if (diagnostics) { ++diagnostics->unwrapCalls; diagnostics->lastCapacity = *len; }
	if (OwnedRelaySenderValid(ownedRelaySender, idx)) {
		if (diagnostics) ++diagnostics->unwrapErrors;
		__NetAdhocInvalidatePdpCheckpoints("Owned transmitting socket used for reception");
		return SOCKET_ERROR;
	}
	AdhocSocket *internal = adhocSockets[idx];
	void *pdp_sock = pdp_postoffice_recover(idx);
	if (pdp_sock == NULL) {
		if (diagnostics) ++diagnostics->unwrapHandleUnavailable;
		return SOCKET_ERROR;
	}

	int sport_copy = 0;
	SceNetEtherAddr saddr_copy = {0};
	int len_copy = *len;

	std::array<u8, AEMU_POSTOFFICE_PDP_BLOCK_MAX> scopedBytes;
	const bool scoped = tekkenRoundWire.Live() && tekkenRoundWire.socket == idx + 1;
	if (scoped && !tekkenRoundWire.receiveEnabled) {
		if (diagnostics) ++diagnostics->unwrapDisabled;
		return SOCKET_ERROR;
	}
	if (scoped) len_copy = (int)scopedBytes.size();
	// Host controls never reach the PSP receive or its journal.
	if (TekkenInbandLiftEnabled() && DivertTekkenInbandControl(pdp_sock) == InbandHead::Empty) {
		if (diagnostics) ++diagnostics->unwrapWouldBlock;
		return SOCKET_ERROR;
	}
	int pdp_recv_status = pdp_recv(pdp_sock, (char *)&saddr_copy, &sport_copy,
		scoped ? reinterpret_cast<char *>(scopedBytes.data()) : (char *)data, &len_copy, true);
	if (diagnostics) {
		diagnostics->lastUnwrapStatus = pdp_recv_status;
		diagnostics->lastUnwrapBytes = pdp_recv_status == AEMU_POSTOFFICE_CLIENT_OK ? len_copy : 0;
		if (pdp_recv_status != AEMU_POSTOFFICE_CLIENT_OK && pdp_recv_status != AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) {
			diagnostics->lastErrorStage = 3; diagnostics->lastErrorStatus = pdp_recv_status;
		}
	}
	if (pdp_recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
		if (diagnostics) ++diagnostics->unwrapErrors;
		handle_relay_connect_failure();
		pdp_postoffice_retire(idx, __func__);
		return SOCKET_ERROR;
	}
	if (pdp_recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) {
		if (diagnostics) ++diagnostics->unwrapWouldBlock;
		return SOCKET_ERROR;
	}
	if (pdp_recv_status == AEMU_POSTOFFICE_CLIENT_OK && DropMutedReceive(&saddr_copy)) return SOCKET_ERROR;

	if (scoped) {
		if (pdp_recv_status != AEMU_POSTOFFICE_CLIENT_OK || len_copy <= 0) {
			if (diagnostics) ++diagnostics->unwrapErrors;
			return SOCKET_ERROR;
		}
		const u8 *payload = scopedBytes.data(); size_t payloadSize = len_copy;
		if (Tekken6Rollback::RoundInputDatagram::IsEnvelope(payload, payloadSize)) {
			if (memcmp(&saddr_copy, tekkenRoundWire.peer.data(), 6)) {
				if (diagnostics) ++diagnostics->unwrapWrongPeer;
				return SOCKET_ERROR;
			}
			if (!Tekken6Rollback::RoundInputDatagram::Decode(
				tekkenRoundWire.session, tekkenRoundWire.epoch, scopedBytes.data(), len_copy, &payload, &payloadSize)) {
				if (diagnostics) ++diagnostics->unwrapDecodeRejected;
				return SOCKET_ERROR;
			}
			++tekkenRoundWire.received;
		} else if (!memcmp(&saddr_copy, tekkenRoundWire.peer.data(), 6) && Tekken6Rollback::RoundInputDatagram::HasInput(payload, payloadSize)) {
			if (diagnostics) ++diagnostics->unwrapRawRejected;
			return SOCKET_ERROR;
		}
		if (payloadSize > (size_t)*len) {  // Native size preflight used the same peeked datagram.
			if (diagnostics) ++diagnostics->oversized;
			return SOCKET_ERROR;
		}
		memcpy(data, payload, payloadSize); len_copy = (int)payloadSize;
		if (diagnostics) ++diagnostics->unwrapAccepted;
	}
	*len = len_copy;
	if (saddr != NULL) {
		*saddr = saddr_copy;
	}
	if (sport != NULL) {
		*sport = reverse_port_simple(sport_copy);
	}
	return 0;
}

static int DoBlockingPdpRecvLive(AdhocSocketRequest& req, s64& result) {
	if (tekkenRoundWire.Live()) tekkenRoundWire.ingress.lastReceiveSocket = req.id;
	if (auto *diagnostics = RoundWireIngressForSocket(req.id)) ++diagnostics->blockingRecvPolls;
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& pdpsocket = sock->data.pdp;
	if (sock->flags & ADHOC_F_ALERTRECV) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTRECV;
		return 0;
	}

	int ret;
	int sockerr;
	SceNetEtherAddr mac;
	struct sockaddr_in sin;
	socklen_t sinlen;

	sinlen = sizeof(sin);
	memset(&sin, 0, sinlen);

	if (serverHasRelay) {
		while(1) {
			int next_size = pdp_peek_next_size_postoffice(req.id - 1);
			if (next_size == 0) {
				// no next packet
				ret = SOCKET_ERROR;
				sockerr = EAGAIN;
				break;
			}
			if (next_size > *req.length) {
				if (auto *diagnostics = RoundWireIngressForSocket(req.id)) {
					++diagnostics->oversized; diagnostics->lastCapacity = *req.length;
				}
				// next is larger than current buffer
				result = SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE;
				*req.length = next_size;
				return 0;
			}
			ret = pdp_recv_postoffice(req.id - 1, req.remoteMAC, req.remotePort, req.buffer, req.length);
			if (ret == 0) {
				// we got data into the request
				result = 0;
				return 0;
			}
			ret = SOCKET_ERROR;
			sockerr = EAGAIN;
			break;
		}
	} else {
		// On Windows: MSG_TRUNC are not supported on recvfrom (socket error WSAEOPNOTSUPP), so we use dummy buffer as an alternative
		ret = recvfrom(pdpsocket.id, dummyPeekBuf64k, dummyPeekBuf64kSize, MSG_PEEK | MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
		sockerr = socket_errno;
	}

	// Discard packets from IP that can't be translated into MAC address to prevent confusing the game, since the sender MAC won't be updated and may contains invalid/undefined value.
	// TODO: In order to discard packets from unresolvable IP (can't be translated into player's MAC) properly, we'll need to manage the socket buffer ourself,
	//       by reading the whole available data, separates each datagram and discard unresolvable one, so we can calculate the correct number of available data to recv on GetPdpStat too.
	//       We may also need to implement encryption (or a simple checksum will do) in order to validate the packet to findout whether it came from PPSSPP or a different App that may be sending/broadcasting data to the same port being used by a game
	//       (in case the IP was resolvable but came from a different App, which will need to be discarded too)
	if (ret != SOCKET_ERROR && !resolveIP(sin.sin_addr.s_addr, &mac)) {
		// Remove the packet from socket buffer
		sinlen = sizeof(sin);
		memset(&sin, 0, sinlen);
		recvfrom(pdpsocket.id, dummyPeekBuf64k, dummyPeekBuf64kSize, MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
		// Try again later, until timeout reached
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout != 0 && now - req.startTime > req.timeout) {
			result = SCE_NET_ADHOC_ERROR_TIMEOUT;
			DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i]: Discard Timeout", req.id);
			return 0;
		}
		else
			return -1;
	}

	// At this point we assumed that the packet is a valid PPSSPP packet
	if (ret > 0 && *req.length > 0)
		memcpy(req.buffer, dummyPeekBuf64k, std::min(ret, *req.length));

	// Note: UDP must not be received partially, otherwise leftover data in socket's buffer will be discarded
	if (ret >= 0 && ret <= *req.length) {
		sinlen = sizeof(sin);
        memset(&sin, 0, sinlen);
		{
			// Kernel write into PSP RAM: must not race a rollback checkpoint.
			RollbackWriteTracker::HostWriteScope hostWrite(req.buffer, (size_t)std::max(0, *req.length));
			ret = recvfrom(pdpsocket.id, (char*)req.buffer, std::max(0, *req.length), MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
		}
		// UDP can also receives 0 data, while on TCP receiving 0 data = connection gracefully closed, but not sure whether PDP can send/recv 0 data or not tho
		*req.length = 0;
		if (ret >= 0) {
			DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Received %u bytes from %s:%u\n", req.id, getLocalPort(pdpsocket.id), ret, ip2str(sin.sin_addr).c_str(), ntohs(sin.sin_port));

			// Find Peer MAC
			if (resolveIP(sin.sin_addr.s_addr, &mac)) {
				// Provide Sender Information
				*req.remoteMAC = mac;
				*req.remotePort = ntohs(sin.sin_port) - portOffset;

				// Save Length
				*req.length = ret;

				// Update last recv timestamp
				peerlock.lock();
				auto peer = findFriend(&mac);
				if (peer != NULL) peer->last_recv = CoreTiming::GetGlobalTimeUsScaled();
				peerlock.unlock();
			}
			// Unknown Peer
			else {
				*req.length = ret;
				*req.remotePort = ntohs(sin.sin_port) - portOffset;

				WARN_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Received %i bytes from Unknown Peer %s:%u", req.id, getLocalPort(pdpsocket.id), ret, ip2str(sin.sin_addr).c_str(), ntohs(sin.sin_port));
			}
		}
		result = 0;
	}
	// On Windows: recvfrom on UDP can get error WSAECONNRESET when previous sendto's destination is unreachable (or destination port is not bound yet), may need to disable SIO_UDP_CONNRESET error
	else if (sockerr == EAGAIN || sockerr == EWOULDBLOCK || sockerr == ECONNRESET) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout == 0 || now - req.startTime <= req.timeout) {
			// Try again later
			return -1;
		}
		else
			result = SCE_NET_ADHOC_ERROR_TIMEOUT;
	}
	// Returning required buffer size when available data in recv buffer is larger than provided buffer size
	else if (ret > *req.length) {
		WARN_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Peeked %u/%u bytes from %s:%u\n", req.id, getLocalPort(pdpsocket.id), ret, *req.length, ip2str(sin.sin_addr).c_str(), ntohs(sin.sin_port));
		*req.length = ret;

		// Find Peer MAC
		if (resolveIP(sin.sin_addr.s_addr, &mac)) {
			// Provide Sender Information
			*req.remoteMAC = mac;
			*req.remotePort = ntohs(sin.sin_port) - portOffset;

			// FIXME: Do we need to update last recv timestamp? eventhough data hasn't been retrieved yet (ie. peeked)
			peerlock.lock();
			auto peer = findFriend(&mac);
			if (peer != NULL) peer->last_recv = CoreTiming::GetGlobalTimeUsScaled();
			peerlock.unlock();
		}
		result = SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE;
	}
	// FIXME: Blocking operation with infinite timeout(0) should never get a TIMEOUT error, right? May be we should return INVALID_ARG instead if it was infinite timeout (0)?
	else
		result = SCE_NET_ADHOC_ERROR_TIMEOUT; // SCE_NET_ADHOC_ERROR_INVALID_ARG; // SCE_NET_ADHOC_ERROR_DISCONNECTED

	if (ret == SOCKET_ERROR)
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i]: Socket Error (%i)", req.id, sockerr);

	return 0;
}

static void PinOwnedRelaySender(int idx, const SceNetEtherAddr &peer, u16 destinationPort) {
	// Roles must be witnessed before the effect baseline. Never weaken an old
	// strict checkpoint because a later SEND happens to fail.
	if (ownedRelaySender || pdpEffects || !serverHasRelay || !g_Config.bEnableTekken6Rollback) return;
	const auto inbox = tekkenInputInbox.Status(pdpCheckpointEpoch.load());
	Tekken6Rollback::OnlineInbox::Route route;
	if (!tekkenInputInbox.RouteForSend(inbox.token, pdpCheckpointEpoch.load(), &route) || route.socket < 1 || route.socket > MAX_SOCKET || route.socket == idx + 1 ||
		memcmp(&peer, route.peer.data(), sizeof(peer)) ||
		!OwnsRelaySender(inbox.token, route.socket)) return;
	const auto *sender = adhocSockets[idx], *receiver = adhocSockets[route.socket - 1];
	int txFD = -1, rxFD = -1;
	if (!sender || !receiver || sender->type != SOCK_PDP || receiver->type != SOCK_PDP ||
		sender->data.pdp.lport != route.port || destinationPort != receiver->data.pdp.lport ||
		!PdpRelayTransportID(sender, &txFD) || !PdpRelayTransportID(receiver, &rxFD)) return;
	const auto *session = RelaySessionInfo(sender);
	const auto *receiverSession = RelaySessionInfo(receiver);
	aemu_post_office_sock_addr txEndpoint, rxEndpoint;
	// txFD/rxFD are stable session identities; query the live sockets.
	if (!session || !receiverSession || memcmp(session->pdp_mac, &sender->data.pdp.laddr, sizeof(SceNetEtherAddr)) ||
		(u16)session->pdp_port != offset_port_simple(sender->data.pdp.lport) ||
		!RelayEndpoint(session->sock, &txEndpoint) || !RelayEndpoint(receiverSession->sock, &rxEndpoint) ||
		txEndpoint.addr != rxEndpoint.addr || txEndpoint.port != rxEndpoint.port) return;
	auto pin = std::make_shared<OwnedRelaySenderPin>();
	pin->token = inbox.token; pin->route = route; pin->sender = idx + 1;
	pin->senderIdentity = (uintptr_t)sender; pin->senderHostID = sender->data.pdp.id;
	pin->receiverIdentity = (uintptr_t)receiver; pin->receiverHandle = (uintptr_t)receiver->postofficeHandle; pin->receiverHostID = rxFD;
	pin->receiverSocketID = receiver->data.pdp.id; pin->receiverPort = receiver->data.pdp.lport; pin->receiverMAC = receiver->data.pdp.laddr;
	pin->localMAC = sender->data.pdp.laddr; pin->localPort = sender->data.pdp.lport; pin->wirePort = (u16)session->pdp_port;
	pin->endpoint = txEndpoint; pin->offset = portOffset; pin->controlSocket = AdhocServerLinkId(); pin->group = parameter.group_name;
	ownedSenderHandle = sender->postofficeHandle; ownedSenderHostID = txFD; ownedRelaySender = std::move(pin);
}
static void PrepareOwnedRelaySender() {
	if (ownedRelaySender || pdpEffects || !tekkenInputInbox.MightBeActive()) return;
	for (int i = 0; i < MAX_SOCKET; ++i) {
		const auto &witness = nativeSenderWitness[i];
		int fd = -1;
		if (witness.epoch == pdpCheckpointEpoch.load() && adhocSockets[i] && (uintptr_t)adhocSockets[i] == witness.socket &&
			PdpRelayTransportID(adhocSockets[i], &fd) && fd == witness.hostFD)
			PinOwnedRelaySender(i, witness.peer, witness.destination);
		if (ownedRelaySender) break;
	}
}
static int pdp_send_postoffice(int idx, const SceNetEtherAddr *daddr, uint16_t dport, const void *data, int len) {
	SceNetEtherAddr fixed_daddr = *daddr;
	fixGameMac(&fixed_daddr);
	if (__NetAdhocRollbackPeerMuted(reinterpret_cast<const uint8_t *>(&fixed_daddr))) {
		mutedPeerSendDrops.fetch_add(1);
		return 0;  // Ended rollback match: the opponent hears nothing.
	}
	const bool ownedSend = OwnedRelaySenderValid(ownedRelaySender, idx);
	const bool toOpponent = ownedSend && !memcmp(&fixed_daddr, ownedRelaySender->route.peer.data(), sizeof(fixed_daddr));
	if (ownedSend && !toOpponent) {
		// Another lobby player, not the opponent. The plain Tekken 6 ISO keeps
		// sending 28-byte status packets to the other players in a public Battle
		// Lobby during a fight (2026-11-12 14:09: every round fell back to the
		// game's own netcode at each such send). It is one more datagram on the
		// same relay session, recorded once by the PDP effect journal and never
		// resent by a replay, so it does not change the owned route.
		ownedSenderOtherPlayerSends.fetch_add(1, std::memory_order_relaxed);
	} else if (ownedSend && dport != ownedRelaySender->receiverPort) {
		// Say exactly where the game sent (v1.0.5: both players' matches stopped
		// at the same frame with only this reason). Kept in a static buffer: the
		// invalidation reason is stored as a pointer and read by the round report.
		static char detail[320];
		SceNetEtherAddr pinned; memcpy(&pinned, ownedRelaySender->route.peer.data(), sizeof(pinned));
		const u8 *head = static_cast<const u8 *>(data);
		char headHex[3 * 8 + 1] = "";
		for (int i = 0; i < 8 && head && i < len; ++i) snprintf(headHex + 3 * i, 4, "%02X ", head[i]);
		const bool broadcast = !memcmp(&fixed_daddr, "\xFF\xFF\xFF\xFF\xFF\xFF", 6);
		snprintf(detail, sizeof(detail),
			"Owned native sender destination changed: socket %d pinned %s port %u, sent to %s%s port %u, %d bytes, head %s",
			idx + 1, mac2str(&pinned).c_str(), (unsigned)ownedRelaySender->receiverPort, mac2str(&fixed_daddr).c_str(),
			broadcast ? " (broadcast)" : "", (unsigned)dport, len, headHex);
		ERROR_LOG(Log::sceNet, "%s", detail);
		__NetAdhocInvalidatePdpCheckpoints(detail);
		return SOCKET_ERROR;
	}
	AdhocSocket *internal = adhocSockets[idx];
	void *pdp_sock = pdp_postoffice_recover(idx);
	if (pdp_sock == NULL) {
		return SOCKET_ERROR;
	}

	PinOwnedRelaySender(idx, fixed_daddr, dport);

	// Diagnosis: how far into the emulated frame the game sent a live (not replayed) input.
	if (len > 0 && g_Config.bEnableTekken6Rollback && !Tekken6Rollback::CoreExperimentReplaying() &&
		Tekken6Rollback::RoundInputDatagram::HasInput(static_cast<const u8 *>(data), len)) {
		const double start = __DisplayRollbackFrameStart(), now = time_now_d();
		if (start > 0.0 && now >= start && now - start < 0.25) {
			const u64 us = (u64)((now - start) * 1000000.0);
			inputSendCount.fetch_add(1, std::memory_order_relaxed);
			inputSendSumUs.fetch_add(us, std::memory_order_relaxed);
			u64 prev = inputSendMaxUs.load(std::memory_order_relaxed);
			while (us > prev && !inputSendMaxUs.compare_exchange_weak(prev, us, std::memory_order_relaxed)) {}
		}
	}

	Tekken6Rollback::RoundInputDatagram::Bytes scopedBytes;
	size_t scopedSize = 0;
	const bool hasTekkenInput = len > 0 && g_Config.bEnableTekken6Rollback &&
		Tekken6Rollback::RoundInputDatagram::HasInput(static_cast<const u8 *>(data), len);
	// An input that already left this device is never sent again with other content.
	std::array<u8, Tekken6Rollback::RoundInputDatagram::MAX_PAYLOAD> pinnedInputs;
	if (hasTekkenInput) {
		memcpy(pinnedInputs.data(), data, len);  // HasInput bounds len to MAX_PAYLOAD.
		if (Tekken6Rollback::PinOutgoingInputs(pinnedInputs.data(), (size_t)len)) data = pinnedInputs.data();
	}
	if (hasTekkenInput && g_Config.iRollbackTransport == 0) {
		Tekken6Rollback::UdpP2P::Global().MirrorInput(static_cast<const u8 *>(data), (size_t)len);
	}
	if (hasTekkenInput && !Tekken6Rollback::CoreExperimentReplaying()) {
		const double start = __DisplayRollbackFrameStart();
		const double now = time_now_d();
		if (start > 0.0 && now >= start && now - start < 0.25) {
			const u64 us = (u64)((now - start) * 1000000.0);
			inputSendCount.fetch_add(1, std::memory_order_relaxed);
			inputSendSumUs.fetch_add(us, std::memory_order_relaxed);
			u64 prev = inputSendMaxUs.load(std::memory_order_relaxed);
			while (us > prev && !inputSendMaxUs.compare_exchange_weak(prev, us, std::memory_order_relaxed)) {}
		}
	}
	const bool scoped = tekkenRoundWire.Live() && !memcmp(&fixed_daddr, tekkenRoundWire.peer.data(), 6) && hasTekkenInput;
	if (scoped && !Tekken6Rollback::RoundInputDatagram::Encode(tekkenRoundWire.session, tekkenRoundWire.epoch,
		static_cast<const u8 *>(data), len, &scopedBytes, &scopedSize)) return SOCKET_ERROR;
	// Per-packet ENet reliability: redundant Tekken 6 rollback input batches carry
	// recent history + recovery resends so send them unreliable (no client->server
	// HOL blocking); keep non-input native/lobby datagrams using session reliability.
	const bool enetReliable = hasTekkenInput ? false : relayEnetReliable;
	int pdp_send_status = pdp_send_ex(pdp_sock, (const char *)&fixed_daddr, offset_port_simple(dport),
		scoped ? reinterpret_cast<char *>(scopedBytes.data()) : (char *)data, scoped ? (int)scopedSize : len, true, enetReliable);
	if (pdp_send_status == AEMU_POSTOFFICE_CLIENT_OK && !pdpEffects && g_Config.bEnableTekken6Rollback) {
		int fd = -1;
		if (PdpRelayTransportID(internal, &fd)) nativeSenderWitness[idx] = {pdpCheckpointEpoch.load(), (uintptr_t)internal, fd, fixed_daddr, dport};
	}
	if (scoped && pdp_send_status == AEMU_POSTOFFICE_CLIENT_OK) ++tekkenRoundWire.sent;
	if (pdp_send_status == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
		handle_relay_connect_failure();
		pdp_postoffice_retire(idx, __func__);
		return SOCKET_ERROR;
	}
	if (pdp_send_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) {
		return SOCKET_ERROR;
	}
	if (pdp_send_status == AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY) {
		// this is pretty critical
		ERROR_LOG(Log::sceNet, "%s: critical: huge client buf %d what is going on please fix", __func__, len);
	}
	return 0;
}

static int DoBlockingPdpSendLive(AdhocSocketRequest& req, s64& result, AdhocSendTargets& targetPeers) {
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& pdpsocket = sock->data.pdp;
	if (sock->flags & ADHOC_F_ALERTSEND) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTSEND;
		return 0;
	}

	result = 0;
	bool retry = false;
	for (auto peer = targetPeers.peers.begin(); peer != targetPeers.peers.end(); ) {
		// Fill in Target Structure
		struct sockaddr_in target {};
		target.sin_family = AF_INET;
		target.sin_addr.s_addr = peer->ip;
		target.sin_port = htons(peer->port + peer->portOffset);

		int ret = 0;
		int sockerr = 0;
		if (serverHasRelay) {
			ret = pdp_send_postoffice(req.id - 1, &peer->mac, peer->port, req.buffer, targetPeers.length);
			if (ret == 0) {
				ret = targetPeers.length;
			} else {
				sockerr = EAGAIN;
			}
		} else {
			ret = sendto(pdpsocket.id, (const char*)req.buffer, targetPeers.length, MSG_NOSIGNAL, (struct sockaddr*)&target, sizeof(target));
			sockerr = socket_errno;
		}

		if (ret >= 0) {
			DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpSend[%i:%u](B): Sent %u bytes to %s:%u\n", req.id, getLocalPort(pdpsocket.id), ret, ip2str(target.sin_addr).c_str(), ntohs(target.sin_port));
			// Remove successfully sent to peer to prevent sending the same data again during a retry
			peer = targetPeers.peers.erase(peer);
		}
		else {
			if (ret == SOCKET_ERROR && (sockerr == EAGAIN || sockerr == EWOULDBLOCK)) {
				u64 now = (u64)(time_now_d() * 1000000.0);
				if (req.timeout == 0 || now - req.startTime <= req.timeout) {
					retry = true;
				}
				else
					// FIXME: Does Broadcast always success? even with timeout/blocking?
					result = SCE_NET_ADHOC_ERROR_TIMEOUT;
			}
			++peer;
		}

		if (ret == SOCKET_ERROR)
			DEBUG_LOG(Log::sceNet, "Socket Error (%i) on sceNetAdhocPdpSend[%i:%u->%u](B) [size=%i]", sockerr, req.id, getLocalPort(pdpsocket.id), ntohs(target.sin_port), targetPeers.length);
	}

	if (retry)
		return -1;

	return 0;
}

static int ptp_send_postoffice(int idx, const void *data, int *len) {
	if (relayDisabled) {
		return SOCKET_ERROR;
	}

	AdhocSocket *internal = adhocSockets[idx];

	if (internal->postofficeHandle == NULL) {
		// this should only happen on ptp_open sockets, where ptp_connect is still in progress on another thread
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	if (*len > AEMU_POSTOFFICE_PTP_BLOCK_MAX) {
		// force fragmentation for giant sends
		*len = AEMU_POSTOFFICE_PTP_BLOCK_MAX;
	}

	int ptp_send_status = ptp_send(internal->postofficeHandle, (const char *)data, *len, true);
	if (ptp_send_status == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
		// the session is dead, need to be reflected to the other side
		// this is not necessarily a relay failure, could simply be the other side disconnecting
		//handle_relay_connect_failure();
		return SOCKET_ERROR;
	}
	if (ptp_send_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}
	if (ptp_send_status == AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY) {
		// this is pretty critical
		ERROR_LOG(Log::sceNet, "%s: critical: huge client buf %d what is going on please fix", __func__, len ? *len : 0);
	}

	return 0;
}

int DoBlockingPtpSend(AdhocSocketRequest& req, s64& result) {
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& ptpsocket = sock->data.ptp;
	if (sock->flags & ADHOC_F_ALERTSEND) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTSEND;
		return 0;
	}

	// Send Data
	int ret = 0;
	int sockerr = 0;
	if (serverHasRelay) {
		ret = ptp_send_postoffice(req.id - 1, req.buffer, req.length);
		if (ret == 0) {
			// sent
			// Set to Established on successful Send when an attempt to Connect was initiated
			if (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT)
				ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;

			DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend[%i:%u]: Sent %u bytes to %s:%u\n", req.id, ptpsocket.lport, ret, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport);

			result = 0;
			return 0;
		}
		if (ret == SOCKET_ERROR) {
			ptpsocket.state = ADHOC_PTP_STATE_CLOSED;
			result = SCE_NET_ADHOC_ERROR_DISCONNECTED;

			DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend[%i]: Socket Error (%i)", req.id, sockerr);

			return 0;
		}
		// SCE_NET_ADHOC_ERROR_WOULD_BLOCK
		ret = SOCKET_ERROR;
		sockerr = EAGAIN;
	}else{
		ret = send(ptpsocket.id, (const char*)req.buffer, *req.length, MSG_NOSIGNAL);
		sockerr = socket_errno;
	}

	// Success
	if (ret > 0) {
		// Save Length
		*req.length = ret;

		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend[%i:%u]: Sent %u bytes to %s:%u\n", req.id, ptpsocket.lport, ret, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport);

		// Set to Established on successful Send when an attempt to Connect was initiated
		if (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT)
			ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;

		// Return Success
		result = 0;
	}
	else if (ret == SOCKET_ERROR && (sockerr == EAGAIN || sockerr == EWOULDBLOCK || (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT && (sockerr == ENOTCONN || connectInProgress(sockerr))))) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout == 0 || now - req.startTime <= req.timeout) {
			return -1;
		}
		else
			result = SCE_NET_ADHOC_ERROR_TIMEOUT;
	}
	else {
		// Change Socket State. // FIXME: Does Alerted Socket should be closed too?
		ptpsocket.state = ADHOC_PTP_STATE_CLOSED;

		// Disconnected
		result = SCE_NET_ADHOC_ERROR_DISCONNECTED;
	}

	if (ret == SOCKET_ERROR)
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend[%i]: Socket Error (%i)", req.id, sockerr);

	return 0;
}

static int ptp_recv_postoffice(int idx, void *data, int *len) {
	if (relayDisabled) {
		return SOCKET_ERROR;
	}

	AdhocSocket *internal = adhocSockets[idx];

	if (internal->postofficeHandle == NULL) {
		// this should only happen on ptp_open sockets, where ptp_connect is still in progress on another thread
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	int len_copy = *len;

	int ptp_recv_status = ptp_recv(internal->postofficeHandle, (char *)data, &len_copy, true);
	if (ptp_recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
		// the session is dead, need to be reflected to the other side
		// this is not necessarily a relay failure, could simply be the other side disconnecting
		//handle_relay_connect_failure();
		return SOCKET_ERROR;
	}
	if (ptp_recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	// AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC is okay, it just means it has data in it's user space buffer

	*len = len_copy;
	return 0;
}

int DoBlockingPtpRecv(AdhocSocketRequest& req, s64& result) {
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& ptpsocket = sock->data.ptp;
	if (sock->flags & ADHOC_F_ALERTRECV) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTRECV;
		return 0;
	}

	int ret = 0;
	int sockerr = 0;
	if (serverHasRelay) {
		ret = ptp_recv_postoffice(req.id - 1, req.buffer, req.length);
		if (ret == 0){
			// we got data
			result = 0;
			return 0;
		}
		if (ret == SOCKET_ERROR) {
			// the socket died, let the game know
			ptpsocket.state = ADHOC_PTP_STATE_CLOSED;
			result = SCE_NET_ADHOC_ERROR_DISCONNECTED;
			return 0;
		}
		// SCE_NET_ADHOC_ERROR_WOULD_BLOCK
		ret = SOCKET_ERROR;
		sockerr = EAGAIN;
	} else {
		{
			RollbackWriteTracker::HostWriteScope hostWrite(req.buffer, (size_t)std::max(0, *req.length));
			ret = recv(ptpsocket.id, (char*)req.buffer, std::max(0, *req.length), MSG_NOSIGNAL);
		}
		sockerr = socket_errno;
	}

	// Received Data. POSIX: May received 0 bytes when the remote peer already closed the connection.
	if (ret > 0) {
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv[%i:%u]: Received %u bytes from %s:%u\n", req.id, ptpsocket.lport, ret, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport);
		// Save Length
		*req.length = ret;

		// Update last recv timestamp
		peerlock.lock();
		auto peer = findFriend(&ptpsocket.paddr);
		if (peer != NULL) peer->last_recv = CoreTiming::GetGlobalTimeUsScaled();
		peerlock.unlock();

		// Set to Established on successful Recv when an attempt to Connect was initiated
		if (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT)
			ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;

		result = 0;
	}
	else if (ret == SOCKET_ERROR && (sockerr == EAGAIN || sockerr == EWOULDBLOCK || (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT && (sockerr == ENOTCONN || connectInProgress(sockerr))))) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout == 0 || now - req.startTime <= req.timeout) {
			return -1;
		}
		else
			result = SCE_NET_ADHOC_ERROR_TIMEOUT;
	}
	else {
		// Change Socket State. // FIXME: Does Alerted Socket should be closed too?
		ptpsocket.state = ADHOC_PTP_STATE_CLOSED;

		// Disconnected
		result = SCE_NET_ADHOC_ERROR_DISCONNECTED; // SCE_NET_ADHOC_ERROR_INVALID_ARG
	}

	if (ret == SOCKET_ERROR)
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv[%i]: Socket Error (%i)", req.id, sockerr);

	return 0;
}

static void *ptp_listen_postoffice_recover(int idx) {
	if (relayDisabled) {
		return NULL;
	}

	AdhocSocket *internal = adhocSockets[idx];
	if (internal->postofficeHandle != NULL) {
		return internal->postofficeHandle;
	}

	INFO_LOG(Log::sceNet, "%s: recovering ptp listen socket id %d", __func__, idx + 1);

	struct aemu_post_office_sock_addr addr;
	addr.addr = g_adhocServerIP.in.sin_addr.s_addr;
	addr.port = htons(AEMU_POSTOFFICE_PORT);

	int state;
	internal->postofficeHandle = ptp_listen_v4(&addr, (const char*)&internal->data.ptp.laddr, internal->data.ptp.lport + portOffset, &state);

	if (state != AEMU_POSTOFFICE_CLIENT_OK) {
		ERROR_LOG(Log::sceNet, "%s: failed recovering ptp listen socket, %d", __func__, state);
		handle_relay_connect_failure();
	} else {
		handle_relay_connect_success();
	}

	INFO_LOG(Log::sceNet, "%s: ptp listen recovery for id %d: %p", __func__, idx + 1, internal->postofficeHandle);

	return internal->postofficeHandle;
}

static int ptp_accept_postoffice(int idx, SceNetEtherAddr *saddr, uint16_t *sport) {
	void *ptp_listen_socket = ptp_listen_postoffice_recover(idx);

	if (ptp_listen_socket == NULL) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	int state = 0;
	int port_cpy = 0;
	SceNetEtherAddr mac_cpy = {0};
	void *new_ptp_socket = ptp_accept(ptp_listen_socket, (char *)&mac_cpy, &port_cpy, true, &state);
	if (new_ptp_socket == NULL) {
		if (state == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
			handle_relay_connect_failure();
			ptp_listen_close(adhocSockets[idx]->postofficeHandle);
			adhocSockets[idx]->postofficeHandle = NULL;
			return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
		}
		if (state == AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY) {
			// pretty critical here
			ERROR_LOG(Log::sceNet, "%s: aemu_postoffice ran out of memory to accept a new connection", __func__);
		}
		// AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	// we have a new socket
	handle_relay_connect_success();
	AdhocSocket *internal = (AdhocSocket *)malloc(sizeof(AdhocSocket));
	if (internal == NULL) {
		ERROR_LOG(Log::sceNet, "%s: critical: ran out of heap memory while accepting new connection", __func__);
		ptp_close(new_ptp_socket);
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	internal->type = SOCK_PTP;
	internal->postofficeHandle = new_ptp_socket;
	internal->data.ptp.laddr = adhocSockets[idx]->data.ptp.laddr;
	internal->data.ptp.lport = adhocSockets[idx]->data.ptp.lport;
	internal->data.ptp.paddr = mac_cpy;
	internal->data.ptp.pport = port_cpy;
	internal->data.ptp.state = ADHOC_PTP_STATE_ESTABLISHED;
	internal->data.ptp.rcv_sb_cc = adhocSockets[idx]->data.ptp.rcv_sb_cc;
	internal->data.ptp.snd_sb_cc = adhocSockets[idx]->data.ptp.snd_sb_cc;
	internal->data.ptp.id = AEMU_POSTOFFICE_ID_BASE + idx;
	internal->flags = 0;
	internal->connectThread = NULL;

	AdhocSocket **slot = NULL;
	int i;
	for (i = 0; i < MAX_SOCKET; i++) {
		if (adhocSockets[i] == NULL) {
			slot = &adhocSockets[i];
			break;
		}
	}

	if (slot == NULL) {
		ptp_close(new_ptp_socket);
		free(internal);
		ERROR_LOG(Log::sceNet, "%s: critical: cannot find an empty mapper slot", __func__);
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	*slot = internal;

	if (saddr != NULL) {
		*saddr = mac_cpy;
	}
	if (sport != NULL) {
		*sport = reverse_port_simple(port_cpy);
	}

	INFO_LOG(Log::sceNet, "%s: accepted ptp socket with id %d %p", __func__, i + 1, internal->postofficeHandle);
	return i + 1;
}

int DoBlockingPtpAccept(AdhocSocketRequest& req, s64& result) {
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& ptpsocket = sock->data.ptp;
	if (sock->flags & ADHOC_F_ALERTACCEPT) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTACCEPT;
		return 0;
	}

	struct sockaddr_in sin;
	memset(&sin, 0, sizeof(sin));
	socklen_t sinlen = sizeof(sin);
	int ret, sockerr;

	if (serverHasRelay) {
		ret = ptp_accept_postoffice(req.id - 1, req.remoteMAC, req.remotePort);
		if (ret >= 0) {
			result = ret;
			return 0;
		} else {
			ret = SOCKET_ERROR;
			sockerr = EAGAIN;
		}
	} else {
		// Check if listening socket is ready to accept
		ret = IsSocketReady(ptpsocket.id, true, false, &sockerr);
		if (ret > 0) {
			// Accept Connection
			ret = accept(ptpsocket.id, (struct sockaddr*)&sin, &sinlen);
			sockerr = socket_errno;
		}
	}

	// Accepted New Connection
	if (ret > 0) {
		int newid = AcceptPtpSocket(req.id, ret, sin, req.remoteMAC, req.remotePort);
		if (newid > 0)
			result = newid;
	}
	else if (ret == 0 || (ret == SOCKET_ERROR && (sockerr == EAGAIN || sockerr == EWOULDBLOCK))) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout == 0 || now - req.startTime <= req.timeout) {
			return -1;
		}
		else {
				result = SCE_NET_ADHOC_ERROR_TIMEOUT;
		}
	}
	else
		result = SCE_NET_ADHOC_ERROR_INVALID_ARG; //SCE_NET_ADHOC_ERROR_TIMEOUT

	if (ret == SOCKET_ERROR)
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpAccept[%i]: Socket Error (%i)", req.id, sockerr);

	return 0;
}

static int ptp_connect_postoffice(int idx, const char *caller) {
	if (relayDisabled) {
		return SCE_NET_ADHOC_ERROR_CONNECTION_REFUSED;
	}

	AdhocSocket *internal = adhocSockets[idx];

	struct aemu_post_office_sock_addr addr;
	addr.addr = g_adhocServerIP.in.sin_addr.s_addr;
	addr.port = htons(AEMU_POSTOFFICE_PORT);

	if (internal->postofficeHandle != NULL) {
		return 0;
	}

	if (internal->connectThreadDone) {
		if (internal->connectThread != NULL) {
			internal->connectThread->join();
			delete internal->connectThread;
			internal->connectThread = NULL;
		}

		internal->connectThreadDone = false;
		internal->connectThreadResult = 0;

		internal->connectThread = new std::thread([internal, addr, idx] {
			int state;
			SceNetEtherAddr fixed_daddr = internal->data.ptp.paddr;
			fixGameMac(&fixed_daddr);
			void *ptp_socket = ptp_connect_v4(&addr, (const char *)&internal->data.ptp.laddr, offset_port_simple(internal->data.ptp.lport), (const char *)&fixed_daddr, offset_port_simple(internal->data.ptp.pport), &state);
			if (ptp_socket == NULL) {
				internal->connectThreadResult = SCE_NET_ADHOC_ERROR_CONNECTION_REFUSED;
				ERROR_LOG(Log::sceNet, "%s: failed connecting to ptp socket, %d", __func__, state);
				// do not count ptp connect failure as relay failure, since it could be the other client not accepting the connection
				//handle_relay_connect_failure();
				internal->connectThreadDone = true;
				return;
			}
			// see above, ptp connect result is not used for checking if relay is working
			//handle_relay_connect_success();
			internal->postofficeHandle = ptp_socket;
			internal->connectThreadResult = 0;
			INFO_LOG(Log::sceNet, "%s: connected ptp socket with id %d %p", __func__, idx + 1, internal->postofficeHandle);
			internal->connectThreadDone = true;
			return;
		});;

		DEBUG_LOG(Log::sceNet, "%s: started connect thread on id %d", __func__, idx + 1);
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}

	DEBUG_LOG(Log::sceNet, "%s: id %d is connecting", __func__, idx + 1);
	return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
}

int DoBlockingPtpConnect(AdhocSocketRequest& req, s64& result, AdhocSendTargets& targetPeer) {
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& ptpsocket = sock->data.ptp;
	if (sock->flags & ADHOC_F_ALERTCONNECT) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTCONNECT;
		return 0;
	}

	int sockerr = 0, ret;
	struct sockaddr_in sin{};
	// Try to connect again if the first attempt failed due to remote side was not listening yet (ie. ECONNREFUSED or ETIMEDOUT)
	if (ptpsocket.state == ADHOC_PTP_STATE_CLOSED) {
		sin.sin_family = AF_INET;
		sin.sin_addr.s_addr = targetPeer.peers[0].ip;
		sin.sin_port = htons(ptpsocket.pport + targetPeer.peers[0].portOffset);

		if (serverHasRelay) {
			ret = ptp_connect_postoffice(req.id - 1, __func__);
			if (ret != 0) {
				ret = SOCKET_ERROR;
				sockerr = EAGAIN;
			}
		} else {
			ret = connect(ptpsocket.id, (struct sockaddr*)&sin, sizeof(sin));
			sockerr = socket_errno;
		}
		if (sockerr != 0)
			DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: connect(%i) error = %i", req.id, ptpsocket.lport, ptpsocket.id, sockerr);
		else
			ret = 1; // Ensure returned success value from connect to be compatible with returned success value from select (ie. positive value)
	}
	// Check the connection state (assuming "connect" has been called before and is in-progress)
	// Note: On Linux "select" can return > 0 (with SO_ERROR = 0) even when the connection is not accepted yet, thus need "getpeername" to ensure
	else {
		if (serverHasRelay) {
			if (sock->postofficeHandle == NULL) {
				ret = SOCKET_ERROR;
				if (sock->connectThreadDone && sock->connectThreadResult == SCE_NET_ADHOC_ERROR_CONNECTION_REFUSED){
					sockerr = ECONNREFUSED;
				} else {
					sockerr = EAGAIN;
				}
			} else {
				// the handle is there, we're ready to go
				ret = 1;
				sockerr = 0;
			}
		} else {
			ret = IsSocketReady(ptpsocket.id, false, true, &sockerr);
		}
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: Select(%i) = %i, error = %i", req.id, ptpsocket.lport, ptpsocket.id, ret, sockerr);
		if (sockerr != 0) {
			DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: SelectError(%i) = %i", req.id, ptpsocket.lport, ptpsocket.id, sockerr);
			ret = SOCKET_ERROR; // Ensure returned value from select to be negative when the socket has error (the socket may need to be recreated again)
		}

		if (ret <= 0) {
			if (sockerr == 0)
				sockerr = EAGAIN;
			ret = SOCKET_ERROR; // Ensure returned value from select to be negative when the socket is not ready yet, due to a possibility for "getpeername" to succeed on Windows even when "connect" hasn't been accepted yet
		}
	}

	// Check whether the connection has been established or not
	if (!serverHasRelay && ret != SOCKET_ERROR) {
		socklen_t sinlen = sizeof(sin);
		// Note: "getpeername" shouldn't failed if the connection has been established, but on Windows it may succeed even when "connect" is still in-progress and not accepted yet (ie. "Tales of VS" on Windows)
		ret = getpeername(ptpsocket.id, (struct sockaddr*)&sin, &sinlen);
		if (ret == SOCKET_ERROR) {
			int err = socket_errno;
			VERBOSE_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: getpeername(%i) error %i, sockerr = %i", req.id, ptpsocket.lport, ptpsocket.id, err, sockerr);
			sockerr = err;
		}
	}

	// Update Adhoc Socket state
	if (ret != SOCKET_ERROR || sockerr == EISCONN) {
		ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;
		INFO_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: Established (%s:%u)", req.id, ptpsocket.lport, ip2str(sin.sin_addr).c_str(), ptpsocket.pport);

		// Done
		result = 0;
	}
	else if (serverHasRelay || connectInProgress(sockerr) /* || sockerr == 0*/) {
		ptpsocket.state = ADHOC_PTP_STATE_SYN_SENT;
	}
	// On Windows you can call connect again using the same socket after ECONNREFUSED/ETIMEDOUT/ENETUNREACH error, but on non-Windows you'll need to recreate the socket first
	else {
		// Only recreate the socket once per frame (just like most adhoc games that tried to PtpConnect once per frame when using non-blocking mode)
		if (/*sockerr == ECONNREFUSED ||*/ static_cast<s64>(CoreTiming::GetGlobalTimeUsScaled() - sock->internalLastAttempt) > 16666) {
			DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: Recreating Socket %i, errno = %i, state = %i, attempt = %i", req.id, ptpsocket.lport, ptpsocket.id, sockerr, ptpsocket.state, sock->attemptCount);
			if (RecreatePtpSocket(req.id) < 0) {
				WARN_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: RecreatePtpSocket error %i", req.id, ptpsocket.lport, socket_errno);
			}
			ptpsocket.state = ADHOC_PTP_STATE_CLOSED;
			sock->internalLastAttempt = CoreTiming::GetGlobalTimeUsScaled();
		}
	}

	// Still in progress, try again next time until Timedout
	if (ptpsocket.state != ADHOC_PTP_STATE_ESTABLISHED) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout == 0 || now - req.startTime <= req.timeout) {
			// Try again later
			return -1;
		}
		else {
			// Handle Workaround that force the first Connect to be blocking for issue related to lobby or high latency networks
			if (sock->nonblocking)
				result = SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
			else
				result = SCE_NET_ADHOC_ERROR_TIMEOUT; // FIXME: PSP never returned SCE_NET_ADHOC_ERROR_TIMEOUT on PtpConnect? or only returned SCE_NET_ADHOC_ERROR_TIMEOUT when the host is too busy? Seems to be returning SCE_NET_ADHOC_ERROR_CONNECTION_REFUSED on timedout instead (if the other side in not listening yet, which is similar to BSD).

			// Done
			return 0;
		}
	}

	if (ret == SOCKET_ERROR)
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i]: Socket Error (%i)", req.id, sockerr);

	return 0;
}

int DoBlockingPtpFlush(AdhocSocketRequest& req, s64& result) {
	auto sock = adhocSockets[req.id - 1];
	if (!sock) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
		return 0;
	}
	auto& ptpsocket = sock->data.ptp;
	if (sock->flags & ADHOC_F_ALERTFLUSH) {
		result = SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
		sock->alerted_flags |= ADHOC_F_ALERTFLUSH;
		return 0;
	}

	// Try Sending Empty Data
	int sockerr = FlushPtpSocket(ptpsocket.id);
	result = 0;

	if (sockerr == EAGAIN || sockerr == EWOULDBLOCK) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		if (req.timeout == 0 || now - req.startTime <= req.timeout) {
			return -1;
		}
		else
			result = SCE_NET_ADHOC_ERROR_TIMEOUT;
	}

	if (sockerr != 0) {
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpFlush[%i]: Socket Error (%i)", req.id, sockerr);
	}

	return 0;
}

int DoBlockingAdhocPollSocket(AdhocSocketRequest& req, s64& result) {
	SceNetAdhocPollSd* sds = (SceNetAdhocPollSd*)req.buffer;
	int ret = PollAdhocSocket(sds, req.id, 0, 0);
	if (ret <= 0) {
		u64 now = (u64)(time_now_d() * 1000000.0);
		// POSIX poll using negative timeout for indefinitely blocking, not sure about PSP's AdhocPollSocket tho since most of PSP's sceNet API using 0 for indefinitely blocking.
		if (static_cast<int>(req.timeout) <= 0 || now - req.startTime <= req.timeout) {
			return -1;
		}
		else if (ret < 0)
			ret = SCE_NET_ADHOC_ERROR_EXCEPTION_EVENT;
		// FIXME: Does AdhocPollSocket can return any error code other than SCE_NET_ADHOC_ERROR_EXCEPTION_EVENT?
		//else
		//	ret = SCE_NET_ADHOC_ERROR_TIMEOUT;
	}
	result = ret;

	if (ret > 0) {
		for (int i = 0; i < req.id; i++) {
			if (sds[i].id > 0 && sds[i].id <= MAX_SOCKET && adhocSockets[sds[i].id - 1] != NULL) {
				auto sock = adhocSockets[sds[i].id - 1];
				if (sock->type == SOCK_PTP)
					VERBOSE_LOG(Log::sceNet, "Poll PTP Socket Id: %d (%d), events: %08x, revents: %08x - state: %d", sds[i].id, sock->data.ptp.id, sds[i].events, sds[i].revents, sock->data.ptp.state);
				else
					VERBOSE_LOG(Log::sceNet, "Poll PDP Socket Id: %d (%d), events: %08x, revents: %08x", sds[i].id, sock->data.pdp.id, sds[i].events, sds[i].revents);
			}
		}
	}

	return 0;
}

static void __AdhocSocketNotify(u64 userdata, int cyclesLate) {
	SceUID threadID = userdata >> 32;
	int uid = (int)(userdata & 0xFFFFFFFF); // fd/socket id

	s64 result = -1;
	u32 error = 0;
	int delayUS = 500;

	SceUID waitID = __KernelGetWaitID(threadID, WAITTYPE_NET, error);
	if (waitID == 0 || error != 0) {
		WARN_LOG(Log::sceNet, "sceNetAdhoc Socket WaitID(%i) on Thread(%i) already woken up? (error: %08x)", uid, threadID, error);
		return;
	}

	// Socket not found?! Should never happened! But if it ever happened (ie. loaded from SaveState where adhocSocketRequests got cleared) return TIMEOUT and let the game try again.
	if (adhocSocketRequests.find(userdata) == adhocSocketRequests.end()) {
		WARN_LOG(Log::sceNet, "sceNetAdhoc Socket WaitID(%i) on Thread(%i) not found!", uid, threadID);
		__KernelResumeThreadFromWait(threadID, SCE_NET_ADHOC_ERROR_TIMEOUT);
		return;
	}

	AdhocSocketRequest req = adhocSocketRequests[userdata];

	switch (req.type) {
	case PDP_SEND:
		if (sendTargetPeers.find(userdata) == sendTargetPeers.end()) {
			// No destination peers?
			result = 0;
			break;
		}
		if (DoBlockingPdpSend(req, result, sendTargetPeers[userdata])) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		sendTargetPeers.erase(userdata);
		break;

	case PDP_RECV:
		if (DoBlockingPdpRecv(req, result)) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;

	case PTP_SEND:
		if (DoBlockingPtpSend(req, result)) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;

	case PTP_RECV:
		if (DoBlockingPtpRecv(req, result)) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;

	case PTP_ACCEPT:
		if (DoBlockingPtpAccept(req, result)) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;

	case PTP_CONNECT:
		if (DoBlockingPtpConnect(req, result, sendTargetPeers[userdata])) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;

	case PTP_FLUSH:
		if (DoBlockingPtpFlush(req, result)) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;

	case ADHOC_POLL_SOCKET:
		if (DoBlockingAdhocPollSocket(req, result)) {
			// Try again in another 0.5ms until data available or timedout.
			CoreTiming::ScheduleEvent(usToCycles(delayUS) - cyclesLate, adhocSocketNotifyEvent, userdata);
			return;
		}
		break;
	}

	__KernelResumeThreadFromWait(threadID, result);
	DEBUG_LOG(Log::sceNet, "Returning (ThreadId: %d, WaitID: %d, error: %08x) Result (%08x) of sceNetAdhoc[%d] - SocketID: %d", threadID, waitID, error, (int)result, req.type, req.id);

	// We are done with this socket
	adhocSocketRequests.erase(userdata);
}

// input threadSocketId = ((u64)__KernelGetCurThread()) << 32 | socketId;
int WaitBlockingAdhocSocket(u64 threadSocketId, int type, int pspSocketId, void* buffer, s32_le* len, u32 timeoutUS, SceNetEtherAddr* remoteMAC, u16_le* remotePort, const char* reason) {
	int uid = (int)(threadSocketId & 0xFFFFFFFF);
	if (adhocSocketRequests.find(threadSocketId) != adhocSocketRequests.end()) {
		WARN_LOG(Log::sceNet, "sceNetAdhoc[%d] - ThreadID[%d] WaitID[%d] already existed, Socket[%d] is busy!", type, static_cast<int>(threadSocketId >> 32), uid, pspSocketId);
		// FIXME: Not sure if Adhoc Socket can return ADHOC_BUSY or not (assuming it's similar to EINPROGRESS for Adhoc Socket), or may be we should return TIMEOUT instead?
		return SCE_NET_ADHOC_ERROR_BUSY; // SCE_NET_ADHOC_ERROR_TIMEOUT
	}

	//changeBlockingMode(socketId, 1);

	u32 tmout = timeoutUS;
	if (tmout > 0)
		tmout = std::max(tmout, minSocketTimeoutUS);

	u64 startTime = (u64)(time_now_d() * 1000000.0);
	adhocSocketRequests[threadSocketId] = { type, pspSocketId, buffer, len, tmout, startTime, remoteMAC, remotePort };
	// Some games (ie. Hitman Reborn Battle Arena 2) are using as small as 50 usec timeout
	CoreTiming::ScheduleEvent(usToCycles(1), adhocSocketNotifyEvent, threadSocketId);
	__KernelWaitCurThread(WAITTYPE_NET, uid, 0, 0, false, reason);

	// Fallback return value
	return SCE_NET_ADHOC_ERROR_TIMEOUT;
}

void __NetAdhocDoState(PointerWrap &p, const AdhocPdpEffectWindow *pdpWindow) {
	const bool retain = pdpEffects && pdpWindow == pdpEffects.get() && pdpEffects->phase == AdhocPdpEffectWindow::Phase::Restoring;
	if (p.mode == p.MODE_READ && (pdpEffects || pdpWindow) && !retain) {
		PdpEffectsFailure("Ordinary savestate restore cannot retain an active PDP effect window");
		p.SetError(p.ERROR_FAILURE);
		return;
	}
	if (p.mode == p.MODE_READ && !retain) {
		tekkenInputInbox.Reset();
		Tekken6Rollback::UdpP2P::Global().Stop();
		StopTekkenRollbackControl();
		StopOwnedRelaySender(0);
	}
	auto s = p.Section("sceNetAdhoc", 1, 9);
	if (!s)
		return;

	auto cur_netAdhocInited = netAdhocInited;
	auto cur_netAdhocctlInited = netAdhocctlInited;
	SaveNetAdhocMatchingInited();

	Do(p, netAdhocInited);
	Do(p, netAdhocctlInited);
	DoNetAdhocMatchingInited(p);
	Do(p, adhocctlHandlers);

	if (s >= 2) {
		Do(p, actionAfterMatchingMipsCall);
		if (actionAfterMatchingMipsCall != -1) {
			__KernelRestoreActionType(actionAfterMatchingMipsCall, AfterMatchingMipsCall::Create);
		}

		Do(p, dummyThreadHackAddr);
	}
	else {
		actionAfterMatchingMipsCall = -1;
		dummyThreadHackAddr = 0;
	}
	if (s >= 3) {
		Do(p, actionAfterAdhocMipsCall);
		if (actionAfterAdhocMipsCall != -1) {
			__KernelRestoreActionType(actionAfterAdhocMipsCall, AfterAdhocMipsCall::Create);
		}

		Do(p, matchingThreadHackAddr);
	}
	else {
		actionAfterAdhocMipsCall = -1;
		matchingThreadHackAddr = 0;
	}
	if (s >= 4) {
		Do(p, threadAdhocID);
		DoNetAdhocMatchingThreads(p);
	}
	else {
		threadAdhocID = 0;
		ZeroNetAdhocMatchingThreads();
	}
	if (s >= 5) {
		Do(p, adhocConnectionType);
		Do(p, adhocctlState);
		Do(p, adhocctlNotifyEvent);
		Do(p, adhocSocketNotifyEvent);
	} else {
		adhocConnectionType = ADHOC_CONNECT;
		adhocctlState = ADHOCCTL_STATE_DISCONNECTED;
		adhocctlNotifyEvent = -1;
		adhocSocketNotifyEvent = -1;
	}
	CoreTiming::RestoreRegisterEvent(adhocctlNotifyEvent, "__AdhocctlNotify", __AdhocctlNotify);
	CoreTiming::RestoreRegisterEvent(adhocSocketNotifyEvent, "__AdhocSocketNotify", __AdhocSocketNotify);
	if (s >= 6) {
		Do(p, gameModeNotifyEvent);
	} else {
		gameModeNotifyEvent = -1;
	}
	CoreTiming::RestoreRegisterEvent(gameModeNotifyEvent, "__GameModeNotify", __GameModeNotify);
	if (s >= 7) {
		Do(p, adhocctlStateEvent);
	} else {
		adhocctlStateEvent = -1;
	}
	CoreTiming::RestoreRegisterEvent(adhocctlStateEvent, "__AdhocctlState", __AdhocctlState);
	if (s >= 8) {
		Do(p, isAdhocctlBusy);
		Do(p, netAdhocGameModeEntered);
		Do(p, netAdhocEnterGameModeTimeout);
	}
	else {
		isAdhocctlBusy = false;
		netAdhocGameModeEntered = false;
		netAdhocEnterGameModeTimeout = 15000000;
	}
	if (s >= 9) {
		// A thread may be waiting on one (sceNetAdhocctlInit waits for the login.) Without it, the
		// wait ends in an error, which for Init can't be retried: the library already counts as inited.
		Do(p, adhocctlRequests);
		if (p.mode == p.MODE_READ) {
			adhocctlStartTime = (u64)(time_now_d() * 1000000.0);
		}
	} else if (p.mode == p.MODE_READ) {
		adhocctlRequests.clear();
	}

	if (p.mode == p.MODE_READ && !retain) {
		// Discard leftover events
		{
			std::lock_guard<std::recursive_mutex> adhocGuard(adhocEvtMtx);
			adhocctlEvents.clear();
		}
		adhocSocketRequests.clear();
		sendTargetPeers.clear();
		deleteAllAdhocSockets();
		discardMatchingEvents();

		// Let's not change "Inited" value when Loading SaveState to prevent memory & port leaks
		RestoreNetAdhocMatchingInited();

		netAdhocctlInited = cur_netAdhocctlInited;
		netAdhocInited = cur_netAdhocInited;

		isAdhocctlNeedLogin = false;
	}
}

void __UpdateAdhocctlHandlers(u32 flag, u32 error) {
	std::lock_guard<std::recursive_mutex> adhocGuard(adhocEvtMtx);
	// Only real disconnect/error events invalidate rollback PDP checkpoints;
	// benign lobby/scan/game notifications should not abort an active round.
	if (flag == ADHOCCTL_EVENT_DISCONNECT || flag == ADHOCCTL_EVENT_ERROR) {
		__NetAdhocInvalidatePdpCheckpoints(__func__);
	}
	adhocctlEvents.push_back({ flag, error });
}

void __AdhocNotifInit() {
	adhocctlNotifyEvent = CoreTiming::RegisterEvent("__AdhocctlNotify", __AdhocctlNotify);
	adhocSocketNotifyEvent = CoreTiming::RegisterEvent("__AdhocSocketNotify", __AdhocSocketNotify);
	gameModeNotifyEvent = CoreTiming::RegisterEvent("__GameModeNotify", __GameModeNotify);
	adhocctlStateEvent = CoreTiming::RegisterEvent("__AdhocctlState", __AdhocctlState);

	adhocctlRequests.clear();
	adhocSocketRequests.clear();
	sendTargetPeers.clear();
}

void __NetAdhocInit() {
	friendFinderRunning = false;
	netAdhocInited = false;
	netAdhocctlInited = false;
	adhocctlHandlers.clear();
	__AdhocNotifInit();
	__AdhocServerInit();

	// Create built-in AdhocServer Thread. The flag is set here rather than by the thread, so that a
	// shutdown that clears it before the thread gets going can't be undone (see friendFinder).
	adhocServerRunning = false;
	if (adhocServerThread.joinable()) {
		adhocServerThread.join();
	}
	if (g_Config.bEnableWlan && g_Config.bEnableAdhocServer) {
		adhocServerRunning = true;
		adhocServerThread = std::thread(proAdhocServerThread, SERVER_PORT);
	}
	// v1.0.6.1: the host also relays packets, so rollback works on LAN/VPN
	// without the separate Node.js relay.
	StopBuiltInAdhocRelay();
	if (g_Config.bEnableWlan && g_Config.bEnableAdhocServer) StartBuiltInAdhocRelay();
}

u32 sceNetAdhocInit() {
	if (!netAdhocInited) {
		// Library initialized
		netAdhocInited = true;
		ResetTekkenRoomChat();
		tekkenRoomChatGame = Tekken6Chat::IsTekken6DiscID(g_paramSFO.GetDiscID());
		isAdhocctlBusy = false;

		// FIXME: It seems official prx is using sceNetAdhocGameModeDeleteMaster in here?
		NetAdhocGameMode_DeleteMaster();
		// Since we are deleting GameMode Master here, we should probably need to make sure GameMode resources all cleared too.
		deleteAllGMB();

		AdhocServerRelayMode relayMode = (AdhocServerRelayMode)g_Config.iAdhocServerRelayMode;
		// v1.0.6.1: Tekken 6 rollback only runs through the relay, so use it
		// whatever this setting says. The built-in ad hoc server provides one;
		// if no relay answers, the usual fallback to P2P still applies.
		if (g_Config.bEnableTekken6Rollback && tekkenRoomChatGame.load(std::memory_order_relaxed))
			relayMode = AdhocServerRelayMode::AlwaysOn;
		switch (relayMode) {
		case AdhocServerRelayMode::Auto:
			serverHasRelay = false;
			// Fetch data mode from server list
			if (AdhocGetServerDataMode(g_Config.sProAdhocServer) == AdhocDataMode::AemuPostoffice) {
				serverHasRelay = true;
				trackingRelayFailure = false;
				relayDisabled = false;
				relayFirstConnect = true;
			}
			break;
		case AdhocServerRelayMode::AlwaysOn:
			serverHasRelay = true;
			trackingRelayFailure = false;
			relayDisabled = false;
			relayFirstConnect = true;
			break;
		default:
			serverHasRelay = false;
			break;
		}

		if (serverHasRelay) {
			__NetAdhocInvalidatePdpCheckpoints(__func__);
			aemu_post_office_init();
			// A Wi-Fi blip can leave a relay connection closed on the server
			// only; without this a rollback match waits forever for input.
			aemu_post_office_set_pdp_revive(g_Config.bEnableTekken6Rollback);
			StartRelayEnet();
			StartRelayPump();
		}

		auto n = GetI18NCategory(I18NCat::NETWORKING);
		if (g_Config.bEnableWlan) {
			std::string_view modeStr = serverHasRelay ? n->T("Relay server mode") : n->T("P2P mode");
			g_OSD.Show(OSDType::MESSAGE_INFO, ApplySafeSubstitutions("%1: %2", n->T("Ad Hoc multiplayer"), modeStr), 0.0f, "adhoc started");
		}

		// Return Success
		return hleLogInfo(Log::sceNet, 0, "at %08x", currentMIPS->pc);
	}
	// Already initialized
	return hleLogWarning(Log::sceNet, SCE_NET_ADHOC_ERROR_ALREADY_INITIALIZED, "already initialized");
}

int sceNetAdhocctlInit(int stackSize, int prio, u32 productAddr) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	INFO_LOG(Log::sceNet, "sceNetAdhocctlInit(%i, %i, %08x) at %08x", stackSize, prio, productAddr, currentMIPS->pc);

	// FIXME: Returning 0x8002013a (SCE_KERNEL_ERROR_LIBRARY_NOT_YET_LINKED) without adhoc module loaded first?
	// FIXME: Sometimes returning 0x80410601 (SCE_NET_ADHOC_ERROR_AUTH_ALREADY_INITIALIZED / Library module is already initialized ?) when AdhocctlTerm is not fully done?

	if (netAdhocctlInited) {
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_ALREADY_INITIALIZED);
	}

	auto product = PSPPointer<SceNetAdhocctlAdhocId>::Create(productAddr);
	if (product.IsValid()) {
		product_code = *product;
		product.NotifyRead("NetAdhocctlInit");
	}

	adhocctlEvents.clear();
	netAdhocctlInited = true; //needed for cleanup during AdhocctlTerm even when it failed to connect to Adhoc Server (since it's being faked as success)
	g_adhocServerLoginFailed = false;
	isAdhocctlNeedLogin = true;

	// Create fake PSP Thread for callback
	// TODO: Should use a separated threads for friendFinder, matchingEvent, and matchingInput and created on AdhocctlInit & AdhocMatchingStart instead of here
	netAdhocValidateLoopMemory();
	threadAdhocID = __KernelCreateThread("AdhocThread", __KernelGetCurThreadModuleId(), dummyThreadHackAddr, prio, stackSize, PSP_THREAD_ATTR_USER, 0, true);
	if (threadAdhocID > 0) {
		__KernelStartThread(threadAdhocID, 0, 0);
	}

	// TODO: Merging friendFinder (real) thread to AdhocThread (fake) thread on PSP side
	if (!friendFinderRunning) {
		// Set before the thread starts, not by it: shutting down before it got going used to clear
		// the flag first, and then the thread set it again and never stopped, hanging the join.
		if (friendFinderThread.joinable()) {
			friendFinderThread.join();
		}
		friendFinderRunning = true;
		friendFinderThread = std::thread(friendFinder);
	}

	// Need to make sure to be connected to Adhoc Server (indicated by networkInited) before returning to prevent GTA VCS failed to create/join a group and unable to see any game room
	int us = adhocDefaultDelay;
	if (g_Config.bEnableWlan && !g_adhocServerConnected) {
		AdhocctlRequest dummyreq = { OPCODE_LOGIN, {0} };
		return hleLogDebugOrWarn(Log::sceNet, WaitBlockingAdhocctlSocket(dummyreq, us, "adhocctl init"));
	}
	// Give a little time for friendFinder thread to be ready before the game use the next sceNet functions, should've checked for friendFinderRunning status instead of guessing the time?
	hleEatMicro(us);

	return hleLogDebug(Log::sceNet, 0);
}

int NetAdhocctl_GetState() {
	return adhocctlState;
}

int sceNetAdhocctlGetState(u32 ptrToStatus) {
	// Library uninitialized
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED);

	// Invalid Arguments
	if (!Memory::IsValidAddress(ptrToStatus))
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG);

	int state = NetAdhocctl_GetState();
	// Output Adhocctl State
	Memory::WriteOrException_U32(state, ptrToStatus);

	// Return Success
	return hleLogVerbose(Log::sceNet, 0, "state = %d", state);
}

static int pdp_create_postoffice(const SceNetEtherAddr *saddr, int sport, int bufsize, u32 flag, bool isClient) {
	if (relayDisabled) {
		return hleLogDebug(Log::sceNet, ERROR_NET_NO_SPACE, "relay disabled");
	}

	AdhocSocket *internal = (AdhocSocket*)malloc(sizeof(AdhocSocket));
	if (internal == NULL) {
		return hleLogDebug(Log::sceNet, ERROR_NET_NO_SPACE, "net no space");
	}

	memset(internal, 0, sizeof(*internal));
	internal->type = SOCK_PDP;
	internal->nonblocking = flag;
	internal->buffer_size = bufsize;
	internal->isClient = isClient;
	internal->postofficeHandle = NULL;
	internal->data.pdp.laddr = *saddr;
	internal->data.pdp.lport = sport;
	internal->data.pdp.rcv_sb_cc = bufsize;
	internal->flags = 0;
	internal->lastAttempt = 0;
	internal->internalLastAttempt = 0;

	AdhocSocket **free_slot = NULL;
	int i;
	for (i = 0; i < MAX_SOCKET; i++) {
		if (adhocSockets[i] == NULL) {
			free_slot = &adhocSockets[i];
			break;
		}
	}
	if (free_slot == NULL) {
		free(internal);
		return ERROR_NET_NO_SPACE;
	}

	internal->data.pdp.id = AEMU_POSTOFFICE_ID_BASE + i;

	*free_slot = internal;
	StartRelayPump();
	pdp_postoffice_recover(i);
	INFO_LOG(Log::sceNet, "%s: created pdp socket with id %d %p", __func__, i + 1, internal->postofficeHandle);
	return i + 1;
}

/**
 * Adhoc Emulator PDP Socket Creator
 * @param saddr Local MAC (Unused)
 * @param sport Local Binding Port
 * @param bufsize Socket Buffer Size
 * @param flag Bitflags (Unused)
 * @return Socket ID > 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_SOCKET_ID_NOT_AVAIL, ADHOC_INVALID_ADDR, ADHOC_PORT_NOT_AVAIL, ADHOC_INVALID_PORT, ADHOC_PORT_IN_USE, NET_NO_SPACE
 */
// When choosing AdHoc menu in Wipeout Pulse sometimes it's saying that "WLAN is turned off" on game screen and getting "kUnityCommandCode_MediaDisconnected" error in the Log Console when calling sceNetAdhocPdpCreate, probably it needed to wait something from the thread before calling this (ie. need to receives 7 bytes from adhoc server 1st?)
int sceNetAdhocPdpCreate(const char *mac, int port, int bufferSize, u32 flag) {
	if (PdpEffectsBlockUnrecorded("New PDP socket during a pending-callback effect window")) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}
	__NetAdhocInvalidatePdpCheckpoints(__func__);
	INFO_LOG(Log::sceNet, "sceNetAdhocPdpCreate(%s, %u, %u, %u) at %08x", mac2str((SceNetEtherAddr*)mac).c_str(), port, bufferSize, flag, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN");
	}

	if (!g_netInited)
		return hleLogError(Log::sceNet, 0x800201CA); //PSP_LWMUTEX_ERROR_NO_SUCH_LWMUTEX;

	// Library is initialized
	SceNetEtherAddr * saddr = (SceNetEtherAddr *)mac;
	bool isClient = false;
	if (netAdhocInited) {
		// Valid Arguments are supplied
		if (mac != NULL && bufferSize > 0) {
			// Port is in use by another PDP Socket.
			if (isPDPPortInUse(port)) {
				// FIXME: When PORT_IN_USE error occured it seems the index to the socket id also increased, which means it tries to create & bind the socket first and then closes it due to failed to bind
				return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_PORT_IN_USE, "port in use");
			}

			//sport 0 should be shifted back to 0 when using offset Phantasy Star Portable 2 use this
			if (port == 0) {
				isClient = true;
				port = -static_cast<int>(portOffset);
			}
			// Some games (ie. DBZ Shin Budokai 2) might be getting the saddr/srcmac content from SaveState and causing problems :( So we try to fix it here
			if (saddr != NULL) {
				getLocalMac(saddr);
			}
			// Valid MAC supplied. FIXME: MAC only valid after successful attempt to Create/Connect/Join a Group? (ie. adhocctlCurrentMode != ADHOCCTL_MODE_NONE)
			if ((adhocctlCurrentMode != ADHOCCTL_MODE_NONE) && isLocalMAC(saddr)) {
				if (serverHasRelay) {
					return pdp_create_postoffice(saddr, port, bufferSize, flag, isClient);
				}

				// Create Internet UDP Socket
				// Socket is remapped through adhocSockets
				int usocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
				// Valid Socket produced
				if (usocket != INVALID_SOCKET) {
					// Change socket buffer size to be consistent on all platforms.
					// Send Buffer should be smaller than Recv Buffer to prevent faster device from flooding slower device too much.
					setSockBufferSize(usocket, SO_SNDBUF, bufferSize*5); //PSP_ADHOC_PDP_MFS
					// Recv Buffer should be equal or larger than Send Buffer. Using larger Recv Buffer might helped reduces dropped packets during a slowdown, but too large may cause slow performance on Warriors Orochi 2.
					setSockBufferSize(usocket, SO_RCVBUF, bufferSize*10); //PSP_ADHOC_PDP_MFS*10

					// Ignore SIGPIPE when supported (ie. BSD/MacOS)
					setSockNoSIGPIPE(usocket, 1);

					// Enable Port Re-use, this will allow binding to an already used port, but only one of them can read the data (shared receive buffer?)
					setSockReuseAddrPort(usocket);

					// Disable Connection Reset error on UDP to avoid strange behavior https://stackoverflow.com/questions/34242622/windows-udp-sockets-recvfrom-fails-with-error-10054
					setUDPConnReset(usocket, false);

					// Binding Information for local Port
					struct sockaddr_in addr {};
					addr.sin_family = AF_INET;
					addr.sin_addr.s_addr = INADDR_ANY;
					if (isLocalServer) {
						getLocalIp(&addr);
					}
					uint16_t requestedport = static_cast<int>(port + static_cast<int>(portOffset));
					// Avoid getting random port due to port offset when original port wasn't 0 (ie. original_port + port_offset = 65536 = 0)
					if (requestedport == 0 && port > 0)
						requestedport = 65535; // Hopefully it will be safe to default it to 65535 since there can't be more than one port that can bumped into 65536
					// Show a warning about privileged ports
					if (requestedport != 0 && requestedport < 1024) {
						WARN_LOG(Log::sceNet, "sceNetAdhocPdpCreate - Ports below 1024(ie. %hu) may require Admin Privileges", requestedport);
					}
					addr.sin_port = htons(requestedport);

					// Bound Socket to local Port
					int iResult = bind(usocket, (struct sockaddr*)&addr, sizeof(addr));

					if (iResult == 0) {
						// Workaround: Send a dummy 0 size message to AdhocServer IP to make sure the socket actually bound to an address when binded with INADDR_ANY before using getsockname, seems to fix sending from incorrect port issue on MGS:PW on Android
						addr.sin_addr.s_addr = g_adhocServerIP.in.sin_addr.s_addr;
						addr.sin_port = 0;
						sendto(usocket, dummyPeekBuf64k, 0, MSG_NOSIGNAL, (struct sockaddr*)&addr, sizeof(addr));
						// Update sport with the port assigned internal->lport = ntohs(local.sin_port)
						socklen_t len = sizeof(addr);
						if (getsockname(usocket, (struct sockaddr*)&addr, &len) == 0) {
							uint16_t boundport = ntohs(addr.sin_port);
							if (port + static_cast<int>(portOffset) >= 65536 || static_cast<int>(boundport) - static_cast<int>(portOffset) <= 0)
								WARN_LOG(Log::sceNet, "sceNetAdhocPdpCreate - Wrapped Port Detected: Original(%d) -> Requested(%d), Bound(%d) -> BoundOriginal(%d)", port, requestedport, boundport, boundport - portOffset);
							port = boundport - portOffset;
						}

						// Allocate Memory for Internal Data
						AdhocSocket * internal = (AdhocSocket*)malloc(sizeof(AdhocSocket));

						// Allocated Memory
						if (internal != NULL) {
							// Find Free Translator Index
							// FIXME: We should probably use an increasing index instead of looking for an empty slot from beginning if we want to simulate a real socket id
							int i = 0;
							for (; i < MAX_SOCKET; i++) if (adhocSockets[i] == NULL) break;

							// Found Free Translator Index
							if (i < MAX_SOCKET) {
								// Clear Memory
								memset(internal, 0, sizeof(AdhocSocket));

								// Socket Type
								internal->type = SOCK_PDP;
								internal->nonblocking = flag;
								internal->buffer_size = bufferSize;
								internal->isClient = isClient;

								// Fill in Data
								internal->data.pdp.id = usocket;
								internal->data.pdp.laddr = *saddr;
								internal->data.pdp.lport = port; //getLocalPort(usocket) - portOffset;

								// Link Socket to Translator ID
								adhocSockets[i] = internal;

								// Forward Port on Router
								//sceNetPortOpen("UDP", port);
								UPnP_Add(IP_PROTOCOL_UDP, isOriPort ? port : port + portOffset, port + portOffset); // g_PortManager.Add(IP_PROTOCOL_UDP, isOriPort ? port : port + portOffset, port + portOffset);

								// Switch to non-blocking for futher usage
								changeBlockingMode(usocket, 1);

								// Success
								INFO_LOG(Log::sceNet, "sceNetAdhocPdpCreate - PSP Socket id: %i, Host Socket id: %i", i + 1, usocket);
								return i + 1;
							}

							// Free Memory for Internal Data
							free(internal);
						}
					}

					// Close Socket
					closesocket(usocket);

					// Port not available (exclusively in use?)
					if (iResult == SOCKET_ERROR) {
						ERROR_LOG(Log::sceNet, "Socket error (%i) when binding port %u", socket_errno, ntohs(addr.sin_port));
						auto n = GetI18NCategory(I18NCat::NETWORKING);
						g_OSD.Show(OSDType::MESSAGE_ERROR, std::string(n->T("Failed to Bind Port")) + " " + std::to_string(port + portOffset) + "\n" + std::string(n->T("Please change your Port Offset")), 0.0f, "portbindfail");

						return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_PORT_NOT_AVAIL, "port not available");
					}
				}

				// Default to No-Space Error
				return hleLogDebug(Log::sceNet, ERROR_NET_NO_SPACE, "net no space");
			}

			// Invalid MAC supplied
			return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ADDR, "invalid address");
		}

		// Invalid Arguments were supplied
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
	}
	// Library is uninitialized
	return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "adhoc not initialized");
}

/**
 * Get Adhoc Parameter
 * @param parameter OUT: Adhoc Parameter
 * @return 0 on success or... ADHOCCTL_NOT_INITIALIZED, ADHOCCTL_INVALID_ARG
 */
static int sceNetAdhocctlGetParameter(u32 paramAddr) {
	char grpName[9] = { 0 };
	memcpy(grpName, parameter.group_name.data, ADHOCCTL_GROUPNAME_LEN);
	parameter.nickname.data[ADHOCCTL_NICKNAME_LEN - 1] = 0;
	DEBUG_LOG(Log::sceNet, "sceNetAdhocctlGetParameter(%08x) [Ch=%i][Group=%s][BSSID=%s][name=%s]", paramAddr, parameter.channel, grpName, mac2str(&parameter.bssid.mac_addr).c_str(), parameter.nickname.data);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_DISCONNECTED);
	}

	// Library initialized
	if (!netAdhocctlInited) {
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED);
	}

	auto ptr = PSPPointer<SceNetAdhocctlParameter>::Create(paramAddr);
	if (!ptr.IsValid())
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG);

	*ptr = parameter;
	ptr.NotifyWrite("NetAdhocctlGetParameter");
	return 0;
}

/**
 * Adhoc Emulator PDP Send Call
 * @param id Socket File Descriptor
 * @param daddr Target MAC Address
 * @param dport Target Port
 * @param data Data Payload
 * @param len Payload Length
 * @param timeout Send Timeout (microseconds)
 * @param flag Nonblocking Flag
 * @return 0 on success or... ADHOC_INVALID_ARG, ADHOC_NOT_INITIALIZED, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_INVALID_ADDR, ADHOC_INVALID_PORT, ADHOC_INVALID_DATALEN, ADHOC_SOCKET_ALERTED, ADHOC_TIMEOUT, ADHOC_THREAD_ABORTED, ADHOC_WOULD_BLOCK, NET_NO_SPACE, NET_INTERNAL
 */
static int NetAdhocPdpSendLiveNative(int id, const char *mac, u32 port, void *data, int len, int timeout, int flag);
// v0.8: the game's own unicast sends tell the room chat who the room partner is.
static int NetAdhocPdpSendLive(int id, const char *mac, u32 port, void *data, int len, int timeout, int flag) {
	const int result = NetAdhocPdpSendLiveNative(id, mac, port, data, len, timeout, flag);
	if (result == 0 && mac) NoteTekkenRoomChatSend(reinterpret_cast<const SceNetEtherAddr *>(mac), (u16)port);
	return result;
}
static int NetAdhocPdpSendLiveNative(int id, const char *mac, u32 port, void *data, int len, int timeout, int flag) {
	if (flag == 0) { // Prevent spamming Debug Log with retries of non-bocking socket
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpSend(%i, %s, %i, %p, %i, %i, %i) at %08x", id, mac2str((SceNetEtherAddr*)mac).c_str(), port, data, len, timeout, flag, currentMIPS->pc);
	} else {
		VERBOSE_LOG(Log::sceNet, "sceNetAdhocPdpSend(%i, %s, %i, %p, %i, %i, %i) at %08x", id, mac2str((SceNetEtherAddr*)mac).c_str(), port, data, len, timeout, flag, currentMIPS->pc);
	}
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1);
	}
	SceNetEtherAddr * daddr = (SceNetEtherAddr *)mac;
	uint16_t dport = (uint16_t)port;
	if (daddr && __NetAdhocRollbackPeerMuted(reinterpret_cast<const uint8_t *>(daddr))) {
		mutedPeerSendDrops.fetch_add(1);
		return 0;  // Ended rollback match: the opponent hears nothing.
	}

	//if (dport < 7) dport += 1341;

	// Really should flatten this with early outs, all this indentation is making me dizzy.

	// Library is initialized
	if (netAdhocInited) {
		// Valid Port
		if (dport != 0) {
			// Valid Data Length
			if (len >= 0) { // should we allow 0 size packet (for ping) ?
				// Valid Socket ID
				if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
					// Cast Socket
					auto socket = adhocSockets[id - 1];
					auto& pdpsocket = socket->data.pdp;
					socket->nonblocking = flag;

					// Valid Data Buffer
					if (data != NULL) {
						// Valid Destination Address
						if (daddr != NULL && !isZeroMAC(daddr)) {
							// Log Destination
							// Schedule Timeout Removal
							//if (flag) timeout = 0;

							// Apply Send Timeout Settings to Socket
							if (timeout > 0)
								setSockTimeout(pdpsocket.id, SO_SNDTIMEO, timeout);

							if (socket->flags & ADHOC_F_ALERTSEND) {
								socket->alerted_flags |= ADHOC_F_ALERTSEND;

								return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
							}

							// Single Target
							if (!isBroadcastMAC(daddr)) {
								// Fill in Target Structure
								struct sockaddr_in target {};
								target.sin_family = AF_INET;
								target.sin_port = htons(dport + portOffset);
								u16 finalPortOffset;

								// Get Peer IP. Some games (ie. Vulcanus Seek and Destroy) seems to try to send to zero-MAC (ie. 00:00:00:00:00:00) first before sending to the actual destination MAC.. So may be sending to zero-MAC has a special meaning? (ie. to peek send buffer availability may be?)
								if (resolveMAC((SceNetEtherAddr *)daddr, (uint32_t *)&target.sin_addr.s_addr, &finalPortOffset)) {
									// Some games (ie. PSP2) might try to talk to it's self, not sure if they talked through WAN or LAN when using public Adhoc Server tho
									target.sin_port = htons(dport + finalPortOffset);

									// Acquire Network Lock
									//_acquireNetworkLock();

									// Send Data. UDP are guaranteed to be sent as a whole or nothing(failed if len > SO_MAX_MSG_SIZE), and never be partially sent/recv
									int sent = 0;
									int error = 0;
									if (serverHasRelay) {
										sent = pdp_send_postoffice(id - 1, daddr, dport, data, len);
										if (sent == 0) {
											sent = len;
										} else {
											sent = SOCKET_ERROR;
											error = EAGAIN;
										}
									} else {
										sent = sendto(pdpsocket.id, (const char *)data, len, MSG_NOSIGNAL, (struct sockaddr*)&target, sizeof(target));
										error = socket_errno;
									}

									if (sent == SOCKET_ERROR) {
										// Simulate blocking behaviour with non-blocking socket
										if (!flag && (error == EAGAIN || error == EWOULDBLOCK)) {
											u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | pdpsocket.id;
											if (sendTargetPeers.find(threadSocketId) != sendTargetPeers.end()) {
												DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpSend[%i:%u]: Socket(%d) is Busy!", id, getLocalPort(pdpsocket.id), pdpsocket.id);
												return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_BUSY, "busy?");
											}

											AdhocSendTargets dest = { len, {}, false };
											dest.peers.push_back({ target.sin_addr.s_addr, dport, finalPortOffset, *daddr });
											sendTargetPeers[threadSocketId] = dest;
											return WaitBlockingAdhocSocket(threadSocketId, PDP_SEND, id, data, nullptr, timeout, nullptr, nullptr, "pdp send");
										}

										DEBUG_LOG(Log::sceNet, "Socket Error (%i) on sceNetAdhocPdpSend[%i:%u->%u] (size=%i)", error, id, getLocalPort(pdpsocket.id), ntohs(target.sin_port), len);
									}
									//changeBlockingMode(socket->id, 0);

									// Free Network Lock
									//_freeNetworkLock();

									hleEatMicro(50); // Can be longer than 1ms tho
									// Sent Data
									if (sent >= 0) {
										DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpSend[%i:%u]: Sent %u bytes to %s:%u\n", id, getLocalPort(pdpsocket.id), sent, ip2str(target.sin_addr).c_str(), ntohs(target.sin_port));

										// Success
										return 0; // sent; // MotorStorm will try to resend if return value is not 0
									}

									// Non-Blocking
									if (flag)
										return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");

									// Does PDP can Timeout? There is no concept of Timeout when sending UDP due to no ACK, but might happen if the socket buffer is full, not sure about PDP since some games did use the timeout arg
									return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_TIMEOUT, "timeout?"); // SCE_NET_ADHOC_ERROR_INVALID_ADDR;
								}
								VERBOSE_LOG(Log::sceNet, "sceNetAdhocPdpSend[%i:%u]: Unknown Target Peer %s:%u (faking success)\n", id, getLocalPort(pdpsocket.id), mac2str(daddr).c_str(), ntohs(target.sin_port));
								return 0; // faking success
							}

							// Broadcast Target
							else {
								// Acquire Network Lock
								//_acquireNetworkLock();

#ifdef BROADCAST_TO_LOCALHOST
								//// Get Local IP Address
								//union SceNetApctlInfo info; if (sceNetApctlGetInfo(PSP_NET_APCTL_INFO_IP, &info) == 0) {
								//	// Fill in Target Structure
								//	SceNetInetSockaddrIn target;
								//	target.sin_family = AF_INET;
								//	sceNetInetInetAton(info.ip, &target.sin_addr);
								//	target.sin_port = sceNetHtons(dport);
								//
								//	// Send Data
								//	sceNetInetSendto(socket->id, data, len, ((flag != 0) ? (INET_MSG_DONTWAIT) : (0)), (SceNetInetSockaddr *)&target, sizeof(target));
								//}
#endif

								// Acquire Peer Lock
								peerlock.lock();
								AdhocSendTargets dest = { len, {}, true };
								// Iterate Peers
								SceNetAdhocctlPeerInfo* peer = friends;
								for (; peer != NULL; peer = peer->next) {
									// Does Skipping sending to timed out friends could cause desync when players moving group at the time MP game started?
									if (peer->last_recv == 0)
										continue;

									dest.peers.push_back({ peer->ip_addr, dport, peer->port_offset, peer->mac_addr });
								}
								// Free Peer Lock
								peerlock.unlock();

								// Send Data
								// Simulate blocking behaviour with non-blocking socket
								if (!flag) {
									u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | pdpsocket.id;
									if (sendTargetPeers.find(threadSocketId) != sendTargetPeers.end()) {
										DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpSend[%i:%u](BC): Socket(%d) is Busy!", id, getLocalPort(pdpsocket.id), pdpsocket.id);
										return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_BUSY, "busy?");
									}

									sendTargetPeers[threadSocketId] = dest;
									return WaitBlockingAdhocSocket(threadSocketId, PDP_SEND, id, data, nullptr, timeout, nullptr, nullptr, "pdp send broadcast");
								}
								// Non-blocking
								else {
									// Iterate Peers
									for (auto& peer : dest.peers) {
										// Fill in Target Structure
										struct sockaddr_in target {};
										target.sin_family = AF_INET;
										target.sin_addr.s_addr = peer.ip;
										target.sin_port = htons(dport + peer.portOffset);

										int sent = 0;
										int error = 0;
										if (serverHasRelay) {
											sent = pdp_send_postoffice(id - 1, &peer.mac, dport, data, len);
											if (sent == 0){
												sent = len;
											} else {
												sent = SOCKET_ERROR;
												error = EAGAIN;
											}
										} else {
											sent = sendto(pdpsocket.id, (const char *)data, len, MSG_NOSIGNAL, (struct sockaddr*)&target, sizeof(target));
											error = socket_errno;
										}

										if (sent == SOCKET_ERROR) {
											DEBUG_LOG(Log::sceNet, "Socket Error (%i) on sceNetAdhocPdpSend[%i:%u->%u](BC) [size=%i]", error, id, getLocalPort(pdpsocket.id), ntohs(target.sin_port), len);
										}

										if (sent >= 0) {
											DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpSend[%i:%u](BC): Sent %u bytes to %s:%u\n", id, getLocalPort(pdpsocket.id), sent, ip2str(target.sin_addr).c_str(), ntohs(target.sin_port));
										}
									}
								}

								//changeBlockingMode(socket->id, 0);

								// Free Network Lock
								//_freeNetworkLock();

								hleEatMicro(50);
								// Success, Broadcast never fails!
								return 0; // len;
							}
						}

						// Invalid Destination Address
						return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ADDR, "invalid address");
					}

					// Invalid Argument
					return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
				}

				// Invalid Socket ID
				return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
			}

			// Invalid Data Length
			return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_DATALEN, "invalid data length");
		}

		// Invalid Destination Port
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_PORT, "invalid port");
	}

	// Library is uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

/**
 * Adhoc Emulator PDP Receive Call
 * @param id Socket File Descriptor
 * @param saddr OUT: Source MAC Address
 * @param sport OUT: Source Port
 * @param buf OUT: Received Data. The caller has to provide enough space (the whole socket buffer size?) to fully read the available packet.
 * @param len IN: Buffer Size OUT: Received Data Length
 * @param timeout Receive Timeout
 * @param flag Nonblocking Flag
 * @return 0 (or Number of bytes received?) on success or... ADHOC_INVALID_ARG, ADHOC_NOT_INITIALIZED, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_SOCKET_ALERTED, ADHOC_WOULD_BLOCK, ADHOC_TIMEOUT, ADHOC_NOT_ENOUGH_SPACE, ADHOC_THREAD_ABORTED, NET_INTERNAL
 */
static int NetAdhocPdpRecvLiveNative(int id, void *addr, void * port, void *buf, void *dataLength, u32 timeout, int flag);
// v0.8: room chat sends and receives ride on the game's own receive polling.
static int NetAdhocPdpRecvLive(int id, void *addr, void * port, void *buf, void *dataLength, u32 timeout, int flag) {
	PumpTekkenRoomChat();
	return NetAdhocPdpRecvLiveNative(id, addr, port, buf, dataLength, timeout, flag);
}
static int NetAdhocPdpRecvLiveNative(int id, void *addr, void * port, void *buf, void *dataLength, u32 timeout, int flag) {
	if (tekkenRoundWire.Live()) tekkenRoundWire.ingress.lastReceiveSocket = id;
	if (auto *diagnostics = RoundWireIngressForSocket(id)) {
		if (flag == 0) ++diagnostics->blockingRecvCalls;
		else ++diagnostics->nonblockingRecvCalls;
	}
	if (flag == 0) { // Prevent spamming Debug Log with retries of non-bocking socket
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpRecv(%i, %p, %p, %p, %p, %i, %i) at %08x", id, addr, port, buf, dataLength, timeout, flag, currentMIPS->pc);
	} else {
		VERBOSE_LOG(Log::sceNet, "sceNetAdhocPdpRecv(%i, %p, %p, %p, %p, %i, %i) at %08x", id, addr, port, buf, dataLength, timeout, flag, currentMIPS->pc);
	}

	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1);
	}

	SceNetEtherAddr *saddr = (SceNetEtherAddr *)addr;
	uint16_t * sport = (uint16_t *)port; //Looking at Quake3 sourcecode (net_adhoc.c) this is an "int" (32bit) but changing here to 32bit will cause FF-Type0 to see duplicated Host (thinking it was from a different host)
	int * len = (int *)dataLength;
	if (netAdhocInited) {
		// Valid Socket ID
		if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
			// Cast Socket
			auto socket = adhocSockets[id - 1];
			auto& pdpsocket = socket->data.pdp;
			socket->nonblocking = flag;

			// Valid Arguments
			if (saddr != NULL && port != NULL && buf != NULL && len != NULL) {
#ifndef PDP_DIRTY_MAGIC
				// Schedule Timeout Removal
				//if (flag == 1) timeout = 0;
#else
				// Nonblocking Simulator
				int wouldblock = 0;

				// Minimum Timeout
				uint32_t mintimeout = minSocketTimeoutUS; // 250000;

				// Nonblocking Call
				if (flag == 1) {
					// Erase Nonblocking Flag
					flag = 0;

					// Set Wouldblock Behaviour
					wouldblock = 1;

					// Set Minimum Timeout (250ms)
					if (timeout < mintimeout) timeout = mintimeout;
				}
#endif

				// Apply Receive Timeout Settings to Socket. Let's not wait forever (0 = indefinitely)
				if (timeout > 0)
					setSockTimeout(pdpsocket.id, SO_RCVTIMEO, timeout);

				if (socket->flags & ADHOC_F_ALERTRECV) {
					socket->alerted_flags |= ADHOC_F_ALERTRECV;

					return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
				}

				// Sender Address
				struct sockaddr_in sin;
				socklen_t sinlen;

				// Acquire Network Lock
				//_acquireNetworkLock();

				SceNetEtherAddr mac;
				int received = 0;
				int error = 0;

				if (serverHasRelay) {
					while(1) {
						int next_size = pdp_peek_next_size_postoffice(id - 1);
						if (next_size == 0) {
							// no next packet
							received = SOCKET_ERROR;
							error = EAGAIN;
							break;
						}
						if (next_size > *len) {
							if (auto *diagnostics = RoundWireIngressForSocket(id)) {
								++diagnostics->oversized; diagnostics->lastCapacity = *len;
							}
							// next is larger than current buffer
							*len = next_size;
							return SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE;
						}
						received = pdp_recv_postoffice(id - 1, saddr, sport, buf, len);
						if (received == 0) {
							// we got data
							hleEatMicro(50);
							return 0;
						}
						received = SOCKET_ERROR;
						error = EAGAIN;
						break;
					}
				} else {
					int disCnt = 16;
					while (--disCnt > 0)
					{
						// Receive Data. PDP always sent in full size or nothing(failed), recvfrom will always receive in full size as requested (blocking) or failed (non-blocking). If available UDP data is larger than buffer, excess data is lost.
						// Should peek first for the available data size if it's more than len return SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE along with required size in len to prevent losing excess data
						// On Windows: MSG_TRUNC are not supported on recvfrom (socket error WSAEOPNOTSUPP), so we use dummy buffer as an alternative
						sinlen = sizeof(sin);
						memset(&sin, 0, sinlen);
						received = recvfrom(pdpsocket.id, dummyPeekBuf64k, dummyPeekBuf64kSize, MSG_PEEK | MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
						error = socket_errno;
						// Discard packets from IP that can't be translated into MAC address to prevent confusing the game, since the sender MAC won't be updated and may contains invalid/undefined value.
						// TODO: In order to discard packets from unresolvable IP (can't be translated into player's MAC) properly, we'll need to manage the socket buffer ourself,
						//       by reading the whole available data, separates each datagram and discard unresolvable one, so we can calculate the correct number of available data to recv on GetPdpStat too.
						//       We may also need to implement encryption (or a simple checksum will do) in order to validate the packet to findout whether it came from PPSSPP or a different App that may be sending/broadcasting data to the same port being used by a game
						//       (in case the IP was resolvable but came from a different App, which will need to be discarded too)
						// Note: Looping to check too many packets (ie. contiguous) to discard per one non-blocking PdpRecv syscall may cause a slow down
						if (received != SOCKET_ERROR && (!resolveIP(sin.sin_addr.s_addr, &mac) || DropMutedReceive(&mac))) {
							// Remove the packet from socket buffer
							sinlen = sizeof(sin);
							memset(&sin, 0, sinlen);
							recvfrom(pdpsocket.id, dummyPeekBuf64k, dummyPeekBuf64kSize, MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
							if (flag) {
								VERBOSE_LOG(Log::sceNet, "%08x=sceNetAdhocPdpRecv: would block (disc)", SCE_NET_ADHOC_ERROR_WOULD_BLOCK); // Temporary fix to avoid a crash on the Logs due to trying to Logs syscall's argument from another thread (ie. AdhocMatchingInput thread)
								return SCE_NET_ADHOC_ERROR_WOULD_BLOCK; // hleLogSuccessVerboseX(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block (disc)");
							}
							else {
								// Simulate blocking behaviour with non-blocking socket, and discard more unresolvable packets until timeout reached
								u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | pdpsocket.id;
								return WaitBlockingAdhocSocket(threadSocketId, PDP_RECV, id, buf, len, timeout, saddr, sport, "pdp recv (disc)");
							}
						}
						else
							break;
					}
				}

				// At this point we assumed that the packet is a valid PPSSPP packet
				if (received != SOCKET_ERROR && *len < received) {
					INFO_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Peeked %u/%u bytes from %s:%u\n", id, getLocalPort(pdpsocket.id), received, *len, ip2str(sin.sin_addr).c_str(), ntohs(sin.sin_port));

					if (received > 0 && *len > 0)
						memcpy(buf, dummyPeekBuf64k, std::min(received, *len));

					// Return the actual available data size
					*len = received;

					// Provide Sender Information
					*saddr = mac;
					*sport = ntohs(sin.sin_port) - portOffset;

					// Update last recv timestamp, may cause disconnection not detected properly tho
					peerlock.lock();
					auto peer = findFriend(&mac);
					if (peer != NULL) peer->last_recv = CoreTiming::GetGlobalTimeUsScaled();
					peerlock.unlock();

					return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE, "not enough space");
				}

				if (!serverHasRelay) {
					sinlen = sizeof(sin);
					memset(&sin, 0, sinlen);
					// On Windows: Socket Error 10014 may happen when buffer size is less than the minimum allowed/required (ie. negative number on Vulcanus Seek and Destroy), the address is not a valid part of the user address space (ie. on the stack or when buffer overflow occurred), or the address is not properly aligned (ie. multiple of 4 on 32bit and multiple of 8 on 64bit) https://stackoverflow.com/questions/861154/winsock-error-code-10014
					{
						RollbackWriteTracker::HostWriteScope hostWrite(buf, (size_t)std::max(0, *len));
						received = recvfrom(pdpsocket.id, (char*)buf, std::max(0, *len), MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
					}
					error = socket_errno;
				}

				// On Windows: recvfrom on UDP can get error WSAECONNRESET when previous sendto's destination is unreachable (or destination port is not bound), may need to disable SIO_UDP_CONNRESET
				if (received == SOCKET_ERROR && (error == EAGAIN || error == EWOULDBLOCK || error == ECONNRESET)) {
					if (flag == 0) {
						// Simulate blocking behaviour with non-blocking socket
						u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | pdpsocket.id;
						return WaitBlockingAdhocSocket(threadSocketId, PDP_RECV, id, buf, len, timeout, saddr, sport, "pdp recv");
					}

					VERBOSE_LOG(Log::sceNet, "%08x=sceNetAdhocPdpRecv: would block", SCE_NET_ADHOC_ERROR_WOULD_BLOCK); // Temporary fix to avoid a crash on the Logs due to trying to Logs syscall's argument from another thread (ie. AdhocMatchingInput thread)
					return SCE_NET_ADHOC_ERROR_WOULD_BLOCK; // hleLogSuccessVerboseX(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");
				}

				hleEatMicro(50);
				// Received Data. UDP can also receives 0 data, while on TCP 0 data = connection gracefully closed, but not sure about PDP tho
				if (received >= 0) {
					DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Received %u bytes from %s:%u\n", id, getLocalPort(pdpsocket.id), received, ip2str(sin.sin_addr).c_str(), ntohs(sin.sin_port));

					// Find Peer MAC
					if (resolveIP(sin.sin_addr.s_addr, &mac)) {
						// Provide Sender Information
						*saddr = mac;
						*sport = ntohs(sin.sin_port) - portOffset;

						// Save Length
						*len = received; // Kurok homebrew seems to use the new value of len than returned value as data length

						// Update last recv timestamp, may cause disconnection not detected properly tho
						peerlock.lock();
						auto peer = findFriend(&mac);
						if (peer != NULL) peer->last_recv = CoreTiming::GetGlobalTimeUsScaled();
						peerlock.unlock();

						// Free Network Lock
						//_freeNetworkLock();

						// Return Success. According to pspsdk-1.0+beta2 returned value is Number of bytes received, but JPCSP returning 0?
						return 0; //received; // Returning number of bytes received will cause KH BBS unable to see the game event/room
					}

					// Free Network Lock
					//_freeNetworkLock();

					//free(tmpbuf);

					// Receiving data from unknown peer? Should never reached here! Unless the Peeked's packet was different than the Recved one (which mean there is a problem)
					WARN_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Received %i bytes from Unknown Peer %s:%u", id, getLocalPort(pdpsocket.id), received, ip2str(sin.sin_addr).c_str(), ntohs(sin.sin_port));
					if (flag) {
						VERBOSE_LOG(Log::sceNet, "%08x=sceNetAdhocPdpRecv: would block (problem)", SCE_NET_ADHOC_ERROR_WOULD_BLOCK); // Temporary fix to avoid a crash on the Logs due to trying to Logs syscall's argument from another thread (ie. AdhocMatchingInput thread)
						return SCE_NET_ADHOC_ERROR_WOULD_BLOCK; // hleLogSuccessVerboseX(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block (problem)");
					}
				}

				// Free Network Lock
				//_freeNetworkLock();

#ifdef PDP_DIRTY_MAGIC
				// Restore Nonblocking Flag for Return Value
				if (wouldblock) flag = 1;
#endif

				DEBUG_LOG(Log::sceNet, "sceNetAdhocPdpRecv[%i:%u]: Result:%i (Error:%i)", id, pdpsocket.lport, received, error);

				// Unexpected error (other than EAGAIN/EWOULDBLOCK/ECONNRESET) or in case the Peeked's packet was different than Recved one, treated as Timeout?
				return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_TIMEOUT, "timeout?");
			}

			// Invalid Argument
			return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
		}

		// Invalid Socket ID
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
	}

	// Library is uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

int NetAdhoc_SetSocketAlert(int id, s32_le flag) {
	if (id < 1 || id > MAX_SOCKET || adhocSockets[id - 1] == NULL)
		return SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID;

	// FIXME: Should we check for valid Alert Flags and/or Mask them? Should we return an error if we found an invalid flag?
	s32_le flg = flag & ADHOC_F_ALERTALL;

	adhocSockets[id - 1]->flags = flg;
	adhocSockets[id - 1]->alerted_flags = 0;

	return 0;
}

// Flags seems to be bitmasks of ADHOC_F_ALERT... (need more games to test this)
int sceNetAdhocSetSocketAlert(int id, int flag) {
 	WARN_LOG_REPORT_ONCE(sceNetAdhocSetSocketAlert, Log::sceNet, "UNTESTED sceNetAdhocSetSocketAlert(%d, %08x) at %08x", id, flag, currentMIPS->pc);

	int retval = NetAdhoc_SetSocketAlert(id, flag);
	return hleDelayResult(hleLogDebug(Log::sceNet, retval), "set socket alert delay", 1000);
}

static bool postoffice_can_recv_or_listen_has_request(int idx) {
	AdhocSocket *internal = adhocSockets[idx];
	if (internal->type == SOCK_PTP) {
		if (internal->data.ptp.state == ADHOC_PTP_STATE_LISTEN) {
			void *ptp_listen_handle = ptp_listen_postoffice_recover(idx);
			if (ptp_listen_handle == NULL) {
				return false;
			}
			int has_request = ptp_listen_has_request(ptp_listen_handle);
			if (has_request == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
				internal->postofficeHandle = NULL;
				ptp_listen_close(ptp_listen_handle);
				return false;
			}
			if (has_request) {
				return true;
			}
		} else if (internal->data.ptp.state == ADHOC_PTP_STATE_ESTABLISHED) {
			void *ptp_handle = internal->postofficeHandle;
			if (ptp_handle == NULL) {
				return false;
			}
			int peek_len = ptp_peek_next_size(ptp_handle);
			if (peek_len == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
				return false;
			}
			if (peek_len > 0) {
				return true;
			}
		}
	} else {
		void *pdp_handle = pdp_postoffice_recover(idx);
		if (pdp_handle == NULL){
			return false;
		}
		int peek_len = pdp_buffered_data_size(pdp_handle);
		if (peek_len == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD) {
			pdp_postoffice_retire(idx, __func__);
			return false;
		}
		if (peek_len > 0) {
			return true;
		}
	}
	return false;
}

static bool postoffice_can_send(int idx) {
	AdhocSocket *internal = adhocSockets[idx];
	if (internal->type == SOCK_PTP && internal->data.ptp.state == ADHOC_PTP_STATE_ESTABLISHED) {
		void *ptp_handle = internal->postofficeHandle;
		if (ptp_handle == NULL) {
			return false;
		}
		if (ptp_is_dead(ptp_handle)) {
			return false;
		}
		return ptp_send_buf_not_full(ptp_handle);
	} else {
		void *pdp_handle = pdp_postoffice_recover(idx);
		if (pdp_handle == NULL){
			return false;
		}
		if (pdp_is_dead(pdp_handle)) {
			pdp_postoffice_retire(idx, __func__);
			return false;
		}
		return pdp_send_buf_not_full(pdp_handle);
	}
	return false;
}

int PollAdhocSocket(SceNetAdhocPollSd* sds, int count, int timeout, int nonblock) {
	if (PdpEffectsBlockUnrecorded("Socket poll during a pending-callback effect window")) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}
	//WSAPoll only available for Vista or newer, so we'll use an alternative way for XP since Windows doesn't have poll function like *NIX
	fd_set readfds, writefds, exceptfds;
	int fd;
	int maxfd = 0;
	FD_ZERO(&readfds); FD_ZERO(&writefds); FD_ZERO(&exceptfds);

	for (int i = 0; i < count; i++) {
		sds[i].revents = 0;
		// Fill in Socket ID
		if (sds[i].id > 0 && sds[i].id <= MAX_SOCKET && adhocSockets[sds[i].id - 1] != NULL) {
			auto sock = adhocSockets[sds[i].id - 1];
			if (!sock) {
				return SCE_NET_ADHOC_ERROR_SOCKET_DELETED;
			}

			if (serverHasRelay) {
				continue;
			} else {
				if (sock->type == SOCK_PTP) {
					fd = sock->data.ptp.id;
				}
				else {
					fd = sock->data.pdp.id;
				}
			}

			if (fd > maxfd) maxfd = fd;
			FD_SET(fd, &readfds);
			FD_SET(fd, &writefds);
			FD_SET(fd, &exceptfds);
		}
	}
	timeval tmout;
	tmout.tv_sec = timeout / 1000000; // seconds
	tmout.tv_usec = (timeout % 1000000); // microseconds
	int affectedsockets = 0;
	if (!serverHasRelay)
		affectedsockets = select(maxfd + 1, &readfds, &writefds, &exceptfds, &tmout);
	if (affectedsockets >= 0) {
		affectedsockets = 0;
		for (int i = 0; i < count; i++) {
			if (sds[i].id > 0 && sds[i].id <= MAX_SOCKET && adhocSockets[sds[i].id - 1] != NULL) {
				auto sock = adhocSockets[sds[i].id - 1];

				if (!serverHasRelay) {
					if (sock->type == SOCK_PTP) {
						fd = sock->data.ptp.id;
					}
					else {
						fd = sock->data.pdp.id;
					}
				}
				if (serverHasRelay) {
					if ((sds[i].events & ADHOC_EV_RECV) && postoffice_can_recv_or_listen_has_request(sds[i].id - 1))
						sds[i].revents |= ADHOC_EV_RECV;
					if ((sds[i].events & ADHOC_EV_SEND) && postoffice_can_send(sds[i].id - 1))
						sds[i].revents |= ADHOC_EV_SEND;
				} else {
					if ((sds[i].events & ADHOC_EV_RECV) && FD_ISSET(fd, &readfds))
						sds[i].revents |= ADHOC_EV_RECV;
					if ((sds[i].events & ADHOC_EV_SEND) && FD_ISSET(fd, &writefds))
						sds[i].revents |= ADHOC_EV_SEND;
					if (sock->alerted_flags)
						sds[i].revents |= ADHOC_EV_ALERT;
				}
				// Mask certain revents bits with events bits
				sds[i].revents &= sds[i].events;

				if (sock->type == SOCK_PTP) {
					// FIXME: Should we also make use "retry_interval" for ADHOC_EV_ACCEPT, similar to ADHOC_EV_CONNECT ?
					if ((sds[i].events & ADHOC_EV_ACCEPT) && sock->data.ptp.state == ADHOC_PTP_STATE_LISTEN) {
						if (serverHasRelay) {
							if (postoffice_can_recv_or_listen_has_request(sds[i].id - 1))
								sds[i].revents |= ADHOC_EV_ACCEPT;
						} else {
							if (FD_ISSET(fd, &readfds))
								sds[i].revents |= ADHOC_EV_ACCEPT;
						}
					}
					// Fate Unlimited Codes and Carnage Heart EXA relies on AdhocPollSocket in order to retry a failed PtpConnect, but the interval must not be too long (about 1 frame before state became Established by GetPtpStat) for Bleach Heat the Soul 7 to work properly.
					else if ((sds[i].events & ADHOC_EV_CONNECT) && ((sock->data.ptp.state == ADHOC_PTP_STATE_CLOSED && sock->attemptCount == 0) ||
						(sock->data.ptp.state == ADHOC_PTP_STATE_SYN_SENT && (static_cast<s64>(CoreTiming::GetGlobalTimeUsScaled() - sock->lastAttempt) > 1000/*std::max(1000, sock->retry_interval - 60000)*/)))) {

						sds[i].revents |= ADHOC_EV_CONNECT;
					}
					// Check for socket state (already disconnected/closed by remote peer, already closed/deleted, not a socket or not opened/connected yet?)
					// Raise ADHOC_EV_DISCONNECT, ADHOC_EV_DELETE, ADHOC_EV_INVALID on revents regardless of events as needed (similar to POLLHUP, POLLERR, and POLLNVAL on posix poll)
					if (sock->data.ptp.state == ADHOC_PTP_STATE_CLOSED) {
						if (sock->attemptCount > 0) {
							sds[i].revents |= ADHOC_EV_DISCONNECT; // remote peer has closed the socket
						}
					}
				}

				if (sock->flags & ADHOC_F_ALERTPOLL) {
					sock->alerted_flags |= ADHOC_F_ALERTPOLL;

					return SCE_NET_ADHOC_ERROR_SOCKET_ALERTED;
				}
			}
			else {
				sds[i].revents |= ADHOC_EV_INVALID;
			}
			if (sds[i].revents) affectedsockets++;
		}
	}
	else {
		// FIXME: Does AdhocPollSocket can return any error code other than SCE_NET_ADHOC_ERROR_EXCEPTION_EVENT on blocking/non-blocking mode?
		/*if (nonblock)
			affectedsockets = SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
		else
			affectedsockets = SCE_NET_ADHOC_ERROR_TIMEOUT;
		*/
		affectedsockets = SCE_NET_ADHOC_ERROR_EXCEPTION_EVENT;
	}
	return affectedsockets;
}

int sceNetAdhocPollSocket(u32 socketStructAddr, int count, int timeout, int nonblock) { // timeout in microseconds
	DEBUG_LOG_REPORT_ONCE(sceNetAdhocPollSocket, Log::sceNet, "UNTESTED sceNetAdhocPollSocket(%08x, %i, %i, %i) at %08x", socketStructAddr, count, timeout, nonblock, currentMIPS->pc);
	// Library is initialized
	if (netAdhocInited)
	{
		SceNetAdhocPollSd * sds = NULL;
		if (Memory::IsValidAddress(socketStructAddr)) sds = (SceNetAdhocPollSd *)Memory::GetPointerOrException(socketStructAddr);

		// Valid Arguments
		if (sds != NULL && count > 0)
		{
			// Socket Check
			for (int i = 0; i < count; i++) {
				// Invalid Socket
				if (sds[i].id < 1 || sds[i].id > MAX_SOCKET || adhocSockets[sds[i].id - 1] == NULL)
					return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
			}

			// Nonblocking Mode
			if (nonblock)
				timeout = 0;

			if (count > (int)FD_SETSIZE)
				count = FD_SETSIZE; // return 0; //SCE_NET_ADHOC_ERROR_INVALID_ARG

			// Acquire Network Lock
			//acquireNetworkLock();

			// Poll Sockets
			//int affectedsockets = sceNetInetPoll(isds, count, timeout);
			int affectedsockets = 0;
			if (nonblock)
				affectedsockets = PollAdhocSocket(sds, count, 0, nonblock);
			else {
				// Simulate blocking behaviour with non-blocking socket
				// Borrowing some arguments to pass some parameters. The dummy WaitID(count+1) might not be unique thus have duplicate possibilities if there are multiple thread trying to poll the same numbers of socket at the same time
				u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | (count + 1ULL);
				return WaitBlockingAdhocSocket(threadSocketId, ADHOC_POLL_SOCKET, count, sds, nullptr, timeout, nullptr, nullptr, "adhoc pollsocket");
			}

			// Free Network Lock
			//freeNetworkLock();

			// No Events generated
			// Non-blocking mode
			// Bleach 7 seems to use nonblocking and check the return value > 0, or 0x80410709 (SCE_NET_ADHOC_ERROR_WOULD_BLOCK), also 0x80410717 (SCE_NET_ADHOC_ERROR_EXCEPTION_EVENT), when using prx files on JPCSP it can return 0
			if (affectedsockets >= 0) {
				if (affectedsockets > 0) {
					for (int i = 0; i < count; i++) {
						if (sds[i].id > 0 && sds[i].id <= MAX_SOCKET && adhocSockets[sds[i].id - 1] != NULL) {
							auto sock = adhocSockets[sds[i].id - 1];
							if (sock->type == SOCK_PTP)
								VERBOSE_LOG(Log::sceNet, "Poll PTP Socket Id: %d (%d), events: %08x, revents: %08x - state: %d", sds[i].id, sock->data.ptp.id, sds[i].events, sds[i].revents, sock->data.ptp.state);
							else
								VERBOSE_LOG(Log::sceNet, "Poll PDP Socket Id: %d (%d), events: %08x, revents: %08x", sds[i].id, sock->data.pdp.id, sds[i].events, sds[i].revents);
						}
					}
				}
				// Workaround to get 30 FPS instead of the too fast 60 FPS on Fate Unlimited Codes, it's abit absurd for a non-blocking call to have this much delay tho, and hleDelayResult doesn't works as good as hleEatMicro for this workaround.
				hleEatMicro(50); // hleEatMicro(7500); // normally 1ms, but using 7.5ms here seems to show better result for Bleach Heat the Soul 7 and other games with too high FPS, but may have a risk of slowing down games that already runs at normal FPS? (need more games to test this)
				return hleLogDebug(Log::sceNet, affectedsockets, "success");
			}
			//else if (nonblock && affectedsockets < 0)
			//	return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block"); // Is this error code valid for PollSocket? as it always returns 0 even when nonblock flag is set

			return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_EXCEPTION_EVENT, "exception event");
		}

		// Invalid Argument
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
	}

	// Library is uninitialized
	return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "adhoc not initialized");
}

static int pdp_delete_postoffice(int idx) {
	AdhocSocket *internal = adhocSockets[idx];
	if (internal->postofficeHandle != NULL) {
		pdp_delete(internal->postofficeHandle);
	}
	adhocSockets[idx] = NULL;
	free(internal);
	INFO_LOG(Log::sceNet, "%s: closed pdp socket with id %d", __func__, idx + 1);
	return 0;
}

int NetAdhocPdp_Delete(int id, int unknown) {
	if (PdpEffectsBlockUnrecorded("PDP socket deletion during a pending-callback effect window")) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}
	// The game closes its match socket after the disconnect: the next match
	// (even against the same player) talks normally.
	__NetAdhocMuteRollbackPeer(nullptr);
	__NetAdhocInvalidatePdpCheckpoints(__func__);
	// Library is initialized
	if (netAdhocInited) {
		// Valid Arguments
		if (id > 0 && id <= MAX_SOCKET) {
			// Cast Socket
			auto sock = adhocSockets[id - 1];

			// Valid Socket
			if (sock != NULL && sock->type == SOCK_PDP) {
				if (serverHasRelay)
					return pdp_delete_postoffice(id - 1);

				// Close Connection
				shutdown(sock->data.pdp.id, SD_RECEIVE);
				closesocket(sock->data.pdp.id);

				// Remove Port Forward from Router
				//sceNetPortClose("UDP", sock->lport);
				//g_PortManager.Remove(IP_PROTOCOL_UDP, isOriPort ? sock->lport : sock->lport + portOffset); // Let's not remove mapping in real-time as it could cause lags/disconnection when joining a room with slow routers

				// Free Memory
				free(sock);

				// Free Translation Slot
				adhocSockets[id - 1] = NULL;

				// Success
				return 0;
			}

			// Invalid Socket ID
			return SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID;
		}

		// Invalid Argument
		return SCE_NET_ADHOC_ERROR_INVALID_ARG;
	}

	// Library is uninitialized
	return SCE_NET_ADHOC_ERROR_NOT_INITIALIZED;
}

/**
 * Adhoc Emulator PDP Socket Delete
 * @param id Socket File Descriptor
 * @param flag Bitflags (Unused)
 * @return 0 on success or... ADHOC_INVALID_ARG, ADHOC_NOT_INITIALIZED, ADHOC_INVALID_SOCKET_ID
 */
static int sceNetAdhocPdpDelete(int id, int unknown) {
	// WLAN might be disabled in the middle of successfull multiplayer, but we still need to cleanup right?
	INFO_LOG(Log::sceNet, "sceNetAdhocPdpDelete(%d, %d) at %08x", id, unknown, currentMIPS->pc);
	/*
	if (!g_Config.bEnableWlan) {
		return 0;
	}
	*/

	return NetAdhocPdp_Delete(id, unknown);
}

static int sceNetAdhocctlGetAdhocId(u32 productStructAddr) {
	INFO_LOG(Log::sceNet, "sceNetAdhocctlGetAdhocId(%08x) at %08x", productStructAddr, currentMIPS->pc);

	if (!netAdhocctlInited)
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	auto productStruct = PSPPointer<SceNetAdhocctlAdhocId>::Create(productStructAddr);
	if (!productStruct.IsValid())
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG, "invalid arg");

	*productStruct = product_code;
	productStruct.NotifyWrite("NetAdhocctlGetAdhocId");

	return hleLogDebug(Log::sceNet, 0, "type = %d, code = %s", product_code.type, product_code.data);
}

// FIXME: Scan probably not a blocking function since there is ADHOCCTL_STATE_SCANNING state that can be polled by the game, right? But apparently it need to be delayed for Naruto Shippuden Ultimate Ninja Heroes 3
int sceNetAdhocctlScan() {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	INFO_LOG(Log::sceNet, "sceNetAdhocctlScan() at %08x", currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}

	// Library initialized
	if (netAdhocctlInited) {
		int us = adhocDefaultDelay;
		// FIXME: When tested with JPCSP + official prx files it seems when adhocctl in a connected state (ie. joined to a group) attempting to create/connect/join/scan will return a success (without doing anything?)
		if ((adhocctlState == ADHOCCTL_STATE_CONNECTED) || (adhocctlState == ADHOCCTL_STATE_GAMEMODE)) {
			// TODO: Valhalla Knights 2 need handler notification, but need to test this on games that doesn't use Adhocctl Handler too (not sure if there are games like that tho)
			notifyAdhocctlHandlers(ADHOCCTL_EVENT_ERROR, SCE_NET_ADHOCCTL_ERROR_ALREADY_CONNECTED);
			hleEatMicro(500);
			return hleLogDebug(Log::sceNet, 0);
		}

		// Only scan when in Disconnected state, otherwise AdhocServer will kick you out
		if (adhocctlState == ADHOCCTL_STATE_DISCONNECTED && !isAdhocctlBusy) {
			isAdhocctlBusy = true;
			g_adhocServerLoginFailed = false;
			isAdhocctlNeedLogin = true;
			adhocctlState = ADHOCCTL_STATE_SCANNING;
			adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;

			// Reset Networks/Group list to prevent other threads from using these soon to be replaced networks
			peerlock.lock();
			freeGroupsRecursive(networks);
			networks = NULL;
			peerlock.unlock();

			if (friendFinderRunning) {
				AdhocctlRequest req = { OPCODE_SCAN, {0} };
				return hleLogDebugOrError(Log::sceNet, WaitBlockingAdhocctlSocket(req, us, "adhocctl scan"));
			}
			else {
				adhocctlState = ADHOCCTL_STATE_DISCONNECTED;
			}

			// Return Success and let friendFinder thread to notify the handler when scan completed
			// Not delaying here may cause Naruto Shippuden Ultimate Ninja Heroes 3 to get disconnected when the mission started
			hleEatMicro(us);
			// FIXME: When tested using JPCSP + official prx files it seems sceNetAdhocctlScan switching to a different thread for at least 100ms after returning success and before executing the next line?
			return hleDelayResult(hleLogDebug(Log::sceNet, 0), "scan delay", adhocEventPollDelay);
		}

		// FIXME: Returning BUSY when previous adhocctl handler's callback is not fully executed yet, But returning success and notifying handler's callback with error (ie. ALREADY_CONNECTED) when previous adhocctl handler's callback is fully executed? Is there a case where error = BUSY sent through handler's callback?
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_BUSY, "busy");
	}

	// Library uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");
}

int sceNetAdhocctlGetScanInfo(u32 sizeAddr, u32 bufAddr) {
	s32_le *buflen = NULL;
	if (Memory::IsValidAddress(sizeAddr)) {
		buflen = (s32_le *)Memory::GetPointerOrException(sizeAddr);
	}
	SceNetAdhocctlScanInfoEmu *buf = NULL;
	if (Memory::IsValidAddress(bufAddr)) {
		buf = (SceNetAdhocctlScanInfoEmu *)Memory::GetPointerOrException(bufAddr);
	}

	INFO_LOG(Log::sceNet, "sceNetAdhocctlGetScanInfo([%08x]=%i, %08x) at %08x", sizeAddr, Memory::ReadUnchecked_U32(sizeAddr), bufAddr, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogWarning(Log::sceNet, 0, "WLAN off");
	}

	// Library initialized
	if (netAdhocctlInited) {
		// Minimum Argument
		if (buflen == NULL) return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;

		// Minimum Argument Requirements
		if (buflen != NULL) {
			// FIXME: Do we need to exclude Groups created by this device it's self?
			bool excludeSelf = false;

			// Multithreading Lock
			peerlock.lock();

			// FIXME: When already connected to a group GetScanInfo will return size = 0 ? or may be only hides the group created by it's self?
			if (adhocctlState == ADHOCCTL_STATE_CONNECTED || adhocctlState == ADHOCCTL_STATE_GAMEMODE) {
				*buflen = 0;
				DEBUG_LOG(Log::sceNet, "NetworkList [Available: 0] Already in a Group");
			}
			// Length Returner Mode
			else if (buf == NULL) {
				int availNetworks = countAvailableNetworks(excludeSelf);
				*buflen = availNetworks * sizeof(SceNetAdhocctlScanInfoEmu);
				DEBUG_LOG(Log::sceNet, "NetworkList [Available: %i]", availNetworks);
			}
			// Normal Information Mode
			else {
				// Clear Memory
				memset(buf, 0, *buflen);

				// Network Discovery Counter
				int discovered = 0;

				// Count requested Networks
				int requestcount = *buflen / sizeof(SceNetAdhocctlScanInfoEmu);

				// Minimum Argument Requirements
				if (requestcount > 0) {
					// Group List Element
					SceNetAdhocctlScanInfo * group = networks;

					// Iterate Group List
					for (; group != NULL && (!excludeSelf || !isLocalMAC(&group->bssid.mac_addr)) && discovered < requestcount; group = group->next) {
						// Copy Group Information
						//buf[discovered] = *group;
						buf[discovered].group_name = group->group_name;
						buf[discovered].bssid = group->bssid;
						buf[discovered].mode = group->mode;

						// Exchange Adhoc Channel
						// sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_ADHOC_CHANNEL, &buf[discovered].channel);

						// Fake Channel Number 1 on Automatic Channel (JPCSP use 11 as default). Ridge Racer 2 will ignore any groups with channel 0 or that doesn't matched with channel value returned from sceUtilityGetSystemParamInt (which mean sceUtilityGetSystemParamInt must not return channel 0 when connected to a network?)
						buf[discovered].channel = group->channel; //parameter.channel

						// Increase Discovery Counter
						discovered++;
					}

					// Link List
					for (int i = 0; i < discovered - 1; i++) {
						// Link Network
						buf[i].next = bufAddr + (sizeof(SceNetAdhocctlScanInfoEmu)*i) + sizeof(SceNetAdhocctlScanInfoEmu); // buf[i].next = &buf[i + 1];
					}

					// Fix Last Element
					if (discovered > 0) buf[discovered - 1].next = 0;
				}

				// Fix Size
				*buflen = discovered * sizeof(SceNetAdhocctlScanInfoEmu);
				DEBUG_LOG(Log::sceNet, "NetworkList [Requested: %i][Discovered: %i]", requestcount, discovered);
			}

			// Multithreading Unlock
			peerlock.unlock();

			hleEatMicro(200);
			// Return Success
			return hleLogDebug(Log::sceNet, 0);
		}

		// Generic Error
		return hleLogError(Log::sceNet, -1);
	}

	// Library uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED);
}

// TODO: How many handlers can the PSP actually have for Adhocctl?
// TODO: Should we allow the same handler to be added more than once?
// FIXME: Do all Adhocctl HLE returning 0 and expecting error code through callback handler if there were error, instead of returning error code through the HLE ?
static u32 sceNetAdhocctlAddHandler(u32 handlerPtr, u32 handlerArg) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	bool foundHandler = false;
	u32 retval = 0;
	AdhocctlHandler handler;
	memset(&handler, 0, sizeof(handler));

	while (adhocctlHandlers.find(retval) != adhocctlHandlers.end())
		++retval;

	handler.entryPoint = handlerPtr;
	handler.argument = handlerArg;

	for (auto it = adhocctlHandlers.begin(); it != adhocctlHandlers.end(); ++it) {
		if (it->second.entryPoint == handlerPtr) {
			foundHandler = true;
			break;
		}
	}

	if (!foundHandler && Memory::IsValidAddress(handlerPtr)) {
		if (adhocctlHandlers.size() >= MAX_ADHOCCTL_HANDLERS) {
			ERROR_LOG(Log::sceNet, "UNTESTED sceNetAdhocctlAddHandler(%x, %x): Too many handlers", handlerPtr, handlerArg);
			retval = SCE_NET_ADHOCCTL_ERROR_TOO_MANY_HANDLERS;
			return retval;
		}
		adhocctlHandlers[retval] = handler;
		INFO_LOG(Log::sceNet, "UNTESTED sceNetAdhocctlAddHandler(%x, %x): added handler %d", handlerPtr, handlerArg, retval);
	} else if(foundHandler) {
		ERROR_LOG(Log::sceNet, "UNTESTED sceNetAdhocctlAddHandler(%x, %x): Same handler already exists", handlerPtr, handlerArg);
		retval = 0; //Faking success
	} else {
		ERROR_LOG(Log::sceNet, "UNTESTED sceNetAdhocctlAddHandler(%x, %x): Invalid handler", handlerPtr, handlerArg);
		retval = SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}

	// The id to return is the number of handlers currently registered
	return hleNoLog(retval);
}

u32 NetAdhocctl_Disconnect() {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	// Library initialized
	if (netAdhocctlInited) {
		int iResult, error;
		// We might need to have at least 16ms (1 frame?) delay before the game calls the next Adhocctl syscall for Tekken 6 not to stuck when exiting Lobby
		hleEatMicro(16667);

		if (isAdhocctlBusy && CoreTiming::IsScheduled(adhocctlNotifyEvent)) {
			return SCE_NET_ADHOCCTL_ERROR_BUSY;
		}

		// Connected State (Adhoc Mode). Attempting to leave a group while not in a group will be kicked out by Adhoc Server (ie. some games tries to disconnect more than once within a short time)
		if (adhocctlState != ADHOCCTL_STATE_DISCONNECTED) {
			isAdhocctlBusy = true;

			// Clear Network Name
			memset(&parameter.group_name, 0, sizeof(parameter.group_name));

			// Set HUD Connection Status
			//setConnectionStatus(0);

			// Prepare Packet
			uint8_t opcode = OPCODE_DISCONNECT;

			// Acquire Network Lock
			//_acquireNetworkLock();

			// Send Disconnect Request Packet
			if (AdhocServerUdpLinked()) {
				iResult = AdhocServerUdpSend(&opcode, 1, &error);
			} else {
				iResult = send((int)metasocket, (const char*)&opcode, 1, MSG_NOSIGNAL);
				error = socket_errno;
			}

			// Sending may get socket error 10053 if the AdhocServer is already shutted down
			if (iResult == SOCKET_ERROR) {
				if (error != EAGAIN && error != EWOULDBLOCK) {
					ERROR_LOG(Log::sceNet, "Socket error (%i) when sending", error);
					// Set Disconnected State
					adhocctlState = ADHOCCTL_STATE_DISCONNECTED;
				}
				else if (friendFinderRunning) {
					AdhocctlRequest req = { OPCODE_DISCONNECT, {0} };
					WaitBlockingAdhocctlSocket(req, 0, "adhocctl disconnect");
				}
				else {
					// Set Disconnected State
					return SCE_NET_ADHOCCTL_ERROR_BUSY;
				}
			}

			// Free Network Lock
			//_freeNetworkLock();
		}

		// Multithreading Lock
		//peerlock.lock();

		// Clear Peer List, since games are moving to a different a group when the mission started may be we shouldn't free all peers yet
		int32_t peercount = 0;
		timeoutFriendsRecursive(friends, &peercount);
		INFO_LOG(Log::sceNet, "Marked for Timedout Peer List (%i)", peercount);
		// Delete Peer Reference
		//friends = NULL;

		// Clear Group List
		//freeGroupsRecursive(networks);

		// Delete Group Reference
		//networks = NULL;

		// Multithreading Unlock
		//peerlock.unlock();

		adhocctlCurrentMode = ADHOCCTL_MODE_NONE;
		// Notify Event Handlers (even if we weren't connected, not doing this will freeze games like God Eater, which expect this behaviour)
		// FIXME: When there are no handler the state will immediately became ADHOCCTL_STATE_DISCONNECTED ?
		// Note: Metal Gear Acid [2] never register a handler until it's successfully connected to a group and have a connected socket to other player, thus adhocctlHandlers is always empty here.
		notifyAdhocctlHandlers(ADHOCCTL_EVENT_DISCONNECT, 0);

		// Return Success, some games might ignore returned value and always treat it as success, otherwise repeatedly calling this function
		return 0;
	}

	// Library uninitialized
	return SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED;
}

int sceNetAdhocctlDisconnect() {
	// WLAN might be disabled in the middle of successfull multiplayer, but we still need to cleanup right?
	char grpName[9] = { 0 };
	memcpy(grpName, parameter.group_name.data, ADHOCCTL_GROUPNAME_LEN); // Copied to null-terminated var to prevent unexpected behaviour on Logs
	int ret = NetAdhocctl_Disconnect();
	return hleLogDebug(Log::sceNet, ret, "group=%s", grpName);
}

static u32 sceNetAdhocctlDelHandler(u32 handlerID) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "adhocctl not initialized");

	if (adhocctlHandlers.find(handlerID) != adhocctlHandlers.end()) {
		adhocctlHandlers.erase(handlerID);
		return hleLogInfo(Log::sceNet, 0);
	} else {
		return hleLogWarning(Log::sceNet, 0, "Invalid Handler ID");
	}
}

int NetAdhocctl_Term() {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	if (netAdhocctlInited) {
		if (adhocctlState != ADHOCCTL_STATE_DISCONNECTED) {
			// Note: This might block current thread if the first attempt to send OPCODE_DISCONNECT to AdhocServer failed with EAGAIN error
			if (netAdhocGameModeEntered)
				NetAdhocctl_ExitGameMode();
			else
				NetAdhocctl_Disconnect();
		}

		// Terminate Adhoc Threads
		friendFinderRunning = false;
		if (friendFinderThread.joinable()) {
			friendFinderThread.join();
		}

		// TODO: May need to block current thread to make sure all Adhocctl callbacks have been fully executed before terminating Adhoc PSPThread (ie. threadAdhocID).

		// Clear GameMode resources
		NetAdhocGameMode_DeleteMaster();
		deleteAllGMB();

		// Clear Peer List
		int32_t peercount = 0;
		freeFriendsRecursive(friends, &peercount);
		INFO_LOG(Log::sceNet, "Cleared Peer List (%i)", peercount);
		// Delete Peer Reference
		friends = NULL;
		//May also need to clear Handlers
		adhocctlHandlers.clear();
		// Free stuff here
		g_adhocServerConnected = false;
		shutdown((int)metasocket, SD_BOTH);
		closesocket((int)metasocket);
		metasocket = (int)INVALID_SOCKET;
		CloseAdhocServerUdp();
		// Delete fake PSP Thread.
		// kernelObjects may already been cleared early during a Shutdown, thus trying to access it may generates Warning/Error in the log
		if (threadAdhocID > 0 && strcmp(__KernelGetThreadName(threadAdhocID), "ERROR") != 0) {
			__KernelStopThread(threadAdhocID, SCE_KERNEL_ERROR_THREAD_TERMINATED, "AdhocThread stopped");
			__KernelDeleteThread(threadAdhocID, SCE_KERNEL_ERROR_THREAD_TERMINATED, "AdhocThread deleted");
		}
		threadAdhocID = 0;
		adhocctlState = ADHOCCTL_STATE_DISCONNECTED;
		adhocctlCurrentMode = ADHOCCTL_MODE_NONE;
		isAdhocctlBusy = false;
		netAdhocctlInited = false;
	}

	return 0;
}

int sceNetAdhocctlTerm() {
	// WLAN might be disabled in the middle of successfull multiplayer, but we still need to cleanup right?

	//if (netAdhocMatchingInited) NetAdhocMatching_Term();
	int retval = NetAdhocctl_Term();

	hleEatMicro(adhocDefaultDelay);
	return hleLogInfo(Log::sceNet, retval);
}

static int sceNetAdhocctlGetNameByAddr(const char *mac, u32 nameAddr) {
	DEBUG_LOG(Log::sceNet, "UNTESTED sceNetAdhocctlGetNameByAddr(%s, %08x) at %08x", mac2str((SceNetEtherAddr*)mac).c_str(), nameAddr, currentMIPS->pc);

	// Library initialized
	if (netAdhocctlInited)
	{
		// Valid Arguments
		if (mac != NULL && Memory::IsValidAddress(nameAddr))
		{
			SceNetAdhocctlNickname * nickname = (SceNetAdhocctlNickname *)Memory::GetPointerOrException(nameAddr);
			// Get Local MAC Address
			SceNetEtherAddr localmac;
			getLocalMac(&localmac);

			// Local MAC Matches
			if (isMacMatch(&localmac, (const SceNetEtherAddr*)mac))
			{
				// Write Data
				*nickname = parameter.nickname;

				DEBUG_LOG(Log::sceNet, "sceNetAdhocctlGetNameByAddr - [PlayerName:%s]", (char*)nickname);

				// Return Success
				return 0;
			}

			// Multithreading Lock
			peerlock.lock();

			// Peer Reference
			SceNetAdhocctlPeerInfo * peer = friends;

			// Iterate Peers
			for (; peer != NULL; peer = peer->next)
			{
				// Match found
				if (peer->last_recv != 0 && isMacMatch(&peer->mac_addr, (const SceNetEtherAddr*)mac))
				{
					// Write Data
					*nickname = peer->nickname;

					// Multithreading Unlock
					peerlock.unlock();

					DEBUG_LOG(Log::sceNet, "sceNetAdhocctlGetNameByAddr - [PeerName:%s]", (char*)nickname);

					// Return Success
					return hleLogDebug(Log::sceNet, 0);
				}
			}

			// Multithreading Unlock
			peerlock.unlock();

			// Player not found
			return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NO_ENTRY, "PlayerName not found");
		}

		// Invalid Arguments
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG);
	}

	// Library uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED);
}

static int NetAdhocctlGetPeerInfoLive(const char *mac, int size, u32 peerInfoAddr) {
	VERBOSE_LOG(Log::sceNet, "sceNetAdhocctlGetPeerInfo(%s, %i, %08x) at %08x", mac2str((SceNetEtherAddr*)mac).c_str(), size, peerInfoAddr, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1);
	}

	SceNetEtherAddr * maddr = (SceNetEtherAddr *)mac;
	SceNetAdhocctlPeerInfoEmu * buf = NULL;
	if (Memory::IsValidAddress(peerInfoAddr)) {
		buf = (SceNetAdhocctlPeerInfoEmu *)Memory::GetPointerOrException(peerInfoAddr);
	}
	// Library initialized
	if (netAdhocctlInited) {
		if ((size < (int)sizeof(SceNetAdhocctlPeerInfoEmu)) || (buf == NULL)) return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;

		int retval = SCE_NET_ADHOC_ERROR_NO_ENTRY; // -1;

		// Local MAC
		if (isLocalMAC(maddr)) {
			SceNetAdhocctlNickname nickname;

			truncate_cpy((char*)&nickname.data, ADHOCCTL_NICKNAME_LEN, g_Config.sNickName);
			buf->next = 0;
			buf->nickname = nickname;
			buf->nickname.data[ADHOCCTL_NICKNAME_LEN - 1] = 0; // last char need to be null-terminated char
			buf->mac_addr = *maddr;
			buf->flags = 0x0400;
			buf->padding = 0;
			buf->last_recv = std::max(0LL, static_cast<s64>(CoreTiming::GetGlobalTimeUsScaled() - defaultLastRecvDelta));

			// Success
			retval = 0;
		}
		// Find Peer by MAC
		else
		{
			// Multithreading Lock
			peerlock.lock();

			SceNetAdhocctlPeerInfo * peer = findFriend(maddr);
			if (peer != NULL && peer->last_recv != 0) {
				// Fake Receive Time
				peer->last_recv = std::max(peer->last_recv, CoreTiming::GetGlobalTimeUsScaled() - defaultLastRecvDelta);

				buf->next = 0;
				buf->nickname = peer->nickname;
				buf->nickname.data[ADHOCCTL_NICKNAME_LEN - 1] = 0; // last char need to be null-terminated char
				buf->mac_addr = *maddr;
				buf->flags = 0x0400; //peer->ip_addr;
				buf->padding = 0;
				buf->last_recv = peer->last_recv; //CoreTiming::GetGlobalTimeUsScaled(); //time_now_d()*1000000.0; //(uint64_t)time(NULL); //This timestamp is important issue on Dissidia 012

				// Success
				retval = 0;
			}

			// Multithreading Unlock
			peerlock.unlock();
		}
		hleEatMicro(50);
		return hleNoLog(retval);
	}

	// Library uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED);
}

int sceNetAdhocctlGetPeerInfo(const char *mac, int size, u32 peerInfoAddr) {
	if (!pdpEffects)
		return NetAdhocctlGetPeerInfoLive(mac, size, peerInfoAddr);
	auto &window = *pdpEffects;
	u32 macAddress;
	PdpEffectRequest input;
	if ((window.phase != AdhocPdpEffectWindow::Phase::Recording && window.phase != AdhocPdpEffectWindow::Phase::Replaying) ||
		window.baseline->epoch != pdpCheckpointEpoch.load() || !netAdhocctlInited || !currentMIPS ||
		size < (int)sizeof(SceNetAdhocctlPeerInfoEmu) || !Memory::IsValidRange(peerInfoAddr, sizeof(SceNetAdhocctlPeerInfoEmu)) ||
		!PdpGuestAddress(mac, sizeof(SceNetEtherAddr), &macAddress) || !HLEGetImmediateCallState(&input.logStackDepth)) {
		PdpEffectsFailure("Peer-info replay requires a mapped immediate query on the retained controller");
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}
	input.peerInfo = true;
	input.queryThread = __KernelGetCurThread();
	input.queryPC = currentMIPS->pc;
	input.queryCaller = currentMIPS->r[MIPS_REG_RA];
	input.queryClockHz = CoreTiming::GetClockFrequencyHz();
	input.destination = peerInfoAddr;
	input.memory.remoteMAC = macAddress;
	input.memory.bufferBytes = size;
	input.ticks = CoreTiming::GetTicks(currentMIPS);
	memcpy(&input.sender, mac, sizeof(input.sender));
	PdpEffectResult output;
	const auto status = window.journal.Call(input, &output, [&]() noexcept {
		PdpEffectResult live;
		const int before = currentMIPS->downcount;
		live.value = NetAdhocctlGetPeerInfoLive(mac, size, peerInfoAddr);
		int depth = 0;
		const s64 cycles = (s64)before - currentMIPS->downcount;
		live.immediate = HLEGetImmediateCallState(&depth) && cycles >= 0 && cycles <= INT_MAX &&
			depth <= input.logStackDepth && depth >= input.logStackDepth - 1;
		if (live.immediate) {
			live.cycles = (int)cycles;
			live.logLeaves = input.logStackDepth - depth;
		}
		if (live.value == 0 && !live.payload.Capture(Memory::GetPointerUnchecked(peerInfoAddr), sizeof(SceNetAdhocctlPeerInfoEmu))) {
			live.immediate = false;
		}
		return live;
	});
	if (window.baseline->epoch != pdpCheckpointEpoch.load() || !output.immediate ||
		(status != AdhocPdpEffectWindow::Journal::Status::Live && status != AdhocPdpEffectWindow::Journal::Status::Replayed)) {
		PdpEffectsQueryMismatch(window, input, status, output.value);
		PdpEffectsFailure("Peer-info query diverged from the recorded immediate effect stream");
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Replayed) {
		// Host peer timestamps and liveness are deliberately not rewound.
		if (output.value == 0)
			Memory::MemcpyUnchecked(peerInfoAddr, output.payload.data(), sizeof(SceNetAdhocctlPeerInfoEmu));
		hleEatCycles(output.cycles);
		if (output.logLeaves) output.value = hleNoLog(output.value);
	}
	return (int)output.value;
}

int NetAdhocctl_Create(const char *groupName) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	// Library initialized
	if (netAdhocctlInited) {
		// Valid Argument
		if (validNetworkName(groupName)) {
			// FIXME: When tested with JPCSP + official prx files it seems when adhocctl in a connected state (ie. joined to a group) attempting to create/connect/join/scan will return a success (without doing anything?)
			if ((adhocctlState == ADHOCCTL_STATE_CONNECTED) || (adhocctlState == ADHOCCTL_STATE_GAMEMODE)) {
				// TODO: Need to test this on games that doesn't use Adhocctl Handler too (not sure if there are games like that tho)
				notifyAdhocctlHandlers(ADHOCCTL_EVENT_ERROR, SCE_NET_ADHOCCTL_ERROR_ALREADY_CONNECTED);
				hleEatMicro(500);
				return 0;
			}

			// Disconnected State
			if (adhocctlState == ADHOCCTL_STATE_DISCONNECTED && !isAdhocctlBusy) {
				isAdhocctlBusy = true;
				g_adhocServerLoginFailed = false;
				isAdhocctlNeedLogin = true;

				// Set Network Name
				if (groupName) {
					strncpy((char *)parameter.group_name.data, groupName, sizeof(parameter.group_name.data));
				} else {
					memset(&parameter.group_name, 0, sizeof(parameter.group_name));
				}

				// Set HUD Connection Status
				//setConnectionStatus(1);

				// Wait for Status to be connected to prevent Ford Street Racing from Failed to create game session
				int us = adhocDefaultDelay;
				if (friendFinderRunning) {
					AdhocctlRequest req = { OPCODE_CONNECT, parameter.group_name };
					return WaitBlockingAdhocctlSocket(req, us, "adhocctl connect");
				}
				//Faking success, to prevent Full Auto 2 from freezing while Initializing Network
				else {
					adhocctlStartTime = (u64)(time_now_d() * 1000000.0);
					if (adhocctlCurrentMode == ADHOCCTL_MODE_GAMEMODE) {
						adhocctlState = ADHOCCTL_STATE_GAMEMODE;
						notifyAdhocctlHandlers(ADHOCCTL_EVENT_GAME, 0);
					}
					else {
						adhocctlState = ADHOCCTL_STATE_CONNECTED;
						// Notify Event Handlers, Needed for the Nickname to be shown on the screen when success is faked
						// Connected Event's mipscall need be executed before returning from sceNetAdhocctlCreate (or before the next sceNet function?)
						notifyAdhocctlHandlers(ADHOCCTL_EVENT_CONNECT, 0); //CoreTiming::ScheduleEvent_Threadsafe_Immediate(eventAdhocctlHandlerUpdate, join32(ADHOCCTL_EVENT_CONNECT, 0));
					}
				}

				hleEatMicro(us);
				// Return Success
				// FIXME: When tested using JPCSP + official prx files it seems sceNetAdhocctlCreate switching to a different thread for at least 100ms after returning success and before executing the next line.
				return 0;
			}

			// Connected State
			return SCE_NET_ADHOCCTL_ERROR_BUSY; // SCE_NET_ADHOCCTL_ERROR_BUSY may trigger the game (ie. Ford Street Racing) to call sceNetAdhocctlDisconnect
		}

		// Invalid Argument
		return SCE_NET_ADHOC_ERROR_INVALID_ARG;
	}
	// Library uninitialized
	return SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED;
}

/**
 * Create and / or Join a Virtual Network of the specified Name
 * @param group_name Virtual Network Name
 * @return 0 on success or... ADHOCCTL_NOT_INITIALIZED, ADHOCCTL_INVALID_ARG, ADHOCCTL_BUSY
 */
int sceNetAdhocctlCreate(const char *groupName) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
	if (groupName)
		strncpy(grpName, groupName, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
	INFO_LOG(Log::sceNet, "sceNetAdhocctlCreate(%s) at %08x", grpName, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		ERROR_LOG(Log::sceNet, "sceNetAdhocctlCreate(%s) failed: WLAN off", grpName);
		return -1;  // Not sure about the correct error code here.
	}

	adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;
	adhocConnectionType = ADHOC_CREATE;
	return NetAdhocctl_Create(groupName);
}

int sceNetAdhocctlConnect(const char* groupName) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
	if (groupName)
		strncpy(grpName, groupName, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
	INFO_LOG(Log::sceNet, "sceNetAdhocctlConnect(%s) at %08x", grpName, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		ERROR_LOG(Log::sceNet, "sceNetAdhocctlConnect(%s) failed: WLAN off", grpName);
		return -1;  // Not sure about the correct error code here.
	}

	adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;
	adhocConnectionType = ADHOC_CONNECT;
	return NetAdhocctl_Create(groupName);
}

int sceNetAdhocctlJoin(u32 scanInfoAddr) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	INFO_LOG(Log::sceNet, "sceNetAdhocctlJoin(%08x) at %08x", scanInfoAddr, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return -1;
	}

	// Library initialized
	if (netAdhocctlInited)
	{
		// Valid Argument
		if (Memory::IsValidAddress(scanInfoAddr))
		{
			SceNetAdhocctlScanInfoEmu* sinfo = (SceNetAdhocctlScanInfoEmu*)Memory::GetPointerOrException(scanInfoAddr);
			char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
			memcpy(grpName, sinfo->group_name.data, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
			DEBUG_LOG(Log::sceNet, "sceNetAdhocctlJoin - Group: %s", grpName);

			// We can ignore minor connection process differences here
			// TODO: Adhoc Server may need to be changed to differentiate between Host/Create and Join, otherwise it can't support multiple Host using the same Group name, thus causing one of the Host to be confused being treated as Join.
			adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;
			adhocConnectionType = ADHOC_JOIN;
			return hleLogDebug(Log::sceNet, NetAdhocctl_Create(grpName));
		}

		// Invalid Argument
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}

	// Uninitialized Library
	return SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED;
}

int NetAdhocctl_CreateEnterGameMode(const char* group_name, int game_type, int num_members, u32 membersAddr, u32 timeout, int flag) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	if (!netAdhocctlInited)
		return SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED;

	if (!Memory::IsValidAddress(membersAddr))
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;

	if (game_type < ADHOCCTL_GAMETYPE_1A || game_type > ADHOCCTL_GAMETYPE_2A || num_members < 2 || num_members > 16 || (game_type == ADHOCCTL_GAMETYPE_1A && num_members > 4))
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;

	deleteAllGMB();
	gameModePeerPorts.clear();

	SceNetEtherAddr* addrs = PSPPointer<SceNetEtherAddr>::Create(membersAddr); // List of participating MAC addresses (started from host)
	for (int i = 0; i < num_members; i++) {
		requiredGameModeMacs.push_back(*addrs);
		DEBUG_LOG(Log::sceNet, "GameMode macAddress#%d=%s", i, mac2str(addrs).c_str());
		addrs++;
	}
	// Add local MAC (Host) first
	SceNetEtherAddr localMac;
	getLocalMac(&localMac);
	gameModeMacs.push_back(localMac);

	// FIXME: There seems to be an internal Adhocctl Handler on official prx (running on "SceNetAdhocctl" thread) that will try to sync GameMode timings, by using blocking PTP socket:
	// 1). PtpListen (srcMacAddress=0x09F20CB4, srcPort=0x8001, bufSize=0x2000, retryDelay=0x30D40, retryCount=0x33, queue=0x1, unk1=0x0)
	// 2). PtpAccpet (peerMacAddr=0x09FE2020, peerPortAddr=0x09FE2010, timeout=0x765BB0, nonblock=0x0) - probably for each clients
	// 3). PtpSend (data=0x09F20E18, dataSizeAddr=0x09FE2094, timeout=0x627EDA, nonblock=0x0) - not sure what kind of data nor the size (more than 6 bytes)
	// 4). PtpFlush (timeout=0x2DC6C0, nonblock=0x0)
	// 5 & 6). PtpClose (accepted socket & listen socket)
	// When timeout reached, notify user-defined Adhocctl Handlers with ERROR event (SCE_NET_ADHOC_ERROR_TIMEOUT) instead of GAMEMODE event

	// We have to wait for all the MACs to have joined to go into CONNECTED state
	adhocctlCurrentMode = ADHOCCTL_MODE_GAMEMODE;
	adhocConnectionType = ADHOC_CREATE;
	netAdhocGameModeEntered = true;
	netAdhocEnterGameModeTimeout = timeout;
	return NetAdhocctl_Create(group_name);
}

/**
* Connect to the Adhoc control game mode (as a host)
*
* @param group_name - The name of the connection (maximum 8 alphanumeric characters).
* @param game_type - Pass 1.
* @param num_members - The total number of players (including the host).
* @param membersmacAddr - A pointer to a list of the participating mac addresses, host first, then clients.
* @param timeout - Timeout in microseconds.
* @param flag - pass 0.
*
* @return 0 on success, < 0 on error.
*/
static int sceNetAdhocctlCreateEnterGameMode(const char * group_name, int game_type, int num_members, u32 membersAddr, int timeout, int flag) {
	char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
	if (group_name)
		memcpy(grpName, group_name, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
	WARN_LOG_REPORT_ONCE(sceNetAdhocctlCreateEnterGameMode, Log::sceNet, "UNTESTED sceNetAdhocctlCreateEnterGameMode(%s, %i, %i, %08x, %i, %i) at %08x", grpName, game_type, num_members, membersAddr, timeout, flag, currentMIPS->pc);

	return hleLogDebug(Log::sceNet, NetAdhocctl_CreateEnterGameMode(group_name, game_type, num_members, membersAddr, timeout, flag));
}

/**
* Connect to the Adhoc control game mode (as a client)
*
* @param group_name - The name of the connection (maximum 8 alphanumeric characters).
* @param hostmacAddr - The mac address of the host.
* @param timeout - Timeout in microseconds.
* @param flag - pass 0.
*
* @return 0 on success, < 0 on error.
*/
static int sceNetAdhocctlJoinEnterGameMode(const char * group_name, const char *hostMac, int timeout, int flag) {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
	if (group_name)
		memcpy(grpName, group_name, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
	WARN_LOG_REPORT_ONCE(sceNetAdhocctlJoinEnterGameMode, Log::sceNet, "UNTESTED sceNetAdhocctlJoinEnterGameMode(%s, %s, %i, %i) at %08x", grpName, mac2str((SceNetEtherAddr*)hostMac).c_str(), timeout, flag, currentMIPS->pc);

	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	if (!hostMac)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG, "invalid arg");

	deleteAllGMB();

	// Add host mac first
	gameModeMacs.push_back(*(SceNetEtherAddr*)hostMac);

	// FIXME: There seems to be an internal Adhocctl Handler on official prx (running on "SceNetAdhocctl" thread) that will try to sync GameMode timings, by using blocking PTP socket:
	// 1). PtpOpen (srcMacAddress=0x09FE2080, srcPort=0x8001, destMacAddress=0x09F20CB4, destPort=0x8001, bufSize=0x2000, retryDelay=0x30D40, retryCount=0x33, unk1=0x0)
	// 2). PtpConnect (timeout=0x874CAC, nonblock=0x0) - to host/creator
	// 3). PtpRecv (data=0x09F20E18, dataSizeAddr=0x09FE2044, timeout=0x647553, nonblock=0x0) - repeated until data fully received with data address/offset adjusted (increased) and timeout adjusted (decreased), probably also adjusted data size (decreased) on each call
	// 4). PtpClose
	// When timeout reached, notify user-defined Adhocctl Handlers with ERROR event (SCE_NET_ADHOC_ERROR_TIMEOUT) instead of GAMEMODE event

	adhocctlCurrentMode = ADHOCCTL_MODE_GAMEMODE;
	adhocConnectionType = ADHOC_JOIN;
	netAdhocGameModeEntered = true;
	netAdhocEnterGameModeTimeout = timeout;
	return hleLogDebug(Log::sceNet, NetAdhocctl_Create(group_name));
}

/**
* Create and Join a GameMode Network as Host (with Minimum Peer Check)
* @param group_name Virtual Network Name
* @param game_type Network Type (1A, 1B, 2A)
* @param min_members Minimum Number of Peers
* @param num_members Total Number of Peers (including Host)
* @param members MAC Address List of Peers (own MAC at Index 0)
* @param timeout Timeout Value (in Microseconds)
* @param flag Unused Bitflags
* @return 0 on success or... ADHOCCTL_NOT_INITIALIZED, ADHOCCTL_INVALID_ARG, ADHOCCTL_BUSY, ADHOCCTL_CHANNEL_NOT_AVAILABLE
*/
int sceNetAdhocctlCreateEnterGameModeMin(const char *group_name, int game_type, int min_members, int num_members, u32 membersAddr, u32 timeout, int flag) {
	char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
	if (group_name)
		memcpy(grpName, group_name, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
	WARN_LOG_REPORT_ONCE(sceNetAdhocctlCreateEnterGameModeMin, Log::sceNet, "UNTESTED sceNetAdhocctlCreateEnterGameModeMin(%s, %i, %i, %i, %08x, %d, %i) at %08x", grpName, game_type, min_members, num_members, membersAddr, timeout, flag, currentMIPS->pc);
	// We don't really need the Minimum User Check
	return hleLogDebug(Log::sceNet, NetAdhocctl_CreateEnterGameMode(group_name, game_type, num_members, membersAddr, timeout, flag));
}

int NetAdhoc_Term() {
	// Since Adhocctl & AdhocMatching uses Sockets & Threads we should terminate them also to release their resources
	NetAdhocctl_Term();

	// Library is initialized
	if (netAdhocInited) {
		// Delete GameMode Buffers
		deleteAllGMB();

		// Delete Adhoc Sockets
		deleteAllAdhocSockets();
		ResetTekkenRoomChat();
		tekkenRoomChatGame = false;

		// Terminate Internet Library
		//sceNetInetTerm();

		// Unload Internet Modules (Just keep it in memory... unloading crashes?!)
		// if (_manage_modules != 0) sceUtilityUnloadModule(PSP_MODULE_NET_INET);
		// Library shutdown

		netAdhocInited = false;
		//return hleLogSuccessInfoI(Log::sceNet, 0);
	}
	/*else {
		// TODO: Reportedly returns SCE_KERNEL_ERROR_LWMUTEX_NOT_FOUND in some cases?
		// Only seen returning 0 in tests.
		return hleLogWarning(Log::sceNet, 0, "already uninitialized");
	}*/

	return 0;
}

int sceNetAdhocTerm() {
	// WLAN might be disabled in the middle of successfull multiplayer, but we still need to cleanup all the sockets right?
	int retval = NetAdhoc_Term();

	hleEatMicro(adhocDefaultDelay);
	return hleLogInfo(Log::sceNet, retval);
}

static int sceNetAdhocGetPdpStat(u32 structSize, u32 structAddr) {
	if (PdpEffectsBlockUnrecorded("PDP receive-stat polling during a pending-callback effect window")) {
		return SCE_NET_ADHOC_ERROR_WOULD_BLOCK;
	}
	VERBOSE_LOG(Log::sceNet, "sceNetAdhocGetPdpStat(%08x, %08x) at %08x", structSize, structAddr, currentMIPS->pc);

	// Library is initialized
	if (netAdhocInited)
	{
		s32_le *buflen = NULL;
		if (Memory::IsValidAddress(structSize)) buflen = (s32_le *)Memory::GetPointerOrException(structSize);
		SceNetAdhocPdpStat *buf = NULL;
		if (Memory::IsValidAddress(structAddr)) buf = (SceNetAdhocPdpStat *)Memory::GetPointerOrException(structAddr);

		// Socket Count
		int socketcount = getPDPSocketCount();

		// Length Returner Mode
		if (buflen != NULL && buf == NULL)
		{
			// Return Required Size
			*buflen = sizeof(SceNetAdhocPdpStat) * socketcount;
			VERBOSE_LOG(Log::sceNet, "Stat PDP Socket Count: %d", socketcount);

			// Success
			return 0;
		}

		// Status Returner Mode
		else if (buflen != NULL && buf != NULL)
		{
			// Figure out how many Sockets we will return
			int count = *buflen / sizeof(SceNetAdhocPdpStat);
			if (count > socketcount) count = socketcount;

			// Copy Counter
			int i = 0;

			// Iterate Translation Table
			for (int j = 0; j < MAX_SOCKET && i < count; j++)
			{
				// Valid Socket Entry
				auto sock = adhocSockets[j];
				if (sock != NULL && sock->type == SOCK_PDP) {
					auto *diagnostics = RoundWireIngressForSocket(j + 1);
					if (diagnostics) ++diagnostics->statCalls;
					// Set available bytes to be received. With FIONREAD There might be ghosting 1 byte in recv buffer when remote peer's socket got closed (ie. Warriors Orochi 2) Attempting to recv this ghost 1 byte will result to socket error 10054 (may need to disable SIO_UDP_CONNRESET error)
					// It seems real PSP respecting the socket buffer size arg, so we may need to cap the value up to the buffer size arg since we use larger buffer, for PDP/UDP the total size must not contains partial/truncated message to avoid data loss.
					// TODO: We may need to manage PDP messages ourself by reading each msg 1-by-1 and moving it to our internal buffer(msg array) in order to calculate the correct messages size that can fit into buffer size when there are more than 1 messages in the recv buffer (simulate FIONREAD)
					if (serverHasRelay) {
						void *postofficeHandle = pdp_postoffice_recover(j);
						if (postofficeHandle != NULL) {
							const int buffered = pdp_buffered_data_size(postofficeHandle);
							// The relay client now queues up to 128 KiB; report no more
							// than the game's buffer (or the old one-datagram buffer) held.
							const int reportCap = std::max((int)sock->buffer_size, AEMU_POSTOFFICE_PDP_BLOCK_MAX + (int)sizeof(aemu_postoffice_pdp));
							sock->data.pdp.rcv_sb_cc = buffered > reportCap ? reportCap : buffered;
						} else if (diagnostics) {
							++diagnostics->statHandleUnavailable;
						}
					} else {
						sock->data.pdp.rcv_sb_cc = getAvailToRecv(sock->data.pdp.id, sock->buffer_size);
						// There might be a possibility for the data to be taken by the OS, thus FIONREAD returns 0, but can be Received
						if (sock->data.pdp.rcv_sb_cc == 0) {
							// Let's try to peek the data size
							// TODO: May need to filter out packets from an IP that can't be translated to MAC address
							struct sockaddr_in sin;
							socklen_t sinlen;
							sinlen = sizeof(sin);
							memset(&sin, 0, sinlen);
							int received = recvfrom(sock->data.pdp.id, dummyPeekBuf64k, std::min((u32)dummyPeekBuf64kSize, sock->buffer_size), MSG_PEEK | MSG_NOSIGNAL, (struct sockaddr*)&sin, &sinlen);
							if (received > 0)
								sock->data.pdp.rcv_sb_cc = received;
						}
					}

					if (diagnostics) {
						diagnostics->lastBufferedBytes = sock->data.pdp.rcv_sb_cc;
						if (diagnostics->lastBufferedBytes > 0) ++diagnostics->statNonempty;
					}
					// Copy Socket Data from Internal Memory
					memcpy(&buf[i], &sock->data.pdp, sizeof(SceNetAdhocPdpStat));

					// Fix Client View Socket ID
					buf[i].id = j + 1;

					// Write End of List Reference
					buf[i].next = 0;

					// Link Previous Element
					if (i > 0)
						buf[i - 1].next = structAddr + (i * sizeof(SceNetAdhocPdpStat));

					VERBOSE_LOG(Log::sceNet, "Stat PDP Socket Id: %d (%d), LPort: %d, RecvSbCC: %d", buf[i].id, sock->data.pdp.id, buf[i].lport, buf[i].rcv_sb_cc);

					// Increment Counter
					i++;
				}
			}

			// Update Buffer Length
			*buflen = i * sizeof(SceNetAdhocPdpStat);

			hleEatMicro(50); // Not sure how long it supposed to take
			// Success
			return 0;
		}

		// Invalid Arguments
		return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg, at %08x", currentMIPS->pc);
	}

	// Library is uninitialized
	return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized, at %08x", currentMIPS->pc);
}


/**
 * Adhoc Emulator PTP Socket List Getter
 * @param buflen IN: Length of Buffer in Bytes OUT: Required Length of Buffer in Bytes
 * @param buf PTP Socket List Buffer (can be NULL if you wish to receive Required Length)
 * @return 0 on success or... ADHOC_INVALID_ARG, ADHOC_NOT_INITIALIZED
 */
static int sceNetAdhocGetPtpStat(u32 structSize, u32 structAddr) {
	// Spams a lot
	VERBOSE_LOG(Log::sceNet,"sceNetAdhocGetPtpStat(%08x, %08x) at %08x",structSize,structAddr,currentMIPS->pc);

	s32_le *buflen = NULL;
	if (Memory::IsValidAddress(structSize)) buflen = (s32_le *)Memory::GetPointerOrException(structSize);
	SceNetAdhocPtpStat *buf = NULL;
	if (Memory::IsValidAddress(structAddr)) buf = (SceNetAdhocPtpStat *)Memory::GetPointerOrException(structAddr);

	// Library is initialized
	if (netAdhocInited) {
		// Socket Count
		int socketcount = getPTPSocketCount();

		// Length Returner Mode
		if (buflen != NULL && buf == NULL) {
			// Return Required Size
			*buflen = sizeof(SceNetAdhocPtpStat) * socketcount;
			VERBOSE_LOG(Log::sceNet, "Stat PTP Socket Count: %d", socketcount);

			// Success
			return 0;
		}

		// Status Returner Mode
		else if (buflen != NULL && buf != NULL) {
			// Figure out how many Sockets we will return
			int count = *buflen / sizeof(SceNetAdhocPtpStat);
			if (count > socketcount) count = socketcount;

			// Copy Counter
			int i = 0;

			// Iterate Sockets
			for (int j = 0; j < MAX_SOCKET && i < count; j++) {
				// Valid Socket Entry
				auto sock = adhocSockets[j];
				if ( sock != NULL && sock->type == SOCK_PTP) {
					// Update connection state.
					// GvG Next Plus relies on GetPtpStat to determine if Connection has been Established or not, but should not be updated too long for GvG to work, and should not be updated too fast(need to be 1 frame after PollSocket checking for ADHOC_EV_CONNECT) for Bleach Heat the Soul 7 to work properly.
					if ((sock->data.ptp.state == ADHOC_PTP_STATE_SYN_SENT || sock->data.ptp.state == ADHOC_PTP_STATE_SYN_RCVD) && (static_cast<s64>(CoreTiming::GetGlobalTimeUsScaled() - sock->lastAttempt) > 33333/*sock->retry_interval*/)) {
						// FIXME: May be we should poll all of them together on a single poll call instead of each socket separately?
						if (serverHasRelay) {
							if (sock->postofficeHandle != NULL){
								// good to go
								sock->data.ptp.state = ADHOC_PTP_STATE_ESTABLISHED;
							}
						} else {
							if (IsSocketReady(sock->data.ptp.id, true, true) > 0) {
								struct sockaddr_in sin;
								socklen_t sinlen = sizeof(sin);
								memset(&sin, 0, sinlen);
								// Ensure that the connection really established or not, since "select" alone can't accurately detects it
								if (getpeername(sock->data.ptp.id, (struct sockaddr*)&sin, &sinlen) != SOCKET_ERROR) {
									sock->data.ptp.state = ADHOC_PTP_STATE_ESTABLISHED;
								}
							}
						}
					}

					if (serverHasRelay) {
						if (sock->postofficeHandle != NULL) {
							sock->data.ptp.rcv_sb_cc = ptp_peek_next_size(sock->postofficeHandle);
						} else {
							sock->data.ptp.rcv_sb_cc = 0;
						}
					}else{
						// Set available bytes to be received
						sock->data.ptp.rcv_sb_cc = getAvailToRecv(sock->data.ptp.id);
						// It seems real PSP respecting the socket buffer size arg, so we may need to cap the value to the buffer size arg since we use larger buffer
						sock->data.ptp.rcv_sb_cc = std::min(sock->data.ptp.rcv_sb_cc, (u32_le)sock->buffer_size);
						// There might be a possibility for the data to be taken by the OS, thus FIONREAD returns 0, but can be Received
						if (sock->data.ptp.rcv_sb_cc == 0) {
							// Let's try to peek the data size
							int received = recv(sock->data.ptp.id, dummyPeekBuf64k, std::min((u32)dummyPeekBuf64kSize, sock->buffer_size), MSG_PEEK | MSG_NOSIGNAL);
							if (received > 0)
								sock->data.ptp.rcv_sb_cc = received;
						}
					}

					// Copy Socket Data from internal Memory
					memcpy(&buf[i], &sock->data.ptp, sizeof(SceNetAdhocPtpStat));

					// Fix Client View Socket ID
					buf[i].id = j + 1;

					// Write End of List Reference
					buf[i].next = 0;

					// Link previous Element to this one
					if (i > 0)
						buf[i - 1].next = structAddr + (i * sizeof(SceNetAdhocPtpStat));

					VERBOSE_LOG(Log::sceNet, "Stat PTP Socket Id: %d (%d), LPort: %d, RecvSbCC: %d, State: %d", buf[i].id, sock->data.ptp.id, buf[i].lport, buf[i].rcv_sb_cc, buf[i].state);

					// Increment Counter
					i++;
				}
			}

			// Update Buffer Length
			*buflen = i * sizeof(SceNetAdhocPtpStat);

			hleEatMicro(50); // Not sure how long it takes, since GetPtpStat didn't get logged when using prx files on JPCSP
			// Success
			return 0;
		}

		// Invalid Arguments
		return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg, at %08x", currentMIPS->pc);
	}

	// Library is uninitialized
	return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized, at %08x", currentMIPS->pc);
}


int RecreatePtpSocket(int ptpId) {
	auto sock = adhocSockets[ptpId - 1];
	if (!sock) {
		return SCE_NET_ADHOC_ERROR_SOCKET_ID_NOT_AVAIL;
	}

	// Close old socket
	struct linger sl {};
	sl.l_onoff = 1;		// non-zero value enables linger option in kernel
	sl.l_linger = 0;	// timeout interval in seconds
	setsockopt(sock->data.ptp.id, SOL_SOCKET, SO_LINGER, (const char*)&sl, sizeof(sl));
	closesocket(sock->data.ptp.id);

	// Create a new socket
	// Socket is remapped through adhocSockets
	int tcpsocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

	// Valid Socket produced
	if (tcpsocket < 0)
		return SCE_NET_ADHOC_ERROR_SOCKET_ID_NOT_AVAIL;

	// Update posix socket fd
	sock->data.ptp.id = tcpsocket;

	// Change socket MSS
	setSockMSS(tcpsocket, PSP_ADHOC_PTP_MSS);

	// Change socket buffer size to be consistent on all platforms.
	setSockBufferSize(tcpsocket, SO_SNDBUF, sock->buffer_size * 5); //PSP_ADHOC_PTP_MSS
	setSockBufferSize(tcpsocket, SO_RCVBUF, sock->buffer_size * 10); //PSP_ADHOC_PTP_MSS*10

	// Enable KeepAlive
	setSockKeepAlive(tcpsocket, true, sock->retry_interval / 1000000L, sock->retry_count);

	// Ignore SIGPIPE when supported (ie. BSD/MacOS)
	setSockNoSIGPIPE(tcpsocket, 1);

	// Enable Port Re-use
	setSockReuseAddrPort(tcpsocket);

	// Apply Default Send Timeout Settings to Socket
	setSockTimeout(tcpsocket, SO_SNDTIMEO, sock->retry_interval);

	// Disable Nagle Algo to send immediately. Or may be we shouldn't disable Nagle since there is PtpFlush function?
	setSockNoDelay(tcpsocket, 1);

	// Binding Information for local Port
	struct sockaddr_in addr {};
	// addr.sin_len = sizeof(addr);
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = INADDR_ANY;
	if (isLocalServer) {
		getLocalIp(&addr);
	}
	uint16_t requestedport = static_cast<int>(sock->data.ptp.lport + static_cast<int>(portOffset));
	// Avoid getting random port due to port offset when original port wasn't 0 (ie. original_port + port_offset = 65536 = 0)
	if (requestedport == 0 && sock->data.ptp.lport > 0)
		requestedport = 65535; // Hopefully it will be safe to default it to 65535 since there can't be more than one port that can bumped into 65536
	addr.sin_port = htons(requestedport);

	// Bound Socket to local Port
	if (bind(tcpsocket, (struct sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
		ERROR_LOG(Log::sceNet, "RecreatePtpSocket(%i) - Socket error (%i) when binding port %u", ptpId, socket_errno, ntohs(addr.sin_port));
	}
	else {
		// Update sport with the port assigned internal->lport = ntohs(local.sin_port)
		socklen_t len = sizeof(addr);
		if (getsockname(tcpsocket, (struct sockaddr*)&addr, &len) == 0) {
			uint16_t boundport = ntohs(addr.sin_port);
			if (sock->data.ptp.lport + static_cast<int>(portOffset) >= 65536 || static_cast<int>(boundport) - static_cast<int>(portOffset) <= 0)
				WARN_LOG(Log::sceNet, "RecreatePtpSocket(%i) - Wrapped Port Detected: Original(%d) -> Requested(%d), Bound(%d) -> BoundOriginal(%d)", ptpId, sock->data.ptp.lport, requestedport, boundport, boundport - portOffset);
			u16 newlport = boundport - portOffset;
			if (newlport != sock->data.ptp.lport) {
				WARN_LOG(Log::sceNet, "RecreatePtpSocket(%i) - Old and New LPort is different! The port may need to be reforwarded", ptpId);
				if (!sock->isClient)
					UPnP_Add(IP_PROTOCOL_TCP, isOriPort ? newlport : newlport + portOffset, newlport + portOffset);
			}
			sock->data.ptp.lport = newlport;
		}
		else {
			WARN_LOG(Log::sceNet, "RecreatePtpSocket(%i): getsockname error %i", ptpId, socket_errno);
		}
	}

	// Switch to non-blocking for further usage
	changeBlockingMode(tcpsocket, 1);

	return 0;
}

static uint16_t get_random_unused_ptp_port() {
	uint16_t test_port = rand() % 65534 + 1;
	auto port_in_use = [&test_port] {
		for (int i = 0; i < MAX_SOCKET; i++) {
			if (adhocSockets[i] != NULL &&
				adhocSockets[i]->type == SOCK_PTP &&
				test_port == adhocSockets[i]->data.ptp.lport)
			{
				return true;
			}
		}
		return false;
	};

	while(port_in_use()) {
		test_port = rand() % 65534 + 1;
	}

	return test_port;
}

static int ptp_open_postoffice(const SceNetEtherAddr *saddr, uint16_t sport, const SceNetEtherAddr *daddr, uint16_t dport, uint32_t bufsize) {
	AdhocSocket *internal = (AdhocSocket *)malloc(sizeof(AdhocSocket));
	if (internal == NULL) {
		ERROR_LOG(Log::sceNet, "%s: ran out of heap memory trying to open ptp socket", __func__);
		return ERROR_NET_NO_SPACE;
	}

	internal->type = SOCK_PTP;
	internal->postofficeHandle = NULL;
	internal->data.ptp.state = ADHOC_PTP_STATE_CLOSED;
	internal->data.ptp.laddr = *saddr;
	internal->data.ptp.lport = sport == 0 ? get_random_unused_ptp_port() : sport;
	internal->data.ptp.paddr = *daddr;
	internal->data.ptp.pport = dport;
	internal->data.ptp.rcv_sb_cc = bufsize;
	internal->data.ptp.snd_sb_cc = 0;
	internal->flags = 0;
	internal->connectThread = NULL;
	internal->connectThreadDone = true;
	internal->lastAttempt = 0;
	internal->internalLastAttempt = 0;

	AdhocSocket **slot = NULL;
	int i;
	for (i = 0; i < MAX_SOCKET; i++) {
		if (adhocSockets[i] == NULL) {
			slot = &adhocSockets[i];
			break;
		}
	}

	if (slot == NULL) {
		free(internal);
		ERROR_LOG(Log::sceNet, "%s: cannot find free socket mapper slot while opening ptp socket", __func__);
		return ERROR_NET_NO_SPACE;
	}

	internal->data.ptp.id = AEMU_POSTOFFICE_ID_BASE + i;

	*slot = internal;
	INFO_LOG(Log::sceNet, "%s: created ptp socket with id %d", __func__, i + 1);

	// Initiate PtpConnect (ie. The Warriors seems to try to PtpSend right after PtpOpen without trying to PtpConnect first)
	NetAdhocPtp_Connect(i + 1, 0, 1, false);

	return i + 1;
}

/**
 * Adhoc Emulator PTP Active Socket Creator
 * @param saddr Local MAC (Unused)
 * @param sport Local Binding Port
 * @param daddr Target MAC
 * @param dport Target Port
 * @param bufsize Socket Buffer Size
 * @param rexmt_int Retransmit Interval (in Microseconds)
 * @param rexmt_cnt Retransmit Count
 * @param flag Bitflags (Unused)
 * @return Socket ID > 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_ADDR, ADHOC_INVALID_PORT
 */
static int sceNetAdhocPtpOpen(const char *srcmac, int sport, const char *dstmac, int dport, int bufsize, int rexmt_int, int rexmt_cnt, int flag) {
	INFO_LOG(Log::sceNet, "sceNetAdhocPtpOpen(%s, %d, %s, %d, %d, %d, %d, %d) at %08x", mac2str((SceNetEtherAddr*)srcmac).c_str(), sport, mac2str((SceNetEtherAddr*)dstmac).c_str(),dport,bufsize, rexmt_int, rexmt_cnt, flag, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}
	SceNetEtherAddr* saddr = (SceNetEtherAddr*)srcmac;
	SceNetEtherAddr* daddr = (SceNetEtherAddr*)dstmac;
	bool isClient = false;
	// Library is initialized
	if (netAdhocInited) {
		// Some games (ie. DBZ Shin Budokai 2) might be getting the saddr/srcmac content from SaveState and causing problems if current MAC is different :( So we try to fix it here
		if (saddr != NULL) {
			getLocalMac(saddr);
		}
		// Valid Addresses. FIXME: MAC only valid after successful attempt to Create/Connect/Join a Group? (ie. adhocctlCurrentMode != ADHOCCTL_MODE_NONE)
		if ((adhocctlCurrentMode != ADHOCCTL_MODE_NONE) && saddr != NULL && isLocalMAC(saddr) && daddr != NULL && !isBroadcastMAC(daddr) && !isZeroMAC(daddr)) {
			// Dissidia 012 will try to reOpen the port without Closing the old one first when PtpConnect failed to try again.
			if (isPTPPortInUse(sport, false, daddr, dport)) {
				// FIXME: When PORT_IN_USE error occured it seems the index to the socket id also increased, which means it tries to create & bind the socket first and then closes it due to failed to bind
				return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_PORT_IN_USE, "port in use");
			}

			// Random Port required
			if (sport == 0 && !serverHasRelay) {
				isClient = true;
				//sport 0 should be shifted back to 0 when using offset Phantasy Star Portable 2 use this
				sport = -static_cast<int>(portOffset);
			}

			// Valid Arguments
			if (bufsize > 0 && rexmt_int > 0 && rexmt_cnt > 0) {
				if (serverHasRelay)
					return ptp_open_postoffice(saddr, sport, daddr, dport, bufsize);

				// Create Infrastructure Socket (?)
				// Socket is remapped through adhocSockets
				int tcpsocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

				// Valid Socket produced
				if (tcpsocket > 0) {
					// Change socket MSS
					setSockMSS(tcpsocket, PSP_ADHOC_PTP_MSS);

					// Change socket buffer size to be consistent on all platforms.
					setSockBufferSize(tcpsocket, SO_SNDBUF, bufsize*5); //PSP_ADHOC_PTP_MSS
					setSockBufferSize(tcpsocket, SO_RCVBUF, bufsize*10); //PSP_ADHOC_PTP_MSS*10

					// Enable KeepAlive
					setSockKeepAlive(tcpsocket, true, rexmt_int / 1000000L, rexmt_cnt);

					// Ignore SIGPIPE when supported (ie. BSD/MacOS)
					setSockNoSIGPIPE(tcpsocket, 1);

					// Enable Port Re-use
					setSockReuseAddrPort(tcpsocket);

					// Apply Default Send Timeout Settings to Socket
					setSockTimeout(tcpsocket, SO_SNDTIMEO, rexmt_int);

					// Disable Nagle Algo to send immediately. Or may be we shouldn't disable Nagle since there is PtpFlush function?
					setSockNoDelay(tcpsocket, 1);

					// Binding Information for local Port
					struct sockaddr_in addr {};
					// addr.sin_len = sizeof(addr);
					addr.sin_family = AF_INET;
					addr.sin_addr.s_addr = INADDR_ANY;
					if (isLocalServer) {
						getLocalIp(&addr);
					}
					uint16_t requestedport = static_cast<int>(sport + static_cast<int>(portOffset));
					// Avoid getting random port due to port offset when original port wasn't 0 (ie. original_port + port_offset = 65536 = 0)
					if (requestedport == 0 && sport > 0)
						requestedport = 65535; // Hopefully it will be safe to default it to 65535 since there can't be more than one port that can bumped into 65536
					// Show a warning about privileged ports
					if (requestedport != 0 && requestedport < 1024) {
						WARN_LOG(Log::sceNet, "sceNetAdhocPtpOpen - Ports below 1024(ie. %hu) may require Admin Privileges", requestedport);
					}
					addr.sin_port = htons(requestedport);

					// Bound Socket to local Port
					if (bind(tcpsocket, (struct sockaddr*)&addr, sizeof(addr)) == 0) {
						// Update sport with the port assigned internal->lport = ntohs(local.sin_port)
						socklen_t len = sizeof(addr);
						if (getsockname(tcpsocket, (struct sockaddr*)&addr, &len) == 0) {
							uint16_t boundport = ntohs(addr.sin_port);
							if (sport + static_cast<int>(portOffset) >= 65536 || static_cast<int>(boundport) - static_cast<int>(portOffset) <= 0)
								WARN_LOG(Log::sceNet, "sceNetAdhocPtpOpen - Wrapped Port Detected: Original(%d) -> Requested(%d), Bound(%d) -> BoundOriginal(%d)", sport, requestedport, boundport, boundport - portOffset);
							sport = boundport - portOffset;
						}

						// Allocate Memory
						AdhocSocket* internal = (AdhocSocket*)malloc(sizeof(AdhocSocket));

						// Allocated Memory
						if (internal != NULL) {
							// Find Free Translator ID
							// FIXME: We should probably use an increasing index instead of looking for an empty slot from beginning if we want to simulate a real socket id
							int i = 0;
							for (; i < MAX_SOCKET; i++) if (adhocSockets[i] == NULL) break;

							// Found Free Translator ID
							if (i < MAX_SOCKET) {
								// Clear Memory
								memset(internal, 0, sizeof(AdhocSocket));

								// Socket Type
								internal->type = SOCK_PTP;
								internal->retry_interval = rexmt_int;
								internal->retry_count = rexmt_cnt;
								internal->nonblocking = flag;
								internal->buffer_size = bufsize;
								internal->isClient = isClient;

								// Copy Infrastructure Socket ID
								internal->data.ptp.id = tcpsocket;

								// Copy Address & Port Information
								internal->data.ptp.laddr = *saddr;
								internal->data.ptp.paddr = *daddr;
								internal->data.ptp.lport = sport;
								internal->data.ptp.pport = dport;

								// Link PTP Socket
								adhocSockets[i] = internal;

								// Add Port Forward to Router. We may not even need to forward this local port, since PtpOpen usually have port 0 (any port) as source port and followed by PtpConnect (which mean acting as Client), right?
								//sceNetPortOpen("TCP", sport);
								if (!isClient)
									UPnP_Add(IP_PROTOCOL_TCP, isOriPort ? sport : sport + portOffset, sport + portOffset);

								// Switch to non-blocking for futher usage
								changeBlockingMode(tcpsocket, 1);

								// Initiate PtpConnect (ie. The Warriors seems to try to PtpSend right after PtpOpen without trying to PtpConnect first)
								// TODO: Need to handle ECONNREFUSED better on non-Windows, if there are games that never called PtpConnect and only relies on [blocking?] PtpOpen to get connected
								NetAdhocPtp_Connect(i + 1, rexmt_int, 1, false);

								// Workaround to give some time to get connected before returning from PtpOpen over high latency
								INFO_LOG(Log::sceNet, "sceNetAdhocPtpOpen - PSP Socket id: %i, Host Socket id: %i", i + 1, tcpsocket);

								// Return PTP Socket id
								if (g_Config.bForcedFirstConnect && internal->attemptCount == 1) {
									return hleDelayResult(hleLogDebug(Log::sceNet, i + 1), "delayed ptpopen", rexmt_int);
								} else {
									return hleLogDebug(Log::sceNet, i + 1);
								}
							}

							// Free Memory
							free(internal);
						}
					}
					else {
						ERROR_LOG(Log::sceNet, "Socket error (%i) when binding port %u", socket_errno, ntohs(addr.sin_port));
						auto n = GetI18NCategory(I18NCat::NETWORKING);
						g_OSD.Show(OSDType::MESSAGE_ERROR,
							std::string(n->T("Failed to Bind Port")) + " " + std::to_string(sport + portOffset) + "\n" + std::string(n->T("Please change your Port Offset")), 0.0f, "portbindfail");
					}

					// Close Socket
					closesocket(tcpsocket);

					// Port not available (exclusively in use?)
					return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_PORT_NOT_AVAIL, "port not available"); // SCE_NET_ADHOC_ERROR_PORT_IN_USE; // SCE_NET_ADHOC_ERROR_INVALID_PORT;
				}
			}

			// Invalid Arguments
			return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
		}

		// Invalid Addresses
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ADDR, "invalid address"); // SCE_NET_ADHOC_ERROR_INVALID_ARG;
	}

	// Library is uninitialized
	return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "adhoc not initialized");
}

// On a POSIX accept, returned socket may inherits properties from the listening socket, does PtpAccept also have similar behavior?
int AcceptPtpSocket(int ptpId, int newsocket, sockaddr_in& peeraddr, SceNetEtherAddr* addr, u16_le* port) {
	// Cast Socket
	auto socket = adhocSockets[ptpId - 1];
	auto& ptpsocket = socket->data.ptp;

	// Ignore SIGPIPE when supported (ie. BSD/MacOS)
	setSockNoSIGPIPE(newsocket, 1);

	// Enable Port Re-use
	setSockReuseAddrPort(newsocket);

	// Disable Nagle Algo to send immediately. Or may be we shouldn't disable Nagle since there is PtpFlush function?
	setSockNoDelay(newsocket, 1);

	// Local Address Information
	struct sockaddr_in local;
	memset(&local, 0, sizeof(local));
	socklen_t locallen = sizeof(local);

	// Grab Local Address
	if (getsockname(newsocket, (struct sockaddr*)&local, &locallen) == 0) {
		// Peer MAC
		SceNetEtherAddr mac;

		// Find Peer MAC
		if (resolveIP(peeraddr.sin_addr.s_addr, &mac)) {
			// Allocate Memory
			AdhocSocket* internal = (AdhocSocket*)malloc(sizeof(AdhocSocket));

			// Allocated Memory
			if (internal != NULL) {
				// Find Free Translator ID
				// FIXME: We should probably use an increasing index instead of looking for an empty slot from beginning if we want to simulate a real socket id
				int i = 0;
				for (; i < MAX_SOCKET; i++) if (adhocSockets[i] == NULL) break;

				// Found Free Translator ID
				if (i < MAX_SOCKET) {
					// Clear Memory
					memset(internal, 0, sizeof(AdhocSocket));

					// Inherits some of Listening socket's properties
					// Socket Type
					internal->type = SOCK_PTP;
					internal->nonblocking = socket->nonblocking;
					internal->attemptCount = 1; // Used to differentiate between closed state of disconnected socket and not connected yet.
					internal->retry_interval = socket->retry_interval;
					internal->retry_count = socket->retry_count;
					internal->isClient = true;

					// Enable KeepAlive
					setSockKeepAlive(newsocket, true, internal->retry_interval / 1000000L, internal->retry_count);

					// Copy Socket Descriptor to Structure
					internal->data.ptp.id = newsocket;

					// Change socket MSS
					setSockMSS(newsocket, PSP_ADHOC_PTP_MSS);

					// Set Default Buffer Size or inherit the size?
					internal->buffer_size = socket->buffer_size;
					setSockBufferSize(newsocket, SO_SNDBUF, internal->buffer_size*5); //PSP_ADHOC_PTP_MSS
					setSockBufferSize(newsocket, SO_RCVBUF, internal->buffer_size*10); //PSP_ADHOC_PTP_MSS*10

					// Copy Local Address Data to Structure
					getLocalMac(&internal->data.ptp.laddr);
					internal->data.ptp.lport = ntohs(local.sin_port) - portOffset;

					// Copy Peer Address Data to Structure
					internal->data.ptp.paddr = mac;
					internal->data.ptp.pport = ntohs(peeraddr.sin_port) - portOffset;

					// Set Connection State
					internal->data.ptp.state = ADHOC_PTP_STATE_ESTABLISHED;

					// Return Peer Address & Port Information
					if (addr != NULL)
						*addr = internal->data.ptp.paddr;
					if (port != NULL)
						*port = internal->data.ptp.pport;

					// Link PTP Socket
					adhocSockets[i] = internal;

					// Add Port Forward to Router. Or may be doesn't need to be forwarded since local port already accessible from outside if others were able to connect & get accepted at this point, right?
					//sceNetPortOpen("TCP", internal->lport);
					//g_PortManager.Add(IP_PROTOCOL_TCP, internal->lport + portOffset);

					// Switch to non-blocking for futher usage
					changeBlockingMode(newsocket, 1);

					// Return Socket
					return hleLogDebug(Log::sceNet, i + 1, "Established (%s:%u) - state: %d", ip2str(peeraddr.sin_addr).c_str(), internal->data.ptp.pport, internal->data.ptp.state);
				}

				// Free Memory
				free(internal);
			}
		}
	}

	// Close Socket
	closesocket(newsocket);

	return hleLogError(Log::sceNet, -1, "sceNetAdhocPtpAccept[%i]: Failed (Socket Closed)", ptpId);
}

/**
 * Adhoc Emulator PTP Connection Acceptor
 * @param id Socket File Descriptor
 * @param addr OUT: Peer MAC Address
 * @param port OUT: Peer Port
 * @param timeout Accept Timeout (in Microseconds)
 * @param flag Nonblocking Flag
 * @return Socket ID >= 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_SOCKET_ALERTED, ADHOC_SOCKET_ID_NOT_AVAIL, ADHOC_WOULD_BLOCK, ADHOC_TIMEOUT, ADHOC_NOT_LISTENED, ADHOC_THREAD_ABORTED, NET_INTERNAL
 */
static int sceNetAdhocPtpAccept(int id, u32 peerMacAddrPtr, u32 peerPortPtr, int timeout, int flag) {

	SceNetEtherAddr * addr = NULL;
	if (Memory::IsValidAddress(peerMacAddrPtr)) {
		addr = PSPPointer<SceNetEtherAddr>::Create(peerMacAddrPtr);
	}
	uint16_t * port = NULL; //
	if (Memory::IsValidAddress(peerPortPtr)) {
		port = (uint16_t *)Memory::GetPointerOrException(peerPortPtr);
	}
	if (flag == 0) { // Prevent spamming Debug Log with retries of non-bocking socket
		DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpAccept(%d, [%08x]=%s, [%08x]=%u, %d, %u) at %08x", id, peerMacAddrPtr, mac2str(addr).c_str(), peerPortPtr, port ? *port : -1, timeout, flag, currentMIPS->pc);
	} else {
		VERBOSE_LOG(Log::sceNet, "sceNetAdhocPtpAccept(%d, [%08x]=%s, [%08x]=%u, %d, %u) at %08x", id, peerMacAddrPtr, mac2str(addr).c_str(), peerPortPtr, port ? *port : -1, timeout, flag, currentMIPS->pc);
	}
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}

	// Library is initialized
	if (netAdhocInited) {
		// TODO: Validate Arguments. GTA:VCS seems to use 0/null for the peerPortPtr, and Bomberman Panic Bomber is using null/0 on both peerMacAddrPtr & peerPortPtr, so i guess it's optional.
		if (true) { // FIXME: Not sure what kind of arguments considered as invalid (need to be tested on a homebrew), might be the flag?
			// Valid Socket
			if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
				// Cast Socket
				auto socket = adhocSockets[id - 1];
				auto& ptpsocket = socket->data.ptp;
				socket->nonblocking = flag;

				if (socket->flags & ADHOC_F_ALERTACCEPT) {
					socket->alerted_flags |= ADHOC_F_ALERTACCEPT;

					return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
				}

				// Listener Socket
				if (ptpsocket.state == ADHOC_PTP_STATE_LISTEN) {
					hleEatMicro(50);

					// Address Information
					struct sockaddr_in peeraddr;
					memset(&peeraddr, 0, sizeof(peeraddr));
					socklen_t peeraddrlen = sizeof(peeraddr);
					int error = 0;

					int newsocket = 0;
					if (serverHasRelay) {
						newsocket = ptp_accept_postoffice(id - 1, addr, port);
						if (newsocket >= 0) {
							return newsocket;
						} else {
							newsocket = SOCKET_ERROR;
							error = EAGAIN;
						}
					} else {
						// Check if listening socket is ready to accept
						newsocket = IsSocketReady(ptpsocket.id, true, false, &error);
						if (newsocket > 0) {
							// Accept Connection
							newsocket = accept(ptpsocket.id, (struct sockaddr*)&peeraddr, &peeraddrlen);
							error = socket_errno;
						}
					}

					if (newsocket == 0 || (newsocket == SOCKET_ERROR && (error == EAGAIN || error == EWOULDBLOCK))) {
						if (flag == 0) {
							// Simulate blocking behaviour with non-blocking socket
							u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | ptpsocket.id;
							return WaitBlockingAdhocSocket(threadSocketId, PTP_ACCEPT, id, nullptr, nullptr, timeout, addr, port, "ptp accept");
						}
						// Prevent spamming Debug Log with retries of non-bocking socket
						else {
							VERBOSE_LOG(Log::sceNet, "sceNetAdhocPtpAccept[%i]: Socket Error (%i)", id, error);
						}
					}

					// Accepted New Connection
					if (newsocket > 0) {
						int newid = AcceptPtpSocket(id, newsocket, peeraddr, addr, port);
						if (newid >= 0)
							return newid;
					}

					// Action would block
					if (flag)
						return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");

					// Timeout
					return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_TIMEOUT, "timeout");
				}

				// Client Socket
				return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_LISTENED, "not listened");
			}

			// Invalid Socket
			return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
		}

		// Invalid Arguments
		return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
	}

	// Library is uninitialized
	return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

int NetAdhocPtp_Connect(int id, int timeout, int flag, bool allowForcedConnect) {
	// Library is initialized
	if (netAdhocInited)
	{
		// Valid Socket
		if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
			// Cast Socket
			auto socket = adhocSockets[id - 1];
			auto& ptpsocket = socket->data.ptp;
			socket->nonblocking = flag;

			if (socket->flags & ADHOC_F_ALERTCONNECT) {
				socket->alerted_flags |= ADHOC_F_ALERTCONNECT;

				return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
			}

			// Phantasy Star Portable 2 will try to reconnect even when previous connect already success, so we should return success too if it's already connected
			if (ptpsocket.state == ADHOC_PTP_STATE_ESTABLISHED)
				return 0;

			// Valid Client Socket
			if (ptpsocket.state == ADHOC_PTP_STATE_CLOSED || ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT) {
				hleEatMicro(50);
				// Target Address
				struct sockaddr_in sin;
				memset(&sin, 0, sizeof(sin));

				// Setup Target Address
				// sin.sin_len = sizeof(sin);
				sin.sin_family = AF_INET;
				sin.sin_port = htons(ptpsocket.pport + portOffset);
				u16 finalPortOffset;

				// Grab Peer IP
				if (resolveMAC(&ptpsocket.paddr, (uint32_t*)&sin.sin_addr.s_addr, &finalPortOffset)) {
					// Some games (ie. PSP2) might try to talk to it's self, not sure if they talked through WAN or LAN when using public Adhoc Server tho
					sin.sin_port = htons(ptpsocket.pport + finalPortOffset);

					// Connect Socket to Peer
					// NOTE: Based on what i read at stackoverflow, The First Non-blocking POSIX connect will always returns EAGAIN/EWOULDBLOCK because it returns without waiting for ACK/handshake, But GvG Next Plus is treating non-blocking PtpConnect just like blocking connect, May be on a real PSP the first non-blocking sceNetAdhocPtpConnect can be successfull?
					int connectresult = 0;
					int errorcode = 0;
					if (serverHasRelay) {
						connectresult = ptp_connect_postoffice(id - 1, __func__);
						if (connectresult != 0) {
							connectresult = SOCKET_ERROR;
							errorcode = EAGAIN;
						}
					} else {
						connectresult = connect(ptpsocket.id, (struct sockaddr*)&sin, sizeof(sin));
						errorcode = socket_errno;
					}

					if (connectresult == SOCKET_ERROR) {
						if (errorcode == EAGAIN || errorcode == EWOULDBLOCK || errorcode == EALREADY || errorcode == EISCONN)
							DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i]: Socket Error (%i) to %s:%u", id, errorcode, ip2str(sin.sin_addr).c_str(), ptpsocket.pport);
						else
							ERROR_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i]: Socket Error (%i) to %s:%u", id, errorcode, ip2str(sin.sin_addr).c_str(), ptpsocket.pport);
					}

					// Instant Connection (Lucky!)
					if (connectresult != SOCKET_ERROR || errorcode == EISCONN) {
						socket->attemptCount++;
						socket->lastAttempt = CoreTiming::GetGlobalTimeUsScaled();
						socket->internalLastAttempt = socket->lastAttempt;
						// Set Connected State
						ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;

						return hleLogDebug(Log::sceNet, 0, "sceNetAdhocPtpConnect[%i:%u]: Already Connected to %s:%u", id, ptpsocket.lport, ip2str(sin.sin_addr).c_str(), ptpsocket.pport);
					}

					// Error handling
					else if (connectresult == SOCKET_ERROR) {
						// Connection in Progress, or
						// ECONNREFUSED = No connection could be made because the target device actively refused it (on Windows/Linux/Android), or no one listening on the remote address (on Linux/Android) thus should try to connect again later (treated similarly to ETIMEDOUT/ENETUNREACH).
						if (serverHasRelay || connectInProgress(errorcode) || errorcode == ECONNREFUSED) {
							if (serverHasRelay || connectInProgress(errorcode))
							{
								ptpsocket.state = ADHOC_PTP_STATE_SYN_SENT;
							}
							// On Windows you can call connect again using the same socket after ECONNREFUSED/ETIMEDOUT/ENETUNREACH error, but on non-Windows you'll need to recreate the socket first
							else {
								DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: Recreating Socket %i, errno = %i, state = %i, attempt = %i", id, ptpsocket.lport, ptpsocket.id, errorcode, ptpsocket.state, socket->attemptCount);
								if (RecreatePtpSocket(id) < 0) {
									WARN_LOG(Log::sceNet, "sceNetAdhocPtpConnect[%i:%u]: Failed to Recreate Socket", id, ptpsocket.lport);
								}
								ptpsocket.state = ADHOC_PTP_STATE_CLOSED;
							}
							socket->attemptCount++;
							socket->lastAttempt = CoreTiming::GetGlobalTimeUsScaled();
							socket->internalLastAttempt = socket->lastAttempt;
							// Blocking Mode
							// Workaround: Forcing first attempt to be blocking to prevent issue related to lobby or high latency networks. (can be useful for GvG Next Plus, Dissidia 012, and Fate Unlimited Codes)
							if (!flag || (allowForcedConnect && g_Config.bForcedFirstConnect && socket->attemptCount <= 1)) {
								// Simulate blocking behaviour with non-blocking socket
								u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | ptpsocket.id;
								if (sendTargetPeers.find(threadSocketId) != sendTargetPeers.end()) {
									return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_BUSY, "Socket %d is busy!", ptpsocket.id);
								}

								AdhocSendTargets dest = { 0, {}, false };
								dest.peers.push_back({ sin.sin_addr.s_addr, ptpsocket.pport, finalPortOffset });
								sendTargetPeers[threadSocketId] = dest;
								return WaitBlockingAdhocSocket(threadSocketId, PTP_CONNECT, id, nullptr, nullptr, (flag) ? std::max((int)socket->retry_interval, timeout) : timeout, nullptr, nullptr, "ptp connect");
							}
							// NonBlocking Mode
							else {
								// Returning WOULD_BLOCK as Workaround for SCE_NET_ADHOC_ERROR_CONNECTION_REFUSED to be more cross-platform, since there is no way to simulate SCE_NET_ADHOC_ERROR_CONNECTION_REFUSED properly on Windows
								return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");
							}
						}
					}
				}

				// Peer not found
				return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ADDR, "invalid address"); // SCE_NET_ADHOC_ERROR_WOULD_BLOCK / SCE_NET_ADHOC_ERROR_TIMEOUT
			}

			// Not a valid Client Socket
			return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_OPENED, "not opened");
		}

		// Invalid Socket
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
	}

	// Library is uninitialized
	return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

/**
 * Adhoc Emulator PTP Connection Opener
 * @param id Socket File Descriptor
 * @param timeout Connect Timeout (in Microseconds)
 * @param flag Nonblocking Flag
 * @return 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_CONNECTION_REFUSED, ADHOC_SOCKET_ALERTED, ADHOC_WOULD_BLOCK, ADHOC_TIMEOUT, ADHOC_NOT_OPENED, ADHOC_THREAD_ABORTED, NET_INTERNAL
 */
static int sceNetAdhocPtpConnect(int id, int timeout, int flag) {
	INFO_LOG(Log::sceNet, "sceNetAdhocPtpConnect(%i, %i, %i) at %08x", id, timeout, flag, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}

	return NetAdhocPtp_Connect(id, timeout, flag);
}

static int ptp_close_postoffice(int idx){
	AdhocSocket *internal = adhocSockets[idx];

	// sync
	if (internal->connectThread != NULL) {
		internal->connectThread->join();
		delete internal->connectThread;
	}

	void *socket = internal->postofficeHandle;
	if (socket != NULL) {
		if (internal->data.ptp.state == ADHOC_PTP_STATE_LISTEN) {
			ptp_listen_close(socket);
		} else {
			ptp_close(socket);
		}
	}
	adhocSockets[idx] = NULL;
	free(internal);
	INFO_LOG(Log::sceNet, "%s: closed ptp socket with id %d", __func__, idx + 1);
	return 0;
}

int NetAdhocPtp_Close(int id, int unknown) {
	// Library is initialized
	if (netAdhocInited) {
		// Valid Arguments
		if (id > 0 && id <= MAX_SOCKET) {
			// Cast Socket
			auto socket = adhocSockets[id - 1];

			// Valid Socket
			if (socket != NULL && socket->type == SOCK_PTP) {
				if (serverHasRelay)
					return ptp_close_postoffice(id - 1);

				// Close Connection
				shutdown(socket->data.ptp.id, SD_RECEIVE);
				closesocket(socket->data.ptp.id);

				// Remove Port Forward from Router
				//sceNetPortClose("TCP", socket->lport);
				//g_PortManager.Remove(IP_PROTOCOL_TCP, isOriPort ? socket->lport : socket->lport + portOffset); // Let's not remove mapping in real-time as it could cause lags/disconnection when joining a room with slow routers

				// Free Memory
				free(socket);

				// Free Reference
				adhocSockets[id - 1] = NULL;

				// Success
				return 0;
			}

			return SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID;
		}

		// Invalid Argument
		return SCE_NET_ADHOC_ERROR_INVALID_ARG;
	}

	// Library is uninitialized
	return SCE_NET_ADHOC_ERROR_NOT_INITIALIZED;
}

/**
 * Adhoc Emulator PTP Socket Closer
 * @param id Socket File Descriptor
 * @param flag Bitflags (Unused)
 * @return 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED
 */
static int sceNetAdhocPtpClose(int id, int unknown) {
	INFO_LOG(Log::sceNet,"sceNetAdhocPtpClose(%d,%d) at %08x",id,unknown,currentMIPS->pc);
	/*if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}*/

	return NetAdhocPtp_Close(id, unknown);
}

static int ptp_listen_postoffice(const SceNetEtherAddr *saddr, uint16_t sport, uint32_t bufsize) {
	if (relayDisabled) {
		return ERROR_NET_NO_SPACE;
	}

	// server connect delegated to accept
	AdhocSocket *internal = (AdhocSocket *)malloc(sizeof(AdhocSocket));
	if (internal == NULL) {
		ERROR_LOG(Log::sceNet, "%s: out of heap memory when creating ptp listen socket", __func__);
		return ERROR_NET_NO_SPACE;
	}

	internal->postofficeHandle = NULL;
	internal->type = SOCK_PTP;
	internal->data.ptp.laddr = *saddr;
	internal->data.ptp.lport = sport;
	internal->data.ptp.state = ADHOC_PTP_STATE_LISTEN;
	internal->data.ptp.rcv_sb_cc = bufsize;
	internal->data.ptp.snd_sb_cc = 0;
	internal->flags = 0;
	internal->connectThread = NULL;
	internal->lastAttempt = 0;
	internal->internalLastAttempt = 0;

	AdhocSocket **slot = NULL;
	int i;
	for (i = 0; i < MAX_SOCKET; i++) {
		if (adhocSockets[i] == NULL) {
			slot = &adhocSockets[i];
			break;
		}
	}

	if (slot == NULL) {
		ERROR_LOG(Log::sceNet, "%s: out of socket slots when creating adhoc ptp listen socket", __func__);
		free(internal);
		return ERROR_NET_NO_SPACE;
	}

	internal->data.ptp.id = AEMU_POSTOFFICE_ID_BASE + i;

	*slot = internal;
	ptp_listen_postoffice_recover(i);
	INFO_LOG(Log::sceNet, "%s: created ptp listen socket with id %d %p", __func__, i + 1, internal->postofficeHandle);
	return i + 1;
}

/**
 * Adhoc Emulator PTP Passive Socket Creator
 * @param saddr Local MAC (Unused)
 * @param sport Local Binding Port
 * @param bufsize Socket Buffer Size
 * @param rexmt_int Retransmit Interval (in Microseconds)
 * @param rexmt_cnt Retransmit Count
 * @param backlog Size of Connection Queue
 * @param flag Bitflags (Unused)
 * @return Socket ID > 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_ADDR, ADHOC_INVALID_PORT, ADHOC_SOCKET_ID_NOT_AVAIL, ADHOC_PORT_NOT_AVAIL, ADHOC_PORT_IN_USE, NET_NO_SPACE
 */
static int sceNetAdhocPtpListen(const char *srcmac, int sport, int bufsize, int rexmt_int, int rexmt_cnt, int backlog, int flag) {
	INFO_LOG(Log::sceNet, "sceNetAdhocPtpListen(%s, %d, %d, %d, %d, %d, %d) at %08x", mac2str((SceNetEtherAddr*)srcmac).c_str(), sport,bufsize,rexmt_int,rexmt_cnt,backlog,flag, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}
	// Library is initialized
	SceNetEtherAddr * saddr = (SceNetEtherAddr *)srcmac;
	bool isClient = false;
	if (netAdhocInited) {
		// Some games (ie. DBZ Shin Budokai 2) might be getting the saddr/srcmac content from SaveState and causing problems :( So we try to fix it here
		if (saddr != NULL) {
			getLocalMac(saddr);
		}
		// Valid Address. FIXME: MAC only valid after successful attempt to Create/Connect/Join a Group? (ie. adhocctlCurrentMode != ADHOCCTL_MODE_NONE)
		if ((adhocctlCurrentMode != ADHOCCTL_MODE_NONE) && saddr != NULL && isLocalMAC(saddr)) {
			// It's allowed to Listen and Open the same PTP port, But it's not allowed to Listen or Open the same PTP port twice.
			if (isPTPPortInUse(sport, true)) {
				// FIXME: When PORT_IN_USE error occured it seems the index to the socket id also increased, which means it tries to create & bind the socket first and then closes it due to failed to bind
				return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_PORT_IN_USE, "port in use");
			}

			// Random Port required
			if (sport == 0) {
				isClient = true;
				//sport 0 should be shifted back to 0 when using offset Phantasy Star Portable 2 use this
				sport = -static_cast<int>(portOffset);
			}

			// Valid Arguments
			if (bufsize > 0 && rexmt_int > 0 && rexmt_cnt > 0 && backlog > 0)
			{
				if (serverHasRelay)
					return ptp_listen_postoffice(saddr, sport, bufsize);

				// Create Infrastructure Socket (?)
				// Socket is remapped through adhocSockets
				int tcpsocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

				// Valid Socket produced
				if (tcpsocket > 0) {
					// Change socket MSS
					setSockMSS(tcpsocket, PSP_ADHOC_PTP_MSS);

					// Change socket buffer size to be consistent on all platforms.
					setSockBufferSize(tcpsocket, SO_SNDBUF, bufsize*5); //PSP_ADHOC_PTP_MSS
					setSockBufferSize(tcpsocket, SO_RCVBUF, bufsize*10); //PSP_ADHOC_PTP_MSS*10

					// Enable KeepAlive
					setSockKeepAlive(tcpsocket, true, rexmt_int / 1000000L, rexmt_cnt);

					// Ignore SIGPIPE when supported (ie. BSD/MacOS)
					setSockNoSIGPIPE(tcpsocket, 1);

					// Enable Port Re-use
					setSockReuseAddrPort(tcpsocket);

					// Apply Default Receive Timeout Settings to Socket
					setSockTimeout(tcpsocket, SO_RCVTIMEO, rexmt_int);

					// Disable Nagle Algo to send immediately. Or may be we shouldn't disable Nagle since there is PtpFlush function?
					setSockNoDelay(tcpsocket, 1);

					// Binding Information for local Port
					struct sockaddr_in addr {};
					addr.sin_family = AF_INET;
					addr.sin_addr.s_addr = INADDR_ANY;
					if (isLocalServer) {
						getLocalIp(&addr);
					}
					uint16_t requestedport = static_cast<int>(sport + static_cast<int>(portOffset));
					// Avoid getting random port due to port offset when original port wasn't 0 (ie. original_port + port_offset = 65536 = 0)
					if (requestedport == 0 && sport > 0)
						requestedport = 65535; // Hopefully it will be safe to default it to 65535 since there can't be more than one port that can bumped into 65536
					// Show a warning about privileged ports
					if (requestedport != 0 && requestedport < 1024) {
						WARN_LOG(Log::sceNet, "sceNetAdhocPtpListen - Ports below 1024(ie. %hu) may require Admin Privileges", requestedport);
					}
					addr.sin_port = htons(requestedport);

					int iResult = 0;
					// Bound Socket to local Port
					if ((iResult = bind(tcpsocket, (struct sockaddr*)&addr, sizeof(addr))) == 0) {
						// Update sport with the port assigned internal->lport = ntohs(local.sin_port)
						socklen_t len = sizeof(addr);
						if (getsockname(tcpsocket, (struct sockaddr*)&addr, &len) == 0) {
							uint16_t boundport = ntohs(addr.sin_port);
							if (sport + static_cast<int>(portOffset) >= 65536 || static_cast<int>(boundport) - static_cast<int>(portOffset) <= 0)
								WARN_LOG(Log::sceNet, "sceNetAdhocPtpListen - Wrapped Port Detected: Original(%d) -> Requested(%d), Bound(%d) -> BoundOriginal(%d)", sport, requestedport, boundport, boundport - portOffset);
							sport = boundport - portOffset;
						}
						// Switch into Listening Mode
						if ((iResult = listen(tcpsocket, backlog)) == 0) {
							// Allocate Memory
							AdhocSocket* internal = (AdhocSocket*)malloc(sizeof(AdhocSocket));

							// Allocated Memory
							if (internal != NULL) {
								// Find Free Translator ID
								// FIXME: We should probably use an increasing index instead of looking for an empty slot from beginning if we want to simulate a real socket id
								int i = 0;
								for (; i < MAX_SOCKET; i++) if (adhocSockets[i] == NULL) break;

								// Found Free Translator ID
								if (i < MAX_SOCKET) {
									// Clear Memory
									memset(internal, 0, sizeof(AdhocSocket));

									// Socket Type
									internal->type = SOCK_PTP;
									internal->retry_interval = rexmt_int;
									internal->retry_count = rexmt_cnt;
									internal->nonblocking = flag;
									internal->buffer_size = bufsize;
									internal->isClient = isClient;

									// Copy Infrastructure Socket ID
									internal->data.ptp.id = tcpsocket;

									// Copy Address & Port Information
									internal->data.ptp.laddr = *saddr;
									internal->data.ptp.lport = sport;

									// Flag Socket as Listener
									internal->data.ptp.state = ADHOC_PTP_STATE_LISTEN;

									// Link PTP Socket
									adhocSockets[i] = internal;

									// Add Port Forward to Router
									//sceNetPortOpen("TCP", sport);
									UPnP_Add(IP_PROTOCOL_TCP, isOriPort ? sport : sport + portOffset, sport + portOffset);

									// Switch to non-blocking for futher usage
									changeBlockingMode(tcpsocket, 1);

									// Return PTP Socket id
									return hleLogDebug(Log::sceNet, i + 1, "sceNetAdhocPtpListen - PSP Socket id: %i, Host Socket id: %i", i + 1, tcpsocket);
								}

								// Free Memory
								free(internal);
							}
						}
					}
					else {
						auto n = GetI18NCategory(I18NCat::NETWORKING);
						g_OSD.Show(OSDType::MESSAGE_ERROR, std::string(n->T("Failed to Bind Port")) + " " + std::to_string(sport + portOffset) + "\n" + std::string(n->T("Please change your Port Offset")), 0.0f, "portbindfail");
					}

					if (iResult == SOCKET_ERROR) {
						int error = socket_errno;
						ERROR_LOG(Log::sceNet, "sceNetAdhocPtpListen[%i]: Socket Error (%i)", sport, error);
					}

					// Close Socket
					closesocket(tcpsocket);

					// Port not available (exclusively in use?)
					return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_PORT_NOT_AVAIL, "port not available"); //SCE_NET_ADHOC_ERROR_PORT_IN_USE; // SCE_NET_ADHOC_ERROR_INVALID_PORT;
				}

				// Socket not available
				return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ID_NOT_AVAIL, "socket id not available");
			}

			// Invalid Arguments
			return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
		}

		// Invalid Addresses
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ADDR, "invalid address");
	}

	// Library is uninitialized
	return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "adhoc not initialized");
}

/**
 * Adhoc Emulator PTP Sender
 * @param id Socket File Descriptor
 * @param data Data Payload
 * @param len IN: Length of Payload OUT: Sent Data (in Bytes)
 * @param timeout Send Timeout (in Microseconds)
 * @param flag Nonblocking Flag
 * @return 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_SOCKET_ALERTED, ADHOC_WOULD_BLOCK, ADHOC_TIMEOUT, ADHOC_NOT_CONNECTED, ADHOC_THREAD_ABORTED, ADHOC_INVALID_DATALEN, ADHOC_DISCONNECTED, NET_INTERNAL, NET_NO_SPACE
 */
static int sceNetAdhocPtpSend(int id, u32 dataAddr, u32 dataSizeAddr, int timeout, int flag) {
	DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend(%d,%08x,%08x,%d,%d) at %08x", id, dataAddr, dataSizeAddr, timeout, flag, currentMIPS->pc);

	int * len = (int *)Memory::GetPointerOrException(dataSizeAddr);
	const char * data = Memory::GetCharPointer(dataAddr);
	// Library is initialized
	if (netAdhocInited) {
		// Valid Socket
		if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
			// Cast Socket
			auto socket = adhocSockets[id - 1];
			auto& ptpsocket = socket->data.ptp;
			socket->nonblocking = flag;

			// Connected Socket
			if (ptpsocket.state == ADHOC_PTP_STATE_ESTABLISHED || ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT) {
				// Valid Arguments
				if (data != NULL && len != NULL && *len > 0) {
					// Schedule Timeout Removal
					//if (flag) timeout = 0; // JPCSP seems to always Send PTP as blocking, also a possibility to send to multiple destination?

					// Apply Send Timeout Settings to Socket
					if (timeout > 0)
						setSockTimeout(ptpsocket.id, SO_SNDTIMEO, timeout);

					if (socket->flags & ADHOC_F_ALERTSEND) {
						socket->alerted_flags |= ADHOC_F_ALERTSEND;

						return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
					}

					// Acquire Network Lock
					// _acquireNetworkLock();

					// Send Data
					int sent = 0;
					int error = 0;
					if (serverHasRelay) {
						sent = ptp_send_postoffice(id - 1, data, len);
						if (sent == 0) {
							// sent
							hleEatMicro(50);
							return 0;
						}
						if (sent == SOCKET_ERROR) {
							ptpsocket.state = ADHOC_PTP_STATE_CLOSED;
							return SCE_NET_ADHOC_ERROR_DISCONNECTED;
						}
						// SCE_NET_ADHOC_ERROR_WOULD_BLOCK
						sent = SOCKET_ERROR;
						error = EAGAIN;
					}else{
						sent = send(ptpsocket.id, data, *len, MSG_NOSIGNAL);
						error = socket_errno;
					}

					// Free Network Lock
					// _freeNetworkLock();

					// Success
					if (sent > 0) {
						hleEatMicro(50); // mostly 1ms, sometimes 1~10ms ? doesn't seems to be switching to a different thread during this duration
						// Save Length
						*len = sent;

						DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend[%i:%u]: Sent %u bytes to %s:%u\n", id, ptpsocket.lport, sent, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport);

						// Set to Established on successful Send when an attempt to Connect was initiated
						if (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT)
							ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;

						// Return Success
						return 0;
					}

					// Non-Critical Error
					else if (sent == SOCKET_ERROR && (error == EAGAIN || error == EWOULDBLOCK || (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT && (error == ENOTCONN || connectInProgress(error))))) {
						// Non-Blocking
						if (flag)
							return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");

						// Simulate blocking behaviour with non-blocking socket
						u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | ptpsocket.id;
						return WaitBlockingAdhocSocket(threadSocketId, PTP_SEND, id, (void*)data, len, timeout, nullptr, nullptr, "ptp send");
					}

					DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpSend[%i:%u -> %s:%u]: Result:%i (Error:%i)", id, ptpsocket.lport, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport, sent, error);

					// Change Socket State
					ptpsocket.state = ADHOC_PTP_STATE_CLOSED;

					// Disconnected
					return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_DISCONNECTED, "disconnected");
				}

				// Invalid Arguments
				return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");
			}

			// Not Connected
			return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CONNECTED, "not connected");
		}

		// Invalid Socket
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
	}

	// Library is uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

/**
 * Adhoc Emulator PTP Receiver
 * @param id Socket File Descriptor
 * @param buf Data Buffer
 * @param len IN: Buffersize OUT: Received Data (in Bytes)
 * @param timeout Receive Timeout (in Microseconds)
 * @param flag Nonblocking Flag
 * @return 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_SOCKET_ALERTED, ADHOC_WOULD_BLOCK, ADHOC_TIMEOUT, ADHOC_THREAD_ABORTED, ADHOC_DISCONNECTED, NET_INTERNAL
 */
static int sceNetAdhocPtpRecv(int id, u32 dataAddr, u32 dataSizeAddr, int timeout, int flag) {
	DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv(%d,%08x,%08x,%d,%d) at %08x", id, dataAddr, dataSizeAddr, timeout, flag, currentMIPS->pc);

	void * buf = (void *)Memory::GetPointerOrException(dataAddr);
	int * len = (int *)Memory::GetPointerOrException(dataSizeAddr);
	// Library is initialized
	if (netAdhocInited) {
		// Valid Arguments
		if (buf != NULL && len != NULL && *len > 0) {
			// Valid Socket
			if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
				// Cast Socket
				auto socket = adhocSockets[id - 1];
				auto& ptpsocket = socket->data.ptp;
				socket->nonblocking = flag;

				if (ptpsocket.state == ADHOC_PTP_STATE_ESTABLISHED || ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT) {
					// Schedule Timeout Removal
					//if (flag) timeout = 0;

					// Apply Receive Timeout Settings to Socket. Let's not wait forever (0 = indefinitely)
					if (timeout > 0)
						setSockTimeout(ptpsocket.id, SO_RCVTIMEO, timeout);

					if (socket->flags & ADHOC_F_ALERTRECV) {
						socket->alerted_flags |= ADHOC_F_ALERTRECV;

						return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
					}

					// Acquire Network Lock
					// _acquireNetworkLock();

					// TODO: Use a different thread (similar to sceIo) for recvfrom, recv & accept to prevent blocking-socket from blocking emulation
					int received = 0;
					int error = 0;

					if (serverHasRelay) {
						received = ptp_recv_postoffice(id - 1, buf, len);
						if (received == 0) {
							// we got data
							DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv[%i:%u]: Result:%i (Error:%i)", id, ptpsocket.lport, received, error);
							hleEatMicro(50);
							return 0;
						}
						if (received == SOCKET_ERROR) {
							// the socket died, let the game know
							ptpsocket.state = ADHOC_PTP_STATE_CLOSED;
							DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv[%i:%u]: Result:%i (Error:%i)", id, ptpsocket.lport, received, error);
							return SCE_NET_ADHOC_ERROR_DISCONNECTED;
						}
						// SCE_NET_ADHOC_ERROR_WOULD_BLOCK
						received = SOCKET_ERROR;
						error = EAGAIN;
					} else {
						// Receive Data. POSIX: May received 0 bytes when the remote peer already closed the connection.
						{
							RollbackWriteTracker::HostWriteScope hostWrite(buf, (size_t)std::max(0, *len));
							received = recv(ptpsocket.id, (char*)buf, std::max(0, *len), MSG_NOSIGNAL);
						}
						error = socket_errno;
					}

					if (received == SOCKET_ERROR && (error == EAGAIN || error == EWOULDBLOCK || (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT && (error == ENOTCONN || connectInProgress(error))))) {
						if (flag == 0) {
							// Simulate blocking behaviour with non-blocking socket
							u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | ptpsocket.id;
							return WaitBlockingAdhocSocket(threadSocketId, PTP_RECV, id, buf, len, timeout, nullptr, nullptr, "ptp recv");
						}

						return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");
					}

					// Free Network Lock
					// _freeNetworkLock();

					hleEatMicro(50);

					// Received Data
					if (received > 0) {
						// Save Length
						*len = received;

						// Update last recv timestamp, may cause disconnection not detected properly tho
						peerlock.lock();
						auto peer = findFriend(&ptpsocket.paddr);
						if (peer != NULL) peer->last_recv = CoreTiming::GetGlobalTimeUsScaled();
						peerlock.unlock();

						DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv[%i:%u]: Received %u bytes from %s:%u\n", id, ptpsocket.lport, received, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport);

						// Set to Established on successful Recv when an attempt to Connect was initiated
						if (ptpsocket.state == ADHOC_PTP_STATE_SYN_SENT)
							ptpsocket.state = ADHOC_PTP_STATE_ESTABLISHED;

						// Return Success
						return 0;
					}

					DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpRecv[%i:%u]: Result:%i (Error:%i)", id, ptpsocket.lport, received, error);

					if (*len == 0)
						return 0;

					// Change Socket State
					ptpsocket.state = ADHOC_PTP_STATE_CLOSED;

					// Disconnected
					return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_DISCONNECTED, "disconnected");
				}

				// Not Connected
				return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CONNECTED, "not connected");
			}

			// Invalid Socket
			return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
		}

		// Invalid Arguments
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid socket arg");
	}

	// Library is uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

int FlushPtpSocket(int socketId) {
	if (serverHasRelay) {
		// there's no manual flushing in the relay library, it's by default no delay there
		return 0;
	}

	// Get original Nagle algo value
	int n = getSockNoDelay(socketId);

	// Disable Nagle Algo to send immediately
	setSockNoDelay(socketId, 1);

	// Send Empty Data just to trigger Nagle on/off effect to flush the send buffer, Do we need to trigger this at all or is it automatically flushed?
	//changeBlockingMode(socket->id, nonblock);
	int ret = send(socketId, "", 0, MSG_NOSIGNAL);
	if (ret == SOCKET_ERROR) ret = socket_errno;
	//changeBlockingMode(socket->id, 1);

	// Restore/Enable Nagle Algo
	setSockNoDelay(socketId, n);

	return ret;
}

/**
 * Adhoc Emulator PTP Flusher
 * @param id Socket File Descriptor
 * @param timeout Flush Timeout (in Microseconds)
 * @param flag Nonblocking Flag
 * @return 0 on success or... ADHOC_NOT_INITIALIZED, ADHOC_INVALID_ARG, ADHOC_INVALID_SOCKET_ID, ADHOC_SOCKET_DELETED, ADHOC_SOCKET_ALERTED, ADHOC_WOULD_BLOCK, ADHOC_TIMEOUT, ADHOC_THREAD_ABORTED, ADHOC_DISCONNECTED, ADHOC_NOT_CONNECTED, NET_INTERNAL
 */
static int sceNetAdhocPtpFlush(int id, int timeout, int nonblock) {
	DEBUG_LOG(Log::sceNet,"sceNetAdhocPtpFlush(%d,%d,%d) at %08x", id, timeout, nonblock, currentMIPS->pc);

	// Library initialized
	if (netAdhocInited) {
		// Valid Socket
		if (id > 0 && id <= MAX_SOCKET && adhocSockets[id - 1] != NULL) {
			// Cast Socket
			auto socket = adhocSockets[id - 1];
			auto& ptpsocket = socket->data.ptp;
			socket->nonblocking = nonblock;

			if (socket->flags & ADHOC_F_ALERTFLUSH) {
				socket->alerted_flags |= ADHOC_F_ALERTFLUSH;

				return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED, "socket alerted");
			}

			// Connected Socket
			if (ptpsocket.state == ADHOC_PTP_STATE_ESTABLISHED) {
				hleEatMicro(50);
				// There are two ways to flush, you can either set TCP_NODELAY to 1 or TCP_CORK to 0.
				// Apply Send Timeout Settings to Socket
				setSockTimeout(ptpsocket.id, SO_SNDTIMEO, timeout);

				int error = FlushPtpSocket(ptpsocket.id);

				if (error == EAGAIN || error == EWOULDBLOCK) {
					// Non-Blocking
					if (nonblock)
						return hleLogVerbose(Log::sceNet, SCE_NET_ADHOC_ERROR_WOULD_BLOCK, "would block");

					// Simulate blocking behaviour with non-blocking socket
					u64 threadSocketId = ((u64)__KernelGetCurThread()) << 32 | ptpsocket.id;
					return WaitBlockingAdhocSocket(threadSocketId, PTP_FLUSH, id, nullptr, nullptr, timeout, nullptr, nullptr, "ptp flush");
				}

				if (error != 0)
					DEBUG_LOG(Log::sceNet, "sceNetAdhocPtpFlush[%i:%u -> %s:%u]: Error:%i", id, ptpsocket.lport, mac2str(&ptpsocket.paddr).c_str(), ptpsocket.pport, error);
			}

			// Dummy Result, Always success?
			return 0;
		}

		// Invalid Socket
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");
	}
	// Library uninitialized
	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_INITIALIZED, "not initialized");
}

/**
* Create own game object type data.
*
* @param dataAddr - A pointer to the game object data.
* @param size - Size of the game data.
*
* @return 0 on success, < 0 on error.
*/
static int sceNetAdhocGameModeCreateMaster(u32 dataAddr, int size) {
	WARN_LOG(Log::sceNet, "UNTESTED sceNetAdhocGameModeCreateMaster(%08x, %i) at %08x", dataAddr, size, currentMIPS->pc);
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	if (adhocctlCurrentMode != ADHOCCTL_MODE_GAMEMODE)
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_IN_GAMEMODE, "not in gamemode");

	if (!netAdhocGameModeEntered)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_ENTER_GAMEMODE, "not enter gamemode");

	if (size < 0 || !Memory::IsValidAddress(dataAddr))
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG, "invalid arg");

	if (masterGameModeArea.data)
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_ALREADY_CREATED, "already created"); // FIXME: Should we return a success instead? (need to test this on a homebrew)

	hleEatMicro(1000);
	SceNetEtherAddr localMac;
	getLocalMac(&localMac);
	gameModeBuffSize = std::max(gameModeBuffSize, size);
	u8* buf = (u8*)realloc(gameModeBuffer, gameModeBuffSize);
	if (buf)
		gameModeBuffer = buf;

	u8* data = (u8*)malloc(size);
	if (data) {
		Memory::Memcpy(data, dataAddr, size);
		masterGameModeArea = { 0, size, dataAddr, CoreTiming::GetGlobalTimeUsScaled(), 1, 0, localMac, data };
		StartGameModeScheduler();

		// Block current thread to sync initial master data after Master and all Replicas have been created
		if (replicaGameModeAreas.size() == (gameModeMacs.size() - 1)) {
			if (CoreTiming::IsScheduled(gameModeNotifyEvent)) {
				__KernelWaitCurThread(WAITTYPE_NET, GAMEMODE_WAITID, 0, 0, false, "syncing master data");
				DEBUG_LOG(Log::sceNet, "GameMode: Blocking Thread %d to Sync initial Master data", __KernelGetCurThread());
			}
		}
		return hleLogDebug(Log::sceNet, 0, "success"); // returned an id just like CreateReplica? always return 0?
	}

	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CREATED, "not created");
}

/**
* Create peer game object type data.
*
* @param mac - The mac address of the peer.
* @param dataAddr - A pointer to the game object data.
* @param size - Size of the game data.
*
* @return The id of the replica on success, < 0 on error.
*/
static int sceNetAdhocGameModeCreateReplica(const char *mac, u32 dataAddr, int size) {
	WARN_LOG(Log::sceNet, "UNTESTED sceNetAdhocGameModeCreateReplica(%s, %08x, %i) at %08x", mac2str((SceNetEtherAddr*)mac).c_str(), dataAddr, size, currentMIPS->pc);
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	if (adhocctlCurrentMode != ADHOCCTL_MODE_GAMEMODE)
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_IN_GAMEMODE, "not in gamemode");

	if (!netAdhocGameModeEntered)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_ENTER_GAMEMODE, "not enter gamemode");

	if (mac == nullptr || size < 0 || !Memory::IsValidAddress(dataAddr))
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG, "invalid arg");

	hleEatMicro(1000);
	int maxid = 0;
	auto it = std::find_if(replicaGameModeAreas.begin(), replicaGameModeAreas.end(),
		[mac, &maxid](GameModeArea const& e) {
			if (e.id > maxid) maxid = e.id;
			return IsMatch(e.mac, mac);
		});
	// MAC address already existed!
	if (it != replicaGameModeAreas.end()) {
		WARN_LOG(Log::sceNet, "sceNetAdhocGameModeCreateReplica - [%s] is already existed (id: %d)", mac2str((SceNetEtherAddr*)mac).c_str(), it->id);
		return it->id; // SCE_NET_ADHOC_ERROR_ALREADY_CREATED
	}

	int ret = 0;
	gameModeBuffSize = std::max(gameModeBuffSize, size);
	u8* buf = (u8*)realloc(gameModeBuffer, gameModeBuffSize);
	if (buf)
		gameModeBuffer = buf;

	u8* data = (u8*)malloc(size);
	if (data) {
		Memory::Memcpy(data, dataAddr, size);
		//int sock = sceNetAdhocPdpCreate(mac, ADHOC_GAMEMODE_PORT, size, 0);
		GameModeArea gma = { maxid + 1, size, dataAddr, CoreTiming::GetGlobalTimeUsScaled(), 0, 0, *(SceNetEtherAddr*)mac, data };
		replicaGameModeAreas.push_back(gma);
		ret = gma.id; // Valid id for replica is higher than 0?

		// Block current thread to sync initial master data after Master and all Replicas have been created
		if (masterGameModeArea.data != NULL && replicaGameModeAreas.size() == (gameModeMacs.size() - 1)) {
			if (CoreTiming::IsScheduled(gameModeNotifyEvent)) {
				__KernelWaitCurThread(WAITTYPE_NET, GAMEMODE_WAITID, ret, 0, false, "syncing master data");
				DEBUG_LOG(Log::sceNet, "GameMode: Blocking Thread %d to Sync initial Master data", __KernelGetCurThread());
			}
		}
		return hleLogInfo(Log::sceNet, ret, "success");
	}

	return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CREATED, "not created");
}

static int sceNetAdhocGameModeUpdateMaster() {
	DEBUG_LOG(Log::sceNet, "UNTESTED sceNetAdhocGameModeUpdateMaster() at %08x", currentMIPS->pc);
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	if (adhocctlCurrentMode != ADHOCCTL_MODE_GAMEMODE)
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_IN_GAMEMODE, "not in gamemode");

	if (!netAdhocGameModeEntered)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_ENTER_GAMEMODE, "not enter gamemode");

	if (masterGameModeArea.data) {
		Memory::Memcpy(masterGameModeArea.data, masterGameModeArea.addr, masterGameModeArea.size);
		masterGameModeArea.dataUpdated = 1;
		masterGameModeArea.updateTimestamp = CoreTiming::GetGlobalTimeUsScaled();
		// Reset sent marker
		for (auto& gma : replicaGameModeAreas)
			gma.dataSent = 0;
	}

	hleEatMicro(100);
	return 0;
}

int NetAdhocGameMode_DeleteMaster() {
	if (CoreTiming::IsScheduled(gameModeNotifyEvent)) {
		__KernelWaitCurThread(WAITTYPE_NET, GAMEMODE_WAITID, 0, 0, false, "deleting master data");
		DEBUG_LOG(Log::sceNet, "GameMode: Blocking Thread %d to End GameMode Scheduler", __KernelGetCurThread());
	}

	if (masterGameModeArea.data) {
		free(masterGameModeArea.data);
		masterGameModeArea.data = nullptr;
	}
	//NetAdhocPdp_Delete(masterGameModeArea.socket, 0);
	gameModePeerPorts.erase(masterGameModeArea.mac);
	masterGameModeArea = { 0 };

	if (replicaGameModeAreas.size() <= 0) {
		NetAdhocPdp_Delete(gameModeSocket, 0);
		gameModeSocket = (int)INVALID_SOCKET;
	}

	return 0;
}

static int sceNetAdhocGameModeDeleteMaster() {
	WARN_LOG(Log::sceNet, "UNTESTED sceNetAdhocGameModeDeleteMaster() at %08x", currentMIPS->pc);
	if (isZeroMAC(&masterGameModeArea.mac))
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CREATED, "not created");

	return NetAdhocGameMode_DeleteMaster();
}

static int sceNetAdhocGameModeUpdateReplica(int id, u32 infoAddr) {
	DEBUG_LOG(Log::sceNet, "UNTESTED sceNetAdhocGameModeUpdateReplica(%i, %08x) at %08x", id, infoAddr, currentMIPS->pc);
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	if (adhocctlCurrentMode != ADHOCCTL_MODE_GAMEMODE)
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_IN_GAMEMODE, "not in gamemode");

	if (!netAdhocGameModeEntered)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_ENTER_GAMEMODE, "not enter gamemode");

	auto it = std::find_if(replicaGameModeAreas.begin(), replicaGameModeAreas.end(),
		[id](GameModeArea const& e) {
			return e.id == id;
		});

	if (it == replicaGameModeAreas.end())
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CREATED, "not created");

	// Bomberman Panic Bomber is using 0/null on infoAddr, so i guess it's optional.
	GameModeUpdateInfo* gmuinfo = NULL;
	if (Memory::IsValidAddress(infoAddr)) {
		gmuinfo = (GameModeUpdateInfo*)Memory::GetPointerOrException(infoAddr);
	}

	for (auto& gma : replicaGameModeAreas) {
		if (gma.id == id) {
			if (gma.data && gma.dataUpdated) {
				Memory::Memcpy(gma.addr, gma.data, gma.size);
				gma.dataUpdated = 0;
				if (gmuinfo != NULL) {
					gmuinfo->length = sizeof(GameModeUpdateInfo);
					gmuinfo->updated = 1;
					gmuinfo->timeStamp = std::max(gma.updateTimestamp, CoreTiming::GetGlobalTimeUsScaled() - defaultLastRecvDelta);
				}
			}
			else {
				if (gmuinfo != NULL) {
					gmuinfo->updated = 0;
				}
			}
			break;
		}
	}

	hleEatMicro(100);
	return hleLogDebug(Log::sceNet, 0);
}

static int sceNetAdhocGameModeDeleteReplica(int id) {
	WARN_LOG(Log::sceNet, "UNTESTED sceNetAdhocGameModeDeleteReplica(%i) at %08x", id, currentMIPS->pc);
	auto it = std::find_if(replicaGameModeAreas.begin(), replicaGameModeAreas.end(),
		[id](GameModeArea const& e) {
			return e.id == id;
		});

	if (it == replicaGameModeAreas.end())
		return hleLogError(Log::sceNet, SCE_NET_ADHOC_ERROR_NOT_CREATED, "not created");

	if (it->data) {
		free(it->data);
		it->data = nullptr;
	}
	//sceNetAdhocPdpDelete(it->socket, 0);
	gameModePeerPorts.erase(it->mac);
	replicaGameModeAreas.erase(it);

	if (replicaGameModeAreas.size() <= 0 && isZeroMAC(&masterGameModeArea.mac)) {
		//sceNetAdhocPdpDelete(gameModeSocket, 0);
		//gameModeSocket = (int)INVALID_SOCKET;
	}

	return hleLogDebug(Log::sceNet, 0);
}

int sceNetAdhocGetSocketAlert(int id, u32 flagPtr) {
	WARN_LOG_REPORT_ONCE(sceNetAdhocGetSocketAlert, Log::sceNet, "UNTESTED sceNetAdhocGetSocketAlert(%i, %08x) at %08x", id, flagPtr, currentMIPS->pc);
	if (!Memory::IsValidAddress(flagPtr))
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_ARG, "invalid arg");

	if (id < 1 || id > MAX_SOCKET || adhocSockets[id - 1] == NULL)
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOC_ERROR_INVALID_SOCKET_ID, "invalid socket id");

	s32_le flg = adhocSockets[id - 1]->flags;
	Memory::WriteOrException_U32(flg, flagPtr);

	return hleLogDebug(Log::sceNet, 0, "flags = %08x", flg);
}

void __NetTriggerCallbacks()
{
	std::lock_guard<std::recursive_mutex> adhocGuard(adhocEvtMtx);
	hleSkipDeadbeef();
	int delayus = adhocDefaultDelay;

	auto params = adhocctlEvents.begin();
	if (params != adhocctlEvents.end())
	{
		int newState = adhocctlState;
		u32 flags = params->first;
		u32 error = params->second;
		u32_le args[3] = { 0, 0, 0 };
		args[0] = flags;
		args[1] = error;
		u64 now = (u64)(time_now_d() * 1000000.0);

		// FIXME: When Joining a group, Do we need to wait for group creator's peer data before triggering the callback to make sure the game not to thinks we're the group creator?
		if ((flags != ADHOCCTL_EVENT_CONNECT && flags != ADHOCCTL_EVENT_GAME) || adhocConnectionType != ADHOC_JOIN || getActivePeerCount() > 0 || static_cast<s64>(now - adhocctlStartTime) > adhocDefaultTimeout)
		{
			// Since 0 is a valid index to types_ we use -1 to detects if it was loaded from an old save state
			if (actionAfterAdhocMipsCall < 0) {
				actionAfterAdhocMipsCall = __KernelRegisterActionType(AfterAdhocMipsCall::Create);
			}

			delayus = adhocEventPollDelay; // May need to add an extra delay if a certain I/O Timing method causing disconnection issue
			switch (flags) {
			case ADHOCCTL_EVENT_CONNECT:
				newState = ADHOCCTL_STATE_CONNECTED;
				if (adhocConnectionType == ADHOC_CREATE)
					delayus = adhocEventDelay; // May affects Dissidia 012 and GTA VCS
				else if (adhocConnectionType == ADHOC_CONNECT)
					delayus = adhocEventDelay / 2;
				break;
			case ADHOCCTL_EVENT_SCAN: // notified only when scan completed?
				newState = ADHOCCTL_STATE_DISCONNECTED;
				//delayus = adhocEventDelay / 2;
				break;
			case ADHOCCTL_EVENT_DISCONNECT:
				newState = ADHOCCTL_STATE_DISCONNECTED;
				delayus = adhocDefaultDelay; // Tekken 5 expects AdhocctlDisconnect to be done within ~17ms (a frame?)
				break;
			case ADHOCCTL_EVENT_GAME:
			{
				newState = ADHOCCTL_STATE_GAMEMODE;
				delayus = adhocEventDelay;
				// TODO: Use blocking PTP connection to sync the timing just like official prx did (which is done before notifying user-defined Adhocctl Handlers)
				// Workaround: Extra delay to prevent Joining player to progress faster than the Creator on Pocket Pool, but unbalanced delays could cause an issue on Shaun White Snowboarding :(
				if (adhocConnectionType == ADHOC_JOIN)
					delayus += adhocExtraDelay * 3;
				// Shows player list
				INFO_LOG(Log::sceNet, "GameMode - All players have joined:");
				int i = 0;
				for (auto& mac : gameModeMacs) {
					INFO_LOG(Log::sceNet, "GameMode macAddress#%d=%s", i++, mac2str(&mac).c_str());
					if (i >= ADHOCCTL_GAMEMODE_MAX_MEMBERS)
						break;
				}
			}
			break;
			case ADHOCCTL_EVENT_DISCOVER:
				newState = ADHOCCTL_STATE_DISCOVER;
				break;
			case ADHOCCTL_EVENT_WOL_INTERRUPT:
				newState = ADHOCCTL_STATE_WOL;
				break;
			case ADHOCCTL_EVENT_ERROR:
				delayus = adhocDefaultDelay * 3;
				break;
			}

			for (std::map<int, AdhocctlHandler>::iterator it = adhocctlHandlers.begin(); it != adhocctlHandlers.end(); ++it) {
				DEBUG_LOG(Log::sceNet, "AdhocctlCallback: [ID=%i][EVENT=%i][Error=%08x]", it->first, flags, error);
				args[2] = it->second.argument;
				AfterAdhocMipsCall* after = (AfterAdhocMipsCall*)__KernelCreateAction(actionAfterAdhocMipsCall);
				after->SetData(it->first, flags, args[2]);
				hleEnqueueCall(it->second.entryPoint, 3, args, after);
			}
			adhocctlEvents.pop_front();
			// Since we don't have beforeAction, simulate it using ScheduleEvent
			ScheduleAdhocctlState(flags, newState, delayus, "adhocctl callback state");
			hleNoLogVoid();
			return;
		}
	}

	// Must be delayed long enough whenever there is a pending callback. Should it be 100-500ms for Adhocctl Events? or Not Less than the delays on sceNetAdhocctl HLE?
	hleCall(ThreadManForUser, int, sceKernelDelayThread, adhocDefaultDelay);
	hleNoLogVoid();
}

const HLEFunction sceNetAdhoc[] = {
	{0XE1D621D7, &WrapU_V<sceNetAdhocInit>,                            "sceNetAdhocInit",                        'x', ""         },
	{0XA62C6F57, &WrapI_V<sceNetAdhocTerm>,                            "sceNetAdhocTerm",                        'i', ""         },
	{0X0AD043ED, &WrapI_C<sceNetAdhocctlConnect>,                      "sceNetAdhocctlConnect",                  'i', "s"        },
	{0X6F92741B, &WrapI_CIIU<sceNetAdhocPdpCreate>,                    "sceNetAdhocPdpCreate",                   'i', "siix"     },
	{0XABED3790, &WrapI_ICUVIII<sceNetAdhocPdpSend>,                   "sceNetAdhocPdpSend",                     'i', "isxpiii"  },
	{0XDFE53E03, &WrapI_IVVVVUI<sceNetAdhocPdpRecv>,                   "sceNetAdhocPdpRecv",                     'i', "ippppxi"  },
	{0X7F27BB5E, &WrapI_II<sceNetAdhocPdpDelete>,                      "sceNetAdhocPdpDelete",                   'i', "ii"       },
	{0XC7C1FC57, &WrapI_UU<sceNetAdhocGetPdpStat>,                     "sceNetAdhocGetPdpStat",                  'i', "xx"       },
	{0X157E6225, &WrapI_II<sceNetAdhocPtpClose>,                       "sceNetAdhocPtpClose",                    'i', "ii"       },
	{0X4DA4C788, &WrapI_IUUII<sceNetAdhocPtpSend>,                     "sceNetAdhocPtpSend",                     'i', "ixxii"    },
	{0X877F6D66, &WrapI_CICIIIII<sceNetAdhocPtpOpen>,                  "sceNetAdhocPtpOpen",                     'i', "sisiiiii" },
	{0X8BEA2B3E, &WrapI_IUUII<sceNetAdhocPtpRecv>,                     "sceNetAdhocPtpRecv",                     'i', "ixxii"    },
	{0X9DF81198, &WrapI_IUUII<sceNetAdhocPtpAccept>,                   "sceNetAdhocPtpAccept",                   'i', "ixxii"    },
	{0XE08BDAC1, &WrapI_CIIIIII<sceNetAdhocPtpListen>,                 "sceNetAdhocPtpListen",                   'i', "siiiiii"  },
	{0XFC6FC07B, &WrapI_III<sceNetAdhocPtpConnect>,                    "sceNetAdhocPtpConnect",                  'i', "iii"      },
	{0X9AC2EEAC, &WrapI_III<sceNetAdhocPtpFlush>,                      "sceNetAdhocPtpFlush",                    'i', "iii"      },
	{0XB9685118, &WrapI_UU<sceNetAdhocGetPtpStat>,                     "sceNetAdhocGetPtpStat",                  'i', "xx"       },
	{0X3278AB0C, &WrapI_CUI<sceNetAdhocGameModeCreateReplica>,         "sceNetAdhocGameModeCreateReplica",       'i', "sxi"      },
	{0X98C204C8, &WrapI_V<sceNetAdhocGameModeUpdateMaster>,            "sceNetAdhocGameModeUpdateMaster",        'i', ""         },
	{0XFA324B4E, &WrapI_IU<sceNetAdhocGameModeUpdateReplica>,          "sceNetAdhocGameModeUpdateReplica",       'i', "ix"       },
	{0XA0229362, &WrapI_V<sceNetAdhocGameModeDeleteMaster>,            "sceNetAdhocGameModeDeleteMaster",        'i', ""         },
	{0X0B2228E9, &WrapI_I<sceNetAdhocGameModeDeleteReplica>,           "sceNetAdhocGameModeDeleteReplica",       'i', "i"        },
	{0X7F75C338, &WrapI_UI<sceNetAdhocGameModeCreateMaster>,           "sceNetAdhocGameModeCreateMaster",        'i', "xi"       },
	{0X73BFD52D, &WrapI_II<sceNetAdhocSetSocketAlert>,                 "sceNetAdhocSetSocketAlert",              'i', "ii"       },
	{0X4D2CE199, &WrapI_IU<sceNetAdhocGetSocketAlert>,                 "sceNetAdhocGetSocketAlert",              'i', "ix"       },
	{0X7A662D6B, &WrapI_UIII<sceNetAdhocPollSocket>,                   "sceNetAdhocPollSocket",                  'i', "xiii"     },
	// Fake function for PPSSPP's use.
	{0X756E6E6F, &WrapV_V<__NetTriggerCallbacks>,                      "__NetTriggerCallbacks",                  'v', ""         },
};

int NetAdhocctl_ExitGameMode() {
	if (PdpEffectsBlockUnrecorded("Controller mutation during a PDP effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	if (gameModeSocket > 0) {
		NetAdhocPdp_Delete(gameModeSocket, 0);
		gameModeSocket = (int)INVALID_SOCKET;
	}

	deleteAllGMB();
	gameModePeerPorts.clear();

	adhocctlCurrentMode = ADHOCCTL_MODE_NONE;
	netAdhocGameModeEntered = false;
	return NetAdhocctl_Disconnect();
}

static int sceNetAdhocctlExitGameMode() {
	WARN_LOG(Log::sceNet, "UNTESTED sceNetAdhocctlExitGameMode() at %08x", currentMIPS->pc);

	return NetAdhocctl_ExitGameMode();
}

static int sceNetAdhocctlGetGameModeInfo(u32 infoAddr) {
	DEBUG_LOG(Log::sceNet, "sceNetAdhocctlGetGameModeInfo(%08x)", infoAddr);
	if (!netAdhocctlInited)
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");

	if (!Memory::IsValidAddress(infoAddr))
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG, "invalid arg");

	SceNetAdhocctlGameModeInfo* gmInfo = (SceNetAdhocctlGameModeInfo*)Memory::GetPointerOrException(infoAddr);
	// Writes number of participants and each participating MAC address into infoAddr/gmInfo
	gmInfo->num = static_cast<s32_le>(gameModeMacs.size());
	int i = 0;
	for (auto& mac : gameModeMacs) {
		VERBOSE_LOG(Log::sceNet, "GameMode macAddress#%d=%s", i, mac2str(&mac).c_str());
		gmInfo->members[i++] = mac;
		if (i >= ADHOCCTL_GAMEMODE_MAX_MEMBERS)
			break;
	}

	hleEatMicro(100);
	return 0;
}

static int NetAdhocctlGetPeerListFill(u32 sizeAddr, u32 bufAddr) {
	s32_le *buflen = NULL;
	if (Memory::IsValidAddress(sizeAddr)) {
		buflen = (s32_le *)Memory::GetPointerOrException(sizeAddr);
	}
	SceNetAdhocctlPeerInfoEmu *buf = NULL;
	if (Memory::IsValidAddress(bufAddr)) {
		buf = (SceNetAdhocctlPeerInfoEmu *)Memory::GetPointerOrException(bufAddr);
	}

	DEBUG_LOG(Log::sceNet, "sceNetAdhocctlGetPeerList([%08x]=%i, %08x) at %08x", sizeAddr, /*buflen ? *buflen : -1*/Memory::ReadUnchecked_U32(sizeAddr), bufAddr, currentMIPS->pc);
	if (!g_Config.bEnableWlan) {
		return hleLogError(Log::sceNet, -1, "WLAN off");
	}

	// Initialized Library
	if (netAdhocctlInited) {
		// Minimum Arguments
		if (buflen != NULL) {
			// FIXME: Sometimes returing 0x80410682 when Adhocctl is still BUSY or before AdhocctlGetState became ADHOCCTL_STATE_CONNECTED or related to Auth/Library ?

			// Multithreading Lock
			peerlock.lock();

			bool excludeTimedout = true;
			// Length Calculation Mode
			if (buf == NULL) {
				int activePeers = getActivePeerCount(excludeTimedout);
				*buflen = activePeers * sizeof(SceNetAdhocctlPeerInfoEmu);
				DEBUG_LOG(Log::sceNet, "PeerList [Active: %i]", activePeers);
			}
			// Normal Mode
			else {
				// Discovery Counter
				int discovered = 0;

				// Calculate Request Count
				int requestcount = *buflen / sizeof(SceNetAdhocctlPeerInfoEmu);

				// FIXME: When bufAddr is not null but buffer size is smaller than activePeers * sizeof(SceNetAdhocctlPeerInfoEmu), simply return buffer size = 0 without filling the buffer?

				// Clear Memory
				memset(buf, 0, *buflen);

				// Minimum Arguments
				if (requestcount > 0) {
					// Peer Reference
					SceNetAdhocctlPeerInfo * peer = friends;

					// Iterate Peers
					for (; peer != NULL && discovered < requestcount; peer = peer->next) {
						// Exclude Soon to be timedout peers?
						if (!excludeTimedout || peer->last_recv != 0) {
							// Faking Last Receive Time
							if (peer->last_recv != 0)
								peer->last_recv = std::max(peer->last_recv, CoreTiming::GetGlobalTimeUsScaled() - defaultLastRecvDelta);

							// Copy Peer Info
							buf[discovered].nickname = peer->nickname;
							buf[discovered].mac_addr = peer->mac_addr;
							buf[discovered].flags = 0x0400;
							buf[discovered].last_recv = peer->last_recv;
							discovered++;

							u32_le ipaddr = peer->ip_addr;
							DEBUG_LOG(Log::sceNet, "Peer [%s][%s][%s][%llu]", mac2str(&peer->mac_addr).c_str(), ip2str(*(in_addr*)&ipaddr).c_str(), (const char*)&peer->nickname.data, peer->last_recv);
						}
					}

					// Link List
					for (int i = 0; i < discovered - 1; i++) {
						// Link Network
						buf[i].next = bufAddr+(sizeof(SceNetAdhocctlPeerInfoEmu)*i) + sizeof(SceNetAdhocctlPeerInfoEmu);
					}
					// Fix Last Element
					if (discovered > 0) buf[discovered - 1].next = 0;
				}

				// Fix Size
				*buflen = discovered * sizeof(SceNetAdhocctlPeerInfoEmu);
				DEBUG_LOG(Log::sceNet, "PeerList [Requested: %i][Discovered: %i]", requestcount, discovered);
			}

			// Multithreading Unlock
			peerlock.unlock();

			// Return Success
			return 0;  // The public wrapper applies the existing HLE delay after filling outputs.
		}

		// Invalid Arguments
		return hleLogDebug(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG, "invalid arg");
	}

	// Uninitialized Library
	return hleLogDebug(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED, "not initialized");
}

static int sceNetAdhocctlGetPeerList(u32 sizeAddr, u32 bufAddr) {
	if (!pdpEffects) {
		const int result = NetAdhocctlGetPeerListFill(sizeAddr, bufAddr);
		if (result == 0) return hleDelayResult(0, "delay 100 ~ 1000us", 100);
		return result;
	}
	auto &window = *pdpEffects;
	if ((window.phase != AdhocPdpEffectWindow::Phase::Recording && window.phase != AdhocPdpEffectWindow::Phase::Replaying) ||
		window.baseline->epoch != pdpCheckpointEpoch.load() || !netAdhocctlInited || !g_Config.bEnableWlan || !currentMIPS ||
		!Memory::IsValidRange(sizeAddr, 4)) {
		PdpEffectsFailure("Peer-list replay requires a mapped query on the retained controller");
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}
	const s32 capacity = bufAddr ? (s32)Memory::ReadUnchecked_U32(sizeAddr) : 0;
	if (capacity < 0 || (bufAddr && ((u32)capacity > PDP_PEER_LIST_BYTES || !Memory::IsValidRange(bufAddr, capacity)))) {
		PdpEffectsFailure("Peer-list output exceeds the retained query bound");
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}
	PdpEffectRequest input;
	input.peerList = true;
	input.queryThread = __KernelGetCurThread();
	input.queryPC = currentMIPS->pc;
	input.queryCaller = currentMIPS->r[MIPS_REG_RA];
	input.queryClockHz = CoreTiming::GetClockFrequencyHz();
	input.destination = bufAddr;
	input.memory.length = sizeAddr;
	input.memory.bufferBytes = capacity;
	input.ticks = CoreTiming::GetTicks(currentMIPS);
	const auto *recorded = window.journal.NextReplayRequest();
	if (recorded && input.ticks != recorded->ticks && input == *recorded) {
		WARN_LOG(Log::sceNet, "PDP peer-list replay execution drift: ticks=%llu/%llu thread=%08x pc=%08x",
			(unsigned long long)input.ticks, (unsigned long long)recorded->ticks, input.queryThread, input.queryPC);
	}
	PdpEffectResult output;
	const auto status = window.journal.Call(input, &output, [&]() noexcept {
		PdpEffectResult live;
		live.value = NetAdhocctlGetPeerListFill(sizeAddr, bufAddr);
		live.length = Memory::ReadUnchecked_U32(sizeAddr);
		if (live.value == 0 && bufAddr && !live.peerListPayload.Capture(Memory::GetPointerUnchecked(bufAddr), capacity)) {
			live.immediate = false;
		}
		return live;
	});
	if (window.baseline->epoch != pdpCheckpointEpoch.load() || !output.immediate || output.value != 0 ||
		(status != AdhocPdpEffectWindow::Journal::Status::Live && status != AdhocPdpEffectWindow::Journal::Status::Replayed)) {
		PdpEffectsQueryMismatch(window, input, status, output.value);
		PdpEffectsFailure("Peer-list query diverged from its recorded effect stream");
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}
	if (status == AdhocPdpEffectWindow::Journal::Status::Replayed) {
		if (bufAddr && capacity)
			Memory::MemcpyUnchecked(bufAddr, output.peerListPayload.data(), capacity);
		Memory::WriteUnchecked_U32(output.length, sizeAddr);
	}
	// Preserve the ordinary scheduling behavior on both recording and replay.
	// Only the host-dependent query output is journaled, not its HLE epilogue.
	return hleDelayResult(0, "delay 100 ~ 1000us", 100);
}

static int sceNetAdhocctlGetAddrByName(const char *nickName, u32 sizeAddr, u32 bufAddr) {
	if (PdpEffectsBlockUnrecorded("Peer-name query during a retained effect window")) return SCE_NET_ADHOCCTL_ERROR_BUSY;
	s32_le *buflen = NULL; //int32_t
	if (Memory::IsValidAddress(sizeAddr)) buflen = (s32_le *)Memory::GetPointerOrException(sizeAddr);

	if (!nickName || !buflen) {
		return hleLogError(Log::sceNet, SCE_NET_ADHOCCTL_ERROR_INVALID_ARG);
	}

	char nckName[ADHOCCTL_NICKNAME_LEN];
	memcpy(nckName, nickName, ADHOCCTL_NICKNAME_LEN); // Copied to null-terminated var to prevent unexpected behaviour on Logs
	nckName[ADHOCCTL_NICKNAME_LEN - 1] = 0;

	WARN_LOG_REPORT_ONCE(sceNetAdhocctlGetAddrByName, Log::sceNet, "UNTESTED sceNetAdhocctlGetAddrByName(%s, [%08x]=%d/%zu, %08x) at %08x", nckName, sizeAddr, buflen ? *buflen : -1, sizeof(SceNetAdhocctlPeerInfoEmu), bufAddr, currentMIPS->pc);

	// Library initialized
	if (netAdhocctlInited)
	{
		{
			SceNetAdhocctlPeerInfoEmu *buf = NULL;
			if (Memory::IsValidAddress(bufAddr)) buf = (SceNetAdhocctlPeerInfoEmu *)Memory::GetPointerOrException(bufAddr);

			// Multithreading Lock
			peerlock.lock();

			// Length Calculation Mode
			if (buf == NULL) {
				int foundName = getNicknameCount(nickName);
				*buflen = foundName * sizeof(SceNetAdhocctlPeerInfoEmu);
				DEBUG_LOG(Log::sceNet, "PeerNameList [%s: %i]", nickName, foundName);
			}
			// Normal Information Mode
			else
			{
				// Clear Memory
				memset(buf, 0, *buflen);

				// Discovered Player Count
				int discovered = 0;

				// Calculate Requested Elements
				int requestcount = *buflen / sizeof(SceNetAdhocctlPeerInfoEmu);

				// Minimum Space available
				if (requestcount > 0)
				{
					// Local Nickname Matches
					if (strncmp((char *)&parameter.nickname.data, nickName, ADHOCCTL_NICKNAME_LEN) == 0)
					{
						// Get Local IP Address
						sockaddr_in addr;
						SceNetEtherAddr mac;

						getLocalIp(&addr);
						buf[discovered].nickname = parameter.nickname;
						buf[discovered].nickname.data[ADHOCCTL_NICKNAME_LEN - 1] = 0; // last char need to be null-terminated char
						getLocalMac(&mac);
						buf[discovered].mac_addr = mac;
						buf[discovered].flags = 0x0400;
						u64 lastrecv = std::max(0LL, static_cast<s64>(CoreTiming::GetGlobalTimeUsScaled() - defaultLastRecvDelta));
						buf[discovered++].last_recv = lastrecv;

						DEBUG_LOG(Log::sceNet, "Peer [%s][%s][%s][%llu]", mac2str(&mac).c_str(), ip2str(addr.sin_addr).c_str(), nickName, lastrecv);
					}

					// Peer Reference
					SceNetAdhocctlPeerInfo * peer = friends;

					// Iterate Peers
					for (; peer != NULL && discovered < requestcount; peer = peer->next)
					{
						// Match found
						if (peer->last_recv != 0 && strncmp((char *)&peer->nickname.data, nickName, ADHOCCTL_NICKNAME_LEN) == 0)
						{
							// Fake Receive Time
							peer->last_recv = std::max(peer->last_recv, CoreTiming::GetGlobalTimeUsScaled() - defaultLastRecvDelta);

							// Copy Peer Info
							buf[discovered].nickname = peer->nickname;
							buf[discovered].nickname.data[ADHOCCTL_NICKNAME_LEN - 1] = 0; // last char need to be null-terminated char
							buf[discovered].mac_addr = peer->mac_addr;
							buf[discovered].flags = 0x0400;
							buf[discovered++].last_recv = peer->last_recv;

							u32_le ipaddr = peer->ip_addr;
							DEBUG_LOG(Log::sceNet, "Peer [%s][%s][%s][%llu]", mac2str(&peer->mac_addr).c_str(), ip2str(*(in_addr*)&ipaddr).c_str(), (const char*)&peer->nickname.data, peer->last_recv);
						}
					}

					// Link List
					for (int i = 0; i < discovered - 1; i++)
					{
						// Link Network
						buf[i].next = bufAddr + (sizeof(SceNetAdhocctlPeerInfoEmu)*i) + sizeof(SceNetAdhocctlPeerInfoEmu);
					}

					// Fix Last Element
					if (discovered > 0) buf[discovered - 1].next = 0;
				}

				// Fix Buffer Size
				*buflen = discovered * sizeof(SceNetAdhocctlPeerInfoEmu);
				DEBUG_LOG(Log::sceNet, "PeerNameList [%s][Requested: %i][Discovered: %i]", nickName, requestcount, discovered);
			}

			// Multithreading Unlock
			peerlock.unlock();

			// Return Success
			return hleDelayResult(hleLogDebug(Log::sceNet, 0, "success"), "delay 100 ~ 1000us", 100); // FIXME: Might have similar delay with GetPeerList? need to know which games using this tho
		}

		// Invalid Arguments
		return SCE_NET_ADHOCCTL_ERROR_INVALID_ARG;
	}

	// Library uninitialized
	return SCE_NET_ADHOCCTL_ERROR_NOT_INITIALIZED;
}

const HLEFunction sceNetAdhocctl[] = {
	{0XE26F226E, &WrapI_IIU<sceNetAdhocctlInit>,                       "sceNetAdhocctlInit",                     'x', "iix"      },
	{0X9D689E13, &WrapI_V<sceNetAdhocctlTerm>,                         "sceNetAdhocctlTerm",                     'i', ""         },
	{0X20B317A0, &WrapU_UU<sceNetAdhocctlAddHandler>,                  "sceNetAdhocctlAddHandler",               'x', "xx"       },
	{0X6402490B, &WrapU_U<sceNetAdhocctlDelHandler>,                   "sceNetAdhocctlDelHandler",               'x', "x"        },
	{0X34401D65, &WrapI_V<sceNetAdhocctlDisconnect>,                   "sceNetAdhocctlDisconnect",               'x', ""         },
	{0X0AD043ED, &WrapI_C<sceNetAdhocctlConnect>,                      "sceNetAdhocctlConnect",                  'i', "s"        },
	{0X08FFF7A0, &WrapI_V<sceNetAdhocctlScan>,                         "sceNetAdhocctlScan",                     'i', ""         },
	{0X75ECD386, &WrapI_U<sceNetAdhocctlGetState>,                     "sceNetAdhocctlGetState",                 'i', "x"        },
	{0X8916C003, &WrapI_CU<sceNetAdhocctlGetNameByAddr>,               "sceNetAdhocctlGetNameByAddr",            'i', "sx"       },
	{0XDED9D28E, &WrapI_U<sceNetAdhocctlGetParameter>,                 "sceNetAdhocctlGetParameter",             'i', "x"        },
	{0X81AEE1BE, &WrapI_UU<sceNetAdhocctlGetScanInfo>,                 "sceNetAdhocctlGetScanInfo",              'i', "xx"       },
	{0X5E7F79C9, &WrapI_U<sceNetAdhocctlJoin>,                         "sceNetAdhocctlJoin",                     'i', "x"        },
	{0X8DB83FDC, &WrapI_CIU<sceNetAdhocctlGetPeerInfo>,                "sceNetAdhocctlGetPeerInfo",              'i', "six"      },
	{0XEC0635C1, &WrapI_C<sceNetAdhocctlCreate>,                       "sceNetAdhocctlCreate",                   'i', "s"        },
	{0XA5C055CE, &WrapI_CIIUII<sceNetAdhocctlCreateEnterGameMode>,     "sceNetAdhocctlCreateEnterGameMode",      'i', "siixii"   },
	{0X1FF89745, &WrapI_CCII<sceNetAdhocctlJoinEnterGameMode>,         "sceNetAdhocctlJoinEnterGameMode",        'i', "ssii"     },
	{0XCF8E084D, &WrapI_V<sceNetAdhocctlExitGameMode>,                 "sceNetAdhocctlExitGameMode",             'i', ""         },
	{0XE162CB14, &WrapI_UU<sceNetAdhocctlGetPeerList>,                 "sceNetAdhocctlGetPeerList",              'i', "xx"       },
	{0X362CBE8F, &WrapI_U<sceNetAdhocctlGetAdhocId>,                   "sceNetAdhocctlGetAdhocId",               'i', "x"        },
	{0X5A014CE0, &WrapI_U<sceNetAdhocctlGetGameModeInfo>,              "sceNetAdhocctlGetGameModeInfo",          'i', "x"        },
	{0X99560ABE, &WrapI_CUU<sceNetAdhocctlGetAddrByName>,              "sceNetAdhocctlGetAddrByName",            'i', "sxx"      },
	{0XB0B80E80, &WrapI_CIIIUUI<sceNetAdhocctlCreateEnterGameModeMin>, "sceNetAdhocctlCreateEnterGameModeMin",   'i', "siiixxi"  }, // ??
};

// Return value: 0/0x80410005/0x80411301/error returned from sceNetAdhocctl_lib_F8BABD85[/error returned from sceUtilityGetSystemParamInt?]
int sceNetAdhocDiscoverInitStart(u32 paramAddr) {
	WARN_LOG_REPORT_ONCE(sceNetAdhocDiscoverInitStart, Log::sceNet, "UNIMPL sceNetAdhocDiscoverInitStart(%08x) at %08x", paramAddr, currentMIPS->pc);
	// FIXME: Most AdhocDiscover syscalls will return 0x80410005 if (sceKernelCheckThreadStack_user() < 0x00000FE0), AdhocDiscover seems to be storing some data in the stack, while we use global variables for these
	if (sceKernelCheckThreadStack() < 0x00000FE0)
		return 0x80410005;
	// TODO: Allocate internal buffer/struct (on the stack?) to be returned on sceNetAdhocDiscoverUpdate (the struct may contains WLAN channel from sceUtilityGetSystemParamInt at offset 0xA0 ?), setup adhocctl state callback handler to detects state change (using sceNetAdhocctl_lib_F8BABD85(stateCallbackFunction=0x09F436F8, adhocctlStateCallbackArg=0x0) on JPCSP+prx)
	u32 bufSize = 256; // dummy size, not sure how large it supposed to be, may be at least 0x3c bytes like in param->unknown2 ?
	if (netAdhocDiscoverBufAddr == 0) {
		u32 addr = userMemory.Alloc(bufSize, true, "AdhocDiscover"); // The address returned on DiscoverUpdate seems to be much higher than the param address, closer to the internal stateCallbackFunction address
		if (!Memory::IsValidAddress(addr))
			return 0x80410005;
		netAdhocDiscoverBufAddr = addr;
		Memory::Memset(netAdhocDiscoverBufAddr, 0, bufSize);
	}
	// FIME: Not sure what is this address 0x000010B0 used for (current Step may be?), but return 0x80411301 if (*((int *) 0x000010B0) != 0)
	//if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) != 0) //if (*((int*)Memory::GetPointer(0x000010B0)) != 0)
	//	return 0x80411301; // Already Initialized/Started?
	// TODO: Need to findout whether using invalid params or param address will return an error code or not
	netAdhocDiscoverParam = (SceNetAdhocDiscoverParam*)Memory::GetPointerOrException(paramAddr);
	if (!netAdhocDiscoverParam)
		return hleLogError(Log::sceNet, -1, "invalid param?");
	// FIXME: paramAddr seems to be stored at 0x000010D8 without validating the value first
	//*((int*)Memory::GetPointer(0x000010D8)) = paramAddr;

	// Based on Legend Of The Dragon:
	// The 1st 24 x 32bit(addr) seems to be pointers to subroutine containings sceNetAdhocctlCreate/sceNetAdhocctlJoin/sceNetAdhocctlDisconnect/sceNetAdhocctlScan/sceNetRand/sceKernelGetSystemTimeWide/etc.
	// Offset 0x60: 10 00 06 06
	// Offset 0x70: FF FF FF FF (before Init) -> 00 00 00 00 (after Init) -> FF FF FF FF (after Term) // Seems to be value returned from sceNetAdhocctl_lib_F8BABD85, and the address (0x000010A0) seems to be the lowest one for storing data
	// Offset 0x80: 00 -> 0B/0C/0D/13 -> 00 // This seems to be (current step?) at address at 0x000010B0 (ie. *((int *) 0x000010B0) = 0x0000000B), something todo with param->unknown1(sleep mode?)
	// Offset 0x84: 00 -> 03 -> 03 // somekind of State? Something todo with param->unknown1(sleep mode?) along with data at 0x000010B0 (current step?)
	// Offset 0x98: 0000 -> 0000/0200 -> 0000 // This seems to be somekind of flags at 0x000010C8 (ie. *((int *) 0x000010C8) = (var4 | 0x00000080)), something todo with data at 0x000010B0 (current step?)
	// Offset 0xA0: WLAN channel from sceUtilityGetSystemParamInt (ie. sceUtilityGetSystemParamInt(0x00000002, 0x000010D0) on decompiled prx, but on JPCSP+prx Logs it's sceUtilityGetSystemParamInt(0x00000002, 0x09F43FD0))
	// Offset 0xA4: Seems to be at 0x000010D4 and related to RequestSuspend
	// Offset 0xA8: paramAddr // This seems to be a fixed address at 0x000010D8 (ie. *((int *) 0x000010D8) = paramAddr)
	// The rest are zeroed
	Memory::WriteUnchecked_U32(0x06060010, netAdhocDiscoverBufAddr + 0x60);
	Memory::WriteUnchecked_U32(0xffffffff, netAdhocDiscoverBufAddr + 0x70);
	if (netAdhocDiscoverParam->unknown1 == 0) {
		Memory::WriteUnchecked_U32(0x0B, netAdhocDiscoverBufAddr + 0x80);
		Memory::WriteUnchecked_U32(0x03, netAdhocDiscoverBufAddr + 0x84);
	}
	else if (netAdhocDiscoverParam->unknown1 == 1) {
		Memory::WriteUnchecked_U32(0x0F, netAdhocDiscoverBufAddr + 0x80);
		Memory::WriteUnchecked_U32(0x04, netAdhocDiscoverBufAddr + 0x84);
	}
	Memory::WriteUnchecked_U32(0, netAdhocDiscoverBufAddr + 0x98);
	Memory::WriteUnchecked_U32(g_Config.iWlanAdhocChannel, netAdhocDiscoverBufAddr + 0xA0);
	Memory::WriteUnchecked_U32(0, netAdhocDiscoverBufAddr + 0xA4);
	Memory::WriteUnchecked_U32(paramAddr, netAdhocDiscoverBufAddr + 0xA8);

	char grpName[ADHOCCTL_GROUPNAME_LEN + 1] = { 0 };
	memcpy(grpName, netAdhocDiscoverParam->groupName, ADHOCCTL_GROUPNAME_LEN); // For logging purpose, must not be truncated
	DEBUG_LOG(Log::sceNet, "sceNetAdhocDiscoverInitStart - Param.Unknown1 : %08x", netAdhocDiscoverParam->unknown1);
	DEBUG_LOG(Log::sceNet, "sceNetAdhocDiscoverInitStart - Param.GroupName: [%s]", grpName);
	DEBUG_LOG(Log::sceNet, "sceNetAdhocDiscoverInitStart - Param.Unknown2 : %08x", netAdhocDiscoverParam->unknown2);
	DEBUG_LOG(Log::sceNet, "sceNetAdhocDiscoverInitStart - Param.Result   : %08x", netAdhocDiscoverParam->result);

	// TODO: Check whether we're already in the correct group and change the status and result accordingly
	netAdhocDiscoverIsStopping = false;
	netAdhocDiscoverStatus = NET_ADHOC_DISCOVER_STATUS_IN_PROGRESS;
	netAdhocDiscoverParam->result = NET_ADHOC_DISCOVER_RESULT_NO_PEER_FOUND;
	netAdhocDiscoverStartTime = CoreTiming::GetGlobalTimeUsScaled();
	return hleLogInfo(Log::sceNet, 0);
}

// Note1: When canceling the progress, Legend Of The Dragon will use DiscoverStop -> AdhocctlDisconnect -> DiscoverTerm (when status changed to 2)
// Note2: When result = NO_PEER_FOUND or PEER_FOUND the progress can no longer be canceled on Legend Of The Dragon
int sceNetAdhocDiscoverStop() {
	WARN_LOG(Log::sceNet, "UNIMPL sceNetAdhocDiscoverStop()");
	if (sceKernelCheckThreadStack() < 0x00000FF0)
		return 0x80410005;

	if (Memory::IsValid4AlignedRange(netAdhocDiscoverBufAddr, 256)) {
		if (Memory::ReadUnchecked_U32(netAdhocDiscoverBufAddr + 0x80) > 0 && (Memory::ReadUnchecked_U32(netAdhocDiscoverBufAddr + 0x80) ^ 0x13) > 0) {
			Memory::WriteUnchecked_U32(Memory::ReadUnchecked_U32(netAdhocDiscoverBufAddr + 0x98) | 0x20, netAdhocDiscoverBufAddr + 0x98);
			Memory::WriteUnchecked_U32(0, netAdhocDiscoverBufAddr + 0xA4);
		}
	}
	// FIXME: Doesn't seems to be immediately changed the status, may be waiting until Disconnected from Adhocctl before changing the status to Completed?
	netAdhocDiscoverIsStopping = true;
	//netAdhocDiscoverStatus = NET_ADHOC_DISCOVER_STATUS_COMPLETED;
	//if (netAdhocDiscoverParam) netAdhocDiscoverParam->result = NET_ADHOC_DISCOVER_RESULT_CANCELED;
	return 0;
}

int sceNetAdhocDiscoverTerm() {
	WARN_LOG(Log::sceNet, "UNIMPL sceNetAdhocDiscoverTerm() at %08x", currentMIPS->pc);
	
	// if (sceKernelCheckThreadStack() < 0x00000FF0)
	// 	return 0x80410005;
	// 
	// if (!(Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) > 0 && (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) ^ 0x13) > 0))
	// 	return 0x80411301; // Not Initialized/Started yet?
	
	// TODO: Use sceNetAdhocctl_lib_1C679240 to remove adhocctl state callback handler setup in sceNetAdhocDiscoverInitStart
	// if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x70) >= 0) {
	// 	LinkDiscoverSkip(Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x70)); //sceNetAdhocctl_lib_1C679240
	// 	Memory::WriteOrException_U32(0xffffffff, netAdhocDiscoverBufAddr + 0x70);
	// }
	// Memory::WriteOrException_U32(0, netAdhocDiscoverBufAddr + 0x80);
	// Memory::WriteOrException_U32(0, netAdhocDiscoverBufAddr + 0xA8);

	netAdhocDiscoverStatus = NET_ADHOC_DISCOVER_STATUS_NONE;
	//if (netAdhocDiscoverParam) netAdhocDiscoverParam->result = NET_ADHOC_DISCOVER_RESULT_NO_PEER_FOUND; // Test: Using result = NET_ADHOC_DISCOVER_RESULT_NO_PEER_FOUND will trigger Legend Of The Dragon to call sceNetAdhocctlGetPeerList after DiscoverTerm
	if (Memory::IsValidAddress(netAdhocDiscoverBufAddr)) {
		userMemory.Free(netAdhocDiscoverBufAddr);
		netAdhocDiscoverBufAddr = 0;
	}
	netAdhocDiscoverIsStopping = false;
	return 0;
}

int sceNetAdhocDiscoverGetStatus() {
	DEBUG_LOG(Log::sceNet, "UNIMPL sceNetAdhocDiscoverGetStatus() at %08x", currentMIPS->pc);
	if (sceKernelCheckThreadStack() < 0x00000FF0)
		return 0x80410005;
	// if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) <= 0)
	// 	return 0;
	// if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) <= 0x13)
	// 	return 1;
	// if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) == 0x13)
	// 	return 2;
	return hleLogDebug(Log::sceNet, netAdhocDiscoverStatus); // Returning 2 will trigger Legend Of The Dragon to call sceNetAdhocctlGetPeerList (only happened if it was the first sceNetAdhocDiscoverGetStatus after sceNetAdhocDiscoverInitStart)
}

int sceNetAdhocDiscoverRequestSuspend()
{
	ERROR_LOG_REPORT_ONCE(sceNetAdhocDiscoverRequestSuspend, Log::sceNet, "UNIMPL sceNetAdhocDiscoverRequestSuspend() at %08x", currentMIPS->pc);
	// FIXME: Not sure what is this syscall used for, may be related to Sleep Mode and can be triggered by using Power/Hold Switch? (based on what's written on Dissidia 012)
	if (sceKernelCheckThreadStack() < 0x00000FF0)
		return 0x80410005;
	// if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0xA4) == 0)
	// 	return 0x80411303; // Already Suspended?
	// if (Memory::ReadOrException_U32(netAdhocDiscoverBufAddr + 0x80) != 0)
	// 	return 0x80411303; // Already Suspended?
	// int ret = sceNetAdhocctl_lib_1572422C();
	// if (ret >= 0)
	// 	Memory::WriteOrException_U32(0, netAdhocDiscoverBufAddr + 0xA4);
	// return ret;
	// Since we don't know what this supposed to do, and we currently don't have a working AdhocDiscover yet, may be we should cancel the progress for now?
	netAdhocDiscoverIsStopping = true;
	return hleLogError(Log::sceNet, 0);
}

int sceNetAdhocDiscoverUpdate() {
	DEBUG_LOG(Log::sceNet, "UNIMPL sceNetAdhocDiscoverUpdate() at %08x", currentMIPS->pc);
	if (sceKernelCheckThreadStack() < 0x00000FF0)
		return 0x80410005;

	// TODO: Use switch case for each Step
	if (netAdhocDiscoverStatus == NET_ADHOC_DISCOVER_STATUS_IN_PROGRESS) {
		//u64 now = CoreTiming::GetGlobalTimeUsScaled();
		if (netAdhocDiscoverIsStopping /*|| now >= netAdhocDiscoverStartTime + DISCOVER_DURATION_US*/) {
			// Fake a successful completion after some time (or when detecting another player in the same Group?)
			netAdhocDiscoverStatus = NET_ADHOC_DISCOVER_STATUS_COMPLETED;
			if (netAdhocDiscoverParam)
				netAdhocDiscoverParam->result = NET_ADHOC_DISCOVER_RESULT_CANCELED; // netAdhocDiscoverIsStopping ? NET_ADHOC_DISCOVER_RESULT_CANCELED : NET_ADHOC_DISCOVER_RESULT_PEER_FOUND;
		}
	}
	return hleDelayResult(hleLogDebug(Log::sceNet, 0/*netAdhocDiscoverBufAddr*/), "adhoc discover update", 300); // FIXME: Based on JPCSP+prx, it seems to be returning a pointer to the internal buffer/struct (only when status = 1 ?), But when i stepped the code it returns 0 (might be a bug on JPCSP LLE Logging?)
}

const HLEFunction sceNetAdhocDiscover[] = {
	{0X941B3877, &WrapI_U<sceNetAdhocDiscoverInitStart>,               "sceNetAdhocDiscoverInitStart",           'i', "x"        },
	{0X52DE1B97, &WrapI_V<sceNetAdhocDiscoverUpdate>,                  "sceNetAdhocDiscoverUpdate",              'i', ""         },
	{0X944DDBC6, &WrapI_V<sceNetAdhocDiscoverGetStatus>,               "sceNetAdhocDiscoverGetStatus",           'i', ""         },
	{0XA2246614, &WrapI_V<sceNetAdhocDiscoverTerm>,                    "sceNetAdhocDiscoverTerm",                'i', ""         },
	{0XF7D13214, &WrapI_V<sceNetAdhocDiscoverStop>,                    "sceNetAdhocDiscoverStop",                'i', ""         },
	{0XA423A21B, &WrapI_V<sceNetAdhocDiscoverRequestSuspend>,          "sceNetAdhocDiscoverRequestSuspend",      'i', ""         },
};

void Register_sceNetAdhoc() {
	RegisterHLEModule("sceNetAdhoc", ARRAY_SIZE(sceNetAdhoc), sceNetAdhoc);
}

void Register_sceNetAdhocDiscover() {
	RegisterHLEModule("sceNetAdhocDiscover", ARRAY_SIZE(sceNetAdhocDiscover), sceNetAdhocDiscover);
}

void Register_sceNetAdhocctl() {
	RegisterHLEModule("sceNetAdhocctl", ARRAY_SIZE(sceNetAdhocctl), sceNetAdhocctl);
}
