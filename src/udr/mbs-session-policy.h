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

#ifndef UDR_MBS_SESSION_POLICY_H
#define UDR_MBS_SESSION_POLICY_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS Session Policy Control Data that the UDR holds for an MBS session (TS 29.519 V19.9.0 clauses 5.2.16 and
 * 5.4.2.31). The operator provisions it in the udr.mbsSessionPolicy section of udr.yaml (see configs/open5gs/udr.yaml.in),
 * since the specification defines the retrieval only. The functions take their input as arguments and answer with a
 * udr_mbs_answer_t, so that they run without a peer; src/udr/nudr-handler.c puts them on the SBI.
 */

/* The optional features of the Nudr_DataRepository policy data that the UDR supports for this data: none */
#define UDR_MBS_FEATURES_SUPPORTED  0

typedef struct udr_mbs_answer_s {
    int status;                                 /* HTTP status code of the response */
    const char *title;                          /* the problem title of an error status */
    const char *cause;                          /* the problem cause of an error status, or NULL */
    OpenAPI_mbs_sess_pol_ctrl_data_t *data;     /* MbsSessPolCtrlData of a 200 answer; the caller frees it */
} udr_mbs_answer_t;

int udr_mbs_sess_pol_parse_config(ogs_yaml_iter_t *parent);     /* the udr.mbsSessionPolicy section */
void udr_mbs_sess_pol_init(void);
void udr_mbs_sess_pol_final(void);

/* The retrieval of the MBS Session Policy Control Data of a polSessionId (the MbsSessPolDataId as JSON): 200 with the data,
 * 404 when the UDR holds none for the identifier, 400 when the identifier is no MbsSessPolDataId */
void udr_mbs_sess_pol_get(const char *pol_session_id, const char *supp_feat, udr_mbs_answer_t *answer);
void udr_mbs_answer_clear(udr_mbs_answer_t *answer);

#ifdef __cplusplus
}
#endif

#endif /* UDR_MBS_SESSION_POLICY_H */
