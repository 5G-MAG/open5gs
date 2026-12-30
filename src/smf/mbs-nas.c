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

#include "mbs-nas.h"

#include <ctype.h>

/* TS 24.501 V17.9.0 clause 9.11.4.30, "Type of multicast MBS session ID"
 * (header octet, bits 1-2) -- raised in review (clause read directly against
 * this deployment's build baseline; see project findings register). */
#define SMF_MBS_NAS_TYPE_RESERVED  0x0
#define SMF_MBS_NAS_TYPE_TMGI      0x1
#define SMF_MBS_NAS_TYPE_SSM_IPV4  0x2
#define SMF_MBS_NAS_TYPE_SSM_IPV6  0x3

/* Entry lengths, in octets, including the 1-octet header:
 * TMGI: header(1) + the TMGI as TS 24.008 clause 10.5.6.13 codes it from
 * octet 2: the length octet (1), the MBMS Service ID (3) and, if the length
 * is 6, the MCC and MNC (3). TS 24.501 V19.8.0 clause 9.11.4.30: "the
 * multicast MBS session ID contains the TMGI (octet 5 to i) and is coded as
 * described in clause 10.5.6.13 in 3GPP TS 24.008 [12] starting from octet
 * 2".
 * SSM IPv4: header(1) + source(4) + destination(4).
 * SSM IPv6: header(1) + source(16) + destination(16). */
#define SMF_MBS_NAS_TMGI_CONTENT_LEN_NO_PLMN    3
#define SMF_MBS_NAS_TMGI_CONTENT_LEN_WITH_PLMN  6
#define SMF_MBS_NAS_ENTRY_LEN_SSM_IPV4  9
#define SMF_MBS_NAS_ENTRY_LEN_SSM_IPV6  33

static smf_mbs_nas_session_info_t *smf_mbs_nas_session_info_add(
        ogs_list_t *list)
{
    smf_mbs_nas_session_info_t *info = ogs_calloc(1, sizeof(*info));
    ogs_assert(info);

    ogs_list_add(list, &info->lnode);

    return info;
}

/* Decode the contents of one TMGI-form multicast MBS session ID (TS 24.008
 * clause 10.5.6.13, octets 3 to 8: the MBMS Service ID and the MCC and MNC)
 * from `buf`, which points at the first of the 6 octets that follow the
 * length octet. */
/* The source and the destination address of an SSM entry, from octet 5 */
static void decode_ssm(const uint8_t *buf, bool ipv6, ogs_ssm_t *ssm)
{
    ogs_ip_t *ip[2] = { &ssm->src_ip_addr, &ssm->dest_ip_addr };
    int i;

    memset(ssm, 0, sizeof(*ssm));
    for (i = 0; i < 2; i++) {
        if (ipv6) {
            memcpy(ip[i]->addr6, buf, OGS_IPV6_LEN);
            ip[i]->len = OGS_IPV6_LEN;
            ip[i]->ipv6 = 1;
            buf += OGS_IPV6_LEN;
        } else {
            memcpy(&ip[i]->addr, buf, OGS_IPV4_LEN);
            ip[i]->len = OGS_IPV4_LEN;
            ip[i]->ipv4 = 1;
            buf += OGS_IPV4_LEN;
        }
    }
}

static void smf_mbs_nas_decode_tmgi(const uint8_t *buf, ogs_tmgi_t *tmgi)
{
    char mbs_service_id[7];
    int i;

    /* MBS Service ID: 3 octets of ASCII-hex -> 6 hex characters, uppercased
     * to match this deployment's own generator
     * (smf_tmgi_gen_random_mbs_service_id(), src/smf/context.c, uses "%06X")
     * and smf_tmgi_find_by_tmgi()'s case-sensitive strcmp(). */
    ogs_hex_to_ascii(buf, 3, mbs_service_id, sizeof(mbs_service_id));
    for (i = 0; mbs_service_id[i]; i++)
        mbs_service_id[i] = (char)toupper((unsigned char)mbs_service_id[i]);
    tmgi->mbs_service_id = ogs_strdup(mbs_service_id);

    /* MCC and MNC in the NAS order of TS 24.008 figure 10.5.154 */
    ogs_nas_to_plmn_id(&tmgi->plmn_id, (const ogs_nas_plmn_id_t *)&buf[3]);

    tmgi->expiration_time = NULL;
}

