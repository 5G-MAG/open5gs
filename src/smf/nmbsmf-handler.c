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
#include "namf-build.h"
#include "pfcp-path.h"
#include "ngap-build.h"
#include "nmbsmf-handler.h"
#include "mbs-context-update.h"
#include "mbs-activity.h"
#include "mbs-amf.h"
#include "mbs-security.h"
#include "n4mb-handler.h"
#include "mbs-pcf.h"
#include "mbs-pcc.h"
#include "mbs-chf.h"
#include "mbs-update.h"
#include "mbs-subsc.h"
#include "mbs-subsc-context.h"
#include "mbs-n3mb.h"
#include "mbs-nrf.h"
#include "mbs-tmgi.h"
#include "namf-handler.h"
#include "mbs-individual.h"
#include "mbs-location.h"
#include "mbs-upf.h"
#include "mbs-upf-group.h"
#include "mbs-redirect.h"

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
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Allocate failed, no [tmgiNumber] nor [tmgiList]",  NMBSMF_TMGI_MANDATORY_IE_MISSING);
        rv = OGS_ERROR;
        goto cleanup;
    }

    /* TS 29.532 V19.3.0 clause 6.1.6.2.2: tmgiList is an array(Tmgi) of 1..N */
    if (!TmgiAllocate->is_tmgi_number && (!TmgiAllocate->tmgi_list || !TmgiAllocate->tmgi_list->count)) {
        ogs_error("TMGI Allocate: no tmgi_number or tmgi_list present");
        // tmgi_number or tmgi_list should be present, send error (400 + MANDATORY_IE_MISSING)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Mandatory IE incorrect", "Requested TMGI Allocate failed, no [tmgiNumber] nor [tmgiList] present",
            NMBSMF_TMGI_MANDATORY_IE_MISSING);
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
                if (smf_mbs_redirect_tmgis(stream, message, TmgiAllocate->tmgi_list)) {
                    rv = OGS_ERROR;
                    goto cleanup;
                }
                ogs_error("TMGI Allocate: refresh error, TMGI not present or expired");
                // TMGI not found, send error (404 + UNKNOWN_TMGI)
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                    message, "Unknown TMGI", "Requested TMGI Allocate (refresh) failed, TMGI expired or cannot be found",
                    NMBSMF_TMGI_UNKNOWN_TMGI);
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
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                message, "Mandatory IE incorrect", "Requested TMGI Allocate failed, incorrect number in [tmgiNumber]",
                NMBSMF_TMGI_MANDATORY_IE_INCORRECT);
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

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.2.2.3 - Nmbsmf_TMGI Service API - TMGI Deallocate service operation
 */
bool smf_nmbsmf_handle_tmgi_deallocate(
    ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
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
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Deallocate failed, no [tmgi-list]",
            NMBSMF_TMGI_MANDATORY_QUERY_PARAM_MISSING);
        return false;
    }
    /* the same table: 1..N TMGIs. A list with anything else is parsed as an empty one. */
    if (!tmgi_list->count) {
        ogs_error("TMGI Deallocate: the tmgi-list query parameter is not a list of TMGIs");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested TMGI Deallocate failed, [tmgi-list] is not a list of TMGIs",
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
            if (smf_mbs_redirect_tmgis(stream, message, tmgi_list))
                return false;
            ogs_error("TMGI Deallocate: deallocate error, TMGI not present");
            // TMGI not found, send error (404 + UNKNOWN_TMGI)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND,
                message, "Unknown TMGI", "Requested TMGI Deallocate failed, TMGI expired or cannot be found",
                NMBSMF_TMGI_UNKNOWN_TMGI);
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
        flows++;
    }

    if (flows > SMF_MBS_MAX_QOS_FLOWS) {
        if (detail)
            *detail = "more MBS QoS flows than an MBS session can carry";
        return false;
    }

    return true;
}

/* [Implementation-defined] Jaime (UPV): the MB-SMF derives the QoS locally (TS 23.247 V19.3.0 clause 7.1.1.2, step 13) from
 * mbsQoSReq only: it has no pre-defined QoS for a qosRef and no rule to map mbsMediaInfo to QoS. */
static bool component_has_local_qos(const OpenAPI_mbs_media_comp_rm_t *media_comp, const char **detail)
{
    if (media_comp->qos_ref || media_comp->mbs_media_info) {
        if (detail)
            *detail = "the QoS of an MBS media component is taken from [mbsQoSReq] only, not from [qosRef] or [mbsMediaInfo]";
        return false;
    }
    /* The GBR QoS Flow Information of a GBR flow carries its MFBR and GFBR (TS 38.413 clause 9.3.1.10). */
    if (media_comp->mbs_qo_s_req && smf_mbs_5qi_is_gbr(media_comp->mbs_qo_s_req->_5qi) &&
            (!media_comp->mbs_qo_s_req->guar_bit_rate || !media_comp->mbs_qo_s_req->max_bit_rate)) {
        if (detail)
            *detail = "an [mbsQoSReq] with a GBR [5qi] has no [guarBitRate] or no [maxBitRate]";
        return false;
    }
    return true;
}

