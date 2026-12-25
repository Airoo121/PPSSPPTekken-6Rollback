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

#pragma once

#include <array>
#include <deque>
#include <memory>
#include <string>
#include "Core/Tekken6RollbackInbox.h"
#include "Core/Tekken6Chat.h"
#include "Core/HLE/proAdhoc.h"

#ifdef _MSC_VER
#pragma pack(push,1)
#endif

typedef struct ProductStruct { // Similar to SceNetAdhocctlAdhocId ?
	s32_le unknown; // Unknown, set to 0 // Product Type ?
	char product[PRODUCT_CODE_LENGTH]; // Game ID (Example: ULUS10000)
} PACK ProductStruct;

#ifdef _MSC_VER
#pragma pack(pop)
#endif

struct AdhocctlRequest {
	u8 opcode;
	SceNetAdhocctlGroupName group;
};

struct AdhocSendTarget {
	u32 ip;
	u16 port; // original port
	u16 portOffset; // port offset specific for this target IP
	SceNetEtherAddr mac;
};

struct AdhocSendTargets {
	int length;
	std::deque<AdhocSendTarget> peers;
	bool isBroadcast;
};

struct AdhocSocketRequest {
	int type;
	int id; // PDP/PTP socket id
	void* buffer;
	s32_le* length;
	u32 timeout;
	u64 startTime;
	SceNetEtherAddr* remoteMAC;
	u16_le* remotePort;
};

enum AdhocSocketRequestType : int
{
	PTP_CONNECT = 0,
	PTP_ACCEPT = 1,
	PTP_SEND = 2,
	PTP_RECV = 3,
	PTP_FLUSH = 4,
	PDP_SEND = 5,
	PDP_RECV = 6,
	ADHOC_POLL_SOCKET = 7,
};

// In-process rollback metadata. Guest addresses replace borrowed host RAM pointers.
// No saved-state format or HLE syscall table uses these structures.
struct AdhocPdpRequestCheckpoint {
	int type = 0;
	int id = 0;
	u32 buffer = 0;
	u32 length = 0;
	u32 remoteMAC = 0;
	u32 remotePort = 0;
	u32 bufferBytes = 0;
	u32 timeout = 0;
	u64 elapsedUs = 0;
};

bool __NetAdhocFreezePdpRequest(const AdhocSocketRequest &request, u32 bufferBytes, u64 nowUs, AdhocPdpRequestCheckpoint *out, std::string *error);
bool __NetAdhocThawPdpRequest(const AdhocPdpRequestCheckpoint &state, u64 nowUs, AdhocSocketRequest *out, std::string *error);

// Host-only input copies. Begin on the CPU thread after identifying the opponent
// and game profile. Stop is thread-safe; Pop/Status validate the live generation.
uint64_t __NetAdhocStartTekkenInputInbox(std::string_view discID, int socket, const Tekken6Rollback::OnlineInbox::MAC &peer, u16 port, u8 tag,
	const Tekken6Rollback::OnlineInbox::PrivateSession &privateSession = {}, u32 matchEpoch = 0);
bool __NetAdhocStopTekkenInputInbox(uint64_t token);
// Match an ISO-unwrapped packet against the last successful native receive.
bool __NetAdhocResolveTekkenPrivateReceive(int socket, const Tekken6Rollback::OnlineInbox::MAC &peer, u16 port,
	const uint8_t *inner, size_t size, Tekken6Rollback::OnlineInbox::PrivateSession *session, u32 *matchEpoch);
// Owned round-handover experiment. Host wire scope survives guest rewind within
// a round and is invalidated when its transport generation changes.
bool __NetAdhocArmTekkenRoundWire(uint64_t token, const Tekken6Rollback::RoundInputDatagram::Session &session, u32 epoch);
bool __NetAdhocActivateTekkenRoundWire(uint64_t token);
std::array<u64, 4> __NetAdhocTekkenRoundWireStats();
// Host controls carried in the game relay session: sent, received, dropped (queue full), rejected (scope/peer).
std::array<u64, 5> __NetAdhocTekkenInbandControlStats();

