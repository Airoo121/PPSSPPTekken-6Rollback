#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>

#include "postoffice_client.h"

#include "log_impl.h"
#include "sock_impl.h"
#include "mutex_impl.h"
#include "delay_impl.h"
#include "postoffice_mem.h"
#include "enet.h"

#include "../aemu_postoffice_packets.h"

static bool pdp_revive_enabled = false;
static unsigned int pdp_revive_total = 0;
// Why sessions were reconnected. Diagnosis only.
static unsigned int pdp_revives_send = 0;
static unsigned int pdp_revives_receive = 0;
static unsigned int pdp_revives_forced = 0;
static unsigned int pdp_bad_headers = 0;

void aemu_post_office_set_pdp_revive(bool enabled){
	pdp_revive_enabled = enabled;
}

unsigned int aemu_post_office_pdp_revives(void){
	return pdp_revive_total;
}

// Datagrams starting with these 4 bytes are never dropped by a full buffer.
static bool pdp_keep_magic_set = false;
static char pdp_keep_magic[4];

void aemu_post_office_set_pdp_keep_magic(const char *magic){
	lock_drain_mutex();
	pdp_keep_magic_set = magic != NULL;
	if (magic != NULL){
		memcpy(pdp_keep_magic, magic, 4);
	}
	unlock_drain_mutex();
}

// v1.0.7 (2026-12-21): PPSSPP v2.0's relay over UDP (ENet) for PDP sessions.
static bool enet_enabled = false;
// The relay did not accept ENet once: TCP until ENet is enabled again, so a
// relay without it costs one 5 s connect attempt, not one per session.
static bool enet_unavailable = false;
static unsigned int enet_session_total = 0;
static unsigned int enet_fallback_total = 0;
#define ENET_IDENTITY_BASE 0x40000000

int aemu_post_office_enable_enet(bool enabled){
	if (enabled == enet_enabled){
		if (enabled){
			enet_unavailable = false;
		}
		return 0;
	}
	if (enabled){
		if (init_enet() != 0){
			LOG("%s: failed initializing enet\n", __func__);
			return -1;
		}
		enet_enabled = true;
		enet_unavailable = false;
		return 0;
	}
	// deinit_enet frees every connection: sessions still on it end here.
	for (int i = 0;i < NUM_PDP_SESSIONS;i++){
		if (pdp_sessions[i].sock != -1 && pdp_sessions[i].is_enet){
			pdp_sessions[i].dead = true;
			pdp_sessions[i].enet_handle = NULL;
		}
	}
	deinit_enet();
	enet_enabled = false;
	return 0;
}

bool aemu_post_office_enet_available(void){
	return enet_enabled && !enet_unavailable;
}

int aemu_post_office_pump_enet(void){
	return enet_enabled ? pump_enet() : 1;
}

bool aemu_post_office_pdp_is_enet(void *pdp_handle){
	return pdp_handle != NULL && ((struct pdp_session *)pdp_handle)->is_enet;
}

unsigned int aemu_post_office_enet_sessions(void){
	return enet_session_total;
}

void aemu_post_office_enet_drops(unsigned int *remote, unsigned int *timeouts){
	enet_drop_counts(remote, timeouts);
}

void aemu_post_office_link_health(struct aemu_post_office_link_health *out){
	struct enet_health enet = {0};
	enet_health_counts(&enet);
	out->service_errors = enet.service_errors;
	out->send_errors = enet.send_errors;
	out->given_up = enet.given_up;
	out->last_error = enet.last_error;
	out->revives_send = pdp_revives_send;
	out->revives_receive = pdp_revives_receive;
	out->revives_forced = pdp_revives_forced;
	out->bad_headers = pdp_bad_headers;
}

unsigned int aemu_post_office_enet_fallbacks(void){
	return enet_fallback_total;
}

// Stream access for a PDP session over TCP or ENet. ENet's wrappers follow the
// native ones: bytes moved, AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK, 0 when
// the relay closed, -1 on error.
static int pdp_io_peek(struct pdp_session *session, char *buf, int len){
	if (session->is_enet){
		return session->enet_handle != NULL ? peek_enet(session->enet_handle, buf, len, 0) : -1;
	}
	return native_peek(session->sock, buf, len);
}

static int pdp_io_recv(struct pdp_session *session, char *buf, int len){
	if (session->is_enet){
		return session->enet_handle != NULL ? recv_enet(session->enet_handle, buf, len, 0) : -1;
	}
	return native_recv(session->sock, buf, len);
}

// One datagram (header and payload) per ENet packet: an unreliable packet
// must never be split.
static int pdp_io_send(struct pdp_session *session, const char *buf, int len, bool non_block, bool enet_reliable){
	if (session->is_enet){
		if (session->enet_handle == NULL || is_disconnected_enet(session->enet_handle)){
			return -1;
		}
		// Never let an unsequenced packet overtake the reliable init_packet on a fresh
		// or freshly-revived ENet connection (which would cause server-side BAD_INIT).
		if (!enet_reliable && !session->enet_init_acked){
			if (is_reliable_flushed_enet(session->enet_handle)){
				session->enet_init_acked = true;
			}else{
				enet_reliable = true;
			}
		}
		while (true){
			if (session->abort){
				return NATIVE_SOCK_ABORTED;
			}
			int sent = send_enet(session->enet_handle, buf, len, 0, enet_reliable);
			if (sent == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK && !non_block){
				delay(1);
				continue;
			}
			return sent;
		}
	}
	return native_send_till_done(session->sock, buf, len, non_block, &session->abort);
}

static void pdp_io_close(struct pdp_session *session){
	if (session->is_enet){
		if (session->enet_handle != NULL){
			close_enet(session->enet_handle);
		}
		session->enet_handle = NULL;
		return;
	}
	native_close_tcp_sock(session->sock);
}

static bool pdp_io_hung_up(struct pdp_session *session){
	if (session->is_enet){
		return session->enet_handle == NULL || is_disconnected_enet(session->enet_handle);
	}
	return native_hung_up(session->sock);
}

int aemu_post_office_init(){
	static bool first_run = true;
	if (first_run){
		first_run = false;
		init_postoffice_mem();

		for (int i = 0;i < NUM_PDP_SESSIONS;i++){
			pdp_sessions[i].sock = -1;
		}
		for (int i = 0;i < NUM_PTP_LISTEN_SESSIONS;i++){
			ptp_listen_sessions[i].sock = -1;
		}
		for (int i = 0;i < NUM_PTP_SESSIONS;i++){
			ptp_sessions[i].sock = -1;
		}

		init_sock_alloc_mutex();
		init_drain_mutex();
		init_netsim_mutex();
	}else{
		// re-run, close all opened sessions
		for (int i = 0;i < NUM_PDP_SESSIONS;i++){
			if(pdp_sessions[i].sock != -1){
				pdp_delete(&pdp_sessions[i]);
			}
		}
		for (int i = 0;i < NUM_PTP_LISTEN_SESSIONS;i++){
			if(ptp_listen_sessions[i].sock != -1){
				ptp_listen_close(&ptp_listen_sessions[i]);
			}
		}
		for (int i = 0;i < NUM_PTP_SESSIONS;i++){
			if(ptp_sessions[i].sock != -1){
				ptp_close(&ptp_sessions[i]);
			}
		}
	}
	return 0;
}

static int create_and_init_socket(void *addr, int addrlen, const char *init_packet, int init_packet_len, const char *caller_name){
	int sock = native_connect_tcp_sock(addr, addrlen);
	if (sock < 0){
		LOG("%s: tcp connection failed\n", caller_name);
		return sock;
	}

	bool abort = false;
	int write_status = native_send_till_done(sock, (char *)init_packet, init_packet_len, false, &abort);
	if (write_status == -1){
		LOG("%s: failed sending init packet\n", caller_name);
		native_close_tcp_sock(sock);
		return AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;
	}

	return sock;
}