bool smf_nmbsmf_mbs_service_info_has_local_qos(const OpenAPI_mbs_service_info_t *mbs_serv_info, const char **detail)
{
    OpenAPI_lnode_t *node = NULL;

    if (!mbs_serv_info)
        return true;
    OpenAPI_list_for_each(mbs_serv_info->mbs_media_comps, node) {
        OpenAPI_map_t *pair = node->data;

        if (pair && pair->value && !component_has_local_qos(pair->value, detail))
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
 * *tmgi): a location dependent broadcast MBS session, and the operator's policy (smf.mbsAcceptForeignTmgi) says so. Or, for any
 * broadcast MBS session, one that is associated in a shared NG-RAN (smf.mbsInfo.sharedTmgis), TS 23.247 V19.3.0 clause 6.18:
 * “The MB-SMF should be able to accept MBS session creation with TMGIs without prior allocation of those TMGIs.”
 * [Implementation-defined] Jaime (UPV): one of the tmgiRange of this MB-SMF is not of another: it was deallocated or it
 * expired. */
smf_nmbsmf_foreign_tmgi_e smf_nmbsmf_accept_foreign_tmgi(const OpenAPI_ext_mbs_session_t *session,
        const ogs_tmgi_t *received, bool is_multicast, ogs_tmgi_t **tmgi)
{
    bool invalid = false;

    ogs_assert(session);
    ogs_assert(received);
    ogs_assert(tmgi);

    if (is_multicast)
        return SMF_NMBSMF_FOREIGN_TMGI_NOT_ACCEPTED;
    if (!smf_mbs_nrf_tmgi_is_shared(&received->plmn_id, received->mbs_service_id) &&
            (!(session->is_location_dependent && session->location_dependent) ||
             !smf_mbs_accepts_foreign_tmgi() || smf_mbs_nrf_tmgi_is_of_own_range(received)))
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
    smf_mbs_sess_create_result_e create_result = SMF_MBS_SESS_CREATE_OK;
    const char *area_detail = NULL;

    int rv = OGS_OK;

    CreateReqData = message->CreateReqData;

    if (!CreateReqData) {
        ogs_error("MBS Session Create: No CreateReqData");
        // Extracted from the OpenAPI spec, not the 3GPP TS
        // CreateReqData must be present, send error (400 + MANDATORY_IE_MISSING)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            message, "Bad Request", "Requested MBS Session Create failed, no [mbsSession]", NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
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

        /* with policy control, the PCF derives the QoS of what the MB-SMF cannot (TS 23.247 V19.3.0 clause 7.1.1.3) */
        if (!smf_nmbsmf_mbs_service_info_is_valid(CreateReqData->mbs_session->mbs_serv_info, &service_info_fault) ||
                (!smf_mbs_policy_control_enabled(NULL) &&
                 !smf_nmbsmf_mbs_service_info_has_local_qos(CreateReqData->mbs_session->mbs_serv_info, &service_info_fault))) {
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

    /* TS 29.532 V19.3.0 clause 5.3.2.2.1 lists it for a multicast MBS session: "if security protection is applied, the
     * multicast session security context containing MBS Service Key (MSK), MBS Traffic Key (MTK) and the corresponding key
     * IDs." */
    if (CreateReqData->mbs_session->mbs_security_context) {
        const char *fault = "[mbsSecurityContext] is for a multicast MBS session";

        if (ogs_strcasecmp(service_type, "MULTICAST") != 0 ||
                !smf_mbs_security_context_is_valid(CreateReqData->mbs_session->mbs_security_context, &fault)) {
            ogs_error("MBS Session Create: %s", fault);
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "Error input parameters", fault,
                NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS);
            rv = OGS_ERROR;
            goto cleanup;
        }
    }

    // Extract the SSM
    is_multicast_service = (ogs_strcasecmp(service_type, "MULTICAST") == 0);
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
                if (smf_mbs_redirect_session_id(stream, message, CreateReqData->mbs_session->mbs_session_id)) {
                    rv = OGS_ERROR;
                    goto cleanup;
                }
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
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                        "Invalid intendedServAreaList",
                        "intendedServAreaList: an empty IntendedServiceArea or more entries than the NGAP list holds", NULL);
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
    if (mbs_sess->mbs_session_id.is_tmgi) {
        const char *session_nid =
                (CreateReqData->mbs_session->mbs_session_id &&
                 CreateReqData->mbs_session->mbs_session_id->nid) ?
            CreateReqData->mbs_session->mbs_session_id->nid : smf_own_nid();

        if (session_nid) {
            mbs_sess->mbs_session_id.nid = ogs_strdup(session_nid);
            ogs_assert(mbs_sess->mbs_session_id.nid);
        }
    }

    /* TS 29.532 V19.3.0 cl. 5.3.2.2.1, step 1, "The content of the POST request may further contain the following
     * parameters: ... DNN; S-NSSAI;". Both go to the MB-UPF in the N4mb Session Establishment Request (TS 29.244
     * V18.10.0 table 7.5.2.1-1: the S-NSSAI IE "shall indicate the S-NSSAI of the PDU session or MBS session") and
     * the S-NSSAI to the AMF in the Namf_MBSBroadcast ContextCreate request. */
    if (CreateReqData->mbs_session->dnn) {
        mbs_sess->dnn = ogs_strdup(CreateReqData->mbs_session->dnn);
        ogs_assert(mbs_sess->dnn);
    }
    if (CreateReqData->mbs_session->start_time)
        mbs_sess->start_time = ogs_strdup(CreateReqData->mbs_session->start_time);
    if (CreateReqData->mbs_session->termination_time)
        mbs_sess->termination_time = ogs_strdup(CreateReqData->mbs_session->termination_time);
    if (CreateReqData->mbs_session->snssai) {
        mbs_sess->s_nssai.sst = CreateReqData->mbs_session->snssai->sst;
        mbs_sess->s_nssai.sd = ogs_s_nssai_sd_from_string(CreateReqData->mbs_session->snssai->sd);
        mbs_sess->has_s_nssai = true;
    }

    smf_nmbsmf_take_area_session_policy_id(mbs_sess, CreateReqData->mbs_session);
    smf_nmbsmf_take_associated_session_id(mbs_sess, CreateReqData->mbs_session);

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
        if (CreateReqData->mbs_session->mbs_security_context)
            smf_mbs_sess_set_security_context(mbs_sess, CreateReqData->mbs_session->mbs_security_context);
        else
            smf_mbs_sess_share_security_context(mbs_sess);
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

    if (CreateReqData->supported_features) {
        uint64_t high;

        ogs_sbi_features_from_string(CreateReqData->supported_features, &mbs_sess->features, &high);
        mbs_sess->features &= NMBSMF_MBSSESSION_FEATURES;
        mbs_sess->features_negotiated = true;
    }

    /* TS 29.532 V19.3.0 cl. 5.3.2.2.1: the Create request of a broadcast session may carry the "NR RedCap UE
     * information"; the MB-SMF forwards it in the N2 SM information (see the builder of the transfer). */
    mbs_sess->nr_red_cap_ue_info = smf_mbs_nr_red_cap_from_string(
            CreateReqData->mbs_session->nr_red_cap_ue_info == OpenAPI_nr_red_cap_ue_info_NULL ? NULL :
            OpenAPI_nr_red_cap_ue_info_ToString(CreateReqData->mbs_session->nr_red_cap_ue_info));

    /*********************************************************************
     * Send PFCP N4mb Session Establishment Request to the UPF
     *********************************************************************/

    if (!smf_mbs_sess_create_mbs_data_forwarding(mbs_sess)) {
        /* [Implementation-defined] Jaime (UPV): no clause tells when the service of the MB-SMF is out. It is when none of its associated
         * MB-UPFs can get MBS sessions, not when they do not serve the MBS service area or have no room: NF_SERVICE_FAILOVER,
         * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the unavailability of the NF service, and the requester may trigger an immediate re-selection of an alternative NF service based on this information.” */
        bool out_of_service = !mbs_sess->upf->pfcp_node && !smf_mbs_upf_any_in_service();

        /* The request is valid but no MB-UPF serves it, or this MB-SMF provisions at most SMF_MBS_MAX_FLOWS QoS flows
         * per MBS session over N4mb (one QER each, in a PFCP message that holds that many): INSUFFICIENT_RESOURCES,
         * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to insufficient resources.” */
        ogs_error("MBS Session Create: %s", mbs_sess->upf->pfcp_node ?
                "more MBS QoS flows than can be provisioned over N4mb" : "no MB-UPF to serve the MBS session");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
            message, out_of_service ? "Service unavailable" : "Insufficient resources", mbs_sess->upf->pfcp_node ?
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

    /* the UEs that joined the other parts of the MBS session may be in the area of this one */
    if (is_multicast_service && mbs_sess->location_dependent)
        smf_mbs_location_area_changed(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.1.1.3 steps 21 and 22 (with dynamic PCC deployed): "The MB-SMF discovers the PCF using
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

    smf_mbs_sess_establish_upfs(mbs_sess, stream);
}

void smf_nmbsmf_mbs_session_release_n4mb(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!smf_mbs_sess_delete_upfs(mbs_sess))
        smf_nmbsmf_mbs_session_close(mbs_sess);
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

    smf_mbs_remove_joined_ues(mbs_sess);

    /* The AMFs and the MB-UPF are told while the session is still there, and it is freed when the MB-UPF has answered
     * the deletion (smf_n4mb_handle_session_deletion_response()). A multicast session, or a broadcast one that got no
     * mbsContextRef, has no context to release at an AMF. TS 23.247 V19.3.0 clause 7.3.2 step 3: "MB-SMF sends
     * Namf_MBSBroadcast_ContextRelease request (TMGI) to the AMF(s) that has been involved in the MBS Session." */
    smf_sbi_send_mbs_broadcast_context_delete_all(mbs_sess);

    /* while the session is being restored the MB-UPF has not given the UP F-SEID to delete it with: the answer to the
     * restoration goes on with the release */
    smf_nmbsmf_mbs_session_release_n4mb(mbs_sess);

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
    smf_mbs_pcf_report_abandon(mbs_sess);
    /* The MBS Policy Association is being created or updated at the PCF: the release waits for the answer, which the
     * consumer asks again for. TS 29.500 V19.7.1 table 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error": "The
     * request is rejected due to generic error condition in the NF." (no clause names a cause for this case) */
    if (mbs_sess->pcf_pending) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Internal Server Error", "Requested MBS Session Release failed, the MBS policy of the MBS session is "
                "being negotiated with the PCF", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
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

    /* TS 23.247 V19.3.0 clause 7.2.2.3: "the MB-SMF notifies the SMF of multicast session release, and the SMF initiates
     * procedures to remove all joined UEs from the MBS session." and “For the active MBS session, to release radio resources as early as possible, the MB-SMF may trigger Multicast Session Deactivation towards the NG-RAN as specified in steps 5-9 of clause 7.2.5.3, prior to or in parallel with triggering MBS Session Release to the SMF.” */
    if (smf_self()->mbs_deactivate_on_release && ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") == 0 &&
            mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE)
        smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ, false, NULL);
    smf_mbs_context_report_release(mbs_sess);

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
    /* [Implementation-defined] Jaime (UPV): TS 29.532 V19.3.0 table 6.2.3.3.3.1-3 has no application error for it: it gets the one of the
     * creation */
    case SMF_MBS_UPDATE_OVERLAPPING_MBS_SERVICE_AREA:
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Overlapping MBS service area",
                update_detail, NMBSMF_MBSSESSION_OVERLAPPING_MBS_SERVICE_AREA);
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
    OpenAPI_mbs_session_activity_status_e status = OpenAPI_mbs_session_activity_status_NULL;
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (item && item->path && !strcmp(item->path, "/activityStatus"))
            status = patch_item_activity_status(item);
    }
    if (!status)
        return;
    smf_mbs_sess_set_activity_status(mbs_sess, status, false);
}

