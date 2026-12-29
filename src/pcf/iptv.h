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

#ifndef PCF_IPTV_H
#define PCF_IPTV_H

#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The IPTV service at the PCF: the Multicast Access Control information that the UDR holds (IptvConfigData, TS 29.519 V19.9.0 clause
 * 6.4.2.9) becomes the PCC rules that the PCF gives the SMF (TS 29.512 V19.7.0 clause C.3.6.1). The functions take their input as
 * arguments, so that they run without a peer; src/pcf/npcf-handler.c and nudr-handler.c put them on the SBI.
 */

/* The precedence of the PCC rules of the channels that the PDU session may receive and of those that it may not */
#define PCF_IPTV_PRECEDENCE_ALLOWED         1
#define PCF_IPTV_PRECEDENCE_NOT_ALLOWED     2

/* A PCC rule of the IPTV service: the multicast channels of one access status; its Traffic Control Data has the same id */
typedef struct pcf_iptv_rule_s {
    char        *id;
    bool        allowed;                /* mulAccCtrl: ALLOWED or NOT_ALLOWED */
    int         num_of_flow;
    char        *flow[OGS_MAX_NUM_OF_FLOW_IN_PCC_RULE];     /* the flow descriptions of flowInfos */
} pcf_iptv_rule_t;

typedef struct pcf_iptv_rules_s {
    int             num_of_rule;
    pcf_iptv_rule_t *rule;
} pcf_iptv_rules_t;

/*
 * The PCC rules of the Multicast Access Control information of \p configs (the IptvConfigData of the UDR that apply to the PDU
 * session): the channels that are allowed (FULLY_ALLOWED) in rules of their own, those that are not (NO_ALLOWED and
 * PREVIEW_ALLOWED) in others. A channel that two entries give a different status is not allowed. \p rules is replaced.
 */
void pcf_iptv_rules_from_config(pcf_iptv_rules_t *rules, const OpenAPI_list_t *configs);

/* True when the channel (the group of an IP multicast address and its source, NULL when there is none) is one of the rules, with its status */
bool pcf_iptv_rules_find(const pcf_iptv_rules_t *rules, const char *src, const char *group, bool *allowed);

/*
 * Puts the rules into the SM policy decision: a PCC rule, with its flowInfos, and a Traffic Control Data instance with mulAccCtrl
 * for each rule (the ids and the flow descriptions stay with \p rules). \p pcc_rules is the list of the PCC rules of the decision
 * (maps from the rule id to an OpenAPI_pcc_rule_t); the Traffic Control Data go to decision->traff_cont_decs. Those that \p old had
 * and \p rules has no more are removed: their value is NULL. Free the Traffic Control Data with ogs_sbi_decision_free_traffic_control()
 * and the PCC rules with ogs_sbi_free_pcc_rule().
 */
void pcf_iptv_rules_to_decision(const pcf_iptv_rules_t *rules, const pcf_iptv_rules_t *old,
        OpenAPI_list_t *pcc_rules, OpenAPI_sm_policy_decision_t *decision);

void pcf_iptv_rules_clear(pcf_iptv_rules_t *rules);

/* ---- the SM policy association of a PDU session ---------------------------------------------------------------------------- */

struct pcf_sess_s;

/* The IPTV service applies to the SM policy association: the WWC feature is negotiated with the SMF */
bool pcf_iptv_is_wanted(const struct pcf_sess_s *sess);

/* The queries of the IPTV Configurations of the UDR while the association is established: the ones of the SUPI, then those of the
 * Internal Group Ids when the SMF named any; pcf_iptv_sess_next_query() says which is next and marks it as made */
typedef enum {
    PCF_IPTV_QUERY_NONE = 0,
    PCF_IPTV_QUERY_SUPI,
    PCF_IPTV_QUERY_GROUPS,
} pcf_iptv_query_e;

pcf_iptv_query_e pcf_iptv_sess_next_query(struct pcf_sess_s *sess);

/* The Internal Group Ids that the SMF gave (a list of text); they are what the query of the groups asks for */
void pcf_iptv_sess_set_groups(struct pcf_sess_s *sess, const OpenAPI_list_t *inter_grp_ids);

/* The IptvConfigData that a query returned: the items move into the session and \p configs is emptied */
void pcf_iptv_sess_add_configs(struct pcf_sess_s *sess, OpenAPI_list_t *configs);

/* The rules of the configurations that apply to the session (they name its DNN and S-NSSAI, or neither); the configurations are freed */
void pcf_iptv_sess_make_rules(struct pcf_sess_s *sess);

/*
 * What the response to the creation of the association has for the IPTV service: the rules in the decision, and the policy control
 * request triggers 5G_RG_JOIN and 5G_RG_LEAVE (to \p triggers, a list of the trigger values) when there are rules.
 */
void pcf_iptv_sess_to_decision(struct pcf_sess_s *sess, OpenAPI_list_t *pcc_rules, OpenAPI_sm_policy_decision_t *decision,
        OpenAPI_list_t *triggers);

