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

#ifndef PCF_MBS_POLICY_H
#define PCF_MBS_POLICY_H

#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ipfw/ogs-ipfw.h"
#include "model/mbs_service_info.h"
#include "model/mbs_media_comp.h"
#include "model/mbs_media_info.h"
#include "model/mbs_qo_s_req.h"
#include "model/mbs_pcc_rule.h"
#include "model/mbs_qos_dec.h"
#include "model/mbs_qos_char.h"
#include "model/mbs_app_session_ctxt.h"
#include "model/mbs_app_session_ctxt_patch.h"
#include "model/mbs_policy_decision.h"
#include "model/mbs_sess_pol_ctrl_data.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * MBS policy control at the PCF (TS 29.537 V19.4.0 clause 5.2, the Npcf_MBSPolicyControl service, and the MBS policy
 * derivation of TS 29.513 V19.7.0 clause 7.5.2). The functions take their input as arguments and answer with a
 * pcf_mbs_answer_t, so that they run without a peer; src/pcf/nmbspolicycontrol-handler.c puts them on the SBI.
 */

/* Optional features of the Npcf_MBSPolicyControl API (TS 29.537 V19.4.0 table 6.1.8-1) */
#define PCF_MBS_FEATURE_AREA_SESS_POLICY    0x1     /* 1 AreaSessPolicy */
#define PCF_MBS_FEATURE_5MBS2               0x2     /* 2 5MBS2 */
#define PCF_MBS_FEATURES_SUPPORTED          PCF_MBS_FEATURE_AREA_SESS_POLICY

/* The set of MBS QoS characteristics of a dynamically assigned 5QI that the operator configured (pcf.mbsPolicy.qosChar), the
 * attributes of the MbsQosChar of TS 29.537 V19.4.0 clause 6.1.6.2.9 */
#define PCF_MBS_MAX_QOS_CHAR 16
typedef struct pcf_mbs_qos_char_s {
    int      qi;                        /* the 5QI that the set is for; not a standardized one */
    OpenAPI_qos_resource_type_e resource_type;
    int      priority_level;            /* 1 to 127 */
    int      packet_delay_budget;       /* ms */
    char    *packet_error_rate;         /* "<digit>E-<digit>" */
    bool     has_aver_window;           /* for a GBR or a delay critical GBR 5QI only */
    int      aver_window;               /* ms */
    int      max_data_burst_vol;        /* bytes */
} pcf_mbs_qos_char_t;

/* The values that the operator gives a standardized 5QI instead of those of the table (pcf.mbsPolicy.qosOverride): the attributes of
 * the MbsQosDec of TS 29.537 V19.4.0 clause 6.1.6.2.8 that apply only to a value different from the standardized one */
#define PCF_MBS_MAX_QOS_OVERRIDE 16
typedef struct pcf_mbs_qos_override_s {
    int      qi;                        /* a standardized 5QI */
    bool     has_priority_level;
    int      priority_level;            /* 1 to 127 */
    bool     has_aver_window;           /* for a GBR or a delay critical GBR 5QI only */
    int      aver_window;               /* ms */
    bool     has_max_data_burst_vol;
    int      max_data_burst_vol;        /* bytes */
} pcf_mbs_qos_override_t;

/* The ARP that the operator gives the MBS service data flows of a reservation priority (pcf.mbsPolicy.sdfResPrio): the "application
 * specific algorithm" that TS 29.513 table 7.5.2-2 leaves to the implementation for mbsSdfResPrio */
#define PCF_MBS_MAX_RES_PRIO 16         /* PRIO_1 to PRIO_16 of the ReservPriority of TS 29.514 clause 5.6.3.4 */
typedef struct pcf_mbs_res_prio_s {
    bool     set;                       /* the operator gave an ARP for this priority */
    int      priority_level;            /* ArpPriorityLevel, 1 to 15 */
    OpenAPI_preemption_capability_e preempt_cap;
    OpenAPI_preemption_vulnerability_e preempt_vuln;
} pcf_mbs_res_prio_t;

/* What the PCF does with the MBS PCC rules that an MBS failure report names (pcf.mbsPolicy.failureAction): TS 29.537 V19.4.0 clause
 * 5.2.4.1 leaves it to the PCF whether to retain, re-install, modify or remove them. Modifying is what the next update of the MBS service
 * information does, so the PCF has the other three. */