int smf_mbs_nas_parse_requested_mbs_container(
        ogs_nas_requested_mbs_container_t *requested_mbs_container,
        ogs_list_t *list)
{
    const uint8_t *buf;
    uint16_t remain;
    int count = 0;

    ogs_assert(requested_mbs_container);
    ogs_assert(list);

    ogs_list_init(list);

    remain = requested_mbs_container->length;
    buf = (const uint8_t *)requested_mbs_container->buffer;

    if (remain == 0 || !buf) {
        ogs_error("Requested MBS container: empty or malformed container "
                "[length:%u]", (unsigned int)remain);
        return 0;
    }

    while (remain >= 1) {
        uint8_t header = buf[0];
        uint8_t type = header & 0x03;
        uint8_t operation_raw = (header >> 2) & 0x03;
        smf_mbs_nas_session_info_t *info;

        if (type == SMF_MBS_NAS_TYPE_RESERVED) {
            /* TS 24.501 V17.9.0 clause 9.11.4.30 defines an entry's length
             * from its "Type of multicast MBS session ID" value; a reserved
             * type has no defined entry length, so there is no way to know
             * how many octets to skip to reach a next entry. Stop scanning
             * rather than guess. */
            ogs_error("Requested MBS container: reserved multicast MBS "
                    "session ID type, cannot determine entry length, "
                    "stopping [remaining octets:%u]", (unsigned int)remain);
            break;
        }

        if (type == SMF_MBS_NAS_TYPE_TMGI) {
            uint8_t tmgi_len;
            uint16_t entry_len;

            if (remain < 2) {
                ogs_error("Requested MBS container: truncated TMGI entry "
                        "(no length octet), stopping");
                break;
            }

            /* The length octet of the TMGI (TS 24.008 figure 10.5.154,
             * octet 2): 3 for the MBMS Service ID, 6 with the MCC and MNC.
             * Any other value gives no entry length, so stop scanning
             * rather than guess. */
            tmgi_len = buf[1];
            if (tmgi_len != SMF_MBS_NAS_TMGI_CONTENT_LEN_NO_PLMN &&
                tmgi_len != SMF_MBS_NAS_TMGI_CONTENT_LEN_WITH_PLMN) {
                ogs_error("Requested MBS container: TMGI of length %u, "
                        "stopping", (unsigned int)tmgi_len);
                break;
            }

            entry_len = 2 + tmgi_len;
            if (remain < entry_len) {
                ogs_error("Requested MBS container: truncated TMGI entry "
                        "(need %u octets, have %u), stopping",
                        (unsigned int)entry_len, (unsigned int)remain);
                break;
            }

            info = smf_mbs_nas_session_info_add(list);
            count++;

            if (tmgi_len == SMF_MBS_NAS_TMGI_CONTENT_LEN_NO_PLMN) {
                /* A TMGI without the PLMN names no MBS Session of this SMF:
                 * its MBS Sessions are looked up with the PLMN too. The
                 * entry's length is known, so skip just this entry. */
                ogs_warn("Requested MBS container: TMGI without MCC and "
                        "MNC not supported by this SMF, skipping this "
                        "entry");
                info->recognized = false;
            } else if (operation_raw == SMF_MBS_NAS_OPERATION_JOIN ||
                operation_raw == SMF_MBS_NAS_OPERATION_LEAVE) {
                smf_mbs_nas_decode_tmgi(buf + 2, &info->tmgi);
                info->operation = (smf_mbs_nas_operation_e)operation_raw;
                info->recognized = true;
            } else {
                /* Reserved MBS-operation value on an otherwise well-formed
                 * TMGI entry: the entry's length is still known, so skip
                 * just this entry and keep scanning. */
                ogs_warn("Requested MBS container: TMGI entry with reserved "
                        "MBS operation value [0x%x], skipping this entry",
                        operation_raw);
                info->recognized = false;
            }

            buf += entry_len;
            remain -= entry_len;
            continue;
        }

        /* SSM IPv4/IPv6 multicast MBS session ID: the source and the
         * destination address. It is recognized once the caller gives it the
         * TMGI of the MBS session of the SSM. */
        {
            uint16_t entry_len = (type == SMF_MBS_NAS_TYPE_SSM_IPV4) ?
                SMF_MBS_NAS_ENTRY_LEN_SSM_IPV4 : SMF_MBS_NAS_ENTRY_LEN_SSM_IPV6;

            if (remain < entry_len) {
                ogs_error("Requested MBS container: truncated SSM IPv%s "
                        "entry (need %u octets, have %u), stopping",
                        (type == SMF_MBS_NAS_TYPE_SSM_IPV4) ? "4" : "6",
                        (unsigned int)entry_len, (unsigned int)remain);
                break;
            }

            info = smf_mbs_nas_session_info_add(list);
            info->recognized = false;
            count++;

            if (operation_raw == SMF_MBS_NAS_OPERATION_JOIN ||
                operation_raw == SMF_MBS_NAS_OPERATION_LEAVE) {
                decode_ssm(buf + 1, type == SMF_MBS_NAS_TYPE_SSM_IPV6,
                        &info->ssm);
                info->operation = (smf_mbs_nas_operation_e)operation_raw;
                info->has_ssm = true;
            } else {
                ogs_warn("Requested MBS container: SSM entry with reserved "
                        "MBS operation value [0x%x], skipping this entry",
                        operation_raw);
            }

            buf += entry_len;
            remain -= entry_len;
        }
    }

    return count;
}

