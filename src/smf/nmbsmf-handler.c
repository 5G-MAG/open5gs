/*
 * 5G-MAG Reference Tools
 * Copyright (C) 2023 iTEAM UPV <borieher@iteam.upv.es>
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

#include "ogs-proto.h"

#include "sbi-path.h"
#include "mbs-aoi.h"
#include "namf-build.h"
#include "pfcp-path.h"
#include "ngap-build.h"
#include "nmbsmf-handler.h"
#include "n4mb-handler.h"
#include "mbs-pcf.h"
#include "mbs-chf.h"
#include "mbs-update.h"
#include "mbs-aoi.h"
#include "mbs-session-id.h"
#include "mbs-subsc.h"
#include "mbs-ctxsubsc.h"
#include "mbs-n3mb.h"
#include "mbs-legs.h"
#include "mbs-n19mb.h"
#include "mbs-indiv.h"
#include "mbs-security.h"
#include "mbs-removal.h"
#include "mbs-timer.h"
#include "mbs-tmgi.h"
#include "namf-handler.h"
#include "mbs-activity.h"
#include "mbs-redirect.h"
#include "mbs-http.h"
#include "mbs-features.h"

static bool smf_nmbsmf_parse_tai(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_tai_t *tai, OpenAPI_tai_t *api_tai);
static bool smf_nmbsmf_parse_ncgi(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_ncgi_t *ncgi, OpenAPI_ncgi_t *api_ncgi);
static bool smf_nmbsmf_parse_geographic_area(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_geographic_area_t *geog_area,
                                            OpenAPI_geographic_area_t *api_geog_area);
static bool smf_nmbsmf_parse_civic_address(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_civic_address_t *civic_addr,
                                            OpenAPI_civic_address_t *api_civic_addr);

/* Nmbsmf_TMGI Service API */

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.2.2.2 - Nmbsmf_TMGI Service API - TMGI Allocate service operation
 */
bool smf_nmbsmf_handle_tmgi_allocate(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    // TODO (borieher): Not handling the 307 Temporary Redirect and 308 Permanent Redirect errors for now
    ogs_debug("TMGI allocate request received");

    OpenAPI_tmgi_allocate_t *TmgiAllocate = NULL;

    ogs_tmgi_t tmgi_received;
    ogs_tmgi_t *tmgi_found = NULL;
    ogs_tmgi_t *tmgi_allocated = NULL;

    OpenAPI_tmgi_allocated_t *TmgiAllocated = NULL;
    OpenAPI_list_t *tmgi_list = NULL;
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_tmgi_t *Tmgi_received = NULL;
    OpenAPI_tmgi_t *Tmgi_copy = NULL;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(message);

    char *expiration_time = NULL;

    memset(&sendmsg, 0, sizeof(sendmsg));

    int rv = OGS_OK;

    TmgiAllocate = message->TmgiAllocate;

    if (!TmgiAllocate) {
        ogs_error("TMGI Allocate: No TmgiAllocate");
        // Extracted from the OpenAPI spec, not the 3GPP TS
        // TmgiAllocate must be present, send error (400)
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Allocate failed, no TmgiAllocate",  NMBSMF_TMGI_MANDATORY_IE_MISSING,
            "/TmgiAllocate");
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TS 29.532 V19.3.0 clause 6.1.6.2.2: tmgiList is an array(Tmgi) of 1..N */
    if (!TmgiAllocate->is_tmgi_number && (!TmgiAllocate->tmgi_list || !TmgiAllocate->tmgi_list->count)) {
        ogs_error("TMGI Allocate: no tmgi_number or tmgi_list present");
        // tmgi_number or tmgi_list should be present, send error (400 + MANDATORY_IE_MISSING)
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Mandatory IE missing", "Requested TMGI Allocate failed, no [tmgiNumber] nor [tmgiList] present",
            NMBSMF_TMGI_MANDATORY_IE_MISSING, "/tmgiNumber");
        rv = OGS_ERROR;
        goto cleanup;
    }

    // Error checking for TmgiAllocate->tmgi_list
    if (TmgiAllocate->tmgi_list) {
        OpenAPI_list_for_each(TmgiAllocate->tmgi_list, node) {
            if (!node->data)
                continue;

            Tmgi_received = node->data;
            ogs_sbi_parse_tmgi(&tmgi_received, Tmgi_received);
            tmgi_found = smf_tmgi_find_by_tmgi(&tmgi_received);

            // TS 29.532 V19.3.0 cl. 6.1.3.2.3.1: "UNKNOWN_TMGI, if the TMGI to be refreshed is expired or not found in the MB-SMF."
            if (!tmgi_found || smf_tmgi_is_expired(tmgi_found)) {
                ogs_error("TMGI Allocate: refresh error, TMGI not present or expired");
                // TMGI not found: the other MB-SMF of the NF set when one is configured, else 404 + UNKNOWN_TMGI
                if (!smf_mbs_redirect_answer(stream, message, false)) {
                    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                        message, "Unknown TMGI", "Requested TMGI Allocate (refresh) failed, TMGI expired or cannot be found",
                        NMBSMF_TMGI_UNKNOWN_TMGI);
                }
                rv = OGS_ERROR;
                goto cleanup;
            }
        }
    }

    // Error checking for TmgiAllocate->tmgi_number
    if (TmgiAllocate->is_tmgi_number) {
        /* The ceiling is the smaller of what the attribute may carry and what this MB-SMF could ever
         * hold: a tmgiNumber above either is a request that no amount of waiting would satisfy, which
         * is what TS 29.532 V19.3.0 table 6.1.3.2.3.1-3 answers with 403 MANDATORY_IE_INCORRECT in the
         * else branch below. Being merely unsatisfiable right now is a different answer, handled inside. */
        if (TmgiAllocate->tmgi_number >= NMBSMF_TMGI_MIN_TMGI_NUMBER &&
                TmgiAllocate->tmgi_number <=
                    ogs_min(NMBSMF_TMGI_MAX_TMGI_NUMBER, ogs_global_conf()->max.mbs.tmgis)) {

            // Check the number of TMGIs available, after releasing any whose advertised
            // expiration time has passed -- see smf_tmgi_reclaim_expired().
            if ((smf_tmgi_count() + TmgiAllocate->tmgi_number) > ogs_global_conf()->max.mbs.tmgis)
                smf_tmgi_reclaim_expired();

            if ((smf_tmgi_count() + TmgiAllocate->tmgi_number) > ogs_global_conf()->max.mbs.tmgis) {
                ogs_error("TMGI Allocate: Cannot allocate %d TMGIs", TmgiAllocate->tmgi_number);
                /* 500, not 403: the request is within the ceiling checked above, so it is a valid request
                 * that cannot be met at this moment, and repeating it later may succeed once TMGIs are
                 * released. TS 29.532 V19.3.0 table 6.1.3.2.3.1-3 lists no application error for this
                 * case, so the status comes from the common table.
                 *
                 * TS 29.500 V19.7.1 table 5.2.7.2-1, row INSUFFICIENT_RESOURCES, gives "500 Internal
                 * Server Error" for "The request is rejected due to insufficient resources." */
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                    message, "Insufficient resources", "Cannot allocate [tmgiNumber] of TMGIs",
                    NMBSMF_TMGI_INSUFFICIENT_RESOURCES);
                rv = OGS_ERROR;
                goto cleanup;
            }
        } else {
            ogs_error("TMGI Allocate: allocate error, incorrect number in tmgi_number");
            /* 403 Forbidden, not 400: TS 29.532 V19.3.0 table 6.1.3.2.3.1-3, the POST /tmgi response
             * table, maps MANDATORY_IE_INCORRECT, "if the required TMGI number for TMGI allocation is
             * not valid," to 403 Forbidden. */
            smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                message, "Mandatory IE incorrect", "Requested TMGI Allocate failed, incorrect number in [tmgiNumber]",
                NMBSMF_TMGI_MANDATORY_IE_INCORRECT, "/tmgiNumber");
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    expiration_time = smf_tmgi_gen_expiration_time(smf_mbs_tmgi_validity());

    tmgi_list = OpenAPI_list_create();

    // Perform the TMGI refresh operation for TmgiAllocate->tmgi_list
    if (TmgiAllocate->tmgi_list) {
        OpenAPI_list_for_each(TmgiAllocate->tmgi_list, node) {
            if (!node->data)
                continue;

            Tmgi_received = node->data;
            ogs_sbi_parse_tmgi(&tmgi_received, Tmgi_received);
            tmgi_found = smf_tmgi_find_by_tmgi(&tmgi_received);

            if (tmgi_found) {
                // TMGI present, refresh the expiration_time
                ogs_free(tmgi_found->expiration_time);
                tmgi_found->expiration_time = ogs_strdup(expiration_time);

                                // Refreshed TMGIs go into the outgoing tmgi_list too. TmgiAllocated.tmgiList is required
                                // with minItems: 1, and TS 29.532 Table 6.1.3.2.3.1-3 says the response "shall contain the
                                // list of the TMGI(s) and their new expiration time" for refresh flows as well, so a
                                // pure-refresh request carrying no tmgiNumber would otherwise return an empty, schema-
                                // invalid list and drop the refresh confirmation.
                Tmgi_copy = ogs_sbi_build_tmgi(tmgi_found);
                OpenAPI_list_add(tmgi_list, Tmgi_copy);
            }
        }
    }

    // Perform the TMGI allocate operation for TmgiAllocate->tmgi_number
    if (TmgiAllocate->tmgi_number) {
        int i;
        for (i = 0; i < TmgiAllocate->tmgi_number; i++) {
            tmgi_allocated = smf_tmgi_allocate(expiration_time);
            if (!tmgi_allocated) {
                ogs_error("TMGI Allocate: smf_tmgi_allocate() failed");
                /* TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error":
                 * "The request is rejected due to generic error condition in the NF." */
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                    message, "System failure", "Cannot allocate a TMGI",
                    NMBSMF_TMGI_SYSTEM_FAILURE);
                OpenAPI_list_for_each(tmgi_list, node)
                    OpenAPI_tmgi_free(node->data);
                OpenAPI_list_free(tmgi_list);
                tmgi_list = NULL;
                rv = OGS_ERROR;
                goto cleanup;
            }
            Tmgi_copy = ogs_sbi_build_tmgi(tmgi_allocated);
            OpenAPI_list_add(tmgi_list, Tmgi_copy);
        }
    }

    /* TS 29.532 V19.3.0 table 6.1.6.2.3-1, row nid: "When present, this IE shall contain the NID, which together
     * with the PLMN ID included in the TMGIs, identifies the SNPN which allocated the TMGIs." Present when the
     * MB-SMF belongs to an SNPN (smf.nid), absent for a PLMN. */
    TmgiAllocated = OpenAPI_tmgi_allocated_create(tmgi_list, ogs_strdup(expiration_time),
            smf_own_nid() ? ogs_strdup(smf_own_nid()) : NULL);

    smf_tmgi_expiry_schedule();

    /*********************************************************************
     * Send HTTP_STATUS_OK (/nmbsmf-tmgi/v1/tmgi) to the consumer NF
     *********************************************************************/

    sendmsg.TmgiAllocated = TmgiAllocated;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);

    ogs_assert(response);

    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

cleanup:
    if (expiration_time)
        ogs_free(expiration_time);

    if (TmgiAllocated) {
        OpenAPI_tmgi_allocated_free(TmgiAllocated);
        tmgi_list = NULL;
    }

    if (rv == OGS_OK)
        return true;
    else
        return false;
}

static bool all_digits(const char *text, size_t min, size_t max)
{
    size_t len = text ? strlen(text) : 0, i;

    if (len < min || len > max)
        return false;
    for (i = 0; i < len; i++)
        if (!isdigit((unsigned char)text[i]))
            return false;
    return true;
}

/* A tmgi-list of one or more TMGIs: the MBS Service ID is six hexadecimal digits, the MCC three digits and the MNC two or three */
static bool tmgi_list_is_valid(const OpenAPI_list_t *tmgi_list)
{
    OpenAPI_lnode_t *node = NULL;
    size_t i;

    if (!tmgi_list->count)
        return false;
    OpenAPI_list_for_each((OpenAPI_list_t *)tmgi_list, node) {
        const OpenAPI_tmgi_t *tmgi = node->data;

        if (!tmgi || !tmgi->mbs_service_id || strlen(tmgi->mbs_service_id) != 6 || !tmgi->plmn_id ||
                !all_digits(tmgi->plmn_id->mcc, 3, 3) || !all_digits(tmgi->plmn_id->mnc, 2, 3))
            return false;
        for (i = 0; i < 6; i++)
            if (!isxdigit((unsigned char)tmgi->mbs_service_id[i]))
                return false;
    }
    return true;
}

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.2.2.3 - Nmbsmf_TMGI Service API - TMGI Deallocate service operation
 */
bool smf_nmbsmf_handle_tmgi_deallocate(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    // TODO (borieher): Not handling the 307 Temporary Redirect and 308 Permanent Redirect errors for now
    ogs_debug("TMGI deallocate request received");

    OpenAPI_list_t *tmgi_list = NULL;

    ogs_tmgi_t tmgi_received;
    ogs_tmgi_t *tmgi_found = NULL;

    OpenAPI_lnode_t *node = NULL;
    OpenAPI_tmgi_t *Tmgi_received = NULL;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(message);

    memset(&sendmsg, 0, sizeof(sendmsg));

    tmgi_list = message->param.tmgi_list;

    /* Why: a tmgi-list that is there but is not an array of one or more TMGIs (a TMGI has its six hexadecimal digits of service id and
     * its PLMN) has a semantically incorrect value, which is not the same as a TMGI that is unknown or a list that is missing.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2; 3GPP TS 29.571 V19.8.0, clause 5.9.4.4. */
    if (message->param.tmgi_list_incorrect || (tmgi_list && !tmgi_list_is_valid(tmgi_list))) {
        ogs_error("TMGI Deallocate: the tmgi-list query parameter is incorrect");
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Deallocate failed, the tmgi-list is not an array of TMGIs",
            NMBSMF_TMGI_MANDATORY_QUERY_PARAM_INCORRECT, "query: tmgi-list");
        return false;
    }

    if (!tmgi_list) {
                // A Deallocate with no tmgi-list is rejected rather than treated as "deallocate all".
                // TS 29.532 V19.3.0 Table 6.1.3.2.3.2-1 marks tmgi-list Presence "M" for this operation, and clause
                // 5.2.2.3.1's prose does not license omitting it: "Query parameters shall be used to indicate the
                // TMGI(s) to be deallocated. The NF Service Consumer may request to deallocate all previously
                // allocated TMGIs, or one or more specific TMGIs previously allocated". The first sentence requires
                // the query parameter to carry the indication; the second only chooses between "all" and "specific"
                // within it, deallocating all by enumerating every currently-allocated TMGI.
                //
                // NOTE: TS29532_Nmbsmf_TMGI.yaml, which this build's DELETE handler is generated against, has no
                // "required: true" on the parameter, contradicting its own governing table. The YAML is the defect.
        ogs_error("TMGI Deallocate: mandatory tmgi-list query parameter missing");
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Deallocate failed, no tmgi-list",
            NMBSMF_TMGI_MANDATORY_QUERY_PARAM_MISSING, "query: tmgi-list");
        return false;
    }
    /* the same table: 1..N TMGIs */
    if (!tmgi_list->count) {
        ogs_error("TMGI Deallocate: the tmgi-list query parameter has no TMGI");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Deallocate failed, no TMGI in tmgi-list",
            NMBSMF_TMGI_MANDATORY_QUERY_PARAM_INCORRECT);
        return false;
    }

    // Error checking for tmgi_list
    OpenAPI_list_for_each(tmgi_list, node) {
        if (!node->data)
            continue;

        Tmgi_received = node->data;
        ogs_sbi_parse_tmgi(&tmgi_received, Tmgi_received);
        tmgi_found = smf_tmgi_find_by_tmgi(&tmgi_received);

        if (!tmgi_found) {
            ogs_error("TMGI Deallocate: deallocate error, TMGI not present");
            // TMGI not found: the other MB-SMF of the NF set when one is configured, else 404 + UNKNOWN_TMGI
            if (!smf_mbs_redirect_answer(stream, message, false)) {
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                    message, "Unknown TMGI", "Requested TMGI Deallocate failed, TMGI expired or cannot be found",
                    NMBSMF_TMGI_UNKNOWN_TMGI);
            }
            return false;
        }

                // A TMGI still referenced by a live MBS session is not freed. smf_mbs_sess_create() stores the same
                // ogs_tmgi_t pointer in smf_mbs_sess_t rather than a copy, so freeing it here would leave that
                // session holding a dangling pointer that a later, unrelated TMGI allocation could recycle and
                // overwrite, corrupting the live session's identity as it feeds PFCP N4mb, Namf_MBSBroadcast and
                // NGAP signalling. See smf_mbs_sess_find_by_tmgi().
        if (smf_mbs_sess_find_by_tmgi(tmgi_found)) {
            ogs_error("TMGI Deallocate: deallocate error, TMGI still in use by an MBS session");
                        // No cause is sent with this 403. TS 29.532 defines only UNKNOWN_TMGI for this service
                        // (Table 6.1.7.3-1), which describes a TMGI that expired or cannot be found rather than one
                        // present and in use, and TS 29.500 Table 5.2.7.2-1's common 403 causes do not cover it either.
                        // ProblemDetails.cause is optional, so omitting it is conformant where inventing a value is not.
                        // 403 itself is a mandated generic status code for DELETE (TS 29.500 Table 5.2.7.1-1).
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                message, "Forbidden", "Requested TMGI Deallocate failed, TMGI still in use by an MBS session",
                NULL);
            return false;
        }
    }

    // Perform the TMGI dellocate operation for tmgi_list
    OpenAPI_list_for_each(tmgi_list, node) {
        if (!node->data)
            continue;

        Tmgi_received = node->data;
        ogs_sbi_parse_tmgi(&tmgi_received, Tmgi_received);
        tmgi_found = smf_tmgi_find_by_tmgi(&tmgi_received);

        // Protection against TMGI duplicates in tmgi_list
        if (tmgi_found)
            smf_tmgi_deallocate(tmgi_found);
    }

    /*********************************************************************
     * Send HTTP_STATUS_NO_CONTENT (/nmbsmf-tmgi/v1/tmgi) to the consumer NF
     *********************************************************************/

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);

    ogs_assert(response);

    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    return true;
}

