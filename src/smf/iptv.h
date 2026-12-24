/*
 * IPTV service of the SMF for a PDU session of a 5G-RG: the N4 rules that control the UL IGMP and MLD traffic and the DL IP multicast
 * traffic in the UPF (TS 29.244 V19.6.0 clause 5.25, TS 23.316 V19.0.0 clauses 4.6 and 7.7.1.1).
 */

#ifndef SMF_IPTV_H
#define SMF_IPTV_H

#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct smf_sess_s;
struct smf_bearer_s;

#define SMF_IPTV_MAX_DNN            8
#define SMF_IPTV_MAX_ACCESS_RULE    8   /* the Multicast Access Control PCC rules of a session */
#define SMF_IPTV_MAX_PDR            8   /* IGMP and MLD: a deny, an accept, a deny-any each; the DL PDR of the flows */
#define SMF_IPTV_MAX_FAR            2   /* IP Multicast Accept and IP Multicast Deny; the DL FAR is the one of the default QoS flow */
#define SMF_IPTV_PDR_PRECEDENCE     10  /* before the PDRs of the QoS flows that could take the IGMP and MLD messages */

typedef struct smf_iptv_config_s {
    int         num_of_dnn;
    char        *dnn[SMF_IPTV_MAX_DNN];     /* the DNNs of the PDU sessions used for IPTV */
    char        *igmp_predefined_pdr;       /* NULL: the PDR of IGMP has an SDF filter of IP protocol 2 */
    char        *mld_predefined_pdr;        /* the pre-defined PDR of MLD at the UPF */
    bool        join_leave_report;          /* a URR with the trigger IP multicast join/leave */
    bool        default_allow;              /* the groups a session may join when the PCF has no Multicast Access Control rule */
} smf_iptv_config_t;

typedef struct smf_iptv_access_rule_s {
    char        *id;                        /* the PCC rule */
    bool        allowed;                    /* mulAccCtrl: ALLOWED or NOT_ALLOWED */
    int         num_of_flow;
    char        *flow[OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE];     /* the flow descriptions of flowInfos: the multicast addresses */
} smf_iptv_access_rule_t;

/* The IPTV state of a PDU session. The rules of N4 are objects of the PFCP session; these are the ones that belong to the service. */
typedef struct smf_iptv_sess_s {
    smf_iptv_access_rule_t  rule[SMF_IPTV_MAX_ACCESS_RULE];
    int                     num_of_rule;
    bool                    rules_changed;  /* the access rules changed since the N4 rules were built */
    bool                    rg_join_trigger;    /* 5G_RG_JOIN armed by the PCF: the joins of the 5G-RG are reported to it */
    bool                    rg_leave_trigger;   /* 5G_RG_LEAVE armed by the PCF: the leaves of the 5G-RG are reported to it */

    ogs_pfcp_pdr_t          *pdr[SMF_IPTV_MAX_PDR];
    int                     num_of_pdr;
    ogs_pfcp_far_t          *far[SMF_IPTV_MAX_FAR];
    int                     num_of_far;
    ogs_pfcp_urr_t          *urr;

    /* The rules that an update replaces, kept until the UPF has answered (no ID is reused in the same request) */
    ogs_pfcp_pdr_t          *old_pdr[SMF_IPTV_MAX_PDR];
    int                     num_of_old_pdr;
    ogs_pfcp_far_t          *old_far[SMF_IPTV_MAX_FAR];
    int                     num_of_old_far;
    ogs_pfcp_urr_t          *old_urr;
} smf_iptv_sess_t;

/* smf.iptv of the configuration */
int smf_iptv_parse_config(ogs_yaml_iter_t *iter);
void smf_iptv_config_final(void);
smf_iptv_config_t *smf_iptv_config(void);

/* The features of Npcf_SMPolicyControl that the SMF offers for the PDU session: the WWC feature when its DNN is one of the IPTV DNNs */
void smf_iptv_offer_policy_features(struct smf_sess_s *sess);

/* The PDU session is used for IPTV: its DNN is one of the IPTV DNNs and the UPF has the IPTV feature. */
bool smf_iptv_is_used_for(struct smf_sess_s *sess);

/*
 * A PCC rule of an SM policy decision that is a Multicast Access Control rule (its Traffic Control Data has mulAccCtrl): the rule is
 * kept for smf_iptv_provision() and true is returned; false for a rule that is not one, which the caller reads as a rule of QoS.
 */
bool smf_iptv_pcc_rule(struct smf_sess_s *sess, OpenAPI_sm_policy_decision_t *SmPolicyDecision, OpenAPI_pcc_rule_t *PccRule);

/* A Multicast Access Control PCC rule (mulAccCtrl) of the PCF: stored, or removed when flow is NULL; the rules apply with smf_iptv_provision() */
void smf_iptv_access_rule_set(struct smf_sess_s *sess, const char *id, bool allowed, char **flow, int num_of_flow);
void smf_iptv_access_rule_remove(struct smf_sess_s *sess, const char *id);

/*
 * Makes the N4 rules of the IPTV service of the session: they join the PFCP session (its next Session Establishment Request has them)
 * and replace the rules that the session had (those wait in old_* until smf_iptv_commit()). qos_flow is the default QoS flow, whose
 * FAR and QER the DL PDR of the IP multicast flows has. False when the session is not used for IPTV.
 */
bool smf_iptv_provision(struct smf_sess_s *sess, struct smf_bearer_s *qos_flow);

/* The rules of an earlier provision are gone from the UPF: they leave the PFCP session. */
void smf_iptv_commit(struct smf_sess_s *sess);

/* The UPF refused the replacement: the new rules leave the PFCP session and the old ones are the rules of the service again */
void smf_iptv_rollback(struct smf_sess_s *sess);

/* Removes all the rules of the service from the PFCP session (the session is built again, or ends) */
void smf_iptv_remove(struct smf_sess_s *sess);

/*
 * The policy control request triggers of a decision of the PCF: 5G_RG_JOIN and 5G_RG_LEAVE subscribe it to the joins and the leaves
 * of the 5G-RG. A list in the decision replaces the triggers of before.
 */
void smf_iptv_policy_triggers(struct smf_sess_s *sess, OpenAPI_sm_policy_decision_t *SmPolicyDecision);

/* The IP multicast flows (IpMulticastAddressInfo, one for each group and source) of the Join or Leave IP Multicast Information IEs of a usage
 * report; NULL when there is none. Freed with smf_iptv_mul_addr_infos_free(). */
OpenAPI_list_t *smf_iptv_report_flows(const ogs_pfcp_tlv_usage_report_session_report_request_t *report, bool join);
void smf_iptv_mul_addr_infos_free(OpenAPI_list_t *infos);

/* A usage report of the UPF with joins or leaves: the flows go to the PCF when it has subscribed. False when the report has none. */
bool smf_iptv_report_join_leave(struct smf_sess_s *sess, const ogs_pfcp_tlv_usage_report_session_report_request_t *report);

/* Frees the IPTV state of the session */
void smf_iptv_sess_final(struct smf_sess_s *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_IPTV_H */