typedef enum {
    PCF_MBS_FAILURE_RETAIN = 0,         /* the default: the MBS Policy Decision stays as it is */
    PCF_MBS_FAILURE_REINSTALL,          /* the rules are provisioned again, with the MBS QoS decisions that they refer to */
    PCF_MBS_FAILURE_REMOVE,             /* the rules are removed, with the MBS QoS decisions that no other rule refers to */
} pcf_mbs_failure_action_e;
#define PCF_MBS_FAILURE_CODES 8         /* the values of the MbsFailureCode, with NULL as value 0 */
#define PCF_MBS_FAILURE_RETRIES_DEFAULT 3

/* What "as set by the operator" means in TS 29.513 table 7.5.2-1 and 7.5.2-2 */
typedef struct pcf_mbs_config_s {
    uint64_t default_max_bitrate;       /* bit/s: Max_DR_DL when the request gives none */
    uint64_t max_bitrate;               /* bit/s: ceiling of the sum of all Max_DR_DL; 0 = none */
    uint64_t gbr_bitrate;               /* bit/s: Gua_DR_DL "as set by the operator" for a GBR 5QI; 0 = none */
    int      qi_audio, qi_video, qi_application, qi_other, qi_qos_ref;
    int      arp_priority_level;
    OpenAPI_preemption_capability_e arp_preempt_cap;
    OpenAPI_preemption_vulnerability_e arp_preempt_vuln;
    char    *session_ambr;              /* authMbsSessAmbr; NULL = none */
    bool     deny;                      /* operator policy: no MBS policy association is created */
    bool     bsf_binding;               /* the PCF binds the MBS sessions it serves at the BSF (pcf.mbsPolicy.bsfBinding) */
    bool     udr_policy_data;           /* the PCF retrieves the MBS Session policy control data from the UDR (pcf.mbsPolicy.udrPolicyData) */
    bool     charging;                  /* the PCF provisions an MBS Charging Data when 5MBS2 is negotiated (pcf.mbsPolicy.charging) */
    long     charging_rating_group;     /* mbsRatingGrp of it: a Uint32 */
    OpenAPI_metering_method_e charging_metering;  /* meteringMethod of it; NULL = left to the MB-SMF */
    uint32_t pcrts;                     /* the MBS Policy Control Request Triggers that the PCF subscribes explicitly (pcf.mbsPolicy.triggers):
                                         * bit n is the MbsPcrt of value n; 0 = none, the consumer's pre-configured ones apply */
    bool     max_arp_is_value;          /* maxMbsArpLevel of the UDR data is the highest number that an ARP priority level may have; false: it
                                         * is the highest priority, so the lowest number, that a rule may have (pcf.mbsPolicy.maxMbsArpLevel) */
    uint8_t  failure_action[PCF_MBS_FAILURE_CODES];  /* pcf_mbs_failure_action_e by MbsFailureCode (pcf.mbsPolicy.failureAction) */
    int      failure_retries;           /* the reinstalls in a row for the failures of a policy association (pcf.mbsPolicy.failureRetries) */
    int      num_qos_char;              /* the sets of MBS QoS characteristics of the dynamically assigned 5QIs (pcf.mbsPolicy.qosChar) */
    pcf_mbs_qos_char_t qos_char[PCF_MBS_MAX_QOS_CHAR];
    int      num_qos_override;          /* the values for standardized 5QIs that differ from the table (pcf.mbsPolicy.qosOverride) */
    pcf_mbs_qos_override_t qos_override[PCF_MBS_MAX_QOS_OVERRIDE];
    pcf_mbs_res_prio_t sdf_res_prio[PCF_MBS_MAX_RES_PRIO + 1];  /* by the number n of PRIO_n (pcf.mbsPolicy.sdfResPrio) */
    char    *alt_api_root;              /* the apiRoot of the alternative PCF instance that a GET of an unknown policy is redirected to; NULL = none
                                         * (pcf.mbsPolicy.alternative) */
    char    *alt_nf_id;                 /* its NF instance ID, for the 3gpp-Sbi-Target-Nf-Id header; NULL = none */
    bool     alt_permanent;             /* 308 Permanent Redirect rather than 307 Temporary Redirect */
} pcf_mbs_config_t;

typedef enum {
    PCF_MBS_OK = 0,
    PCF_MBS_INVALID_MBS_SERVICE_INFO,
    PCF_MBS_FILTER_RESTRICTIONS_NOT_RESPECTED,
    PCF_MBS_ERROR_INPUT_PARAMETERS,
    PCF_MBS_SERVICE_INFO_NOT_AUTHORIZED,
    PCF_MBS_POLICY_CONTEXT_DENIED,
    PCF_MBS_POLICY_ASSOCIATION_NOT_FOUND,
    PCF_MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND,
    PCF_MBS_MANDATORY_IE_INCORRECT,
} pcf_mbs_result_e;

