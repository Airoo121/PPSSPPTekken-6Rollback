#pragma once

// v0.8: Tekken 6-only two-channel Network Chat (LOBBY | GLOBAL).
//
// GLOBAL is the Ad Hoc server's own chat. The server already sends it only to
// players of the same game in the same Ad Hoc group, and Tekken 6 players share
// the group BTLLOBBY, so GLOBAL reuses it unchanged and is only offered while
// this player is in BTLLOBBY.
//
// LOBBY is a private chat with the one opponent this game is in a room or match
// with. Tekken 6 has no room identifier we can read, so a room is the confirmed
// two-player session: exactly one peer that this game exchanges direct
// (unicast) datagrams with, continuously, in both directions. Both apps must
// confirm each other (a nonce handshake) before anything is shown, and every
// message carries both room nonces, so an old room's messages or a different
// player's are rejected. LOBBY datagrams travel in the game's own relay session
// (the relay delivers each one only to the addressed MAC) as T6RC datagrams with
// their own version word: every build since v0.5 lifts T6RC out before the game
// can see it, and older builds reject this version. Gameplay packets are never
// changed.
//
// Pure logic only (no emulator globals), so unit tests can drive it.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace Tekken6Chat {

using MAC = std::array<uint8_t, 6>;

// Tekken 6 releases: redump.csv (ULUS-10466, ULES-01376, ULJS 19054, ULKS 46235,
// ULAS 42214) plus the IDs PPSSPP's compat.ini lists under "# Tekken 6".
inline bool IsTekken6DiscID(std::string_view id) {
	static const char *const ids[] = {
		"ULUS10466", "ULES01376", "ULJS00224", "ULJS19054", "ULAS42214", "ULKS46235", "NPUH10047", "NPJH50184",
	};
	for (const char *known : ids) {
		if (id == known) return true;
	}
	return false;
}

// Ad Hoc group names are 8 bytes, not NUL-terminated when all 8 are used.
constexpr const char *GLOBAL_GROUP = "BTLLOBBY";
inline bool IsGlobalGroup(const uint8_t *name, size_t size) {
	return name && size >= 8 && memcmp(name, GLOBAL_GROUP, 8) == 0;
}

// Tekken 6 rooms are their own Ad Hoc groups (seen live: room "PIWKYY48" with
// 2 players next to BTLLOBBY with 14). Any group other than BTLLOBBY is the
// current room, and the server already delivers its chat to that room's
// players only: that is LOBBY.
inline bool IsRoomGroup(const uint8_t *name, size_t size) {
	return name && size >= 8 && name[0] != 0 && !IsGlobalGroup(name, size);
}

// GLOBAL bridge: while this player is in another Tekken lobby group (e.g. one
// of the numbered lobbies), a second, chat-only server connection sits in
// BTLLOBBY. It needs its own MAC (the server rejects duplicates): a fixed
// marker in bytes 1-3 (byte 0 is ignored by MAC matching) plus a hash of the
// player's MAC. v0.8 apps keep these out of the game's player list.
inline bool IsBridgeMAC(const uint8_t *mac) {
	return mac && mac[1] == 'T' && mac[2] == '6' && mac[3] == 'G';
}
inline std::array<uint8_t, 6> BridgeMAC(const uint8_t *real) {
	uint32_t hash = 2166136261u;
	for (int i = 0; i < 6; ++i) hash = (hash ^ real[i]) * 16777619u;
	return {{0x02, 'T', '6', 'G', (uint8_t)(hash & 0xFF), (uint8_t)((hash >> 8) & 0xFF)}};
}

// The same server line can arrive twice (current lobby + BTLLOBBY bridge).
class RecentLines {
public:
	static constexpr double WINDOW_SECONDS = 3.0;
	bool Seen(const std::string &line, double now) {
		while (!lines_.empty() && now - lines_.front().second > WINDOW_SECONDS) lines_.pop_front();
		for (const auto &entry : lines_) {
			if (entry.first == line) return true;
		}
		lines_.emplace_back(line, now);
		if (lines_.size() > 64) lines_.pop_front();
		return false;
	}

private:
	std::deque<std::pair<std::string, double>> lines_;
};

constexpr size_t MAX_TEXT_BYTES = 60;  // Same limit as the server chat.
constexpr size_t MAX_NAME_BYTES = 32;