static void *pdp_create(void *addr, int addrlen, const struct aemu_post_office_sock_addr *addr4, bool enet, bool enet_reliable, const char *pdp_mac, int pdp_port, int *state){
	struct pdp_session* session = NULL;
	lock_sock_alloc_mutex();
	for(int i = 0;i < NUM_PDP_SESSIONS;i++){
		if (pdp_sessions[i].sock == -1){
			session = &pdp_sessions[i];
			session->sock = 0;
			break;
		}
	}
	unlock_sock_alloc_mutex();
	if (session == NULL){
		LOG("%s: failed allocating memory for pdp session\n", __func__);
		*state = AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
		return NULL;
	}

	// Prepare init packet
	struct aemu_postoffice_init init_packet = {0};
	init_packet.init_type = AEMU_POSTOFFICE_INIT_PDP;
	memcpy(init_packet.src_addr, pdp_mac, 6);
	init_packet.sport = pdp_port;

	// UDP relay first when asked; any failure falls back to TCP below.
	void *enet_handle = NULL;
	if (enet && enet_enabled && !enet_unavailable && addr4 != NULL){
		if (!enet_reliable){
			init_packet.init_type = AEMU_POSTOFFICE_INIT_PDP_UNRELIABLE;
		}
		enet_handle = connect_enet(addr4, NULL, 1, NULL, NULL);
		if (enet_handle != NULL && send_enet(enet_handle, (char *)&init_packet, sizeof(init_packet), 0, true) != (int)sizeof(init_packet)){
			close_enet(enet_handle);
			enet_handle = NULL;
		}
		if (enet_handle == NULL){
			enet_unavailable = true;
			enet_fallback_total = enet_fallback_total + 1;
			LOG("%s: the relay did not accept enet, using tcp\n", __func__);
			init_packet.init_type = AEMU_POSTOFFICE_INIT_PDP;
		}
	}

	int sock;
	if (enet_handle != NULL){
		sock = ENET_IDENTITY_BASE + (int)(session - pdp_sessions);
		enet_session_total = enet_session_total + 1;
	}else{
		sock = create_and_init_socket(addr, addrlen, (char *)&init_packet, sizeof(init_packet), __func__);
	}

	if (sock < 0){
		*state = sock;
		session->sock = -1;
		return NULL;
	}
	session->enet_handle = enet_handle;
	session->is_enet = enet_handle != NULL;
	session->enet_reliable = enet_reliable;
	session->enet_init_acked = false;
	session->enet_addr_set = session->is_enet;
	if (session->is_enet){
		session->enet_addr = *addr4;
	}

	memcpy(session->pdp_mac, pdp_mac, 6);
	session->pdp_port = pdp_port;
	session->sock = sock;
	session->dead = false;
	session->abort = false;
	session->recving = false;
	session->sending = false;
	session->recv_ring_buf_start = 0;
	session->recv_ring_buf_used = 0;
	session->buffered_data = 0;
	session->bytes_till_next_header = 0;
	session->last_block_size = 0;
	session->server_addrlen = 0;
	session->revives_since_data = 0;
	session->never_revive = false;
	session->sends_since_revive = 0;
	session->identity = sock;
	session->bytes_received = 0;
	// Reconnecting replays a TCP connect; an ENet session reconnects to enet_addr.
	if (!session->is_enet && addrlen > 0 && addrlen <= (int)sizeof(session->server_addr)){
		memcpy(session->server_addr, addr, addrlen);
		session->server_addrlen = addrlen;
	}
	if (pdp_revive_enabled && !session->is_enet){
		native_enable_keepalive(sock);
	}

	session->netsim_head = NULL;
	session->netsim_tail = NULL;
	session->netsim_last_due = 0.0;

	lock_drain_mutex();
	session->pending_failure = false;
	session->recv_limit = 0;
	session->peak_used = 0;
	session->dropped_datagrams = 0;
	session->dropped_bytes = 0;
	session->pumped_bytes = 0;
	session->failures = 0;
	session->pumpable = true;
	unlock_drain_mutex();

	*state = AEMU_POSTOFFICE_CLIENT_OK;
	return session;
}

// Drop a block whose payload was only partly received; the new connection
// starts at a block boundary. A complete block not yet counted is kept.
static void pdp_discard_partial_block(struct pdp_session *session){
	if (session->bytes_till_next_header > 0){
		int partial = (int)sizeof(aemu_postoffice_pdp) + session->last_block_size - session->bytes_till_next_header;
		session->recv_ring_buf_used = session->recv_ring_buf_used - partial;
	}else if (session->last_block_size != 0){
		session->buffered_data = session->buffered_data + session->last_block_size;
	}
	session->bytes_till_next_header = 0;
	session->last_block_size = 0;
}

// Reconnect with the original init packet onto the same native socket number.
// At most two attempts between proofs of a working connection (a receive, or
// 256 sends), so a relay that rejects the session still ends it as before.
// Never swaps the connection under the other direction's in-flight operation,
// which could otherwise continue a half-written datagram on the new stream.
static bool pdp_reconnect(struct pdp_session *session);

// Where a lost connection can be made again: the TCP address, or the ENet relay.
static bool pdp_revivable(const struct pdp_session *session){
	if (session->never_revive){
		return false;
	}
	return session->is_enet ? session->enet_addr_set : session->server_addrlen > 0;
}

static bool pdp_revive(struct pdp_session *session, bool from_send){
	if (!pdp_revive_enabled || session->abort || !pdp_revivable(session) || session->revives_since_data >= 2 ||
		(from_send ? session->recving : session->sending)){
		return false;
	}
	session->revives_since_data = session->revives_since_data + 1;
	if (from_send){
		pdp_revives_send = pdp_revives_send + 1;
	}else{
		pdp_revives_receive = pdp_revives_receive + 1;
	}
	return pdp_reconnect(session);
}

void aemu_post_office_pdp_disable_revive(void *pdp_handle){
	((struct pdp_session *)pdp_handle)->never_revive = true;
}

unsigned int aemu_post_office_pdp_bytes_received(void *pdp_handle){
	if (pdp_handle == NULL){
		return 0;
	}
	return ((struct pdp_session *)pdp_handle)->bytes_received;
}

// A relay can keep a TCP stream alive (ACKing keepalives) yet stop forwarding
// to it. The caller knows its peer is sending; a fresh session replaces the
// silent one on the relay. Never runs under an in-flight operation.
bool aemu_post_office_pdp_force_revive(void *pdp_handle){
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session == NULL || !pdp_revive_enabled || session->dead || session->abort || session->sock < 0 ||
		!pdp_revivable(session) || session->sending || session->recving){
		return false;
	}
	// The background pump reads this socket under the drain mutex.
	lock_drain_mutex();
	pdp_revives_forced = pdp_revives_forced + 1;
	bool revived = pdp_reconnect(session);
	if (revived){
		session->pending_failure = false;
	}
	unlock_drain_mutex();
	return revived;
}

bool aemu_post_office_pdp_tx_progress(void *pdp_handle, uint64_t *acked, uint32_t *inflight){
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session == NULL || session->is_enet || session->dead || session->abort || session->sock < 0){
		return false;
	}
	return native_tcp_tx_progress(session->sock, acked, inflight);
}

int aemu_post_office_pdp_server_silent_ms(void *pdp_handle){
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session == NULL || !session->is_enet || session->dead || session->abort){
		return -1;
	}
	return silent_ms_enet(session->enet_handle);
}

static bool pdp_reconnect(struct pdp_session *session){
	session->sends_since_revive = 0;

	struct aemu_postoffice_init init_packet = {0};
	init_packet.init_type = AEMU_POSTOFFICE_INIT_PDP;
	memcpy(init_packet.src_addr, session->pdp_mac, 6);
	init_packet.sport = session->pdp_port;

	if (session->is_enet){
		// v1.0.7 (2026-12-21): the TCP revive for the UDP relay. A new ENet
		// connection with the same init packet; the session keeps its
		// identity (`sock`), as a revived TCP session does.
		if (!session->enet_reliable){
			init_packet.init_type = AEMU_POSTOFFICE_INIT_PDP_UNRELIABLE;
		}
		void *handle = connect_enet(&session->enet_addr, NULL, 1, NULL, NULL);
		if (handle != NULL && send_enet(handle, (char *)&init_packet, sizeof(init_packet), 0, true) != (int)sizeof(init_packet)){
			close_enet(handle);
			handle = NULL;
		}
		if (handle == NULL){
			LOG("%s: enet reconnect failed for port %d\n", __func__, session->pdp_port);
			return false;
		}
		if (session->enet_handle != NULL){
			close_enet(session->enet_handle);
		}
		session->enet_handle = handle;
		session->enet_init_acked = false;
		pdp_discard_partial_block(session);
		pdp_revive_total = pdp_revive_total + 1;
		LOG("%s: reconnected port %d over enet\n", __func__, session->pdp_port);
		return true;
	}

	int sock = create_and_init_socket(session->server_addr, session->server_addrlen, (char *)&init_packet, sizeof(init_packet), __func__);
	if (sock < 0){
		LOG("%s: reconnect failed for port %d\n", __func__, session->pdp_port);
		return false;
	}
	native_enable_keepalive(sock);
	if (!native_replace_tcp_sock(session->sock, sock)){
		// Windows/PSP: swap the handle; callers identify the session by
		// session->identity, which stays the same.
		native_close_tcp_sock(session->sock);
		session->sock = sock;
	}
	pdp_discard_partial_block(session);
	pdp_revive_total = pdp_revive_total + 1;
	LOG("%s: reconnected port %d on socket %d\n", __func__, session->pdp_port, session->sock);
	return true;
}