/* An Individual MBS Policy resource (an MBS Policy Association) */
typedef struct pcf_mbs_policy_s {
    ogs_lnode_t lnode;
    char *id;                                   /* mbsPolicyId */
    char *session_key;                          /* the MBS Session ID as a string, with the Area Session Policy ID */
    OpenAPI_mbs_policy_ctxt_data_t *ctxt;       /* the complete list of input parameters, as stored */
    OpenAPI_mbs_policy_decision_t *decision;    /* the MBS policies provisioned to the consumer so far */
    uint64_t features;                          /* the negotiated features */
    uint32_t pcrts;                             /* the MBS Policy Control Request Triggers provisioned to the consumer, as in the config */
    int reinstalls;                             /* the reinstalls in a row that failure reports made; an update with no report resets it */
} pcf_mbs_policy_t;

/* An Individual MBS Application Session Context (TS 29.537 clause 5.3) */
typedef struct pcf_mbs_appctx_s {
    ogs_lnode_t lnode;
    char *id;                                   /* contextId */
    char *session_key;                          /* the MBS Session ID as a string, with the Area Session Policy ID */
    OpenAPI_mbs_app_session_ctxt_t *ctxt;       /* the resource as stored (mbsServInfo as last authorized) */
    OpenAPI_mbs_policy_decision_t *decision;    /* the MBS policies derived from its service information; NULL if none */
    bool is_area_sess_pol_id;                   /* an Area Session Policy ID was assigned */
    int area_sess_pol_id;
    uint64_t features;                          /* the negotiated features */
} pcf_mbs_appctx_t;

typedef struct pcf_mbs_answer_s {
    int status;                         /* HTTP status code of the response */
    const char *cause;                  /* ProblemDetails "cause"; NULL on success */
    const char *title;
    pcf_mbs_policy_t *policy;           /* the resource the answer is about (do not free) */
    pcf_mbs_appctx_t *appctx;           /* the context the answer is about, for Npcf_MBSPolicyAuthorization (do not free) */
    OpenAPI_mbs_policy_data_t *data;    /* MbsPolicyData of a 201 or 200 answer; the caller frees it */
    OpenAPI_mbs_app_session_ctxt_t *app_data;   /* MbsAppSessionCtxt of a 201 or 200 answer; the caller frees it */
    cJSON *acceptable;                  /* AcceptableMbsServInfo members of a 403 answer; the caller frees it */
    char *location;                     /* the apiRoot of the PCF that serves the session, for a 308 answer; the caller frees it */
    char *target_nf_id;                 /* "nfinst=" and the instance ID of that PCF, when the BSF gave it; the caller frees it */
} pcf_mbs_answer_t;

int pcf_mbs_policy_parse_config(ogs_yaml_iter_t *parent);   /* the pcf.mbsPolicy section */
void pcf_mbs_policy_init(void);
void pcf_mbs_policy_final(void);

pcf_mbs_config_t *pcf_mbs_config(void);
/* Sets (api_root NULL clears) the alternative PCF instance of \p config. Returns false, changing nothing, when \p api_root is not
 * an HTTP or HTTPS URI or \p nf_instance_id is not the identifier of an NF instance (a UUID). */
bool pcf_mbs_config_set_alternative(pcf_mbs_config_t *config, const char *api_root, const char *nf_instance_id, bool permanent);
void pcf_mbs_config_default(pcf_mbs_config_t *config);

/* The MBS Session ID as one string (TMGI or source specific multicast address; NID included) */
char *pcf_mbs_session_key(const OpenAPI_mbs_session_id_t *id, bool is_area, int area_sess_pol_id);

pcf_mbs_policy_t *pcf_mbs_policy_find(const char *id);
pcf_mbs_policy_t *pcf_mbs_policy_find_by_session(const char *session_key);

/* True when an MBS Policy Association or an MBS Application Session Context of this PCF is for the MBS session, whatever its
 * Area Session Policy ID: the key is the MBS Session ID without it (pcf_mbs_session_key with no area) */
bool pcf_mbs_session_in_use(const char *base_key);

/* The MBS Session ID names a TMGI of the right length or a source specific multicast address */
bool pcf_mbs_session_id_valid(const OpenAPI_mbs_session_id_t *id);

/* The MBS Policy Decision of an MBS Service Information (TS 29.513 clause 7.5.2, TS 29.537 clause 5.2.3). Returns
 * PCF_MBS_OK and the decision, or the failure that the PCF answers with (and an acceptable set for NOT_AUTHORIZED). */