bool smf_nmbsmf_mbs_service_info_is_valid(
    OpenAPI_mbs_service_info_t *mbs_serv_info, const char **detail)
{
    OpenAPI_lnode_t *node;
    int flows = 0;

    if (!mbs_serv_info)
        return true;
    if (mbs_serv_info->mbs_session_ambr && !smf_mbs_bitrate_parse(mbs_serv_info->mbs_session_ambr, NULL)) {
        if (detail)
            *detail = "[mbsSessionAmbr] is not a BitRate";
        return false;
    }
    if (!mbs_serv_info->mbs_media_comps)
        return true;

    OpenAPI_list_for_each(mbs_serv_info->mbs_media_comps, node) {
        OpenAPI_map_t *pair = (OpenAPI_map_t *)node->data;
        OpenAPI_mbs_media_comp_rm_t *media_comp = pair ? (OpenAPI_mbs_media_comp_rm_t *)pair->value : NULL;
        OpenAPI_lnode_t *other;

        /* the key identifies the component, and its QoS flow in a later Update */
        for (other = node->next; pair && pair->key && other; other = other->next) {
            OpenAPI_map_t *other_pair = (OpenAPI_map_t *)other->data;

            if (other_pair && other_pair->key && strcmp(pair->key, other_pair->key) == 0) {
                if (detail)
                    *detail = "[mbsMediaComps] has the same key more than once";
                return false;
            }
        }
        if (!media_comp)
            continue;
        /* TS 29.571 table 5.9.4.17-1 NOTE 1: one of mbsMediaInfo, qosRef and mbsQoSReq at most. */
        if (!!media_comp->mbs_media_info + !!media_comp->qos_ref + !!media_comp->mbs_qo_s_req > 1) {
            if (detail)
                *detail = "an MBS media component has more than one of [mbsMediaInfo], [qosRef] and [mbsQoSReq]";
            return false;
        }
        /* Why: a component that names a QoS reference only gets its QoS from the PCF, so the reference is invalid when no MBS policy control is used.
         * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.7.3. */
        if (media_comp->qos_ref && !smf_mbs_policy_control_enabled(NULL)) {
            if (detail)
                *detail = "[qosRef] of a media component cannot be resolved: the MB-SMF uses no MBS policy control";
            return false;
        }
        /* [Implementation-defined] Jaime (UPV): The MB-SMF derives the QoS locally (TS 23.247 clause 7.1.1.2) from
         * mbsQoSReq, or from the decision of the PCF for a qosRef; it has no rule to map mbsMediaInfo to QoS. */
        if (media_comp->mbs_media_info) {
            if (detail)
                *detail = "the QoS of an MBS media component is taken from [mbsQoSReq] or [qosRef] only, not from [mbsMediaInfo]";
            return false;
        }
        if (!media_comp->mbs_qo_s_req)
            continue;
        if (media_comp->mbs_qo_s_req->_5qi < 0 || media_comp->mbs_qo_s_req->_5qi > 255) {
            if (detail)
                *detail = "[5qi] of an [mbsQoSReq] is outside 0 to 255";
            return false;
        }
        /* TS 29.571 Arp: priorityLevel is an ArpPriorityLevel, 1 to 15; preemptCap and preemptVuln are mandatory */
        if (media_comp->mbs_qo_s_req->req_mbs_arp) {
            OpenAPI_arp_t *arp = media_comp->mbs_qo_s_req->req_mbs_arp;

            if (arp->priority_level < 1 || arp->priority_level > 15 ||
                    arp->preempt_cap == OpenAPI_preemption_capability_NULL ||
                    arp->preempt_vuln == OpenAPI_preemption_vulnerability_NULL) {
                if (detail)
                    *detail = "[reqMbsArp] of an [mbsQoSReq] is not a valid ARP";
                return false;
            }
        }
        if ((media_comp->mbs_qo_s_req->guar_bit_rate &&
                    !smf_mbs_bitrate_parse(media_comp->mbs_qo_s_req->guar_bit_rate, NULL)) ||
                (media_comp->mbs_qo_s_req->max_bit_rate &&
                    !smf_mbs_bitrate_parse(media_comp->mbs_qo_s_req->max_bit_rate, NULL))) {
            if (detail)
                *detail = "[guarBitRate] or [maxBitRate] of an [mbsQoSReq] is not a BitRate";
            return false;
        }
        /* TS 29.571 AverWindow: 1 to 4095 ms */
        if (media_comp->mbs_qo_s_req->is_aver_window &&
                (media_comp->mbs_qo_s_req->aver_window < 1 || media_comp->mbs_qo_s_req->aver_window > 4095)) {
            if (detail)
                *detail = "[averWindow] of an [mbsQoSReq] is outside 1 to 4095";
            return false;
        }
        /* The GBR QoS Flow Information of a GBR flow carries its MFBR and GFBR (TS 38.413 clause 9.3.1.10). */
        if (smf_mbs_5qi_is_gbr(media_comp->mbs_qo_s_req->_5qi) &&
                (!media_comp->mbs_qo_s_req->guar_bit_rate || !media_comp->mbs_qo_s_req->max_bit_rate)) {
            if (detail)
                *detail = "an [mbsQoSReq] with a GBR [5qi] has no [guarBitRate] or no [maxBitRate]";
            return false;
        }
        flows++;
    }

    if (flows > SMF_MBS_MAX_QOS_FLOWS) {
        if (detail)
            *detail = "more MBS QoS flows than an MBS session can carry";
        return false;
    }

    return true;
}

static bool flow_token_is_option(const char *token)
{
    static const char *const options[] = {
        "frag", "ipoptions", "tcpoptions", "established", "setup", "tcpflags", "icmptypes", NULL };
    int i;

    for (i = 0; options[i]; i++)
        if (strcmp(token, options[i]) == 0)
            return true;
    return false;
}

/* The address token(s) at tokens[*pos]: "!" (attached, or as a token of its own) and "assigned" are what
 * cl. 5.3.8 forbids. Returns false when there is no address token. */
static bool flow_take_address(char **tokens, int count, int *pos, const char **fault)
{
    if (*pos < count && strcmp(tokens[*pos], "!") == 0) {
        *fault = "the invert modifier \"!\" is used for an address";
        (*pos)++;
        return *pos < count;
    }
    if (*pos >= count)
        return false;
    if (tokens[*pos][0] == '!')
        *fault = "the invert modifier \"!\" is used for an address";
    else if (strcmp(tokens[*pos], "assigned") == 0)
        *fault = "the keyword \"assigned\" is used";
    (*pos)++;
    return true;
}

/*
 * One Flow-Description of the MBS service information against the restrictions of TS 29.214 V19.3.0 cl. 5.3.8.
 * The IPFilterRule is "action dir proto from src [src port] to dst [dst port] [options]". A restriction that is
 * not respected is reported first, whichever other fault the description has: the shape of the rule is checked
 * only as far as it is needed to find the parts the restrictions speak of.
 */
smf_nmbsmf_flow_desc_result_e smf_nmbsmf_flow_description_check(const char *flow_desc, const char **detail)
{
    char *copy = NULL, *saveptr = NULL, *token;
    char *tokens[64];
    int count = 0, pos;
    const char *fault = NULL;
    smf_nmbsmf_flow_desc_result_e result = SMF_NMBSMF_FLOW_DESC_OK;

    if (!flow_desc || !*flow_desc) {
        if (detail)
            *detail = "a flow description is empty";
        return SMF_NMBSMF_FLOW_DESC_MALFORMED;
    }

    copy = ogs_strdup(flow_desc);
    ogs_assert(copy);
    for (token = strtok_r(copy, " \t\r\n", &saveptr); token; token = strtok_r(NULL, " \t\r\n", &saveptr)) {
        if (count == (int)(sizeof(tokens) / sizeof(tokens[0]))) {
            fault = "the flow description has more than one IP flow";
            result = SMF_NMBSMF_FLOW_DESC_RESTRICTION;
            goto done;
        }
        tokens[count++] = token;
    }

    /* action */
    if (count < 1 || strcmp(tokens[0], "permit") != 0) {
        if (count >= 1 && (strcmp(tokens[0], "deny") == 0 || strcmp(tokens[0], "!permit") == 0 ||
                strcmp(tokens[0], "!deny") == 0)) {
            fault = "the action is not \"permit\"";
            result = SMF_NMBSMF_FLOW_DESC_RESTRICTION;
        } else {
            fault = "the flow description does not start with an action";
            result = SMF_NMBSMF_FLOW_DESC_MALFORMED;
        }
        goto done;
    }

    /* direction, protocol, "from" */
    if (count < 4 || (strcmp(tokens[1], "in") != 0 && strcmp(tokens[1], "out") != 0) ||
            strcmp(tokens[3], "from") != 0) {
        fault = "the flow description is not \"permit in|out protocol from ... to ...\"";
        result = SMF_NMBSMF_FLOW_DESC_MALFORMED;
        goto done;
    }
    pos = 4;

    if (!flow_take_address(tokens, count, &pos, &fault)) {
        fault = "the source address is missing";
        result = SMF_NMBSMF_FLOW_DESC_MALFORMED;
        goto done;
    }
    {
        const char *src_fault = fault;

        /* the source port, if there is one: "Lists or ranges shall not be used" */
        if (pos < count && strcmp(tokens[pos], "to") != 0) {
            if (strpbrk(tokens[pos], ",-")) {
                if (!src_fault)
                    src_fault = "the source port is a list or a range";
            }
            pos++;
        }
        if (pos >= count || strcmp(tokens[pos], "to") != 0) {
            fault = src_fault ? src_fault : "the flow description has no \"to\"";
            result = src_fault ? SMF_NMBSMF_FLOW_DESC_RESTRICTION : SMF_NMBSMF_FLOW_DESC_MALFORMED;
            goto done;
        }
        pos++;
        fault = src_fault;
    }
    {
        const char *src_fault = fault;

        fault = NULL;
        if (!flow_take_address(tokens, count, &pos, &fault)) {
            fault = src_fault ? src_fault : "the destination address is missing";
            result = src_fault ? SMF_NMBSMF_FLOW_DESC_RESTRICTION : SMF_NMBSMF_FLOW_DESC_MALFORMED;
            goto done;
        }
        if (src_fault)
            fault = src_fault;
    }
    if (fault) {
        result = SMF_NMBSMF_FLOW_DESC_RESTRICTION;
        goto done;
    }

    /* the destination port, then nothing but options (forbidden) or another rule (not a single IP flow) */
    if (pos < count && tokens[pos][0] >= '0' && tokens[pos][0] <= '9')
        pos++;
    if (pos < count) {
        if (flow_token_is_option(tokens[pos])) {
            fault = "\"options\" are used";
            result = SMF_NMBSMF_FLOW_DESC_RESTRICTION;
        } else if (strcmp(tokens[pos], "permit") == 0 || strcmp(tokens[pos], "deny") == 0) {
            fault = "the flow description is not a single IP flow";
            result = SMF_NMBSMF_FLOW_DESC_RESTRICTION;
        } else {
            fault = "the flow description has text after the destination";
            result = SMF_NMBSMF_FLOW_DESC_MALFORMED;
        }
    }

done:
    if (result != SMF_NMBSMF_FLOW_DESC_OK && detail)
        *detail = fault;
    ogs_free(copy);
    return result;
}

smf_nmbsmf_flow_desc_result_e smf_nmbsmf_mbs_flow_descriptions_check(
    OpenAPI_mbs_service_info_t *mbs_serv_info, const char **detail)
{
    OpenAPI_lnode_t *node, *desc_node;
    static char message[160];

    if (!mbs_serv_info || !mbs_serv_info->mbs_media_comps)
        return SMF_NMBSMF_FLOW_DESC_OK;

    OpenAPI_list_for_each(mbs_serv_info->mbs_media_comps, node) {
        OpenAPI_map_t *pair = (OpenAPI_map_t *)node->data;
        OpenAPI_mbs_media_comp_rm_t *media_comp = pair ? (OpenAPI_mbs_media_comp_rm_t *)pair->value : NULL;

        if (!media_comp || !media_comp->mbs_flow_descs)
            continue;
        if (media_comp->mbs_flow_descs->count > OGS_MAX_NUM_OF_FLOW_IN_PDR) {
            if (detail) {
                snprintf(message, sizeof(message), "[mbsFlowDescs] of media component %s: more than %d",
                        pair->key ? pair->key : "?", OGS_MAX_NUM_OF_FLOW_IN_PDR);
                *detail = message;
            }
            return SMF_NMBSMF_FLOW_DESC_TOO_MANY;
        }
        OpenAPI_list_for_each(media_comp->mbs_flow_descs, desc_node) {
            const char *fault = NULL;
            smf_nmbsmf_flow_desc_result_e result =
                smf_nmbsmf_flow_description_check((const char *)desc_node->data, &fault);

            if (result != SMF_NMBSMF_FLOW_DESC_OK) {
                if (detail) {
                    snprintf(message, sizeof(message), "[mbsFlowDescs] of media component %s: %s",
                            pair->key ? pair->key : "?", fault ? fault : "not acceptable");
                    *detail = message;
                }
                return result;
            }
        }
    }
    return SMF_NMBSMF_FLOW_DESC_OK;
}

/* TS 29.571 V19.8.0 table 5.2.2-1, Uint16 (the type of AreaSessionPolicyId): "Integer where the allowed values
 * correspond to the value range of an unsigned 16-bit integer, i.e. 0 to 65535." A value outside it is an erroneous
 * input (TS 29.532 V19.3.0 table 6.2.7.3-1, ERROR_INPUT_PARAMETERS). */
bool smf_nmbsmf_area_session_policy_id_is_valid(const OpenAPI_ext_mbs_session_t *session)
{
    return !session->is_area_session_policy_id ||
        (session->area_session_policy_id >= 0 && session->area_session_policy_id <= 65535);
}

/* The Area Session Policy ID of a Create request, which smf_nmbsmf_area_session_policy_id_is_valid() accepted */
void smf_nmbsmf_take_area_session_policy_id(smf_mbs_sess_t *mbs_sess, const OpenAPI_ext_mbs_session_t *session)
{
    ogs_assert(mbs_sess);
    ogs_assert(session);

    if (!session->is_area_session_policy_id)
        return;
    mbs_sess->has_area_session_policy_id = true;
    mbs_sess->area_session_policy_id = (uint16_t)session->area_session_policy_id;
}

/* The Associated Session ID of a Create request (a copy; the request keeps its own), for the ContextCreate that the
 * MB-SMF sends to the AMF (TS 29.532 V19.3.0 cl. 5.3.2.2.1 lists it for a broadcast MBS session) */
void smf_nmbsmf_take_associated_session_id(smf_mbs_sess_t *mbs_sess, const OpenAPI_ext_mbs_session_t *session)
{
    ogs_assert(mbs_sess);
    ogs_assert(session);

    if (!session->associated_session_id)
        return;
    if (mbs_sess->associated_session_id)
        OpenAPI_associated_session_id_free(mbs_sess->associated_session_id);
    mbs_sess->associated_session_id = OpenAPI_associated_session_id_copy(NULL, session->associated_session_id);
}

/* Whether the Create request names a TMGI that this MB-SMF did not allocate and is to accept (adding it to its TMGIs,
 * *tmgi): a location dependent broadcast MBS session, and the operator's policy (smf.mbsAcceptForeignTmgi, on by default) does not say no. */
smf_nmbsmf_foreign_tmgi_e smf_nmbsmf_accept_foreign_tmgi(const OpenAPI_ext_mbs_session_t *session,
        const ogs_tmgi_t *received, bool is_multicast, ogs_tmgi_t **tmgi)
{
    bool invalid = false;

    ogs_assert(session);
    ogs_assert(received);
    ogs_assert(tmgi);

    /*
     * A TMGI of smf.mbsAssociatedTmgi is accepted without prior allocation, for a session location dependent or not; any other TMGI
     * keeps the policy of the foreign TMGIs.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.18.
     */
    if (is_multicast)
        return SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED;
    if (!smf_mbs_tmgi_is_associated(received) &&
            (!(session->is_location_dependent && session->location_dependent) || !smf_mbs_accepts_foreign_tmgi()))
        return SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED;

    *tmgi = smf_tmgi_add_foreign(received, &invalid);
    if (*tmgi)
        return SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED;
    return invalid ? SMF_NMBSMF_FOREIGN_TMGI_INVALID : SMF_NMBSMF_FOREIGN_TMGI_NO_ROOM;
}

/* The MBS FSA IDs of the session: those of a Create request, or, for a broadcast session whose request has none, those
 * of the configuration. */
void smf_nmbsmf_take_fsa_ids(smf_mbs_sess_t *mbs_sess, const OpenAPI_ext_mbs_session_t *session, bool is_multicast)
{
    ogs_assert(mbs_sess);
    ogs_assert(session);

        // MBS FSA ID (MBS Frequency Selection Area Identity) is read from TS 29.532
        // MbsSession.mbsFsaIdList, which the AF supplies and rt-mbs-function's MBSMFMBSSession::setFsaId()
        // builds when it does. ngap_build_mbs_session_setup_or_modification_request_transfer() populates the
        // corresponding Optional NGAP IE whenever this list is non-empty, and omits it otherwise.
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    if (session->mbs_fsa_id_list) {
        OpenAPI_lnode_t *node;
        OpenAPI_list_for_each(session->mbs_fsa_id_list, node) {
            const char *hex_id = (const char *)node->data;
            if (hex_id) {
                smf_mbs_fsa_id_t *fsa_id = (smf_mbs_fsa_id_t *)ogs_calloc(1, sizeof(*fsa_id));
                ogs_assert(fsa_id);
                fsa_id->id = ogs_uint24_from_string_hexadecimal((char *)hex_id);
                ogs_list_add(&mbs_sess->mbs_fsa_id_list, fsa_id);
            }
        }
    }

    /* TS 23.247 V19.3.0 cl. 7.1.1.2 step 11: "For broadcast communication, if no MBS FSA ID(s) have been received, the
     * MB-SMF selects MBS FSA ID(s) for the Broadcast MBS session based on local configuration." (the Create response
     * and the N2 information carry the list of the session) */
    if (!is_multicast)
        smf_mbs_sess_select_fsa_ids(mbs_sess);
}

