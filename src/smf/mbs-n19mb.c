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

#include "context.h"
#include "mbs-n3mb.h"
#include "mbs-n19mb.h"

/* The F-TEID information element: octets 1 to 4 are Type, Length (two octets) and Spare/Instance, octet 5 the V4 and V6 flags and
 * the Interface Type. Basis: 3GPP TS 29.274 V19.6.0, clause 8.22. */
#define F_TEID_IE_TYPE      87
#define F_TEID_IE_HDR_LEN   4

/* Operator policy (smf.yaml `mbsN19mbTransport`): the UPFs that receive the data of a multicast MBS session for the PDU sessions they
 * serve do so over unicast transport (an N19mb DL tunnel of the UPF), where the default is the multicast transport that the MB-UPF
 * offers. */
static bool n19mb_unicast;

bool smf_mbs_n19mb_transport_configure(const char *value)
{
    if (!value)
        return false;
    if (!strcmp(value, "unicast"))
        n19mb_unicast = true;
    else if (!strcmp(value, "multicast"))
        n19mb_unicast = false;
    else
        return false;
    return true;
}

bool smf_mbs_n19mb_unicast_configured(void)
{
    return n19mb_unicast;
}

bool smf_mbs_n19mb_parse_dl_tunnel_info(const char *dl_tunnel_info, ogs_ip_t *addr, uint32_t *teid, const char **detail)
{
    uint8_t *octets = NULL;
    int size, length, offset;
    bool v4, v6;

    ogs_assert(addr);
    ogs_assert(teid);
    ogs_assert(detail);

    memset(addr, 0, sizeof(*addr));
    *teid = 0;

    if (!dl_tunnel_info || !*dl_tunnel_info) {
        *detail = "the dlTunnelInfo attribute is empty";
        return false;
    }
    size = ogs_base64_decoded_size(dl_tunnel_info);
    if (size <= 0) {
        *detail = "the dlTunnelInfo attribute is not Base64 characters";
        return false;
    }
    octets = ogs_calloc(1, size);
    ogs_assert(octets);
    size = ogs_base64_decode_to_buffer(octets, size, dl_tunnel_info);
    if (size < F_TEID_IE_HDR_LEN + OGS_GTP2_F_TEID_HDR_LEN) {
        *detail = "the dlTunnelInfo attribute is shorter than an F-TEID";
        goto error;
    }

    if (octets[0] != F_TEID_IE_TYPE) {
        *detail = "the dlTunnelInfo attribute is not an F-TEID information element (Type 87)";
        goto error;
    }
    length = (octets[1] << 8) | octets[2];
    if (length != size - F_TEID_IE_HDR_LEN) {
        *detail = "the length of the F-TEID in the dlTunnelInfo attribute is not that of its octets";
        goto error;
    }

    /* An F-TEID of any other interface is not the tunnel of an N19mb reception that the SMF names.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.5. */
    if ((octets[4] & 0x3f) != OGS_GTP2_F_TEID_N19MB_UPF_GTP_U) {
        *detail = "the Interface Type of the F-TEID in the dlTunnelInfo attribute is not N19mb UPF GTP-U";
        goto error;
    }
    v4 = (octets[4] & 0x80) != 0;
    v6 = (octets[4] & 0x40) != 0;
    /* A tunnel without an address has no endpoint to forward to. Basis: 3GPP TS 29.274 V19.6.0, clause 8.22. */
    if (!v4 && !v6) {
        *detail = "the F-TEID in the dlTunnelInfo attribute has neither an IPv4 nor an IPv6 address";
        goto error;
    }
    if (size != F_TEID_IE_HDR_LEN + OGS_GTP2_F_TEID_HDR_LEN + (v4 ? OGS_IPV4_LEN : 0) + (v6 ? OGS_IPV6_LEN : 0)) {
        *detail = "the F-TEID in the dlTunnelInfo attribute does not have the addresses its flags say";
        goto error;
    }

    *teid = ((uint32_t)octets[5] << 24) | ((uint32_t)octets[6] << 16) | ((uint32_t)octets[7] << 8) | octets[8];
    offset = F_TEID_IE_HDR_LEN + OGS_GTP2_F_TEID_HDR_LEN;
    if (v4) {
        memcpy(&addr->addr, octets + offset, OGS_IPV4_LEN);
        addr->ipv4 = 1;
        offset += OGS_IPV4_LEN;
    }
    if (v6) {
        memcpy(addr->addr6, octets + offset, OGS_IPV6_LEN);
        addr->ipv6 = 1;
    }
    addr->len = (v4 && v6) ? OGS_IPV4V6_LEN : (v4 ? OGS_IPV4_LEN : OGS_IPV6_LEN);

    ogs_free(octets);
    return true;

error:
    ogs_free(octets);
    return false;
}

