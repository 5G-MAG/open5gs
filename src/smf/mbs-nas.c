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

/* The source and the destination address of an SSM entry, from octet 5. Basis: 3GPP TS 24.501 V19.9.0, clause 9.11.4.30. */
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
             * rather than guess (rule 12: a bound needs a source). */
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
             * rather than guess (rule 12: a bound needs a source). */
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

        /* SSM IPv4/IPv6 multicast MBS session ID: the source and the destination address. The entry is recognized once the
         * caller gives it the TMGI of the MBS session of the SSM. */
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
                decode_ssm(buf + 1, type == SMF_MBS_NAS_TYPE_SSM_IPV6, &info->ssm);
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
/* Octet 5 of a Received MBS information: the MBS security container indication (MSCI), bit 4, and the MBS timer indication (MTI),
 * bits 2 and 3, "MBS start time included" being 01 */
#define SMF_MBS_NAS_MSCI                        0x08
#define SMF_MBS_NAS_MTI_START_TIME              0x02
/* the MBS timer indication "MBS back-off timer included" (bits 3 and 2 are 10) */
#define SMF_MBS_NAS_MTI_BACK_OFF                0x04
/* Octet 5: IP address existence (IPAE, bit 1) and IP address type (IPAT, bit 5, 1 for IPv6) */
#define SMF_MBS_NAS_IPAE                        0x01
#define SMF_MBS_NAS_IPAT_IPV6                   0x10
#define SMF_MBS_NAS_CAUSE_SESSION_CONTEXT_NOT_FOUND  0x5

/* MBS service area indication (bits 4 and 5 of octet 4) */
#define SMF_MBS_NAS_MSAI_TAI_LIST       0x1
#define SMF_MBS_NAS_MSAI_NR_CGI_LIST    0x2

/* One Received MBS information of this SMF, in octets: octet 4, octet 5, the
 * length octet of the TMGI, the MBMS Service ID (3) and the MCC and MNC (3).
 * What the entry has besides follows, in this order (TS 24.501 V19.9.0 clause
 * 9.11.4.31): the source and destination IP address of an SSM entry, the MBS
 * service area, the MBS start time and the MBS security container. */
#define SMF_MBS_NAS_RECEIVED_INFO_LEN  (2 + 1 + 3 + OGS_PLMN_ID_LEN)

/* The NR CGI list: its length octet and NR CGIs of 8 octets */
#define SMF_MBS_NAS_NR_CGI_LEN          8
#define SMF_MBS_NAS_MAX_NR_CGIS         (255 / SMF_MBS_NAS_NR_CGI_LEN)
#define SMF_MBS_NAS_MAX_AREA_LEN \
    (1 + OGS_NAS_5GS_MAX_TAI_LIST_LEN + 1 + SMF_MBS_NAS_MAX_NR_CGIS * SMF_MBS_NAS_NR_CGI_LEN)

static uint8_t *put_received_info(uint8_t *p, uint8_t decision, uint8_t cause,
        const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        const ogs_mbs_service_area_t *service_area,
        uint8_t mti, const uint8_t *timer, size_t timer_len,
        const uint8_t *security_container, size_t security_container_len, bool *has_area);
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

static smf_mbs_nas_container_hook_f container_hooks[SMF_MBS_NAS_MAX_CONTAINER_HOOKS];
static int num_of_container_hooks;

void smf_mbs_nas_set_container_hook(smf_mbs_nas_container_hook_f hook)
{
    int i;

    if (!hook)
        return;
    for (i = 0; i < num_of_container_hooks; i++)
        if (container_hooks[i] == hook)
            return;
    if (num_of_container_hooks < SMF_MBS_NAS_MAX_CONTAINER_HOOKS)
        container_hooks[num_of_container_hooks++] = hook;
}