/* Nmbsmf_MBSSession Service API */

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.3.2.2 - Nmbsmf_MBSSession Service - MBS Session Create service operation
 */
bool smf_nmbsmf_handle_mbs_session_create(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    // TODO (borieher): Not handling the 307 Temporary Redirect and 308 Permanent Redirect errors for now
    ogs_debug("MBS Session create request received");

    OpenAPI_create_req_data_t *CreateReqData = NULL;

    ogs_tmgi_t tmgi_received;
    ogs_tmgi_t *tmgi = NULL;
    ogs_ssm_t *ssm = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_mbs_service_area_t *mbs_service_area = NULL;
    ogs_ext_mbs_service_area_t *ext_mbs_service_area = NULL;
    ogs_ncgi_t *ncgi = NULL;
    ogs_tai_t *tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    ogs_geographic_area_t *geog_area = NULL;
    ogs_civic_address_t *civic_addr = NULL;

    ogs_assert(stream);
    ogs_assert(message);

    char *expiration_time = NULL;
    char *service_type = NULL;

    bool is_multicast_service = false;
    bool tmgi_allocated = false;
    bool tmgi_for_alloc_req = false;
    smf_mbs_sess_create_result_e create_result = SMF_MBS_SESS_CREATE_OK;
    uint64_t requested_features = 0;
    const char *area_detail = NULL;

    int rv = OGS_OK;

    CreateReqData = message->CreateReqData;

    if (!CreateReqData) {
        ogs_error("MBS Session Create: No CreateReqData");
        // Extracted from the OpenAPI spec, not the 3GPP TS
        // CreateReqData must be present, send error (400 + MANDATORY_IE_MISSING)
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested MBS Session Create failed, no CreateReqData", NMBSMF_MBSSESSION_MANDATORY_IE_MISSING,
            "/CreateReqData");
        rv = OGS_ERROR;
        goto cleanup;
    }

    if (!CreateReqData->mbs_session->service_type) {
        ogs_error("MBS Session Create: service_type not present");
        // service_type should be present, send error (400 + ERROR_INPUT_PARAMETERS)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, no [serviceType] present",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    service_type = ogs_strdup(OpenAPI_mbs_service_type_ToString(CreateReqData->mbs_session->service_type));

    // Check service_type is not NULL
    if (ogs_strcasecmp(service_type, "NULL") == 0) {
        ogs_error("MBS Session Create: service_type should be MULTICAST or BROADCAST");
        // Custom error handling, not the 3GPP TS
        // service_type should be MULTICAST or BROADCAST, send error (400 + ERROR_INPUT_PARAMETERS)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, [serviceType] should be MULTICAST or BROADCAST",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    // Error when mbs_session_id is not provided and tmgi_alloc_req is not provided or set to false
    if (!CreateReqData->mbs_session->mbs_session_id && (!CreateReqData->mbs_session->is_tmgi_alloc_req || CreateReqData->mbs_session->tmgi_alloc_req == 0)) {
        ogs_error("MBS Session Create: mbs_session_id or tmgi_alloc_req not present");
        // Custom error handling, not the 3GPP TS
        // mbs_session_id or tmgi_alloc_req should be present, send error (400 + ERROR_INPUT_PARAMETERS)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, no [mbsSessionId] nor [tmgiAllocReq] present",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TS 29.571 V19.8.0 table 5.9.4.1-1: "At least one of the tmgi IE and ssm IE shall be present." */
    if (CreateReqData->mbs_session->mbs_session_id &&
            !CreateReqData->mbs_session->mbs_session_id->tmgi &&
            !CreateReqData->mbs_session->mbs_session_id->ssm) {
        ogs_error("MBS Session Create: mbsSessionId has neither a TMGI nor an SSM");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, [mbsSessionId] has neither [tmgi] nor [ssm]",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TS 29.571 V19.8.0 Nid, pattern '^[A-Fa-f0-9]{11}$': a NID that is not 11 hexadecimal digits is an
     * erroneous input (TS 29.532 V19.3.0 table 6.2.7.3-1, ERROR_INPUT_PARAMETERS: "the provided set of input
     * parameters are incomplete, erroneous or missing necessary information"). */
    if (CreateReqData->mbs_session->mbs_session_id &&
            CreateReqData->mbs_session->mbs_session_id->nid &&
            !smf_nid_is_valid(CreateReqData->mbs_session->mbs_session_id->nid)) {
        ogs_error("MBS Session Create: mbsSessionId.nid is not 11 hexadecimal digits");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, [mbsSessionId.nid] is not 11 hexadecimal digits",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* The features of the consumer are a SupportedFeatures string (TS 29.571 V19.8.0 table 5.2.2-1); anything else is an
     * erroneous input. */
    if (CreateReqData->supported_features &&
            !smf_mbs_features_parse(CreateReqData->supported_features, &requested_features)) {
        ogs_error("MBS Session Create: supportedFeatures is not a string of hexadecimal characters");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, [supportedFeatures] is not a string of hexadecimal characters",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    if (!smf_nmbsmf_area_session_policy_id_is_valid(CreateReqData->mbs_session)) {
        ogs_error("MBS Session Create: areaSessionPolicyId is not a 16-bit unsigned integer");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, [areaSessionPolicyId] is not a 16-bit unsigned integer",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TS 29.532 V19.3.0 cl. 5.3.2.2.1, step 1: "-MBS start time; -MBS termination time;" are DateTime attributes
     * (TS 29.571 V19.8.0 DateTime, RFC 3339 date-time); one that is not a date-time is an erroneous input. */
    if ((CreateReqData->mbs_session->start_time &&
                !smf_is_date_time(CreateReqData->mbs_session->start_time)) ||
            (CreateReqData->mbs_session->termination_time &&
                !smf_is_date_time(CreateReqData->mbs_session->termination_time))) {
        ogs_error("MBS Session Create: startTime or terminationTime is not a date-time");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Error input parameters", "MBS Session Create failed, [startTime] or [terminationTime] is not a date-time",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TS 29.532 V19.3.0 table 6.2.7.3-1, INVALID_MBS_SERVICE_INFO: "The HTTP request is rejected because the provided
     * MBS Service Information is invalid (e.g. invalid QoS reference), incorrect or insufficient to perform MBS
     * policy authorization." */
    {
        const char *service_info_fault = NULL;

        if (!smf_nmbsmf_mbs_service_info_is_valid(CreateReqData->mbs_session->mbs_serv_info, &service_info_fault)) {
            ogs_error("MBS Session Create: invalid MBS service information: %s", service_info_fault);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Invalid MBS service information", service_info_fault,
                NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    /* TS 29.532 V19.3.0 table 6.2.7.3-1, FILTER_RESTRICTIONS_NOT_RESPECTED: "the MBS IP flow(s) description provided
     * within the MBS Service Information cannot be handled due to the restrictions defined in clause 5.3.8 of 3GPP
     * TS 29.214 [24] not being respected" */
    {
        const char *flow_fault = NULL;
        smf_nmbsmf_flow_desc_result_e flow_result =
            smf_nmbsmf_mbs_flow_descriptions_check(CreateReqData->mbs_session->mbs_serv_info, &flow_fault);

        if (flow_result != SMF_NMBSMF_FLOW_DESC_OK) {
            ogs_error("MBS Session Create: flow description: %s", flow_fault);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                flow_result == SMF_NMBSMF_FLOW_DESC_RESTRICTION ?
                    "Filter restrictions not respected" : "Invalid MBS service information",
                flow_fault,
                flow_result == SMF_NMBSMF_FLOW_DESC_RESTRICTION ?
                    NMBSMF_MBSSESSION_FILTER_RESTRICTIONS_NOT_RESPECTED :
                    NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    /* TS 29.571 V19.8.0 MbsFsaId: pattern '^[A-Fa-f0-9]{6}$'. An entry of the list of MBS FSA IDs that is not six
     * hexadecimal digits is rejected as the Update rejects it: TS 29.532 V19.3.0 table 6.2.7.3-1 is the table of the
     * application errors, and ERROR_INPUT_PARAMETERS is the 400 this MB-SMF answers for an erroneous attribute. */
    if (CreateReqData->mbs_session->mbs_fsa_id_list &&
            CreateReqData->mbs_session->mbs_fsa_id_list->count > SMF_MBS_MAX_FSA_IDS) {
        /* TS 38.413 V19.4.0 clause 9.3.5.3: "MBS Session FSA ID List | | 0..<maxnoofMBSFSAs>", "maxnoofMBSFSAs |
         * Maximum no. of FSA IDs for one MBS session. Value is 64." */
        ogs_error("MBS Session Create: mbsFsaIdList has more than %d entries", SMF_MBS_MAX_FSA_IDS);
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Invalid MBS FSA ID list",
            "[mbsFsaIdList] has more than 64 entries, the bound of the MBS Session FSA ID List",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }
    if (CreateReqData->mbs_session->mbs_fsa_id_list) {
        OpenAPI_lnode_t *fsa_node;

        OpenAPI_list_for_each(CreateReqData->mbs_session->mbs_fsa_id_list, fsa_node) {
            if (!smf_mbs_fsa_id_is_valid(fsa_node->data)) {
                ogs_error("MBS Session Create: an entry of mbsFsaIdList is not 6 hexadecimal digits");
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                    "Invalid MBS FSA ID", "an entry of [mbsFsaIdList] is not 6 hexadecimal digits",
                    NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                rv = OGS_ERROR;
                goto cleanup;
            }
        }
    }

    /* TS 29.532 V19.3.0 cl. 5.3.2.2.1 step 1: "an MBS session status subscription request, including the list of MBS
     * session events requested to be subscribed, a Notify Correlation ID, the Notification URI where to receive MBS
     * session status notifications and the NF instance ID of the subscribing NF". The Notification URI and the
     * events are what the subscription cannot do without (TS 29.571 V19.8.0 table 5.9.4.7-1: eventList and notifyUri
     * are "M"). */
    if (CreateReqData->mbs_session->mbs_session_subsc) {
        OpenAPI_mbs_session_subscription_t *subsc = CreateReqData->mbs_session->mbs_session_subsc;

        if (!subsc->notify_uri || !smf_mbs_subsc_events_from_list(subsc->event_list, NULL) ||
                (subsc->expiry_time && !smf_is_date_time(subsc->expiry_time))) {
            ogs_error("MBS Session Create: the status subscription has no notifyUri, no event to report or an expiryTime "
                    "that is not a date-time");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Error input parameters",
                "MBS Session Create failed, [mbsSessionSubsc] needs a [notifyUri], an event that can be reported and a date-time [expiryTime]",
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    // Extract the SSM
    is_multicast_service = (ogs_strcasecmp(service_type, "MULTICAST") == 0);

    /* The security context of a multicast MBS session is kept and reported as given, so a context the MB-SMF cannot read back
     * (a key of another length) is an erroneous input.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.2.1. */
    if (is_multicast_service && CreateReqData->mbs_session->mbs_security_context) {
        const char *security_detail = NULL;

        if (!smf_mbs_security_context_check(CreateReqData->mbs_session->mbs_security_context, &security_detail)) {
            char text[160];

            ogs_error("MBS Session Create: %s", security_detail);
            ogs_snprintf(text, sizeof(text), "MBS Session Create failed, %s", security_detail);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Error input parameters", text, NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    {
        OpenAPI_ssm_t *Ssm = NULL;

        if (CreateReqData->mbs_session->mbs_session_id && CreateReqData->mbs_session->mbs_session_id->ssm && is_multicast_service)
            Ssm = CreateReqData->mbs_session->mbs_session_id->ssm;
        else if (CreateReqData->mbs_session->ssm)
            Ssm = CreateReqData->mbs_session->ssm;
        if (Ssm) {
            ssm = ogs_malloc(sizeof(*ssm));
            ogs_assert(ssm);
            if (!ogs_sbi_parse_ssm(ssm, Ssm)) {
                ogs_error("MBS Session Create: the source or the destination of the SSM is not an IP address");
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    message, "Error input parameters",
                    "MBS Session Create failed, [sourceIpAddr] and [destIpAddr] of an SSM must be IPv4 or IPv6 addresses",
                    NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                rv = OGS_ERROR;
                goto cleanup;
            }
        }
    }

    /* TS 23.247 V19.3.0 clause 7.1.1.2: "If requested to do so, or if a source specific multicast is provided as MBS
     * Session ID in step 11, the MB-SMF allocates a TMGI." A TMGI that the request brings (as MBS Session ID or as tmgi)
     * is the one of the session, and is not allocated again. */
    if (is_multicast_service && CreateReqData->mbs_session->mbs_session_id &&
            CreateReqData->mbs_session->mbs_session_id->ssm && !CreateReqData->mbs_session->mbs_session_id->tmgi &&
            !CreateReqData->mbs_session->tmgi) {
        CreateReqData->mbs_session->is_tmgi_alloc_req = true;
        CreateReqData->mbs_session->tmgi_alloc_req = true;
    }

    // Perform the TMGI allocate operation
    if (CreateReqData->mbs_session->is_tmgi_alloc_req && CreateReqData->mbs_session->tmgi_alloc_req != 0) {
        if (CreateReqData->mbs_session->mbs_session_id) {
            // For multicast, SSM can be provided as MBS Session ID. But TMGI must be allocated too
            if (CreateReqData->mbs_session->mbs_session_id->ssm) {
                if (!is_multicast_service) {
                    ogs_error("MBS Session Create: SSM as mbs_session_id and tmgi_alloc_req but service_type is not MULTICAST");
                    // Custom error handling, not the 3GPP TS
                    // SSM as mbs_session_id and tmgi_alloc_req should not be present if service_type is not MULTICAST, send error (400 + ERROR_INPUT_PARAMETERS)
                    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        message, "Error input parameters", "MBS Session Create failed, SSM as [mbsSessionId] and [tmgiAllocReq] both present but service_type is not MULTICAST",
                        NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                    rv = OGS_ERROR;
                    goto cleanup;
                }
            } else if (CreateReqData->mbs_session->mbs_session_id->tmgi) {
                ogs_error("MBS Session Create: TMGI as mbs_session_id and tmgi_alloc_req both present");
                // Custom error handling, not the 3GPP TS
                // TMGI as mbs_session_id and tmgi_alloc_req should not be present at the same time, send error (400 + ERROR_INPUT_PARAMETERS)
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    message, "Error input parameters", "MBS Session Create failed, TMGI as [mbsSessionId] and [tmgiAllocReq] both present",
                    NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                rv = OGS_ERROR;
                goto cleanup;
            }
        }

        // Error checking, check the number of TMGIs available, after releasing any whose
        // advertised expiration time has passed -- see smf_tmgi_reclaim_expired().
        if (smf_tmgi_count() >= ogs_global_conf()->max.mbs.tmgis)
            smf_tmgi_reclaim_expired();

        if (smf_tmgi_count() >= ogs_global_conf()->max.mbs.tmgis) {
            ogs_error("MBS Session Create: Cannot allocate TMGI");
            /* No TMGI left: TS 29.500 V19.7.1 table 5.2.7.2-1, row INSUFFICIENT_RESOURCES, "500 Internal Server
             * Error": "The request is rejected due to insufficient resources.", as the Nmbsmf_TMGI service answers */
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                message, "Insufficient resources", "Cannot allocate a TMGI", NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES);
            rv = OGS_ERROR;
            goto cleanup;
        }

        // TMGI allocate
        expiration_time = smf_tmgi_gen_expiration_time(smf_mbs_tmgi_validity());
        tmgi = smf_tmgi_allocate(expiration_time);
        if (!tmgi) {
            ogs_error("MBS Session Create: smf_tmgi_allocate() failed");
            /* TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error":
             * "The request is rejected due to generic error condition in the NF." */
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                message, "System failure", "Cannot allocate a TMGI",
                NMBSMF_MBSSESSION_SYSTEM_FAILURE);
            rv = OGS_ERROR;
            goto cleanup;
        }
        tmgi_allocated = true;
        tmgi_for_alloc_req = true;
        smf_tmgi_expiry_schedule();
    }

    // Grab the provided TMGI as MBS Session ID
    if (!CreateReqData->mbs_session->is_tmgi_alloc_req || CreateReqData->mbs_session->tmgi_alloc_req == 0) {
        if (CreateReqData->mbs_session->mbs_session_id) {
            // When TMGI is already allocated, TMGI must be present either as MBS Session ID or separated
            if (CreateReqData->mbs_session->mbs_session_id->tmgi) {
                ogs_sbi_parse_tmgi(&tmgi_received, CreateReqData->mbs_session->mbs_session_id->tmgi);
                tmgi = smf_tmgi_find_by_tmgi(&tmgi_received);
            } else if (CreateReqData->mbs_session->mbs_session_id->ssm) {
                if (is_multicast_service) {
                    if (CreateReqData->mbs_session->tmgi) {
                        ogs_sbi_parse_tmgi(&tmgi_received, CreateReqData->mbs_session->tmgi);
                        tmgi = smf_tmgi_find_by_tmgi(&tmgi_received);
                    } else {
                        // Custom error handling, not the 3GPP TS
                        // No TMGI provided, send error (400 + ERROR_INPUT_PARAMETERS)
                        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                            message, "Error input parameters", "MBS Session Create failed, no TMGI provided",
                            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                        rv = OGS_ERROR;
                        goto cleanup;
                    }
                } else {
                    // Error SSM provided but service type is not MULTICAST (no TMGI provided)
                    ogs_error("MBS Session Create: SSM as mbs_session_id but service-type is not MULTICAST");
                    // Custom error handling, not the 3GPP TS
                    // SSM as mbs_session_id is only for MULTICAST service_type, send error (400 + ERROR_INPUT_PARAMETERS)
                    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        message, "Error input parameters", "MBS Session Create failed, SSM as [mbsSessionId] but [serviceType] is not MULTICAST",
                        NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                    rv = OGS_ERROR;
                    goto cleanup;
                }
            }

            /* TS 29.532 V19.3.0 cl. 5.3.2.2.1: "For a location dependent broadcast MBS session, based on operator's
             * policy, the MB-SMF shall accept a TMGI value allocated by another MB-SMF." */
            if (!tmgi && CreateReqData->mbs_session->mbs_session_id->tmgi) {
                switch (smf_nmbsmf_accept_foreign_tmgi(CreateReqData->mbs_session, &tmgi_received,
                            is_multicast_service, &tmgi)) {
                case SMF_NMBSMF_FOREIGN_TMGI_ACCEPTED:
                    tmgi_allocated = true;      /* it goes with the session, as an allocated one does */
                    break;
                case SMF_NMBSMF_FOREIGN_TMGI_INVALID:
                    ogs_error("MBS Session Create: mbsSessionId.tmgi.mbsServiceId is not 6 hexadecimal digits");
                    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        message, "Error input parameters",
                        "MBS Session Create failed, [mbsSessionId.tmgi.mbsServiceId] is not 6 hexadecimal digits",
                        NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
                    rv = OGS_ERROR;
                    goto cleanup;
                case SMF_NMBSMF_FOREIGN_TMGI_NO_ROOM:
                    ogs_error("MBS Session Create: no room for the TMGI of another MB-SMF");
                    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                        message, "Insufficient resources", "MBS Session Create failed, no room for another TMGI",
                        NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES);
                    rv = OGS_ERROR;
                    goto cleanup;
                default:
                    break;
                }
            }

            // Error checking, TMGI not found
            if (!tmgi) {
                // TMGI not found, send error (404 + UNKNOWN_TMGI)
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                    message, "Unknown TMGI", "Requested MBS Session Create failed, TMGI provided expired or cannot be found",
                    NMBSMF_MBSSESSION_UNKNOWN_TMGI);
                rv = OGS_ERROR;
                goto cleanup;
            }
        }
    }

    // Extract MBS Service Area if present
    if (CreateReqData->mbs_session->mbs_service_area) {
        if (CreateReqData->mbs_session->mbs_service_area->ncgi_list) {
            OpenAPI_lnode_t *node;
            OpenAPI_list_for_each(CreateReqData->mbs_session->mbs_service_area->ncgi_list, node) {
                OpenAPI_lnode_t *cell_node;
                if (!mbs_service_area) mbs_service_area = (__typeof__(mbs_service_area))ogs_calloc(1, sizeof(*mbs_service_area));
                if (!mbs_service_area->ncgi_tai_list)
                    mbs_service_area->ncgi_tai_list =
                            (__typeof__(mbs_service_area->ncgi_tai_list))ogs_calloc(1, sizeof(*mbs_service_area->ncgi_tai_list));
                OpenAPI_ncgi_tai_t *api_ncgi_tai = (OpenAPI_ncgi_tai_t*)node->data;
                ncgi_tai = (ogs_ncgi_tai_t*)ogs_calloc(1, sizeof(*ncgi_tai));
                if (!smf_nmbsmf_parse_tai(stream, message, &ncgi_tai->tai, api_ncgi_tai->tai)) {
                    rv = OGS_ERROR;
                    goto cleanup;
                }
                OpenAPI_list_for_each(api_ncgi_tai->cell_list, cell_node) {
                    OpenAPI_ncgi_t *api_ncgi = (OpenAPI_ncgi_t*)cell_node->data;
                    ncgi = (ogs_ncgi_t*)ogs_calloc(1, sizeof(*ncgi));
                    if (!smf_nmbsmf_parse_ncgi(stream, message, ncgi, api_ncgi)) {
                        rv = OGS_ERROR;
                        goto cleanup;
                    }
                    ogs_list_add(&ncgi_tai->cell_list, ncgi);
                    ncgi = NULL;
                }
                ogs_list_add(mbs_service_area->ncgi_tai_list, ncgi_tai);
                ncgi_tai = NULL;
            }
        }
        if (CreateReqData->mbs_session->mbs_service_area->tai_list) {
            OpenAPI_lnode_t *node;
            OpenAPI_list_for_each(CreateReqData->mbs_session->mbs_service_area->tai_list, node) {
                if (!mbs_service_area) mbs_service_area = (__typeof__(mbs_service_area))ogs_calloc(1, sizeof(*mbs_service_area));
                if (!mbs_service_area->tai_list)
                    mbs_service_area->tai_list =
                            (__typeof__(mbs_service_area->tai_list))ogs_calloc(1, sizeof(*mbs_service_area->tai_list));
                OpenAPI_tai_t *api_tai = (OpenAPI_tai_t*)node->data;
                tai = (ogs_tai_t*)ogs_calloc(1, sizeof(*tai));
                if (!smf_nmbsmf_parse_tai(stream, message, tai, api_tai)) {
                    rv = OGS_ERROR;
                    goto cleanup;
                }
                ogs_list_add(mbs_service_area->tai_list, tai);
                tai = NULL;
            }
        }

        /* The NR NTN Intended Service Areas (TS 29.571 V19.8.0 clause 5.9.4.4, intendedServAreaList), kept as received */
        if (CreateReqData->mbs_session->mbs_service_area->intended_serv_area_list) {
            if (!smf_mbs_service_area_take_intended(&mbs_service_area,
                        CreateReqData->mbs_session->mbs_service_area->intended_serv_area_list)) {
                ogs_error("MBS Session Create: invalid intendedServAreaList");
                /* Why: an optional IE of the request has a value that cannot be processed.
                 * Basis: 3GPP TS 29.500 V19.7.1, table 5.2.7.2-1. */
                smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                        "Invalid intendedServAreaList",
                        "intendedServAreaList: an empty IntendedServiceArea or more entries than the NGAP list holds",
                        "OPTIONAL_IE_INCORRECT", "/mbsSession/mbsServiceArea/intendedServAreaList");
                rv = OGS_ERROR;
                goto cleanup;
            }
        }
    }

    // Extract External MBS Service Area if present
    if (CreateReqData->mbs_session->ext_mbs_service_area) {
        if (CreateReqData->mbs_session->ext_mbs_service_area->geographic_area_list) {
            OpenAPI_lnode_t *node;
            OpenAPI_list_for_each(CreateReqData->mbs_session->ext_mbs_service_area->geographic_area_list, node) {
                if (!ext_mbs_service_area)
                    ext_mbs_service_area = (__typeof__(ext_mbs_service_area))ogs_calloc(1, sizeof(*ext_mbs_service_area));
                if (!ext_mbs_service_area->geographic_area_list)
                    ext_mbs_service_area->geographic_area_list =
                            (__typeof__(ext_mbs_service_area->geographic_area_list))ogs_calloc(1,
                                        sizeof(*ext_mbs_service_area->geographic_area_list));
                OpenAPI_geographic_area_t *api_geog_area = (OpenAPI_geographic_area_t*)node->data;
                geog_area = (ogs_geographic_area_t*)ogs_calloc(1, sizeof(*geog_area));
                if (!smf_nmbsmf_parse_geographic_area(stream, message, geog_area, api_geog_area)) {
                    rv = OGS_ERROR;
                    goto cleanup;
                }
                ogs_list_add(ext_mbs_service_area->geographic_area_list, geog_area);
                geog_area = NULL;
            }
        }
        if (CreateReqData->mbs_session->ext_mbs_service_area->civic_address_list) {
            OpenAPI_lnode_t *node;
            OpenAPI_list_for_each(CreateReqData->mbs_session->ext_mbs_service_area->civic_address_list, node) {
                if (!ext_mbs_service_area)
                    ext_mbs_service_area = (__typeof__(ext_mbs_service_area))ogs_calloc(1, sizeof(*ext_mbs_service_area));
                if (!ext_mbs_service_area->civic_address_list)
                    ext_mbs_service_area->civic_address_list =
                            (__typeof__(ext_mbs_service_area->civic_address_list))ogs_calloc(1,
                                        sizeof(*ext_mbs_service_area->civic_address_list));
                OpenAPI_civic_address_t *api_civic_addr = (OpenAPI_civic_address_t*)node->data;
                civic_addr = (ogs_civic_address_t*)ogs_calloc(1, sizeof(*civic_addr));
                if (!smf_nmbsmf_parse_civic_address(stream, message, civic_addr, api_civic_addr)) {
                    rv = OGS_ERROR;
                    goto cleanup;
                }
                ogs_list_add(ext_mbs_service_area->civic_address_list, civic_addr);
                civic_addr = NULL;
            }
        }
    }

        // An explicitly-provided TMGI is checked against MBS Sessions already using it; a freshly
        // tmgi_alloc_req'd one is unused by construction and needs no check.
        // smf_mbs_sess_create()'s smf_context_have_matching_mbs_session_id() check catches this only when the
        // TMGI is itself the MBS Session ID (is_tmgi), so a MULTICAST session using SSM as its MBS Session ID
        // alongside a separate explicit TMGI would go unchecked.
    /* A location dependent session is judged by smf_mbs_sess_create(), per MBS session ID and service area
     * (TS 29.532 V19.3.0 table 6.2.7.3-1, MBS_SESSION_ALREADY_CREATED): another part of the same MBS session
     * with another area is not "already created". */
    if (tmgi && (!CreateReqData->mbs_session->is_tmgi_alloc_req ||
                CreateReqData->mbs_session->tmgi_alloc_req == 0) &&
            !(CreateReqData->mbs_session->is_location_dependent &&
              CreateReqData->mbs_session->location_dependent)) {
        if (smf_mbs_sess_find_by_tmgi(tmgi)) {
            ogs_error("MBS Session Create: provided TMGI is already in use by an existing MBS Session");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                message, "Forbidden",
                "MBS Session Create failed, provided TMGI is already in use by an existing MBS Session",
                NMBSMF_MBSSESSION_MBS_SESSION_ALREADY_CREATED);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    /* extMbsServiceArea "shall not be present over other interfaces" than N33 (TS 29.571 V19.8.0 table 5.9.4.6-1). Alone it
     * would be a restriction of the area that this MB-SMF does not apply. */
    if (CreateReqData->mbs_session->ext_mbs_service_area && !CreateReqData->mbs_session->mbs_service_area) {
        ogs_error("MBS Session Create: [extMbsServiceArea] without [mbsServiceArea]");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
            "MBS Session Create failed, [extMbsServiceArea] without [mbsServiceArea]",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    }

    switch (smf_mbs_service_area_complete(&mbs_service_area, CreateReqData->mbs_session->mbs_service_area != NULL,
                service_type,
                CreateReqData->mbs_session->is_location_dependent && CreateReqData->mbs_session->location_dependent,
                &area_detail)) {
    case SMF_MBS_SERVICE_AREA_OK:
        break;
    case SMF_MBS_SERVICE_AREA_ERRONEOUS:
        ogs_error("MBS Session Create: %s", area_detail);
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
            area_detail, NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        rv = OGS_ERROR;
        goto cleanup;
    case SMF_MBS_SERVICE_AREA_DENIED:
        ogs_error("MBS Session Create: %s", area_detail);
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Forbidden",
            area_detail, NMBSMF_MBSSESSION_MBS_POLICY_CONTEXT_DENIED);
        rv = OGS_ERROR;
        goto cleanup;
    }

    // MBS Session create
    mbs_sess = smf_mbs_sess_create(tmgi, tmgi_allocated, ssm, service_type, mbs_service_area, ext_mbs_service_area,
            CreateReqData->mbs_session->is_location_dependent && CreateReqData->mbs_session->location_dependent,
            &create_result);
    tmgi = NULL; // tmgi passed to mbs_sess
    if (mbs_sess)
        mbs_sess->tmgi_alloc_req = tmgi_for_alloc_req;
    ssm = NULL; // ssm passed to mbs_sess
    mbs_service_area = NULL; // mbs_service_area passed to mbs_sess
    ext_mbs_service_area = NULL; // ext_mbs_service_area passed to mbs_sess

    if (!mbs_sess) {
        switch (create_result) {
        case SMF_MBS_SESS_CREATE_POOL_FULL:
            ogs_error("MBS Session Create: no free MBS Session");
            /* TS 29.500 V19.7.1 table 5.2.7.2-1, row INSUFFICIENT_RESOURCES, "500 Internal Server Error": "The
             * request is rejected due to insufficient resources." The MBS session was not created because the
             * MB-SMF is full, not because it already exists. */
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                            message, "Insufficient resources", "MBS Session Create failed, no free MBS session",
                            NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES);
            break;
        case SMF_MBS_SESS_CREATE_NO_AREA_SESSION_ID:
            ogs_error("MBS Session Create: no free Area Session ID in `smf.mbsAreaSessionIdRange`");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                            message, "Insufficient resources", "MBS Session Create failed, no free Area Session ID",
                            NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES);
            break;
        case SMF_MBS_SESS_CREATE_OVERLAPPING_MBS_SERVICE_AREA:
            ogs_error("MBS Session Create: the MBS Service Area overlaps that of a session with the same MBS Session Id");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                            message, "Forbidden", "MBS Session Create failed, [mbsServiceArea] overlaps the service area of an MBS session with the same [mbsSessionId]",
                            NMBSMF_MBSSESSION_OVERLAPPING_MBS_SERVICE_AREA);
            break;
        case SMF_MBS_SESS_CREATE_SSM_OF_OTHER_AREA:
            ogs_error("MBS Session Create: the SSM is that of another MBS service area of the same MBS session");
            /* No application error of table 6.2.7.3-1 names this refusal, ERROR_INPUT_PARAMETERS is the choice of this MB-SMF.
             * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.2.1. */
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                            message, "Error input parameters", "MBS Session Create failed, [ssm] is that of another MBS service area of the same MBS session",
                            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
            break;
        default:
            ogs_error("MBS Session Create: MBS Session Id collides with existing MBS Session");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                            message, "Forbidden", "MBS Session Create failed, [mbsSessionId] has already been used in the same area",
                            NMBSMF_MBSSESSION_MBS_SESSION_ALREADY_CREATED);
            break;
        }
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TMGI and NID together identify the MBS session of an SNPN (TS 23.003 V19.9.0 cl. 30.2: "In a SNPN
     * (Stand-alone Non-Public Network), TMGI is used together with NID (Network Identifier) to identify an
     * MBS Session."): the NID of the request, else the one of this MB-SMF; none for a PLMN. */
    smf_mbs_sess_assign_nid(mbs_sess, (CreateReqData->mbs_session->mbs_session_id &&
            CreateReqData->mbs_session->mbs_session_id->nid) ? CreateReqData->mbs_session->mbs_session_id->nid : NULL);

    /* TS 29.532 V19.3.0 cl. 5.3.2.2.1, step 1, "The content of the POST request may further contain the following
     * parameters: ... DNN; S-NSSAI;". Both go to the MB-UPF in the N4mb Session Establishment Request (TS 29.244
     * V18.10.0 table 7.5.2.1-1: the S-NSSAI IE "shall indicate the S-NSSAI of the PDU session or MBS session") and
     * the S-NSSAI to the AMF in the Namf_MBSBroadcast ContextCreate request. */
    if (CreateReqData->mbs_session->dnn) {
        mbs_sess->dnn = ogs_strdup(CreateReqData->mbs_session->dnn);
        ogs_assert(mbs_sess->dnn);
    }
    if (CreateReqData->mbs_session->start_time) {
        mbs_sess->start_time = ogs_strdup(CreateReqData->mbs_session->start_time);
        /* the UEs that join before it are told the start time */
        smf_mbs_timer_init();
    }
    if (CreateReqData->mbs_session->termination_time)
        mbs_sess->termination_time = ogs_strdup(CreateReqData->mbs_session->termination_time);
    if (CreateReqData->mbs_session->snssai) {
        mbs_sess->s_nssai.sst = CreateReqData->mbs_session->snssai->sst;
        mbs_sess->s_nssai.sd = ogs_s_nssai_sd_from_string(CreateReqData->mbs_session->snssai->sd);
        mbs_sess->has_s_nssai = true;
    }

    smf_nmbsmf_take_area_session_policy_id(mbs_sess, CreateReqData->mbs_session);
    smf_nmbsmf_take_associated_session_id(mbs_sess, CreateReqData->mbs_session);

    /* The features both the consumer and this MB-SMF support are the ones of the session; the attributes of MOCNS and REDCAP
     * are still taken when the consumer did not negotiate them, so that a consumer that sends them without supportedFeatures
     * is served as before. Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2. */
    mbs_sess->supported_features = smf_mbs_features_negotiate(requested_features);

    mbs_sess->ingress_tun_addr_req = (CreateReqData->mbs_session->is_ingress_tun_addr_req &&
                                      CreateReqData->mbs_session->ingress_tun_addr_req != 0);

    // TS 23.247 V19.3.0 cl.7.2.1.3 step 4: "The SMF determines whether the user is authorized to
    // join the Multicast MBS session taking into account the MBS subscription data received from
    // the UDM and the Any UE indication if received from the MB-SMF." Stored here so a later join
    // request's own authorization check (smf_ue_mbs_join_authorized(), src/smf/mbs-join.h) can
    // consult it.
    mbs_sess->any_ue_ind = (CreateReqData->mbs_session->is_any_ue_ind &&
                            CreateReqData->mbs_session->any_ue_ind != 0);

        // locationDependent and areaSessionId in the response reflect what was requested: smf_mbs_sess_create()
        // sets the first and allocates the Area Session ID (TS 29.532 V19.3.0 cl. 5.3.2.2.1: "the MB-SMF shall
        // allocate a unique Area Session ID within the MBS session for the MBS Service Area").

    /* [Implementation-defined] Jaime (UPV): without activityStatus a multicast MBS session is created active.
     * TS 29.571 V19.8.0 clause 5.9.4.6 gives the attribute no default (“This IE may be provided if the "serviceType"
     * attribute indicates a multicast MBS session.”). This one value is what the MB-UPF, the NG-RAN and the consumer
     * are given. */
    if (is_multicast_service) {
        mbs_sess->activity_status = CreateReqData->mbs_session->activity_status ?
            CreateReqData->mbs_session->activity_status : OpenAPI_mbs_session_activity_status_ACTIVE;
    }

        // MBS QoS Flow information supplied by the AF is read here: TS 29.571
        // MbsSession.mbsServInfo.mbsMediaComps, each carrying an mbsQoSReq. It is the only real per-flow QoS
        // data this SMF receives, and without reading it
        // ngap_build_mbs_session_setup_or_modification_request_transfer() has nothing to build from. The AF
        // interface does supply it: rt-mbs-function's MediaComp.cc and QoSReq.cc forward exactly this data.
        // QFI is not part of the schema, so one is assigned sequentially per media component present, matching
        // this SMF's existing convention for regular-PDU-session QFIs.
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    {
        smf_mbs_qos_flow_t *qos_flow = NULL;
        uint8_t next_qfi = 1;

        smf_mbs_qos_flows_from_service_info(CreateReqData->mbs_session->mbs_serv_info, &mbs_sess->mbs_qos_flow_list);
        ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, qos_flow)
            qos_flow->qfi = next_qfi++;
        if (!CreateReqData->mbs_session->mbs_serv_info ||
                !CreateReqData->mbs_session->mbs_serv_info->mbs_media_comps ||
                !((smf_mbs_qos_flow_t *)ogs_list_first(&mbs_sess->mbs_qos_flow_list))->med_comp_num)
            ogs_warn("MBS Session Create: no mbsServInfo/mbsMediaComps QoS supplied, "
                     "using a single default QoS flow (5QI 9)");

        /* The documents an Update modifies: the service information and the service area as sent */
        mbs_sess->mbs_serv_info_json = smf_mbs_service_info_to_json(CreateReqData->mbs_session->mbs_serv_info);
        mbs_sess->mbs_service_area_json = smf_mbs_service_area_to_json(CreateReqData->mbs_session->mbs_service_area);
    }

    smf_nmbsmf_take_fsa_ids(mbs_sess, CreateReqData->mbs_session, is_multicast_service);
    smf_mbs_sess_take_security_context(mbs_sess, CreateReqData->mbs_session, is_multicast_service);

    /* TS 29.532 V19.3.0 cl. 5.3.2.2.1: the Create request of a broadcast session may carry the "NR RedCap UE
     * information"; the MB-SMF forwards it in the N2 SM information (see the builder of the transfer). */
    mbs_sess->nr_red_cap_ue_info = smf_mbs_nr_red_cap_from_string(
            CreateReqData->mbs_session->nr_red_cap_ue_info == OpenAPI_nr_red_cap_ue_info_NULL ? NULL :
            OpenAPI_nr_red_cap_ue_info_ToString(CreateReqData->mbs_session->nr_red_cap_ue_info));

    /*********************************************************************
     * Send PFCP N4mb Session Establishment Request to the UPF
     *********************************************************************/

    if (!smf_mbs_upf_any_associated() || !smf_mbs_sess_create_mbs_data_forwarding(mbs_sess)) {
        /* Why: with no MB-UPF associated the service of this MB-SMF is out, and the consumer is told to select another MB-SMF. No clause tells
         * when the service is out; it is when none of the PFCP peers is associated.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2, NF_SERVICE_FAILOVER. */
        bool out_of_service = !smf_mbs_upf_any_associated();

        /* Why: the QERs of the flows, and the one of the Session-AMBR, do not fit the OGS_MAX_NUM_OF_QER of a PFCP session, which is
         * insufficient resources, a 500 in the table of the status codes of the application errors.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
        ogs_error("MBS Session Create: %s", out_of_service ? "no MB-UPF is associated" : mbs_sess->pfcp_node ?
                "more MBS QoS flows than can be provisioned over N4mb" : "no MB-UPF to serve the MBS session");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
            message, out_of_service ? "Service unavailable" : "Insufficient resources", out_of_service ?
            "MBS Session Create failed, no MB-UPF is associated" : mbs_sess->pfcp_node ?
            "MBS Session Create failed, too many MBS QoS flows for this MB-SMF" :
            "MBS Session Create failed, no MB-UPF to serve the MBS session",
            out_of_service ? "NF_SERVICE_FAILOVER" : NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES);
        smf_mbs_sess_release(mbs_sess);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* the status subscription of the request, for the session just made (its events are about this session) */
    if (CreateReqData->mbs_session->mbs_session_subsc) {
        OpenAPI_mbs_session_subscription_t *subsc = CreateReqData->mbs_session->mbs_session_subsc;

        if (!smf_mbs_subsc_add(mbs_sess, smf_mbs_subsc_events_from_list(subsc->event_list, NULL),
                    subsc->notify_uri, subsc->notify_correlation_id, subsc->expiry_time, subsc->nfc_instance_id)) {
            ogs_error("MBS Session Create: the notifyUri of the status subscription cannot be used");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Error input parameters",
                "MBS Session Create failed, [mbsSessionSubsc.notifyUri] is not a URI to notify",
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
            smf_mbs_sess_release(mbs_sess);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    /* TS 23.247 V18.8.0 clause 7.1.1.3 steps 21 and 22 (with dynamic PCC deployed): "The MB-SMF discovers the PCF using
     * NRF." and "The MB-SMF sends an Npcf_MBSPolicyControl_Create Request (MBS Session ID, [Area Session policy ID], [MBS
     * Service Information (as defined in clause 6.14)]) for the MBS session towards the PCF.", before the steps "Same
     * as steps 14-22 in Figure 7.1.1.2-1", which set up the user plane. */
    if (smf_mbs_policy_control_enabled(NULL)) {
        if (!smf_mbs_pcf_create_send(mbs_sess, stream)) {
            /* the consumer has been answered */
            smf_mbs_sess_release(mbs_sess);
            rv = OGS_ERROR;
            goto cleanup;
        }
    } else {
        smf_nmbsmf_mbs_session_create_continue(mbs_sess, stream);
    }

cleanup:
    if (mbs_service_area)
        ogs_mbs_service_area_free(mbs_service_area);

    if (ext_mbs_service_area)
        ogs_ext_mbs_service_area_free(ext_mbs_service_area);

    if (ncgi)
        ogs_ncgi_free(ncgi);

    if (tai)
        ogs_tai_free(tai);

    if (ncgi_tai)
        ogs_ncgi_tai_free(ncgi_tai);

    if (geog_area)
        ogs_geographic_area_free(geog_area);

    if (civic_addr)
        ogs_civic_address_free(civic_addr);

    if (expiration_time)
        ogs_free(expiration_time);

    if (ssm)
        ogs_free(ssm);

    if (service_type)
        ogs_free(service_type);

    if (tmgi_allocated && tmgi)
        smf_tmgi_deallocate(tmgi);

    if (rv == OGS_OK)
        return true;
    else
        return false;
}

/* The rest of an MBS Session Create: the charging of the session at the CHF when MBS charging has a CHF (TS 32.279 V19.0.0
 * clause 5.2.2.2.2, step 13ch-a, after the derivation of the QoS and before the steps "14 to 22" of TS 23.247 V19.3.0
 * clause 7.1.1.2), then the N4mb Session Establishment, whose answer answers the consumer on \p stream */
void smf_nmbsmf_mbs_session_create_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    bool go_on = true;

    ogs_assert(mbs_sess);
    ogs_assert(stream);

    if (smf_mbs_chf_enabled(NULL)) {
        if (smf_mbs_chf_create_send(mbs_sess, stream, &go_on)) {
            /* the Create goes on when the CHF has answered */
            return;
        }
        if (!go_on) {
            /* the consumer has been answered */
            smf_nmbsmf_mbs_session_close(mbs_sess);
            return;
        }
    }

    smf_nmbsmf_mbs_session_charged_continue(mbs_sess, stream);
}

/* The N4mb Session Establishment of an MBS Session Create, after the charging of the session */
void smf_nmbsmf_mbs_session_charged_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_assert(mbs_sess);
    ogs_assert(stream);

    if (smf_5gc_pfcp_n4mb_send_session_establishment_request(mbs_sess, 0, stream) != OGS_OK)
        smf_n4mb_handle_session_establishment_failure(mbs_sess, stream);
}

/* The release of an MBS session once the MBS Policy Association is deleted (or none was made): the AMFs, the MB-UPF,
 * and the answer to the consumer on \p stream (NULL when it is gone) */
void smf_nmbsmf_mbs_session_release_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(mbs_sess);

    /* TS 29.532 V19.3.0 cl. 5.3.2.8.1: the subscribers are told "the new broadcast delivery status (e.g. the MBS
     * session has been STARTED or TERMINATED)" */
    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0)
        smf_mbs_sess_report_broadcast_delivery_status(mbs_sess, OpenAPI_broadcast_delivery_status_TERMINATED);
    /* The subscribers to the multicast context are told of the release (SESSION_RELEASE).
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
    smf_mbs_ctx_report_release(mbs_sess);
    /* The NG-RAN nodes of an active multicast MBS session are told to deactivate it, before the UEs are removed from it.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3. */
    smf_mbs_sess_deactivation_at_release(mbs_sess);
    /* The UEs that joined the multicast MBS session are removed from it. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.3. */
    smf_mbs_removal_tell_released(mbs_sess);

        // Fires both real release triggers, to the AMF and the UPF, while mbs_sess is still valid; releasing
        // the local smf_mbs_sess_t here instead would make the release chain local bookkeeping only and fill
        // the UPF's fixed-size MBS session pool (OGS_MAX_NUM_OF_MBS_SESSIONS) across create and delete cycles.
        // This mirrors the create path, where smf_n4mb_handle_session_establishment_response() answers its
        // northbound caller before its own follow-on Namf_MBSBroadcast create completes. The local
        // smf_mbs_sess_t is freed only once the UPF's N4mb Session Deletion Response arrives, in
        // smf_n4mb_handle_session_deletion_response() (n4mb-handler.c).

    // Release the AMF/NGAP broadcast contexts that were actually created for this session (a Multicast session,
    // or a Broadcast session that never got far enough to receive a mbsContextRef, has nothing to release here).
    // TS 23.247 V18.8.0 cl. 7.3.2 step 3: "MB-SMF sends Namf_MBSBroadcast_ContextRelease request (TMGI) to the
    // AMF(s) that has been involved in the MBS Session."
    smf_sbi_send_mbs_broadcast_context_delete_all(mbs_sess);

    // Release the UPF-side N4mb PFCP session. If no PFCP peer was ever associated (e.g. the session
    // never got far enough to be established), there is nothing to tell the UPF -- release local state
    // directly instead of waiting for a response that will never come.
    if (mbs_sess->pfcp_node) {
        int r = smf_5gc_pfcp_n4mb_send_session_deletion_request(mbs_sess);
        if (r != OGS_OK) {
            ogs_error("Failed to send N4mb Session Deletion Request, releasing local state anyway");
            smf_mbs_chf_release_session(mbs_sess);
        }
    } else {
        smf_mbs_chf_release_session(mbs_sess);
    }

    /*********************************************************************
     * Send HTTP_STATUS_NO_CONTENT (/nmbsmf-mbssession/v1/mbs-sessions) to the consumer NF
     *********************************************************************/

    /* the consumer may be gone while the PCF was asked */
    if (!stream)
        return;

    memset(&sendmsg, 0, sizeof(sendmsg));

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);

    ogs_assert(response);

    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

}

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.3.2.4 - Nmbsmf_MBSSession Service - MBS Session Release service operation
 */
bool smf_nmbsmf_handle_mbs_session_release(
    smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    // TODO (borieher): Not handling the 307 Temporary Redirect and 308 Permanent Redirect errors for now
    ogs_debug("MBS Session release request received");

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(message);
    ogs_assert(mbs_sess);

        // Idempotent: only the first Release call triggers the AMF and UPF release chain, and a duplicate
        // replies 204 without touching mbs_sess again, which may already be mid-teardown or freed by then.
        // MBSF's delete-cascade can send up to three Nmbsmf_MBSSession Release requests for the same session
        // at the same instant, and without this they run concurrently against one still-live mbs_sess.
    if (mbs_sess->release_triggered) {
        ogs_warn("MBS Session release requested again for an already-releasing session -- ignoring "
                "duplicate (mbsSessionRef[%s])", mbs_sess->mbs_session_ref);
        memset(&sendmsg, 0, sizeof(sendmsg));
        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        return true;
    }
    /* The MBS Policy Association is being created or updated at the PCF: the release waits for the answer, which the
     * consumer asks again for. TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error": "The
     * request is rejected due to generic error condition in the NF." (no clause names a cause for this case) */
    if (mbs_sess->pcf_pending) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Internal Server Error", "Requested MBS Session Release failed, the MBS policy of the MBS session is "
                "being negotiated with the PCF", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return false;
    }

    /* The MB-UPFs that the MBS service area of an Update needs are being asked to take the session: the release waits for their answers, which
     * the consumer asks again for (as for the PCF). TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error": "The
     * request is rejected due to generic error condition in the NF." (no clause names a cause for this case) */
    if (mbs_sess->add_pending) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Internal Server Error", "Requested MBS Session Release failed, the MB-UPFs of the new MBS service area "
                "of an Update are being set up", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return false;
    }

    smf_nmbsmf_mbs_session_release_start(mbs_sess, stream);

    return true;
}

void smf_nmbsmf_mbs_session_release_start(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_assert(mbs_sess);
    ogs_assert(!mbs_sess->release_triggered);
    ogs_assert(!mbs_sess->pcf_pending);

    mbs_sess->release_triggered = true;
    smf_mbs_indiv_session_changed(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.1.1.5 (MBS Session Deletion with PCC): "The MB-SMF sends the Npcf_MBSPolicyControl_Delete
     * Request to request the deletion of the SM Policy Association with the PCF.", then steps "Same as steps 5-14 in
     * Figure 7.1.1.4-1": the release of the AMFs and the MB-UPF, and the answer to the consumer. The release goes on
     * whatever the PCF answers. */
    if (mbs_sess->pcf_policy_id && smf_mbs_pcf_delete_send(mbs_sess, stream))
        return;

    smf_nmbsmf_mbs_session_release_continue(mbs_sess, stream);
}

void smf_nmbsmf_mbs_session_close(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    mbs_sess->release_triggered = true;
    if (!smf_mbs_pcf_close(mbs_sess))
        smf_mbs_chf_release_session(mbs_sess);
}

/* Answers the consumer when the result of an Update is not acceptable; returns whether it did. */
static bool patch_update_refused(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        smf_mbs_update_result_e update_result, const char *update_detail)
{
    switch (update_result) {
    case SMF_MBS_UPDATE_OK:
        return false;
    case SMF_MBS_UPDATE_PATCH_FAILED:
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Update failed",
                update_detail, "INVALID_MSG_FORMAT");
        return true;
    case SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS:
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters",
                update_detail, NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        return true;
    case SMF_MBS_UPDATE_POLICY_CONTEXT_DENIED:
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Forbidden",
                update_detail, NMBSMF_MBSSESSION_MBS_POLICY_CONTEXT_DENIED);
        return true;
    /* The refusal is required (TS 23.247 V19.3.0 clause 6.2.3). Table 6.2.3.3.3.1-3 of TS 29.532 V19.3.0 does not list
     * OVERLAPPING_MBS_SERVICE_AREA for the Update (only for the creation), so the cause is the common one of the optional IE
     * that has a value that prevents the processing, with the attribute in invalidParams.
     * TS 29.532 V19.3.0 clause 5.3.2.3.1: “For a 4xx/5xx response, the message body may contain a ProblemDetails structure with the "cause" attribute set to one of the application errors listed in Table 6.2.3.3.3.1-3.”
     *
     * TS 29.500 V19.7.1 Table 5.2.7.2-1: “OPTIONAL_IE_INCORRECT | 400 Bad Request | An optional IE (within the JSON body or within an HTTP header) for an HTTP method was received with a semantically incorrect value that prevents successful processing of the service request. (NOTE 1)”
     */
    case SMF_MBS_UPDATE_OVERLAPPING_MBS_SERVICE_AREA:
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Overlapping MBS service area",
                update_detail, "OPTIONAL_IE_INCORRECT", "/mbsServiceArea");
        return true;
    case SMF_MBS_UPDATE_FILTER_RESTRICTIONS_NOT_RESPECTED:
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                "Filter restrictions not respected", update_detail,
                NMBSMF_MBSSESSION_FILTER_RESTRICTIONS_NOT_RESPECTED);
        return true;
    case SMF_MBS_UPDATE_INVALID_MBS_SERVICE_INFO:
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                "Invalid MBS service information", update_detail, NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO);
        return true;
    default:
        /* Why: the result left is the flows that do not fit the PFCP session, which is insufficient resources, a 500.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Insufficient resources", update_detail, NMBSMF_MBSSESSION_INSUFFICIENT_RESOURCES);
        return true;
    }
}

/* The activity status a patch item sets: "ACTIVE" or "INACTIVE" by "add" or "replace"; NULL otherwise */
static OpenAPI_mbs_session_activity_status_e patch_item_activity_status(OpenAPI_patch_item_t *item)
{
    char *value;

    if (item->op != OpenAPI_patch_operation_add && item->op != OpenAPI_patch_operation_replace)
        return OpenAPI_mbs_session_activity_status_NULL;
    value = item->value ? cJSON_GetStringValue(item->value->json) : NULL;
    return value ? OpenAPI_mbs_session_activity_status_FromString(value) : OpenAPI_mbs_session_activity_status_NULL;
}