char *smf_mbs_n19mb_build_dl_tunnel_info(const ogs_ip_t *addr, uint32_t teid)
{
    uint8_t octets[F_TEID_IE_HDR_LEN + OGS_GTP2_F_TEID_HDR_LEN + OGS_IPV4V6_LEN];
    int size = F_TEID_IE_HDR_LEN + OGS_GTP2_F_TEID_HDR_LEN, length, text_size;
    char *text = NULL;

    ogs_assert(addr);

    if (!addr->ipv4 && !addr->ipv6)
        return NULL;

    memset(octets, 0, sizeof(octets));
    octets[0] = F_TEID_IE_TYPE;
    octets[4] = (addr->ipv4 ? 0x80 : 0) | (addr->ipv6 ? 0x40 : 0) | OGS_GTP2_F_TEID_N19MB_UPF_GTP_U;
    octets[5] = teid >> 24;
    octets[6] = teid >> 16;
    octets[7] = teid >> 8;
    octets[8] = teid;
    if (addr->ipv4) {
        memcpy(octets + size, &addr->addr, OGS_IPV4_LEN);
        size += OGS_IPV4_LEN;
    }
    if (addr->ipv6) {
        memcpy(octets + size, addr->addr6, OGS_IPV6_LEN);
        size += OGS_IPV6_LEN;
    }
    length = size - F_TEID_IE_HDR_LEN;
    octets[1] = length >> 8;
    octets[2] = length;

    text_size = ogs_base64_encoded_size(size);
    text = ogs_calloc(1, text_size);
    ogs_assert(text);
    ogs_assert(ogs_base64_encode_from_buffer(text, text_size, octets, size) > 0);
    return text;
}

/* What the tunnel is called in the list of the DL tunnels of the session; the prefix keeps the names apart from the NG-RAN nodes',
 * which the Global RAN Node ID names. */
static void tunnel_key(char *key, size_t size, const ogs_ip_t *addr, uint32_t teid)
{
    char text[INET6_ADDRSTRLEN] = "";

    if (addr->ipv4)
        inet_ntop(AF_INET, &addr->addr, text, sizeof(text));
    else if (addr->ipv6)
        inet_ntop(AF_INET6, addr->addr6, text, sizeof(text));
    ogs_snprintf(key, size, "N19mb:%s:%08x", text, teid);
}

int smf_mbs_sess_n19mb_start(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *changes)
{
    char key[INET6_ADDRSTRLEN + 24];

    ogs_assert(mbs_sess);
    ogs_assert(addr);
    ogs_assert(changes);

    /* The MB-UPF is to transmit the multicast MBS session data towards the UPF, to the tunnel that the UPF gave.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3. */
    tunnel_key(key, sizeof(key), addr, teid);
    return smf_mbs_sess_take_shared_ngu_tunnel(mbs_sess, key, addr, teid, changes);
}

int smf_mbs_sess_n19mb_terminate(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *changes)
{
    char key[INET6_ADDRSTRLEN + 24];

    ogs_assert(mbs_sess);
    ogs_assert(addr);
    ogs_assert(changes);

    tunnel_key(key, sizeof(key), addr, teid);
    return smf_mbs_sess_release_shared_ngu_tunnel(mbs_sess, key, changes);
}

int smf_mbs_sess_n19mb_apply(smf_mbs_sess_t *mbs_sess, bool start, const ogs_ip_t *addr, uint32_t teid)
{
    smf_mbs_tunnel_changes_t changes;

    ogs_assert(mbs_sess);
    ogs_assert(addr);

    memset(&changes, 0, sizeof(changes));
    if (start)
        smf_mbs_sess_n19mb_start(mbs_sess, addr, teid, &changes);
    else
        smf_mbs_sess_n19mb_terminate(mbs_sess, addr, teid, &changes);
    if (changes.count && smf_mbs_sess_send_tunnel_changes(mbs_sess, &changes) != 0) {
        ogs_error("the MB-UPF could not be told of every N19mb tunnel change of mbsSessionRef[%s]", mbs_sess->mbs_session_ref);
        return OGS_ERROR;
    }
    return OGS_OK;
}

bool smf_mbs_sess_n19mb_has(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid)
{
    char key[INET6_ADDRSTRLEN + 24];

    ogs_assert(mbs_sess);
    ogs_assert(addr);

    tunnel_key(key, sizeof(key), addr, teid);
    return smf_mbs_sess_dl_tunnel_find(mbs_sess, key) != NULL;
}
