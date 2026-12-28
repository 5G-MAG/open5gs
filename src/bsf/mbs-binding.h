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
    char *location;                             /* the URI of the request at the alternative BSF instance, for a 307 or 308 answer; the caller frees it */
    char *target_nf_id;                         /* "nfinst=" and the instance ID of that BSF, when configured; the caller frees it */
    char retry_after[16];                       /* the Retry-After header of a 429 or 503 answer, in seconds; empty when there is none */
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

/* The load and availability of the BSF for the requests of the pcf-mbs-bindings resources, the answers that TS 29.500 V19.7.1 table
 * 5.2.7.1-1 makes mandatory for every method: 500 with NF_FAILOVER or NF_SERVICE_FAILOVER for what bsf.mbsBinding.unavailable puts out of
 * service ("nf", or the service nbsf-management), 503 NF_SERVICE_CONGESTION with Retry-After for more requests than
 * bsf.mbsBinding.overload allows in its window, 429 NF_SERVICE_CONGESTION_RISK with Retry-After for more than bsf.mbsBinding.rateLimit
 * allows. All three are off unless configured. bsf_mbs_binding_check_load() fills \p answer with the refusal and returns true, or
 * leaves it empty and counts the request. The configure functions return false, changing nothing, for a value that is not acceptable. */
bool bsf_mbs_binding_configure_rate_limit(int requests, int seconds);
bool bsf_mbs_binding_configure_overload(int requests, int seconds);
bool bsf_mbs_binding_configure_unavailable(const char *value);
void bsf_mbs_binding_load_reset(void);
bool bsf_mbs_binding_check_load(int64_t now, bsf_mbs_answer_t *answer);

/* The alternative BSF instance (bsf.mbsBinding.alternative): the Discovery of a session that has no binding here and the
 * Deregister of a binding that is not here are answered with a redirect to it, 307 Temporary Redirect or, when \p permanent, 308
 * Permanent Redirect (TS 29.521 V19.7.0 tables 5.3.9.3.2-3 and 5.3.10.3.2-3). A NULL \p api_root takes it away. Returns false,
 * changing nothing, when \p api_root is not an HTTP or HTTPS URI or \p nf_instance_id is not a UUID. */
bool bsf_mbs_binding_set_alternative(const char *api_root, const char *nf_instance_id, bool permanent);
/* The bsf.mbsBinding section of the configuration */
int bsf_mbs_binding_parse_config(ogs_yaml_iter_t *parent);

#ifdef __cplusplus
}
#endif

#endif /* BSF_MBS_BINDING_H */