// Called with the drain mutex held.
static int pdp_receive_failed(struct pdp_session *session){
	session->failures = session->failures + 1;
	session->pending_failure = false;
	if (pdp_revive(session, false)){
		return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	}
	pdp_io_close(session);
	session->dead = true;
	return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
}

// A stream error. The background pump only records it: reconnecting or
// closing belongs to the thread that owns the session's receives.
static int pdp_stream_failed(struct pdp_session *session, bool background){
	if (background){
		session->pending_failure = true;
		return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	}
	return pdp_receive_failed(session);
}

void *pdp_create_v6(const struct aemu_post_office_sock6_addr *addr, const char *pdp_mac, int pdp_port, int *state){
	native_sock6_addr native_addr;
	to_native_sock6_addr(&native_addr, addr);

	return pdp_create(&native_addr, sizeof(native_addr), NULL, false, false, pdp_mac, pdp_port, state);
}

void *pdp_create_v4_transport(const struct aemu_post_office_sock_addr *addr, const char *pdp_mac, int pdp_port, bool enet, bool enet_reliable, int *state){
	native_sock_addr native_addr;
	to_native_sock_addr(&native_addr, addr);

	return pdp_create(&native_addr, sizeof(native_addr), addr, enet, enet_reliable, pdp_mac, pdp_port, state);
}

void *pdp_create_v4(const struct aemu_post_office_sock_addr *addr, const char *pdp_mac, int pdp_port, int *state){
	return pdp_create_v4_transport(addr, pdp_mac, pdp_port, false, false, state);
}