/* The activity status of an Update that was applied: the session takes it, then the MB-UPF and the AMFs are told */
static void activity_status_apply(smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *patch_items)
{
    OpenAPI_mbs_session_activity_status_e was = mbs_sess->activity_status;
    OpenAPI_mbs_session_activity_status_e status = OpenAPI_mbs_session_activity_status_NULL;
    bool forwarding_stopped = smf_mbs_sess_forwarding_stopped(mbs_sess);
    bool af_overrides_mb_upf;
    smf_mbs_activity_change_t change;
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (item && item->path && !strcmp(item->path, "/activityStatus"))
            status = patch_item_activity_status(item);
    }
    if (!status)
        return;
    mbs_sess->activity_status = status;
    /* A session that the MB-UPF deactivated and the AF now deactivates (clause 5.34.2.4: "if the deactivation is requested by the AF"):
     * its FARs buffer with NOCP, and the AF's deactivation has them drop. The AF writing the status ends the MB-UPF's deactivation. */
    af_overrides_mb_upf = smf_mbs_sess_af_wrote_activity_status(mbs_sess);
    /* Why: a change of the activity status is a chargeable event of the MBS session.
     * Basis: 3GPP TS 32.279 V19.0.0, clause 5.2.1.2. */
    if (status != was)
        smf_mbs_chf_activity_changed(mbs_sess);

    memset(&change, 0, sizeof(change));
    /* Only the transition into ACTIVE starts the activation procedure, not every PATCH
     * naming activityStatus. TS 23.247 V18.8.0 clause 7.2.5.1 describes it as the state
     * change: "The multicast session state transits from Inactive to Active after MBS
     * Session activation procedure". Acting on an ACTIVE-to-ACTIVE write would page the
     * UEs again for a session that is already active. */
    change.activated = status == OpenAPI_mbs_session_activity_status_ACTIVE &&
        was != OpenAPI_mbs_session_activity_status_ACTIVE;
    /* TS 23.247 V19.3.0 clause 7.2.5.3 step 1: "AF sends MBS Deactivation request (TMGI) to the MB-SMF directly".
     * A session created without an activity status counts as active, as one the AF never deactivated: the MB-UPF forwards it
     * (only INACTIVE drops), so an Update to INACTIVE has to deactivate it too. */
    change.deactivated = status == OpenAPI_mbs_session_activity_status_INACTIVE &&
        was != OpenAPI_mbs_session_activity_status_INACTIVE;
    change.stop_forwarding = (!forwarding_stopped && smf_mbs_sess_forwarding_stopped(mbs_sess)) || af_overrides_mb_upf;
    change.resume_forwarding = forwarding_stopped && !smf_mbs_sess_forwarding_stopped(mbs_sess);

    /* The steps that follow, for the MB-UPF, the AMFs, the subscribers and the PDU sessions, are the same for the AF's request and for
     * the reports of the MB-UPF (smf_mbs_sess_activity_changed()). */
    smf_mbs_sess_activity_changed(mbs_sess, &change);
}