// Valid UTF-8 only, no control characters, at most maxBytes (never cut inside a
// character), surrounding spaces removed.
inline std::string Sanitize(std::string_view in, size_t maxBytes) {
	std::string out;
	for (size_t i = 0; i < in.size();) {
		const uint8_t c = (uint8_t)in[i];
		const size_t length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
		bool valid = length != 0 && i + length <= in.size();
		for (size_t k = 1; valid && k < length; ++k) valid = ((uint8_t)in[i + k] >> 6) == 2;
		if (!valid) { ++i; continue; }
		if (length == 1 && (c < 0x20 || c == 0x7F)) {
			if (c == '\t' && out.size() < maxBytes) out.push_back(' ');
			++i;
			continue;
		}
		if (out.size() + length > maxBytes) break;
		out.append(in.data() + i, length);
		i += length;
	}
	const size_t first = out.find_first_not_of(' ');
	if (first == std::string::npos) return {};
	return out.substr(first, out.find_last_not_of(' ') - first + 1);
}

// The first 8 bytes of a nickname, as the server chat shows them.
inline std::string ShortName(std::string_view name) {
	std::string clean = Sanitize(name, MAX_NAME_BYTES);
	if (clean.size() <= 8) return clean;
	size_t cut = 8;
	while (cut > 0 && ((uint8_t)clean[cut] >> 6) == 2) --cut;  // Do not split a character.
	return clean.substr(0, cut);
}

// At most maxEvents per window, and at least minGap seconds apart.
class RateLimiter {
public:
	RateLimiter(int maxEvents, double window, double minGap) : maxEvents_(maxEvents), window_(window), minGap_(minGap) {}
	bool Allow(double now) {
		while (!times_.empty() && now - times_.front() >= window_) times_.pop_front();
		if (!times_.empty() && now - times_.back() < minGap_) return false;
		if ((int)times_.size() >= maxEvents_) return false;
		times_.push_back(now);
		return true;
	}
	void Reset() { times_.clear(); }

private:
	int maxEvents_;
	double window_, minGap_;
	std::deque<double> times_;
};

// Finds the current room partner from the game's own unicast traffic.
class RoomTracker {
public:
	static constexpr double ACTIVE_SECONDS = 3.0;   // Both directions seen this recently...
	static constexpr double CONFIRM_SECONDS = 1.5;  // ...without a gap, for at least this long...
	static constexpr size_t MIN_EACH_WAY = 3;       // ...with this many datagrams each way.
	// The Battle Lobby itself sends unicast to every listed player (~4-7/s each,
	// seen live in v0.8), so a room partner must also take the clear majority of
	// this game's unicast sends, at a room/match rate.
	static constexpr size_t MIN_SENT = 24;          // >= 8 per second over ACTIVE_SECONDS.
	static constexpr double MIN_SHARE = 0.8;
	static constexpr size_t MAX_PEERS = 16;
	static constexpr size_t MAX_TIMES = 64;

	struct Room {
		enum class Kind { None, One, Ambiguous } kind = Kind::None;
		MAC peer{};
		int socket = 0;     // Local socket that receives this peer's datagrams.
		uint16_t port = 0;  // Game port this game sends that peer's datagrams to.
	};
	struct PeerStats {
		MAC peer{};
		size_t sent = 0, received = 0;
		double twoWaySeconds = 0;
	};

