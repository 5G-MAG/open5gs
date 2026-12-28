/*
 * 5G-MAG Reference Tools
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

#include "mbs-context-update.h"
#include "mbs-n19mb.h"
#include "mbs-n3mb.h"
#include "mbs-sbi.h"
#include "mbs-subsc-copy.h"
#include "nmbsmf-handler.h"

#include "ogs-crypt.h"

/* TS 29.274 V19.6.0 clause 8.22: "41: N19mb UPF GTP-U interface" */
#define F_TEID_TYPE 87
#define F_TEID_INTERFACE_N19MB 41
#define F_TEID_HEADER_LEN 4     /* octets 1 to 4 of the figure */

/* === MB-SMF === */

/* dlTunnelInfo, TS 29.532 V19.3.0 table 6.2.6.2.5-1: "it shall contain Base64-encoded characters, encoding the DL F-TEID of the
 * UPF as specified in Figure 8.22-1 of 3GPP TS 29.274 [19] (starting from octet 1)." */
static bool decode_f_teid(const char *text, ogs_ip_t *addr, uint32_t *teid)
{
    uint8_t octets[64], *p = octets + F_TEID_HEADER_LEN + 1;
    int len, needed = F_TEID_HEADER_LEN + 5;

    len = ogs_base64_decode_to_buffer(octets, sizeof(octets), text);
    memset(addr, 0, sizeof(*addr));
    if (len < needed || octets[0] != F_TEID_TYPE)
        return false;
    addr->ipv4 = octets[F_TEID_HEADER_LEN] >> 7;
    addr->ipv6 = (octets[F_TEID_HEADER_LEN] >> 6) & 1;
    needed += (addr->ipv4 ? OGS_IPV4_LEN : 0) + (addr->ipv6 ? OGS_IPV6_LEN : 0);
    /* the octets after the addresses are for a later release: the length covers them */
    if ((!addr->ipv4 && !addr->ipv6) || len < needed || (octets[1] << 8 | octets[2]) != len - F_TEID_HEADER_LEN ||
            (octets[F_TEID_HEADER_LEN] & 0x3f) != F_TEID_INTERFACE_N19MB)
        return false;

    memcpy(teid, p, sizeof(*teid));
    *teid = be32toh(*teid);
    p += sizeof(*teid);
    if (addr->ipv4) {
        memcpy(&addr->addr, p, OGS_IPV4_LEN);
        p += OGS_IPV4_LEN;
    }
    if (addr->ipv6)
        memcpy(addr->addr6, p, OGS_IPV6_LEN);
    addr->len = (addr->ipv4 ? OGS_IPV4_LEN : 0) + (addr->ipv6 ? OGS_IPV6_LEN : 0);
    return true;
}

static bool send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *detail,
        const char *cause)
{
    ogs_error("ContextUpdate of an SMF: %s", detail);
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, message,
                status == OGS_SBI_HTTP_STATUS_BAD_REQUEST ? "Bad Request" : "Service Unavailable", detail, cause));
    return false;
}

/* TS 23.247 V19.3.0 clause 7.2.1.3: “If the UPF DL tunnel info for unicast transport is not received by the MB-SMF,
 * multicast transport between MB-UPF and UPF is to be used, and the MB-SMF includes the downlink tunnel information
 * with the low layer transport multicast address for the multicast MBS session.” (step 11d) */
static bool answer_with_multicast_transport(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_nmbsmf_context_update_rsp_data_t data;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    if (!mbs_sess->upf->ll_ssm.dest_ip_addr.ipv4 && !mbs_sess->upf->ll_ssm.dest_ip_addr.ipv6)
        return send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE,
                "the MB-UPF has given no multicast transport address for the MBS session", NULL);

    memset(&data, 0, sizeof(data));
    data.ll_ssm = ogs_sbi_build_ssm(&mbs_sess->upf->ll_ssm);
    ogs_assert(data.ll_ssm);
    data.is_c_teid = true;
    data.c_teid = mbs_sess->upf->c_teid;
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.NmbsmfContextUpdateRspData = &data;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    OpenAPI_ssm_free(data.ll_ssm);
    return true;
}

bool smf_nmbsmf_handle_context_update_of_smf(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_nmbsmf_context_update_req_data_t *request = NULL;
    ogs_ip_t addr;
    uint32_t teid = 0;

    ogs_assert(stream);
    ogs_assert(message);
    ogs_assert(mbs_sess);
    request = message->NmbsmfContextUpdateReqData;
    ogs_assert(request);

    /* TS 29.532 V19.3.0 table 6.2.6.2.5-1: “This IE shall be set by an SMF.” (requestedAction) */
    if (request->requested_action == OpenAPI_context_update_action_NULL)
        return send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "no [requestedAction]",
                NMBSMF_MBSSESSION_MANDATORY_IE_MISSING);
    if (request->dl_tunnel_info && !decode_f_teid(request->dl_tunnel_info, &addr, &teid))
        return send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "[dlTunnelInfo] is not the F-TEID of an N19mb interface", NMBSMF_MBSSESSION_MANDATORY_IE_INCORRECT);

    ogs_info("MBS session mbsSessionRef[%s]: the SMF [%s] asks to %s the data reception over N19mb by %s transport",
            mbs_sess->mbs_session_ref, request->nfc_instance_id,
            OpenAPI_context_update_action_ToString(request->requested_action),
            request->dl_tunnel_info ? "unicast" : "multicast");
    if (request->dl_tunnel_info)
        return smf_nmbsmf_change_upf_tunnel(stream, message, mbs_sess,
                request->requested_action == OpenAPI_context_update_action_START, &addr, teid);
    if (request->requested_action == OpenAPI_context_update_action_START)
        return answer_with_multicast_transport(stream, message, mbs_sess);
    /* the UPF leaves the multicast distribution by itself */
    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
    return true;
}

