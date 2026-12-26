/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_NAMF_EVTS_H
#define AMF_NAMF_EVTS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An Area Of Interest: the union of its TAIs, NR cells and gNBs */
typedef struct amf_aoi_gnb_s {
    ogs_plmn_id_t   plmn_id;
    uint32_t        gnb_id;
    uint8_t         bit_length;
} amf_aoi_gnb_t;

typedef struct amf_aoi_s {
    uint32_t        id;                 /* unique in the AMF, never 0 */
    int             num_of_tai;
    ogs_5gs_tai_t   *tai;
    int             num_of_nr_cgi;
    ogs_nr_cgi_t    *nr_cgi;
    int             num_of_gnb;
    amf_aoi_gnb_t   *gnb;
} amf_aoi_t;

void amf_evts_init(void);
void amf_evts_final(void);

/* Namf_EventExposure on the "subscriptions" collection and on an individual subscription */
void amf_namf_evts_handle_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
void amf_namf_evts_handle_update(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
void amf_namf_evts_handle_delete(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The location, the registration or the connection of the UE may have changed */
void amf_evts_ue_changed(amf_ue_t *amf_ue);
/* The current location of the UE cannot be known: it does not answer the paging, or its NG-RAN node does not tell it */
void amf_evts_ue_not_located(amf_ue_t *amf_ue);
/* The context of the UE goes away; \p new_amf_ue is the one that replaces it, or NULL */
void amf_evts_ue_removed(amf_ue_t *amf_ue, amf_ue_t *new_amf_ue);

/* The subscriptions of a UE that goes to another AMF: what the old one transfers, that it is transferred, and what the new
 * one does with it (amf_ue_t.transferred_event_subscription_list) */
OpenAPI_list_t *amf_evts_transferred_list(amf_ue_t *amf_ue);
void amf_evts_transferred_list_free(OpenAPI_list_t *list);
void amf_evts_ue_transferred(amf_ue_t *amf_ue);
void amf_evts_take_over(amf_ue_t *amf_ue);

void amf_evts_timer_expired(uint32_t subscription_id);
/* The consumer answered that it knows nothing of the subscription */
void amf_evts_consumer_is_gone(uint32_t subscription_id);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_EVTS_H */
