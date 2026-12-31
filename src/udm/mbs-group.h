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

#ifndef UDM_MBS_GROUP_H
#define UDM_MBS_GROUP_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The 5G MBS Group provisioning of the Nudm_ParameterProvision service (TS 29.503 clauses 5.6.2.2.6, 5.6.2.3.4, 5.6.2.4.4 and
 * 5.6.2.5.4, resource .../nudm-pp/v1/mbs-group-membership/{extGroupId}, clause 6.5.3.5): the checks of the request, the request
 * that the UDM sends to the UDR (the group-data resources of src/udr/mbs-group.c) and the answer that it gives from the answer of
 * the UDR. The functions take strings and give strings, so that they run without a peer; src/udm/mbs-group-handler.c puts them on
 * the SBI.
 */

typedef struct udm_mbs_group_config_s {
    /* The PLMN of the Internal Group IDs that the UDM assigns (TS 23.003 clause 19.9); none: no multicast MBS group is created */
    char mcc[4];
    char mnc[4];
    /* The Group Service Identifier of the Internal Group IDs: an operator specific value (TS 29.571 clause 5.3.3.1), default 1001 */
    uint32_t group_service_id;
    /* The AFs allowed to provision groups (assumption A-AF); none listed: the AF authorization is not required */
    char **allowed_af;
    int num_of_allowed_af;
} udm_mbs_group_config_t;

#define UDM_MBS_GROUP_DEFAULT_SERVICE_ID 1001

/* The configuration of the UDM ("udm: mbs_group:" with plmn_id: {mcc, mnc}, group_service_id and allowed_af) */
udm_mbs_group_config_t *udm_mbs_group_config(void);
int udm_mbs_group_config_parse(ogs_yaml_iter_t *mbs_group_iter);
void udm_mbs_group_config_clear(udm_mbs_group_config_t *config);

typedef struct udm_mbs_group_nudr_request_s {
    const char *method;                 /* PUT, PATCH, DELETE or GET */
    const char *content_type;           /* of content, or NULL */
    char *content;                      /* the body, or NULL; the caller frees it with udm_mbs_group_nudr_request_clear() */
} udm_mbs_group_nudr_request_t;

typedef struct udm_mbs_group_answer_s {
    int status;                         /* HTTP status code of the response to the NF service consumer */
    const char *title;                  /* the problem title of an error status */
    const char *cause;                  /* the problem cause of an error status, or NULL */
    char *invalid_param;                /* the JSON pointer of the attribute that cannot be modified, or NULL */
    char *content;                      /* JSON of a 200 answer */
} udm_mbs_group_answer_t;

void udm_mbs_group_nudr_request_clear(udm_mbs_group_nudr_request_t *request);
void udm_mbs_group_answer_clear(udm_mbs_group_answer_t *answer);

/* The ExtGroupId and GroupId patterns of TS 29.571 */
bool udm_mbs_group_ext_group_id_is_valid(const char *ext_group_id);
bool udm_mbs_group_internal_group_id_is_valid(const char *internal_group_id);

/* The Internal Group ID of a new multicast MBS group: Group Service Identifier, MCC, MNC and a random Local Group Id; NULL when no PLMN is configured */
char *udm_mbs_group_internal_group_id_new(const udm_mbs_group_config_t *config);

/* Whether the AF may provision groups: true without an AF ID (the check is skipped) and when none is listed (not required) */
bool udm_mbs_group_af_is_allowed(const udm_mbs_group_config_t *config, const char *af_id);

/*
 * The request of the NF service consumer (method, extGroupId, content type and body, the af-id query parameter of a DELETE): true
 * when it goes on to the UDR (nudr is filled), false when answer is the response to give at once.
 */
bool udm_mbs_group_pp_request(const udm_mbs_group_config_t *config, const char *method, const char *ext_group_id,
        const char *content_type, const char *body, const char *af_id, udm_mbs_group_nudr_request_t *nudr,
        udm_mbs_group_answer_t *answer);

/* The response to the NF service consumer from the status and the body of the response of the UDR to the request of method */
void udm_mbs_group_pp_response(const char *method, int nudr_status, const char *nudr_content, udm_mbs_group_answer_t *answer);

/* The ProblemDetails of an error answer in JSON (to be freed by the caller) */
char *udm_mbs_group_problem_json(const ogs_sbi_message_t *message, const udm_mbs_group_answer_t *answer);

/*
 * The SBI side (src/udm/mbs-group-handler.c): a request of the NF service consumer to the UDM is held in a context while the UDM
 * asks the UDR, and the answer of the UDR is relayed to the stream of the request.
 */
typedef struct udm_mbs_group_s {
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;
    char *ext_group_id;
    char *method;                       /* of the request of the NF service consumer */
    udm_mbs_group_nudr_request_t nudr;  /* what goes to the UDR */
    /* the update of pp-data (src/udm/pp-data.c) that this request is a step of, or NULL; pp_action is its next step */
    struct udm_pp_data_plan_s *pp;
    int pp_action;
} udm_mbs_group_t;

void udm_mbs_group_init(void);
void udm_mbs_group_final(void);
udm_mbs_group_t *udm_mbs_group_find_by_id(ogs_pool_id_t id);
bool udm_nudm_pp_handle_mbs_group(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message);
/* The update of the pp-data of a UE or a group (.../nudm-pp/v1/{ueId}/pp-data) */
bool udm_nudm_pp_handle_pp_data(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message);
/*
 * The response of the UDR to a request of the UDM for a group (the resource .../subscription-data/group-data/mbs-group-membership/...)
 * or to a step of the update of pp-data (.../subscription-data/{ueId}/pp-data)
 */
bool udm_nudr_dr_handle_mbs_group_response(ogs_pool_id_t xact_id, ogs_sbi_response_t *response);

#ifdef __cplusplus
}
#endif

#endif /* UDM_MBS_GROUP_H */