/* The Update applied to the session, the user plane and the AMFs, and the answer to the consumer on \p stream */
/* The PFCP session of the MBS session is being restored at the MB-UPF after its restart and is not there to be told of a change of the
 * QoS flows: the update is refused instead of being applied to the MB-SMF alone. No clause names a cause for this case; the answer is
 * the generic error (SYSTEM_FAILURE, 500 Internal Server Error):
 *
 * TS 29.500 V19.7.1 Table 5.2.7.2-1: “The request is rejected due to generic error condition in the NF.”
 */
static bool patch_refused_while_restoring(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    if (!smf_mbs_sess_restoring_any(mbs_sess))
        return false;
    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
            "Internal Server Error", "Requested MBS Session Update failed, the MBS session is being restored at "
            "the MB-UPF", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
    return true;
}

bool smf_nmbsmf_mbs_session_patch_apply(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, OpenAPI_list_t *patch_items, bool has_modifications)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    smf_mbs_update_t update;
    smf_mbs_ctx_qos_snapshot_t qos_before;
    smf_mbs_update_result_e update_result = SMF_MBS_UPDATE_OK;
    const char *update_detail = NULL;
    bool legs_changed = false;

    memset(&sendmsg, 0, sizeof(sendmsg));

    /* an MB-UPF may have restarted while the PCF, or another MB-UPF, was asked: the MB-UPFs that the Update asked for are not needed */
    if (patch_refused_while_restoring(mbs_sess, stream, message)) {
        if (mbs_sess->legs_added)
            smf_mbs_sess_legs_reselect(mbs_sess);
        return false;
    }

    /* The attributes of the Update are applied together: all or none (TS 29.500 V19.7.1 cl. 5.2.7.2: a request
     * that cannot be fulfilled is rejected with the most similar status code, "400 Bad Request" for what the
     * client caused and "500 Server Internal Error" for the server). The causes are those of TS 29.532 V19.3.0
     * table 6.2.3.3.3.1-3 (INVALID_MBS_SERVICE_INFO, ERROR_INPUT_PARAMETERS) and of TS 29.500 table 5.2.7.2-1
     * (INVALID_MSG_FORMAT, INSUFFICIENT_RESOURCES). */
    memset(&update, 0, sizeof(update));
    smf_mbs_ctx_qos_snapshot(mbs_sess, &qos_before);
    if (has_modifications)
        update_result = smf_mbs_sess_update(mbs_sess, patch_items, &update, &update_detail);
    if (patch_update_refused(stream, message, update_result, update_detail)) {
        /* the MB-UPFs that the Update asked for its MBS service area are not needed */
        if (mbs_sess->legs_added)
            smf_mbs_sess_legs_reselect(mbs_sess);
        return false;
    }

    /* The MB-UPFs follow the MBS service area: each keeps the tracking areas that the selection gives it, and one that serves none is released.
     * Basis: TS 23.247 V19.3.0 clause 7.1.3: "The selection and reselection of the MB-UPF are performed by the MB-SMF by considering MB-UPF
     * deployment. For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into
     * consideration for MB-UPF selection." */
    if (update.area_changed || mbs_sess->legs_added)
        legs_changed = smf_mbs_sess_legs_reselect(mbs_sess);

    /* TS 29.532 V19.3.0 cl. 5.3.2.3.1 step 2b: the "200 OK" response carries "the representation of the updated
     * MBS session including the reduced MBS service area in the redMbsServArea attribute", step 2a, otherwise, "204
     * No Content". (Status codes are named without quotation marks here: the specification writes them inside
     * its own quotation marks, which cannot nest inside a quoted sentence.) */
    OpenAPI_mbs_service_area_t *Red_mbs_service_area = NULL;
    bool area_reduced = update.area_reduced && mbs_sess->mbs_service_area;

    if (!area_reduced) {
        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    } else {
        OpenAPI_update_rsp_data_t *UpdateRspData = NULL;

        Red_mbs_service_area = ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area);
        UpdateRspData = OpenAPI_update_rsp_data_create(
                smf_mbs_sess_build_representation(mbs_sess, Red_mbs_service_area, NULL));
        sendmsg.UpdateRspData = UpdateRspData;

        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);

        if (UpdateRspData)
            OpenAPI_update_rsp_data_free(UpdateRspData);
    }

    /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Session Context Update" */
    if (update.area_changed || update.service_info_changed || update.contact_pcf_ind_changed || update.n2_info_changed)
        smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_CONTEXT_UPDATE);

    /* TS 23.247 V18.8.0 cl. 7.1.1.6 steps 5-6: "MB-SMF may need to update MB-UPF, e.g. if new MBS QoS Flow is to be
     * created, or existing MBS QoS Flow is to be deleted." */
    if (update.flow_change.num_added || update.flow_change.num_removed || update.flow_change.num_updated) {
        smf_n4mb_modification_t mod;

        memset(&mod, 0, sizeof(mod));
        mod.flows = &update.flow_change;
        if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK)
            ogs_error("MBS Session Update: the MB-UPF could not be told of the change of the QoS flows "
                    "(mbsSessionRef[%s])", mbs_sess->mbs_session_ref);
        smf_mbs_sess_send_tunnels_to_added_flows(mbs_sess, &update.flow_change);
        /* the Create FAR of a new flow forwards: in an inactive session it drops */
        if (update.flow_change.num_added && smf_mbs_sess_forwarding_stopped(mbs_sess))
            smf_mbs_sess_send_apply_action(mbs_sess);
    }

    /* TS 23.247 V18.8.0 cl. 7.3.3 step 2: for a broadcast MBS session "The MB-SMF sends Namf_MBSBroadcast_
     * ContextUpdate Request (TMGI, N2 SM information (...), [updated MBS service area]) to the AMFs." The updated
     * area is sent when the area changed; the N2 information says whether it changed. */
    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0 &&
            (update.area_changed || update.n2_info_changed || legs_changed))
        /* the AMFs of an MB-UPF that changed are given the transfer of the MB-UPF of their tracking area */
        smf_sbi_send_mbs_broadcast_context_update_all(mbs_sess, update.area_changed, update.n2_info_changed || legs_changed);

    /* TS 23.247 V19.3.0 clause 7.2.6: "For QoS updates steps 3 to 7 are performed." and "For MBS Service Area update
     * steps 3 to 7 may be performed to allow NG-RAN to terminate data transmission in the area which is no longer in the
     * MBS Service Area." One update carries both. */
    if (ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") == 0) {
        bool area = update.area_changed && mbs_sess->mbs_service_area;
        bool flows = update.flow_change.num_added || update.flow_change.num_removed ||
            update.flow_change.num_modified;

        if (area || flows)
            smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ,
                    area, flows ? &update.flow_change : NULL);
        /* The UEs that joined get the QoS flows dedicated for multicast the update adds, modifies and takes away.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
        if (flows)
            smf_mbs_removal_tell_qos_updated(mbs_sess);
        if (area) {
            smf_mbs_send_service_area_update(mbs_sess);
        }
        /* the Area Of Interest of the UEs that joined follows the new area, or ends with it; a UE that is outside the updated area
         * is one that left the areas of the session.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
        if (update.area_changed)
            smf_mbs_aoi_service_area_updated(mbs_sess);
    }

    ogs_assert(response);

    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    /* The subscribers to the multicast context are told of the QoS flows and the MBS service area an Update changed.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
    if (update.flow_change.num_added || update.flow_change.num_removed || update.flow_change.qos_changed)
        smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_QOS_INFO, &qos_before);
    if (update.area_changed)
        smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_SERVICE_AREA_INFO, NULL);
    /* the MB-UPFs of the session are other ones: its subscribers are given the new list of ingress tunnel addresses */
    if (legs_changed)
        smf_mbs_sess_report_ingress_tunnel_change(mbs_sess);

    /* The subscribers are given the security context an Update changed, and the UEs that joined the session are given the keys
     * again when an MSK changed (one that only changed an MTK leaves them as they are).
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1 and 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
    if (update.security_changed)
        smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_SECURITY_INFO, NULL);
    if (update.msk_changed)
        smf_mbs_security_send_updates(mbs_sess);

    /* the activity status is taken with the rest of the Update, after the PCF if it was asked */
    activity_status_apply(mbs_sess, patch_items);

    return true;
}

