// Copyright (c) 2026- PPSSPP Project. GPL-2.0-or-later.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Core/Tekken6RollbackInput.h"

// The GGPO Session adapter is transport-independent. The separate loopback
// research channel does host I/O; neither installs a live game hook or verifies
// that a game profile is safe to replay.
// All operations and callbacks belong to one simulation thread. The caller must
// authenticate/bind the remote session before passing any confirmed input here.
namespace GGPORollback {

using Record = std::array<uint8_t, 76>;
using Inputs = std::array<Record, 2>;

// Launch-only owned-pair control: fresh 32-hex-digit attempt ID, ':', file path.
bool ParseDelayControlOption(std::string_view value, std::array<uint8_t, 16> *session, std::string *path);

struct Config {
	std::string discID;
	uint32_t firstSequence = 0;
	int localSlot = 1;  // Native slot, 1 or 2.
	int predictionFrames = 6;  // 0 means confirmed input only; maximum 8.
	int localDelayFrames = 0;  // Fixed for the lifetime of this session, 0..12.
	int checkpointInterval = 1;  // Save every 1, 2 or 4 updates; input timing is unchanged.
	int checkpointCapacity = 10;  // Smaller rings must cover the full prediction window.
	bool demandCheckpoints = false;  // Save before prediction; fully confirmed updates need no root.
	bool pruneConfirmedReplayCheckpoints = false;  // Demand mode: omit replay roots covering only confirmed inputs.
	int replayCheckpointInterval = 0;  // Demand mode: replay root spacing (0 = checkpointInterval, else 2 or 4).
	// Last, so positional initializers keep their meaning. Records the local
	// producer runs ahead at the input cut (v1.0.7: 5). The caller adds the
	// newest record, S + lead - 1, at update S; GGPO delays it by
	// localDelayFrames - 1, so update S applies record S + lead - localDelayFrames.
	// 0 is the older mapping (record S, delayed localDelayFrames).
	int nativeSampleLead = 0;
};

// Host-only startup gate. The transport must authenticate messages to the
// bound opponent and compute both digests from verified data before use.
// Holding means the native simulation cannot pass firstSequence until startup
// completes or the caller safely cancels the attempt. One CPU-thread owner;
// this class does no I/O. Each attempt requires a fresh session identifier.
struct DelayStartPlan {
	std::array<uint8_t, 16> session{};
	uint32_t roundEpoch = 0;
	uint32_t firstSequence = 0;
	std::array<uint8_t, 32> profileDigest{};
	std::array<uint8_t, 32> checkpointDigest{};
	int delayFrames = 1;
	bool operator==(const DelayStartPlan &other) const;
};

// Experimental host-control message, never a native Tekken datagram. The
// caller must bind/authenticate its sender before passing it to the gate.
struct DelayReadyMessage {
	static constexpr size_t BYTES = 96;
	using Packet = std::array<uint8_t, BYTES>;
	DelayStartPlan plan;
	int slot = 0;
	bool Encode(Packet *out) const;
	static bool Decode(const uint8_t *bytes, size_t size, DelayReadyMessage *out);
};

// Owned bounded-window completion acknowledgement. This is separate from the
// startup packet so a peer cannot tear down its native inbox while the other
// peer is still draining the final delayed inputs.
// Repeated over the bound host control route while the native round is frozen.
// Carries an actual local input already consumed with the negotiated 1F delay.
struct RoundTailInputMessage {
	static constexpr size_t BYTES = 116;
	using Packet = std::array<uint8_t, BYTES>;
	std::array<uint8_t, 16> session{};
	uint32_t roundEpoch = 0, firstSequence = 0, endSequence = 0, sequence = 0;
	int slot = 0;
	Record input{};
	bool Encode(Packet *out) const;
	static bool Decode(const uint8_t *bytes, size_t size, RoundTailInputMessage *out);
};

// The newest local inputs, sent by the app in the frame that made them. Tekken 6
// sends its own input packet only every second frame, so half of all inputs left
// one frame late (2026-12-23: 40 of 84 captured waits held an unsent one). Same
// records and sequence numbers as the native packet, which still follows; the
// receiver keeps whichever arrives first. Builds without it ignore the size.
struct EarlyInputMessage {
	static constexpr size_t BYTES = 136;
	static constexpr size_t MAX_INPUTS = 4;  // A lost message is covered by the next ones.
	using Packet = std::array<uint8_t, BYTES>;
	std::array<uint8_t, 16> session{};
	uint32_t roundEpoch = 0, firstSequence = 0;  // This round's origin.
	int slot = 0;
	Tekken6Rollback::Batch batch;
	bool Encode(Packet *out) const;
	static bool Decode(const uint8_t *bytes, size_t size, EarlyInputMessage *out);
};

struct DelayCompletionMessage {
	static constexpr size_t BYTES = 40;
	using Packet = std::array<uint8_t, BYTES>;
	std::array<uint8_t, 16> session{};
	uint32_t roundEpoch = 0;
	uint32_t firstSequence = 0;
	uint32_t completedFrame = 0;
	int slot = 0;
	bool Encode(Packet *out) const;
	static bool Decode(const uint8_t *bytes, size_t size, DelayCompletionMessage *out);
};

// Experimental relay handshake. The room token is carried on the wire, so
// its HMAC is a consistency check, not authentication against an observer.
struct RelayHandshakeMessage {
	static constexpr size_t BYTES = 144;
	static constexpr uint8_t HELLO = 1;
	static constexpr uint8_t ACCEPT = 2;
	static constexpr uint8_t CANCEL = 3;
	using Packet = std::array<uint8_t, BYTES>;
	std::array<uint8_t, 16> roomToken{};
	std::array<uint8_t, 16> session{};
	uint32_t roundEpoch = 0;
	uint32_t firstSequence = 0;
	std::array<uint8_t, 32> profileDigest{};
	std::array<uint8_t, 32> checkpointDigest{};
	uint8_t kind = 0;
	uint8_t slot = 0;
	uint8_t delayFrames = 0;
	bool Encode(Packet *out) const;
	static bool Decode(const uint8_t *bytes, size_t size, RelayHandshakeMessage *out);
	static bool Verify(const uint8_t *bytes, size_t size, const std::array<uint8_t, 16> &expectedRoom,
		RelayHandshakeMessage *out);
};

// Derive a fresh input generation from an already agreed terminal checkpoint.
// Local UI poll cursors are deliberately absent; this does not authorize reset.
bool RelayNextRoundPlan(const RelayHandshakeMessage &terminal, uint32_t targetMode, RelayHandshakeMessage *out);

// Local acknowledgement tracking only; transport delivery and a common frame
// boundary must still be established before starting emulation.
class RelayHandshakeAgreement {
public:
	explicit RelayHandshakeAgreement(const RelayHandshakeMessage &plan) : plan_(plan) {}
	uint8_t NextKind() const { return peerSeen_ ? RelayHandshakeMessage::ACCEPT : RelayHandshakeMessage::HELLO; }
	void Sent(uint8_t kind, double now = 0.0) {
		if (peerSeen_ && kind == RelayHandshakeMessage::ACCEPT) {
			if (!sentAccept_ && peerAccepted_) completedBySend_ = true;
			if (!sentAccept_) acceptSentAt_ = now;
			sentAccept_ = true;
		}
	}
	bool Receive(const uint8_t *bytes, size_t size);
	bool Ready() const { return sentAccept_ && peerAccepted_; }
	bool CompletedBySend() const { return completedBySend_; }
	// When this side's first ACCEPT left (seconds, 0 = unknown). Both sides start
	// at max(own ACCEPT + one-way time, opponent's ACCEPT received): the same moment
	// for both, also when the two ACCEPTs crossed on the way (15 of 26 rounds on
	// 2026-12-21, where neither side used to align and rounds began ~1.4 frames apart).
	double AcceptSentAt() const { return acceptSentAt_; }
private:
	RelayHandshakeMessage plan_;
	bool peerSeen_ = false;
	bool peerAccepted_ = false;
	bool sentAccept_ = false;
	bool completedBySend_ = false;
	double acceptSentAt_ = 0.0;
};

// Offers are sent while native gameplay continues. Once both immutable offers
// are known, their sequence bases select one common future origin. Readiness
// messages may be published only after the caller holds that exact input cut.
// Relay sessions agree their input delay per round: each side proposes 1..4
// and both apply the larger. A side proposes 4 only to an opponent that
// announced 4F support (builds before v0.4 reject >3). LAN stays exactly 1.
constexpr int MAX_RELAY_DELAY_FRAMES = 12;  // Above 4F: Fluidity at very high ping, only if both sides announce it.
// Two phones both pay for every correction (Samsung ~33 ms, Vivo ~42 ms each at
// 1F, 2026-11-15), so when they press at the same time both dip below 60 fps.
// When both offers come from phones the round starts at this delay: one more
// frame of slack means fewer and shallower corrections. A PC on either side
// keeps the lowest delay.
constexpr int PHONE_PAIR_MIN_DELAY_FRAMES = 2;
struct RelayStartOffer {
	static constexpr size_t BYTES = 80;
	using Packet = std::array<uint8_t, BYTES>;
	std::array<uint8_t, 16> room{};
	std::array<uint8_t, 16> nonce{};
	std::array<uint8_t, 32> profile{};
	uint32_t epoch = 0, sequence = 0;
	uint8_t slot = 0;
	uint8_t startLeadFrames = 180;  // Explicitly matched before selecting an origin.
	uint8_t delayFrames = 1;  // Proposal, 1..MAX_RELAY_DELAY_FRAMES (byte 6; older builds always send 1).
	bool mobile = false;  // Sent from a phone (top bit of byte 6).
	bool Encode(Packet *out) const;
	static bool Decode(const uint8_t *bytes, size_t size, RelayStartOffer *out);
};
std::array<uint8_t, 32> NeutralDelayCheckpoint(uint32_t origin);
// Partial scene anchor, in canonical P1/P2 order: clocks then move counters.
// This detects startup drift; it is not a complete simulation-state checksum.
std::array<uint8_t, 32> RelaySceneCheckpoint(uint32_t origin, const std::array<uint32_t, 4> &scene);
// Includes real preceding/current wire samples; neutral 1F queue padding remains
// explicitly committed too. Held directions across a round need not be released.
std::array<uint8_t, 32> RelayInputSceneCheckpoint(uint32_t origin, const std::array<uint32_t, 4> &scene,
	const std::array<Inputs, 2> &samples);
// Routing scope for an unwrapped native match; this is not an authentication key.
std::array<uint8_t, 16> NativeRelayControlRoom(const std::array<uint8_t, 6> &local, const std::array<uint8_t, 6> &peer);
class RelayStartup {
public:
	enum class Cut { Native, Hold, Failed };
	RelayStartup(const RelayStartOffer &local, uint64_t nowMs, uint64_t timeoutMs = 30000);
	bool LocalOffer(RelayStartOffer::Packet *out) const;
	bool ReceiveOffer(const uint8_t *bytes, size_t size, uint64_t nowMs);
	// The measured checkpoint digest is empty until the local Hold.
	bool Plan(DelayStartPlan *out) const;
	Cut AtSequence(uint32_t sequence, uint64_t nowMs);
	bool Hold(uint32_t sequence, const std::array<uint8_t, 32> &checkpoint, uint64_t nowMs);
	bool LocalReady(RelayHandshakeMessage::Packet *out, uint64_t nowMs);
	bool ReadySent(const RelayHandshakeMessage::Packet &packet, uint64_t nowMs);
	bool ReceiveReady(const uint8_t *bytes, size_t size, uint64_t nowMs);
	bool ConfigAtHold(uint32_t sequence, uint64_t nowMs, Config *out);
	bool StartsFirst() const { return agreement_ && agreement_->Ready() && agreement_->CompletedBySend(); }
	// See RelayHandshakeAgreement::AcceptSentAt, in seconds of the nowMs clock.
	double AcceptSentAt() const { return agreement_ ? agreement_->AcceptSentAt() : 0.0; }
	bool PeerIsPC() const { return offersMatched_ && !peer_.mobile; }
	bool CancelPacket(RelayHandshakeMessage::Packet *out) const;
	bool Valid() const { return valid_; }
	bool CommitPublished() const { return acceptedSent_; }
	void Started(uint64_t nowMs = 0) { started_ = true; if (!startedAtMs_) startedAtMs_ = nowMs ? nowMs : lastMs_; }
	void NoteLiveRemoteInput() { liveInputSeen_ = true; }
private:
	bool Alive(uint64_t nowMs);
	RelayHandshakeMessage Message(uint8_t kind) const;
	bool Matches(const RelayHandshakeMessage &peer) const;
	RelayStartOffer local_, peer_;
	DelayStartPlan plan_;
	std::unique_ptr<RelayHandshakeAgreement> agreement_;
	uint64_t lastMs_ = 0, deadlineMs_ = 0, startedAtMs_ = 0, readyBackoffUntilMs_ = 0;
	bool valid_ = false, offersMatched_ = false, held_ = false, acceptedSent_ = false, started_ = false;
	bool peerReadySeen_ = false, liveInputSeen_ = false;
};

class DelayStartAgreement {
public:
	DelayStartAgreement(const DelayStartPlan &plan, int localSlot, uint64_t nowMs, uint64_t timeoutMs);
	DelayStartAgreement(const DelayStartAgreement &) = delete;
	DelayStartAgreement &operator=(const DelayStartAgreement &) = delete;
	bool HoldLocal(uint32_t sequence, uint64_t nowMs);
	// Publish this only after HoldLocal. Retransmit the identical plan until
	// both peers are ready; receiving a plan alone never holds the local game.
	// Retain the exported plan for reliable delivery after TakeConfig as well.
	bool LocalReady(uint64_t nowMs, DelayStartPlan *out);
	bool ReceiveReady(int peerSlot, const DelayStartPlan &plan, uint64_t nowMs);
	bool LocalReadyPacket(uint64_t nowMs, DelayReadyMessage::Packet *out);
	bool ReceiveReadyPacket(const uint8_t *bytes, size_t size, uint64_t nowMs);
	// Single-use authorization for the adapter; caller still owns the native
	// mapping, startup inputs, checkpoint and transport activation.
	bool TakeConfig(uint64_t nowMs, Config *out);
	void Cancel();
private:
	bool Alive(uint64_t nowMs);
	DelayStartPlan plan_;
	int localSlot_ = 0;
	uint64_t lastMs_ = 0;
	uint64_t deadlineMs_ = 0;
	bool valid_ = false;
	bool held_ = false;
	bool peerReady_ = false;
	bool published_ = false;
};

// Dedicated host PDP connection to an existing aemu_postoffice relay. All
// methods run on the same owner thread (or under the caller's transport lock).
// Network ports/address are already resolved; guest socket state is not used.
class RelayControlChannel {
public:
	using MAC = std::array<uint8_t, 6>;
	using Body = std::array<uint8_t, 256>;
	enum class SendResult { Sent, WouldBlock, Failed };
	enum class ReceiveResult { Packet, Empty, Failed };
	RelayControlChannel();
	~RelayControlChannel();
	RelayControlChannel(const RelayControlChannel &) = delete;
	RelayControlChannel &operator=(const RelayControlChannel &) = delete;
	bool Open(uint32_t serverAddress, uint16_t serverPort, const MAC &local, uint16_t localPort,
		const MAC &peer, uint16_t peerPort, const std::array<uint8_t, 16> &room, uint32_t epoch);
	bool IsOpen() const;
	// Reconnect only the auxiliary host channel, preserving its bound scope.
	// Returns true while connected or retrying within a bounded deadline.
	bool MaintainConnection();
	SendResult Send(const uint8_t *body, size_t size);
	ReceiveResult Receive(Body *out, size_t *size);
private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

// Owned localhost research transport. Never touches PSP sockets, queues or
// guest memory. Endpoint filtering is not Internet peer authentication.
// Network subsystem lifetime belongs to the caller; one thread owns all calls.
class DelayLoopbackChannel {
public:
	enum class ReceiveResult { Empty, Received, Failed };
	DelayLoopbackChannel();
	~DelayLoopbackChannel();
	DelayLoopbackChannel(const DelayLoopbackChannel &) = delete;
	DelayLoopbackChannel &operator=(const DelayLoopbackChannel &) = delete;
	bool Open();
	uint16_t Port() const;
	bool BindPeer(uint16_t port);
	bool Send(const DelayReadyMessage::Packet &packet);
	ReceiveResult Receive(DelayReadyMessage::Packet *out);
	bool SendCompletion(const DelayCompletionMessage::Packet &packet);
	ReceiveResult ReceiveCompletion(DelayCompletionMessage::Packet *out);
	void Close();
private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

struct Callbacks {
	// Save the complete replayable state, or an opaque handle to a retained
	// snapshot. A handle provider must retain it until release() is called.
	std::function<bool(int frame, std::vector<uint8_t> &state)> save;
	std::function<bool(const std::vector<uint8_t> &state)> load;
	std::function<void(const std::vector<uint8_t> &state)> release;
	// Exactly one game input update, using P1/P2 records, without network I/O
	// during replay. Return false if any required side effect cannot be replayed.
	// Optional for PrepareFrame/CommitFrame, required by Step/Correct.
	std::function<bool(const Inputs &inputs, bool replay)> advance;
	// Demand mode only: all completed updates are confirmed and all roots released.
	// A journal owner may retire effects through this exact current cut.
	std::function<bool()> confirmed;
};

struct Stats {
	int frame = 0;
	int confirmedFrame = -1;
	int localDelayFrames = 0;
	int lastCorrectionFrames = 0;
	int lastCorrectionLate = 0;  // Without the frames replayed before the first wrong guess.
	uint64_t corrections = 0;
	uint64_t replayedFrames = 0;
	uint64_t saves = 0;
	uint64_t skippedReplayCheckpoints = 0;
	uint64_t loads = 0;
	bool faulted = false;
	// v1.0.7 (2026-12-19) input-arrival diagnostics, live frames only (not during
	// a correction). arrivalLate: frames between this side simulating a remote
	// input's frame and that input arriving (<= 0 in time, >= 1 it was guessed).
	// correctionLate: frames between the first wrong guess and the correction that
	// fixed it. correctionRootGap: frames replayed before that guess (snapshot
	// spacing). Histogram bucket = value + 8, clamped to 0..23.
	static constexpr int LATE_BUCKETS = 24;
	static int LateBucket(int value) { return value < -8 ? 0 : value > LATE_BUCKETS - 9 ? LATE_BUCKETS - 1 : value + 8; }
	std::array<uint32_t, LATE_BUCKETS> arrivalLate{}, correctionLate{}, correctionRootGap{};
	int64_t arrivalLateSum = 0;
	uint64_t arrivals = 0;
};

enum class ReceiveResult { Accepted, Duplicate, OutOfWindow, Invalid, Faulted };
enum class PacketReceiveResult { Processed, NoInputs, Invalid, WrongTag, Faulted };
struct PacketReceiveStats {
	uint32_t accepted = 0;
	uint32_t duplicates = 0;
	uint32_t outsideWindow = 0;
};
enum class StepResult { Advanced, Waiting, Faulted };

enum class PrepareResult { Ready, Waiting, Idle, Faulted };
struct PreparedFrame {
	uint64_t id = 0;
	int frame = 0;
	bool replay = false;
	Inputs inputs{};
};

class Session {
public:
	Session(const Config &config, Callbacks callbacks);
	~Session();
	Session(const Session &) = delete;
	Session &operator=(const Session &) = delete;

