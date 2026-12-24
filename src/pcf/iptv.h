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

#ifdef __cplusplus
}
#endif

#endif /* PCF_IPTV_H */