/* TS 24.501 V19.8.0 clause 9.11.4.31, MBS decision (bits 1 to 3 of octet 4)
 * and Rejection cause (bits 6 to 8 of octet 4). */
#define SMF_MBS_NAS_DECISION_SERVICE_AREA_UPDATE 0x1
#define SMF_MBS_NAS_DECISION_JOIN_ACCEPTED      0x2
#define SMF_MBS_NAS_DECISION_JOIN_REJECTED      0x3
#define SMF_MBS_NAS_DECISION_REMOVE_UE          0x4
#define SMF_MBS_NAS_DECISION_SECURITY_UPDATE    0x5
#define SMF_MBS_NAS_CAUSE_SESSION_CONTEXT_NOT_FOUND  0x5

/* MBS service area indication (bits 4 and 5 of octet 4) */
#define SMF_MBS_NAS_MSAI_TAI_LIST       0x1
#define SMF_MBS_NAS_MSAI_NR_CGI_LIST    0x2

/* One Received MBS information of this SMF, in octets: octet 4, octet 5, the
 * length octet of the TMGI, the MBMS Service ID (3) and the MCC and MNC (3),
 * the source and destination IP address of an SSM entry, if any, then the MBS
 * service area, if any, and the MBS timer, if any. */
#define SMF_MBS_NAS_START_TIME_LEN     6
#define SMF_MBS_NAS_RECEIVED_INFO_LEN  (2 + 1 + 3 + OGS_PLMN_ID_LEN + 2 * OGS_IPV6_LEN + SMF_MBS_NAS_START_TIME_LEN)

/* Octet 5: IP address existence (bit 1), MBS timer indication (bits 2 and 3),
 * MBS security container indication (bit 4) and IP address type (bit 5) */
#define SMF_MBS_NAS_IPAE                0x01
#define SMF_MBS_NAS_MTI_START_TIME      0x02
#define SMF_MBS_NAS_MTI_BACK_OFF        0x04
#define SMF_MBS_NAS_MSCI                0x08
#define SMF_MBS_NAS_IPAT_IPV6           0x10