// v0.8 Tekken 6 LOBBY room chat (see Core/Tekken6Chat.h).
struct TekkenLobbyChatStatus {
	Tekken6Chat::LobbyStatus status;
	bool relay = false;    // Room chat needs the relay server mode.
	bool adhoc = false;    // Tekken 6 has started Ad Hoc.
	bool canSend = false;
};
bool __NetAdhocTekkenRoomChatGame();
// Extra relay send delay the network test simulator adds right now (ms; 0 = off).
int __NetAdhocNetSimDelayMs();
// Sends from the rollback-owned socket to other lobby players (not the opponent).
u64 __NetAdhocOwnedSenderOtherPlayerSends();
TekkenLobbyChatStatus __NetAdhocTekkenLobbyStatus();
Tekken6Chat::SendResult __NetAdhocTekkenSendLobby(std::string_view text);
std::vector<ChatLogEntry> __NetAdhocTekkenLobbyLog();
int __NetAdhocTekkenLobbyChangeID();
int __NetAdhocTekkenLobbyIncoming();
// Server (GLOBAL) chat from the room opponent, mirrored into LOBBY when they can't use room chat.
void __NetAdhocTekkenServerChat(std::string_view name, std::string_view text);
// Relay session (postoffice handle) of the native socket that transmits to the
// bound opponent: the pinned owned sender, else the last witnessed sender.
void *__NetAdhocTekkenSenderRelaySession();
// Whether the relay session carrying this match's Tekken input runs over UDP
// (ENet). A session that fell back to TCP says false.
bool __NetAdhocTekkenRelayOverEnet();
// CPU-owner, host-only diagnostics. Counters cover the live round-wire receiver
// selected by selectedSocket and reset when a new wire epoch is armed. Receive
// entry records lastReceiveSocket even for another socket, to expose route drift.
// Status fields retain raw postoffice results; byte fields retain the last sample.
// No polling, clock reads, allocation, or guest-state changes occur in the snapshot.
struct TekkenRoundWireIngressDiagnostics {
	u32 liveEpoch = 0;
	int selectedSocket = 0, lastReceiveSocket = 0;
	int lastPeekStatus = 0, lastUnwrapStatus = 0, lastDiscardStatus = 0;
	// Last transport error: stage 1=peek, 2=discard, 3=unwrap.
	int lastErrorStage = 0, lastErrorStatus = 0;
	int lastBufferedBytes = 0, lastPeekBytes = 0, lastUnwrapBytes = 0, lastCapacity = 0;
	u64 statCalls = 0, statNonempty = 0, statHandleUnavailable = 0;
	u64 blockingRecvCalls = 0, nonblockingRecvCalls = 0, blockingRecvPolls = 0;
	u64 peekCalls = 0, peekDisabled = 0, peekWouldBlock = 0, peekErrors = 0;
	u64 peekHandleUnavailable = 0, peekAccepted = 0, peekWrongPeer = 0;
	u64 peekDecodeRejected = 0, peekRawRejected = 0, discardErrors = 0;
	u64 unwrapCalls = 0, unwrapDisabled = 0, unwrapWouldBlock = 0, unwrapErrors = 0;
	u64 unwrapHandleUnavailable = 0, unwrapWrongPeer = 0, unwrapDecodeRejected = 0;
	u64 unwrapRawRejected = 0, unwrapAccepted = 0;
	// Capacity rejection at native receive preflight or scoped payload copy.
	u64 oversized = 0;
};
TekkenRoundWireIngressDiagnostics __NetAdhocTekkenRoundWireIngressDiagnostics();
// CPU-owner, report-only snapshot. FIONREAD observes the host queue without
// consuming, draining, reconnecting, or changing the retained PDP stream.
std::vector<std::array<s64, 16>> __NetAdhocTekkenRelaySocketDiagnostics();
// First-stall evidence only. Reads TCP_INFO and the OS send queue without
// consuming packets, clearing SO_ERROR, changing flags, or reconnecting.
std::vector<std::array<s64, 16>> __NetAdhocTekkenRelayTCPDiagnostics();
// CPU-owner snapshot of bounded live PDP headers; replay calls never enter it.
Tekken6Rollback::NativeInputWireTrace __NetAdhocTekkenNativeWireTrace();
bool __NetAdhocTekkenControlScope(uint64_t token, Tekken6Rollback::OnlineInbox::PrivateSession *room, u32 *epoch);
bool __NetAdhocPopTekkenInput(uint64_t token, Tekken6Rollback::OnlineInbox::Packet *out);
bool __NetAdhocPopTekkenRollbackControl(uint64_t token, Tekken6Rollback::OnlineInbox::ControlPacket *out);
// While the game is held between two rounds: answer the opponent's waiting "ready for the
// next round" messages for it. answered counts the copies answered so far, oldest first.
void __NetAdhocAnswerTekkenRoundSync(uint64_t token, u32 *answered);
enum class TekkenRollbackControlSend { Sent, WouldBlock, Unavailable };
TekkenRollbackControlSend __NetAdhocSendTekkenRollbackControl(uint64_t token, const uint8_t *bytes, size_t size);
// Early inputs: match session only, and never held back by a lost packet on UDP.
TekkenRollbackControlSend __NetAdhocSendTekkenEarlyInputs(uint64_t token, const uint8_t *bytes, size_t size);
Tekken6Rollback::OnlineInbox::State __NetAdhocTekkenInputInboxStatus();
bool __NetAdhocTekkenInputFailure(uint64_t token, Tekken6Rollback::OnlineInbox::FailureSample *out);

