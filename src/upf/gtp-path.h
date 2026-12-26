/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef UPF_GTP_PATH_H
#define UPF_GTP_PATH_H

#include "ogs-tun.h"
#include "ogs-gtp.h"

#ifdef __cplusplus
extern "C" {
#endif

int upf_gtp_init(void);
void upf_gtp_final(void);

int upf_gtp_open(void);
/* Sets the TTL of the multicast G-PDUs an IPv4 N3 socket sends (N3mb) */
int upf_gtp_set_n3mb_ttl(ogs_sock_t *sock, uint8_t ttl);
void upf_gtp_close(void);

/* A GTP-U packet of the socket \p fd, NULL when there is none */
ogs_pkbuf_t *upf_gtp_recv(ogs_socket_t fd);
/* A packet with the same octets that shares no memory with \p pkbuf, NULL when no buffer is left */
ogs_pkbuf_t *upf_gtp_duplicate(const ogs_pkbuf_t *pkbuf);

typedef struct ogs_pkbuf_s ogs_pkbuf_t;
typedef struct upf_mbs_sess_s upf_mbs_sess_t;

void upf_gtpv1_receive_buffer_for_mbs_sess(ogs_pkbuf_t *recvbuf, upf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* UPF_GTP_PATH_H */