/* MBS security keys set without MTK: the octet with the MTK indication, the Key domain ID, the MSK ID and the MSK */
#define SMF_MBS_NAS_KEY_DOMAIN_ID_LEN   3
#define SMF_MBS_NAS_MSK_ID_LEN          4
#define SMF_MBS_NAS_MSK_LEN             16
#define SMF_MBS_NAS_KEYS_SET_LEN        (1 + SMF_MBS_NAS_KEY_DOMAIN_ID_LEN + SMF_MBS_NAS_MSK_ID_LEN + SMF_MBS_NAS_MSK_LEN)
/* [Implementation-defined] Jaime (UPV): the sets of an MBS session given to a UE, so that the Received MBS information of as many
 * sessions as a PDU session joins fits in the IE: the MSK in use, the next one, and some more */
#define SMF_MBS_NAS_MAX_KEYS_SETS       8
#define SMF_MBS_NAS_MAX_SECURITY_LEN    (1 + SMF_MBS_NAS_MAX_KEYS_SETS * SMF_MBS_NAS_KEYS_SET_LEN)

/* The NR CGI list: its length octet and NR CGIs of 8 octets */
#define SMF_MBS_NAS_NR_CGI_LEN          8
#define SMF_MBS_NAS_MAX_NR_CGIS         (255 / SMF_MBS_NAS_NR_CGI_LEN)
#define SMF_MBS_NAS_MAX_AREA_LEN \
    (1 + OGS_NAS_5GS_MAX_TAI_LIST_LEN + 1 + SMF_MBS_NAS_MAX_NR_CGIS * SMF_MBS_NAS_NR_CGI_LEN)

static uint8_t *put_received_info(uint8_t *p, uint8_t decision, uint8_t cause,
        const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        const ogs_mbs_service_area_t *service_area, bool *has_area);
static uint8_t *put_timer(uint8_t *p, uint8_t *octet_5, const smf_mbs_nas_session_info_t *info, uint8_t decision);
static uint8_t gprs_timer_3_of(uint32_t seconds);
static uint8_t *put_security_container(uint8_t *p, uint8_t *octet_5, const OpenAPI_mbs_security_context_t *context);
static uint8_t *put_ip(uint8_t *p, const ogs_ip_t *ip);
static int encode_tai_list(const ogs_mbs_service_area_t *area, uint8_t *out);
static int encode_nr_cgi_list(const ogs_mbs_service_area_t *area, uint8_t *out);

/* The MBS service area of a Received MBS information (TS 24.501 V19.8.0
 * clause 9.11.4.31) into out, of SMF_MBS_NAS_MAX_AREA_LEN octets; returns
 * its length and sets *msai. An area that does not fit is left out. */
static int encode_service_area(const ogs_mbs_service_area_t *area, uint8_t *out, uint8_t *msai)
{
    int tai_len = 0, cgi_len = 0;

    *msai = 0;
    if (!area)
        return 0;

    tai_len = encode_tai_list(area, out);
    if (tai_len >= 0)
        cgi_len = encode_nr_cgi_list(area, out + tai_len);
    if (tai_len < 0 || cgi_len < 0) {
        ogs_warn("Received MBS container: the MBS service area does not fit, left out");
        return 0;
    }

    if (tai_len)
        *msai |= SMF_MBS_NAS_MSAI_TAI_LIST;
    if (cgi_len)
        *msai |= SMF_MBS_NAS_MSAI_NR_CGI_LIST;
    return tai_len + cgi_len;
}

/* TS 24.501 V19.8.0 clause 9.11.4.31: "The MBS TAI list is coded as octet 2
 * and above of the 5GS tracking area identity list IE defined in clause
 * 9.11.3.9.", here a list of TAIs of any PLMN. Returns its length, 0 without
 * TAIs, -1 when it does not fit. */