static int pdp_send_now(void *pdp_handle, const char *pdp_mac, int pdp_port, const char *buf, int len, bool non_block, bool enet_reliable){
	if (pdp_handle == NULL){
		return -1;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	if (len < 0 || len > AEMU_POSTOFFICE_PDP_BLOCK_MAX){
		LOG("%s: failed sending data, data too big, %d\n", __func__, len);
		return AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
	}

	// Keep one datagram in one initial TCP write. Separate header/payload
	// writes add syscalls and can put the small header on the wire alone.
	// The bounded stack buffer avoids per-input heap allocations. Partial
	// writes still finish through the existing send helper before returning.
	struct aemu_postoffice_pdp pdp_header = {
		.port = pdp_port,
		.size = len
	};
	memcpy(pdp_header.addr, pdp_mac, 6);
	char packet[sizeof(pdp_header) + AEMU_POSTOFFICE_PDP_BLOCK_MAX];
	memcpy(packet, &pdp_header, sizeof(pdp_header));
	if (len) memcpy(packet + sizeof(pdp_header), buf, len);

	session->sending = true;
	int send_status = pdp_io_send(session, packet, sizeof(pdp_header) + len, non_block, enet_reliable);
	session->sending = false;
	if (send_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
		return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	}
	if (send_status == NATIVE_SOCK_ABORTED){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	if (send_status < 0){
		LOG("%s: failed sending datagram\n", __func__);
		// Resend the whole datagram on a revived connection, which starts at a
		// block boundary even if the old one failed part-way through it.
		// The background pump reads this socket under the drain mutex.
		lock_drain_mutex();
		bool revived = pdp_revive(session, true);
		if (revived){
			session->pending_failure = false;
		}
		unlock_drain_mutex();
		if (revived){
			session->sending = true;
			send_status = pdp_io_send(session, packet, sizeof(pdp_header) + len, non_block, enet_reliable);
			session->sending = false;
			if (send_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
				return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
			}
			if (send_status == NATIVE_SOCK_ABORTED){
				return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
			}
		}
		if (send_status < 0){
			lock_drain_mutex();
			if (!session->dead){
				session->dead = true;
				pdp_io_close(session);
			}
			unlock_drain_mutex();
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
	}

	// A send-only session never receives, so sustained sending also proves
	// the connection and restores its revive budget.
	if (session->revives_since_data > 0){
		session->sends_since_revive = session->sends_since_revive + 1;
		if (session->sends_since_revive >= 256){
			session->revives_since_data = 0;
		}
	}
	return AEMU_POSTOFFICE_CLIENT_OK;
}

// Network test simulator.
static volatile int netsim_delay_ms = 0;
static volatile int netsim_retransmit_per_mille = 0;
static unsigned int netsim_random = 0x2545F491u;

void aemu_post_office_set_send_netsim(int delay_ms, int retransmit_per_mille){
	netsim_delay_ms = delay_ms < 0 ? 0 : delay_ms;
	netsim_retransmit_per_mille = retransmit_per_mille < 0 ? 0 : retransmit_per_mille > 1000 ? 1000 : retransmit_per_mille;
}

struct netsim_packet{
	struct netsim_packet *next;
	double due;
	char mac[6];
	int port;
	int len;
	bool enet_reliable;
	char data[];
};

static void netsim_free_all(struct pdp_session *session){
	struct netsim_packet *packet = (struct netsim_packet *)session->netsim_head;
	while (packet != NULL){
		struct netsim_packet *next = packet->next;
		free(packet);
		packet = next;
	}
	session->netsim_head = NULL;
	session->netsim_tail = NULL;
	session->netsim_last_due = 0.0;
}

// Sends the held datagrams that are due, oldest first.
static int netsim_flush(struct pdp_session *session){
	const double now = delay_now_seconds();
	while (session->netsim_head != NULL){
		struct netsim_packet *packet = (struct netsim_packet *)session->netsim_head;
		if (packet->due > now){
			break;
		}
		int status = pdp_send_now(session, packet->mac, packet->port, packet->data, packet->len, true, packet->enet_reliable);
		if (status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
			break;
		}
		session->netsim_head = packet->next;
		if (session->netsim_head == NULL){
			session->netsim_tail = NULL;
		}
		free(packet);
		if (status == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
			return status;
		}
	}
	return AEMU_POSTOFFICE_CLIENT_OK;
}

int pdp_send_ex(void *pdp_handle, const char *pdp_mac, int pdp_port, const char *buf, int len, bool non_block, bool enet_reliable){
	if (pdp_handle == NULL){
		return -1;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	const int delay_ms = netsim_delay_ms, retransmit = netsim_retransmit_per_mille;
	if (delay_ms == 0 && retransmit == 0 && session->netsim_head == NULL){
		return pdp_send_now(pdp_handle, pdp_mac, pdp_port, buf, len, non_block, enet_reliable);
	}
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	if (len < 0 || len > AEMU_POSTOFFICE_PDP_BLOCK_MAX){
		return AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
	}
	lock_netsim_mutex();
	if (netsim_flush(session) == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
		unlock_netsim_mutex();
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	struct netsim_packet *packet = (struct netsim_packet *)malloc(sizeof(struct netsim_packet) + (len > 0 ? len : 0));
	if (packet == NULL){
		unlock_netsim_mutex();
		return AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
	}
	double due = delay_now_seconds() + delay_ms / 1000.0;
	netsim_random = netsim_random * 1664525u + 1013904223u;
	if (retransmit > 0 && (int)((netsim_random >> 8) % 1000) < retransmit){
		due += 0.25;
	}
	// One relay TCP stream: nothing overtakes a datagram held before it.
	if (due < session->netsim_last_due){
		due = session->netsim_last_due;
	}
	session->netsim_last_due = due;
	packet->next = NULL;
	packet->due = due;
	memcpy(packet->mac, pdp_mac, 6);
	packet->port = pdp_port;
	packet->len = len;
	packet->enet_reliable = enet_reliable;
	if (len > 0){
		memcpy(packet->data, buf, len);
	}
	if (session->netsim_tail != NULL){
		((struct netsim_packet *)session->netsim_tail)->next = packet;
	}else{
		session->netsim_head = packet;
	}
	session->netsim_tail = packet;
	unlock_netsim_mutex();
	return AEMU_POSTOFFICE_CLIENT_OK;
}

int pdp_send(void *pdp_handle, const char *pdp_mac, int pdp_port, const char *buf, int len, bool non_block){
	if (pdp_handle == NULL){
		return -1;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	return pdp_send_ex(pdp_handle, pdp_mac, pdp_port, buf, len, non_block, session->enet_reliable);
}

void aemu_post_office_netsim_tick(void){
	lock_netsim_mutex();
	for (int i = 0;i < NUM_PDP_SESSIONS;i++){
		struct pdp_session *session = &pdp_sessions[i];
		if (session->netsim_head == NULL || session->sock < 0 || session->dead || session->abort){
			continue;
		}
		netsim_flush(session);
	}
	unlock_netsim_mutex();
}

// Before a session closes: what was "on the wire" still arrives, as a real
// TCP stream delivers its data after close. Gives up after 3 s.
static void netsim_drain_before_close(struct pdp_session *session){
	const double give_up = delay_now_seconds() + 3.0;
	for (;;){
		lock_netsim_mutex();
		if (session->netsim_head != NULL && !session->dead){
			netsim_flush(session);
		}
		const bool done = session->netsim_head == NULL || session->dead;
		if (done || delay_now_seconds() >= give_up){
			netsim_free_all(session);
			unlock_netsim_mutex();
			return;
		}
		unlock_netsim_mutex();
		delay(2);
	}
}

static int peek_ring_buf(uint8_t *dst, int dst_size, const uint8_t *ring_buf, int ring_buf_size, int ring_buf_begin, int ring_buf_used){
	int to_peek = dst_size > ring_buf_used ? ring_buf_used : dst_size;
	for (int i = 0;i < to_peek;i++){
		int ring_buf_offset = (ring_buf_begin + i) % ring_buf_size;
		dst[i] = ring_buf[ring_buf_offset];
	}
	return to_peek;
}

static int consume_ring_buf(uint8_t *dst, int dst_size, const uint8_t *ring_buf, int ring_buf_size, int *ring_buf_begin, int *ring_buf_used){
	int peeked = peek_ring_buf(dst, dst_size, ring_buf, ring_buf_size, *ring_buf_begin, *ring_buf_used);
	*ring_buf_begin = (*ring_buf_begin + peeked) % ring_buf_size;
	*ring_buf_used = *ring_buf_used - peeked;
	return peeked;
}

static int pdp_ring_limit(const struct pdp_session *session){
	int ring_size = (int)sizeof(session->recv_ring_buf);
	if (session->recv_limit > 0 && session->recv_limit < ring_size){
		return session->recv_limit;
	}
	return ring_size;
}

// Bytes of complete datagrams at the start of the ring buffer.
static int pdp_complete_bytes(const struct pdp_session *session){
	int complete = session->recv_ring_buf_used;
	if (session->bytes_till_next_header > 0){
		complete = complete - ((int)sizeof(aemu_postoffice_pdp) + session->last_block_size - session->bytes_till_next_header);
	}
	return complete;
}

// Make room by dropping one queued datagram, as a full UDP receive buffer
// would. The oldest datagram stays (the game may have peeked its size and
// reads it next), and so do protected control datagrams; the next oldest goes.
// Drain mutex held. Returns false when nothing can be dropped.
static bool pdp_drop_one_queued(struct pdp_session *session){
	const int ring_size = (int)sizeof(session->recv_ring_buf);
	// Count a finished last block now, as the drain loop does at a boundary.
	if (session->bytes_till_next_header == 0 && session->last_block_size != 0){
		session->buffered_data = session->buffered_data + session->last_block_size;
		session->last_block_size = 0;
	}
	const int complete = pdp_complete_bytes(session);
	int offset = 0;
	while (offset + (int)sizeof(aemu_postoffice_pdp) <= complete){
		aemu_postoffice_pdp header;
		peek_ring_buf((uint8_t *)&header, sizeof(header), (uint8_t *)session->recv_ring_buf, ring_size,
			(session->recv_ring_buf_start + offset) % ring_size, session->recv_ring_buf_used - offset);
		if (header.size > AEMU_POSTOFFICE_PDP_BLOCK_MAX){
			return false;
		}
		const int payload = (int)header.size;
		const int block = (int)sizeof(header) + payload;
		if (offset + block > complete){
			return false;
		}
		bool keep = offset == 0;
		if (!keep && pdp_keep_magic_set && payload >= 4){
			uint8_t head[4];
			peek_ring_buf(head, 4, (uint8_t *)session->recv_ring_buf, ring_size,
				(session->recv_ring_buf_start + offset + (int)sizeof(header)) % ring_size, session->recv_ring_buf_used - offset - (int)sizeof(header));
			keep = memcmp(head, pdp_keep_magic, 4) == 0;
		}
		if (!keep){
			// Close the gap: move the kept earlier datagrams forward by one block.
			for (int i = offset - 1; i >= 0; i--){
				session->recv_ring_buf[(session->recv_ring_buf_start + i + block) % ring_size] =
					session->recv_ring_buf[(session->recv_ring_buf_start + i) % ring_size];
			}
			session->recv_ring_buf_start = (session->recv_ring_buf_start + block) % ring_size;
			session->recv_ring_buf_used = session->recv_ring_buf_used - block;
			session->buffered_data = session->buffered_data - payload;
			session->dropped_datagrams = session->dropped_datagrams + 1;
			session->dropped_bytes = session->dropped_bytes + (unsigned int)payload;
			return true;
		}
		offset = offset + block;
	}
	return false;
}

// Drain mutex held. `background`: called by the pump, which never revives,
// closes or reports a failure itself (see pdp_stream_failed).
static int pdp_drain_blocks_to_ring_buf(struct pdp_session *session, bool background){
	if (session->pending_failure){
		if (background){
			return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		}
		return pdp_receive_failed(session);
	}
	const int ring_size = (int)sizeof(session->recv_ring_buf);
	while (true){
		int ring_buf_free = pdp_ring_limit(session) - session->recv_ring_buf_used;
		if (session->bytes_till_next_header == 0){
			if (session->last_block_size != 0){
				session->buffered_data = session->buffered_data + session->last_block_size;
				session->last_block_size = 0;
			}

			aemu_postoffice_pdp header;
			int peek_len = pdp_io_peek(session, (char *)&header, sizeof(header));
			if (peek_len == 0){
				LOG("%s: remote closed the socket\n", __func__);
				return pdp_stream_failed(session, background);
			}
			if (peek_len == -1){
				LOG("%s: failed peeking header\n", __func__);
				return pdp_stream_failed(session, background);
			}
			if (peek_len != sizeof(header)){
				return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
			}
			if (header.size > AEMU_POSTOFFICE_PDP_BLOCK_MAX){
				LOG("%s: remote sent unexpected amount of data\n", __func__);
				pdp_bad_headers = pdp_bad_headers + 1;
				return pdp_stream_failed(session, background);
			}
			// Room for the whole datagram, so a block never waits half-read.
			if (ring_buf_free < (int)sizeof(header) + (int)header.size){
				if (pdp_drop_one_queued(session)){
					continue;
				}
				return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
			}

			int recv_status = pdp_io_recv(session, (char *)&header, sizeof(header));
			if (recv_status == 0){
				LOG("%s: remote closed the socket\n", __func__);
				return pdp_stream_failed(session, background);
			}
			if (recv_status == -1){
				LOG("%s: failed receiving header\n", __func__);
				return pdp_stream_failed(session, background);
			}
			if (recv_status != (int)sizeof(header)){
				// The peek saw a whole header, so this cannot happen; treat
				// it as a broken stream rather than lose the block boundary.
				return pdp_stream_failed(session, background);
			}
			session->bytes_received = session->bytes_received + (unsigned int)recv_status;
			if (background){
				session->pumped_bytes = session->pumped_bytes + (unsigned int)recv_status;
			}

			session->bytes_till_next_header = header.size;
			session->last_block_size = header.size;
			uint8_t *header_bytes = (uint8_t *)&header;
			int ring_buf_end = (session->recv_ring_buf_start + session->recv_ring_buf_used) % ring_size;
			for (int i = 0;i < (int)sizeof(header);i++){
				int ring_buf_offset = (ring_buf_end + i) % ring_size;
				session->recv_ring_buf[ring_buf_offset] = header_bytes[i];
			}
			session->recv_ring_buf_used = session->recv_ring_buf_used + sizeof(header);
			if (session->recv_ring_buf_used > session->peak_used){
				session->peak_used = session->recv_ring_buf_used;
			}
			continue;
		}

		int ring_buf_end = (session->recv_ring_buf_start + session->recv_ring_buf_used) % ring_size;
		int linear_size_from_end = ring_size - ring_buf_end;
		int to_consume = ring_buf_free;
		if (to_consume > linear_size_from_end){
			to_consume = linear_size_from_end;
		}
		if (to_consume > session->bytes_till_next_header){
			to_consume = session->bytes_till_next_header;
		}

		if (to_consume <= 0){
			// Only if the limit was lowered under a block being received.
			if (pdp_drop_one_queued(session)){
				continue;
			}
			return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		}

		int recv_status = pdp_io_recv(session, &session->recv_ring_buf[ring_buf_end], to_consume);
		if (recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
			return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		}
		if (recv_status == 0){
			LOG("%s: remote closed the socket\n", __func__);
			return pdp_stream_failed(session, background);
		}
		if (recv_status == -1){
			LOG("%s: failed receiving data\n", __func__);
			return pdp_stream_failed(session, background);
		}
		session->revives_since_data = 0;
		session->bytes_received = session->bytes_received + (unsigned int)recv_status;
		if (background){
			session->pumped_bytes = session->pumped_bytes + (unsigned int)recv_status;
		}
		session->recv_ring_buf_used = session->recv_ring_buf_used + recv_status;
		if (session->recv_ring_buf_used > session->peak_used){
			session->peak_used = session->recv_ring_buf_used;
		}
		session->bytes_till_next_header = session->bytes_till_next_header - recv_status;
	}
}

static int pdp_recv_or_peek(void *pdp_handle, char *pdp_mac, int *pdp_port, char *buf, int *len, bool non_block, bool peek){
	if (pdp_handle == NULL){
		return -1;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	// The ring buffer is read under the drain mutex: the background pump
	// appends to it and may drop queued datagrams (never the oldest).
	aemu_postoffice_pdp header;
	while (true){
		if (session->abort){
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
		session->recving = true;
		lock_drain_mutex();
		int drain_result = pdp_drain_blocks_to_ring_buf(session, false);
		if (drain_result == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
			unlock_drain_mutex();
			session->recving = false;
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
		// AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK

		int peeked = peek_ring_buf((uint8_t *)&header, sizeof(header), (uint8_t *)session->recv_ring_buf, sizeof(session->recv_ring_buf), session->recv_ring_buf_start, session->recv_ring_buf_used);
		if (peeked == sizeof(header) && (int)sizeof(header) + (int)header.size <= session->recv_ring_buf_used){
			break;  // Keeps the mutex.
		}
		unlock_drain_mutex();
		session->recving = false;
		if (non_block){
			return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		}
		// yield so that on the PSP new data can get into the recv buffer
		delay(0);
	}

	int result = AEMU_POSTOFFICE_CLIENT_OK;
	*pdp_port = header.port;
	memcpy(pdp_mac, header.addr, 6);
	if (header.size > *len){
		*len = header.size;
		result = AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC;
	}else if (peek){
		peek_ring_buf((uint8_t *)buf, header.size, (uint8_t *)session->recv_ring_buf, sizeof(session->recv_ring_buf),
			(session->recv_ring_buf_start + sizeof(header)) % sizeof(session->recv_ring_buf), session->recv_ring_buf_used - sizeof(header));
		*len = header.size;
	}else{
		consume_ring_buf((uint8_t *)&header, sizeof(header), (uint8_t *)session->recv_ring_buf, sizeof(session->recv_ring_buf), &session->recv_ring_buf_start, &session->recv_ring_buf_used);
		consume_ring_buf((uint8_t *)buf, header.size, (uint8_t *)session->recv_ring_buf, sizeof(session->recv_ring_buf), &session->recv_ring_buf_start, &session->recv_ring_buf_used);
		session->buffered_data = session->buffered_data - header.size;
		*len = header.size;
	}
	unlock_drain_mutex();
	session->recving = false;
	return result;
}

// Look at the index-th complete received-but-unread datagram, taking nothing.
int aemu_post_office_pdp_peek_at(void *pdp_handle, int index, char *pdp_mac, int *pdp_port, char *buf, int *len){
	if (pdp_handle == NULL || index < 0 || pdp_mac == NULL || pdp_port == NULL || buf == NULL || len == NULL){
		return AEMU_POSTOFFICE_CLIENT_UNKNOWN;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	lock_drain_mutex();
	const int ring_size = (int)sizeof(session->recv_ring_buf);
	int complete = session->recv_ring_buf_used;
	if (session->bytes_till_next_header > 0){
		complete = complete - ((int)sizeof(aemu_postoffice_pdp) + session->last_block_size - session->bytes_till_next_header);
	}
	int result = AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	int offset = 0;
	while (offset + (int)sizeof(aemu_postoffice_pdp) <= complete){
		aemu_postoffice_pdp header;
		peek_ring_buf((uint8_t *)&header, sizeof(header), (uint8_t *)session->recv_ring_buf, ring_size,
			(session->recv_ring_buf_start + offset) % ring_size, session->recv_ring_buf_used - offset);
		const int block = (int)sizeof(header) + (int)header.size;
		if (header.size > AEMU_POSTOFFICE_PDP_BLOCK_MAX || offset + block > complete){
			break;
		}
		if (index-- == 0){
			memcpy(pdp_mac, header.addr, 6);
			*pdp_port = header.port;
			result = (int)header.size > *len ? AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC : AEMU_POSTOFFICE_CLIENT_OK;
			if (result == AEMU_POSTOFFICE_CLIENT_OK){
				peek_ring_buf((uint8_t *)buf, header.size, (uint8_t *)session->recv_ring_buf, ring_size,
					(session->recv_ring_buf_start + offset + (int)sizeof(header)) % ring_size, session->recv_ring_buf_used - offset - (int)sizeof(header));
			}
			*len = (int)header.size;
			break;
		}
		offset = offset + block;
	}
	unlock_drain_mutex();
	return result;
}

// Take the first complete datagram whose payload starts with `magic` (4 bytes)
// from anywhere in the received-but-unread data, keeping every other datagram
// in its original order. Host control datagrams use this to get past native
// datagrams that a frozen game is not reading (v0.6: the end-of-round
// agreement waited behind the game's own packets until both sides timed out).
// Returns OK with the datagram, WOULD_BLOCK when none is buffered, DATA_TRUNC
// (nothing taken) when it is larger than *len, or SESSION_DEAD.
int aemu_post_office_pdp_take_marked(void *pdp_handle, const char *magic, char *pdp_mac, int *pdp_port, char *buf, int *len){
	if (pdp_handle == NULL || magic == NULL || pdp_mac == NULL || pdp_port == NULL || buf == NULL || len == NULL){
		return AEMU_POSTOFFICE_CLIENT_UNKNOWN;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	session->recving = true;
	lock_drain_mutex();
	int result = pdp_drain_blocks_to_ring_buf(session, false);
	if (result == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
		unlock_drain_mutex();
		session->recving = false;
		return result;
	}
	const int ring_size = (int)sizeof(session->recv_ring_buf);
	// Only complete datagrams: a block still being received stays at the end.
	int complete = session->recv_ring_buf_used;
	if (session->bytes_till_next_header > 0){
		complete = complete - ((int)sizeof(aemu_postoffice_pdp) + session->last_block_size - session->bytes_till_next_header);
	}
	result = AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	int offset = 0;
	while (offset + (int)sizeof(aemu_postoffice_pdp) <= complete){
		aemu_postoffice_pdp header;
		peek_ring_buf((uint8_t *)&header, sizeof(header), (uint8_t *)session->recv_ring_buf, ring_size,
			(session->recv_ring_buf_start + offset) % ring_size, session->recv_ring_buf_used - offset);
		if (header.size > AEMU_POSTOFFICE_PDP_BLOCK_MAX){
			break;
		}
		const int payload = (int)header.size;
		const int block = (int)sizeof(header) + payload;
		if (offset + block > complete){
			break;
		}
		uint8_t head[4] = {0, 0, 0, 0};
		if (payload >= 4){
			peek_ring_buf(head, 4, (uint8_t *)session->recv_ring_buf, ring_size,
				(session->recv_ring_buf_start + offset + (int)sizeof(header)) % ring_size, session->recv_ring_buf_used - offset - (int)sizeof(header));
		}
		if (payload >= 4 && memcmp(head, magic, 4) == 0){
			if (payload > *len){
				*len = payload;
				result = AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC;
				break;
			}
			memcpy(pdp_mac, header.addr, 6);
			*pdp_port = header.port;
			peek_ring_buf((uint8_t *)buf, payload, (uint8_t *)session->recv_ring_buf, ring_size,
				(session->recv_ring_buf_start + offset + (int)sizeof(header)) % ring_size, session->recv_ring_buf_used - offset - (int)sizeof(header));
			*len = payload;
			// Close the gap: move the earlier datagrams forward by one block,
			// so the later ones (and any partial block) keep their positions.
			for (int i = offset - 1; i >= 0; i--){
				session->recv_ring_buf[(session->recv_ring_buf_start + i + block) % ring_size] =
					session->recv_ring_buf[(session->recv_ring_buf_start + i) % ring_size];
			}
			session->recv_ring_buf_start = (session->recv_ring_buf_start + block) % ring_size;
			session->recv_ring_buf_used = session->recv_ring_buf_used - block;
			// The last complete block may not be counted yet (it is added when
			// the next header arrives); every earlier one already is.
			const bool uncounted = session->bytes_till_next_header == 0 && session->last_block_size != 0 && offset + block == complete;
			if (uncounted){
				session->last_block_size = 0;
			}else{
				session->buffered_data = session->buffered_data - payload;
			}
			result = AEMU_POSTOFFICE_CLIENT_OK;
			break;
		}
		offset = offset + block;
	}
	unlock_drain_mutex();
	session->recving = false;
	return result;
}

int pdp_recv(void *pdp_handle, char *pdp_mac, int *pdp_port, char *buf, int *len, bool non_block){
	return pdp_recv_or_peek(pdp_handle, pdp_mac, pdp_port, buf, len, non_block, false);
}

int pdp_peek_packet(void *pdp_handle, char *pdp_mac, int *pdp_port, char *buf, int *len){
	return pdp_recv_or_peek(pdp_handle, pdp_mac, pdp_port, buf, len, true, true);
}

void pdp_delete(void *pdp_handle){
	if (pdp_handle == NULL){
		return;
	}
	struct pdp_session *session = (struct pdp_session *)pdp_handle;

	if (session->netsim_head != NULL){
		netsim_drain_before_close(session);
	}

	// abort on-going ops
	session->abort = true;

	// make sure we are clear of send/recv operations
	while (session->sending || session->recving){
		delay(2);
	}

	lock_netsim_mutex();
	netsim_free_all(session);
	unlock_netsim_mutex();

	// The background pump reads sessions under the drain mutex.
	lock_drain_mutex();
	session->pumpable = false;
	if (!session->dead)
		pdp_io_close(session);
	else if (session->is_enet && session->enet_handle != NULL)
		close_enet(session->enet_handle);
	session->enet_handle = NULL;
	session->is_enet = false;
	session->sock = -1;
	unlock_drain_mutex();
}

int pdp_peek_next_size(void *pdp_handle){
	struct pdp_session *session = pdp_handle;

	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	session->recving = true;
	lock_drain_mutex();
	int result = pdp_drain_blocks_to_ring_buf(session, false);
	if (result != AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
		result = 0;
		if (session->recv_ring_buf_used >= (int)sizeof(aemu_postoffice_pdp)){
			aemu_postoffice_pdp header;
			peek_ring_buf((uint8_t *)&header, sizeof(header), (uint8_t *)session->recv_ring_buf, sizeof(session->recv_ring_buf), session->recv_ring_buf_start, session->recv_ring_buf_used);
			if (session->buffered_data >= (int)header.size){
				result = header.size;
			}
		}
	}
	unlock_drain_mutex();
	session->recving = false;
	return result;
}

int pdp_buffered_data_size(void *pdp_handle){
	struct pdp_session *session = pdp_handle;

	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	session->recving = true;
	lock_drain_mutex();
	int result = pdp_drain_blocks_to_ring_buf(session, false);
	if (result != AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
		result = session->buffered_data;
	}
	unlock_drain_mutex();
	session->recving = false;
	return result;
}

int pdp_is_dead(void *pdp_handle){
	if (pdp_handle == NULL){
		return 1;
	}

	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session->dead || session->abort){
		return 1;
	}

	if (pdp_io_hung_up(session)){
		LOG("%s: the other side closed the listen socket\n", __func__);
		// The background pump reads this socket under the drain mutex.
		lock_drain_mutex();
		if (session->dead){
			unlock_drain_mutex();
			return 1;
		}
		if (!session->recving && pdp_revive(session, false)){
			session->pending_failure = false;
			unlock_drain_mutex();
			return 0;
		}
		session->dead = true;
		pdp_io_close(session);
		unlock_drain_mutex();
		return 1;
	}

	return 0;
}

int aemu_post_office_pdp_pump(void){
	if (!try_lock_drain_mutex()){
		return -1;
	}
	int pumped = 0;
	for (int i = 0;i < NUM_PDP_SESSIONS;i++){
		struct pdp_session *session = &pdp_sessions[i];
		if (!session->pumpable || session->dead || session->abort || session->sock < 0 || session->pending_failure){
			continue;
		}
		pdp_drain_blocks_to_ring_buf(session, true);
		pumped = pumped + 1;
	}
	unlock_drain_mutex();
	return pumped;
}

void aemu_post_office_pdp_set_recv_limit(void *pdp_handle, int bytes){
	struct pdp_session *session = (struct pdp_session *)pdp_handle;
	if (session == NULL){
		return;
	}
	// Room for the oldest datagram (kept for the game) plus a new one.
	const int minimum = 2 * ((int)sizeof(aemu_postoffice_pdp) + AEMU_POSTOFFICE_PDP_BLOCK_MAX);
	if (bytes > 0 && bytes < minimum){
		bytes = minimum;
	}
	lock_drain_mutex();
	session->recv_limit = bytes;
	unlock_drain_mutex();
}

static bool pdp_fill_stats(const struct pdp_session *session, struct aemu_post_office_pdp_stats *out){
	if (!session->pumpable){
		return false;
	}
	out->port = (uint16_t)session->pdp_port;
	out->dead = session->dead || session->abort;
	out->queued_bytes = session->recv_ring_buf_used;
	out->peak_queued_bytes = session->peak_used;
	out->limit_bytes = pdp_ring_limit(session);
	out->dropped_datagrams = session->dropped_datagrams;
	out->dropped_bytes = session->dropped_bytes;
	out->pumped_bytes = session->pumped_bytes;
	out->received_bytes = session->bytes_received;
	out->failures = session->failures + (session->pending_failure ? 1 : 0);
	return true;
}

bool aemu_post_office_pdp_stats(void *pdp_handle, struct aemu_post_office_pdp_stats *out){
	if (pdp_handle == NULL || out == NULL){
		return false;
	}
	lock_drain_mutex();
	bool ok = pdp_fill_stats((const struct pdp_session *)pdp_handle, out);
	unlock_drain_mutex();
	return ok;
}

bool aemu_post_office_pdp_stats_at(int index, struct aemu_post_office_pdp_stats *out){
	if (index < 0 || index >= NUM_PDP_SESSIONS || out == NULL){
		return false;
	}
	lock_drain_mutex();
	bool ok = pdp_fill_stats(&pdp_sessions[index], out);
	unlock_drain_mutex();
	return ok;
}

int pdp_send_buf_not_full(void *pdp_handle){
	if (pdp_is_dead(pdp_handle)){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	struct pdp_session *session = pdp_handle;
	if (session->is_enet){
		return 1;  // ENet queues every packet (as upstream)
	}

	return native_send_buf_not_full(session->sock);
}

static void *ptp_listen(void *addr, int addrlen, const char *ptp_mac, int ptp_port, int *state){
	struct ptp_listen_session* session = NULL;
	lock_sock_alloc_mutex();
	for(int i = 0;i < NUM_PTP_LISTEN_SESSIONS;i++){
		if (ptp_listen_sessions[i].sock == -1){
			session = &ptp_listen_sessions[i];
			session->sock = 0;
			break;
		}
	}
	unlock_sock_alloc_mutex();
	if (session == NULL){
		LOG("%s: failed allocating memory for ptp listen session\n", __func__);
		*state = AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
		return NULL;
	}

	// Prepare init packet
	struct aemu_postoffice_init init_packet = {0};
	init_packet.init_type = AEMU_POSTOFFICE_INIT_PTP_LISTEN;
	memcpy(init_packet.src_addr, ptp_mac, 6);
	init_packet.sport = ptp_port;

	int sock = create_and_init_socket(addr, addrlen, (char *)&init_packet, sizeof(init_packet), __func__);

	if (sock < 0){
		*state = sock;
		session->sock = -1;
		return NULL;
	}

	memcpy(session->ptp_mac, ptp_mac, 6);
	session->ptp_port = ptp_port;
	session->sock = sock;
	memcpy(session->addr, addr, addrlen);
	session->addrlen = addrlen;
	session->dead = false;
	session->abort = false;
	session->accepting = false;

	*state = AEMU_POSTOFFICE_CLIENT_OK;
	return session;
}

void *ptp_listen_v6(const struct aemu_post_office_sock6_addr *addr, const char *ptp_mac, int ptp_port, int *state){
	native_sock6_addr native_addr;
	to_native_sock6_addr(&native_addr, addr);

	return ptp_listen(&native_addr, sizeof(native_addr), ptp_mac, ptp_port, state);
}

void *ptp_listen_v4(const struct aemu_post_office_sock_addr *addr, const char *ptp_mac, int ptp_port, int *state){
	native_sock_addr native_addr;
	to_native_sock_addr(&native_addr, addr);

	return ptp_listen(&native_addr, sizeof(native_addr), ptp_mac, ptp_port, state);
}

void *ptp_accept(void *ptp_listen_handle, char *ptp_mac, int *ptp_port, bool nonblock, int *state){
	if (ptp_listen_handle == NULL){
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		return NULL;
	}

	struct ptp_listen_session *session = (struct ptp_listen_session *)ptp_listen_handle;
	if (session->dead){
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		return NULL;
	}

	struct aemu_postoffice_ptp_connect connect_packet;
	session->accepting = true;
	int recv_status = native_recv_till_done(session->sock, (char *)&connect_packet, sizeof(connect_packet), nonblock, &session->abort);
	session->accepting = false;
	if (recv_status == NATIVE_SOCK_ABORTED){
		// getting aborted
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		return NULL;
	}
	if (recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		return NULL;
	}
	if (recv_status == 0){
		LOG("%s: the other side closed the listen socket\n", __func__);
		session->dead = true;
		native_close_tcp_sock(session->sock);
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		return NULL;
	}
	if (recv_status <= 0){
		LOG("%s: socket error, %d\n", __func__, recv_status);
		session->dead = true;
		native_close_tcp_sock(session->sock);
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		return NULL;
	}

	// Allocate memory
	struct ptp_session *new_session = NULL;
	lock_sock_alloc_mutex();
	for(int i = 0;i < NUM_PTP_SESSIONS;i++){
		if (ptp_sessions[i].sock == -1){
			new_session = &ptp_sessions[i];
			new_session->sock = 0;
			break;
		}
	}
	unlock_sock_alloc_mutex();
	if (new_session == NULL){
		*state = AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
		return NULL;
	}

	// Prepare init packet
	struct aemu_postoffice_init init_packet;
	init_packet.init_type = AEMU_POSTOFFICE_INIT_PTP_ACCEPT;
	memcpy(init_packet.src_addr, session->ptp_mac, 6);
	init_packet.sport = session->ptp_port;
	memcpy(init_packet.dst_addr, connect_packet.addr, 6);
	init_packet.dport = connect_packet.port;

	int sock = create_and_init_socket(session->addr, session->addrlen, (char *)&init_packet, sizeof(init_packet), __func__);

	if (sock < 0){
		*state = sock;
		new_session->sock = -1;
		return NULL;
	}

	// Consume the ack packet
	bool abort = false;
	int read_status = native_recv_till_done(sock, (char *)&connect_packet, sizeof(connect_packet), false, &abort);
	if (read_status == 0){
		LOG("%s: remote closed the socket during initial recv\n", __func__);
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;
		native_close_tcp_sock(sock);
		new_session->sock = -1;
		return NULL;
	}
	if (read_status == -1){
		LOG("%s: socket error receiving initial packet\n", __func__);
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;
		native_close_tcp_sock(sock);
		new_session->sock = -1;
		return NULL;
	}

	// Now the session is ready
	new_session->sock = sock;
	new_session->dead = false;
	new_session->abort = false;
	new_session->sending = false;
	new_session->recving = false;
	new_session->recv_ring_buf_start = 0;
	new_session->recv_ring_buf_used = 0;
	new_session->bytes_till_next_header = 0;
	*state = AEMU_POSTOFFICE_CLIENT_OK;
	*ptp_port = connect_packet.port;
	memcpy(ptp_mac, connect_packet.addr, 6);
	return new_session;
}

static void *ptp_connect(void *addr, int addrlen, const char *src_ptp_mac, int ptp_sport, const char *dst_ptp_mac, int ptp_dport, int *state){
	// Allocate memory
	struct ptp_session *new_session = NULL;
	lock_sock_alloc_mutex();
	for(int i = 0;i < NUM_PTP_SESSIONS;i++){
		if (ptp_sessions[i].sock == -1){
			new_session = &ptp_sessions[i];
			new_session->sock = 0;
			break;
		}
	}
	unlock_sock_alloc_mutex();
	if (new_session == NULL){
		*state = AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
		return NULL;
	}

	// Prepare init packet
	struct aemu_postoffice_init init_packet;
	init_packet.init_type = AEMU_POSTOFFICE_INIT_PTP_CONNECT;
	memcpy(init_packet.src_addr, src_ptp_mac, 6);
	init_packet.sport = ptp_sport;
	memcpy(init_packet.dst_addr, dst_ptp_mac, 6);
	init_packet.dport = ptp_dport;

	int sock = create_and_init_socket(addr, addrlen, (char *)&init_packet, sizeof(init_packet), __func__);

	if (sock < 0){
		*state = sock;
		new_session->sock = -1;
		return NULL;
	}

	// Consume the ack packet
	struct aemu_postoffice_ptp_connect connect_packet;
	bool abort = false;
	int read_status = native_recv_till_done(sock, (char *)&connect_packet, sizeof(connect_packet), false, &abort);
	if (read_status == 0){
		LOG("%s: remote closed the socket during initial recv\n", __func__);
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;
		native_close_tcp_sock(sock);
		new_session->sock = -1;
		return NULL;
	}
	if (read_status == -1){
		LOG("%s: socket error receiving initial packet\n", __func__);
		*state = AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK;
		native_close_tcp_sock(sock);
		new_session->sock = -1;
		return NULL;
	}

	// Now the session is ready
	new_session->sock = sock;
	new_session->dead = false;
	new_session->abort = false;
	new_session->sending = false;
	new_session->recving = false;
	new_session->recv_ring_buf_start = 0;
	new_session->recv_ring_buf_used = 0;
	new_session->bytes_till_next_header = 0;
	*state = AEMU_POSTOFFICE_CLIENT_OK;
	return new_session;
}

void *ptp_connect_v6(const struct aemu_post_office_sock6_addr *addr, const char *src_ptp_mac, int ptp_sport, const char *dst_ptp_mac, int ptp_dport, int *state){
	native_sock6_addr native_addr;
	to_native_sock6_addr(&native_addr, addr);

	return ptp_connect(&native_addr, sizeof(native_addr), src_ptp_mac, ptp_sport, dst_ptp_mac, ptp_dport, state);
}

void *ptp_connect_v4(const struct aemu_post_office_sock_addr *addr, const char *src_ptp_mac, int ptp_sport, const char *dst_ptp_mac, int ptp_dport, int *state){
	native_sock_addr native_addr;
	to_native_sock_addr(&native_addr, addr);

	return ptp_connect(&native_addr, sizeof(native_addr), src_ptp_mac, ptp_sport, dst_ptp_mac, ptp_dport, state);
}

int ptp_send(void *ptp_handle, const char *buf, int len, bool non_block){
	if (ptp_handle == NULL){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	struct ptp_session *session = (struct ptp_session *)ptp_handle;
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	if (len > AEMU_POSTOFFICE_PTP_BLOCK_MAX){
		LOG("%s: failed sending data, data too big, %d\n", __func__, len);
		return AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY;
	}

	struct aemu_postoffice_ptp_data header = {
		.size = len
	};

	session->sending = true;
	int send_status = native_send_till_done(session->sock, (char *)&header, sizeof(header), non_block, &session->abort);
	session->sending = false;
	if (send_status == NATIVE_SOCK_ABORTED){
		// getting aborted
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	if (send_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
		return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	}

	if (send_status < 0){
		LOG("%s: failed sending header\n", __func__);
		native_close_tcp_sock(session->sock);
		session->dead = true;
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	session->sending = true;
	send_status = native_send_till_done(session->sock, buf, len, false, &session->abort);
	session->sending = false;
	if (send_status == NATIVE_SOCK_ABORTED){
		// getting aborted
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	if (send_status < 0){
		LOG("%s: failed sending data\n", __func__);
		native_close_tcp_sock(session->sock);
		session->dead = true;
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	return AEMU_POSTOFFICE_CLIENT_OK;
}

static int ptp_drain_blocks_to_ring_buf(struct ptp_session *session){
	while(true){
		if (session->bytes_till_next_header == 0){
			struct aemu_postoffice_ptp_data header = {0};
			int peek_result = native_peek(session->sock, (char *)&header, sizeof(header));
			if (peek_result == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
				return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
			}
			if (peek_result == 0){
				LOG("%s: remote closed the socket\n", __func__);
				native_close_tcp_sock(session->sock);
				session->dead = true;
				return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
			}
			if (peek_result == -1){
				LOG("%s: failed peeking header\n", __func__);
				native_close_tcp_sock(session->sock);
				session->dead = true;
				return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
			}
			if (peek_result != sizeof(header)){
				return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
			}
			int recv_status = native_recv(session->sock, (char *)&header, sizeof(header));
			if (recv_status == 0){
				LOG("%s: remote closed the socket\n", __func__);
				native_close_tcp_sock(session->sock);
				session->dead = true;
				return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
			}
			if (recv_status == -1){
				LOG("%s: failed reading header\n", __func__);
				native_close_tcp_sock(session->sock);
				session->dead = true;
				return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
			}

			if (header.size > AEMU_POSTOFFICE_PTP_BLOCK_MAX){
				LOG("%s: remote sent unexpected amount of data\n", __func__);
				native_close_tcp_sock(session->sock);
				session->dead = true;
				return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
			}

			session->bytes_till_next_header = header.size;
		}

		int ring_buf_free = sizeof(session->recv_ring_buf) - session->recv_ring_buf_used;
		int ring_buf_end = (session->recv_ring_buf_start + session->recv_ring_buf_used) % sizeof(session->recv_ring_buf);
		int linear_size_from_end = sizeof(session->recv_ring_buf) - ring_buf_end;
		int to_append = ring_buf_free;
		if (to_append > session->bytes_till_next_header){
			to_append = session->bytes_till_next_header;
		}
		if (to_append > linear_size_from_end){
			to_append = linear_size_from_end;
		}
		if (to_append == 0){
			return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		}

		int recv_status = native_recv(session->sock, &session->recv_ring_buf[ring_buf_end], to_append);
		if (recv_status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
			return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
		}
		if (recv_status == 0){
			LOG("%s: remote closed the socket\n", __func__);
			native_close_tcp_sock(session->sock);
			session->dead = true;
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
		if (recv_status == -1){
			LOG("%s: failed reading data\n", __func__);
			native_close_tcp_sock(session->sock);
			session->dead = true;
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
		session->recv_ring_buf_used = session->recv_ring_buf_used + recv_status;
		session->bytes_till_next_header = session->bytes_till_next_header - recv_status;
	}
}

static int ptp_drain_blocks_to_ring_buf_locked(struct ptp_session *session){
	session->recving = true;
	lock_drain_mutex();
	int result = ptp_drain_blocks_to_ring_buf(session);
	unlock_drain_mutex();
	session->recving = false;
	return result;
}

int ptp_recv(void *ptp_handle, char *buf, int *len, bool non_block){
	if (ptp_handle == NULL){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	struct ptp_session *session = (struct ptp_session *)ptp_handle;
	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	while(true){
		if (session->abort){
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
		int drain_result = ptp_drain_blocks_to_ring_buf_locked(session);
		if (drain_result == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
			return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
		}
		if (drain_result == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
			if (non_block){
				break;
			}
			if (session->recv_ring_buf_used != 0){
				break;
			}
		}
		// yield so that on the PSP new data can get into the recv buffer
		delay(0);
	}

	if (session->recv_ring_buf_used == 0){
		return AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK;
	}

	int ring_buffer_consumed = consume_ring_buf((uint8_t *)buf, *len, (uint8_t *)session->recv_ring_buf, sizeof(session->recv_ring_buf), &session->recv_ring_buf_start, &session->recv_ring_buf_used);
	*len = ring_buffer_consumed;

	return AEMU_POSTOFFICE_CLIENT_OK;
}

void ptp_close(void *ptp_handle){
	if (ptp_handle == NULL){
		return;
	}

	struct ptp_session *session = (struct ptp_session *)ptp_handle;

	// abort on-going ops
	session->abort = true;

	// make sure we are clear of send/recv operations
	while (session->sending || session->recving){
		delay(2);
	}

	if (!session->dead)
		native_close_tcp_sock(session->sock);
	session->sock = -1;
}

void ptp_listen_close(void *ptp_listen_handle){
	if (ptp_listen_handle == NULL){
		return;
	}

	struct ptp_listen_session *session = (struct ptp_listen_session *)ptp_listen_handle;

	// abort on-going ops
	session->abort = true;

	// make sure we are clear of send/recv operations
	do{
		delay(50);
	}while(session->accepting);

	if (!session->dead)
		native_close_tcp_sock(session->sock);
	session->sock = -1;
}

int pdp_get_native_sock(void *pdp_handle){
	struct pdp_session *session = pdp_handle;
	return session->sock;
}

int ptp_get_native_sock(void *ptp_handle){
	struct ptp_session *session = ptp_handle;
	return session->sock;
}

int ptp_listen_get_native_sock(void *ptp_listen_handle){
	struct ptp_listen_session *session = ptp_listen_handle;
	return session->sock;
}

int ptp_peek_next_size(void *ptp_handle){
	struct ptp_session *session = ptp_handle;

	if (session->dead || session->abort){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	int drain_result = ptp_drain_blocks_to_ring_buf_locked(session);
	if (drain_result == AEMU_POSTOFFICE_CLIENT_SESSION_DEAD){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	// AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK

	return session->recv_ring_buf_used;
}

int ptp_is_dead(void *ptp_handle){
	if (ptp_handle == NULL){
		return 1;
	}

	struct ptp_session *session = (struct ptp_session *)ptp_handle;
	if (session->dead || session->abort){
		return 1;
	}

	if (native_hung_up(session->sock)){
		LOG("%s: the other side closed the listen socket\n", __func__);
		session->dead = true;
		native_close_tcp_sock(session->sock);
		return 1;
	}

	return 0;
}

int ptp_send_buf_not_full(void *ptp_handle){
	if (ptp_is_dead(ptp_handle)){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	struct ptp_session *session = ptp_handle;

	return native_send_buf_not_full(session->sock);
}

int ptp_listen_is_dead(void *ptp_listen_handle){
	if (ptp_listen_handle == NULL){
		return 1;
	}

	struct ptp_listen_session *session = (struct ptp_listen_session *)ptp_listen_handle;
	if (session->dead){
		return 1;
	}

	if (native_hung_up(session->sock)){
		LOG("%s: the other side closed the listen socket\n", __func__);
		session->dead = true;
		native_close_tcp_sock(session->sock);
		return 1;
	}

	return 0;
}

int ptp_listen_has_request(void *ptp_listen_handle){
	if (ptp_listen_handle == NULL){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	if (ptp_listen_is_dead(ptp_listen_handle)){
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}

	struct ptp_listen_session *session = (struct ptp_listen_session *)ptp_listen_handle;

	struct aemu_postoffice_ptp_connect connect_packet;
	int peek_result = native_peek(session->sock, (char *)&connect_packet, sizeof(connect_packet));
	if (peek_result == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK){
		return 0;
	}
	if (peek_result == 0){
		LOG("%s: the other side closed the listen socket\n", __func__);
		session->dead = true;
		native_close_tcp_sock(session->sock);
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	if (peek_result <= 0){
		LOG("%s: socket error\n", __func__);
		session->dead = true;
		native_close_tcp_sock(session->sock);
		return AEMU_POSTOFFICE_CLIENT_SESSION_DEAD;
	}
	if (peek_result != sizeof(connect_packet)){
		return 0;
	}
	return 1;
}