/* An IP address of an SSM entry, as the Requested MBS container gave it */
static uint8_t *put_ip(uint8_t *p, const ogs_ip_t *ip)
{
    if (ip->ipv6) {
        memcpy(p, ip->addr6, OGS_IPV6_LEN);
        return p + OGS_IPV6_LEN;
    }
    memcpy(p, &ip->addr, OGS_IPV4_LEN);
    return p + OGS_IPV4_LEN;
}

int smf_mbs_nas_build_received_mbs_container(
        ogs_list_t *list, uint8_t **buffer, uint16_t *length)
{
    smf_mbs_nas_session_info_t *info = NULL;
    uint8_t *buf, *p;
    int count = 0;
    size_t size = 0;

    ogs_assert(list);
    ogs_assert(buffer);
    ogs_assert(length);

    *buffer = NULL;
    *length = 0;

    {
        int i;

        for (i = 0; i < num_of_container_hooks; i++)
            container_hooks[i](list);
    }

    ogs_list_for_each(list, info) {
        if (info->recognized) {
            count++;
            size += SMF_MBS_NAS_RECEIVED_INFO_LEN + (info->has_start_time ? sizeof(info->start_time) : 0) + sizeof(info->back_off) +
                info->security_container_len + (info->has_ssm ? 2 * OGS_IPV6_LEN : 0) +
                (info->service_area ? SMF_MBS_NAS_MAX_AREA_LEN : 0);
        }
    }
    if (!count)
        return 0;

    buf = ogs_malloc(size);
    ogs_assert(buf);
    p = buf;

    ogs_list_for_each(list, info) {
        uint8_t decision, cause = 0, mti = 0;
        const uint8_t *timer = NULL;
        size_t timer_len = 0;
        bool ssm;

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
        } else if (info->operation == SMF_MBS_NAS_OPERATION_SECURITY_UPDATE) {
            decision = SMF_MBS_NAS_DECISION_SECURITY_UPDATE;
        } else {
            /* The reason of the removal goes with the decision: the leave the UE asked for has none (0), the release of the MBS session
             * has its own. Basis: 3GPP TS 24.501 V19.9.0, clause 6.3.2.2. */
            decision = SMF_MBS_NAS_DECISION_REMOVE_UE;
            cause = info->rejection_cause;
        }

        /* The addresses of an SSM entry go back with the TMGI of its session, with a join, not with a removal.
         * Basis: 3GPP TS 24.501 V19.9.0, clause 6.4.1.3. */
        ssm = info->has_ssm && decision != SMF_MBS_NAS_DECISION_REMOVE_UE;

        /* TS 24.501 V19.8.0 clause 6.3.2.2: the SMF "may include in the Received MBS container IE the MBS service area
         * for each multicast MBS session and include in it the MBS TAI list, the NR CGI list or both, that identify the
         * service area(s) for the local MBS service;" and, for a UE that is removed, "may include the updated MBS service
         * area in each of the Received MBS information, if any". A join that is rejected because the session has not started has the area too. */
        if (decision == SMF_MBS_NAS_DECISION_JOIN_REJECTED && cause == SMF_MBS_NAS_CAUSE_NOT_STARTED && info->has_back_off) {
            /* the MBS back-off timer value of the rejection "multicast MBS session has not started or will not start soon" */
            timer = &info->back_off;
            timer_len = sizeof(info->back_off);
            mti = SMF_MBS_NAS_MTI_BACK_OFF;
        } else if (info->has_start_time) {
            timer = info->start_time;
            timer_len = sizeof(info->start_time);
            mti = SMF_MBS_NAS_MTI_START_TIME;
        }
        p = put_received_info(p, decision, cause, &info->tmgi, ssm ? &info->ssm : NULL,
                (decision == SMF_MBS_NAS_DECISION_JOIN_ACCEPTED || decision == SMF_MBS_NAS_DECISION_REMOVE_UE ||
                    (decision == SMF_MBS_NAS_DECISION_JOIN_REJECTED &&
                     (cause == SMF_MBS_NAS_CAUSE_NOT_STARTED || cause == SMF_MBS_NAS_CAUSE_OUTSIDE_LOCAL_AREA))) ? info->service_area : NULL,
                mti, timer, timer_len, info->security_container, info->security_container_len, NULL);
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
            tmgi, NULL, area, 0, NULL, 0, NULL, 0, &has_area);
    if (!has_area) {
        ogs_free(buf);
        return 0;
    }

    *buffer = buf;
    *length = (uint16_t)(p - buf);

    return 1;
}