static int encode_tai_list(const ogs_mbs_service_area_t *area, uint8_t *out)
{
    ogs_5gs_tai2_list_t tai2;
    ogs_nas_5gs_tracking_area_identity_list_t list;
    ogs_tai_t *tai = NULL;

    if (!area->tai_list || ogs_list_empty(area->tai_list))
        return 0;
    if (ogs_list_count(area->tai_list) > OGS_MAX_NUM_OF_TAI)
        return -1;

    memset(&tai2, 0, sizeof(tai2));
    tai2.type = OGS_TAI2_TYPE;
    ogs_list_for_each(area->tai_list, tai) {
        tai2.tai[tai2.num].plmn_id = tai->plmn_id;
        tai2.tai[tai2.num].tac = ogs_uint24_from_string_hexadecimal(tai->tac ? tai->tac : (char *)"0");
        tai2.num++;
    }
    if (ogs_nas_5gs_tai_list_build(&list, NULL, NULL, &tai2) != OGS_OK)
        return -1;

    out[0] = list.length;
    memcpy(out + 1, list.buffer, list.length);
    return 1 + list.length;
}

/* The NR CGI list: the cells of the area, each the NR Cell ID (36 bits, then
 * 4 spare bits) and the MCC and MNC as in the TMGI. Returns its length, 0
 * without cells, -1 when it does not fit. */
static int encode_nr_cgi_list(const ogs_mbs_service_area_t *area, uint8_t *out)
{
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    uint8_t *p = out + 1;
    int cells = 0;

    if (!area->ncgi_tai_list)
        return 0;

    ogs_list_for_each(area->ncgi_tai_list, ncgi_tai) {
        ogs_ncgi_t *ncgi = NULL;

        ogs_list_for_each(&ncgi_tai->cell_list, ncgi) {
            uint64_t cell_id;
            ogs_nas_plmn_id_t nas_plmn_id;
            int i;

            if (++cells > SMF_MBS_NAS_MAX_NR_CGIS)
                return -1;
            cell_id = (ncgi->nr_cell_id ? ogs_uint64_from_string_hexadecimal(ncgi->nr_cell_id) : 0) << 4;
            for (i = 4; i >= 0; i--) {
                p[i] = (uint8_t)(cell_id & 0xff);
                cell_id >>= 8;
            }
            memcpy(p + 5, ogs_nas_from_plmn_id(&nas_plmn_id, &ncgi->plmn_id), OGS_PLMN_ID_LEN);
            p += SMF_MBS_NAS_NR_CGI_LEN;
        }
    }
    if (!cells)
        return 0;

    out[0] = (uint8_t)(cells * SMF_MBS_NAS_NR_CGI_LEN);
    return 1 + cells * SMF_MBS_NAS_NR_CGI_LEN;
}

int smf_mbs_nas_build_received_mbs_container(
        ogs_list_t *list, uint8_t **buffer, uint16_t *length)
{
    smf_mbs_nas_session_info_t *info = NULL;
    uint8_t *buf, *p;
    int count = 0;

    ogs_assert(list);
    ogs_assert(buffer);
    ogs_assert(length);

    *buffer = NULL;
    *length = 0;

    ogs_list_for_each(list, info) {
        if (info->recognized)
            count++;
    }
    if (!count)
        return 0;

    buf = ogs_malloc(count * (SMF_MBS_NAS_RECEIVED_INFO_LEN + SMF_MBS_NAS_MAX_AREA_LEN + SMF_MBS_NAS_MAX_SECURITY_LEN));
    ogs_assert(buf);
    p = buf;

    ogs_list_for_each(list, info) {
        uint8_t decision, cause = 0, *octet_5 = p + 1;

        if (!info->recognized)
            continue;

        if (info->operation == SMF_MBS_NAS_OPERATION_JOIN) {
            if (info->rejection_cause) {
                decision = SMF_MBS_NAS_DECISION_JOIN_REJECTED;
                cause = info->rejection_cause;
            } else if (info->mbs_sess_found) {
                decision = SMF_MBS_NAS_DECISION_JOIN_ACCEPTED;
            } else {
                decision = SMF_MBS_NAS_DECISION_JOIN_REJECTED;
                cause = SMF_MBS_NAS_CAUSE_SESSION_CONTEXT_NOT_FOUND;
            }
        } else {
            decision = SMF_MBS_NAS_DECISION_REMOVE_UE;
            cause = info->rejection_cause;
        }

        /* TS 24.501 V19.8.0 clause 6.3.2.2: the SMF "may include in the
         * Received MBS container IE the MBS service area for each multicast
         * MBS session and include in it the MBS TAI list, the NR CGI list or
         * both, that identify the service area(s) for the local MBS service;" */
        /* no source and destination IP address information with Remove UE
         * (TS 24.501 clause 9.11.4.31, NOTE 1) */
        p = put_received_info(p, decision, cause, &info->tmgi,
                info->has_ssm && decision != SMF_MBS_NAS_DECISION_REMOVE_UE ?
                    &info->ssm : NULL,
                decision == SMF_MBS_NAS_DECISION_JOIN_ACCEPTED || cause == SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA ?
                    info->service_area : NULL, NULL);
        p = put_timer(p, octet_5, info, decision);
        if (decision == SMF_MBS_NAS_DECISION_JOIN_ACCEPTED)
            p = put_security_container(p, octet_5, info->security_context);
    }

    *buffer = buf;
    *length = (uint16_t)(p - buf);

    return count;
}

