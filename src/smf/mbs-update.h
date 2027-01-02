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

#ifndef SMF_MBS_UPDATE_H
#define SMF_MBS_UPDATE_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The modification of an MBS session by an Nmbsmf_MBSSession Update (TS 29.532 V18.6.0 cl. 5.3.2.3.1): the
 * attributes of the representation the clause lets the consumer modify and this MB-SMF models are the MBS
 * service area, the MBS service information, the list of MBS FSA IDs, contactPcfInd, nrRedCapUeInfo and the security context of
 * a multicast MBS session. */

typedef enum smf_mbs_update_result_e {
    SMF_MBS_UPDATE_OK = 0,
    SMF_MBS_UPDATE_PATCH_FAILED,                /* a patch operation cannot be applied: 400 INVALID_MSG_FORMAT */
    SMF_MBS_UPDATE_ERROR_INPUT_PARAMETERS,      /* the result is erroneous: 400 ERROR_INPUT_PARAMETERS */
    SMF_MBS_UPDATE_INVALID_MBS_SERVICE_INFO,    /* 400 INVALID_MBS_SERVICE_INFO */
    SMF_MBS_UPDATE_FILTER_RESTRICTIONS_NOT_RESPECTED, /* 400 FILTER_RESTRICTIONS_NOT_RESPECTED */
    SMF_MBS_UPDATE_POLICY_CONTEXT_DENIED,       /* 403 MBS_POLICY_CONTEXT_DENIED */
    SMF_MBS_UPDATE_OVERLAPPING_MBS_SERVICE_AREA, /* 400 OPTIONAL_IE_INCORRECT, invalidParams /mbsServiceArea */
    SMF_MBS_UPDATE_INSUFFICIENT_RESOURCES,      /* 500 INSUFFICIENT_RESOURCES */
} smf_mbs_update_result_e;

typedef struct smf_mbs_update_s {
    bool area_in_request;       /* the request modifies the MBS service area */
    bool area_changed;          /* the area the session runs with is another one */
    bool area_reduced;          /* the area of the request was reduced to the coverage of this MB-SMF */
    bool service_info_changed;
    char *serv_info_json;       /* smf_mbs_sess_update_check() only: the service information the request leaves, to be freed */
    ogs_mbs_service_area_t *area; /* smf_mbs_sess_update_check() only, when the request modifies the area: the MBS service area the session
                                   * would have, reduced to the coverage of this MB-SMF as the Update does, to be freed */
    bool fsa_changed;
    bool contact_pcf_ind_changed;
    smf_mbs_flow_change_t flow_change;
    bool n2_info_changed;       /* the N2 MBS Session Management information is another one: QoS flows, FSA IDs */
    bool security_changed;      /* the security context of the multicast MBS session is another one */
    bool msk_changed;           /* an MSK of it is another one (an MTK that changed alone does not set this) */
} smf_mbs_update_t;

/* Whether \p id is an MBS FSA ID: six hexadecimal digits (TS 29.571 V18.12.0 MbsFsaId, pattern '^[A-Fa-f0-9]{6}$') */
bool smf_mbs_fsa_id_is_valid(const char *id);

/* The most MBS FSA IDs one MBS session has: TS 38.413 V18.8.0 clause 9.3.5.3, "MBS Session FSA ID List | | 0..<maxnoofMBSFSAs>",
 * "maxnoofMBSFSAs | Maximum no. of FSA IDs for one MBS session. Value is 64." */
#define SMF_MBS_MAX_FSA_IDS 64

/* The configuration smf.mbsFsaIds, one entry: adds the MBS FSA ID \p id to the list the MB-SMF selects from when the
 * Create request of a broadcast MBS session has none. Returns false, with nothing added, when \p id is not an MBS FSA
 * (smf_mbs_fsa_id_is_valid()), is already there, or would make more than SMF_MBS_MAX_FSA_IDS. */
bool smf_mbs_fsa_id_configure(const char *id);

/* The configured MBS FSA IDs (smf_mbs_fsa_id_configure()) as the MBS FSA IDs of \p mbs_sess, when it has none: the
 * MB-SMF "selects MBS FSA ID(s) for the Broadcast MBS session based on local configuration". Returns whether it set
 * any. */