	// Only datagrams the game itself addressed to one player (never broadcast).
	void NoteSent(const MAC &to, uint16_t port, double now) {
		Peer *peer = Find(to, now);
		Push(peer->sent, now);
		peer->port = port;
		Refresh(*peer, now);
	}
	void NoteReceived(const MAC &from, int socket, double now) {
		Peer *peer = Find(from, now);
		Push(peer->received, now);
		peer->socket = socket;
		Refresh(*peer, now);
	}
	Room Evaluate(double now) {
		Room room;
		size_t candidates = 0, totalSent = 0;
		for (auto it = peers_.begin(); it != peers_.end();) {
			Refresh(*it, now);
			if (it->sent.empty() && it->received.empty()) { it = peers_.erase(it); continue; }
			totalSent += it->sent.size();
			++it;
		}
		for (auto it = peers_.begin(); it != peers_.end(); ++it) {
			if (it->sent.size() >= MIN_SENT && (double)it->sent.size() >= MIN_SHARE * (double)totalSent &&
				it->received.size() >= MIN_EACH_WAY && it->twoWaySince >= 0.0 &&
				now - it->twoWaySince >= CONFIRM_SECONDS && it->socket > 0 && it->port != 0) {
				++candidates;
				room.peer = it->mac; room.socket = it->socket; room.port = it->port;
			}
		}
		room.kind = candidates == 0 ? Room::Kind::None : candidates == 1 ? Room::Kind::One : Room::Kind::Ambiguous;
		if (room.kind != Room::Kind::One) { room.peer = MAC{}; room.socket = 0; room.port = 0; }
		return room;
	}
	std::vector<PeerStats> Stats(double now) {
		std::vector<PeerStats> out;
		for (auto &peer : peers_) {
			Refresh(peer, now);
			out.push_back({peer.mac, peer.sent.size(), peer.received.size(), peer.twoWaySince >= 0.0 ? now - peer.twoWaySince : 0.0});
		}
		return out;
	}
	void Reset() { peers_.clear(); }

private:
	struct Peer {
		MAC mac{};
		std::deque<double> sent, received;
		double twoWaySince = -1.0, lastUse = 0.0;
		int socket = 0;
		uint16_t port = 0;
	};
	Peer *Find(const MAC &mac, double now) {
		for (auto &peer : peers_) {
			if (peer.mac == mac) { peer.lastUse = now; return &peer; }
		}
		if (peers_.size() >= MAX_PEERS) {
			auto oldest = std::min_element(peers_.begin(), peers_.end(), [](const Peer &a, const Peer &b) { return a.lastUse < b.lastUse; });
			peers_.erase(oldest);
		}
		Peer peer; peer.mac = mac; peer.lastUse = now;
		peers_.push_back(peer);
		return &peers_.back();
	}
	static void Push(std::deque<double> &times, double now) {
		times.push_back(now);
		if (times.size() > MAX_TIMES) times.pop_front();
	}
	static void Prune(std::deque<double> &times, double now) {
		while (!times.empty() && now - times.front() > ACTIVE_SECONDS) times.pop_front();
	}
	static void Refresh(Peer &peer, double now) {
		Prune(peer.sent, now);
		Prune(peer.received, now);
		if (peer.sent.empty() || peer.received.empty()) peer.twoWaySince = -1.0;
		else if (peer.twoWaySince < 0.0) peer.twoWaySince = std::max(peer.sent.front(), peer.received.front());
	}
	std::vector<Peer> peers_;
};

// LOBBY datagram. Same 32-byte header shape as the T6RC host controls, so every
// build that lifts T6RC out of the game's receive path also lifts these out;
// the version word differs (controls use 1), so older builds reject them.
struct Wire {
	static constexpr uint32_t MAGIC = 0x43523654;    // "T6RC"
	static constexpr uint32_t VERSION = 0x54414843;  // "CHAT"
	static constexpr size_t HEADER_BYTES = 32;
	static constexpr size_t BODY_HEADER_BYTES = 4;
	static constexpr size_t MAX_BYTES = HEADER_BYTES + BODY_HEADER_BYTES + MAX_NAME_BYTES + MAX_TEXT_BYTES;
	using Bytes = std::array<uint8_t, MAX_BYTES>;
	enum class Type : uint8_t { HELLO = 1, MESSAGE = 2 };

	Type type = Type::HELLO;
	uint64_t senderNonce = 0, receiverNonce = 0;
	uint32_t sequence = 0;
	std::string name, text;