/*
 * The notification of the UDR that an IPTV configuration changed (an ApplicationDataChangeNotif: the new IptvConfigData and the
 * resUri, or the resUri alone for a deletion). The PCF re-authorizes the Multicast Access Control information of the session when
 * the change is one that applies to it (its SUPI or one of its Internal Group Ids, its DNN and S-NSSAI): true when the rules of the
 * session changed, and \p old then has the rules that the session had (the caller frees it with pcf_iptv_rules_clear()). The rules
 * that the decision of the change gives are those of pcf_iptv_rules_to_decision(sess->iptv.rules, old).
 */
bool pcf_iptv_sess_change(struct pcf_sess_s *sess, const OpenAPI_application_data_change_notif_t *notif, pcf_iptv_rules_t *old);

/* The policy control request triggers of the decision of a change: the reports of the joins and the leaves, when the session has rules */
void pcf_iptv_sess_change_triggers(const struct pcf_sess_s *sess, OpenAPI_list_t *triggers);

/*
 * The subscription of the PCF to the changes of the IPTV configurations at the UDR (TS 29.519 V19.9.0 clause 6.2.13): one for the
 * PCF, made when the first SM policy association that needs it is established, before the configurations are queried.
 */
bool pcf_iptv_subs_needed(const struct pcf_sess_s *sess);    /* true: the PCF has to subscribe now (and notes that it is doing so) */
bool pcf_iptv_subs_begin(void);                              /* the same without a session: true when the PCF has to subscribe now */
void pcf_iptv_subs_done(const char *location);               /* the UDR created the subscription: its resource URI (copied) */
void pcf_iptv_subs_failed(void);                             /* the UDR did not create it: the next association, or the wait below, tries again */

/* The wait before the PCF subscribes again after a failure: PCF_IPTV_SUBS_RETRY_FIRST_SECONDS, doubled with each failure after the first
 * up to PCF_IPTV_SUBS_RETRY_MAX_SECONDS. No clause gives these two values. */
#define PCF_IPTV_SUBS_RETRY_FIRST_SECONDS   5
#define PCF_IPTV_SUBS_RETRY_MAX_SECONDS     60
int pcf_iptv_subs_retry_delay(void);
bool pcf_iptv_subs_is_active(void);
char *pcf_iptv_subs_notification_uri(void);                  /* the URI at which the PCF receives the notifications (free it) */
void pcf_iptv_subs_final(void);

/*
 * The reports of the 5G-RG of an SM policy update (5G_RG_JOIN or 5G_RG_LEAVE in repPolicyCtrlReqTriggers, the flows in mulAddrInfos):
 * the PCF keeps which IP multicast groups the 5G-RG has joined. A flow that is not valid is a request that the PCF refuses and that
 * changes nothing.
 */
typedef enum {
    PCF_IPTV_REPORT_NONE = 0,       /* the update has no report of this kind (or the WWC feature is not negotiated) */
    PCF_IPTV_REPORT_OK,             /* the joins and the leaves are noted */
    PCF_IPTV_REPORT_INCOMPLETE,     /* a flow has neither ipv4MulAddr nor ipv6MulAddr */
    PCF_IPTV_REPORT_INVALID,        /* an address is not an IP address, or the destination is not an IP multicast address */
} pcf_iptv_report_e;

pcf_iptv_report_e pcf_iptv_sess_report(struct pcf_sess_s *sess, const OpenAPI_sm_policy_update_context_data_t *update);

/* The 5G-RG has joined the IP multicast group (the source is NULL for a group of any source) */
bool pcf_iptv_sess_has_joined(const struct pcf_sess_s *sess, const char *src, const char *group);

/*
 * A session whose configurations were fetched while the PCF had no subscription to the changes (the UDR refused it or did not answer)
 * could have missed a change. When the subscription is made the configurations of such a session are fetched again, in the queries of
 * the establishment, and the rules that result are authorized again: pcf_iptv_sess_needs_refresh() says that a session is one of them,
 * pcf_iptv_sess_refresh_begin() starts the fetch (the queries are asked with pcf_iptv_sess_next_query() again) and
 * pcf_iptv_sess_refresh_end() ends it: \p fetched is false when the UDR did not answer. A change that the UDR notifies in between is kept
 * and goes over the result. True when the rules of the session changed, and \p old has the rules that it had.
 */
bool pcf_iptv_sess_needs_refresh(const struct pcf_sess_s *sess);
bool pcf_iptv_sess_waits_for_subscription(const struct pcf_sess_s *sess);   /* an established session of the IPTV service that no subscription covers */
void pcf_iptv_sess_refresh_begin(struct pcf_sess_s *sess);
bool pcf_iptv_sess_refresh_end(struct pcf_sess_s *sess, bool fetched, pcf_iptv_rules_t *old);

void pcf_iptv_sess_clear(struct pcf_sess_s *sess);

#ifdef __cplusplus
}
#endif

#endif /* PCF_IPTV_H */