bool smf_mbs_sess_select_fsa_ids(smf_mbs_sess_t *mbs_sess);

/* Whether the JSON Pointer \p path of a patch item names one of the \p num \p attributes, or something inside it */
bool smf_mbs_path_is_in(const char *path, const char *const *attributes, size_t num);

/* Whether the patch path names an attribute smf_mbs_sess_update() applies: the first segment is mbsServiceArea,
 * mbsServInfo, mbsFsaIdList, contactPcfInd, nrRedCapUeInfo or mbsSecurityContext. */
bool smf_mbs_update_path_is_modifiable(const char *path);

/* Applies the patch items to the representation of the MBS session and, if the result is acceptable, to the
 * session (area, flows with their user plane rules, FSA IDs, contactPcfInd). Nothing is changed when the result
 * is not SMF_MBS_UPDATE_OK; *detail then says why. patch_items is a list of OpenAPI_patch_item_t; those whose
 * path is not one smf_mbs_update_path_is_modifiable() accepts are left out. */
smf_mbs_update_result_e smf_mbs_sess_update(smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *patch_items,
        smf_mbs_update_t *update, const char **detail);

/* As smf_mbs_sess_update(); with \p check_only nothing is applied (neither the session nor the user plane rules), and
 * of \p update only area_in_request, area, service_info_changed and serv_info_json are set. */
smf_mbs_update_result_e smf_mbs_sess_update_check(smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *patch_items,
        smf_mbs_update_t *update, const char **detail, bool check_only);

/* An Update that waits (for the PCF, for the MB-UPFs of its MBS service area) is kept as its patch items in JSON, and taken back from it: the
 * request it came in is gone by then. smf_mbs_patch_items_from_json() gives NULL for a text that is not that; free the list with
 * smf_mbs_patch_items_free(). */
char *smf_mbs_patch_items_to_json(OpenAPI_list_t *patch_items);
OpenAPI_list_t *smf_mbs_patch_items_from_json(const char *json);
void smf_mbs_patch_items_free(OpenAPI_list_t *patch_items);

/* The MBS service area of the OpenAPI model as the session holds it. Returns false when a PLMN is malformed. */
bool smf_mbs_service_area_from_openapi(OpenAPI_mbs_service_area_t *api_area, ogs_mbs_service_area_t **out);
bool smf_mbs_service_area_take_intended(ogs_mbs_service_area_t **area, OpenAPI_list_t *list);

/* The MBS QoS flows of the MBS service information: one for each media component with a QoS requirement, keyed
 * by the media component number, QFI and PDR not set; with no such component the default flow of 5QI 9. */
void smf_mbs_qos_flows_from_service_info(OpenAPI_mbs_service_info_t *mbs_serv_info, ogs_list_t *flows);

/* The configuration smf.mbsSdfResPrio, one entry: the ARP that an MBS QoS flow gets when its media component, or the MBS service
 * information when the component has none, names the reservation priority \p res_prio (1 to 16, PRIO_n) and its mbsQoSReq has no
 * reqMbsArp. \p priority_level is 1 to 15, \p preempt_cap NOT_PREEMPT or MAY_PREEMPT, \p preempt_vuln NOT_PREEMPTABLE or PREEMPTABLE.
 * Returns false, with nothing set, for a value that is not one of these or for a reservation priority that has an entry already. */
bool smf_mbs_sdf_res_prio_configure(int res_prio, int priority_level, const char *preempt_cap, const char *preempt_vuln);

/* The entries of smf.mbsSdfResPrio are dropped (for the tests) */
void smf_mbs_sdf_res_prio_reset(void);

/* Whether a standardised 5QI is of resource type GBR or Delay-critical GBR (TS 23.501 table 5.7.4-1) */
bool smf_mbs_5qi_is_gbr(int five_qi);

/* Whether str is a TS 29.571 BitRate; its value in bit/s goes to *bps when bps is not NULL */
bool smf_mbs_bitrate_parse(const char *str, uint64_t *bps);

/* The cJSON document of a model and its text, NULL for no model. */
char *smf_mbs_service_area_to_json(OpenAPI_mbs_service_area_t *api_area);
char *smf_mbs_service_info_to_json(OpenAPI_mbs_service_info_t *mbs_serv_info);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_UPDATE_H */
