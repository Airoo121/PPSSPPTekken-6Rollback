#ifndef __POSTOFFICE_CLIENT_H
#define __POSTOFFICE_CLIENT_H

#include <stdbool.h>
#include <stdint.h>

// current limits on send/recv calls
#define AEMU_POSTOFFICE_PDP_BLOCK_MAX (10 * 1024)
#define AEMU_POSTOFFICE_PTP_BLOCK_MAX (50 * 1024)

enum aemu_postoffice_client_errors {
	AEMU_POSTOFFICE_CLIENT_OK = 0,
	AEMU_POSTOFFICE_CLIENT_UNKNOWN = -1,
	AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY = -2,
	AEMU_POSTOFFICE_CLIENT_SESSION_DEAD = -3,
	AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK = -4,
	AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC = -5,
	AEMU_POSTOFFICE_CLIENT_SESSION_NETWORK = -6
};

struct aemu_post_office_sock_addr{
	uint32_t addr; // network order
	uint16_t port; // network order
};

struct aemu_post_office_sock6_addr{
	uint8_t addr[16]; // network order
	uint16_t port; // network order
};

#ifdef __cplusplus
extern "C" {
#endif

int aemu_post_office_init();

/*
 * Thread safety:
 * multiple threads can perform create/listen/connect
 * only one thread at a time can accept on a created socket
 * only one thread at a time can send on a created socket
 * only one thread at a time can recv/peek on a created socket
 * only one thread at a time can close a created socket
 *
 * violating the above yields undefined results
 */

void *pdp_create_v6(const struct aemu_post_office_sock6_addr *addr, const char *pdp_mac, int pdp_port, int *state);
void *pdp_create_v4(const struct aemu_post_office_sock_addr *addr, const char *pdp_mac, int pdp_port, int *state);
void pdp_delete(void *pdp_handle);
int pdp_send(void *pdp_handle, const char *pdp_mac, int pdp_port, const char *buf, int len, bool non_block);
// Per-packet ENet reliability override: when the session uses ENet, sends this
// datagram reliably (true, e.g. control/lobby) or unreliably/unsequenced (false,
// e.g. redundant rollback input batches). Ignored on TCP sessions.
int pdp_send_ex(void *pdp_handle, const char *pdp_mac, int pdp_port, const char *buf, int len, bool non_block, bool enet_reliable);
int pdp_recv(void *pdp_handle, char *pdp_mac, int *pdp_port, char *buf, int *len, bool non_block);
int pdp_peek_packet(void *pdp_handle, char *pdp_mac, int *pdp_port, char *buf, int *len);
int pdp_peek_next_size(void *pdp_handle);
int pdp_buffered_data_size(void *pdp_handle);
int pdp_send_buf_not_full(void *pdp_handle);
int pdp_is_dead(void *ptp_handle);
void *ptp_listen_v6(const struct aemu_post_office_sock6_addr *addr, const char *ptp_mac, int ptp_port, int *state);
void *ptp_listen_v4(const struct aemu_post_office_sock_addr *addr, const char *ptp_mac, int ptp_port, int *state);
void *ptp_accept(void *ptp_listen_handle, char *ptp_mac, int *ptp_port, bool nonblock, int *state);
void *ptp_connect_v6(const struct aemu_post_office_sock6_addr *addr, const char *src_ptp_mac, int ptp_sport, const char *dst_ptp_mac, int ptp_dport, int *state);
void *ptp_connect_v4(const struct aemu_post_office_sock_addr *addr, const char *src_ptp_mac, int ptp_sport, const char *dst_ptp_mac, int ptp_dport, int *state);
int ptp_send(void *ptp_handle, const char *buf, int len, bool non_block);
int ptp_recv(void *ptp_handle, char *buf, int *len, bool non_block);
void ptp_close(void *ptp_handle);
void ptp_listen_close(void *ptp_listen_handle);
int ptp_peek_next_size(void *ptp_handle);
int ptp_send_buf_not_full(void *pdp_handle);
int ptp_listen_has_request(void *pdp_listen_handler);
int ptp_is_dead(void *ptp_handle);

// When enabled, a PDP session whose relay TCP connection fails while receiving
// reconnects with the same init packet and keeps its native socket number, so
// callers keep their handle and identity. Data in flight is lost, as with UDP.
// Needs dup2 (POSIX); elsewhere the session dies as before. Also enables TCP
// keepalive on PDP connections so a silently closed connection is detected.
void aemu_post_office_set_pdp_revive(bool enabled);
unsigned int aemu_post_office_pdp_revives(void);
// This session dies when its connection does. For owners that reconnect without
// blocking: a revive connects on the calling thread.
void aemu_post_office_pdp_disable_revive(void *pdp_handle);
// Bytes received on a PDP session's relay stream so far (wraps).
unsigned int aemu_post_office_pdp_bytes_received(void *pdp_handle);
// Reconnect a PDP session that stays silent although its peer is sending.
// Skips the error budget but never runs under an in-flight operation.
bool aemu_post_office_pdp_force_revive(void *pdp_handle);
// Upload progress of a PDP session's relay stream (see native_tcp_tx_progress).
bool aemu_post_office_pdp_tx_progress(void *pdp_handle, uint64_t *acked, uint32_t *inflight);
// Milliseconds since the server last sent anything on a UDP relay session, -1 over TCP.
int aemu_post_office_pdp_server_silent_ms(void *pdp_handle);
// Take the first complete buffered datagram whose payload starts with the 4
// bytes at `magic`, wherever it is queued; other datagrams keep their order.
int aemu_post_office_pdp_take_marked(void *pdp_handle, const char *magic, char *pdp_mac, int *pdp_port, char *buf, int *len);
// Look at the index-th complete buffered datagram (0 = oldest) and leave everything
// queued. WOULD_BLOCK past the last one, DATA_TRUNC when it is larger than *len.
int aemu_post_office_pdp_peek_at(void *pdp_handle, int index, char *pdp_mac, int *pdp_port, char *buf, int *len);

// Crowded lobbies (RollbackPSPTekken v1.0.4). The relay closes a session once
// ~500 KB waits for it, and in a full Battle Lobby every player sends to every
// other several times a second. Call pdp_pump often from a background thread:
// it moves waiting relay data off every live PDP session's connection into its
// receive buffer, so nothing piles up on the relay while the game is busy.
// A full buffer drops queued datagrams as a UDP buffer would, never the oldest
// (the game may have peeked it) and never ones starting with the keep magic.
// The pump only records stream errors; the next foreground receive acts on
// them. Returns the sessions pumped, or -1 when a foreground call held the lock.
int aemu_post_office_pdp_pump(void);
// Datagrams whose payload starts with these 4 bytes are never dropped (NULL: none).
void aemu_post_office_set_pdp_keep_magic(const char *magic);
// Most bytes a session keeps queued (0 = the whole buffer).
void aemu_post_office_pdp_set_recv_limit(void *pdp_handle, int bytes);

struct aemu_post_office_pdp_stats{
	uint16_t port;
	bool dead;
	int queued_bytes;
	int peak_queued_bytes;
	int limit_bytes;
	unsigned int dropped_datagrams;
	unsigned int dropped_bytes;
	unsigned int pumped_bytes;
	unsigned int received_bytes;
	// Stream errors (the relay closed or broke the connection).
	unsigned int failures;
};
bool aemu_post_office_pdp_stats(void *pdp_handle, struct aemu_post_office_pdp_stats *out);
// By session slot (0..NUM_PDP_SESSIONS-1); false for an unused slot.
bool aemu_post_office_pdp_stats_at(int index, struct aemu_post_office_pdp_stats *out);

// Network test simulator (RollbackPSPTekken v1.0.5; off unless a test sets it).
// Every PDP send is held back delay_ms before it is written to the relay, in
// order. retransmit_per_mille of the datagrams behave like a TCP segment that
// was lost and resent (+250 ms), holding back the ones after it, as the relay's
// TCP stream would. 0, 0 sends at once again (after the held ones).
void aemu_post_office_set_send_netsim(int delay_ms, int retransmit_per_mille);
// Sends held datagrams that are due on every session. Call every few ms (the
// relay pump does) so a datagram goes out on time even if nothing follows it.
void aemu_post_office_netsim_tick(void);

// UDP relay (PPSSPP v2.0 "Connect to adhoc server using UDP (ENet) instead of
// TCP"), PDP sessions only. enable_enet starts or stops ENet; while it runs,
// aemu_post_office_pump_enet must be called every millisecond or so (it
// services the connection). pdp_create_v4_transport with enet tries UDP
// first; if the relay does not answer, it uses TCP, and so do later sessions
// until ENet is enabled again. enet_reliable resends lost datagrams.
int aemu_post_office_enable_enet(bool enabled);
bool aemu_post_office_enet_available(void);
int aemu_post_office_pump_enet(void); // 0 worked, 1 idle, -1 error
void *pdp_create_v4_transport(const struct aemu_post_office_sock_addr *addr, const char *pdp_mac, int pdp_port, bool enet, bool enet_reliable, int *state);
bool aemu_post_office_pdp_is_enet(void *pdp_handle);
unsigned int aemu_post_office_enet_sessions(void);
unsigned int aemu_post_office_enet_fallbacks(void);
// ENet connections (relay and lobby) the remote side ended, and that timed out.
void aemu_post_office_enet_drops(unsigned int *remote, unsigned int *timeouts);
// Since launch: failed ENet socket calls (tolerated / ended the connection) with
// the latest system error, and why PDP sessions were reconnected.
struct aemu_post_office_link_health{
	unsigned int service_errors, send_errors, given_up;
	int last_error;
	unsigned int revives_send, revives_receive, revives_forced, bad_headers;
};
void aemu_post_office_link_health(struct aemu_post_office_link_health *out);

int pdp_get_native_sock(void *pdp_handle);
int ptp_get_native_sock(void *ptp_handle);
int ptp_listen_get_native_sock(void *ptp_listen_handle);
int ptp_listen_is_dead(void *ptp_listen_handle);

#ifdef __cplusplus
}
#endif

#endif