/* The Update applied to the session, the user plane and the AMFs, and the answer to the consumer on \p stream */
/* What an update of the session changed goes to the CHF, the MB-UPF, the AMFs, the NG-RAN nodes and the SMFs */
static void update_propagate(smf_mbs_sess_t *mbs_sess, smf_mbs_update_t *update)
{
    bool n2_info_changed = update->n2_info_changed;

    /* TS 32.279 V19.0.0 table 5.2.1.2-1: "Session Context Update" */
    if (update->area_changed || update->service_info_changed || update->contact_pcf_ind_changed || update->n2_info_changed ||
            update->security_changed)
        smf_mbs_chf_session_event(mbs_sess, SMF_MBS_CHF_TRIGGER_CONTEXT_UPDATE);

    /* TS 23.247 V19.3.0 cl. 7.1.1.6 steps 5-6: "MB-SMF may need to update MB-UPF, e.g. if new MBS QoS Flow is to be
     * created, or existing MBS QoS Flow is to be deleted." */
    if (update->flow_change.num_added || update->flow_change.num_removed || update->flow_change.num_updated ||
            update->flow_change.num_refiltered || update->flow_change.ambr_qer_updated) {
        smf_n4mb_modification_t mod;
        smf_mbs_upf_t *upf = NULL;

        memset(&mod, 0, sizeof(mod));
        mod.flows = &update->flow_change;
        mod.modify_flags = OGS_PFCP_MODIFY_MBS_FLOWS;
        if (smf_mbs_sess_modify_upfs(mbs_sess, &mod))
            ogs_error("MBS Session Update: an MB-UPF could not be told of the change of the QoS flows "
                    "(mbsSessionRef[%s])", mbs_sess->mbs_session_ref);
        ogs_list_for_each(&mbs_sess->upf_list, upf)
            if (smf_mbs_upf_is_ready(upf))
                smf_mbs_upf_send_other_tunnels(upf, &update->flow_change);
        /* the Create FAR of a new flow forwards: in an inactive session it drops */
        if (update->flow_change.num_added && smf_mbs_sess_forwarding_stopped(mbs_sess))
            smf_mbs_sess_send_apply_actions(mbs_sess);
    }

    if (update->area_changed)
        n2_info_changed |= smf_mbs_sess_serve_area(mbs_sess, false);

    /* TS 23.247 V19.3.0 cl. 7.3.3 step 2: for a broadcast MBS session "The MB-SMF sends Namf_MBSBroadcast_
     * ContextUpdate Request (TMGI, N2 SM information (...), [updated MBS service area]) to the AMFs." The updated
     * area is sent when the area changed; the N2 information says whether it changed. */
    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0) {
        if (update->area_changed)
            smf_mbs_sess_area_changed(mbs_sess, n2_info_changed);
        else if (n2_info_changed)
            smf_sbi_send_mbs_broadcast_context_update_all(mbs_sess, false, true);
    }

    /* TS 23.247 V19.3.0 clause 7.2.6: "For QoS updates steps 3 to 7 are performed." and "For MBS Service Area update
     * steps 3 to 7 may be performed to allow NG-RAN to terminate data transmission in the area which is no longer in the
     * MBS Service Area." One update carries both. */
    if (ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") == 0) {
        bool area = update->area_changed && mbs_sess->mbs_service_area;
        bool flows = update->flow_change.num_added || update->flow_change.num_removed ||
            update->flow_change.num_modified;

        if (area || flows)
            smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_UPD_REQ,
                    area, flows ? &update->flow_change : NULL);
        if (area)
            smf_mbs_send_service_area_update(mbs_sess);
        if (update->area_changed)
            smf_mbs_location_area_changed(mbs_sess);
        /* TS 23.247 V19.3.0 clause 7.2.6: “The MB-SMF sends Nmbsmf_MBSSession_ContextStatusNotify request (MBS Session
         * ID, [QoS profiles for multicast for MBS session], [MBS Service Area], [Area Session ID], [updated multicast
         * session security context]) to the SMFs.” (step 8) */
        if (area || flows)
            smf_mbs_context_report(mbs_sess, (area ? SMF_MBS_CONTEXT_EVENT(SERVICE_AREA_INFO) : 0) |
                    (flows ? SMF_MBS_CONTEXT_EVENT(QOS_INFO) : 0), &update->flow_change);
        /* the associated QoS flows of the PDU sessions have the QoS of the MBS QoS flows */
        if (flows)
            smf_mbs_individual_session_changed(mbs_sess);
    }
}

