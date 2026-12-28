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

#ifndef SMF_MBS_RETAINED_H
#define SMF_MBS_RETAINED_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The removal of the MBS PCC rules of an MBS session does not fail: the MB-SMF retains the request and does what it asks of the network
 * (the removal of the QoS flows at the MB-UPF) when that is possible. A removal that the MB-UPF refused, or that it did not answer, is
 * kept and sent again after smf.mbsRemovalRetry.delay seconds, up to smf.mbsRemovalRetry.retries times.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1.
 */

/* One removal of QoS flows that an MB-UPF has not accepted yet: the identifiers of the PDRs, FARs and QERs that the N4mb Session
 * Modification asked it to remove, and the PFCP session (the SMF SEID) it is for */
typedef struct smf_mbs_retained_s {
    ogs_lnode_t lnode;
    uint32_t xid;               /* of the PFCP request that carries it; 0 once it is only retained */
    uint64_t local_seid;
    bool retained;
    int refusals;
    smf_mbs_flow_change_t change;   /* only num_removed, removed[] and shared_qer_removed_id are used */
} smf_mbs_retained_t;

/* smf.mbsRemovalRetry: the wait before a retained removal is sent again (seconds) and the times it is, 10 s and 5 by default. False,
 * changing nothing, for a value that is not a positive number. */
bool smf_mbs_retained_configure(int delay_seconds, int retries);

/* The N4mb Session Modification Request \p xid of the PFCP session \p local_seid removes the flows of \p change (nothing is noted for a
 * change that removes none) */
void smf_mbs_retained_sent(smf_mbs_sess_t *mbs_sess, uint32_t xid, uint64_t local_seid, const smf_mbs_flow_change_t *change);

typedef enum {
    SMF_MBS_RETAINED_ACCEPTED,       /* the MB-UPF has removed them */
    SMF_MBS_RETAINED_REFUSED,        /* it refused the request, or did not answer it */
    SMF_MBS_RETAINED_NO_SESSION,     /* it has no such PFCP session: the restoration gives it the state of the MB-SMF */
} smf_mbs_retained_answer_e;

/* The answer to the request \p xid, or its timeout (REFUSED): what it carried is done, retained for a new attempt, or given up */
void smf_mbs_retained_answered(smf_mbs_sess_t *mbs_sess, uint32_t xid, smf_mbs_retained_answer_e answer);

/* The retained removals of the session; smf_mbs_retained_clear() drops those of the PFCP session \p local_seid (0: all of them): the
 * session goes, or the MB-UPF is given the state of the MB-SMF by a restoration */
int smf_mbs_retained_count(const smf_mbs_sess_t *mbs_sess);
void smf_mbs_retained_clear(smf_mbs_sess_t *mbs_sess, uint64_t local_seid);

/* The wait is over: every retained removal is sent again */
void smf_mbs_retained_retry_expired(void);
bool smf_mbs_retained_retry_scheduled(void);
void smf_mbs_retained_final(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_RETAINED_H */