	// Only normalized REMOTE records are accepted; local records retain analog
	// data. Sequence numbers refer to already delayed simulation inputs on wire.
	ReceiveResult Receive(uint32_t sequence, const Record &confirmed);
	// Before native sample delivery, install the negotiated neutral startup
	// prefix. The caller must hold both games at the agreed common origin.
	// Only a fresh session can be primed. Does not advance the simulation.
	bool SeedNativeDelay();
	// Native ring seeds and newly received native records share this mapping:
	// native sample N is applied at N + localDelayFrames - nativeSampleLead.
	// Samples before firstSequence + nativeSampleLead - 1 are OutOfWindow and
	// cannot overwrite the agreed startup prefix. Delayed sessions require SeedNativeDelay.
	ReceiveResult ReceiveNativeSample(uint32_t sequence, const Record &confirmed);
	// A complete inner native datagram already copied from the bound opponent's
	// host inbox. Validate every input batch/tag before changing confirmation
	// history. This does not authenticate a peer, strip a private-room envelope,
	// acknowledge traffic or suppress the game's ordinary packet processing.
	// Unknown non-input messages remain the native game's responsibility.
	// Optional counts are written only on Processed/NoInputs.
	PacketReceiveResult ReceiveNativePacket(const uint8_t *packet, size_t bytes, uint8_t expectedTag,
		PacketReceiveStats *counts = nullptr);
	// Same datagram validation, with native sample-to-application mapping.
	PacketReceiveResult ReceiveNativeSamplePacket(const uint8_t *packet, size_t bytes, uint8_t expectedTag,
		PacketReceiveStats *counts = nullptr);
	// Runs pending corrections without consuming a new local input.
	bool Correct();
	// A Waiting result consumes no local input. Retry with the same local input
	// after more confirmed inputs arrive. No callback may reenter this API.
	StepResult Step(const Record &local);
	// Alternative to Step/Correct for an emulator's outer execution loop.
	// Prepare may restore a checkpoint and return a replay frame before using
	// local. Retain the same local input until a non-replay frame is returned.
	// nullptr requests correction only (Idle when caught up). Waiting/Idle leave
	// out unchanged. No advance callback is invoked by this interface.
	PrepareResult PrepareFrame(const Record *local, PreparedFrame *out);
	// Owner-thread preflight; never loads, advances or confirms a frame.
	bool CorrectionPending();
	// Read-only owner-thread hint after PrepareFrame(nullptr) returned Idle.
	// True only if a new live input would trigger a demand checkpoint.
	// Never confirms, captures, prepares or consumes an input itself.
	bool PredictionCheckpointNeeded() const;
	// Owner-thread, read-only: how many frames the next live frame runs past
	// the newest received opponent input (GGPO waits at predictionFrames).
	// -1 during a correction or before the session can step.
	int PredictionLead() const;
	int PredictionFrames() const;
	// Call only after exactly one real game input update has completed. A frame
	// ticket is single-use; repeated prepare/commit or API mixing fails closed.
	// Receive is allowed between prepare and commit on the owning CPU thread.
	bool CommitFrame(uint64_t id);
	// Owner-thread query only. True after an explicit consistency check has
	// confirmed every completed frame, with no pending ticket or correction.
	// An accepted Receive or a newly prepared/committed frame invalidates it.
	// This certifies only this adapter's tail, not a game/transport epoch change.
	bool CanRetire() const;
	const Stats &GetStats() const;
	const std::string &Error() const;

private:
	PacketReceiveResult ReceivePacket(const uint8_t *packet, size_t bytes, uint8_t expectedTag,
		PacketReceiveStats *counts, bool nativeSamples);
	struct Impl;
	std::unique_ptr<Impl> impl_;
};
}  // namespace GGPORollback