bool smf_nmbsmf_mbs_session_policy_apply(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *no_items = OpenAPI_list_create();
    smf_mbs_update_t update;
    smf_mbs_update_result_e result;
    const char *detail = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(no_items);

    result = smf_mbs_sess_update(mbs_sess, no_items, &update, &detail);
    OpenAPI_list_free(no_items);
    if (result != SMF_MBS_UPDATE_OK) {
        ogs_error("MBS session mbsSessionRef[%s]: the MBS policy decision of the PCF cannot be applied: %s",
                mbs_sess->mbs_session_ref, detail ? detail : "");
        return false;
    }
    update_propagate(mbs_sess, &update);
    return true;
}

/* The MB-UPFs that the MBS service area of the Update needs besides those of the MBS session are asked first: with the answer of
 * the last one the Update goes on, and nothing of it is applied before (\p mbs_sess->upf_patch_json holds it). */
static smf_mbs_update_result_e patch_add_upfs(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, OpenAPI_list_t *patch_items,
        const char **detail)
{
    smf_mbs_update_t check;
    smf_mbs_update_result_e result = smf_mbs_sess_update_check(mbs_sess, patch_items, &check, detail, true);
    int added;

    if (check.serv_info_json)
        ogs_free(check.serv_info_json);
    if (result != SMF_MBS_UPDATE_OK || !check.area_in_request)
        return result;

    added = smf_mbs_sess_add_upfs(mbs_sess, check.area);
    if (check.area)
        ogs_mbs_service_area_free(check.area);
    if (added < 0) {
        *detail = "No associated MB-UPFs serve the MBS service area";
        return SMF_MBS_UPDATE_INSUFFICIENT_RESOURCES;
    }
    if (added) {
        mbs_sess->upf_patch_json = smf_mbs_patch_items_to_json(patch_items);
        mbs_sess->upf_patch_stream_id = ogs_sbi_id_from_stream(stream);
        mbs_sess->upf_patch_has_policies = false;
    }
    return SMF_MBS_UPDATE_OK;
}

/* The PFCP session of the MBS session is being restored at an MB-UPF after its restart (TS 23.527 V19.5.0 clause
 * 8.2.2) and is not there to be told of a change of the QoS flows: the update is refused instead of being applied
 * to the MB-SMF alone. No clause names a cause for this case; the one of the answer is SYSTEM_FAILURE:
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to generic error condition in the NF.” */
static bool patch_refused_by_pending_upfs(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    if (!smf_mbs_sess_upfs_are_pending(mbs_sess))
        return false;
    ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
            "Internal Server Error", "Requested MBS Session Update failed, the MBS session is being restored at "
            "the MB-UPF", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
    return true;
}

void smf_nmbsmf_mbs_session_patch_resume(smf_mbs_sess_t *mbs_sess, bool served)
{
    ogs_sbi_stream_t *stream = NULL;
    OpenAPI_list_t *patch_items = NULL;
    bool applied = false;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->upf_patch_json);

    patch_items = smf_mbs_patch_items_from_json(mbs_sess->upf_patch_json);
    ogs_free(mbs_sess->upf_patch_json);
    mbs_sess->upf_patch_json = NULL;
    if (mbs_sess->upf_patch_stream_id >= OGS_MIN_POOL_ID && mbs_sess->upf_patch_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(mbs_sess->upf_patch_stream_id);

    if (!stream)
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Update request is no longer there",
                mbs_sess->mbs_session_ref);
    else if (served)
        applied = smf_nmbsmf_mbs_session_patch_apply(mbs_sess, stream, NULL, patch_items, true);
    else if (mbs_sess->release_triggered)
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found",
                "Requested MBS Session Update failed, the MBS session is being released",
                NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
    else
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                "Requested MBS Session Update failed, an MB-UPF of the new MBS service area does not take the MBS session",
                NMBSMF_MBSSESSION_SYSTEM_FAILURE);
    if (!applied)
        smf_mbs_sess_drop_added_upfs(mbs_sess);
    if (mbs_sess->upf_patch_has_policies)
        smf_mbs_pcc_confirm(mbs_sess, applied);
    mbs_sess->upf_patch_has_policies = false;
    smf_mbs_patch_items_free(patch_items);
    smf_mbs_pcf_report_failures(mbs_sess);
}

bool smf_nmbsmf_mbs_session_patch_apply(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, OpenAPI_list_t *patch_items, bool has_modifications)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    smf_mbs_update_t update;
    smf_mbs_update_result_e update_result = SMF_MBS_UPDATE_OK;
    const char *update_detail = NULL;

    memset(&sendmsg, 0, sizeof(sendmsg));

    /* an MB-UPF may have restarted while the PCF, or another MB-UPF, was asked */
    if (patch_refused_by_pending_upfs(mbs_sess, stream, message))
        return false;

    /* The attributes of the Update are applied together: all or none (TS 29.500 V19.7.1 cl. 5.2.7.2: a request
     * that cannot be fulfilled is rejected with the most similar status code, "400 Bad Request" for what the
     * client caused and "500 Server Internal Error" for the server). The causes are those of TS 29.532 V19.3.0
     * table 6.2.3.3.3.1-3 (INVALID_MBS_SERVICE_INFO, ERROR_INPUT_PARAMETERS) and of TS 29.500 table 5.2.7.2-1
     * (INVALID_MSG_FORMAT, INSUFFICIENT_RESOURCES). */
    memset(&update, 0, sizeof(update));
    if (has_modifications)
        update_result = patch_add_upfs(mbs_sess, stream, patch_items, &update_detail);
    if (update_result == SMF_MBS_UPDATE_OK && mbs_sess->upf_patch_json)
        return false;       /* it goes on when they have answered */
    if (has_modifications && update_result == SMF_MBS_UPDATE_OK)
        update_result = smf_mbs_sess_update(mbs_sess, patch_items, &update, &update_detail);
    if (patch_update_refused(stream, message, update_result, update_detail))
        return false;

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

    update_propagate(mbs_sess, &update);

    ogs_assert(response);

    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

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

/*
 * 3GPP TS 29.532 - Release 17.4.0
 * 5G System; 5G Multicast-Broadcast Session Management Services; Stage 3
 * Ch. 5.3.2.3 - Nmbsmf_MBSSession Service - MBS Session Update service operation
 */