pcf_mbs_result_e pcf_mbs_policy_authorize(const OpenAPI_mbs_service_info_t *info,
        const OpenAPI_mbs_policy_decision_t *previous, OpenAPI_mbs_policy_decision_t **decision, cJSON **acceptable);

/* The cause of the 400 answer to a request of Npcf_MBSPolicyControl whose body cannot be parsed (a Create or an Update, both POST, that
 * lacks a mandatory attribute such as mbsSessionId), or NULL when the service defines none for the request */
const char *pcf_mbs_unparsed_cause(const char *method, const char *uri);

/* The same with the MBS Session policy control data that the UDR holds for the session (NULL: none), which the authorization
 * respects next to the operator policies (TS 29.537 V19.4.0 clause 5.2.2.2.2, TS 29.519 V19.9.0 clause 5.4.2.31) */
pcf_mbs_result_e pcf_mbs_policy_authorize_with(const OpenAPI_mbs_service_info_t *info,
        const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, const OpenAPI_mbs_policy_decision_t *previous,
        OpenAPI_mbs_policy_decision_t **decision, cJSON **acceptable);

/* The polSessionId (an MbsSessPolDataId as JSON) of the MBS Session policy control data of an MBS session, or NULL when
 * the session has no key: "which" 0 names the MBS session by its source specific multicast address, 1 the AF application
 * of the service information (TS 29.519 V19.9.0 clause 5.4.2.32). The caller frees it. */
char *pcf_mbs_udr_key(const OpenAPI_mbs_session_id_t *id, const char *af_app_id, int which);

/* The three service operations of TS 29.537 clause 5.2.2 */
void pcf_mbs_policy_create(const OpenAPI_mbs_policy_ctxt_data_t *request, pcf_mbs_answer_t *answer);
void pcf_mbs_policy_update(const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request,
        pcf_mbs_answer_t *answer);
/* The same with the MBS Session policy control data of the UDR (NULL: none) */
void pcf_mbs_policy_create_with(const OpenAPI_mbs_policy_ctxt_data_t *request, const OpenAPI_mbs_sess_pol_ctrl_data_t *udr,
        pcf_mbs_answer_t *answer);
void pcf_mbs_policy_update_with(const char *id, const OpenAPI_mbs_policy_ctxt_data_update_t *request,
        const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, pcf_mbs_answer_t *answer);
void pcf_mbs_policy_delete(const char *id, pcf_mbs_answer_t *answer);
void pcf_mbs_policy_get(const char *id, pcf_mbs_answer_t *answer);

void pcf_mbs_answer_clear(pcf_mbs_answer_t *answer);

/* The service operations of TS 29.537 clause 5.3 (Npcf_MBSPolicyAuthorization): Create (201), Update (200 with the
 * contactPcfInd, or 204), Delete (204) and the retrieval (200) of an MBS Application Session Context */
pcf_mbs_appctx_t *pcf_mbs_appctx_find(const char *id);
void pcf_mbs_appctx_create(const OpenAPI_mbs_app_session_ctxt_t *request, pcf_mbs_answer_t *answer);
void pcf_mbs_appctx_update(const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request,
        pcf_mbs_answer_t *answer);
void pcf_mbs_appctx_create_with(const OpenAPI_mbs_app_session_ctxt_t *request, const OpenAPI_mbs_sess_pol_ctrl_data_t *udr,
        pcf_mbs_answer_t *answer);
void pcf_mbs_appctx_update_with(const char *id, const OpenAPI_mbs_app_session_ctxt_patch_t *request,
        const OpenAPI_mbs_sess_pol_ctrl_data_t *udr, pcf_mbs_answer_t *answer);
void pcf_mbs_appctx_delete(const char *id, pcf_mbs_answer_t *answer);
void pcf_mbs_appctx_get(const char *id, pcf_mbs_answer_t *answer);

/* The MBS policies that the PCF holds for an MBS session from an MBS Application Session Context (TS 29.537 clause
 * 5.3.2.2): NULL when it holds none. Set and cleared by the Npcf_MBSPolicyAuthorization handling. */
const OpenAPI_mbs_policy_decision_t *pcf_mbs_authorized_decision(const char *session_key);
void pcf_mbs_authorized_decision_set(const char *session_key, OpenAPI_mbs_policy_decision_t *decision);

#ifdef __cplusplus
}
#endif

#endif /* PCF_MBS_POLICY_H */
