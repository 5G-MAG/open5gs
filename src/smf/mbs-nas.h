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

#ifdef __cplusplus
extern "C" {
#endif

/* The hooks that smf_mbs_nas_build_received_mbs_container() calls with its list before it builds the container, so that the entries
 * of the joins it accepts get their security_container and their start time from the MBS sessions this SMF holds. Each is added
 * where the first thing it gives is stored (a security context, a start time), so that this file needs nothing of the SMF context
 * (a unit test links it alone); one that is added again is called once. */
#define SMF_MBS_NAS_MAX_CONTAINER_HOOKS 4
typedef void (*smf_mbs_nas_container_hook_f)(ogs_list_t *list);
void smf_mbs_nas_set_container_hook(smf_mbs_nas_container_hook_f hook);

/* TS 24.501 clause 9.11.4.30, "MBS operation" field of one multicast MBS
 * session information entry. */
typedef enum {
    SMF_MBS_NAS_OPERATION_JOIN = 1,
    SMF_MBS_NAS_OPERATION_LEAVE = 2,
    /* Not an operation of a UE: the network gives the UE the updated security information of a multicast MBS session
     * it joined (the Received MBS information with the decision "MBS security information update"). */
    SMF_MBS_NAS_OPERATION_SECURITY_UPDATE = 3,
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

    /* The MBS security container of the Received MBS information of this entry (TS 24.501 V19.9.0 clause 9.11.4.31): the
     * number of MBS security keys sets and the sets. It follows the TMGI and sets MSCI. The hook of
     * smf_mbs_nas_set_container_hook() gives it to a join that is accepted, and the caller that tells the UE the security
     * information update (SMF_MBS_NAS_OPERATION_SECURITY_UPDATE, decision "MBS security information update") sets it.
     * NULL, with length 0, for none; freed, after it is overwritten, with the entry. */
    uint8_t *security_container;
    uint16_t security_container_len;

    /* The MBS start time of the Received MBS information of this entry: the six octets of the Time Zone and Time information
     * element without its time zone (TS 24.501 V19.9.0 clause 9.11.4.31). Set by a hook for a join that is accepted before the
     * session starts; it sets the MBS timer indication and follows the TMGI. */
    bool has_start_time;
    uint8_t start_time[6];

    /* Set by the caller for a join of a session found that it refuses: the
     * Rejection cause of its Received MBS information (TS 24.501 V19.9.0
     * clause 9.11.4.31; 0: none, the join is accepted). */
    uint8_t rejection_cause;

    /* Set by the caller with the cause SMF_MBS_NAS_CAUSE_NOT_STARTED: the MBS back-off timer value of the Received MBS information, the
     * octet of the GPRS timer 3 (TS 24.501 V19.9.0 clause 9.11.4.31; it sets the MBS timer indication and follows the MBS service area). */
    bool has_back_off;
    uint8_t back_off;

    /* Set by the caller's own correlation step (gsm_handle_pdu_session_
     * modification_request(), src/smf/gsm-handler.c), NOT by
     * smf_mbs_nas_parse_requested_mbs_container() itself -- this parser has
     * no access to this SMF's own smf_mbs_sess_t registry and cannot set it.
     * Left false (its default, ogs_calloc()) until the caller confirms
     * smf_mbs_sess_find_by_tmgi() actually found a live MBS Session Context
     * for this entry's own TMGI. Exists so a downstream consumer building
     * NGAP content (ngap_build_pdu_session_resource_modify_request_
     * transfer(), src/smf/ngap-build.c) can tell "this entry was
     * syntactically valid" (recognized) apart from "this SMF actually has a
     * session to report" (mbs_sess_found) -- reporting a join for a TMGI
     * this 5GC holds no MBS Session Context for at all would be
     * spec-incoherent content sent to a real gNB, not merely an internal
     * bookkeeping gap. */
    bool mbs_sess_found;
    /* The NID of the MBS session, remembered while the MBS session is there (smf_mbs_nas_session_info_remember_nid()), because the
     * N2 SM information that names the MBS session goes out after it may have ended: the MBS Session ID has the NID of the MBS session
     * that the UE was in. Empty for none. */
    char nid[12];
    /* Set by the caller: a join of a session found that the UE is authorized
     * for and that the caller takes, or a leave of a session found that the
     * PDU session joined. Applied only once the request is accepted, and the
     * only entries the N2 SM information names. */
    bool accepted;
    /* Set by the caller for an accepted join, and for one that is rejected because the session has not started: the MBS service area
     * given to the UE (NULL: none). */
    const ogs_mbs_service_area_t *service_area;
    /* Set by the caller for a session of another MB-SMF, whose MBS service area it holds as the text that the MB-SMF reported: the area that
     * \p service_area names, which the entry owns (freed with the list). */
    ogs_mbs_service_area_t *service_area_copy;
    /* Set by the caller for an entry of a location dependent MBS session:
     * the Area Session ID of the part the UE joins or leaves. */
    bool has_area_session_id;
    uint16_t area_session_id;
} smf_mbs_nas_session_info_t;

/*
 * Walk the buffer of a decoded Requested MBS container IE (TS 24.501 clause
 * 9.11.4.30) and add one smf_mbs_nas_session_info_t per multicast MBS
 * session information entry found to `list` (ogs_list_init()'d by this
 * function).
 *
 * Returns the number of entries added (0 for an empty/malformed container).
 */
int smf_mbs_nas_parse_requested_mbs_container(
        ogs_nas_requested_mbs_container_t *requested_mbs_container,
        ogs_list_t *list);

/* Free every entry added by smf_mbs_nas_parse_requested_mbs_container(). */
/* Gives an SSM-form entry the TMGI of the MBS session of its SSM, which
 * makes it recognized. */
void smf_mbs_nas_session_info_set_tmgi(smf_mbs_nas_session_info_t *info,
        const ogs_tmgi_t *tmgi);

/* Remembers the NID of the MBS session of \p info (NULL: it has none) */
void smf_mbs_nas_session_info_remember_nid(smf_mbs_nas_session_info_t *info, const char *nid);

void smf_mbs_nas_session_info_list_free(ogs_list_t *list);

/* Whether the N2 SM information that goes with the answer to the entries names an MBS session: a join that the SMF accepts, or a leave,
 * of an MBS session it holds. A request none of whose entries is one (the joins are all rejected) has no N2 SM information. */
bool smf_mbs_nas_names_session_to_ngran(ogs_list_t *list);

/*
 * Build the contents of the Received MBS container IE (TS 24.501 V19.8.0
 * clause 9.11.4.31) that answers the entries of a Requested MBS container, one
 * Received MBS information per recognized entry of `list`, in its order:
 *   - a join of an MBS Session this SMF holds (mbs_sess_found):
 *     "MBS join is accepted", with the service_area of the entry, if any;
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

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_NAS_H */