class AdhocPdpCheckpoint;
using AdhocPdpCheckpointPtr = std::shared_ptr<const AdhocPdpCheckpoint>;
// CPU-thread only. Restores logical PDP state after the matching RAM/timing/kernel
// checkpoint, retaining live host sockets. Does not restore packets or authorize I/O.
bool __NetAdhocCapturePdpCheckpoint(AdhocPdpCheckpointPtr *out, std::string *error);
bool __NetAdhocRestorePdpCheckpoint(const AdhocPdpCheckpointPtr &state, std::string *error);
// Diagnostic reason must have static storage; it never controls admission.
void __NetAdhocInvalidatePdpCheckpoints(const char *reason = "unspecified");
// v1.0.5: does a lobby peer joining, changing or leaving touch the rollback
// route? True whenever no rollback route is bound (the old behavior). While one
// is bound: never for another player; for the opponent only when its endpoint
// (IP/port offset) really changed, or on a non-relay server.
bool __NetAdhocPeerChangeAffectsRollback(const SceNetEtherAddr *mac, bool endpointChanged = false);
// Lobby peer changes that left the rollback route alone (reported per round).
u64 __NetAdhocIgnoredOtherPeerChanges();
const char *__NetAdhocPdpInvalidationReason();
// Live (not replayed) Tekken input sends: how far into the emulated frame the
// game sent its input, in ms. Per round; reset at round start. Diagnosis only.
void __NetAdhocResetInputSendTiming();
void __NetAdhocInputSendTiming(u64 *count, double *avgMs, double *maxMs);
// Relay over UDP (ENet): asked for, sessions that used it, times it fell back to TCP.
void __NetAdhocRelayUdpStats(bool *requested, unsigned *sessions, unsigned *fallbacks);
// Starts ENet and its pump thread for the first holder (relay or lobby), stops them after the last.
bool __NetAdhocAcquireEnet();
void __NetAdhocReleaseEnet();
// Last retired native relay socket: guest ID, local port, guest PC, round-wire ID.
std::array<u32, 4> __NetAdhocPdpRetirementContext();
std::array<u64, 5> __NetAdhocOwnedRelaySenderStats();