	static bool IsChat(const uint8_t *bytes, size_t size) {
		return bytes && size > HEADER_BYTES && Read32(bytes) == MAGIC && Read32(bytes + 4) == VERSION;
	}
	bool Encode(Bytes *out, size_t *size) const {
		if (!out || !size || !senderNonce || !sequence || name.size() > MAX_NAME_BYTES || text.size() > MAX_TEXT_BYTES) return false;
		if (type == Type::MESSAGE && (text.empty() || !receiverNonce)) return false;
		if (type != Type::HELLO && type != Type::MESSAGE) return false;
		Bytes bytes{};
		const size_t body = BODY_HEADER_BYTES + name.size() + text.size();
		Write32(bytes.data(), MAGIC);
		Write32(bytes.data() + 4, VERSION);
		Write64(bytes.data() + 8, senderNonce);
		Write64(bytes.data() + 16, receiverNonce);
		Write32(bytes.data() + 24, sequence);
		Write32(bytes.data() + 28, (uint32_t)body);
		uint8_t *p = bytes.data() + HEADER_BYTES;
		p[0] = (uint8_t)type; p[1] = 0; p[2] = (uint8_t)name.size(); p[3] = (uint8_t)text.size();
		memcpy(p + BODY_HEADER_BYTES, name.data(), name.size());
		memcpy(p + BODY_HEADER_BYTES + name.size(), text.data(), text.size());
		*out = bytes;
		*size = HEADER_BYTES + body;
		return true;
	}
	static bool Decode(const uint8_t *bytes, size_t size, Wire *out) {
		if (!out || !IsChat(bytes, size) || size > MAX_BYTES || size < HEADER_BYTES + BODY_HEADER_BYTES) return false;
		const size_t body = Read32(bytes + 28);
		if (body != size - HEADER_BYTES) return false;
		const uint8_t *p = bytes + HEADER_BYTES;
		const size_t nameBytes = p[2], textBytes = p[3];
		if (p[1] != 0 || nameBytes > MAX_NAME_BYTES || textBytes > MAX_TEXT_BYTES || BODY_HEADER_BYTES + nameBytes + textBytes != body) return false;
		Wire wire;
		wire.type = (Type)p[0];
		wire.senderNonce = Read64(bytes + 8);
		wire.receiverNonce = Read64(bytes + 16);
		wire.sequence = Read32(bytes + 24);
		if (wire.type != Type::HELLO && wire.type != Type::MESSAGE) return false;
		if (!wire.senderNonce || !wire.sequence) return false;
		wire.name = Sanitize(std::string_view((const char *)p + BODY_HEADER_BYTES, nameBytes), MAX_NAME_BYTES);
		wire.text = Sanitize(std::string_view((const char *)p + BODY_HEADER_BYTES + nameBytes, textBytes), MAX_TEXT_BYTES);
		if (wire.type == Type::MESSAGE && (wire.text.empty() || !wire.receiverNonce)) return false;
		*out = wire;
		return true;
	}

private:
	static void Write32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
	static void Write64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
	static uint32_t Read32(const uint8_t *p) { uint32_t v = 0; for (int i = 3; i >= 0; --i) v = (v << 8) | p[i]; return v; }
	static uint64_t Read64(const uint8_t *p) { uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | p[i]; return v; }
};

struct LogEntry {
	std::string text;
	int64_t timestamp = 0;
};

enum class LobbyState {
	NO_ROOM,      // Not in a room: LOBBY can't send.
	AMBIGUOUS,    // More than one possible partner: LOBBY stays off.
	CONNECTING,   // Room found, waiting for the opponent's app to confirm.
	UNSUPPORTED,  // The opponent's app never answered (older version).
	ACTIVE,       // Confirmed by both: messages go to this one opponent only.
};
struct LobbyStatus {
	LobbyState state = LobbyState::NO_ROOM;
	std::string peerName;
};
enum class SendResult { QUEUED, EMPTY, NO_ROOM, NOT_READY, RATE_LIMITED };

// The LOBBY channel: room lifetime, the two-sided handshake, validation,
// rate limits and its own history.
class RoomChat {
public:
	static constexpr double LINGER_SECONDS = 15.0;       // A room survives loading pauses this long.
	static constexpr double UNSUPPORTED_SECONDS = 10.0;  // No answer by then: the opponent can't do room chat.
	static constexpr size_t MAX_LOG = 250;
	static constexpr size_t MAX_OUTBOX = 4;

	struct Stats {
		uint64_t sent = 0, received = 0, rejected = 0, rateLimited = 0, hellosSent = 0, hellosReceived = 0, rooms = 0, confirmedRooms = 0;
	};

	void SetLocalName(std::string_view name) { localName_ = Sanitize(name, MAX_NAME_BYTES); }

	// room: the tracker's view. peerOnServer: that peer is in this server's
	// player list (same server and group). newNonce: random, non-zero.
	void Update(const RoomTracker::Room &room, bool peerOnServer, std::string_view peerName, double now, int64_t wall, uint64_t newNonce) {
		ambiguous_ = room.kind == RoomTracker::Room::Kind::Ambiguous;
		if (room.kind == RoomTracker::Room::Kind::One && peerOnServer) {
			if (!inRoom_ || room.peer != peer_) {
				if (inRoom_) EndRoom(wall);
				StartRoom(room, newNonce, now);
			}
			lastSeen_ = now;
			socket_ = room.socket;
			port_ = room.port;
			if (!peerName.empty()) peerName_ = ShortName(peerName);
			return;
		}
		if (inRoom_ && (ambiguous_ || now - lastSeen_ > LINGER_SECONDS)) EndRoom(wall);
	}