bool smf_nmbsmf_handle_mbs_session_patch(smf_mbs_sess_t *mbs_sess,
                                         ogs_sbi_stream_t *stream,
                                         ogs_sbi_message_t *message)
{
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
     * case). A read of the policy is not waited for. */
    if (mbs_sess->pcf_pending && mbs_sess->pcf_pending != SMF_MBS_PCF_OP_READ) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message,
                "Internal Server Error", "Requested MBS Session Update failed, the MBS policy of the MBS session is "
                "being negotiated with the PCF", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return false;
    }

    if (patch_refused_by_pending_upfs(mbs_sess, stream, message))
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
        if (!strncmp(patch_item->path, "/mbsSecurityContext", strlen("/mbsSecurityContext")) &&
                strcmp(mbs_sess->service_type, "MULTICAST")) {
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, message, "Update forbidden",
                    "Requested MBS Session Update failed, mbsSecurityContext can only be updated for multicast services",
                    "MODIFICATION_NOT_ALLOWED");
            return false;
        }
        if (smf_mbs_update_path_is_modifiable(patch_item->path)) {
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
    /* TS 23.247 V19.3.0 clause 7.1.1.7 step 8 (MBS Session Update with PCC): the MB-SMF sends an
     * Npcf_MBSPolicyControl_Update Request "(MBS Policy Association ID, [MBS Service Information])" towards the PCF, before
     * the user plane and the AMFs are told (steps 11-16, "Same as steps 5-10 in Figure 7.1.1.6-1"). */
    if (has_modifications && smf_mbs_pcf_update_wanted(mbs_sess, message->PatchItemList)) {
        smf_mbs_update_t check;
        smf_mbs_update_result_e check_result;
        const char *check_detail = NULL;
        bool sent;

        memset(&check, 0, sizeof(check));
        check_result = smf_mbs_sess_update_check(mbs_sess, message->PatchItemList, &check, &check_detail, true);
        if (check.area)
            ogs_mbs_service_area_free(check.area);
        if (patch_update_refused(stream, message, check_result, check_detail))
            return false;
        sent = smf_mbs_pcf_update_send(mbs_sess, stream, message->PatchItemList, check.serv_info_json);
        if (check.serv_info_json)
            ogs_free(check.serv_info_json);
        return sent;
    }

    return smf_nmbsmf_mbs_session_patch_apply(mbs_sess, stream, message, message->PatchItemList, has_modifications);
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

    if (!request->ran_node_id) {
        /* table 6.2.6.2.5-1: "This IE shall be included by the AMF." */
        ogs_warn("MBS session mbsSessionRef[%s]: the ContextUpdate of the AMF instance [%s] names no NG-RAN node",
                mbs_sess->mbs_session_ref, request->nfc_instance_id);
        return SMF_MBS_SHARED_UNCHANGED;
    }

    ran_id = smf_mbs_ran_id_text(request->ran_node_id);
    ogs_assert(ran_id);
    if (request->n2_mbs_sm_info && request->n2_mbs_sm_info->ngap_ie_type == OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ) {
        smf_mbs_shared_node_t *node = smf_mbs_sess_shared_node_find(mbs_sess, request->nfc_instance_id, ran_id);

        if (node)
            smf_mbs_sess_shared_node_remove(mbs_sess, node);
        ogs_info("MBS session mbsSessionRef[%s]: NG-RAN node %s has released the shared delivery through the AMF "
                "instance [%s]", mbs_sess->mbs_session_ref, ran_id, request->nfc_instance_id);
        ogs_free(ran_id);
        return SMF_MBS_SHARED_RELEASED;
    }
    if (smf_mbs_sess_shared_node_set(mbs_sess, request->nfc_instance_id, ran_id))
        ogs_info("MBS session mbsSessionRef[%s]: NG-RAN node %s has established shared delivery through the AMF "
                "instance [%s]", mbs_sess->mbs_session_ref, ran_id, request->nfc_instance_id);
    ogs_free(ran_id);
    return SMF_MBS_SHARED_STORED;
}

/* The MBS session a ContextUpdate names, and for a location dependent multicast MBS session the part of
 * its Area Session ID. Otherwise NULL, with the status, cause and detail of the error response. TS 29.532 V19.3.0
 * clause 5.3.2.5.1: "The ContextUpdate service operation shall be used to start or terminate MBS data reception of a
 * multicast MBS session, or for a location dependent multicast MBS session, for the part of an MBS session within an
 * MBS service area." */
static smf_mbs_sess_t *context_update_session(OpenAPI_nmbsmf_context_update_req_data_t *request,
        int *status, const char **cause, const char **detail)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_mbs_session_id(request->mbs_session_id, false, 0);

    if (!mbs_sess) {
        *status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        *cause = request->mbs_session_id->tmgi ? NMBSMF_MBSSESSION_UNKNOWN_TMGI : NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION;
        *detail = "Requested ContextUpdate failed, unknown MBS session";
        return NULL;
    }
    /* TS 29.532 V19.3.0 clause 6.2.6.2.5, areaSessionId: "This IE shall be present if this is a location dependent
     * multicast MBS session." */
    if (mbs_sess->location_dependent && !request->is_area_session_id) {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *cause = NMBSMF_MBSSESSION_MANDATORY_IE_MISSING;
        *detail = "Requested ContextUpdate failed, no [areaSessionId] for a location dependent MBS session";
        return NULL;
    }
    /* TS 29.500 V19.6.0 clause 5.2.7.2, MANDATORY_IE_INCORRECT: "A mandatory IE (within the JSON body or within a variable
     * part of an "apiSpecificResourceUriPart" or within an HTTP header), or conditional IE but mandatory required, for an
     * HTTP method was received with a semantically incorrect value." */
    if (request->is_area_session_id && !smf_mbs_area_session_id_is_valid(request->area_session_id)) {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *cause = NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT;
        *detail = "Requested ContextUpdate failed, [areaSessionId] is not in the range 0..65535";
        return NULL;
    }
    mbs_sess = smf_mbs_sess_find_by_mbs_session_id(request->mbs_session_id, request->is_area_session_id,
            request->area_session_id);
    if (!mbs_sess) {
        *status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        *cause = "UNKNOWN_MBS_SERVICE_AREA";
        *detail = "Requested ContextUpdate failed, the Area Session ID is not that of a part of the MBS session";
        return NULL;
    }
    /* [Implementation-defined] Jaime (UPV): An MBS session that is not multicast, or one in release other than for a
     * leave, is not the multicast MBS session indicated: TS 29.532 V19.3.0 clause 6.2.3.2.4.2.2, "UNKNOWN_MBS_SESSION,
     * if the indicated MBS session is not found in the MB-SMF." */
    if (ogs_strcasecmp(mbs_sess->service_type, "MULTICAST") ||
            (mbs_sess->release_triggered && !(request->is_leave_ind && request->leave_ind))) {
        *status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        *cause = NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION;
        *detail = "Requested ContextUpdate failed, no multicast MBS session of the TMGI";
        return NULL;
    }
    return mbs_sess;
}