/* The attributes of the MBS session that no Update modifies: those of TS 29.571 V19.8.0 clause 5.9.4.6 and of TS 29.532
 * V19.3.0 clause 6.2.6.2.4 that clause 5.3.2.3.1 of the latter does not list. TS 29.500 V19.6.0 clause 5.2.7.2,
 * MODIFICATION_NOT_ALLOWED: "The request is rejected because the contained modification instructions attempt to modify IE
 * which is not allowed to be modified." */
static bool path_is_fixed(const char *path)
{
    static const char *const attributes[] = { "/mbsSessionId", "/tmgiAllocReq", "/tmgi", "/expirationTime", "/serviceType",
        "/locationDependent", "/areaSessionId", "/ingressTunAddrReq", "/ingressTunAddr", "/ssm", "/redMbsServArea",
        "/extRedMbsServArea", "/dnn", "/snssai", "/activationTime", "/startTime", "/terminationTime", "/mbsSessionSubsc",
        "/anyUeInd", "/associatedSessionId", "/areaSessionPolicyId" };

    return smf_mbs_path_is_in(path, attributes, OGS_ARRAY_SIZE(attributes));
}

/* An Update whose items are accepted goes on: the PCF is asked when they need its policy (TS 23.247 V19.3.0 clause 7.1.1.7 step 8, with PCC: the
 * MB-SMF sends an Npcf_MBSPolicyControl_Update Request "(MBS Policy Association ID, [MBS Service Information])" towards the PCF, before the user
 * plane and the AMFs are told (steps 11-16, "Same as steps 5-10 in Figure 7.1.1.6-1")), otherwise it is applied. */
static bool patch_go_on(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, OpenAPI_list_t *patch_items,
        bool has_modifications)
{
    if (has_modifications && smf_mbs_pcf_update_wanted(mbs_sess, patch_items)) {
        smf_mbs_update_t check;
        smf_mbs_update_result_e check_result;
        const char *check_detail = NULL;
        bool sent;

        memset(&check, 0, sizeof(check));
        check_result = smf_mbs_sess_update_check(mbs_sess, patch_items, &check, &check_detail, true);
        if (check.area)
            ogs_mbs_service_area_free(check.area);
        if (patch_update_refused(stream, message, check_result, check_detail)) {
            if (mbs_sess->legs_added)
                smf_mbs_sess_legs_reselect(mbs_sess);
            return false;
        }
        sent = smf_mbs_pcf_update_send(mbs_sess, stream, patch_items, check.serv_info_json);
        if (check.serv_info_json)
            ogs_free(check.serv_info_json);
        if (!sent && mbs_sess->legs_added)
            smf_mbs_sess_legs_reselect(mbs_sess);
        return sent;
    }

    return smf_nmbsmf_mbs_session_patch_apply(mbs_sess, stream, message, patch_items, has_modifications);
}

/* The MB-UPFs that the MBS service area of the Update needs besides those of the session are asked first: with the answer of the last one the
 * Update goes on (smf_nmbsmf_mbs_session_patch_resume()), and nothing of it is applied before. The Update is kept as its patch items in JSON
 * (mbs_sess->add_patch_json) with the stream of its consumer.
 * Basis: TS 23.247 V19.3.0 clause 7.1.3: "The selection and reselection of the MB-UPF are performed by the MB-SMF by considering MB-UPF
 * deployment. For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into consideration
 * for MB-UPF selection." */
static smf_mbs_update_result_e patch_add_legs(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, OpenAPI_list_t *patch_items,
        const char **detail)
{
    smf_mbs_update_t check;
    smf_mbs_update_result_e result;
    int asked;

    memset(&check, 0, sizeof(check));
    result = smf_mbs_sess_update_check(mbs_sess, patch_items, &check, detail, true);
    if (check.serv_info_json)
        ogs_free(check.serv_info_json);
    if (result != SMF_MBS_UPDATE_OK || !check.area) {
        if (check.area)
            ogs_mbs_service_area_free(check.area);
        return result;
    }

    asked = smf_mbs_sess_legs_add_for_area(mbs_sess, check.area);
    ogs_mbs_service_area_free(check.area);
    if (asked < 0) {
        *detail = "An MB-UPF that the new MBS service area needs could not be asked to take the MBS session";
        return SMF_MBS_UPDATE_INSUFFICIENT_RESOURCES;
    }
    if (asked) {
        mbs_sess->add_patch_json = smf_mbs_patch_items_to_json(patch_items);
        mbs_sess->add_patch_stream_id = ogs_sbi_id_from_stream(stream);
    }
    return SMF_MBS_UPDATE_OK;
}

void smf_nmbsmf_mbs_session_patch_resume(smf_mbs_sess_t *mbs_sess, bool served)
{
    ogs_sbi_stream_t *stream = NULL;
    OpenAPI_list_t *patch_items = NULL;

    ogs_assert(mbs_sess);

    if (!mbs_sess->add_patch_json)
        return;
    patch_items = smf_mbs_patch_items_from_json(mbs_sess->add_patch_json);
    ogs_free(mbs_sess->add_patch_json);
    mbs_sess->add_patch_json = NULL;
    if (mbs_sess->add_patch_stream_id >= OGS_MIN_POOL_ID && mbs_sess->add_patch_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(mbs_sess->add_patch_stream_id);
    mbs_sess->add_patch_stream_id = OGS_INVALID_POOL_ID;

    if (!stream) {
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Update request is no longer there", mbs_sess->mbs_session_ref);
        if (mbs_sess->legs_added)
            smf_mbs_sess_legs_reselect(mbs_sess);
    } else if (!served) {
        /* TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error": "The request is rejected due to generic error
         * condition in the NF." (no clause names a cause for this case) */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                "Requested MBS Session Update failed, an MB-UPF of the new MBS service area does not take the MBS session",
                NMBSMF_MBSSESSION_SYSTEM_FAILURE);
    } else if (mbs_sess->release_triggered) {
        /* TS 29.532 V19.3.0 table 6.2.3.3.3.1-3, 404: "UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF." */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found",
                "Requested MBS Session Update failed, the MBS session is being released", NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
    } else {
        patch_go_on(mbs_sess, stream, NULL, patch_items, true);
    }
    smf_mbs_patch_items_free(patch_items);
}

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.3.2.3 - Nmbsmf_MBSSession Service - MBS Session Update service operation
 */
