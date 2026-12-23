/*
 * 5G-MAG Reference Tools
 * Copyright (C) 2024 iTEAM UPV <borieher@iteam.upv.es>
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

#include "context.h"
#include "n4mb-build.h"
#include "n4mb-ids.h"

/* The MBS Session Identifier of the MBS session as the N4 and N4mb messages carry it (TS 29.244 V19.6.0 clause 8.2.206): the TMGI, the
 * SSM and the NID the session has. False when its NID is not 11 hexadecimal digits. */
bool smf_n4mb_fill_mbs_session_identifier(const smf_mbs_sess_t *mbs_sess, ogs_pfcp_mbs_session_identifier_t *id)
{
    ogs_assert(mbs_sess);
    ogs_assert(id);

    memset(id, 0, sizeof(*id));

    if (mbs_sess->mbs_session_id.is_tmgi) {
        id->tmgif = 1;
        ogs_uint24_t mbs_svc_id = ogs_htobe24(ogs_uint24_from_string_hexadecimal((char *)mbs_sess->mbs_session_id.tmgi->mbs_service_id));
        memcpy(id->tmgi.mbs_service_id, &mbs_svc_id, sizeof(id->tmgi.mbs_service_id));

        /* The PLMN of the TMGI is an ogs_plmn_id_t, whose digit fields are not named as in the figure of TS 24.008: it is converted
         * to the NAS layout, which is that figure's. Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.206. */
        {
            ogs_nas_plmn_id_t nas_plmn_id;
            ogs_nas_from_plmn_id(&nas_plmn_id, &mbs_sess->mbs_session_id.tmgi->plmn_id);
            memcpy(id->tmgi.plmn_id, &nas_plmn_id, sizeof(nas_plmn_id));
        }
    }
    if (mbs_sess->mbs_session_id.is_ssm || mbs_sess->ssm) {
	ogs_ssm_t *ssm = mbs_sess->mbs_session_id.is_ssm?mbs_sess->mbs_session_id.ssm:mbs_sess->ssm;
        id->ssmif = 1;
        // TODO (borieher): Build SSM as MBS Session ID
        if (ssm->dest_ip_addr.ipv4) {
            id->ssm.ip_multicast_distribution_address.address_type = 0; /* IPv4 */
            id->ssm.ip_multicast_distribution_address.address_length =
                    ssm->dest_ip_addr.len;
            id->ssm.ip_multicast_distribution_address.ipv4_addr =
                    ssm->dest_ip_addr.addr;
        } else if (ssm->dest_ip_addr.ipv6) {
            id->ssm.ip_multicast_distribution_address.address_type = 1; /* IPv6 */
            id->ssm.ip_multicast_distribution_address.address_length =
                    ssm->dest_ip_addr.len;
            memcpy(id->ssm.ip_multicast_distribution_address.ipv6_addr, ssm->dest_ip_addr.addr6, sizeof(id->ssm.ip_multicast_distribution_address.ipv6_addr));
        }
	if (ssm->src_ip_addr.ipv4) {
	    id->ssm.ip_source_address.address_type = 0; /* IPv4 */
            id->ssm.ip_source_address.address_length =
                    ssm->src_ip_addr.len;
            id->ssm.ip_source_address.ipv4_addr =
                    ssm->src_ip_addr.addr;
        } else if (ssm->src_ip_addr.ipv6) {
            id->ssm.ip_source_address.address_type = 1; /* IPv6 */
            id->ssm.ip_source_address.address_length =
                    ssm->src_ip_addr.len;
            memcpy(id->ssm.ip_source_address.ipv6_addr, ssm->src_ip_addr.addr6, sizeof(id->ssm.ip_source_address.ipv6_addr));
        }
    }

    if (mbs_sess->mbs_session_id.nid) {
        if (!smf_n4mb_nid_to_octets(mbs_sess->mbs_session_id.nid, id->nid))
            return false;
        id->nidif = 1;
    }

    return true;
}

int smf_n4mb_encode_mbs_session_identifier(const smf_mbs_sess_t *mbs_sess, uint8_t *buf, int size)
{
    ogs_pfcp_mbs_session_identifier_t id;
    ogs_tlv_octet_t octet;

    ogs_assert(buf);

    if (!smf_n4mb_fill_mbs_session_identifier(mbs_sess, &id))
        return -1;
    memset(&octet, 0, sizeof(octet));
    return ogs_pfcp_build_mbs_session_identifier(&octet, &id, buf, size);
}

/* The Multicast Transport Information of the MBS session (TS 29.244 V19.6.0 clause 8.2.207): the LL SSM and the C-TEID that the MB-UPF
 * allocated, which the UPFs and NG-RAN nodes that receive the MBS session data by multicast transport are given. */
void smf_n4mb_fill_multicast_transport_information(const smf_mbs_sess_t *mbs_sess, ogs_pfcp_multicast_transport_information_t *info)
{
    ogs_assert(mbs_sess);
    ogs_assert(info);

    memset(info, 0, sizeof(*info));
    info->c_teid = htobe32(mbs_sess->c_teid);
    if (mbs_sess->ll_ssm.dest_ip_addr.ipv4) {
        info->ip_multicast_distribution_address.address_type = 0;
        info->ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
        info->ip_multicast_distribution_address.ipv4_addr =
                mbs_sess->ll_ssm.dest_ip_addr.addr;
    } else {
        info->ip_multicast_distribution_address.address_type = 1;
        info->ip_multicast_distribution_address.address_length = OGS_IPV6_LEN;
        memcpy(info->ip_multicast_distribution_address.ipv6_addr,
                mbs_sess->ll_ssm.dest_ip_addr.addr6, OGS_IPV6_LEN);
    }
    if (mbs_sess->ll_ssm.src_ip_addr.ipv6) {
        info->ip_source_address.address_type = 1;
        info->ip_source_address.address_length = OGS_IPV6_LEN;
        memcpy(info->ip_source_address.ipv6_addr,
                mbs_sess->ll_ssm.src_ip_addr.addr6, OGS_IPV6_LEN);
    } else {
        info->ip_source_address.address_type = 0;
        info->ip_source_address.address_length = OGS_IPV4_LEN;
        info->ip_source_address.ipv4_addr = mbs_sess->ll_ssm.src_ip_addr.addr;
    }
}

