// SPDX-License-Identifier: GPL-3.0-only
#ifndef __ENET_H
#define __ENET_H

#include <stdbool.h>

#include "postoffice_client.h"
#include "mutex_impl.h"

int init_enet(); // returns 0 on success, -1 on error
void deinit_enet();

void *connect_enet(const struct aemu_post_office_sock_addr *addr4, const struct aemu_post_office_sock6_addr *addr6, int channels, bool (*abort_connection)(void *arg), void *abort_connection_arg); // returns a handle on success, NULL on error
void close_enet(void *handle);

int recv_enet(void *handle, char *buf, int buf_size, int channel); // filled size on success, AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK when there is no packet, 0 on remote disconnected, -1 on error, note that this wrapper operates in stream mode
int peek_enet(void *handle, char *buf, int buf_size, int channel); // filled size on success, AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK when there is no packet, 0 on remote disconnected, -1 on error
int send_enet(void *handle, const char *buf, int buf_size, int channel, bool reliable); // buffer size on success, AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK when a new packet cannot be allocated, -1 on error

bool is_disconnected_enet(void *handle);
bool is_reliable_flushed_enet(void *handle);
int silent_ms_enet(void *handle); // since the server last sent anything, -1 when not connected

// Connections that ended without close_enet: remote disconnects, timeouts.
void enet_drop_counts(unsigned int *remote, unsigned int *timeouts);
// Failed socket calls since launch that did not end a connection, and those that did.
struct enet_health{
	unsigned int service_errors;
	unsigned int send_errors;
	unsigned int given_up;
	int last_error; // WSAGetLastError / errno of the latest one
};
void enet_health_counts(struct enet_health *out);
bool enet_should_give_up(double failing_since, double now, int error);
void enet_test_fail_service(int calls, int error); // unit tests: the next service calls fail

int pump_enet(); // 0 on success, 1 on idle, -1 on error, this has to be called regularly for enet processing

#endif
