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

#include "ogs-pfcp.h"

void ogs_pfcp_mbs_ref_set(ogs_pfcp_mbs_ref_t *ref,
        ogs_pfcp_mbs_session_identifier_t *id, bool has_area_session_id, uint16_t area_session_id)
{
    ogs_tlv_octet_t octet;

    ogs_assert(ref);
    ogs_assert(id);

    memset(ref, 0, sizeof(*ref));
    ref->presence = true;
    ref->id_len = ogs_pfcp_build_mbs_session_identifier(&octet, id, ref->id, sizeof(ref->id));
    ref->has_area_session_id = has_area_session_id;
    if (has_area_session_id) {
        ref->area_session_id[0] = area_session_id >> 8;
        ref->area_session_id[1] = area_session_id & 0xff;
    }
}

bool ogs_pfcp_mbs_ref_equal(const ogs_pfcp_mbs_ref_t *a, const ogs_pfcp_mbs_ref_t *b)
{
    ogs_assert(a);
    ogs_assert(b);

    return a->presence && b->presence && a->id_len == b->id_len && memcmp(a->id, b->id, a->id_len) == 0 &&
        a->has_area_session_id == b->has_area_session_id &&
        (!a->has_area_session_id || memcmp(a->area_session_id, b->area_session_id, sizeof(a->area_session_id)) == 0);
}

void ogs_pfcp_build_mbs_ref(ogs_pfcp_tlv_mbs_session_identifier_t *id,
        ogs_pfcp_tlv_area_session_id_t *area_session_id, ogs_pfcp_mbs_ref_t *ref)
{
    ogs_assert(id);
    ogs_assert(area_session_id);
    ogs_assert(ref);

    if (!ref->presence)
        return;
    id->presence = 1;
    id->data = ref->id;
    id->len = ref->id_len;
    if (ref->has_area_session_id) {
        area_session_id->presence = 1;
        area_session_id->data = ref->area_session_id;
        area_session_id->len = sizeof(ref->area_session_id);
    }
}

bool ogs_pfcp_parse_mbs_ref(ogs_pfcp_mbs_ref_t *ref,
        ogs_pfcp_tlv_mbs_session_identifier_t *id, ogs_pfcp_tlv_area_session_id_t *area_session_id)
{
    ogs_pfcp_mbs_session_identifier_t decoded;

    ogs_assert(ref);
    ogs_assert(id);
    ogs_assert(area_session_id);

    memset(ref, 0, sizeof(*ref));
    if (!id->presence)
        return true;
    if (ogs_pfcp_parse_mbs_session_identifier(&decoded, id) < 0)
        return false;
    if (!decoded.tmgif && !decoded.ssmif) {
        ogs_error("MBS Session Identifier with neither a TMGI nor an SSM address");
        return false;
    }
    if (area_session_id->presence && (area_session_id->len != 2 || !area_session_id->data)) {
        ogs_error("Area Session ID length %u", area_session_id->len);
        return false;
    }

    ref->presence = true;
    ref->id_len = id->len;
    memcpy(ref->id, id->data, id->len);
    ref->id[0] &= 0x07;     /* the spare bits are discarded by the receiver (TS 29.244 V19.6.0 clause 8.2.206) */
    if (area_session_id->presence) {
        ref->has_area_session_id = true;
        memcpy(ref->area_session_id, area_session_id->data, sizeof(ref->area_session_id));
    }
    return true;
}

void ogs_pfcp_build_mbs_n4_control_information(
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *message, ogs_pfcp_mbs_n4_control_information_t *info)
{
    ogs_assert(message);
    ogs_assert(info);

    message->presence = 1;
    ogs_pfcp_build_mbs_ref(&message->mbs_session_identifier, &message->area_session_id, &info->ref);
    if (info->has_multicast_transport) {
        message->multicast_transport_information.presence = 1;
        ogs_pfcp_build_multicast_transport_information(&message->multicast_transport_information,
                &info->multicast_transport, info->multicast_transport_buf, sizeof(info->multicast_transport_buf));
    }
}

