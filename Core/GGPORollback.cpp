// Copyright (c) 2026- PPSSPP Project. GPL-2.0-or-later.
#include "Core/GGPORollback.h"
#include "Core/Core.h"
#include "Core/Tekken6RollbackInput.h"
#include "Core/Tekken6RollbackInbox.h"
#include "ext/aemu_postoffice/client/postoffice_client.h"
#include "Common/Net/SocketCompat.h"
#include "Common/Crypto/sha1.h"
#include "Common/Crypto/sha256.h"

#include <algorithm>
#include <climits>
#include <chrono>
#include <future>
#include <cstring>
#include <map>
#include <limits>
#include <thread>
#include <utility>

#include "ext/ggpo/sync.h"

namespace GGPORollback {

struct RelayControlChannel::Impl {
	struct Delete { void operator()(void *p) const { if (p) pdp_delete(p); } };
	using Handle = std::unique_ptr<void, Delete>;
	using Clock = std::chrono::steady_clock;
	Handle handle;
	std::future<Handle> reconnect;
	Clock::time_point recoveryDeadline{}, nextRetry{};
	aemu_post_office_sock_addr server{};
	MAC local{}, peer{};
	uint16_t localPort = 0, port = 0;
	std::array<uint8_t, 16> room{};
	uint32_t epoch = 0;
};
RelayControlChannel::RelayControlChannel() : impl_(std::make_unique<Impl>()) {}
RelayControlChannel::~RelayControlChannel() = default;
bool RelayControlChannel::Open(uint32_t serverAddress, uint16_t serverPort, const MAC &local, uint16_t localPort,
	const MAC &peer, uint16_t peerPort, const std::array<uint8_t, 16> &room, uint32_t epoch) {
	if (impl_->epoch || !serverAddress || !serverPort || !localPort || !peerPort || !epoch || room == decltype(impl_->room){} ||
		local == MAC{} || peer == MAC{} || local == peer || (local[0] & 1) || (peer[0] & 1)) return false;
	aemu_post_office_sock_addr server{serverAddress, serverPort};
	int status = AEMU_POSTOFFICE_CLIENT_UNKNOWN;
	void *handle = pdp_create_v4(&server, reinterpret_cast<const char *>(local.data()), localPort, &status);
	if (status != AEMU_POSTOFFICE_CLIENT_OK || !handle) {
		if (handle) pdp_delete(handle);
		return false;
	}
	// 2026-12-22: Saya's relay closes this extra session every few seconds. The
	// library's revive then connected on the emulation thread, ~35 ms lost each time.
	aemu_post_office_pdp_disable_revive(handle);
	impl_->handle.reset(handle); impl_->server = server; impl_->local = local; impl_->localPort = localPort;
	impl_->peer = peer; impl_->port = peerPort; impl_->room = room; impl_->epoch = epoch;
	return true;
}
bool RelayControlChannel::IsOpen() const { return impl_->handle && !pdp_is_dead(impl_->handle.get()); }
bool RelayControlChannel::MaintainConnection() {
	auto &s = *impl_;
	if (IsOpen()) return true;
	if (!s.epoch) return false;
	const auto now = Impl::Clock::now();
	if (s.recoveryDeadline == Impl::Clock::time_point{}) s.recoveryDeadline = now + std::chrono::seconds(10);
	if (now >= s.recoveryDeadline) return false;
	s.handle.reset();
	if (s.reconnect.valid()) {
		if (s.reconnect.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return true;
		s.handle = s.reconnect.get();
		if (s.handle) { s.recoveryDeadline = {}; s.nextRetry = now + std::chrono::seconds(1); return true; }
		s.nextRetry = now + std::chrono::milliseconds(500);
	}
	if (now >= s.nextRetry) {
		// Connection establishment can block in the relay library. Keep it off
		// the emulation thread; the worker never touches guest state or queues.
		try {
			s.reconnect = std::async(std::launch::async, [server = s.server, local = s.local, port = s.localPort]() {
				int status = AEMU_POSTOFFICE_CLIENT_UNKNOWN;
				auto address = server;
				Impl::Handle handle(pdp_create_v4(&address, reinterpret_cast<const char *>(local.data()), port, &status));
				if (status != AEMU_POSTOFFICE_CLIENT_OK) handle.reset();
				else aemu_post_office_pdp_disable_revive(handle.get());
				return handle;
			});
		} catch (const std::exception &) {
			s.nextRetry = now + std::chrono::milliseconds(500);
		}
	}
	return true;
}
RelayControlChannel::SendResult RelayControlChannel::Send(const uint8_t *body, size_t size) {
	Tekken6Rollback::RelayControlDatagram::Bytes packet;
	size_t written = 0;
	if (!Tekken6Rollback::RelayControlDatagram::Encode(impl_->room, impl_->epoch, body, size, &packet, &written) || !MaintainConnection()) return SendResult::Failed;
	if (!IsOpen()) return SendResult::WouldBlock;
	const int status = pdp_send(impl_->handle.get(), reinterpret_cast<const char *>(impl_->peer.data()), impl_->port,
		reinterpret_cast<const char *>(packet.data()), (int)written, true);
	if (status == AEMU_POSTOFFICE_CLIENT_OK) return SendResult::Sent;
	if (status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) return SendResult::WouldBlock;
	impl_->handle.reset();
	return MaintainConnection() ? SendResult::WouldBlock : SendResult::Failed;
}
RelayControlChannel::ReceiveResult RelayControlChannel::Receive(Body *out, size_t *size) {
	if (!out || !size || !MaintainConnection()) return ReceiveResult::Failed;
	if (!IsOpen()) return ReceiveResult::Empty;
	for (int budget = 0; budget < 16; ++budget) {
		// Read full library capacity so an oversized control cannot block the queue.
		std::array<uint8_t, AEMU_POSTOFFICE_PDP_BLOCK_MAX> packet;
		MAC peer{};
		int port = 0, length = (int)packet.size();
		const int status = pdp_recv(impl_->handle.get(), reinterpret_cast<char *>(peer.data()), &port,
			reinterpret_cast<char *>(packet.data()), &length, true);
		if (status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) return ReceiveResult::Empty;
		if (status != AEMU_POSTOFFICE_CLIENT_OK) {
			impl_->handle.reset();
			return MaintainConnection() ? ReceiveResult::Empty : ReceiveResult::Failed;
		}
		const uint8_t *body = nullptr;
		size_t bodySize = 0;
		if (length <= 0 || length > (int)packet.size() || peer != impl_->peer || port != impl_->port ||
			!Tekken6Rollback::RelayControlDatagram::Decode(impl_->room, impl_->epoch, packet.data(), length, &body, &bodySize)) continue;
		Body result{};
		std::copy_n(body, bodySize, result.begin()); *out = result; *size = bodySize;
		return ReceiveResult::Packet;
	}
	return ReceiveResult::Empty;
}

bool ParseDelayControlOption(std::string_view value, std::array<uint8_t, 16> *session, std::string *path) {
	if (!session || !path || value.size() < 34 || value[32] != ':' || value.find('\0') != std::string_view::npos) return false;
	auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' :
		c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
	std::array<uint8_t, 16> decoded{};
	for (size_t i = 0; i < decoded.size(); ++i) {
		const int a = digit(value[2 * i]), b = digit(value[2 * i + 1]);
		if (a < 0 || b < 0) return false;
		decoded[i] = uint8_t((a << 4) | b);
	}
	if (decoded == decltype(decoded){}) return false;
	*session = decoded; *path = std::string(value.substr(33));
	return true;
}

static bool ValidDelayPlan(const DelayStartPlan &plan) {
	return plan.session != decltype(plan.session){} && plan.roundEpoch != 0 &&
		plan.profileDigest != decltype(plan.profileDigest){} && plan.checkpointDigest != decltype(plan.checkpointDigest){} &&
		plan.delayFrames == 1;
}

bool DelayReadyMessage::Encode(Packet *out) const {
	if (!out || !ValidDelayPlan(plan) || (slot != 1 && slot != 2)) return false;
	Packet bytes{};
	memcpy(bytes.data(), "T6DR", 4);
	bytes[4] = 1;  // Format version.
	bytes[5] = uint8_t(slot);
	bytes[6] = uint8_t(plan.delayFrames);
	// Byte 7 is reserved, zero in version 1.
	memcpy(bytes.data() + 8, plan.session.data(), plan.session.size());
	Tekken6Rollback::WriteWord(bytes.data() + 24, plan.roundEpoch);
	Tekken6Rollback::WriteWord(bytes.data() + 28, plan.firstSequence);
	memcpy(bytes.data() + 32, plan.profileDigest.data(), plan.profileDigest.size());
	memcpy(bytes.data() + 64, plan.checkpointDigest.data(), plan.checkpointDigest.size());
	*out = bytes;
	return true;
}

bool DelayReadyMessage::Decode(const uint8_t *bytes, size_t size, DelayReadyMessage *out) {
	if (!bytes || !out || size != BYTES || memcmp(bytes, "T6DR", 4) != 0 ||
		bytes[4] != 1 || (bytes[5] != 1 && bytes[5] != 2) || bytes[6] != 1 || bytes[7] != 0) return false;
	DelayReadyMessage decoded;
	decoded.slot = bytes[5];
	memcpy(decoded.plan.session.data(), bytes + 8, decoded.plan.session.size());
	decoded.plan.roundEpoch = Tekken6Rollback::ReadWord(bytes + 24);
	decoded.plan.firstSequence = Tekken6Rollback::ReadWord(bytes + 28);
	memcpy(decoded.plan.profileDigest.data(), bytes + 32, decoded.plan.profileDigest.size());
	memcpy(decoded.plan.checkpointDigest.data(), bytes + 64, decoded.plan.checkpointDigest.size());
	if (!ValidDelayPlan(decoded.plan)) return false;
	*out = decoded;
	return true;
}

static bool ValidRoundTailInput(const RoundTailInputMessage &message) {
	Tekken6Rollback::Input input;
	const uint32_t length = message.endSequence - message.firstSequence;
	const uint32_t distance = message.endSequence - message.sequence;
	return message.session != decltype(message.session){} && message.roundEpoch &&
		(message.slot == 1 || message.slot == 2) && length && length <= uint32_t(INT_MAX - 128) &&
		distance >= 1 && distance <= 8 && message.sequence - message.firstSequence < length &&
		Tekken6Rollback::Input::FromNormalized(message.input.data(), message.input.size(), &input);
}
bool RoundTailInputMessage::Encode(Packet *out) const {
	if (!out || !ValidRoundTailInput(*this)) return false;
	Packet bytes{};
	memcpy(bytes.data(), "T6TI", 4); bytes[4] = 1; bytes[5] = uint8_t(slot);
	memcpy(bytes.data() + 8, session.data(), session.size());
	Tekken6Rollback::WriteWord(bytes.data() + 24, roundEpoch);
	Tekken6Rollback::WriteWord(bytes.data() + 28, firstSequence);
	Tekken6Rollback::WriteWord(bytes.data() + 32, endSequence);
	Tekken6Rollback::WriteWord(bytes.data() + 36, sequence);
	memcpy(bytes.data() + 40, input.data(), input.size());
	*out = bytes; return true;
}
bool RoundTailInputMessage::Decode(const uint8_t *bytes, size_t size, RoundTailInputMessage *out) {
	if (!bytes || !out || size != BYTES || memcmp(bytes, "T6TI", 4) || bytes[4] != 1 || bytes[6] || bytes[7]) return false;
	RoundTailInputMessage message;
	message.slot = bytes[5]; memcpy(message.session.data(), bytes + 8, message.session.size());
	message.roundEpoch = Tekken6Rollback::ReadWord(bytes + 24);
	message.firstSequence = Tekken6Rollback::ReadWord(bytes + 28);
	message.endSequence = Tekken6Rollback::ReadWord(bytes + 32);
	message.sequence = Tekken6Rollback::ReadWord(bytes + 36);
	memcpy(message.input.data(), bytes + 40, message.input.size());
	if (!ValidRoundTailInput(message)) return false;
	*out = message; return true;
}

bool EarlyInputMessage::Encode(Packet *out) const {
	if (!out || session == decltype(session){} || !roundEpoch || (slot != 1 && slot != 2) ||
		!batch.count || batch.count > MAX_INPUTS || batch.reserved) return false;
	Packet bytes{};
	memcpy(bytes.data(), "T6EI", 4); bytes[4] = 1; bytes[5] = uint8_t(slot);
	memcpy(bytes.data() + 8, session.data(), session.size());
	Tekken6Rollback::WriteWord(bytes.data() + 24, roundEpoch);
	Tekken6Rollback::WriteWord(bytes.data() + 28, firstSequence);
	size_t written = 0;
	if (!batch.Encode(bytes.data() + 32, bytes.size() - 32, &written)) return false;
	*out = bytes; return true;
}
bool EarlyInputMessage::Decode(const uint8_t *bytes, size_t size, EarlyInputMessage *out) {
	if (!bytes || !out || size != BYTES || memcmp(bytes, "T6EI", 4) || bytes[4] != 1 || bytes[6] || bytes[7]) return false;
	EarlyInputMessage message;
	message.slot = bytes[5]; memcpy(message.session.data(), bytes + 8, message.session.size());
	message.roundEpoch = Tekken6Rollback::ReadWord(bytes + 24);
	message.firstSequence = Tekken6Rollback::ReadWord(bytes + 28);
	const size_t count = bytes[33];
	if (!count || count > MAX_INPUTS || !Tekken6Rollback::Batch::Decode(bytes + 32, 8 + count * 24, &message.batch) ||
		message.batch.unusedFlags) return false;
	Packet check;
	if (!message.Encode(&check) || memcmp(check.data(), bytes, BYTES)) return false;  // Also the zero padding.
	*out = message; return true;
}

bool DelayCompletionMessage::Encode(Packet *out) const {
	if (!out || session == decltype(session){} || !roundEpoch || (slot != 1 && slot != 2)) return false;
	Packet bytes{};
	memcpy(bytes.data(), "T6DN", 4);
	bytes[4] = 1;
	bytes[5] = uint8_t(slot);
	memcpy(bytes.data() + 8, session.data(), session.size());
	Tekken6Rollback::WriteWord(bytes.data() + 24, roundEpoch);
	Tekken6Rollback::WriteWord(bytes.data() + 28, firstSequence);
	Tekken6Rollback::WriteWord(bytes.data() + 32, completedFrame);
	*out = bytes;
	return true;
}

bool DelayCompletionMessage::Decode(const uint8_t *bytes, size_t size, DelayCompletionMessage *out) {
	if (!bytes || !out || size != BYTES || memcmp(bytes, "T6DN", 4) != 0 || bytes[4] != 1 ||
		(bytes[5] != 1 && bytes[5] != 2) || bytes[6] || bytes[7]) return false;
	DelayCompletionMessage decoded;
	decoded.slot = bytes[5];
	memcpy(decoded.session.data(), bytes + 8, decoded.session.size());
	decoded.roundEpoch = Tekken6Rollback::ReadWord(bytes + 24);
	decoded.firstSequence = Tekken6Rollback::ReadWord(bytes + 28);
	decoded.completedFrame = Tekken6Rollback::ReadWord(bytes + 32);
	if (decoded.session == decltype(decoded.session){} || !decoded.roundEpoch) return false;
	for (size_t i = 36; i < BYTES; ++i) if (bytes[i]) return false;
	*out = decoded;
	return true;
}

bool RelayHandshakeMessage::Encode(Packet *out) const {
	if (!out || roomToken == decltype(roomToken){} || session == decltype(session){} ||
		(kind != HELLO && kind != ACCEPT && kind != CANCEL) || (slot != 1 && slot != 2) ||
		delayFrames < 1 || delayFrames > MAX_RELAY_DELAY_FRAMES ||
		!roundEpoch || profileDigest == decltype(profileDigest){} || checkpointDigest == decltype(checkpointDigest){} ) return false;
	Packet bytes{};
	memcpy(bytes.data(), "T6RH", 4); bytes[4] = 1; bytes[5] = kind; bytes[6] = slot; bytes[7] = delayFrames;
	memcpy(bytes.data() + 8, roomToken.data(), roomToken.size());
	memcpy(bytes.data() + 24, session.data(), session.size());
	Tekken6Rollback::WriteWord(bytes.data() + 40, roundEpoch);
	Tekken6Rollback::WriteWord(bytes.data() + 44, firstSequence);
	memcpy(bytes.data() + 48, profileDigest.data(), profileDigest.size());
	memcpy(bytes.data() + 80, checkpointDigest.data(), checkpointDigest.size());
	sha1_hmac(const_cast<unsigned char *>(roomToken.data()), (int)roomToken.size(), bytes.data(), 112, bytes.data() + 112);
	*out = bytes;
	return true;
}

bool RelayHandshakeMessage::Decode(const uint8_t *bytes, size_t size, RelayHandshakeMessage *out) {
	if (!bytes || !out || size != BYTES || memcmp(bytes, "T6RH", 4) != 0 || bytes[4] != 1 ||
		(bytes[5] != HELLO && bytes[5] != ACCEPT && bytes[5] != CANCEL) || (bytes[6] != 1 && bytes[6] != 2) ||
		bytes[7] < 1 || bytes[7] > MAX_RELAY_DELAY_FRAMES) return false;
	for (size_t i = 132; i < BYTES; ++i) if (bytes[i]) return false;
	RelayHandshakeMessage decoded;
	decoded.kind = bytes[5]; decoded.slot = bytes[6]; decoded.delayFrames = bytes[7];
	memcpy(decoded.roomToken.data(), bytes + 8, decoded.roomToken.size());
	memcpy(decoded.session.data(), bytes + 24, decoded.session.size());
	decoded.roundEpoch = Tekken6Rollback::ReadWord(bytes + 40);
	decoded.firstSequence = Tekken6Rollback::ReadWord(bytes + 44);
	memcpy(decoded.profileDigest.data(), bytes + 48, decoded.profileDigest.size());
	memcpy(decoded.checkpointDigest.data(), bytes + 80, decoded.checkpointDigest.size());
	if (decoded.roomToken == decltype(decoded.roomToken){} || decoded.session == decltype(decoded.session){} ||
		!decoded.roundEpoch || decoded.profileDigest == decltype(decoded.profileDigest){} ||
		decoded.checkpointDigest == decltype(decoded.checkpointDigest){} ) return false;
	*out = decoded;
	return true;
}

bool RelayHandshakeMessage::Verify(const uint8_t *bytes, size_t size, const std::array<uint8_t, 16> &expectedRoom,
	RelayHandshakeMessage *out) {
	RelayHandshakeMessage decoded;
	if (!out || expectedRoom == decltype(expectedRoom){} || !Decode(bytes, size, &decoded) || decoded.roomToken != expectedRoom) return false;
	std::array<uint8_t, 20> expected{};
	sha1_hmac(const_cast<unsigned char *>(expectedRoom.data()), (int)expectedRoom.size(),
		const_cast<unsigned char *>(bytes), 112, expected.data());
	if (!std::equal(expected.begin(), expected.end(), bytes + 112)) return false;
	*out = decoded;
	return true;
}

bool RelayNextRoundPlan(const RelayHandshakeMessage &terminal, uint32_t targetMode, RelayHandshakeMessage *out) {
	RelayHandshakeMessage::Packet checked;
	if (!out || targetMode > 1 || terminal.kind == RelayHandshakeMessage::CANCEL ||
		terminal.roundEpoch == UINT32_MAX || !terminal.Encode(&checked)) return false;
	sha256_context hash; sha256_starts(&hash);
	static constexpr char domain[] = "ULUS10466:owned-next-round:v2";
	sha256_update(&hash, reinterpret_cast<const uint8_t *>(domain), sizeof(domain));
	for (const auto &scope : {terminal.roomToken, terminal.session})
		sha256_update(&hash, scope.data(), (uint32_t)scope.size());
	for (const auto &digest : {terminal.profileDigest, terminal.checkpointDigest})
		sha256_update(&hash, digest.data(), (uint32_t)digest.size());
	for (uint32_t value : {terminal.roundEpoch, terminal.firstSequence, targetMode}) {
		uint8_t word[4]; Tekken6Rollback::WriteWord(word, value); sha256_update(&hash, word, sizeof(word));
	}
	auto next = terminal;
	next.roundEpoch++; next.firstSequence = 0; next.kind = RelayHandshakeMessage::HELLO;
	sha256_finish(&hash, next.checkpointDigest.data());
	std::copy_n(next.checkpointDigest.begin(), next.session.size(), next.session.begin());
	if (next.session == terminal.session || !next.Encode(&checked)) return false;
	*out = next; return true;
}

bool RelayHandshakeAgreement::Receive(const uint8_t *bytes, size_t size) {
	RelayHandshakeMessage peer;
	if (!RelayHandshakeMessage::Verify(bytes, size, plan_.roomToken, &peer) ||
		(peer.kind != RelayHandshakeMessage::HELLO && peer.kind != RelayHandshakeMessage::ACCEPT) ||
		peer.session != plan_.session || peer.roundEpoch != plan_.roundEpoch ||
		peer.firstSequence != plan_.firstSequence || peer.profileDigest != plan_.profileDigest ||
		peer.checkpointDigest != plan_.checkpointDigest || peer.delayFrames != plan_.delayFrames ||
		(plan_.slot != 1 && plan_.slot != 2) || peer.slot == plan_.slot) return false;
	peerSeen_ = true;
	if (peer.kind == RelayHandshakeMessage::ACCEPT) peerAccepted_ = true;
	return true;
}

bool RelayStartOffer::Encode(Packet *out) const {
	if (!out || room == decltype(room){} || nonce == decltype(nonce){} || profile == decltype(profile){} ||
		!epoch || (slot != 1 && slot != 2) || startLeadFrames < 60 || startLeadFrames > 180 ||
		delayFrames < 1 || delayFrames > MAX_RELAY_DELAY_FRAMES) return false;
	Packet packet{};
	memcpy(packet.data(), "T6SO", 4); packet[4] = 2; packet[5] = slot; packet[6] = uint8_t(delayFrames | (mobile ? 0x80 : 0)); packet[7] = startLeadFrames;
	memcpy(packet.data() + 8, room.data(), room.size());
	Tekken6Rollback::WriteWord(packet.data() + 24, epoch); Tekken6Rollback::WriteWord(packet.data() + 28, sequence);
	memcpy(packet.data() + 32, profile.data(), profile.size()); memcpy(packet.data() + 64, nonce.data(), nonce.size());
	*out = packet; return true;
}
bool RelayStartOffer::Decode(const uint8_t *bytes, size_t size, RelayStartOffer *out) {
	if (!bytes || !out || size != BYTES || memcmp(bytes, "T6SO", 4) || bytes[4] != 2 ||
		(bytes[6] & 0x7F) < 1 || (bytes[6] & 0x7F) > MAX_RELAY_DELAY_FRAMES) return false;
	RelayStartOffer offer;
	offer.slot = bytes[5]; offer.startLeadFrames = bytes[7]; offer.delayFrames = bytes[6] & 0x7F; offer.mobile = (bytes[6] & 0x80) != 0;
	offer.epoch = Tekken6Rollback::ReadWord(bytes + 24); offer.sequence = Tekken6Rollback::ReadWord(bytes + 28);
	memcpy(offer.room.data(), bytes + 8, offer.room.size()); memcpy(offer.profile.data(), bytes + 32, offer.profile.size());
	memcpy(offer.nonce.data(), bytes + 64, offer.nonce.size());
	Packet check;
	if (!offer.Encode(&check)) return false;
	*out = offer; return true;
}
std::array<uint8_t, 16> NativeRelayControlRoom(const std::array<uint8_t, 6> &local, const std::array<uint8_t, 6> &peer) {
	if (local == decltype(local){} || peer == decltype(peer){} || local == peer || (local[0] & 1) || (peer[0] & 1)) return {};
	sha256_context hash; sha256_starts(&hash);
	static constexpr char domain[] = "ULUS10466:host-control-route:v1";
	sha256_update(&hash, reinterpret_cast<const uint8_t *>(domain), sizeof(domain));
	const auto &first = local < peer ? local : peer;
	const auto &second = local < peer ? peer : local;
	sha256_update(&hash, first.data(), (uint32_t)first.size()); sha256_update(&hash, second.data(), (uint32_t)second.size());
	std::array<uint8_t, 32> digest; sha256_finish(&hash, digest.data());
	std::array<uint8_t, 16> room; std::copy_n(digest.begin(), room.size(), room.begin()); return room;
}
std::array<uint8_t, 32> NeutralDelayCheckpoint(uint32_t origin) {
	sha256_context hash; sha256_starts(&hash);
	static constexpr char domain[] = "ULUS10466:input-checkpoint:neutral-prefix-1:v1";
	sha256_update(&hash, reinterpret_cast<const uint8_t *>(domain), sizeof(domain));
	uint8_t sequence[4]; Tekken6Rollback::WriteWord(sequence, origin); sha256_update(&hash, sequence, sizeof(sequence));
	const Record neutral{};
	for (int slot = 0; slot < 2; ++slot) sha256_update(&hash, neutral.data(), (uint32_t)neutral.size());
	std::array<uint8_t, 32> digest; sha256_finish(&hash, digest.data()); return digest;
}
std::array<uint8_t, 32> RelaySceneCheckpoint(uint32_t origin, const std::array<uint32_t, 4> &scene) {
	sha256_context hash; sha256_starts(&hash);
	static constexpr char domain[] = "ULUS10466:held-scene-anchor:v1";
	sha256_update(&hash, reinterpret_cast<const uint8_t *>(domain), sizeof(domain));
	const auto input = NeutralDelayCheckpoint(origin);
	sha256_update(&hash, input.data(), (uint32_t)input.size());
	for (uint32_t value : scene) {
		uint8_t word[4]; Tekken6Rollback::WriteWord(word, value); sha256_update(&hash, word, sizeof(word));
	}
	std::array<uint8_t, 32> digest; sha256_finish(&hash, digest.data()); return digest;
}
std::array<uint8_t, 32> RelayInputSceneCheckpoint(uint32_t origin, const std::array<uint32_t, 4> &scene,
	const std::array<Inputs, 2> &samples) {
	sha256_context hash; sha256_starts(&hash);
	static constexpr char domain[] = "ULUS10466:held-input-scene-anchor:v2";
	sha256_update(&hash, reinterpret_cast<const uint8_t *>(domain), sizeof(domain));
	const auto anchor = RelaySceneCheckpoint(origin, scene);
	sha256_update(&hash, anchor.data(), (uint32_t)anchor.size());
	for (const auto &pair : samples) for (const auto &record : pair)
		sha256_update(&hash, record.data(), (uint32_t)record.size());
	std::array<uint8_t, 32> digest; sha256_finish(&hash, digest.data()); return digest;
}
RelayStartup::RelayStartup(const RelayStartOffer &local, uint64_t nowMs, uint64_t timeoutMs) : local_(local), lastMs_(nowMs) {
	RelayStartOffer::Packet packet;
	valid_ = local.Encode(&packet) && timeoutMs && timeoutMs <= 30000 && nowMs <= (std::numeric_limits<uint64_t>::max)() - timeoutMs;
	if (valid_) deadlineMs_ = nowMs + timeoutMs;
}
bool RelayStartup::Alive(uint64_t nowMs) {
	if (!valid_ || nowMs < lastMs_ || (!started_ && nowMs >= deadlineMs_)) { valid_ = false; return false; }
	lastMs_ = nowMs; return true;
}
bool RelayStartup::LocalOffer(RelayStartOffer::Packet *out) const {
	// R13: Stop resending T6SO offers once offers matched and peer has advanced to handshake or match started.
	if (!valid_ || (offersMatched_ && (started_ || peerReadySeen_))) return false;
	return local_.Encode(out);
}
bool RelayStartup::ReceiveOffer(const uint8_t *bytes, size_t size, uint64_t nowMs) {
	if (!Alive(nowMs)) return false;
	RelayStartOffer peer;
	if (!RelayStartOffer::Decode(bytes, size, &peer) || peer.room != local_.room || peer.epoch != local_.epoch ||
		peer.profile != local_.profile || peer.startLeadFrames != local_.startLeadFrames ||
		peer.slot != 3 - local_.slot || peer.nonce == local_.nonce) return false;
	if (offersMatched_) {
		RelayStartOffer::Packet expected;
		return peer_.Encode(&expected) && std::equal(expected.begin(), expected.end(), bytes);
	}
	// Both roles choose the same newer base, including a nearby uint32 wrap.
	uint32_t newer;
	if (peer.sequence - local_.sequence <= 600) newer = peer.sequence;
	else if (local_.sequence - peer.sequence <= 600) newer = local_.sequence;
	else return false;
	peer_ = peer;
	plan_.firstSequence = newer + local_.startLeadFrames; plan_.roundEpoch = local_.epoch; plan_.profileDigest = local_.profile;
	// Both sides apply the larger proposal, so they always agree.
	plan_.delayFrames = std::max(local_.delayFrames, peer.delayFrames);
	sha256_context hash; sha256_starts(&hash);
	static constexpr char domain[] = "T6RB-relay-offers:v1";
	sha256_update(&hash, reinterpret_cast<const uint8_t *>(domain), sizeof(domain));
	for (int slot = 1; slot <= 2; ++slot) {
		RelayStartOffer::Packet packet; (slot == local_.slot ? local_ : peer_).Encode(&packet);
		sha256_update(&hash, packet.data(), (uint32_t)packet.size());
	}
	std::array<uint8_t, 32> digest; sha256_finish(&hash, digest.data());
	std::copy_n(digest.begin(), plan_.session.size(), plan_.session.begin());
	offersMatched_ = true;
	return true;
}
bool RelayStartup::Plan(DelayStartPlan *out) const {
	if (!out || !valid_ || !offersMatched_) return false;
	*out = plan_; return true;
}
RelayStartup::Cut RelayStartup::AtSequence(uint32_t sequence, uint64_t nowMs) {
	if (!Alive(nowMs)) return Cut::Failed;
	if (!offersMatched_) return Cut::Native;
	if (sequence == plan_.firstSequence) return Cut::Hold;
	if (held_ || plan_.firstSequence - sequence > 600U + local_.startLeadFrames) { valid_ = false; return Cut::Failed; }
	return Cut::Native;
}
bool RelayStartup::Hold(uint32_t sequence, const std::array<uint8_t, 32> &checkpoint, uint64_t nowMs) {
	if (AtSequence(sequence, nowMs) != Cut::Hold || checkpoint == std::array<uint8_t, 32>{} ||
		(held_ && checkpoint != plan_.checkpointDigest)) { valid_ = false; return false; }
	if (!held_) {
		plan_.checkpointDigest = checkpoint;
		agreement_ = std::make_unique<RelayHandshakeAgreement>(Message(RelayHandshakeMessage::HELLO));
		held_ = true;
	}
	return true;
}
RelayHandshakeMessage RelayStartup::Message(uint8_t kind) const {
	RelayHandshakeMessage message;
	message.roomToken = local_.room; message.session = plan_.session; message.roundEpoch = plan_.roundEpoch;
	message.firstSequence = plan_.firstSequence; message.profileDigest = plan_.profileDigest; message.checkpointDigest = plan_.checkpointDigest;
	message.kind = kind; message.slot = local_.slot; message.delayFrames = (uint8_t)plan_.delayFrames; return message;
}
bool RelayStartup::Matches(const RelayHandshakeMessage &peer) const {
	return offersMatched_ && peer.slot == 3 - local_.slot && peer.roomToken == local_.room && peer.session == plan_.session &&
		peer.roundEpoch == plan_.roundEpoch && peer.firstSequence == plan_.firstSequence && peer.profileDigest == plan_.profileDigest &&
		peer.delayFrames == plan_.delayFrames;
}
bool RelayStartup::LocalReady(RelayHandshakeMessage::Packet *out, uint64_t nowMs) {
	if (!Alive(nowMs) || !held_ || !agreement_) return false;
	// R13: Once started, stop T6RH as soon as live remote input arrives or after 2.0 s cutoff,
	// and throttle post-start retransmit to 200 ms so a slower peer is never stranded.
	if (started_) {
		if (liveInputSeen_) return false;
		if (startedAtMs_ && nowMs >= startedAtMs_ + 2000) return false;
		if (readyBackoffUntilMs_ && nowMs < readyBackoffUntilMs_) return false;
		readyBackoffUntilMs_ = nowMs + 200;
	}
	return Message(agreement_->NextKind()).Encode(out);
}
bool RelayStartup::ReadySent(const RelayHandshakeMessage::Packet &packet, uint64_t nowMs) {
	RelayHandshakeMessage message;
	if (!Alive(nowMs) || !held_ || !agreement_ || !RelayHandshakeMessage::Decode(packet.data(), packet.size(), &message) ||
		message.slot != local_.slot || message.kind != agreement_->NextKind()) return false;
	RelayHandshakeMessage::Packet expected;
	if (!Message(message.kind).Encode(&expected) || expected != packet) return false;
	agreement_->Sent(message.kind, nowMs / 1000.0);
	acceptedSent_ |= message.kind == RelayHandshakeMessage::ACCEPT;
	return true;
}
bool RelayStartup::ReceiveReady(const uint8_t *bytes, size_t size, uint64_t nowMs) {
	RelayHandshakeMessage peer;
	if (!Alive(nowMs) || !RelayHandshakeMessage::Verify(bytes, size, local_.room, &peer) || !Matches(peer)) return false;
	if (peer.kind == RelayHandshakeMessage::CANCEL) { valid_ = false; return true; }
	// Early readiness cannot select the local scene checkpoint. Retransmission
	// delivers it again once this peer has held and measured its own scene.
	if (!held_ || !agreement_) return false;
	if (peer.checkpointDigest != plan_.checkpointDigest) { valid_ = false; return true; }
	peerReadySeen_ = true;
	return agreement_->Receive(bytes, size);
}
bool RelayStartup::ConfigAtHold(uint32_t sequence, uint64_t nowMs, Config *out) {
	if (!out || !Alive(nowMs) || !held_ || !agreement_ || !agreement_->Ready() || sequence != plan_.firstSequence) return false;
	// Delay plus prediction stays within the 8-update native remote lag budget.
	*out = Config{"ULUS10466", plan_.firstSequence, local_.slot, std::max(1, std::min(6, 8 - plan_.delayFrames)), plan_.delayFrames}; return true;
}
bool RelayStartup::CancelPacket(RelayHandshakeMessage::Packet *out) const {
	return offersMatched_ && Message(RelayHandshakeMessage::CANCEL).Encode(out);
}

bool DelayStartPlan::operator==(const DelayStartPlan &other) const {
	return session == other.session && roundEpoch == other.roundEpoch && firstSequence == other.firstSequence &&
		profileDigest == other.profileDigest && checkpointDigest == other.checkpointDigest && delayFrames == other.delayFrames;
}

DelayStartAgreement::DelayStartAgreement(const DelayStartPlan &plan, int localSlot, uint64_t nowMs, uint64_t timeoutMs)
	: plan_(plan), localSlot_(localSlot), lastMs_(nowMs) {
	valid_ = ValidDelayPlan(plan) && (localSlot == 1 || localSlot == 2) && timeoutMs > 0 && timeoutMs <= 30000 &&
		nowMs <= (std::numeric_limits<uint64_t>::max)() - timeoutMs;
	if (valid_) deadlineMs_ = nowMs + timeoutMs;
}

bool DelayStartAgreement::Alive(uint64_t nowMs) {
	if (!valid_ || nowMs < lastMs_ || nowMs >= deadlineMs_) {
		Cancel();
		return false;
	}
	lastMs_ = nowMs;
	return true;
}

bool DelayStartAgreement::HoldLocal(uint32_t sequence, uint64_t nowMs) {
	if (!Alive(nowMs)) return false;
	if (sequence != plan_.firstSequence) { Cancel(); return false; }
	held_ = true;
	return true;
}

bool DelayStartAgreement::LocalReady(uint64_t nowMs, DelayStartPlan *out) {
	if (!Alive(nowMs) || !held_ || !out) return false;
	*out = plan_;
	published_ = true;
	return true;
}

bool DelayStartAgreement::ReceiveReady(int peerSlot, const DelayStartPlan &plan, uint64_t nowMs) {
	if (!Alive(nowMs)) return false;
	if (peerSlot != 3 - localSlot_ || !(plan == plan_)) { Cancel(); return false; }
	peerReady_ = true;
	return true;
}

bool DelayStartAgreement::LocalReadyPacket(uint64_t nowMs, DelayReadyMessage::Packet *out) {
	if (!out) return false;
	DelayReadyMessage message;
	message.slot = localSlot_;
	return LocalReady(nowMs, &message.plan) && message.Encode(out);
}

bool DelayStartAgreement::ReceiveReadyPacket(const uint8_t *bytes, size_t size, uint64_t nowMs) {
	DelayReadyMessage message;
	if (!DelayReadyMessage::Decode(bytes, size, &message)) { Cancel(); return false; }
	return ReceiveReady(message.slot, message.plan, nowMs);
}

bool DelayStartAgreement::TakeConfig(uint64_t nowMs, Config *out) {
	if (!Alive(nowMs) || !held_ || !published_ || !peerReady_ || !out) return false;
	*out = Config{"ULUS10466", plan_.firstSequence, localSlot_, 6, plan_.delayFrames};
	Cancel();
	return true;
}

void DelayStartAgreement::Cancel() {
	valid_ = held_ = peerReady_ = published_ = false;
}

struct DelayLoopbackChannel::Impl {
	SOCKET socket = INVALID_SOCKET;
	uint16_t port = 0;
	uint16_t peer = 0;
	std::thread::id owner = std::this_thread::get_id();
	~Impl() { if (socket != INVALID_SOCKET) closesocket(socket); }
	bool Owned() const { return Core_IsCPUOwnerThread(owner); }
};

DelayLoopbackChannel::DelayLoopbackChannel() : impl_(std::make_unique<Impl>()) {}
DelayLoopbackChannel::~DelayLoopbackChannel() = default;

void DelayLoopbackChannel::Close() {
	if (!impl_->Owned()) return;
	if (impl_->socket != INVALID_SOCKET) closesocket(impl_->socket);
	impl_->socket = INVALID_SOCKET; impl_->port = impl_->peer = 0;
}

bool DelayLoopbackChannel::Open() {
	auto &s = *impl_;
	if (!s.Owned() || s.socket != INVALID_SOCKET) return false;
	s.socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s.socket == INVALID_SOCKET) return false;
#if PPSSPP_PLATFORM(WINDOWS)
	u_long mode = 1;
	const bool nonblocking = ioctlsocket(s.socket, FIONBIO, &mode) == 0;
#else
	const int flags = fcntl(s.socket, F_GETFL, 0);
	const bool nonblocking = flags >= 0 && fcntl(s.socket, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(address);
	if (!nonblocking || bind(s.socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0 ||
		getsockname(s.socket, reinterpret_cast<sockaddr *>(&address), &length) != 0 || length != sizeof(address)) {
		Close(); return false;
	}
	s.port = ntohs(address.sin_port);
	return s.port != 0;
}

uint16_t DelayLoopbackChannel::Port() const { return impl_->Owned() ? impl_->port : 0; }

bool DelayLoopbackChannel::BindPeer(uint16_t port) {
	auto &s = *impl_;
	if (!s.Owned() || !s.port || !port || port == s.port || s.peer) return false;
	s.peer = port;
	return true;
}

bool DelayLoopbackChannel::Send(const DelayReadyMessage::Packet &packet) {
	auto &s = *impl_;
	DelayReadyMessage message;
	if (!s.Owned() || !s.port || !s.peer || !DelayReadyMessage::Decode(packet.data(), packet.size(), &message)) return false;
	sockaddr_in address{};
	address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = htons(s.peer);
	return sendto(s.socket, reinterpret_cast<const char *>(packet.data()), (int)packet.size(), MSG_NOSIGNAL,
		reinterpret_cast<sockaddr *>(&address), sizeof(address)) == (int)packet.size();
}

DelayLoopbackChannel::ReceiveResult DelayLoopbackChannel::Receive(DelayReadyMessage::Packet *out) {
	auto &s = *impl_;
	if (!s.Owned() || !s.port || !s.peer || !out) return ReceiveResult::Failed;
	for (int budget = 0; budget < 16; ++budget) {
		std::array<uint8_t, DelayReadyMessage::BYTES + 1> bytes{};
		sockaddr_in source{};
		socklen_t length = sizeof(source);
		const int count = recvfrom(s.socket, reinterpret_cast<char *>(bytes.data()), (int)bytes.size(), MSG_NOSIGNAL,
			reinterpret_cast<sockaddr *>(&source), &length);
		if (count == SOCKET_ERROR) {
			const int error = socket_errno;
			if (error == EAGAIN || error == EWOULDBLOCK) return ReceiveResult::Empty;
#if PPSSPP_PLATFORM(WINDOWS)
			if (error == WSAEMSGSIZE) continue;  // Oversize datagram was discarded.
#endif
			return ReceiveResult::Failed;
		}
		if (length != sizeof(source) || source.sin_family != AF_INET || source.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
			ntohs(source.sin_port) != s.peer || count != DelayReadyMessage::BYTES) continue;
		// Preserve a bound sender's malformed payload for the gate to reject.
		std::copy_n(bytes.begin(), out->size(), out->begin());
		return ReceiveResult::Received;
	}
	return ReceiveResult::Empty;
}

bool DelayLoopbackChannel::SendCompletion(const DelayCompletionMessage::Packet &packet) {
	auto &s = *impl_;
	DelayCompletionMessage message;
	if (!s.Owned() || !s.port || !s.peer || !DelayCompletionMessage::Decode(packet.data(), packet.size(), &message)) return false;
	sockaddr_in address{};
	address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK); address.sin_port = htons(s.peer);
	return sendto(s.socket, reinterpret_cast<const char *>(packet.data()), (int)packet.size(), MSG_NOSIGNAL,
		reinterpret_cast<sockaddr *>(&address), sizeof(address)) == (int)packet.size();
}

DelayLoopbackChannel::ReceiveResult DelayLoopbackChannel::ReceiveCompletion(DelayCompletionMessage::Packet *out) {
	auto &s = *impl_;
	if (!s.Owned() || !s.port || !s.peer || !out) return ReceiveResult::Failed;
	for (int budget = 0; budget < 16; ++budget) {
		std::array<uint8_t, DelayCompletionMessage::BYTES + 1> bytes{};
		sockaddr_in source{};
		socklen_t length = sizeof(source);
		const int count = recvfrom(s.socket, reinterpret_cast<char *>(bytes.data()), (int)bytes.size(), MSG_NOSIGNAL,
			reinterpret_cast<sockaddr *>(&source), &length);
		if (count == SOCKET_ERROR) {
			const int error = socket_errno;
			if (error == EAGAIN || error == EWOULDBLOCK) return ReceiveResult::Empty;
#if PPSSPP_PLATFORM(WINDOWS)
			if (error == WSAEMSGSIZE) continue;
#endif
			return ReceiveResult::Failed;
		}
		if (length != sizeof(source) || source.sin_family != AF_INET || source.sin_addr.s_addr != htonl(INADDR_LOOPBACK) ||
			ntohs(source.sin_port) != s.peer || count != DelayCompletionMessage::BYTES) continue;
		std::copy_n(bytes.begin(), out->size(), out->begin());
		return ReceiveResult::Received;
	}
	return ReceiveResult::Empty;
}

struct Session::Impl {
	struct Saved {
		Impl *owner;
		std::vector<uint8_t> bytes;
	};
	static thread_local Impl *active;
	struct Scope {
		Impl *previous;
		explicit Scope(Impl *self) : previous(active) { active = self; }
		~Scope() { active = previous; }
	};
	struct Call {
		Impl *self;
		explicit Call(Impl *s) : self(s) { self->busy = true; }
		~Call() { self->busy = false; }
	};

	Config config;
	Callbacks callbacks;
	Stats stats;
	std::string error;
	std::thread::id thread = std::this_thread::get_id();
	bool busy = false;
	enum class Mode { None, Synchronous, Deferred } mode = Mode::None;
	bool framePending = false;
	bool retirementChecked = false;
	bool nativeDelaySeeded = false;
	uint64_t nextFrameID = 0;
	PreparedFrame pending;
	int correctionEnd = -1;
	int correctionDepth = 0, correctionLateFrames = 0;
	int nextRemote = 0;
	std::map<int, Record> remote;
	PpssppGGPO::UdpMsg::connect_status connected[2]{};
	std::unique_ptr<PpssppGGPO::Sync> sync;

	Impl(const Config &c, Callbacks cb) : config(c), callbacks(std::move(cb)) {
		stats.localDelayFrames = c.localDelayFrames;
		// DR requires a distinct native input/state profile. Do not enable it by
		// treating Tekken 6's records as interchangeable with DR's.
		if (c.discID != "ULUS10466" || c.localSlot < 1 || c.localSlot > 2 ||
			c.predictionFrames < 0 || c.predictionFrames > 8 ||
			c.localDelayFrames < 0 || c.localDelayFrames > (c.nativeSampleLead ? MAX_RELAY_DELAY_FRAMES : 8) ||
			c.nativeSampleLead < 0 || c.nativeSampleLead > 8 || (c.nativeSampleLead && c.localDelayFrames < 1) ||
			(c.checkpointInterval != 1 && c.checkpointInterval != 2 && c.checkpointInterval != 4) ||
			!callbacks.save || !callbacks.load) {
			Fail("Unsupported profile, invalid configuration, or missing callbacks");
			return;
		}
		Scope scope(this);
		try {
			sync = std::make_unique<PpssppGGPO::Sync>(connected);
			PpssppGGPO::Sync::Config cfg{};
			cfg.num_players = 2;
			cfg.input_size = int(Record{}.size());
			// GGPO's native barrier includes the last confirmed frame. Our own
			// barrier below counts only missing frames and permits at most eight.
			cfg.num_prediction_frames = std::max(2, c.predictionFrames + 1);
			cfg.predictor = {ObserveInput, PredictInput};
			cfg.callbacks.save_game_state = Save;
			cfg.callbacks.load_game_state = Load;
			cfg.callbacks.free_buffer = Free;
			cfg.callbacks.advance_frame = Replay;
			sync->Init(cfg);
			if (!sync->SetCheckpointInterval(c.checkpointInterval)) {
				Fail("GGPO checkpoint interval could not be configured before activity");
				return;
			}
			if (!sync->SetCheckpointCapacity(c.checkpointCapacity)) {
				Fail("GGPO checkpoint ring is too small for its prediction window or cannot be configured");
				return;
			}
			if (!sync->SetDemandCheckpoints(c.demandCheckpoints)) {
				Fail("GGPO demand checkpoints could not be configured before activity");
				return;
			}
			if (!sync->SetConfirmedReplayCheckpointPruning(c.pruneConfirmedReplayCheckpoints)) {
				Fail("GGPO confirmed replay checkpoint pruning requires fresh demand mode");
				return;
			}
			if (c.replayCheckpointInterval != 0 && c.replayCheckpointInterval != c.checkpointInterval &&
				!sync->SetReplayCheckpointInterval(c.replayCheckpointInterval)) {
				Fail("GGPO replay checkpoint spacing requires fresh demand mode and 2 or 4 frames");
				return;
			}
			sync->SetFrameDelay(c.localSlot - 1, c.localDelayFrames - (c.nativeSampleLead ? 1 : 0));
		} catch (const std::exception &e) {
			Fail(e.what());
		}
	}

	~Impl() {
		Scope scope(this);
		sync.reset();  // Free retained states while callback owner still exists.
	}

	void Fail(const std::string &message) {
		if (!stats.faulted) error = message;
		stats.faulted = true;
	}
	bool Enter() {
		if (!Core_IsCPUOwnerThread(thread) || busy) {
			// The API requires one owning thread; even getters are not concurrent.
			Fail("GGPO session used from the wrong thread or reentered from a callback");
		}
		return !stats.faulted;
	}

	bool SelectMode(Mode selected) {
		if ((mode != Mode::None && mode != selected) || (selected == Mode::Synchronous && !callbacks.advance)) {
			Fail("GGPO execution APIs cannot be mixed and synchronous execution requires advance");
			return false;
		}
		mode = selected;
		return true;
	}

	// Held directions/buttons and auxiliary stay as they are; the repeat bits follow
	// the game's own timers. A wrong guess is still corrected by the real input.
	static_assert(Tekken6Rollback::HoldRepeat::STATE_BYTES == PpssppGGPO::InputPredictor::STATE_SIZE);
	static void ObserveInput(unsigned char *state, const char *data, int size) {
		ASSERT(size == 76);
		Tekken6Rollback::HoldRepeat::Observe(state, reinterpret_cast<const uint8_t *>(data));
	}
	static void PredictInput(unsigned char *state, char *data, int size) {
		ASSERT(size == 76);
		Tekken6Rollback::HoldRepeat::Predict(state, reinterpret_cast<uint8_t *>(data));
	}

	static bool __cdecl Save(unsigned char **buffer, int *length, int *checksum, int frame) {
		Impl *self = active;
		if (!self || self->stats.faulted) return false;
		try {
			auto state = std::make_unique<Saved>();
			state->owner = self;
			if (!self->callbacks.save(frame, state->bytes) || state->bytes.empty()) {
				// A provider must clean up a failed capture itself.
				self->Fail("GGPO snapshot capture failed");
				return false;
			}
			// GGPO Sync only retains/passes the pointer; it never copies the token.
			*length = sizeof(Saved);
			*checksum = 0;  // Opaque handles are not gameplay desync checksums.
			*buffer = reinterpret_cast<unsigned char *>(state.release());
			++self->stats.saves;
			return true;
		} catch (...) { self->Fail("GGPO snapshot capture threw an exception"); return false; }
	}
	static bool __cdecl Load(unsigned char *buffer, int length) {
		Impl *self = active;
		if (!self || self->stats.faulted || !buffer || length != sizeof(Saved)) return false;
		try {
			const Saved *state = reinterpret_cast<Saved *>(buffer);
			if (state->owner != self || !self->callbacks.load(state->bytes)) {
				self->Fail("GGPO snapshot restoration failed");
				return false;
			}
			++self->stats.loads;
			return true;
		} catch (...) { self->Fail("GGPO snapshot restoration threw an exception"); return false; }
	}
	static void __cdecl Free(void *buffer) {
		std::unique_ptr<Saved> state(reinterpret_cast<Saved *>(buffer));
		if (!state) return;
		// No exception may escape Sync's destructor.
		try {
			if (state->owner->callbacks.release) state->owner->callbacks.release(state->bytes);
		} catch (...) { state->owner->Fail("GGPO snapshot release threw an exception"); }
	}
	bool Advance(bool replay) {
		Inputs inputs{};
		sync->SynchronizeInputs(inputs.data(), sizeof(inputs));
		if (stats.faulted || !callbacks.advance(inputs, replay)) {
			Fail("GGPO game update failed");
			return false;
		}
		retirementChecked = false;
		sync->IncrementFrame();
		stats.skippedReplayCheckpoints = sync->GetSkippedReplayCheckpoints();
		if (stats.faulted) return false;
		stats.frame = sync->GetFrameCount();
		if (replay) ++stats.replayedFrames;
		return true;
	}
	static bool __cdecl Replay(int) { return active && active->Advance(true); }

	bool CorrectInternal() {
		const uint64_t before = stats.replayedFrames;
		// Correct BEFORE discarding confirmed inputs: they are needed for replay.
		sync->CheckSimulation(0);
		if (stats.faulted) return false;
		if (stats.replayedFrames != before) {
			stats.lastCorrectionFrames = int(stats.replayedFrames - before);
			++stats.corrections;
		}
		ConfirmInputs();
		retirementChecked = !stats.faulted;
		return !stats.faulted;
	}

	void FlushRemote() {
		// GGPO cannot GetInput after a newly discovered prediction error. Keep
		// arrivals outside its queues until the current deferred catch-up ends.
		while (correctionEnd < 0) {
			auto next = remote.find(nextRemote);
			if (next == remote.end()) break;
			PpssppGGPO::GameInput input;
			input.init(nextRemote, reinterpret_cast<char *>(next->second.data()), 76);
			sync->AddRemoteInput(2 - config.localSlot, input);
			++nextRemote;
		}
	}

	void ConfirmInputs() {
		const int confirmed = std::min(nextRemote - 1, stats.frame - 1);
		if (confirmed > stats.confirmedFrame) {
			sync->SetLastConfirmedFrame(confirmed);
			stats.confirmedFrame = confirmed;
			if (config.demandCheckpoints && confirmed == stats.frame - 1 && callbacks.confirmed && !callbacks.confirmed())
				Fail("Confirmed checkpoint effects could not be retired");
		}
		// Keep enough confirmed history to recognize retransmitted duplicates.
		while (!remote.empty() && remote.begin()->first < stats.frame - 8) remote.erase(remote.begin());
	}
};

thread_local Session::Impl *Session::Impl::active = nullptr;

Session::Session(const Config &c, Callbacks cb) : impl_(new Impl(c, std::move(cb))) {}
Session::~Session() = default;
bool Session::CanRetire() const {
	const auto &s = *impl_;
	return Core_IsCPUOwnerThread(s.thread) && !s.busy && !s.stats.faulted && s.retirementChecked &&
		!s.framePending && s.correctionEnd < 0 && s.stats.confirmedFrame == s.stats.frame - 1;
}
bool Session::PredictionCheckpointNeeded() const {
	const auto &s = *impl_;
	return Core_IsCPUOwnerThread(s.thread) && !s.busy && !s.stats.faulted && !s.framePending &&
		s.correctionEnd < 0 && s.sync &&
		(s.stats.frame < s.nextRemote || s.stats.frame - s.nextRemote < s.config.predictionFrames) &&
		s.sync->NeedsPredictionCheckpoint(s.config.localSlot - 1);
}
int Session::PredictionLead() const {
	const auto &s = *impl_;
	if (!Core_IsCPUOwnerThread(s.thread) || s.busy || s.stats.faulted || s.correctionEnd >= 0 || !s.sync) return -1;
	// Received but not yet handed to GGPO (FlushRemote runs on the next prepare).
	int next = s.nextRemote;
	while (s.remote.count(next)) ++next;
	return std::max(0, s.stats.frame - next);
}
int Session::PredictionFrames() const { return impl_->config.predictionFrames; }
const Stats &Session::GetStats() const { return impl_->stats; }
const std::string &Session::Error() const { return impl_->error; }

ReceiveResult Session::Receive(uint32_t sequence, const Record &confirmed) {
	auto &s = *impl_;
	if (!s.Enter()) return ReceiveResult::Faulted;
	Impl::Call call(&s);
	Tekken6Rollback::Input decoded;
	if (!Tekken6Rollback::Input::FromNormalized(confirmed.data(), confirmed.size(), &decoded)) return ReceiveResult::Invalid;
	const uint32_t relative = sequence - s.config.firstSequence;
	if (relative > uint32_t(INT_MAX - 128)) return ReceiveResult::OutOfWindow;
	const int frame = int(relative);
	if (frame < s.stats.frame - 8 || frame > s.stats.frame + 64) return ReceiveResult::OutOfWindow;
	auto previous = s.remote.find(frame);
	if (previous != s.remote.end()) {
		if (previous->second == confirmed) return ReceiveResult::Duplicate;
		s.Fail("Conflicting confirmed remote input");
		return ReceiveResult::Faulted;
	}
	if (frame < s.nextRemote) return ReceiveResult::OutOfWindow;
	Impl::Scope scope(&s);
	try {
		s.retirementChecked = false;
		s.remote.emplace(frame, confirmed);
		s.FlushRemote();
		if (s.correctionEnd < 0 && s.stats.frame > 0) {
			const int late = s.stats.frame - frame;
			++s.stats.arrivalLate[Stats::LateBucket(late)];
			s.stats.arrivalLateSum += late;
			++s.stats.arrivals;
		}
		return ReceiveResult::Accepted;
	} catch (const std::exception &e) { s.Fail(e.what()); return ReceiveResult::Faulted; }
	catch (...) { s.Fail("GGPO receive failed"); return ReceiveResult::Faulted; }
}

bool Session::SeedNativeDelay() {
	auto &s = *impl_;
	if (!s.Enter() || s.nativeDelaySeeded || s.mode != Impl::Mode::None || !s.remote.empty() || s.stats.frame != 0)
		return false;
	for (int frame = 0; frame < s.config.localDelayFrames - (s.config.nativeSampleLead ? 1 : 0); ++frame) {
		if (Receive(s.config.firstSequence + frame, Record{}) != ReceiveResult::Accepted) return false;
	}
	s.nativeDelaySeeded = true;
	return true;
}

ReceiveResult Session::ReceiveNativeSample(uint32_t sequence, const Record &confirmed) {
	auto &s = *impl_;
	if (!s.Enter()) return ReceiveResult::Faulted;
	if (s.config.localDelayFrames && !s.nativeDelaySeeded) return ReceiveResult::Invalid;
	// Check the original native sequence before adding delay. Otherwise the
	// last pre-origin sample could alias the agreed neutral startup frame.
	const uint32_t relative = sequence - s.config.firstSequence;
	if (relative > uint32_t(INT_MAX - 128 - s.config.localDelayFrames)) return ReceiveResult::OutOfWindow;
	// With a sample lead, records sampled before the origin are applied by neither side.
	if (s.config.nativeSampleLead && relative < uint32_t(s.config.nativeSampleLead - 1)) return ReceiveResult::OutOfWindow;
	return Receive(sequence + s.config.localDelayFrames - s.config.nativeSampleLead, confirmed);
}

PacketReceiveResult Session::ReceiveNativePacket(const uint8_t *packet, size_t bytes, uint8_t expectedTag,
	PacketReceiveStats *counts) {
	return ReceivePacket(packet, bytes, expectedTag, counts, false);
}

PacketReceiveResult Session::ReceiveNativeSamplePacket(const uint8_t *packet, size_t bytes, uint8_t expectedTag,
	PacketReceiveStats *counts) {
	return ReceivePacket(packet, bytes, expectedTag, counts, true);
}

PacketReceiveResult Session::ReceivePacket(const uint8_t *packet, size_t bytes, uint8_t expectedTag,
	PacketReceiveStats *counts, bool nativeSamples) {
	auto &s = *impl_;
	if (!s.Enter()) return PacketReceiveResult::Faulted;
	if (nativeSamples && s.config.localDelayFrames && !s.nativeDelaySeeded) return PacketReceiveResult::Invalid;
	try {
		Tekken6Rollback::WirePacket wire;
		if (!Tekken6Rollback::WirePacket::Decode(packet, bytes, &wire)) return PacketReceiveResult::Invalid;
		// Copy and validate the complete datagram first. A malformed later batch
		// must not install an earlier prefix as confirmed input.
		std::vector<Tekken6Rollback::Batch> batches;
		batches.reserve(wire.count);
		for (size_t i = 0; i < wire.count; ++i) {
			const auto &message = wire.messages[i];
			if (message.type != 5) continue;
			Tekken6Rollback::Batch batch;
			if (!Tekken6Rollback::Batch::Decode(packet + message.bodyOffset, message.bodyBytes, &batch))
				return PacketReceiveResult::Invalid;
			if (batch.tag != expectedTag) return PacketReceiveResult::WrongTag;
			batches.push_back(batch);
		}
		PacketReceiveStats result;
		bool hasInputs = false;
		for (const auto &batch : batches) {
			for (uint32_t i = 0; i < batch.count; ++i) {
				hasInputs = true;
				Record input;
				if (!batch.inputs[i].ToNormalized(input.data(), input.size())) return PacketReceiveResult::Invalid;
				switch (nativeSamples ? ReceiveNativeSample(batch.sequence + i, input) : Receive(batch.sequence + i, input)) {
				case ReceiveResult::Accepted: ++result.accepted; break;
				case ReceiveResult::Duplicate: ++result.duplicates; break;
				case ReceiveResult::OutOfWindow: ++result.outsideWindow; break;
				case ReceiveResult::Faulted: return PacketReceiveResult::Faulted;
				case ReceiveResult::Invalid: return PacketReceiveResult::Invalid;
				}
			}
		}
		if (counts) *counts = result;
		return hasInputs ? PacketReceiveResult::Processed : PacketReceiveResult::NoInputs;
	} catch (const std::exception &e) { s.Fail(e.what()); return PacketReceiveResult::Faulted; }
	catch (...) { s.Fail("Native GGPO packet receive failed"); return PacketReceiveResult::Faulted; }
}

bool Session::Correct() {
	auto &s = *impl_;
	if (!s.Enter() || !s.SelectMode(Impl::Mode::Synchronous)) return false;
	Impl::Call call(&s);
	Impl::Scope scope(&s);
	try { return s.CorrectInternal(); }
	catch (const std::exception &e) { s.Fail(e.what()); return false; }
	catch (...) { s.Fail("GGPO correction callback failed"); return false; }
}

StepResult Session::Step(const Record &local) {
	auto &s = *impl_;
	if (!s.Enter() || !s.SelectMode(Impl::Mode::Synchronous)) return StepResult::Faulted;
	Impl::Call call(&s);
	Impl::Scope scope(&s);
	try {
		if (!s.CorrectInternal()) return StepResult::Faulted;
		if (s.stats.frame >= INT_MAX - 128) {
			s.Fail("GGPO frame counter exhausted; start a new session");
			return StepResult::Faulted;
		}
		if (s.stats.frame >= s.nextRemote && s.stats.frame - s.nextRemote >= s.config.predictionFrames) return StepResult::Waiting;
		PpssppGGPO::GameInput input;
		input.init(s.stats.frame, const_cast<char *>(reinterpret_cast<const char *>(local.data())), 76);
		if (!s.sync->AddLocalInput(s.config.localSlot - 1, input)) return StepResult::Waiting;
		return s.Advance(false) ? StepResult::Advanced : StepResult::Faulted;
	} catch (const std::exception &e) { s.Fail(e.what()); return StepResult::Faulted; }
	catch (...) { s.Fail("GGPO update callback failed"); return StepResult::Faulted; }
}
bool Session::CorrectionPending() {
	auto &s = *impl_;
	if (!s.Enter() || !s.SelectMode(Impl::Mode::Deferred)) return false;
	Impl::Call call(&s);
	Impl::Scope scope(&s);
	try { return !s.framePending && s.correctionEnd < 0 && s.sync->HasPendingDeferredRollback(); }
	catch (...) { s.Fail("GGPO correction preflight failed"); return false; }
}

PrepareResult Session::PrepareFrame(const Record *local, PreparedFrame *out) {
	auto &s = *impl_;
	if (!s.Enter() || !s.SelectMode(Impl::Mode::Deferred)) return PrepareResult::Faulted;
	Impl::Call call(&s);
	Impl::Scope scope(&s);
	try {
		if (!out || s.framePending || s.nextFrameID == UINT64_MAX) {
			s.Fail("GGPO frame preparation requires an output and no uncommitted frame");
			return PrepareResult::Faulted;
		}
		if (s.correctionEnd < 0) {
			s.FlushRemote();
			int firstWrong = -1;
			const bool wrongGuess = s.sync->FirstWrongFrame(&firstWrong);
			if (s.sync->BeginDeferredRollback(&s.correctionEnd)) {
				s.stats.frame = s.sync->GetFrameCount();
				s.correctionDepth = s.correctionEnd - s.stats.frame;
				s.correctionLateFrames = s.correctionDepth;
				if (wrongGuess && firstWrong >= s.stats.frame) {
					s.correctionLateFrames = s.correctionEnd - firstWrong;
					++s.stats.correctionLate[Stats::LateBucket(s.correctionEnd - firstWrong)];
					++s.stats.correctionRootGap[Stats::LateBucket(firstWrong - s.stats.frame)];
				}
			} else {
				s.ConfirmInputs();
				if (s.stats.faulted) return PrepareResult::Faulted;
				s.retirementChecked = !s.stats.faulted;
			}
		}
		const bool replay = s.correctionEnd >= 0;
		if (!replay) {
			if (!local) return PrepareResult::Idle;
			if (s.stats.frame >= INT_MAX - 128) {
				s.Fail("GGPO frame counter exhausted; start a new session");
				return PrepareResult::Faulted;
			}
			if (s.stats.frame >= s.nextRemote && s.stats.frame - s.nextRemote >= s.config.predictionFrames)
				return PrepareResult::Waiting;
			PpssppGGPO::GameInput input;
			input.init(s.stats.frame, const_cast<char *>(reinterpret_cast<const char *>(local->data())), 76);
			if (!s.sync->AddLocalInput(s.config.localSlot - 1, input)) return PrepareResult::Waiting;
		}
		PreparedFrame frame;
		frame.id = ++s.nextFrameID;
		frame.frame = s.stats.frame;
		frame.replay = replay;
		s.sync->SynchronizeInputs(frame.inputs.data(), sizeof(frame.inputs));
		if (s.stats.faulted) return PrepareResult::Faulted;
		s.retirementChecked = false;
		s.pending = frame;
		s.framePending = true;
		*out = frame;
		return PrepareResult::Ready;
	} catch (const std::exception &e) { s.Fail(e.what()); return PrepareResult::Faulted; }
	catch (...) { s.Fail("GGPO frame preparation failed"); return PrepareResult::Faulted; }
}

bool Session::CommitFrame(uint64_t id) {
	auto &s = *impl_;
	if (!s.Enter() || !s.SelectMode(Impl::Mode::Deferred)) return false;
	Impl::Call call(&s);
	Impl::Scope scope(&s);
	try {
		if (!s.framePending || id != s.pending.id || s.sync->GetFrameCount() != s.pending.frame) {
			s.Fail("GGPO frame commit does not match its prepared frame");
			return false;
		}
		s.framePending = false;
		s.retirementChecked = false;
		s.sync->IncrementFrame();
		s.stats.skippedReplayCheckpoints = s.sync->GetSkippedReplayCheckpoints();
		if (s.stats.faulted) return false;
		s.stats.frame = s.sync->GetFrameCount();
		if (s.pending.replay) {
			++s.stats.replayedFrames;
			if (s.stats.frame == s.correctionEnd) {
				s.sync->EndDeferredRollback(s.correctionEnd);
				s.correctionEnd = -1;
				s.stats.lastCorrectionFrames = s.correctionDepth;
				s.stats.lastCorrectionLate = s.correctionLateFrames;
				++s.stats.corrections;
			}
		}
		// A newly received confirmation can invalidate this frame or a replayed
		// prefix. Retire queues only after the next consistency check succeeds.
		return true;
	} catch (const std::exception &e) { s.Fail(e.what()); return false; }
	catch (...) { s.Fail("GGPO frame commit failed"); return false; }
}
}  // namespace GGPORollback
