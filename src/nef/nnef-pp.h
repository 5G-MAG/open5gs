/*
 * Copyright (C) 2026 by 5G-MAG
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

#ifndef NEF_NNEF_PP_H
#define NEF_NNEF_PP_H

#include "relay.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS Parameters Provisioning resources of the MBSSession API of the NEF (TS 29.522 V19.7.0 clauses 5.20.2.6 and 5.20.2.7,
 * procedures of clause 4.4.29.4): the NEF keeps the MbsPpData of the AF and provisions it at the UDM with the Nudm_ParameterProvision
 * service API of TS 29.503 V19.7.0: the members of a multicast MBS group at .../nudm-pp/v1/mbs-group-membership/{extGroupId}, the
 * 5MBS Session Authorization Information and the MBS Assistance Information in the PpData of .../nudm-pp/v1/{ueId}/pp-data.
 *
 * The work of one request of the AF is a plan, a JSON text with the steps to take at the UDM one after the other. The functions on
 * strings below make the checks, the plan and each request to the UDM, so that they run without a peer.
 */

/* The kinds of request of the AF the plan is made for */
#define NEF_PP_METHOD_CREATE "POST"
#define NEF_PP_METHOD_REPLACE "PUT"
#define NEF_PP_METHOD_MODIFY "PATCH"
#define NEF_PP_METHOD_DELETE "DELETE"

/*
 * The check of an MbsPpData of the AF (the body of a POST or a PUT, or the representation a PATCH leads to): 0 if it can be served,
 * else the HTTP status of the answer, with the attribute (detail) and the application or protocol cause. \p features are the bits
 * of the features of the API (NEF_SESSION_FEAT_*) that were negotiated with the AF.
 */
int nef_pp_check_data(cJSON *doc, unsigned features, const char **detail, const char **cause);
/* The check of an MbsPpDataPatch of the AF */
int nef_pp_check_patch(cJSON *patch, const char **detail, const char **cause);

/* What the NEF keeps of an MbsPpData: afId, mbsSessAuthData and mbsSessAssistInfo, as JSON text for ogs_free() */
char *nef_pp_stored(cJSON *doc);
/* The stored MbsPpData \p stored_text as the JSON Merge Patch \p patch modifies it, as JSON text; NULL if \p stored_text is not one */
char *nef_pp_apply_patch(const char *stored_text, cJSON *patch);
/* The MbsPpData for the AF from the stored one; its suppFeat is \p features (bits) when the AF named features, else absent */
char *nef_pp_af_data(const char *stored_text, unsigned features, bool af_named);

/*
 * The plan for a request: \p method (NEF_PP_METHOD_*), \p old_text the stored MbsPpData before it (NULL for a creation), \p new_text
 * the one after it (NULL for a deletion), \p members_given whether the request carried the list of the members of the group.
 * JSON text for ogs_free(): {"method", "af", "new", "steps"}. NULL if the arguments make no plan.
 */
char *nef_pp_plan(const char *method, const char *old_text, const char *new_text, bool members_given);
/* The MbsPpData the plan leads to (the one the NEF keeps when it succeeds), as JSON text for ogs_free(); NULL for a deletion */
char *nef_pp_plan_new(const char *plan);
/* The method of the plan (one of NEF_PP_METHOD_*), NULL if \p plan is not one */
const char *nef_pp_plan_method(const char *plan);

typedef enum {
    NEF_PP_DONE = 0,    /* every step is taken */
    NEF_PP_SEND,        /* the request is to be sent to the UDM */
    NEF_PP_FAIL,        /* the answer of the UDM ends the plan in failure */
} nef_pp_action_e;

/* A request to the UDM, the strings are those of ogs_strdup() */
typedef struct nef_pp_request_s {
    char *method;
    char *resource;         /* the first component below the API version: "mbs-group-membership" or the ueId */
    char *res_id;           /* the second: the extGroupId or "pp-data" */
    char *content_type;     /* NULL when there is no body */
    char *body;
    char *af_instance_id;   /* the query parameter of the pp-data resource, NULL if there is none */
} nef_pp_request_t;

void nef_pp_request_clear(nef_pp_request_t *request);

/*
 * The next move of the plan. \p cursor is 0 at the start and is kept by the caller between the calls; \p status is the status of the
 * answer of the UDM to the request sent last (0 at the start). With NEF_PP_SEND the next request is in \p request (to be cleared).
 */
nef_pp_action_e nef_pp_step(const char *plan, unsigned *cursor, int status, nef_pp_request_t *request);

/* The body of the answer to a GET of the collection: the MbsPpData of every provisioning the NEF manages, a JSON array ("[]" for none) */
char *nef_pp_collection(void);

/* The request that the AF made, for the operation on the resource and the answer to the AF */
void nef_pp_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);
/* The answer of the UDM to a request that the plan of \p res asked for */
void nef_pp_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
/* A request of the plan of \p res timed out (no UDM answered it): what the plan left is dropped, the AF is answered by the caller */
void nef_pp_request_timeout(nef_res_t *res);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_PP_H */
