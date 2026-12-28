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

#ifndef PCF_MBS_QOS_H
#define PCF_MBS_QOS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Features of the Npcf_MBSPolicyControl (TS 29.537 V19.4.0 table 6.1.8-1); the Npcf_MBSPolicyAuthorization has only the first (table 6.2.8-1) */
#define PCF_MBS_FEATURE_AREA_SESS_POLICY 1
#define PCF_MBS_FEATURE_5MBS2 2

/* The mbs section of the configuration */
int pcf_mbs_parse_config(ogs_yaml_iter_t *parent);
void pcf_mbs_config_final(void);

/* The configuration has the PCF register at the BSF, or read the MBS Session Policy Control Data from the UDR */
bool pcf_mbs_use_bsf(void);
bool pcf_mbs_use_udr(void);

/* What the operator wants the PCF to do with a rule that the MB-SMF reports with a failure code */
typedef struct pcf_mbs_reaction_s {
    enum {
        PCF_MBS_RETAIN = 0,         /* the rule stays as the MB-SMF has it, or without it */
        PCF_MBS_REINSTALL,          /* it is provisioned again as it was */
        PCF_MBS_MODIFY,             /* with the QoS of a reference */
        PCF_MBS_REMOVE,
    } type;
    int attempts;                   /* to reinstall it */
    const char *qos_reference;      /* to modify it */
} pcf_mbs_reaction_t;

pcf_mbs_reaction_t pcf_mbs_reaction_to(const char *failure_code);
/* Once all the configuration is read: the QoS references exist */
bool pcf_mbs_check_config(void);

/* The MbsQosDec of the reference that takes the place of qos, NULL if there is none; and the MbsQosChar of its 5QI, or NULL */
cJSON *pcf_mbs_qos_of_reference(const char *reference, const cJSON *qos, const cJSON **qos_char);

/* Why the PCF does not authorize the MBS service information */
typedef struct pcf_mbs_reject_s {
    int status;
    const char *cause;
    const char *detail;
    char *acc_max_mbs_bw;   /* AcceptableMbsServInfo: the bit rate that the PCF would authorize, NULL if that is not the reason */
} pcf_mbs_reject_t;

void pcf_mbs_reject_clear(pcf_mbs_reject_t *reject);

/*
 * The MbsPolicyDecision that the PCF derives from the MbsServiceInfo of an MBS session (TS 29.513 V19.7.0 clause 7.5.2), NULL with the reason in
 * reject if the information is not valid or not authorized. policy_data is the MbsSessPolCtrlData of the UDR, NULL to use that of the
 * configuration. previous is the decision that the new one replaces, or NULL: the rules that continue keep their precedence.
 */
cJSON *pcf_mbs_decision_derive(const cJSON *serv_info, const cJSON *mbs_session_id, const cJSON *policy_data,
        const cJSON *previous, pcf_mbs_reject_t *reject);

/*
 * Provision a decision in the place of the one of an MBS policy association. *current is replaced with the complete decision and the return
 * value is what changes (the body of the answer to an Update), NULL if nothing does. The rules in failed, that the MB-SMF reported, stay in
 * current as they are, or out of it: they are provisioned again only with another content.
 */
cJSON *pcf_mbs_decision_provision(cJSON **current, cJSON *failed, const cJSON *decision);

/* Remove from a decision what the features that were negotiated do not allow */
void pcf_mbs_decision_strip(cJSON *decision, uint64_t features);

#ifdef __cplusplus
}
#endif

#endif /* PCF_MBS_QOS_H */
