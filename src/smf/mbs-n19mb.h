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

#ifndef SMF_MBS_N19MB_H
#define SMF_MBS_N19MB_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The N19mb tunnels of a multicast MBS session, the MB-SMF side: the user plane from the MB-UPF to the UPFs of the PDU sessions
 * that joined the session (5GC Individual MBS traffic delivery). An SMF starts and terminates the MBS data reception with the
 * ContextUpdate service operation of Nmbsmf_MBSSession (TS 29.532 V19.3.0 clause 5.3.2.5.1), giving the DL F-TEID of its UPF
 * when unicast transport is used over N19mb.
 */

/* The configuration smf.mbsN19mbTransport: "multicast" (the default) or "unicast"; false is returned, and the setting left, for any other
 * value. Whether the UPFs of PDU sessions that receive a multicast MBS session individually are to do so over unicast transport. */
bool smf_mbs_n19mb_transport_configure(const char *value);
bool smf_mbs_n19mb_unicast_configured(void);

/* The DL F-TEID of the UPF that the dlTunnelInfo attribute carries: Base64 characters that encode the F-TEID information element
 * from octet 1 (type, length, instance, flags with the Interface Type, TEID, addresses). Returns false when it is not usable,
 * with the reason in *detail (a string constant).
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.6.2.5. */
bool smf_mbs_n19mb_parse_dl_tunnel_info(const char *dl_tunnel_info, ogs_ip_t *addr, uint32_t *teid, const char **detail);

/* The dlTunnelInfo attribute for the DL F-TEID \p addr, \p teid of a UPF (Interface Type N19mb UPF GTP-U); the text is to be freed
 * with ogs_free(), NULL when the address names neither an IPv4 nor an IPv6 address. */
char *smf_mbs_n19mb_build_dl_tunnel_info(const ogs_ip_t *addr, uint32_t teid);

/* The multicast MBS session context starts the data reception of the UPF that gave the DL F-TEID \p addr, \p teid: the MB-UPF is
 * to forward the MBS session data towards it. A UPF that gives its tunnel again keeps it. Returns the number of changes for the
 * MB-UPF recorded in \p changes (smf_mbs_sess_send_tunnel_changes() tells it). */
int smf_mbs_sess_n19mb_start(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *changes);

/* The data reception of the UPF that had the DL F-TEID \p addr, \p teid ends: the MB-UPF is to stop forwarding towards it. A
 * tunnel that is not in the context releases nothing. Returns the number of changes for the MB-UPF recorded in \p changes. */
int smf_mbs_sess_n19mb_terminate(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid,
        smf_mbs_tunnel_changes_t *changes);

/* Starts or terminates the data reception of the UPF with the DL F-TEID \p addr, \p teid and tells the MB-UPF: the ContextUpdate of an SMF
 * as the MB-SMF performs it, which the SMF that is combined with the MB-SMF also calls itself. OGS_ERROR when the MB-UPF could not be told. */
int smf_mbs_sess_n19mb_apply(smf_mbs_sess_t *mbs_sess, bool start, const ogs_ip_t *addr, uint32_t teid);

/* Whether the context of the session holds the N19mb DL tunnel \p addr, \p teid */
bool smf_mbs_sess_n19mb_has(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_N19MB_H */