/* === SMF === */

static char *encode_f_teid(const ogs_ip_t *addr, uint32_t teid)
{
    uint8_t octets[F_TEID_HEADER_LEN + 5 + OGS_IPV4V6_LEN], *p = octets;
    uint32_t teid_be = htobe32(teid);
    int size = 0;
    char *text = NULL;

    *p++ = F_TEID_TYPE;
    p += 2;
    *p++ = 0;
    *p++ = (uint8_t)((addr->ipv4 ? 0x80 : 0) | (addr->ipv6 ? 0x40 : 0) | F_TEID_INTERFACE_N19MB);
    memcpy(p, &teid_be, sizeof(teid_be));
    p += sizeof(teid_be);
    if (addr->ipv4) {
        memcpy(p, &addr->addr, OGS_IPV4_LEN);
        p += OGS_IPV4_LEN;
    }
    if (addr->ipv6) {
        memcpy(p, addr->addr6, OGS_IPV6_LEN);
        p += OGS_IPV6_LEN;
    }
    octets[1] = 0;
    octets[2] = (uint8_t)(p - octets - F_TEID_HEADER_LEN);

    size = ogs_base64_encoded_size(p - octets);
    text = ogs_calloc(1, size);
    ogs_assert(text);
    ogs_base64_encode_from_buffer(text, size, octets, p - octets);
    return text;
}

/* The answer to the start by multicast transport has its address; the copy may have ended since */
static void started(uint32_t mbs_sess_index, ogs_sbi_message_t *message, const char *location)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_copy(mbs_sess_index);
    OpenAPI_nmbsmf_context_update_rsp_data_t *rsp = message ? message->NmbsmfContextUpdateRspData : NULL;
    ogs_ssm_t ll_ssm;

    if (!message || (message->res_status != OGS_SBI_HTTP_STATUS_OK && message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)) {
        ogs_error("The MB-SMF did not take the ContextUpdate of an MBS session: [%d]", message ? message->res_status : 0);
        if (mbs_sess)
            smf_mbs_n19mb_refused(mbs_sess);
        return;
    }
    if (mbs_sess && rsp && rsp->ll_ssm && rsp->is_c_teid && ogs_sbi_parse_ssm(&ll_ssm, rsp->ll_ssm)) {
        mbs_sess->upf->ll_ssm = ll_ssm;
        mbs_sess->upf->c_teid = rsp->c_teid;
    }
}

bool smf_mbs_context_update_send(smf_mbs_sess_t *mbs_sess, OpenAPI_context_update_action_e action, const ogs_ip_t *addr,
        uint32_t teid)
{
    OpenAPI_nmbsmf_context_update_req_data_t data;
    ogs_sbi_nf_instance_t *mb_smf = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    const char *mb_smf_id = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->tmgi);

    mb_smf_id = smf_mbs_context_copy_mb_smf_id(mbs_sess);
    mb_smf = mb_smf_id ? ogs_sbi_nf_instance_find((char *)mb_smf_id) : NULL;
    if (!mb_smf) {
        ogs_error("MBS Session[%d]: its MB-SMF is not known", mbs_sess->index);
        return false;
    }

    memset(&data, 0, sizeof(data));
    data.nfc_instance_id = ogs_sbi_self()->nf_instance->id;
    data.mbs_session_id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(mbs_sess->tmgi), NULL,
            mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    ogs_assert(data.mbs_session_id);
    data.is_area_session_id = mbs_sess->location_dependent;
    data.area_session_id = mbs_sess->area_session_id;
    data.requested_action = action;
    if (addr)
        data.dl_tunnel_info = encode_f_teid(addr, teid);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_SESSIONS;
    message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_CONTEXTS;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;
    message.http.accept = (char *)(OGS_SBI_CONTENT_MULTIPART_TYPE "," OGS_SBI_CONTENT_JSON_TYPE ","
            OGS_SBI_CONTENT_PROBLEM_TYPE);
    message.NmbsmfContextUpdateReqData = &data;
    request = ogs_sbi_build_request(&message);
    ogs_assert(request);
    OpenAPI_mbs_session_id_free(data.mbs_session_id);
    if (data.dl_tunnel_info)
        ogs_free(data.dl_tunnel_info);

    return smf_mbs_sbi_send(ogs_sbi_client_find_by_service_name(mb_smf, (char *)OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION,
                (char *)OGS_SBI_API_V1), request, true, started, mbs_sess->index);
}