// Restricted CPU-thread research window for pending PDP callbacks and mapped,
// nonblocking unicast PDP syscalls.
// Caller owns complete guest checkpoints. Failed replay requires process teardown;
// complete live-head recovery is not implemented by this component.
// No normal game/session starts this window; controller/matching must be inactive.
class AdhocPdpEffectWindow;
using AdhocPdpEffectWindowPtr = std::shared_ptr<AdhocPdpEffectWindow>;
bool __NetAdhocStartPdpEffects(AdhocPdpEffectWindowPtr *out, std::string *error);
bool __NetAdhocSealPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error);
bool __NetAdhocReplayPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error);
bool __NetAdhocFinishPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error);
bool __NetAdhocStopPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error);
// v1.0.6: close a PDP effect window whose replay cannot finish, keeping the
// current machine (the match is then ended, see __NetAdhocMuteRollbackPeer).
bool __NetAdhocAbandonPdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error);
// v1.0.6: end a rollback match without stopping emulation. Every PDP datagram
// to or from this opponent is dropped (sends report success), so both games
// see a normal disconnect. Cleared by nullptr, a PDP socket delete, a new
// rollback match or after MUTED_PEER_SECONDS.
void __NetAdhocMuteRollbackPeer(const uint8_t *mac);
bool __NetAdhocRollbackPeerMuted(const uint8_t *mac);
// active, dropped receives, dropped sends
std::array<uint64_t, 3> __NetAdhocMutedPeerStats();
bool __NetAdhocPdpEffectsFailed(const AdhocPdpEffectWindowPtr &window);
std::string __NetAdhocPdpEffectsFailureReason(const AdhocPdpEffectWindowPtr &window);
// CPU-owner diagnostics; invalid means the worker is currently busy.
struct AdhocControlCheckpointStatus {
	bool valid = false;
	bool initialized = false;
	bool worker = false;
	bool connected = false;
	bool matching = false;
	size_t pendingRequests = 0;
	size_t pendingEvents = 0;
	int mode = 0;
	int callbacks = 0;
	bool busy = false;
	bool needsLogin = false;
	bool serverConnected = false;
	bool controlSocketPresent = false;
	bool relay = false;
};
AdhocControlCheckpointStatus __NetAdhocControlCheckpointStatus();
// Individual save points in one rolling, stopped headless PDP experiment.
// These require the controller lease and preserve matching/transport restrictions.
class AdhocPdpEffectMark;
using AdhocPdpEffectMarkPtr = std::shared_ptr<const AdhocPdpEffectMark>;
bool __NetAdhocMarkPdpEffects(const AdhocPdpEffectWindowPtr &window, AdhocPdpEffectMarkPtr *out, std::string *error);
bool __NetAdhocPdpMarkPosition(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &mark, u64 *position);
// CPU-owner diagnostic cursor; zero when the window is not active.
u64 __NetAdhocPdpEffectPosition(const AdhocPdpEffectWindowPtr &window);
// Read-only preflight at an owned headless CPU cut with the controller lease.
// Both native PDP requests and orphaned guest NET waits must be absent.
bool __NetAdhocPdpRequestsQuiescent();
bool __NetAdhocRetirePdpEffects(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &oldest, std::string *error);
bool __NetAdhocBeginPdpRestoreAt(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &mark, std::string *error);
// Restart a fully consumed speculative replay without promoting it to the live head.
bool __NetAdhocBeginPdpReplayRestart(const AdhocPdpEffectWindowPtr &window, const AdhocPdpEffectMarkPtr &mark, std::string *error);
bool __NetAdhocResumePdpEffects(const AdhocPdpEffectWindowPtr &window, std::string *error);
// Separate headless policy for a verified logical input cut. All effects must be
// consumed and both heads free of network waits/requests. Allows at most 1 ms of
// execution-cost drift without changing the CPU clock or a pending wait's age.
bool __NetAdhocResumePdpEffectsAtQuiescentCut(const AdhocPdpEffectWindowPtr &window, std::string *error);
// Recovery authorizes only the sealed head, then closes the failed experiment.
bool __NetAdhocBeginPdpHeadRecovery(const AdhocPdpEffectWindowPtr &window, std::string *error);
bool __NetAdhocFinishPdpHeadRecovery(const AdhocPdpEffectWindowPtr &window, std::string *error);
// Preflight before any guest mutation, then authorize one full-machine read.
bool __NetAdhocBeginPdpRestore(const AdhocPdpEffectWindowPtr &window, std::string *error);
bool __NetAdhocFailPdpRestore(const AdhocPdpEffectWindowPtr &window, std::string *error);
int DoBlockingPdpRecv(AdhocSocketRequest &request, s64 &result);
int DoBlockingPdpSend(AdhocSocketRequest &request, s64 &result, AdhocSendTargets &targets);

// TODO: maybe move these to sceNetAdhocDiscover?
typedef struct SceNetAdhocDiscoverParam {
    u32_le unknown1; // SleepMode? (ie. 0 on on Legend Of The Dragon, 1 on Dissidia 012)
    char   groupName[ADHOCCTL_GROUPNAME_LEN];
    u32_le unknown2; // size of something? (ie. 0x3c on Legend Of The Dragon, 0x14 on Dissidia 012) // Note: the param size is 0x14 may be it can contains extra data too?
    u32_le result; // inited to 0?
} PACK SceNetAdhocDiscoverParam;

