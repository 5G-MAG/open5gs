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

#ifndef NEF_MBSF_H
#define NEF_MBSF_H

#include "northbound.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The APIs MBSUserService and MBSUserDataIngestSession: the NEF has its own
 * identities for the resources of the MBSF, and places instead of tracking
 * areas and cells (TS 29.522 clause 5.26, clause 5.27; TS 29.580).
 */

/* Features of the MBSUserDataIngestSession API (clause 5.27.6) */
#define NEF_INGEST_5MBS2 3
#define NEF_INGEST_ERROR_HANDLING 4
#define NEF_INGEST_PATCH_ENH 5

#define NEF_CALLBACK_INGEST_STATUS "mbs-ingest-status"

void nef_handle_ingest_status(nef_txn_t *txn);

/*
 * The merge patch from one MBSUserDataIngSession to another one, as the MBSF
 * receives it
 */
cJSON *nef_ingest_session_patch(const cJSON *from, const cJSON *to);

#ifdef __cplusplus
}
#endif

#endif /* NEF_MBSF_H */