	SendResult Queue(std::string_view text, double now) {
		const std::string clean = Sanitize(text, MAX_TEXT_BYTES);
		if (clean.empty()) return SendResult::EMPTY;
		if (!inRoom_) return SendResult::NO_ROOM;
		if (!Confirmed()) return SendResult::NOT_READY;
		if (outbox_.size() >= MAX_OUTBOX || !outLimit_.Allow(now)) { ++stats_.rateLimited; return SendResult::RATE_LIMITED; }
		outbox_.push_back(clean);
		return SendResult::QUEUED;
	}

	// The next datagram to send (a handshake or a message). Call Commit() once
	// the relay accepted it; otherwise the same one is offered again.
	bool Next(double now, Wire::Bytes *out, size_t *size, MAC *to, int *socket, uint16_t *port) {
		pending_ = Pending::NONE;
		if (!inRoom_ || !out || !size || !to || !socket || !port) return false;
		Wire wire;
		wire.senderNonce = localNonce_;
		wire.receiverNonce = peerNonce_;
		wire.name = localName_;
		// Unanswered handshakes stop after UNSUPPORTED_SECONDS, so an opponent on
		// an older or stock build gets only a handful; answers are always sent.
		const bool initiate = !Confirmed() && now >= nextHello_ && (roomHellos_ > 0 || now - roomSince_ < UNSUPPORTED_SECONDS);
		if (helloOwed_ || initiate) {
			wire.type = Wire::Type::HELLO;
			wire.sequence = 1;
			pending_ = Pending::HELLO;
		} else if (Confirmed() && !outbox_.empty()) {
			wire.type = Wire::Type::MESSAGE;
			wire.sequence = sendSequence_ + 1;
			wire.text = outbox_.front();
			pending_ = Pending::MESSAGE;
		} else {
			return false;
		}
		if (!wire.Encode(out, size)) { pending_ = Pending::NONE; return false; }
		*to = peer_; *socket = socket_; *port = port_;
		return true;
	}
	void Commit(double now, int64_t wall) {
		if (pending_ == Pending::HELLO) {
			helloOwed_ = false;
			++stats_.hellosSent;
			nextHello_ = now + (now - roomSince_ < 5.0 ? 1.0 : 3.0);
		} else if (pending_ == Pending::MESSAGE && !outbox_.empty()) {
			++sendSequence_;
			++stats_.sent;
			Add(ShortName(localName_) + ": " + outbox_.front(), wall);
			outbox_.pop_front();
		}
		pending_ = Pending::NONE;
	}

	void Receive(const MAC &from, const uint8_t *bytes, size_t size, double now, int64_t wall) {
		Wire wire;
		if (!Wire::Decode(bytes, size, &wire) || !inRoom_ || from != peer_) { ++stats_.rejected; return; }
		const bool wasConfirmed = Confirmed();
		if (wire.type == Wire::Type::HELLO) {
			++stats_.hellosReceived;
			++roomHellos_;
			if (wire.senderNonce != peerNonce_) {
				// The opponent's (new) room session: it must see our answer.
				peerNonce_ = wire.senderNonce;
				lastReceivedSequence_ = 0;
				helloOwed_ = true;
			}
			peerAcked_ = wire.receiverNonce == localNonce_;
			if (!peerAcked_) helloOwed_ = true;
			if (peerName_.empty() && !wire.name.empty()) peerName_ = ShortName(wire.name);
		} else {
			if (!peerNonce_ || wire.senderNonce != peerNonce_ || wire.receiverNonce != localNonce_ || wire.sequence <= lastReceivedSequence_) {
				++stats_.rejected;
				return;
			}
			peerAcked_ = true;  // It addressed our nonce, so it knows this room.
			lastReceivedSequence_ = wire.sequence;
			if (!inLimit_.Allow(now)) { ++stats_.rateLimited; return; }
			++stats_.received;
			++incoming_;
			const std::string name = peerName_.empty() ? ShortName(wire.name) : peerName_;
			if (!wasConfirmed) Joined(wall);
			Add(name + ": " + wire.text, wall);
			return;
		}
		if (!wasConfirmed && Confirmed()) Joined(wall);
	}

	void Reset(int64_t wall) {
		if (inRoom_) EndRoom(wall);
		ambiguous_ = false;
	}