int smf_mbs_nas_build_service_area_update(const ogs_tmgi_t *tmgi,
        const ogs_mbs_service_area_t *area, uint8_t **buffer, uint16_t *length)
{
    uint8_t *buf, *p;
    bool has_area = false;

    ogs_assert(tmgi);
    ogs_assert(buffer);
    ogs_assert(length);

    *buffer = NULL;
    *length = 0;

    buf = ogs_malloc(SMF_MBS_NAS_RECEIVED_INFO_LEN + SMF_MBS_NAS_MAX_AREA_LEN);
    ogs_assert(buf);
    p = put_received_info(buf, SMF_MBS_NAS_DECISION_SERVICE_AREA_UPDATE, 0,
            tmgi, NULL, area, &has_area);
    if (!has_area) {
        ogs_free(buf);
        return 0;
    }

    *buffer = buf;
    *length = (uint16_t)(p - buf);

    return 1;
}

int smf_mbs_nas_build_security_update(const ogs_tmgi_t *tmgi,
        const OpenAPI_mbs_security_context_t *context, uint8_t **buffer, uint16_t *length)
{
    uint8_t *buf, *p, *end;

    ogs_assert(tmgi);
    ogs_assert(buffer);
    ogs_assert(length);

    *buffer = NULL;
    *length = 0;

    buf = ogs_malloc(SMF_MBS_NAS_RECEIVED_INFO_LEN + SMF_MBS_NAS_MAX_SECURITY_LEN);
    ogs_assert(buf);
    p = put_received_info(buf, SMF_MBS_NAS_DECISION_SECURITY_UPDATE, 0, tmgi, NULL, NULL, NULL);
    end = put_security_container(p, buf + 1, context);
    if (end == p) {
        ogs_free(buf);
        return 0;
    }

    *buffer = buf;
    *length = (uint16_t)(end - buf);

    return 1;
}

/* One Received MBS information at p, with the SSM if one is given and the
 * MBS service area if one is given and fits (*has_area, when not NULL, says
 * whether it did); returns where it ends. */