uint8_t ogs_pfcp_parse_mbs_n4_control_information(ogs_pfcp_mbs_n4_control_information_t *info,
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *message, uint16_t *offending_ie_value)
{
    ogs_assert(info);
    ogs_assert(message);
    ogs_assert(offending_ie_value);

    memset(info, 0, sizeof(*info));
    *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
    if (!message->mbs_session_identifier.presence)
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    if (!ogs_pfcp_parse_mbs_ref(&info->ref, &message->mbs_session_identifier, &message->area_session_id))
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
    if (message->multicast_transport_information.presence) {
        if (ogs_pfcp_parse_multicast_transport_information(&info->multicast_transport,
                    &message->multicast_transport_information) < 0) {
            *offending_ie_value = OGS_PFCP_MULTICAST_TRANSPORT_INFORMATION_TYPE;
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        info->has_multicast_transport = true;
    }
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}

void ogs_pfcp_build_mbs_n4_information(
        ogs_pfcp_tlv_mbs_session_n4_information_t *message, ogs_pfcp_mbs_n4_information_t *info)
{
    ogs_assert(message);
    ogs_assert(info);

    message->presence = 1;
    ogs_pfcp_build_mbs_ref(&message->mbs_session_identifier, &message->area_session_id, &info->ref);
    if (info->n19mb_dl_tunnel_len) {
        memcpy(&info->n19mb_dl_tunnel_buf, &info->n19mb_dl_tunnel, sizeof(info->n19mb_dl_tunnel_buf));
        info->n19mb_dl_tunnel_buf.teid = htobe32(info->n19mb_dl_tunnel.teid);
        message->n19mb_dl_tunnel_id.presence = 1;
        message->n19mb_dl_tunnel_id.data = &info->n19mb_dl_tunnel_buf;
        message->n19mb_dl_tunnel_id.len = info->n19mb_dl_tunnel_len;
    }
    /* "This IE shall be included if at least one of the flags is set" (table 7.5.3.1-5) */
    if (info->flags.value) {
        message->mbsn4resp_flags.presence = 1;
        message->mbsn4resp_flags.data = &info->flags.value;
        message->mbsn4resp_flags.len = sizeof(info->flags.value);
    }
}

uint8_t ogs_pfcp_parse_mbs_n4_information(ogs_pfcp_mbs_n4_information_t *info,
        ogs_pfcp_tlv_mbs_session_n4_information_t *message, uint16_t *offending_ie_value)
{
    ogs_pfcp_tlv_f_teid_t *f_teid = NULL;

    ogs_assert(info);
    ogs_assert(message);
    ogs_assert(offending_ie_value);

    memset(info, 0, sizeof(*info));
    *offending_ie_value = OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE;
    if (!message->mbs_session_identifier.presence)
        return OGS_PFCP_CAUSE_MANDATORY_IE_MISSING;
    if (!ogs_pfcp_parse_mbs_ref(&info->ref, &message->mbs_session_identifier, &message->area_session_id))
        return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;

    f_teid = &message->n19mb_dl_tunnel_id;
    if (f_teid->presence) {
        const ogs_pfcp_f_teid_t *value = f_teid->data;

        *offending_ie_value = OGS_PFCP_F_TEID_TYPE;
        /* octet 5, the TEID and the addresses that the V4 and V6 flags tell (clause 8.2.3) */
        if (!value || f_teid->len < 5 || value->ch || (!value->ipv4 && !value->ipv6) ||
                f_teid->len != 5 + (value->ipv4 ? OGS_IPV4_LEN : 0) + (value->ipv6 ? OGS_IPV6_LEN : 0)) {
            ogs_error("N19mb DL Tunnel ID length %u", f_teid->len);
            return OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT;
        }
        info->n19mb_dl_tunnel_len = f_teid->len;
        memcpy(&info->n19mb_dl_tunnel, value, f_teid->len);
        info->n19mb_dl_tunnel.teid = be32toh(info->n19mb_dl_tunnel.teid);
    }
    if (message->mbsn4resp_flags.presence && message->mbsn4resp_flags.data && message->mbsn4resp_flags.len)
        info->flags.value = *(uint8_t *)message->mbsn4resp_flags.data & 0x07;
    return OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
}