bool smf_nmbsmf_handle_mbs_session_patch(smf_mbs_sess_t *mbs_sess,
                                         ogs_sbi_stream_t *stream,
                                         ogs_sbi_message_t *message)
{
    // TODO (davidjw): Not handling the 307 Temporary Redirect and 308 Permanent Redirect errors for now
    ogs_debug("MBS Session update request received");

    ogs_assert(stream);
    ogs_assert(message);
    ogs_assert(mbs_sess);

    /* A session whose release has begun is no longer there to be updated: TS 29.532 V19.3.0 table 6.2.3.3.3.1-3,
     * 404: "UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF." */
    if (mbs_sess->release_triggered) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "Requested MBS Session Update failed, the MBS session is being released",
                NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
        return false;
    }

    /* The MBS Policy Association is being created, updated or deleted at the PCF: the answer of the PCF is waited for
     * before another change is taken in. TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server
     * Error": "The request is rejected due to generic error condition in the NF." (no clause names a cause for this
     * case) */
    if (mbs_sess->pcf_pending) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Internal Server Error", "Requested MBS Session Update failed, the MBS policy of the MBS session is "
                "being negotiated with the PCF", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return false;
    }

    /* The MB-UPFs that the MBS service area of an earlier Update needs are being asked to take the session: that Update is waited for before
     * another change is taken in. TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error": "The request is
     * rejected due to generic error condition in the NF." (no clause names a cause for this case) */
    if (mbs_sess->add_pending) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Internal Server Error", "Requested MBS Session Update failed, the MB-UPFs of the new MBS service area "
                "of an earlier update are being set up", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return false;
    }

    if (patch_refused_while_restoring(mbs_sess, stream, message))
        return false;

    if (!message->PatchItemList) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    message, "Missing patch list", "Requested MBS Session Update failed, no patch list provided",
                    "INVALID_MSG_FORMAT");
        return false;
    }

    OpenAPI_lnode_t *node;
    bool has_modifications = false;
    OpenAPI_list_for_each(message->PatchItemList, node) {
        OpenAPI_patch_item_t *patch_item = (OpenAPI_patch_item_t*)node->data;
        if (!patch_item->path || !patch_item->op) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    message, "Malformed patch list", "Requested MBS Session Update failed, patch list malformed",
                    "INVALID_MSG_FORMAT");
            return false;
        }
        /* The attributes TS 29.532 V19.3.0 cl. 5.3.2.3.1 lets a consumer modify for a broadcast session (the
         * MBS service area, the MBS service information, the list of MBS FSA IDs) and contactPcfInd are applied
         * together, below. */
        if (smf_mbs_update_path_is_modifiable(patch_item->path)) {
            /* A broadcast MBS session has no security context to modify.
             * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.3.1. */
            if (strncmp(patch_item->path, "/mbsSecurityContext", 19) == 0 && strcmp(mbs_sess->service_type, "MULTICAST")) {
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Update forbidden",
                        "Requested MBS Session Update failed, mbsSecurityContext can only be updated for multicast services",
                        "MODIFICATION_NOT_ALLOWED");
                return false;
            }
            has_modifications = true;
            continue;
        }
        if (path_is_fixed(patch_item->path)) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Update forbidden",
                    "Requested MBS Session Update failed, update not allowed for one or more field paths",
                    "MODIFICATION_NOT_ALLOWED");
            return false;
        }
        SWITCH(patch_item->path)
        CASE("/activityStatus")
            if (strcmp(mbs_sess->service_type, "MULTICAST")) {
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Update forbidden",
                        "Requested MBS Session Update failed, activityStatus can only be updated for multicast services",
                        "MODIFICATION_NOT_ALLOWED");
                return false;
            }
            /* Taken once the whole Update is accepted (activity_status_apply()). A value that is not of
             * MbsSessionActivityStatus: 400 INVALID_MSG_FORMAT (TS 29.500 clause 5.2.7.2). */
            /* [Implementation-defined] Jaime (UPV): The same for an operation other than "add" or "replace". */
            if (!patch_item_activity_status(patch_item)) {
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Bad activity status",
                        "Requested MBS Session Update failed, activityStatus is not set to ACTIVE or INACTIVE",
                        "INVALID_MSG_FORMAT");
                return false;
            }
            break;
        CASE("/extMbsServiceArea")
        CASE("/extMbsServiceArea/geographicAreaList")
        CASE("/extMbsServiceArea/civicAddressList")
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, message, "Update not implemented",
                    "Requested MBS Session Update failed, update for requested field path is not implemented", NULL);
            return false;
        DEFAULT
            /* handle array paths */
            if (!strncmp(patch_item->path, "/extMbsServiceArea/geographicAreaList/", 38) ||
                !strncmp(patch_item->path, "/extMbsServiceArea/civicAddressList", 35)) {
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, message, "Update not implemented",
                        "Requested MBS Session Update failed, update for requested field path is not implemented", NULL);
                return false;
            } else {
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Update path not found",
                        "Requested MBS Session Update failed, patch path not recognised", "INVALID_MSG_FORMAT");
                return false;
            }
        END
    }
    /* The MBS service area of the Update may be one that the MB-UPFs of the session do not serve: the MB-UPFs that serve the rest of it are asked to
     * take the session first, and the Update waits for their answers. */
    if (has_modifications) {
        const char *add_detail = NULL;
        smf_mbs_update_result_e add_result = patch_add_legs(mbs_sess, stream, message->PatchItemList, &add_detail);

        if (patch_update_refused(stream, message, add_result, add_detail))
            return false;
        if (mbs_sess->add_patch_json)
            return true;
    }

    return patch_go_on(mbs_sess, stream, message, message->PatchItemList, has_modifications);
}

static bool smf_nmbsmf_parse_tai(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_tai_t *tai, OpenAPI_tai_t *api_tai)
{
    if (!ogs_sbi_parse_plmn_id(&tai->plmn_id, api_tai->plmn_id)) {
        ogs_error("Parse TAI: Unable to parse the PLMN Id");
        // bad plmn id, send error (400 + ERROR_INPUT_PARAMETERS)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad PLMN Id", "MBS Session: TAI: Unable to parse the PLMN Id",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        return false;
    }
    if (api_tai->tac) tai->tac = ogs_strdup(api_tai->tac);
    if (api_tai->nid) tai->nid = ogs_strdup(api_tai->nid);
    return true;
}

static bool smf_nmbsmf_parse_ncgi(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_ncgi_t *ncgi, OpenAPI_ncgi_t *api_ncgi)
{
    if (!ogs_sbi_parse_plmn_id(&ncgi->plmn_id, api_ncgi->plmn_id)) {
        ogs_error("Parse NCGI: Unable to parse the PLMN Id");
        // bad plmn id, send error (400 + ERROR_INPUT_PARAMETERS)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad PLMN Id", "MBS Session: NCGI: Unable to parse the PLMN Id",
            NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
        return false;
    }
    if (api_ncgi->nr_cell_id) ncgi->nr_cell_id = ogs_strdup(api_ncgi->nr_cell_id);
    if (api_ncgi->nid) ncgi->nid = ogs_strdup(api_ncgi->nid);
    return true;
}

static bool smf_nmbsmf_parse_civic_address(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_civic_address_t *civic_addr,
                                            OpenAPI_civic_address_t *api_civic_addr)
{
    if (api_civic_addr->country) civic_addr->country = ogs_strdup(api_civic_addr->country);
    if (api_civic_addr->a1) civic_addr->a[0] = ogs_strdup(api_civic_addr->a1);
    if (api_civic_addr->a2) civic_addr->a[1] = ogs_strdup(api_civic_addr->a2);
    if (api_civic_addr->a3) civic_addr->a[2] = ogs_strdup(api_civic_addr->a3);
    if (api_civic_addr->a4) civic_addr->a[3] = ogs_strdup(api_civic_addr->a4);
    if (api_civic_addr->a5) civic_addr->a[4] = ogs_strdup(api_civic_addr->a5);
    if (api_civic_addr->a6) civic_addr->a[5] = ogs_strdup(api_civic_addr->a6);
    if (api_civic_addr->prd) civic_addr->prd = ogs_strdup(api_civic_addr->prd);
    if (api_civic_addr->pod) civic_addr->pod = ogs_strdup(api_civic_addr->pod);
    if (api_civic_addr->sts) civic_addr->sts = ogs_strdup(api_civic_addr->sts);
    if (api_civic_addr->hno) civic_addr->hno = ogs_strdup(api_civic_addr->hno);
    if (api_civic_addr->hns) civic_addr->hns = ogs_strdup(api_civic_addr->hns);
    if (api_civic_addr->lmk) civic_addr->lmk = ogs_strdup(api_civic_addr->lmk);
    if (api_civic_addr->loc) civic_addr->loc = ogs_strdup(api_civic_addr->loc);
    if (api_civic_addr->nam) civic_addr->nam = ogs_strdup(api_civic_addr->nam);
    if (api_civic_addr->pc) civic_addr->pc = ogs_strdup(api_civic_addr->pc);
    if (api_civic_addr->bld) civic_addr->bld = ogs_strdup(api_civic_addr->bld);
    if (api_civic_addr->unit) civic_addr->unit = ogs_strdup(api_civic_addr->unit);
    if (api_civic_addr->flr) civic_addr->flr = ogs_strdup(api_civic_addr->flr);
    if (api_civic_addr->room) civic_addr->room = ogs_strdup(api_civic_addr->room);
    if (api_civic_addr->plc) civic_addr->plc = ogs_strdup(api_civic_addr->plc);
    if (api_civic_addr->pcn) civic_addr->pcn = ogs_strdup(api_civic_addr->pcn);
    if (api_civic_addr->pobox) civic_addr->pobox = ogs_strdup(api_civic_addr->pobox);
    if (api_civic_addr->addcode) civic_addr->addcode = ogs_strdup(api_civic_addr->addcode);
    if (api_civic_addr->seat) civic_addr->seat = ogs_strdup(api_civic_addr->seat);
    if (api_civic_addr->rd) civic_addr->rd = ogs_strdup(api_civic_addr->rd);
    if (api_civic_addr->rdsec) civic_addr->rdsec = ogs_strdup(api_civic_addr->rdsec);
    if (api_civic_addr->rdbr) civic_addr->rdbr = ogs_strdup(api_civic_addr->rdbr);
    if (api_civic_addr->rdsubbr) civic_addr->rdsubbr = ogs_strdup(api_civic_addr->rdsubbr);
    if (api_civic_addr->prm) civic_addr->prm = ogs_strdup(api_civic_addr->prm);
    if (api_civic_addr->pom) civic_addr->pom = ogs_strdup(api_civic_addr->pom);
    if (api_civic_addr->usage_rules) civic_addr->usage_rules = ogs_strdup(api_civic_addr->usage_rules);
    if (api_civic_addr->method) civic_addr->method = ogs_strdup(api_civic_addr->method);
    if (api_civic_addr->provided_by) civic_addr->provided_by = ogs_strdup(api_civic_addr->provided_by);

    return true;
}

static bool smf_nmbsmf_parse_geographic_area(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_geographic_area_t *geog_area,
                                            OpenAPI_geographic_area_t *api_geog_area)
{
    /* TODO (David Waring): OpenAPI type for geographic area is incomplete, so ignore until the templates are fixed */
    /* For now just create a point at 0,0 */
    geog_area->shape = ogs_supported_gad_shape_POINT;
    geog_area->point.point.lon = 0.0;
    geog_area->point.point.lat = 0.0;

    return true;
}

/* The request relays the release of the shared delivery of an NG-RAN node: it carries its MBS Distribution Release Request
 * Transfer, TS 29.532 V19.3.0 clause 5.3.2.5.1 ("N2 MBS Session Management Container (see MBS Distribution Setup Request
 * Transfer IE and MBS Distribution Release Request Transfer IE specified in clauses 9.3.5.7 and 9.3.5.10 of 3GPP TS 38.413
 * [20])"). */
static bool context_update_is_release(const OpenAPI_nmbsmf_context_update_req_data_t *request)
{
    return request->n2_mbs_sm_info && request->n2_mbs_sm_info->ngap_ie_type == OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ;
}

smf_nmbsmf_shared_delivery_e smf_nmbsmf_take_shared_delivery(
        smf_mbs_sess_t *mbs_sess, const OpenAPI_nmbsmf_context_update_req_data_t *request)
{
    char *ran_id = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(request);
    ogs_assert(request->nfc_instance_id);

    if (request->is_leave_ind && request->leave_ind) {
        int removed = smf_mbs_sess_shared_amf_remove(mbs_sess, request->nfc_instance_id);

        ogs_info("MBS session mbsSessionRef[%s]: the AMF instance [%s] left the context, %d NG-RAN node(s) forgotten",
                mbs_sess->mbs_session_ref, request->nfc_instance_id, removed);
        return SMF_MBS_SHARED_LEFT;
    }

    if (context_update_is_release(request)) {
        /* The AMF relays the Distribution Release of one NG-RAN node that is not its last one for the session (step 3,
         * TS 23.247 V19.3.0 clause 7.2.2.4): only that node leaves the context. The shared delivery uses the session's
         * low layer SSM, which the MB-UPF keeps for the session, so nothing is removed at the MB-UPF for one node. Without
         * this, the request would run into the setup below, which stores the node again. */
        smf_mbs_shared_node_t *node = NULL;

        if (request->ran_node_id) {
            ran_id = smf_mbs_ran_id_text(request->ran_node_id);
            ogs_assert(ran_id);
            node = smf_mbs_sess_shared_node_find(mbs_sess, request->nfc_instance_id, ran_id);
        }
        if (node) {
            smf_mbs_sess_shared_node_remove(mbs_sess, node);
            ogs_info("MBS session mbsSessionRef[%s]: NG-RAN node %s has released shared delivery through the AMF "
                    "instance [%s]", mbs_sess->mbs_session_ref, ran_id, request->nfc_instance_id);
        } else {
            ogs_warn("MBS session mbsSessionRef[%s]: Distribution Release of an NG-RAN node not in the context [%s]",
                    mbs_sess->mbs_session_ref, ran_id ? ran_id : "no RAN node ID");
        }
        if (ran_id)
            ogs_free(ran_id);
        return SMF_MBS_SHARED_RELEASED;
    }

    if (!request->ran_node_id) {
        /* table 6.2.6.2.5-1: "This IE shall be included by the AMF." */
        ogs_warn("MBS session mbsSessionRef[%s]: the ContextUpdate of the AMF instance [%s] names no NG-RAN node",
                mbs_sess->mbs_session_ref, request->nfc_instance_id);
        return SMF_MBS_SHARED_UNCHANGED;
    }

    ran_id = smf_mbs_ran_id_text(request->ran_node_id);
    ogs_assert(ran_id);
    if (smf_mbs_sess_shared_node_set(mbs_sess, request->nfc_instance_id, ran_id))
        ogs_info("MBS session mbsSessionRef[%s]: NG-RAN node %s has established shared delivery through the AMF "
                "instance [%s]", mbs_sess->mbs_session_ref, ran_id, request->nfc_instance_id);
    ogs_free(ran_id);
    return SMF_MBS_SHARED_STORED;
}

smf_mbs_sess_t *smf_nmbsmf_find_context_session(OpenAPI_mbs_session_id_t *id, bool has_area_session_id,
        int area_session_id, int *status, const char **cause, const char **detail)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(id);
    ogs_assert(status);
    ogs_assert(cause);
    ogs_assert(detail);

    *status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
    *cause = NULL;

    /* The session is found by its TMGI or, when it has none, by its SSM; for a location dependent session the Area
     * Session ID names the part, and one that is not a part of the session is an error of its own.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.3.2.4.2.2. */
    if (id->tmgi) {
        ogs_tmgi_t tmgi;

        memset(&tmgi, 0, sizeof(tmgi));
        ogs_sbi_parse_tmgi(&tmgi, id->tmgi);
        if (!tmgi.mbs_service_id) {
            *detail = "Requested ContextUpdate failed, unknown MBS session";
            *cause = NMBSMF_MBSSESSION_UNKNOWN_TMGI;
            return NULL;
        }
        mbs_sess = smf_mbs_sess_find_by_tmgi(&tmgi);
        /* the TMGI names the session together with the NID, in an SNPN */
        if (!mbs_sess || !smf_mbs_sess_has_nid(mbs_sess, id->nid)) {
            *detail = "Requested ContextUpdate failed, unknown MBS session";
            *cause = NMBSMF_MBSSESSION_UNKNOWN_TMGI;
            return NULL;
        }
        /* TS 29.532 V19.3.0 clause 6.2.6.2.5, areaSessionId: "This IE shall be present if this is a location dependent
         * multicast MBS session." */
        if (mbs_sess->location_dependent && !has_area_session_id) {
            *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            *cause = NMBSMF_MBSSESSION_MANDATORY_IE_MISSING;
            *detail = "Requested ContextUpdate failed, no [areaSessionId] for a location dependent MBS session";
            return NULL;
        }
        /* TS 29.500 V19.6.0 clause 5.2.7.2, MANDATORY_IE_INCORRECT: "A mandatory IE (within the JSON body or within a variable
         * part of an "apiSpecificResourceUriPart" or within an HTTP header), or conditional IE but mandatory required, for an
         * HTTP method was received with a semantically incorrect value." */
        if (has_area_session_id && !smf_mbs_area_session_id_is_valid(area_session_id)) {
            *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            *cause = NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT;
            *detail = "Requested ContextUpdate failed, [areaSessionId] is not in the range 0..65535";
            return NULL;
        }
        mbs_sess = smf_mbs_sess_find_by_tmgi_and_area(&tmgi, has_area_session_id, area_session_id);
        if (mbs_sess && has_area_session_id &&
                (!mbs_sess->location_dependent || mbs_sess->area_session_id != area_session_id))
            mbs_sess = NULL;
        if (!mbs_sess) {
            *detail = "Requested ContextUpdate failed, the Area Session ID is not that of a part of the MBS session";
            *cause = "UNKNOWN_MBS_SERVICE_AREA";
            return NULL;
        }
    } else if (id->ssm) {
        ogs_ssm_t ssm;

        memset(&ssm, 0, sizeof(ssm));
        if (ogs_sbi_parse_ssm(&ssm, id->ssm))
            mbs_sess = smf_mbs_sess_find_by_ssm(&ssm);
        if (!mbs_sess) {
            *detail = "Requested ContextUpdate failed, unknown MBS session";
            *cause = NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION;
            return NULL;
        }
    } else {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *detail = "Requested ContextUpdate failed, [mbsSessionId] carries neither a TMGI nor an SSM";
        *cause = NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT;
        return NULL;
    }

    return mbs_sess;
}

/* The shared NG-U tunnel that the N2 container of the request gives (MBS Distribution Setup Request Transfer) or releases (MBS
 * Distribution Release Request Transfer), and the tunnels of the NG-RAN nodes of an AMF that leaves the context; the changes
 * for the MB-UPF are recorded in \p changes. Returns false, with the HTTP status and detail, when the container is not
 * usable; *unicast tells that the request gave a tunnel (the answer then has no multicast tunnel). */
