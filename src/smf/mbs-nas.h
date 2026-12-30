/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef SMF_MBS_NAS_H
#define SMF_MBS_NAS_H

#include "ogs-nas-5gs.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* TS 24.501 clause 9.11.4.30, "MBS operation" field of one multicast MBS
 * session information entry. */
typedef enum {
    SMF_MBS_NAS_OPERATION_JOIN = 1,
    SMF_MBS_NAS_OPERATION_LEAVE = 2,
} smf_mbs_nas_operation_e;

/* Rejection cause "Insufficient resources" of a Received MBS information
 * (TS 24.501 clause 9.11.4.31, bits 6 to 8 of octet 4) */
#define SMF_MBS_NAS_CAUSE_INSUFFICIENT_RESOURCES 0x1
/* "User is not authorized to use MBS service" */
#define SMF_MBS_NAS_CAUSE_NOT_AUTHORIZED 0x2
/* "multicast MBS session has not started or will not start soon" */
#define SMF_MBS_NAS_CAUSE_NOT_STARTED 0x3
/* "User is outside of local MBS service area" */
#define SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA 0x4
/* "multicast MBS session is released" */
#define SMF_MBS_NAS_CAUSE_SESSION_RELEASED 0x6

/* One "multicast MBS session information" entry (TS 24.501 clause 9.11.4.30)
 * out of the Requested MBS container IE. */
typedef struct smf_mbs_nas_session_info_s {
    ogs_lnode_t lnode;

    /* true for an entry with a valid (non-reserved) MBS operation and a
     * TMGI: a TMGI-form entry, or an SSM-form entry once
     * smf_mbs_nas_session_info_set_tmgi() gave it the TMGI of its session. */
    bool recognized;

    /* An SSM-form entry with a valid MBS operation: its source and
     * destination IP addresses. */
    bool has_ssm;
    ogs_ssm_t ssm;

    smf_mbs_nas_operation_e operation;   /* valid only when recognized */
    ogs_tmgi_t tmgi;                     /* valid only when recognized;
                                           * tmgi.mbs_service_id is heap-allocated
                                           * (ogs_strdup()), same allocation
                                           * convention as
                                           * ogs_ngap_ASN_to_5gs_tmgi() */

    /* Set by the caller: the SMF has a multicast MBS session of the TMGI */
    bool mbs_sess_found;
    /* Set by the caller: a join of a session found that the UE is authorized
     * for and that the caller takes, or a leave of a session found that the
     * PDU session joined. Applied only once the request is accepted, and the
     * only entries the N2 SM information names. */
    bool accepted;
    /* Set by the caller for a join of a session found that it rejects, or for
     * the removal of the UE from a session: the Rejection cause of its Received
     * MBS information (0: none). */
    uint8_t rejection_cause;
    /* Set by the caller for an accepted join, or one rejected because the UE is
     * outside of it: the MBS service area given to the UE (NULL: none). */
    const ogs_mbs_service_area_t *service_area;
    /* Set by the caller: the MBS start time of an accepted join (0: none), or the MBS back-off timer, in seconds, of one rejected
     * with SMF_MBS_NAS_CAUSE_NOT_STARTED (0: none) */
    ogs_time_t start_time;
    uint32_t back_off;
    /* Set by the caller for an accepted join: the multicast session security context given to the UE (NULL: none) */
    const OpenAPI_mbs_security_context_t *security_context;
    /* Set by the caller for an entry of a location dependent MBS session:
     * the Area Session ID of the part the UE joins or leaves. */
    bool has_area_session_id;
    uint16_t area_session_id;
    /* Of a leave or a removal that the NG-RAN was told: whether the UE is out of the MBS session whatever the NG-RAN answers, how
     * many times it refused, and the QoS flows of the MBS session that it was to release (a bit for each QFI). */
    bool ue_left;
    int ran_refusals;
    char nid[OGS_NID_STRLEN+1];     /* of that MBS session, which may end before; empty without one */
    uint64_t released_qfi;
} smf_mbs_nas_session_info_t;

/*
 * Walk the buffer of a decoded Requested MBS container IE (TS 24.501 clause
 * 9.11.4.30) and add one smf_mbs_nas_session_info_t per multicast MBS
 * session information entry found to `list` (ogs_list_init()'d by this
 * function).
 *
 * serving_plmn_id completes a TMGI without MCC and MNC.
 *
 * Returns the number of entries added (0 for an empty/malformed container).
 */
int smf_mbs_nas_parse_requested_mbs_container(
        ogs_nas_requested_mbs_container_t *requested_mbs_container,
        const ogs_plmn_id_t *serving_plmn_id, ogs_list_t *list);

/* Gives an entry (an SSM-form one, or the removal of a UE) the TMGI of its
 * MBS session, which makes it recognized. */
void smf_mbs_nas_session_info_set_tmgi(smf_mbs_nas_session_info_t *info,
        const ogs_tmgi_t *tmgi);

void smf_mbs_nas_session_info_free(smf_mbs_nas_session_info_t *info);
/* Frees every entry of the list */
void smf_mbs_nas_session_info_list_free(ogs_list_t *list);

/*
 * Build the contents of the Received MBS container IE (TS 24.501 V19.8.0
 * clause 9.11.4.31) that answers the entries of a Requested MBS container, one
 * Received MBS information per recognized entry of `list`, in its order:
 *   - a join of an MBS Session this SMF holds (mbs_sess_found):
 *     "MBS join is accepted", with the service_area, the start_time and the
 *     security_context of the entry, if any;
 *   - a join that the caller rejects (rejection_cause): "MBS join is rejected"
 *     with that cause, and the service_area or the back_off of the entry, if
 *     any;
 *   - a join of a TMGI it holds no MBS Session for: "MBS join is rejected"
 *     with the Rejection cause "Session context not found";
 *   - a leave: "Remove UE from multicast MBS session".
 * An entry that is not recognized names no TMGI and has no information.
 *
 * Returns the number of Received MBS informations; with at least one,
 * *buffer is ogs_malloc()ed (the caller ogs_free()s it) and *length is its
 * length in octets; with none, *buffer is NULL and *length 0.
 */
int smf_mbs_nas_build_received_mbs_container(
        ogs_list_t *list, uint8_t **buffer, uint16_t *length);

/*
 * Build the contents of the Received MBS container IE that gives a UE the
 * updated MBS service area of the multicast MBS session of `tmgi`: one
 * Received MBS information with "MBS service area update".
 *
 * Returns 1 with *buffer ogs_malloc()ed and *length set; 0, with *buffer NULL,
 * when there is no area or it does not fit in the IE.
 */
int smf_mbs_nas_build_service_area_update(const ogs_tmgi_t *tmgi,
        const ogs_mbs_service_area_t *area, uint8_t **buffer, uint16_t *length);

/*
 * The same with "MBS security information update" and the MBS security container of \p context; 0 when it has no MSK.
 */
int smf_mbs_nas_build_security_update(const ogs_tmgi_t *tmgi,
        const OpenAPI_mbs_security_context_t *context, uint8_t **buffer, uint16_t *length);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_NAS_H */
