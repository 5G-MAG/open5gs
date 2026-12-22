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

#ifndef BSF_MBS_BINDING_H
#define BSF_MBS_BINDING_H

#include "ogs-core.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The PCF for an MBS Session bindings of the Nbsf_Management service (TS 29.521 V19.7.0 clauses 4.2.2.4 to 4.2.5.4 and
 * 5.3.9, 5.3.10). The functions take their input as arguments and answer with a bsf_mbs_answer_t, so that they run
 * without a peer; src/bsf/nbsf-mbs-handler.c puts them on the SBI.
 */

/* The Nbsf_Management features that the BSF supports for the MBS session bindings: none */
#define BSF_MBS_FEATURES_SUPPORTED  0

typedef struct bsf_mbs_binding_s {
    ogs_lnode_t node;
    char *id;                                   /* the bindingId of the Individual PCF for an MBS Session Binding */
    OpenAPI_pcf_mbs_binding_t *binding;         /* what the PCF registered (recoveryTime is kept, never answered) */
} bsf_mbs_binding_t;

typedef struct bsf_mbs_answer_s {
    int status;                                 /* HTTP status code of the response */
    const char *cause;                          /* ProblemDetails "cause"; NULL on success */
    const char *title;
    bsf_mbs_binding_t *binding;                 /* the resource the answer is about (do not free) */
    OpenAPI_pcf_mbs_binding_t *data;            /* PcfMbsBinding of a 201 or 200 answer; the caller frees it */
    OpenAPI_list_t *list;                       /* the array of PcfMbsBinding of a discovery; the caller frees it */
    cJSON *existing;                            /* MbsBindingResp members of a 403 answer; the caller frees it */
} bsf_mbs_answer_t;

void bsf_mbs_binding_init(void);
void bsf_mbs_binding_final(void);

bsf_mbs_binding_t *bsf_mbs_binding_find(const char *id);

/* The service operations of TS 29.521 clauses 4.2.2.4 (Register: 201, or 403 for an existing binding of the session),
 * 4.2.3.4 (Deregister: 204), 4.2.4.4 (Discovery: 200 with an array of at most one binding) and 4.2.5.4 (Update: 200) */
void bsf_mbs_binding_register(const OpenAPI_pcf_mbs_binding_t *request, bsf_mbs_answer_t *answer);
void bsf_mbs_binding_deregister(const char *id, bsf_mbs_answer_t *answer);
void bsf_mbs_binding_discover(const char *mbs_session_id, const char *supp_feat, bsf_mbs_answer_t *answer);
void bsf_mbs_binding_update(const char *id, const OpenAPI_pcf_mbs_binding_patch_t *request, bsf_mbs_answer_t *answer);

void bsf_mbs_answer_clear(bsf_mbs_answer_t *answer);

#ifdef __cplusplus
}
#endif

#endif /* BSF_MBS_BINDING_H */