	LobbyStatus Status(double now) const {
		LobbyStatus status;
		status.peerName = peerName_;
		if (ambiguous_) status.state = LobbyState::AMBIGUOUS;
		else if (!inRoom_) status.state = LobbyState::NO_ROOM;
		else if (Confirmed()) status.state = LobbyState::ACTIVE;
		else if (!roomHellos_ && now - roomSince_ >= UNSUPPORTED_SECONDS) status.state = LobbyState::UNSUPPORTED;
		else status.state = LobbyState::CONNECTING;
		if (status.state == LobbyState::NO_ROOM || status.state == LobbyState::AMBIGUOUS) status.peerName.clear();
		return status;
	}
	bool CanSend() const { return inRoom_ && Confirmed() && !ambiguous_; }
	// An opponent on original PPSSPP (or an older build) can only use the
	// server chat. While the room is not confirmed, their server messages are
	// also shown here, tagged, so the room conversation is not missed.
	bool MirrorServerChat(std::string_view name, std::string_view text, int64_t wall) {
		if (!inRoom_ || Confirmed() || ambiguous_ || peerName_.empty() || ShortName(name) != peerName_) return false;
		const std::string clean = Sanitize(text, MAX_TEXT_BYTES);
		if (clean.empty()) return false;
		++incoming_;
		Add(peerName_ + ": " + clean + "  [GLOBAL]", wall);
		return true;
	}
	// A local-only line in this channel's history (never sent).
	void AddInfo(std::string text, int64_t wall) { Add(std::move(text), wall); }

	const std::deque<LogEntry> &Log() const { return log_; }
	int ChangeID() const { return changeID_; }
	int IncomingCount() const { return incoming_; }
	const Stats &GetStats() const { return stats_; }
	bool InRoom() const { return inRoom_; }
	MAC Peer() const { return peer_; }

private:
	enum class Pending { NONE, HELLO, MESSAGE };
	bool Confirmed() const { return inRoom_ && peerNonce_ != 0 && peerAcked_; }
	void StartRoom(const RoomTracker::Room &room, uint64_t nonce, double now) {
		inRoom_ = true;
		peer_ = room.peer; socket_ = room.socket; port_ = room.port;
		localNonce_ = nonce ? nonce : 1;
		peerNonce_ = 0; peerAcked_ = false; helloOwed_ = false;
		roomSince_ = now; lastSeen_ = now; nextHello_ = now;
		sendSequence_ = 0; lastReceivedSequence_ = 0; roomHellos_ = 0;
		announced_ = false;
		peerName_.clear();
		outbox_.clear();
		outLimit_.Reset(); inLimit_.Reset();
		++stats_.rooms;
	}
	void EndRoom(int64_t wall) {
		if (!outbox_.empty()) Add("(Room closed before your message was sent)", wall);
		if (announced_) Add((peerName_.empty() ? std::string("Opponent") : peerName_) + " left the room", wall);
		inRoom_ = false;
		peer_ = MAC{}; socket_ = 0; port_ = 0;
		localNonce_ = peerNonce_ = 0; peerAcked_ = helloOwed_ = announced_ = false;
		peerName_.clear();
		outbox_.clear();
		pending_ = Pending::NONE;
	}
	void Joined(int64_t wall) {
		if (announced_) return;
		announced_ = true;
		++stats_.confirmedRooms;
		Add((peerName_.empty() ? std::string("Opponent") : peerName_) + " joined the room chat", wall);
	}
	void Add(std::string text, int64_t wall) {
		log_.push_back({std::move(text), wall});
		while (log_.size() > MAX_LOG) log_.pop_front();
		++changeID_;
	}

	std::string localName_, peerName_;
	bool inRoom_ = false, ambiguous_ = false, peerAcked_ = false, helloOwed_ = false, announced_ = false;
	MAC peer_{};
	int socket_ = 0;
	uint16_t port_ = 0;
	uint64_t localNonce_ = 0, peerNonce_ = 0;
	double roomSince_ = 0.0, lastSeen_ = 0.0, nextHello_ = 0.0;
	uint32_t sendSequence_ = 0, lastReceivedSequence_ = 0, roomHellos_ = 0;
	std::deque<std::string> outbox_;
	Pending pending_ = Pending::NONE;
	RateLimiter outLimit_{5, 10.0, 0.75}, inLimit_{8, 5.0, 0.0};
	std::deque<LogEntry> log_;
	int changeID_ = 0, incoming_ = 0;
	Stats stats_;
};

}  // namespace Tekken6Chat
