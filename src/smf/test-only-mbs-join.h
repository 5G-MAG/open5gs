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

#ifndef SMF_TEST_ONLY_MBS_JOIN_H
#define SMF_TEST_ONLY_MBS_JOIN_H

/* TEST-ONLY, NON-STANDARD BRIDGE. NOT part of any 3GPP-defined mechanism. MUST NOT be used outside test/development.
 *
 * Stands in for the join request of a UE (TS 23.247 clause 7.2.1.3 step 1) when there is no UE that sends it: a PDU
 * session joins the MBS session of the TMGI of the configuration (smf.test_only_mbs_join.tmgi) once it is established.
 * What follows the join is what follows a real one: the authorization with the subscription data of the UDM, the
 * joined UE in the MBS session and the N2 SM information to the NG-RAN. Off unless it is configured. */

#include "context.h"
#include "mbs-nas.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The join of the MBS session \p mbs_sess (NULL: none has the TMGI): the N2 SM information that tells the NG-RAN of it, that
 * the caller owns, or NULL if there is no MBS session or the subscription of the UE does not authorize it. Unlike a real join,
 * it does not look at the service type of the MBS session, at its service area nor at a release under way. */
ogs_pkbuf_t *test_only_mbs_join_decide(
        smf_sess_t *sess, smf_ue_t *smf_ue,
        ogs_tmgi_t *tmgi, smf_mbs_sess_t *mbs_sess);

/* Joins the PDU session to the MBS session of smf.test_only_mbs_join.tmgi and tells the NG-RAN; nothing without that key.
 * Once per PDU session, when it is established (smf_sess_t.test_only_mbs_join_fired) */
void test_only_mbs_join_trigger(smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_TEST_ONLY_MBS_JOIN_H */