static bool context_update_take_shared_ngu(smf_mbs_sess_t *mbs_sess, const OpenAPI_nmbsmf_context_update_req_data_t *request,
        ogs_sbi_message_t *message, smf_mbs_tunnel_changes_t *changes, bool *unicast, smf_mbs_node_tais_t *node_tais,
        int *status, const char **detail)
{
    smf_mbs_shared_node_t *node = NULL, *next = NULL;
    ogs_pkbuf_t *container = NULL;
    OpenAPI_ngap_ie_type_e type;
    bool has_tunnel = false, release;
    ogs_ip_t addr;
    uint32_t teid = 0;
    char *ran_id = NULL;

    *unicast = false;
    node_tais->num = 0;
    memset(&addr, 0, sizeof(addr));

    /* The NG-RAN nodes of an AMF that leaves the context no longer use their tunnels.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.4. */
    if (request->is_leave_ind && request->leave_ind) {
        ogs_list_for_each_safe(&mbs_sess->shared_node_list, next, node)
            if (strcmp(node->amf_instance_id, request->nfc_instance_id) == 0)
                smf_mbs_sess_release_shared_ngu_tunnel(mbs_sess, node->ran_id, changes);
        return true;
    }

    if (!request->n2_mbs_sm_info || !request->n2_mbs_sm_info->ngap_data ||
            !request->n2_mbs_sm_info->ngap_data->content_id)
        return true;
    type = request->n2_mbs_sm_info->ngap_ie_type;
    if (type != OpenAPI_ngap_ie_type_MBS_DIS_SETUP_REQ && type != OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ)
        return true;
    release = type == OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ;

    container = ogs_sbi_find_part_by_content_id(message, request->n2_mbs_sm_info->ngap_data->content_id);
    if (!container)
        return true;
    if (!smf_mbs_n3mb_parse_distribution_request_transfer(container, release, &has_tunnel, &addr, &teid)) {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *detail = "Requested ContextUpdate failed, the N2 MBS Session Management Container cannot be decoded";
        return false;
    }
    /* The tracking areas in which the node supports MBS decide which service areas the answer names.
     * Basis: 3GPP TS 38.413 V19.4.0, clause 8.18.1.2. */
    if (!release && !smf_mbs_n3mb_parse_distribution_tai_list(container, node_tais)) {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *detail = "Requested ContextUpdate failed, the N2 MBS Session Management Container cannot be decoded";
        return false;
    }
    if (!has_tunnel && !release)
        return true;            /* multicast transport: no tunnel of the node */
    if (release && !request->ran_node_id)
        return true;
    if (!request->ran_node_id) {
        /* The node that owns the tunnel is named by the AMF. Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.5. */
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *detail = "Requested ContextUpdate failed, [ranNodeId] is missing for the shared NG-U tunnel";
        return false;
    }

    ran_id = smf_mbs_ran_id_text(request->ran_node_id);
    ogs_assert(ran_id);
    if (release) {
        smf_mbs_sess_release_shared_ngu_tunnel(mbs_sess, ran_id, changes);
    } else {
        smf_mbs_sess_take_shared_ngu_tunnel(mbs_sess, ran_id, &addr, teid, changes);
        *unicast = true;
    }
    ogs_free(ran_id);

    return true;
}

/*
 * The ContextUpdate of an SMF: it starts or terminates the MBS data reception of the UPF of the PDU sessions that joined the
 * multicast MBS session (5GC Individual MBS traffic delivery). With the DL F-TEID of the UPF (unicast transport over N19mb) the
 * MB-UPF is told to forward the MBS session data towards it, or to stop; without it (multicast transport) a start is answered
 * with the multicast address and the common TEID of the MB-UPF.
 */
static bool context_update_of_smf(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_sess_t *mbs_sess,
        OpenAPI_nmbsmf_context_update_req_data_t *request)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_nmbsmf_context_update_rsp_data_t *rsp_data = NULL;
    OpenAPI_ssm_t *ll_ssm = NULL;
    smf_mbs_leg_t *leg = NULL;
    ogs_ip_t addr;
    uint32_t teid = 0;
    const char *detail = NULL;
    bool start;

    ogs_assert(stream);
    ogs_assert(message);
    ogs_assert(mbs_sess);
    ogs_assert(request);

    memset(&addr, 0, sizeof(addr));

    /* An SMF names the action (the session is a multicast MBS session, as the caller checked).
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.5. */
    if (request->requested_action == OpenAPI_context_update_action_NULL) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Mandatory IE missing",
                "Requested ContextUpdate failed, [requestedAction] is missing for an SMF", NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
        return false;
    }
    start = request->requested_action == OpenAPI_context_update_action_START;

    if (request->dl_tunnel_info) {
        if (!smf_mbs_n19mb_parse_dl_tunnel_info(request->dl_tunnel_info, &addr, &teid, &detail)) {
            char text[160];

            ogs_snprintf(text, sizeof(text), "Requested ContextUpdate failed, %s", detail);
            ogs_warn("ContextUpdate of an SMF: %s", text);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Mandatory IE incorrect", text,
                    NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT);
            return false;
        }

        smf_mbs_sess_n19mb_apply(mbs_sess, start, &addr, teid);

        /* Nothing more to return to the SMF. Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
        memset(&sendmsg, 0, sizeof(sendmsg));
        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        return true;
    }

    /* Without a DL F-TEID the SMF receives by multicast transport: a start is answered with what the MB-UPF allocated.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.5.1. */
    if (!start) {
        memset(&sendmsg, 0, sizeof(sendmsg));
        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        return true;
    }

    /* The multicast transport is that of the MB-UPF that serves the tracking areas of the SMF, when a leg of the session does.
     * Why: an MB-UPF may serve a part of the MBS service area only, and what it allocated (the low layer SSM, the common TEID) is of no
     * use to an NF that its data does not reach.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.2.3. */
    leg = smf_mbs_sess_leg_enter_for_consumer(mbs_sess, request->nfc_instance_id);

    if (!mbs_sess->ll_ssm.dest_ip_addr.ipv4 && !mbs_sess->ll_ssm.dest_ip_addr.ipv6) {
        if (leg)
            smf_mbs_sess_leg_leave(mbs_sess);
        ogs_warn("ContextUpdate of an SMF: no DL tunnel in the request, and no multicast transport address established yet");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, message, "Service Unavailable",
                "Requested ContextUpdate failed, no [dlTunnelInfo] in the request and no multicast transport address "
                "established for this session yet", NULL);
        return false;
    }

    ll_ssm = ogs_sbi_build_ssm(&mbs_sess->ll_ssm);
    ogs_assert(ll_ssm);
    rsp_data = OpenAPI_nmbsmf_context_update_rsp_data_create(ll_ssm, true, mbs_sess->c_teid, NULL);
    ogs_assert(rsp_data);
    if (leg)
        smf_mbs_sess_leg_leave(mbs_sess);
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.NmbsmfContextUpdateRspData = rsp_data;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    OpenAPI_nmbsmf_context_update_rsp_data_free(rsp_data);
    return true;
}

/*
 * TS 29.532 V18.6.0, Nmbsmf_MBSSession ContextUpdate: TS 23.247 cl.7.2.1.4 steps 3-6 (the AMF invokes this
 * once it receives an NG-RAN node's own Distribution Setup request; this MB-SMF selects/verifies the
 * session, would establish the shared NG-U tunnel to MB-UPF if not already up, and responds).
 *
 * cl.7.2.1.4 step 6: "If the MB-SMF did not receive unicast DL tunnel Info in step 3, it provides the
 * multicast DL tunnel info that includes transport multicast address (e.g. a LL SSM) and a GTP tunnel
 * endpoint for multicast transport of the shared delivery." This AMF's own client (ca5d7b09c) never sends
 * dlTunnelInfo (deliberately deferred there), so every request this handler receives falls in that branch
 * -- and this MB-SMF already has exactly that multicast address and tunnel endpoint on hand:
 * mbs_sess->ll_ssm/c_teid are populated at MBS Session Create time from MB-UPF's own PFCP Session
 * Establishment Response (n4mb-handler.c), the identical fields Broadcast's own NGAP builder
 * (src/smf/ngap-build.c:620-624) already relays to the gNB for the same purpose. No new PFCP work is
 * needed for this branch -- the shared multicast tunnel was already established when the session was
 * created; this response only needs to relay what MB-UPF already told this MB-SMF.
 *
 * The unicast-DL-tunnel-Info branch (cl.7.2.1.4 step 4, "the MB-SMF only establishes the shared tunnel
 * towards the DL GTP tunnel endpoint...") is the Shared NG-U Unicast TNL Information in the N2 container of
 * the request (context_update_take_shared_ngu()); a request of an SMF (requestedAction, dlTunnelInfo) is
 * context_update_of_smf().
 */
bool smf_nmbsmf_handle_mbs_session_context_update(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    OpenAPI_nmbsmf_context_update_req_data_t *ContextUpdateReqData = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    int error_status = 0;
    const char *error_cause = NULL, *error_detail = NULL;

    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_nmbsmf_context_update_rsp_data_t *ContextUpdateRspData = NULL;
    OpenAPI_ssm_t *LlSsm = NULL;
    OpenAPI_ref_to_binary_data_t *ngap_data = NULL;
    OpenAPI_nmbsmf_n2_mbs_sm_info_t *n2_mbs_sm_info = NULL;
    smf_mbs_tunnel_changes_t tunnel_changes;
    smf_mbs_node_tais_t node_tais;
    smf_mbs_leg_t *leg = NULL;
    uint32_t c_teid = 0;
    bool unicast = false;

    ogs_assert(stream);
    ogs_assert(message);

    memset(&tunnel_changes, 0, sizeof(tunnel_changes));
    node_tais.num = 0;
    ContextUpdateReqData = message->NmbsmfContextUpdateReqData;
    if (!ContextUpdateReqData) {
        ogs_error("ContextUpdate: No ContextUpdateReqData");
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Bad Request", "Requested ContextUpdate failed, no ContextUpdateReqData",
                NMBSMF_MBSSESSION_MANDATORY_IE_MISSING, "/ContextUpdateReqData");
        return false;
    }

    if (!ContextUpdateReqData->nfc_instance_id || !ContextUpdateReqData->mbs_session_id) {
        ogs_error("ContextUpdate: No [nfcInstanceId] or [mbsSessionId]");
        smf_mbs_http_send_ie_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Mandatory IE missing",
                "Requested ContextUpdate failed, no [nfcInstanceId] or [mbsSessionId] present",
                NMBSMF_MBSSESSION_MANDATORY_IE_MISSING,
                !ContextUpdateReqData->nfc_instance_id ? "/nfcInstanceId" : "/mbsSessionId");
        return false;
    }

    mbs_sess = smf_nmbsmf_find_context_session(ContextUpdateReqData->mbs_session_id,
            ContextUpdateReqData->is_area_session_id, ContextUpdateReqData->area_session_id,
            &error_status, &error_cause, &error_detail);
    if (!mbs_sess) {
        ogs_warn("ContextUpdate: %s", error_detail);
        if (error_status == OGS_SBI_HTTP_STATUS_NOT_FOUND && smf_mbs_redirect_answer(stream, message, false))
            return false;
        if (error_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST)
            /* the only 400 of the search is the Area Session ID that a location dependent session needs */
            smf_mbs_http_send_ie_error(stream, error_status, message, "Mandatory IE incorrect", error_detail, error_cause,
                    "/areaSessionId");
        else
            ogs_sbi_server_send_error(stream, error_status, message, "Not Found", error_detail, error_cause);
        return false;
    }

    /* [Implementation-defined] Jaime (UPV): An MBS session that is not multicast, or one in release other than for a
     * leave, is not the multicast MBS session indicated: TS 29.532 V19.3.0 clause 6.2.3.2.4.2.2, "UNKNOWN_MBS_SESSION,
     * if the indicated MBS session is not found in the MB-SMF." */
    if ((mbs_sess->service_type && ogs_strcasecmp(mbs_sess->service_type, "MULTICAST")) ||
            (mbs_sess->release_triggered && !(ContextUpdateReqData->is_leave_ind && ContextUpdateReqData->leave_ind))) {
        ogs_warn("ContextUpdate: no multicast MBS session of the TMGI");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "Not Found",
                "Requested ContextUpdate failed, no multicast MBS session of the TMGI", NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
        return false;
    }

    /* The request of an SMF names an action, and that of the AMF has none.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.5. */
    if (ContextUpdateReqData->requested_action != OpenAPI_context_update_action_NULL || ContextUpdateReqData->dl_tunnel_info)
        return context_update_of_smf(stream, message, mbs_sess, ContextUpdateReqData);

    if (!context_update_take_shared_ngu(mbs_sess, ContextUpdateReqData, message, &tunnel_changes, &unicast, &node_tais,
                &error_status, &error_detail)) {
        ogs_warn("ContextUpdate: %s", error_detail);
        ogs_sbi_server_send_error(stream, error_status, message, "Bad Request", error_detail,
                NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT);
        return false;
    }
    if (tunnel_changes.count && smf_mbs_sess_send_tunnel_changes(mbs_sess, &tunnel_changes) != 0)
        ogs_error("ContextUpdate: the MB-UPF could not be told of every shared NG-U tunnel change of mbsSessionRef[%s]",
                mbs_sess->mbs_session_ref);

    if ((ContextUpdateReqData->is_leave_ind && ContextUpdateReqData->leave_ind) ||
            context_update_is_release(ContextUpdateReqData)) {
        /* The Leave Indication, or the release of one NG-RAN node of the AMF. Step 2b, TS 29.532 V19.3.0 clause 5.3.2.5.1:
         * “the MB-SMF shall return a "204 No Content" response if no additional information needs to be returned in the
         * response” */
        smf_nmbsmf_take_shared_delivery(mbs_sess, ContextUpdateReqData);
        memset(&sendmsg, 0, sizeof(sendmsg));
        response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
        return true;
    }

    /* The multicast transport, and the tunnel of the transfer that the AMF relays to its NG-RAN node, are those of the MB-UPF that serves
     * the tracking areas of the AMF, when a leg of the session does.
     * Why: an MB-UPF may serve a part of the MBS service area only, and what it allocated (the low layer SSM, the common TEID) is of no
     * use to an NG-RAN node that its data does not reach.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 6.2.3. */
    leg = smf_mbs_sess_leg_enter_for_consumer(mbs_sess, ContextUpdateReqData->nfc_instance_id);
    c_teid = mbs_sess->c_teid;

    if (!unicast && !mbs_sess->ll_ssm.dest_ip_addr.ipv4 && !mbs_sess->ll_ssm.dest_ip_addr.ipv6) {
        if (leg)
            smf_mbs_sess_leg_leave(mbs_sess);
        // The session exists but this MB-SMF never received a populated LL-SSM from MB-UPF for it (e.g.
        // MB-UPF's own PFCP establishment for this session is still pending, or failed silently upstream
        // of this handler) -- honestly reported, not fabricated.
        ogs_warn("ContextUpdate: session found, but no multicast transport address established yet");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE,
                message, "Service Unavailable",
                "Requested ContextUpdate failed, no multicast transport address established for this "
                "session yet", NULL);
        return false;
    }

    /* TS 23.247 V19.3.0 clause 7.2.1.4 step 5: "The MB-SMF stores the information of the AMF (e.g. AMF ID) in the Multicast
     * MBS session context ... to enable subsequent signalling towards that AMF." */
    smf_nmbsmf_take_shared_delivery(mbs_sess, ContextUpdateReqData);

    /* The multicast transport address and the common TEID are for an NG-RAN node that did not give a tunnel of its own.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.4. */
    if (!unicast) {
        LlSsm = ogs_sbi_build_ssm(&mbs_sess->ll_ssm);
        ogs_assert(LlSsm);
    }

    memset(&sendmsg, 0, sizeof(sendmsg));

    // MBS Distribution Setup Response Transfer (TS 38.413 cl.9.3.5.8, "transparent to the AMF") --
    // this MB-SMF builds and ASN.1-encodes it in full; the AMF only relays the bytes verbatim into
    // its own NGAP DISTRIBUTION SETUP RESPONSE, see ngap_build_distribution_setup_response_transfer()'s
    // own comments for what it contains and what it deliberately omits.
    sendmsg.part[sendmsg.num_of_part].pkbuf =
            ngap_build_distribution_setup_response_transfer_for_tais(mbs_sess, unicast, node_tais.tai, node_tais.num);
    if (leg)
        smf_mbs_sess_leg_leave(mbs_sess);
    if (!sendmsg.part[sendmsg.num_of_part].pkbuf) {
        if (LlSsm)
            OpenAPI_ssm_free(LlSsm);
        ogs_error("ContextUpdate: could not build MBS Distribution Setup Response Transfer");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                message, "Internal Server Error",
                "Requested ContextUpdate failed, could not build the N2 SM information", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return false;
    }
    sendmsg.part[sendmsg.num_of_part].content_id = (char *) OGS_SBI_CONTENT_NGAP_SM_ID;
    sendmsg.part[sendmsg.num_of_part].content_type = (char *) OGS_SBI_CONTENT_NGAP_TYPE;
    sendmsg.num_of_part++;

    ngap_data = OpenAPI_ref_to_binary_data_create(ogs_strdup((char *) OGS_SBI_CONTENT_NGAP_SM_ID));
    ogs_assert(ngap_data);
    n2_mbs_sm_info = OpenAPI_nmbsmf_n2_mbs_sm_info_create(
            OpenAPI_ngap_ie_type_MBS_DIS_SETUP_RSP, ngap_data);
    ogs_assert(n2_mbs_sm_info);

    ContextUpdateRspData = OpenAPI_nmbsmf_context_update_rsp_data_create(
            LlSsm, !unicast /* is_c_teid */, unicast ? 0 : c_teid, n2_mbs_sm_info);
    ogs_assert(ContextUpdateRspData);

    sendmsg.NmbsmfContextUpdateRspData = ContextUpdateRspData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_nmbsmf_context_update_rsp_data_free(ContextUpdateRspData);

    return true;
}