/* The 200 OK to the ContextUpdate of the setup of the shared delivery, with the MBS Distribution Setup Response Transfer
 * (TS 38.413 clause 9.3.5.8), which the AMF relays to the NG-RAN node: \p upf is the MB-UPF that serves it, \p node_tais its
 * TAIs if it gave them */
static bool send_shared_delivery_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_upf_t *upf,
        bool unicast, const ogs_mbs_service_area_t *node_tais)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    OpenAPI_nmbsmf_context_update_rsp_data_t *ContextUpdateRspData = NULL;
    OpenAPI_ssm_t *LlSsm = NULL;
    OpenAPI_ref_to_binary_data_t *ngap_data = NULL;
    OpenAPI_nmbsmf_n2_mbs_sm_info_t *n2_mbs_sm_info = NULL;

    memset(&sendmsg, 0, sizeof(sendmsg));

    sendmsg.part[sendmsg.num_of_part].pkbuf =
            ngap_build_distribution_setup_response_transfer(upf, unicast, node_tais);
    if (!sendmsg.part[sendmsg.num_of_part].pkbuf) {
        ogs_error("ContextUpdate: could not build MBS Distribution Setup Response Transfer");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                message, "Internal Server Error",
                "Requested ContextUpdate failed, could not build the N2 SM information",
                NMBSMF_MBSSESSION_SYSTEM_FAILURE);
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

    if (!unicast) {
        LlSsm = ogs_sbi_build_ssm(&upf->ll_ssm);
        ogs_assert(LlSsm);
    }
    ContextUpdateRspData = OpenAPI_nmbsmf_context_update_rsp_data_create(
            LlSsm, !unicast /* is_c_teid */, unicast ? 0 : upf->c_teid, n2_mbs_sm_info);
    ogs_assert(ContextUpdateRspData);

    sendmsg.NmbsmfContextUpdateRspData = ContextUpdateRspData;

    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_nmbsmf_context_update_rsp_data_free(ContextUpdateRspData);

    return true;
}

/* TS 29.532 V19.3.0 clause 5.3.2.5.1: “the MB-SMF shall return a "204 No Content" response if no additional information
 * needs to be returned in the response” */
static void send_no_content(ogs_sbi_stream_t *stream)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/* The answer to a ContextUpdate that set up \p tunnel */
static void answer_tunnel_setup(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel, ogs_pool_id_t stream_id, int error)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(stream_id);

    if (!stream)
        ogs_warn("MBS session mbsSessionRef[%s]: nobody waits for the answer of the ContextUpdate of [%s] any more",
                mbs_sess->mbs_session_ref, tunnel->ran_id);
    else if (error)
        ogs_sbi_server_send_error(stream, error, NULL,
                error == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT ? "Gateway Timeout" :
                error == OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE ? "Service Unavailable" : "Internal Server Error",
                "Requested ContextUpdate failed, the MB-UPF did not take the DL tunnel",
                error == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ? NMBSMF_MBSSESSION_SYSTEM_FAILURE : NULL);
    else if (tunnel->n19mb)
        send_no_content(stream);
    else
        send_shared_delivery_answer(stream, NULL, tunnel->upf, true, tunnel->node_tais);
}

/* The MB-UPF \p upf has answered the setup that the ContextUpdate of \p stream_id asked for: every node with that tunnel waits for
 * it. A node that has another MB-UPF since then is served by that one. */
static void answer_tunnel_setups(smf_mbs_upf_t *upf, ogs_pool_id_t stream_id, int error)
{
    smf_mbs_sess_t *mbs_sess = upf->mbs_sess;
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    uint16_t refused = 0;
    int i;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel) {
        int status = tunnel->upf == upf ? error : 0;

        if (!tunnel->num_of_waiting || tunnel->setup_id != stream_id)
            continue;
        for (i = 0; i < tunnel->num_of_waiting; i++)
            answer_tunnel_setup(mbs_sess, tunnel, tunnel->waiting[i], status);
        tunnel->num_of_waiting = 0;
        if (status)
            refused = tunnel->unicast_params_id;
    }
    if (refused)
        smf_mbs_sess_forget_refused_tunnel(mbs_sess, refused);
}

void smf_nmbsmf_shared_tunnel_answered(
        smf_mbs_upf_t *upf, uint64_t modify_flags, ogs_pool_id_t stream_id, int error)
{
    ogs_sbi_stream_t *stream = NULL;

    ogs_assert(upf);

    if (stream_id < OGS_MIN_POOL_ID || stream_id > OGS_MAX_POOL_ID)
        return;
    if (modify_flags & OGS_PFCP_MODIFY_MBS_SHARED_SETUP) {
        answer_tunnel_setups(upf, stream_id, error);
    } else if (modify_flags & OGS_PFCP_MODIFY_MBS_SHARED_RELEASE) {
        stream = ogs_sbi_stream_find_by_id(stream_id);
        if (stream)
            send_no_content(stream);
        else
            ogs_warn("MBS session mbsSessionRef[%s]: nobody waits for the answer of its ContextUpdate any more",
                    upf->mbs_sess->mbs_session_ref);
    }
}

static void refuse_waiting(smf_mbs_dl_tunnel_t *tunnel, int status, const char *title, const char *detail, const char *cause)
{
    ogs_sbi_stream_t *stream = NULL;
    int i;

    for (i = 0; i < tunnel->num_of_waiting; i++) {
        stream = ogs_sbi_stream_find_by_id(tunnel->waiting[i]);
        if (stream)
            ogs_sbi_server_send_error(stream, status, NULL, title, detail, cause);
    }
    tunnel->num_of_waiting = 0;
}

void smf_nmbsmf_dl_tunnel_removed(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel)
{
    ogs_assert(mbs_sess);
    ogs_assert(tunnel);

    if (!tunnel->num_of_waiting)
        return;
    ogs_warn("MBS session mbsSessionRef[%s]: the DL tunnel of [%s] ends before the MB-UPF has taken it", mbs_sess->mbs_session_ref,
            tunnel->ran_id);
    /* [Implementation-defined] Jaime (UPV): TS 29.532 V19.3.0 clause 5.3.2.5 does not tell the answer of a ContextUpdate whose DL
     * tunnel another request takes away meanwhile. It is a failure, as the tunnel is not there, with the general cause of TS 29.500
     * V19.6.0 table 5.2.7.2-1. */
    refuse_waiting(tunnel, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Internal Server Error",
            "Requested ContextUpdate failed, the DL tunnel has been removed meanwhile", "UNSPECIFIED_NF_FAILURE");
}