/* One Received MBS information at p, with the SSM if one is given, the MBS service area if one is given and fits
 * (*has_area, when not NULL, says whether it did), the MBS timers (the MBS start time or the MBS back-off timer, the MBS timer
 * indication \p mti says which) and the MBS security container if they are given; returns where it ends. */
static uint8_t *put_received_info(uint8_t *p, uint8_t decision, uint8_t cause,
        const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm,
        const ogs_mbs_service_area_t *service_area,
        uint8_t mti, const uint8_t *timer, size_t timer_len,
        const uint8_t *security_container, size_t security_container_len, bool *has_area)
{
    uint8_t area[SMF_MBS_NAS_MAX_AREA_LEN];
    ogs_nas_plmn_id_t nas_plmn_id;
    uint8_t msai = 0;
    int area_len = encode_service_area(service_area, area, &msai);

    if (has_area)
        *has_area = msai != 0;

    /* Octet 4: Rejection cause (bits 6 to 8), MSAI (bits 4 and 5), MBS
     * decision (bits 1 to 3). Octet 5: IPAE and IPAT for an SSM entry, MTI 0 or the start time, MSCI 1 with a
     * MBS security container. */
    *p++ = (uint8_t)((cause << 5) | (msai << 3) | decision);
    *p++ = (timer ? mti : 0) | (security_container_len ? SMF_MBS_NAS_MSCI : 0) |
        (ssm ? (SMF_MBS_NAS_IPAE | (ssm->src_ip_addr.ipv6 ? SMF_MBS_NAS_IPAT_IPV6 : 0)) : 0);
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
    if (timer) {
        memcpy(p, timer, timer_len);
        p += timer_len;
    }
    if (security_container_len) {
        memcpy(p, security_container, security_container_len);
        p += security_container_len;
    }

    return p;
}

void smf_mbs_nas_session_info_remember_nid(smf_mbs_nas_session_info_t *info, const char *nid)
{
    ogs_assert(info);
    ogs_cpystrn(info->nid, nid ? nid : "", sizeof(info->nid));
}

void smf_mbs_nas_session_info_set_tmgi(smf_mbs_nas_session_info_t *info,
        const ogs_tmgi_t *tmgi)
{
    ogs_assert(info);
    ogs_assert(info->has_ssm);
    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    info->tmgi.plmn_id = tmgi->plmn_id;
    info->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ogs_assert(info->tmgi.mbs_service_id);
    info->recognized = true;
}

bool smf_mbs_nas_names_session_to_ngran(ogs_list_t *list)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_list_for_each(list, info) {
        if (info->recognized && info->mbs_sess_found && info->accepted &&
                (info->operation == SMF_MBS_NAS_OPERATION_JOIN || info->operation == SMF_MBS_NAS_OPERATION_LEAVE))
            return true;
    }

    return false;
}

void smf_mbs_nas_session_info_list_free(ogs_list_t *list)
{
    smf_mbs_nas_session_info_t *info = NULL, *next = NULL;

    if (!list) return;

    ogs_list_for_each_safe(list, next, info) {
        ogs_list_remove(list, info);

        if (info->tmgi.mbs_service_id)
            ogs_free(info->tmgi.mbs_service_id);

        if (info->service_area_copy)
            ogs_mbs_service_area_free(info->service_area_copy);

        if (info->security_container) {
            /* the keys do not stay in the freed memory */
            memset(info->security_container, 0, info->security_container_len);
            ogs_free(info->security_container);
        }

        ogs_free(info);
    }
}
