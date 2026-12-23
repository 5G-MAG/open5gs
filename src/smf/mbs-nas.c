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
 * length octet.
 *
 * Identical wire layout to ogs_ngap_ASN_to_5gs_tmgi() (lib/ngap/conv.c),
 * re-implemented here on a raw uint8_t* so this NAS-layer parser does not
 * depend on any NGAP/ASN.1 type. */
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

    /* BUG FIX (found live, 2026-08-29): hand-packing each nibble here
     * (mcc1<<4|mcc2 etc.) matched ogs_ngap_ASN_to_5gs_tmgi()'s own nibble
     * order exactly, as this function's doc comment above intends -- but
     * that function's packing was itself backwards relative to
     * ogs_plmn_id_t's own bitfield layout (ED2() declarations,
     * lib/proto/types.h), the same layout ogs_nas_to_plmn_id() (a real,
     * working NAS PLMN decoder) already treats as correct. Fixed the same
     * way: memcpy the 3 octets directly onto the packed struct, keeping
     * this function's own doc comment true (still identical wire layout to
     * the now-corrected ogs_ngap_ASN_to_5gs_tmgi()). */
    memcpy(&tmgi->plmn_id, &buf[3], OGS_PLMN_ID_LEN);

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
#define SMF_MBS_NAS_DECISION_JOIN_ACCEPTED      0x2
#define SMF_MBS_NAS_DECISION_JOIN_REJECTED      0x3
#define SMF_MBS_NAS_DECISION_REMOVE_UE          0x4
#define SMF_MBS_NAS_DECISION_SECURITY_UPDATE    0x5
/* Octet 5 of a Received MBS information: the MBS security container indication (MSCI), bit 4, and the MBS timer indication (MTI),
 * bits 2 and 3, "MBS start time included" being 01 */
#define SMF_MBS_NAS_MSCI                        0x08
#define SMF_MBS_NAS_MTI_START_TIME              0x02
/* Octet 5: IP address existence (IPAE, bit 1) and IP address type (IPAT, bit 5, 1 for IPv6) */
#define SMF_MBS_NAS_IPAE                        0x01
#define SMF_MBS_NAS_IPAT_IPV6                   0x10
#define SMF_MBS_NAS_CAUSE_SESSION_CONTEXT_NOT_FOUND  0x5

/* One Received MBS information of this SMF, in octets: octet 4, octet 5, the
 * length octet of the TMGI, the MBMS Service ID (3) and the MCC and MNC (3).
 * No IP address information or MBS service area is included; the MBS start
 * time, when the entry has one, and the MBS security container, when it has
 * one, follow. */
#define SMF_MBS_NAS_RECEIVED_INFO_LEN  (2 + 1 + 3 + OGS_PLMN_ID_LEN)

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
            size += SMF_MBS_NAS_RECEIVED_INFO_LEN + (info->has_start_time ? sizeof(info->start_time) : 0) +
                info->security_container_len + (info->has_ssm ? 2 * OGS_IPV6_LEN : 0);
        }
    }
    if (!count)
        return 0;

    buf = ogs_malloc(size);
    ogs_assert(buf);
    p = buf;

    ogs_list_for_each(list, info) {
        uint8_t decision, cause = 0;
        bool ssm;

        if (!info->recognized)
            continue;

        if (info->operation == SMF_MBS_NAS_OPERATION_JOIN) {
            if (info->mbs_sess_found && !info->rejection_cause) {
                decision = SMF_MBS_NAS_DECISION_JOIN_ACCEPTED;
            } else if (info->mbs_sess_found) {
                decision = SMF_MBS_NAS_DECISION_JOIN_REJECTED;
                cause = info->rejection_cause;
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

        /* Octet 4: Rejection cause (bits 6 to 8), MSAI 0 (bits 4 and 5), MBS
         * decision (bits 1 to 3). Octet 5: IPAE and IPAT for an SSM entry, MTI 0 or the start time, MSCI 1 with a
         * MBS security container. */
        *p++ = (uint8_t)((cause << 5) | decision);
        *p++ = (info->has_start_time ? SMF_MBS_NAS_MTI_START_TIME : 0) | (info->security_container_len ? SMF_MBS_NAS_MSCI : 0) |
            (ssm ? (SMF_MBS_NAS_IPAE | (info->ssm.src_ip_addr.ipv6 ? SMF_MBS_NAS_IPAT_IPV6 : 0)) : 0);
        /* The TMGI from octet 2 of TS 24.008 figure 10.5.154, with the PLMN. */
        *p++ = SMF_MBS_NAS_TMGI_CONTENT_LEN_WITH_PLMN;
        ogs_ascii_to_hex(info->tmgi.mbs_service_id,
                (int)strlen(info->tmgi.mbs_service_id), p, 3);
        p += 3;
        memcpy(p, &info->tmgi.plmn_id, OGS_PLMN_ID_LEN);
        p += OGS_PLMN_ID_LEN;
        if (ssm) {
            p = put_ip(p, &info->ssm.src_ip_addr);
            p = put_ip(p, &info->ssm.dest_ip_addr);
        }
        if (info->has_start_time) {
            memcpy(p, info->start_time, sizeof(info->start_time));
            p += sizeof(info->start_time);
        }
        if (info->security_container_len) {
            memcpy(p, info->security_container, info->security_container_len);
            p += info->security_container_len;
        }
    }

    *buffer = buf;
    *length = (uint16_t)(p - buf);

    return count;
}

void smf_mbs_nas_session_info_set_tmgi(smf_mbs_nas_session_info_t *info, const ogs_tmgi_t *tmgi)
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
        if (info->recognized && info->mbs_sess_found && !info->rejection_cause &&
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

        if (info->recognized && info->tmgi.mbs_service_id)
            ogs_free(info->tmgi.mbs_service_id);

        if (info->security_container) {
            /* the keys do not stay in the freed memory */
            memset(info->security_container, 0, info->security_container_len);
            ogs_free(info->security_container);
        }

        ogs_free(info);
    }
}