static uint8_t *put_received_info(uint8_t *p, uint8_t decision, uint8_t cause,
        const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        const ogs_mbs_service_area_t *service_area, bool *has_area)
{
    uint8_t area[SMF_MBS_NAS_MAX_AREA_LEN];
    ogs_nas_plmn_id_t nas_plmn_id;
    uint8_t msai = 0;
    int area_len = encode_service_area(service_area, area, &msai);

    if (has_area)
        *has_area = msai != 0;

    /* Octet 4: Rejection cause (bits 6 to 8), MSAI (bits 4 and 5), MBS
     * decision (bits 1 to 3). Octet 5: IPAE and IPAT for an SSM entry; MTI
     * and MSCI 0. */
    *p++ = (uint8_t)((cause << 5) | (msai << 3) | decision);
    *p++ = !ssm ? 0 : ssm->src_ip_addr.ipv6 ?
        (SMF_MBS_NAS_IPAE | SMF_MBS_NAS_IPAT_IPV6) : SMF_MBS_NAS_IPAE;
    /* The TMGI from octet 2 of TS 24.008 figure 10.5.154, with the PLMN. */
    *p++ = SMF_MBS_NAS_TMGI_CONTENT_LEN_WITH_PLMN;
    ogs_ascii_to_hex(tmgi->mbs_service_id,
            (int)strlen(tmgi->mbs_service_id), p, 3);
    p += 3;
    ogs_nas_from_plmn_id(&nas_plmn_id, &tmgi->plmn_id);
    memcpy(p, &nas_plmn_id, OGS_PLMN_ID_LEN);
    p += OGS_PLMN_ID_LEN;
    if (ssm) {
        /* TS 24.501 clause 9.11.4.31: copied from the Requested MBS container */
        p = put_ip(p, &ssm->src_ip_addr);
        p = put_ip(p, &ssm->dest_ip_addr);
    }
    memcpy(p, area, area_len);
    p += area_len;

    return p;
}

/* The MBS timers field, and its indication in octet 5 */
static uint8_t *put_timer(uint8_t *p, uint8_t *octet_5, const smf_mbs_nas_session_info_t *info, uint8_t decision)
{
    if (decision == SMF_MBS_NAS_DECISION_JOIN_ACCEPTED && info->start_time) {
        struct tm tm;

        /* TS 24.501 V19.8.0 clause 9.11.4.31: “The MBS start time is coded as described in clause 10.5.3.9 in 3GPP TS 24.008 [12] starting from octet 2 till octet 7.” */
        ogs_gmtime(ogs_time_sec(info->start_time), &tm);
        *octet_5 |= SMF_MBS_NAS_MTI_START_TIME;
        *p++ = OGS_NAS_TIME_TO_BCD(tm.tm_year % 100);
        *p++ = OGS_NAS_TIME_TO_BCD(tm.tm_mon + 1);
        *p++ = OGS_NAS_TIME_TO_BCD(tm.tm_mday);
        *p++ = OGS_NAS_TIME_TO_BCD(tm.tm_hour);
        *p++ = OGS_NAS_TIME_TO_BCD(tm.tm_min);
        *p++ = OGS_NAS_TIME_TO_BCD(tm.tm_sec);
    } else if (decision == SMF_MBS_NAS_DECISION_JOIN_REJECTED &&
            info->rejection_cause == SMF_MBS_NAS_CAUSE_NOT_STARTED && info->back_off) {
        *octet_5 |= SMF_MBS_NAS_MTI_BACK_OFF;
        *p++ = gprs_timer_3_of(info->back_off);
    }
    return p;
}

/* TS 24.501 V19.8.0 clause 9.11.4.31: “The MBS back-off timer is coded as octet 3 described in clause 10.5.7.4a in 3GPP TS 24.008 [12].”
 * The least value that is not under seconds; the greatest one, 310 hours, when it does not fit. The multiples of 320 hours are not for
 * this timer: TS 24.008 V19.5.0 clause 10.5.7.4: “This timer value unit is only applicable to the T3312 extended value IE, the T3412 extended value IE (see 3GPP TS 24.301 [120]) and the T3512 value IE (see 3GPP TS 24.501 [167]).” */
static uint8_t gprs_timer_3_of(uint32_t seconds)
{
    static const struct {
        uint8_t unit;
        uint32_t seconds;
    } units[] = {
        { OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_2_SS, 2 },
        { OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_30_SS, 30 },
        { OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_1_MM, 60 },
        { OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_10_MM, 10 * 60 },
        { OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_1_HH, 3600 },
        { OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_10_HH, 10 * 3600 },
    };
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(units); i++)
        if (seconds <= 31 * units[i].seconds)
            return (uint8_t)(units[i].unit << 5 | (seconds + units[i].seconds - 1) / units[i].seconds);
    return OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_10_HH << 5 | 31;
}

static bool put_key_octets(uint8_t *p, const char *base64, int len)
{
    /* OGS_ERROR when it does not fit */
    return base64 && ogs_base64_decode_to_buffer(p, len, base64) == len;
}

