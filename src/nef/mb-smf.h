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

#ifndef NEF_MB_SMF_H
#define NEF_MB_SMF_H

#include "txn.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Features of Nmbsmf_MBSSession (TS 29.532 clause 6.2.8) */
#define NMBSMF_MBSSESSION_MOCNS 1
#define NMBSMF_MBSSESSION_REDCAP 2

/* What the MB-SMF must serve; what is not known is NULL. */
typedef struct nef_mb_smf_criteria_s {
    const cJSON *mbs_session_id;
    const cJSON *area;              /* MbsServiceArea */
    const cJSON *external_area;     /* the one of the AF, if it sent this */
    const cJSON *s_nssai;
    const char *dnn;
    uint64_t features;              /* of Nmbsmf_MBSSession, if possible */
} nef_mb_smf_criteria_t;

/*
 * Calls next with the NF instance in state "mbSmfId", or without it if any
 * MB-SMF is good. If there is none for the area, the AF is told and the
 * transaction ends.
 */
void nef_mb_smf_select(nef_txn_t *txn,
        const nef_mb_smf_criteria_t *criteria, void (*next)(nef_txn_t *txn));

/* For the SCP, that chooses when it discovers for the NEF */
void nef_mb_smf_set_factors(
        const nef_txn_t *txn, ogs_sbi_discovery_option_t *option);

const char *nef_mb_smf_id(const nef_txn_t *txn);

#ifdef __cplusplus
}
#endif

#endif /* NEF_MB_SMF_H */