/* The ContextUpdates that wait for a PFCP request to the MB-UPF are answered now: \p error, 0 for none */
static void answer_tunnel_changes(smf_mbs_upf_t *upf, int error)
{
    ogs_pfcp_node_t *node = NULL;
    ogs_pfcp_xact_t *xact = NULL, *next = NULL;

    /* of every node: the MBS session may have had another one for this MB-UPF before */
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node) {
        ogs_list_for_each_safe(&node->local_list, next, xact) {
            if (xact->local_seid != upf->smf_n4mb_seid ||
                    !(xact->modify_flags & (OGS_PFCP_MODIFY_MBS_SHARED_SETUP | OGS_PFCP_MODIFY_MBS_SHARED_RELEASE)))
                continue;
            smf_nmbsmf_shared_tunnel_answered(upf, xact->modify_flags, xact->assoc_stream_id, error);
            xact->assoc_stream_id = OGS_INVALID_POOL_ID;
        }
    }
}

void smf_nmbsmf_mbs_upf_removed(smf_mbs_upf_t *upf)
{
    ogs_assert(upf);

    /* its DL tunnels end with it, as a release asks for */
    answer_tunnel_changes(upf, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
}

/* [Implementation-defined] Jaime (UPV): TS 29.532 V19.3.0 clause 5.3.2.5 does not tell the answer of a ContextUpdate whose MB-UPF fails
 * meanwhile. It is a success, as the one of a ContextUpdate that comes during the restoration: the N4mb Session Establishment Request has the
 * change, and the MBS session is released if the MB-UPF refuses it. */
void smf_nmbsmf_mbs_upf_established_again(smf_mbs_upf_t *upf)
{
    ogs_assert(upf);

    answer_tunnel_changes(upf, 0);
}

void smf_nmbsmf_mbs_session_removed(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    /* TS 29.532 V19.3.0 table 6.2.3.2.4.2.2-2: “UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in the MB-SMF.” */
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        refuse_waiting(tunnel, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not Found",
                "Requested ContextUpdate failed, the MBS session has been released meanwhile",
                NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
    ogs_list_for_each(&mbs_sess->upf_list, upf)
        smf_nmbsmf_mbs_upf_removed(upf);
}

/* Tells the MB-UPF of the tunnel changes of the ContextUpdate of \p stream, whose answer waits then for the one of the
 * MB-UPF. Returns false when nothing is waited for: no change, or no PFCP session at the MB-UPF yet, which gets the
 * tunnels when it is restored. */
static bool wait_for_tunnel_changes(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, uint64_t modify_flags,
        smf_mbs_tunnel_changes_t *changes, bool *failed)
{
    bool waits = false;
    int i;

    for (i = 0; i < changes->count; i++)
        if (smf_mbs_upf_is_ready(changes->change[i].upf) && !changes->change[i].upf->without_tunnels)
            waits = true;
    *failed = false;
    if (!changes->count)
        return false;
    if (waits) {
        changes->stream_id = ogs_sbi_id_from_stream(stream);
        changes->modify_flags = modify_flags;
    }
    *failed = smf_mbs_sess_send_tunnel_changes(mbs_sess, changes) > 0;
    return waits && !*failed;
}

/* The setup for which another node with the same tunnel still waits, OGS_INVALID_POOL_ID for none */
static ogs_pool_id_t setup_of_the_same_tunnel(smf_mbs_sess_t *mbs_sess, const smf_mbs_dl_tunnel_t *tunnel)
{
    smf_mbs_dl_tunnel_t *other = NULL;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, other)
        if (other != tunnel && other->unicast_params_id == tunnel->unicast_params_id && other->num_of_waiting)
            return other->setup_id;
    return OGS_INVALID_POOL_ID;
}

/* The MB-UPF is told of \p tunnel, taken in with \p changes, and the ContextUpdate gets its answer when the MB-UPF has taken it
 * (TS 23.247 V19.3.0 clause 7.2.1.4 steps 4 to 6, clause 7.2.1.3 steps 11c and 11d) */
static bool set_up_unicast_tunnel(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        smf_mbs_dl_tunnel_t *tunnel, smf_mbs_tunnel_changes_t *changes)
{
    ogs_pool_id_t setup_id = OGS_INVALID_POOL_ID;
    bool failed = false;

    ogs_assert(tunnel);
    setup_id = setup_of_the_same_tunnel(mbs_sess, tunnel);

    /* the same one may be asked for again, by the same consumer or by another SMF whose PDU sessions have the same UPF */
    if (changes->count || tunnel->num_of_waiting || setup_id != OGS_INVALID_POOL_ID) {
        if (tunnel->num_of_waiting == SMF_MBS_MAX_NUM_OF_WAITING) {
            /* the first one is the one that has waited the longest */
            answer_tunnel_setup(mbs_sess, tunnel, tunnel->waiting[0], OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);
            memmove(&tunnel->waiting[0], &tunnel->waiting[1], --tunnel->num_of_waiting * sizeof(tunnel->waiting[0]));
        }
        tunnel->waiting[tunnel->num_of_waiting++] = ogs_sbi_id_from_stream(stream);
        if (!changes->count) {
            if (setup_id != OGS_INVALID_POOL_ID)
                tunnel->setup_id = setup_id;
            return true;
        }
        tunnel->setup_id = ogs_sbi_id_from_stream(stream);
    }
    if (wait_for_tunnel_changes(mbs_sess, stream, OGS_PFCP_MODIFY_MBS_SHARED_SETUP, changes, &failed))
        return true;
    if (failed) {
        answer_tunnel_setups(tunnel->upf, tunnel->setup_id, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE);
        return false;
    }
    if (tunnel->num_of_waiting)
        answer_tunnel_setups(tunnel->upf, tunnel->setup_id, 0);
    else if (tunnel->n19mb)
        send_no_content(stream);
    else
        return send_shared_delivery_answer(stream, message, tunnel->upf, true, tunnel->node_tais);
    return true;
}

bool smf_nmbsmf_change_upf_tunnel(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_sess_t *mbs_sess,
        bool start, const ogs_ip_t *addr, uint32_t teid)
{
    smf_mbs_tunnel_changes_t changes;
    bool failed = false;

    ogs_assert(stream);
    ogs_assert(mbs_sess);
    ogs_assert(addr);

    memset(&changes, 0, sizeof(changes));
    if (start)
        return set_up_unicast_tunnel(mbs_sess, stream, message,
                smf_mbs_sess_take_upf_tunnel(mbs_sess, addr, teid, &changes), &changes);

    if (!smf_mbs_sess_remove_upf_tunnel(mbs_sess, addr, teid, &changes))
        ogs_warn("MBS session mbsSessionRef[%s]: no UPF has the N19mb DL tunnel TEID[0x%x] that is to end",
                mbs_sess->mbs_session_ref, teid);
    if (!wait_for_tunnel_changes(mbs_sess, stream, OGS_PFCP_MODIFY_MBS_SHARED_RELEASE, &changes, &failed))
        send_no_content(stream);
    return true;
}

/* Nmbsmf_MBSSession ContextUpdate (TS 29.532 V19.3.0 clause 5.3.2.5): an AMF asks for the shared delivery towards an
 * NG-RAN node (steps 3 to 6 of the establishment) or for its release (TS 23.247 V19.3.0 clause 7.2.2.4, steps 3 to 5).
 * TS 23.247 V19.3.0 clause 7.2.1.4: “If the MB-SMF did not receive unicast DL tunnel Info in step 3, it provides the
 * multicast DL tunnel info that includes transport multicast address (e.g. a LL SSM) and a GTP tunnel endpoint for
 * multicast transport of the shared delivery.” They are the LL SSM and the C-TEID that the MB-UPF gave at the establishment of the N4mb session. */
bool smf_nmbsmf_handle_mbs_session_context_update(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    OpenAPI_nmbsmf_context_update_req_data_t *ContextUpdateReqData = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_upf_t *upf = NULL;
    int status = 0;
    const char *cause = NULL, *detail = NULL;
    OpenAPI_nmbsmf_n2_mbs_sm_info_t *n2_mbs_sm_info = NULL;
    ogs_mbs_service_area_t *node_tais = NULL;
    smf_mbs_dl_tunnel_t *tunnel = NULL;
    smf_mbs_tunnel_changes_t changes;
    bool has_tunnel = false, release = false, failed = false, ok = false;
    ogs_ip_t addr;
    uint32_t teid = 0;
    char *ran_id = NULL;

    ogs_assert(stream);
    ogs_assert(message);

    ContextUpdateReqData = message->NmbsmfContextUpdateReqData;
    if (!ContextUpdateReqData) {
        ogs_error("ContextUpdate: No ContextUpdateReqData");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Bad Request", "Requested ContextUpdate failed, no [nfcInstanceId] or [mbsSessionId] present",
                NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
        return false;
    }

    if (!ContextUpdateReqData->nfc_instance_id || !ContextUpdateReqData->mbs_session_id) {
        ogs_error("ContextUpdate: No [nfcInstanceId] or [mbsSessionId]");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Mandatory IE missing",
                "Requested ContextUpdate failed, no [nfcInstanceId] or [mbsSessionId] present",
                NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
        return false;
    }

    if (!ContextUpdateReqData->mbs_session_id->tmgi && !ContextUpdateReqData->mbs_session_id->ssm) {
        ogs_error("ContextUpdate: [mbsSessionId] has neither [tmgi] nor [ssm]");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                message, "Bad Request",
                "Requested ContextUpdate failed, [mbsSessionId] has neither [tmgi] nor [ssm]",
                NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT);
        return false;
    }

    mbs_sess = context_update_session(ContextUpdateReqData, &status, &cause, &detail);
    if (!mbs_sess) {
        if (status == OGS_SBI_HTTP_STATUS_NOT_FOUND &&
                smf_mbs_redirect_session_id(stream, message, ContextUpdateReqData->mbs_session_id))
            return false;
        ogs_warn("ContextUpdate: %s", detail);
        ogs_sbi_server_send_error(stream, status, message,
                status == OGS_SBI_HTTP_STATUS_BAD_REQUEST ? "Bad Request" : "Not Found", detail, cause);
        return false;
    }

    if (ContextUpdateReqData->dl_tunnel_info ||
            ContextUpdateReqData->requested_action != OpenAPI_context_update_action_NULL)
        return smf_nmbsmf_handle_context_update_of_smf(stream, message, mbs_sess);

    memset(&addr, 0, sizeof(addr));
    memset(&changes, 0, sizeof(changes));
    n2_mbs_sm_info = ContextUpdateReqData->n2_mbs_sm_info;
    if (n2_mbs_sm_info) {
        ogs_pkbuf_t *transfer = n2_mbs_sm_info->ngap_data && n2_mbs_sm_info->ngap_data->content_id ?
            ogs_sbi_find_part_by_content_id(message, n2_mbs_sm_info->ngap_data->content_id) : NULL;

        if (!transfer || !smf_mbs_n3mb_parse_distribution_request_transfer(
                    transfer, n2_mbs_sm_info->ngap_ie_type, &has_tunnel, &addr, &teid, &node_tais)) {
            ogs_error("ContextUpdate: [n2MbsSmInfo] cannot be read");
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    message, "Bad Request", "Requested ContextUpdate failed, [n2MbsSmInfo] cannot be read",
                    NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT);
            return false;
        }
        release = n2_mbs_sm_info->ngap_ie_type == OpenAPI_ngap_ie_type_MBS_DIS_REL_REQ;
    }

    if (release || (ContextUpdateReqData->is_leave_ind && ContextUpdateReqData->leave_ind)) {
        smf_nmbsmf_take_shared_delivery(mbs_sess, ContextUpdateReqData);
        smf_mbs_sess_remove_tunnels_without_shared_delivery(mbs_sess, &changes);
        if (!wait_for_tunnel_changes(mbs_sess, stream, OGS_PFCP_MODIFY_MBS_SHARED_RELEASE, &changes, &failed))
            send_no_content(stream);
        ogs_mbs_service_area_free(node_tais);
        return true;
    }

    if (has_tunnel && ContextUpdateReqData->ran_node_id) {
        smf_nmbsmf_take_shared_delivery(mbs_sess, ContextUpdateReqData);
        ran_id = smf_mbs_ran_id_text(ContextUpdateReqData->ran_node_id);
        ogs_assert(ran_id);
        smf_mbs_sess_take_shared_tunnel(mbs_sess, ran_id, &addr, teid, &changes);
        tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
        ogs_assert(tunnel);
        ogs_mbs_service_area_free(tunnel->node_tais);
        tunnel->node_tais = node_tais;
        ok = set_up_unicast_tunnel(mbs_sess, stream, message, tunnel, &changes);
        ogs_free(ran_id);
        return ok;
    }

    upf = smf_mbs_sess_upf_of_amf(mbs_sess, ContextUpdateReqData->nfc_instance_id);
    if (!upf->ll_ssm.dest_ip_addr.ipv4 && !upf->ll_ssm.dest_ip_addr.ipv6) {
        /* the MB-UPF has not answered the establishment of the session, or gave no LL SSM */
        ogs_warn("ContextUpdate: session found, but no multicast transport address established yet");
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE,
                message, "Service Unavailable",
                "Requested ContextUpdate failed, no multicast transport address established for this "
                "session yet", NULL);
        ogs_mbs_service_area_free(node_tais);
        return false;
    }

    /* TS 23.247 V19.3.0 clause 7.2.1.4 step 5: "The MB-SMF stores the information of the AMF (e.g. AMF ID) in the Multicast
     * MBS session context ... to enable subsequent signalling towards that AMF." */
    smf_nmbsmf_take_shared_delivery(mbs_sess, ContextUpdateReqData);

    /* a node that had a unicast tunnel uses multicast transport now */
    if (ContextUpdateReqData->ran_node_id) {
        ran_id = smf_mbs_ran_id_text(ContextUpdateReqData->ran_node_id);
        ogs_assert(ran_id);
        if (smf_mbs_sess_take_shared_tunnel(mbs_sess, ran_id, NULL, 0, &changes))
            smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes);
        ogs_free(ran_id);
    }

    ok = send_shared_delivery_answer(stream, message, upf, false, node_tais);
    ogs_mbs_service_area_free(node_tais);
    return ok;
}
