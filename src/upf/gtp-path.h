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

typedef struct ogs_pkbuf_s ogs_pkbuf_t;
typedef struct upf_mbs_sess_s upf_mbs_sess_t;

void upf_gtpv1_receive_buffer_for_mbs_sess(ogs_pkbuf_t *recvbuf, upf_mbs_sess_t *mbs_sess);

/* An IP packet that the UPF itself gives to a PDU session (the PIM of a 5G VN group): it goes down by the DL PDR of the session for the core. */
bool upf_gtpv1_send_to_session(upf_sess_t *sess, const uint8_t *packet, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* UPF_GTP_PATH_H */