/* The MBS security container of \p context, if any, and its indication in octet 5. TS 24.501 V19.8.0 clause 9.11.4.31 has the
 * length of each field, and TS 29.571 V19.8.0 clause 5.9.4.13 the same ones in base64. The keys are never written to a log.
 *
 * [Not implemented] Jaime (UPV): the MTK ID and the Encrypted MTK.
 *
 * TS 24.501 V19.8.0 clause 9.11.4.31: “The Encrypted MTK is 16 bytes long and contains the encrypted version of MTK using MSK as defined in 3GPP TS 33.246 [57].”
 * TS 33.246 encrypts it only inside a MIKEY message, with a RAND and a time stamp that this IE lacks. The UE gets it from the
 * MBSTF:
 * TS 33.501 V19.7.0 clause W.4.1.2: “When the MBSTF generates a new MTK, the MBSTF shall multicast the MTK and its key ID after protecting it using the MSK as specified in TS 33.246 [102].” */
static uint8_t *put_security_container(uint8_t *p, uint8_t *octet_5, const OpenAPI_mbs_security_context_t *context)
{
    OpenAPI_lnode_t *node = NULL;
    uint8_t *number = p, *set = p + 1;

    if (!context)
        return p;
    *number = 0;
    OpenAPI_list_for_each(context->key_list, node) {
        const OpenAPI_map_t *map = node->data;
        const OpenAPI_mbs_key_info_t *info = map ? map->value : NULL;

        if (*number == SMF_MBS_NAS_MAX_KEYS_SETS) {
            ogs_warn("Received MBS container: no more than %d MBS security keys sets", SMF_MBS_NAS_MAX_KEYS_SETS);
            break;
        }
        if (!info || !put_key_octets(set + 1, info->key_domain_id, SMF_MBS_NAS_KEY_DOMAIN_ID_LEN) ||
                !put_key_octets(set + 1 + SMF_MBS_NAS_KEY_DOMAIN_ID_LEN, info->msk_id, SMF_MBS_NAS_MSK_ID_LEN) ||
                !put_key_octets(set + 1 + SMF_MBS_NAS_KEY_DOMAIN_ID_LEN + SMF_MBS_NAS_MSK_ID_LEN, info->msk,
                    SMF_MBS_NAS_MSK_LEN)) {
            ogs_error("Received MBS container: an MBS security keys set is not complete, left out");
            continue;
        }
        *set = 0;
        set += SMF_MBS_NAS_KEYS_SET_LEN;
        (*number)++;
    }
    if (!*number)
        return p;
    *octet_5 |= SMF_MBS_NAS_MSCI;
    return set;
}

static uint8_t *put_ip(uint8_t *p, const ogs_ip_t *ip)
{
    if (ip->ipv6) {
        memcpy(p, ip->addr6, OGS_IPV6_LEN);
        return p + OGS_IPV6_LEN;
    }
    memcpy(p, &ip->addr, OGS_IPV4_LEN);
    return p + OGS_IPV4_LEN;
}

void smf_mbs_nas_session_info_set_tmgi(smf_mbs_nas_session_info_t *info,
        const ogs_tmgi_t *tmgi)
{
    ogs_assert(info);
    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    info->tmgi.plmn_id = tmgi->plmn_id;
    info->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ogs_assert(info->tmgi.mbs_service_id);
    info->recognized = true;
}

void smf_mbs_nas_session_info_free(smf_mbs_nas_session_info_t *info)
{
    ogs_assert(info);

    if (info->tmgi.mbs_service_id)
        ogs_free(info->tmgi.mbs_service_id);
    ogs_free(info);
}

void smf_mbs_nas_session_info_list_free(ogs_list_t *list)
{
    smf_mbs_nas_session_info_t *info = NULL, *next = NULL;

    if (!list) return;

    ogs_list_for_each_safe(list, next, info) {
        ogs_list_remove(list, info);
        smf_mbs_nas_session_info_free(info);
    }
}