enum AdhocDiscoverStatus : int
{
	NET_ADHOC_DISCOVER_STATUS_NONE = 0,
	NET_ADHOC_DISCOVER_STATUS_IN_PROGRESS = 1,
	NET_ADHOC_DISCOVER_STATUS_COMPLETED = 2,
};

enum AdhocDiscoverResult : int
{
	NET_ADHOC_DISCOVER_RESULT_NO_PEER_FOUND = 0, // Initial value
	NET_ADHOC_DISCOVER_RESULT_CANCELED = 1, // CANCELED or STOPPED?
	NET_ADHOC_DISCOVER_RESULT_PEER_FOUND = 2,
	NET_ADHOC_DISCOVER_RESULT_ABORTED = 3, // Internal Error occured?
};

enum class AdhocDataMode {
	P2P = 0,
	AemuPostoffice,
};

struct AdhocServerListEntry {
	std::string name;
	std::string host;
	std::string web;
	std::string ip;  // could be used as a fallback if DNS resolution fails. Currently unused.
	std::string discord;
	std::string location;
	std::string description;
	std::string dataJsonUrl;
	std::string statusXmlUrl;
	std::string statusWebUrl;
	bool hidden = false;
	AdhocDataMode mode = AdhocDataMode::P2P;
};

enum class AdhocLoadListMode {
	CacheOnlySync,
	AllSourcesAsync,
};

void AdhocLoadServerList(AdhocLoadListMode loadMode);
std::vector<AdhocServerListEntry> AdhocGetServerList(AdhocLoadListMode loadMode);
bool AdhocGetServerByHost(std::string_view host, AdhocServerListEntry *dest);  // CacheOnlySync is enforced.

class PointerWrap;

void Register_sceNetAdhoc();
void Register_sceNetAdhocDiscover();

// TODO: expose it via "sceNetAdhocctl.h"
void Register_sceNetAdhocctl();


void __NetAdhocInit();
void __NetAdhocShutdown();
void __NetAdhocDoState(PointerWrap &p, const AdhocPdpEffectWindow *pdpWindow = nullptr);

// TODO: expose it via "sceNetAdhocctl.h"
void __UpdateAdhocctlHandlers(u32 flags, u32 error);

bool __NetAdhocConnected();

// TODO: expose these via "sceNetAdhocctl.h"
// Called from netdialog (and from sceNetApctl)
// NOTE: use hleCall for sceNet* ones!
int sceNetAdhocctlGetState(u32 ptrToStatus);
int sceNetAdhocctlCreate(const char * groupName);
int sceNetAdhocctlConnect(const char* groupName);
int sceNetAdhocctlJoin(u32 scanInfoAddr);
int sceNetAdhocctlScan();
int sceNetAdhocctlGetScanInfo(u32 sizeAddr, u32 bufAddr);
int sceNetAdhocctlDisconnect();
int sceNetAdhocctlInit(int stackSize, int prio, u32 productAddr);
int sceNetAdhocctlTerm();

int NetAdhocctl_Term();
int NetAdhocctl_GetState();
int NetAdhocctl_Create(const char* groupName);

int NetAdhoc_Term();

// May need to use these from sceNet.cpp
extern bool netAdhocInited; // TODO: keep here
extern bool netAdhocctlInited; // TODO: move to sceNetAdhocctl

extern bool netAdhocGameModeEntered;
extern s32 netAdhocDiscoverStatus; // TODO: maybe move to sceNetAdhocDiscover?

// Exposing those for the matching routines
// NOTE: use hleCall for sceNet* ones!
int sceNetAdhocPdpSend(int id, const char* mac, u32 port, void* data, int len, int timeout, int flag);
int sceNetAdhocPdpRecv(int id, void* addr, void* port, void* buf, void* dataLength, u32 timeout, int flag);
int sceNetAdhocPdpCreate(const char* mac, int port, int bufferSize, u32 flag);

int NetAdhoc_SetSocketAlert(int id, s32_le flag);
int NetAdhocPdp_Delete(int id, int unknown);
