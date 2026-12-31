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

#ifndef SMF_MBS_SECURITY_H
#define SMF_MBS_SECURITY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The security context of a multicast MBS session: the MSK, the MTK and their identifiers. The MBSF gives it to the MB-SMF with
 * the Create and the Update service operations of Nmbsmf_MBSSession, the MB-SMF reports it with ContextStatusSubscribe and
 * ContextStatusNotify (event SECURITY_INFO), and the SMF gives the keys to the UEs that joined the session in the N1 SM container.
 * The MB-SMF only stores and forwards it; the key strings are never logged.
 */

/* The lengths in bytes the Base64 attributes of MbsKeyInfo encode (TS 29.571 V19.8.0 clause 5.9.4.13) and the longest key of the
 * keyList map (clause 5.9.4.12). */
#define SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN  3
#define SMF_MBS_SECURITY_MSK_ID_LEN         4
#define SMF_MBS_SECURITY_MSK_LEN            16
#define SMF_MBS_SECURITY_MTK_ID_LEN         2
#define SMF_MBS_SECURITY_MTK_LEN            16
#define SMF_MBS_SECURITY_KEY_NAME_MAX       32

/* The octets of one MBS security keys set without the MTK ID and the Encrypted MTK: the flags octet, the key domain ID, the MSK ID and
 * the MSK (TS 24.501 V19.9.0 clause 9.11.4.31, figure 9.11.4.31.11). */
#define SMF_MBS_SECURITY_NAS_KEYS_SET_LEN   (1 + SMF_MBS_SECURITY_KEY_DOMAIN_ID_LEN + SMF_MBS_SECURITY_MSK_ID_LEN + SMF_MBS_SECURITY_MSK_LEN)

/* Whether \p context is a usable MbsSecurityContext of a request: at least one entry, the key of the map no longer than 32
 * characters, keyDomainId, mskID and msk present, the Base64 attributes of the length they encode and an mskLifetime, when there is
 * one, that is a date-time. Returns false, with the reason in *detail (a string constant), when it is not.
 * Basis: 3GPP TS 29.571 V19.8.0, clauses 5.9.4.12 and 5.9.4.13. */
bool smf_mbs_security_context_check(const OpenAPI_mbs_security_context_t *context, const char **detail);

/* A copy of \p context, NULL for none */
OpenAPI_mbs_security_context_t *smf_mbs_security_context_copy(const OpenAPI_mbs_security_context_t *context);

/* Frees \p context after the key strings are overwritten */
void smf_mbs_security_context_free(OpenAPI_mbs_security_context_t *context);

/* Whether the MSK of the two contexts differ (an MSK ID or an MSK that is not in the other one); a context that is NULL has none. */
bool smf_mbs_security_msk_differs(const OpenAPI_mbs_security_context_t *a, const OpenAPI_mbs_security_context_t *b);

/* The multicast MBS session holds \p context as its security context (the one it held is freed after its keys are overwritten);
 * the session takes the ownership. NULL removes it. */
void smf_mbs_sess_set_security_context(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_security_context_t *context);

/* The Create request: the mbsSecurityContext of a multicast MBS session is kept with it; the one of a broadcast MBS session is not
 * (a broadcast MBS session has none). Returns whether the session holds one. */
bool smf_mbs_sess_take_security_context(smf_mbs_sess_t *mbs_sess, OpenAPI_ext_mbs_session_t *ext_session, bool is_multicast);

/* The Received MBS container: the MBS security container (the number of MBS security keys sets and the keys sets) of \p context
 * as the UE receives it in the N1 SM container. Only the MSK is carried; the MTK is not (MTKI 0, no MTK ID, no Encrypted MTK). The
 * buffer is to be freed with ogs_free(); NULL, with *length 0, when the context has no key set to give. */
uint8_t *smf_mbs_security_build_nas_container(const OpenAPI_mbs_security_context_t *context, uint16_t *length);

/* The entries of \p list that accept a join of a multicast MBS session that holds a security context get the MBS security container of
 * it, so that the Received MBS container carries it; one that does not hold a context has none. \p list is a list of
 * smf_mbs_nas_session_info_t. It is the hook of smf_mbs_nas_build_received_mbs_container(), set when a context is first stored. */
void smf_mbs_security_attach_containers(ogs_list_t *list);

/* The PDU SESSION MODIFICATION COMMAND that gives the UE of \p sess the updated security information of the multicast MBS session
 * \p mbs_sess: the Received MBS container with the TMGI and the MBS security container, the decision "MBS security information
 * update". NULL when the session has no TMGI or no security context to give. The PTI is not assigned (a command the network starts). */
ogs_pkbuf_t *smf_mbs_security_build_update_command(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
/* The same command for the session \p tmgi of the security context \p security_context (the one the SMF holds as the consumer of the
 * context of a session of another MB-SMF); NULL when either is NULL, or the context has no key set to give. */
ogs_pkbuf_t *smf_mbs_security_build_update_command_for(smf_sess_t *sess, const ogs_tmgi_t *tmgi,
        const OpenAPI_mbs_security_context_t *security_context);

/* The MSK of the multicast MBS session was updated: every PDU session that joined it gets a PDU Session Modification Command with the
 * Received MBS container of the decision "MBS security information update", the TMGI and the MBS security container. Returns the
 * number of PDU sessions told. */
int smf_mbs_security_send_updates(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SECURITY_H */
