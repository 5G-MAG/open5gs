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

#ifndef UDM_PP_DATA_H
#define UDM_PP_DATA_H

#include "mbs-group.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The update of the provisioned parameter data of a UE or of a group by an NF service consumer (Nudm_ParameterProvision Update,
 * TS 29.503 clauses 5.6.2.2.2 and 6.5.3.2.3.1, resource .../nudm-pp/v1/{ueId}/pp-data), as far as the MBS goes: the attributes
 * mbsAssistanceInfo (MBS Session Assistance Information, clause 6.5.6.2.27, TS 23.247 clause 7.2.9) and 5mbsAuthorizationInfo
 * (MBS Session Authorization Information, clause 6.5.6.2.22) of PpData. The checks of the request, the requests that the UDM makes
 * to the pp-data of each UE at the UDR (.../subscription-data/{ueId}/pp-data of TS 29.505 clause 5.2.14) and the answer are
 * functions on strings; src/udm/mbs-group-handler.c moves them between the streams.
 */

/* One request to the UDR: the JSON Patch for the pp-data of one UE */
typedef struct udm_pp_data_item_s {
    char *ue_id;
    char *patch;
    bool is_remove;                 /* the patch removes the attribute (a removal of what is not there is not a failure) */
} udm_pp_data_item_t;

typedef struct udm_pp_data_plan_s {
    char *ue_id;                    /* the UE that the request is for, or NULL for a group */
    char *group_id;                 /* the ExtGroupId that the request is for, or NULL for a single UE */
    bool has_assist;                /* the request has mbsAssistanceInfo (assist_json NULL: null, it is removed) */
    char *assist_json;
    char **assist_list;             /* its assistanceInfo, the UEs that it is for (none: all the UEs of the group) */
    int num_of_assist_list;
    bool has_auth;                  /* the request has 5mbsAuthorizationInfo (auth_json NULL: null, it is removed) */
    char *auth_json;
    udm_pp_data_item_t *items;      /* made when the group is known (at once for a single UE) */
    int num_of_items;
    int next;                       /* the item of the request that is on its way */
} udm_pp_data_plan_t;

typedef enum {
    UDM_PP_DATA_READ_GROUP,         /* send GET of the group (plan->group_id) to the UDR */
    UDM_PP_DATA_UPDATE,             /* send PATCH of the pp-data of the next item to the UDR */
    UDM_PP_DATA_ANSWER              /* answer is the response to the NF service consumer */
} udm_pp_data_action_e;

void udm_pp_data_plan_clear(udm_pp_data_plan_t *plan);

/*
 * The request of the NF service consumer (method, ueId, content type and body, the af-instance-id query parameter): true when it
 * goes on (plan is filled, to be cleared by the caller), false when answer is the response to give at once.
 */
bool udm_pp_data_request(const udm_mbs_group_config_t *config, const char *method, const char *ue_id,
        const char *content_type, const char *body, const char *af_instance_id, udm_pp_data_plan_t *plan,
        udm_mbs_group_answer_t *answer);

/* What to do first, and after the response of the UDR to the read of the group and to the update of one item */
udm_pp_data_action_e udm_pp_data_first(udm_pp_data_plan_t *plan, udm_mbs_group_answer_t *answer);
udm_pp_data_action_e udm_pp_data_group_read(udm_pp_data_plan_t *plan, int nudr_status, const char *nudr_content,
        udm_mbs_group_answer_t *answer);
udm_pp_data_action_e udm_pp_data_updated(udm_pp_data_plan_t *plan, int nudr_status, const char *nudr_content,
        udm_mbs_group_answer_t *answer);

/* The UE id and the JSON Patch of the UDR request of the UPDATE action (NULL when there is none) */
const char *udm_pp_data_item_ue_id(const udm_pp_data_plan_t *plan);
const char *udm_pp_data_item_patch(const udm_pp_data_plan_t *plan);

#ifdef __cplusplus
}
#endif

#endif /* UDM_PP_DATA_H */
