/*
 * 5G VN group communication of the SMF for a PDU session without N6-based forwarding: the N4 rules that send the traffic of the group
 * members to the UPF internal interface ("5G VN Internal") and the rules that forward it from there to the member (TS 29.244 V19.6.0
 * clause 5.23, TS 23.501 V19.9.0 clause 5.8.2.13).
 */

#ifndef SMF_VN_GROUP_H
#define SMF_VN_GROUP_H

#include "ogs-app.h"
#include "ogs-pfcp.h"

#ifdef __cplusplus
extern "C" {
#endif

struct smf_sess_s;
struct smf_bearer_s;

#define SMF_VN_MAX_GROUP        16
#define SMF_VN_MAX_PDR          8   /* three for each IP version: UL to the internal interface, DL unicast, DL broadcast and multicast; and a UL PDR for the IGMP and the MLD messages */
#define SMF_VN_MAX_FLOW_TEXT    (SMF_VN_MAX_PDR * OGS_MAX_NUM_OF_FLOW_IN_PDR)
#define SMF_VN_PDR_PRECEDENCE   20  /* after the PDRs of the IPTV service (10), before those of the QoS flows */

/*
 * One 5G VN group: its members are the PDU sessions of its DNN (and its S-NSSAI, when it has one). The UDM and the UDR of this
 * release hold no 5G VN group data, so the group is configured here (smf.vn_group of the configuration).
 */
typedef struct smf_vn_group_s {
    char        *id;
    char        *dnn;
    char        *network_instance;      /* the value that represents the group in the Network Instance IE; default: the id */
    bool        has_s_nssai;
    ogs_s_nssai_t s_nssai;
    uint32_t    max_latency_ms;         /* the latency the members need for the group communication (e.g. 180); 0: no requirement */
} smf_vn_group_t;

typedef struct smf_vn_config_s {
    int             num_of_group;
    smf_vn_group_t  group[SMF_VN_MAX_GROUP];
} smf_vn_config_t;

/* The 5G VN group state of a PDU session: the N4 rules that belong to the service and the text of their SDF filters */
typedef struct smf_vn_sess_s {
    const smf_vn_group_t    *group;     /* NULL: the session is not a member */

    ogs_pfcp_pdr_t          *pdr[SMF_VN_MAX_PDR];
    int                     num_of_pdr;
    ogs_pfcp_far_t          *far;
    ogs_pfcp_far_t          *control_far;   /* IP Multicast Accept, for the PDRs of the IGMP and the MLD messages of the member */

    char                    *flow[SMF_VN_MAX_FLOW_TEXT];
    int                     num_of_flow;
} smf_vn_sess_t;

/* smf.vn_group of the configuration */
int smf_vn_parse_config(ogs_yaml_iter_t *iter);
void smf_vn_config_final(void);
smf_vn_config_t *smf_vn_config(void);

/* The group whose DNN and S-NSSAI the PDU session has, NULL if the session is a member of none */
const smf_vn_group_t *smf_vn_group_of(struct smf_sess_s *sess);

/*
 * The PDRs and the FAR of a member: all traffic of the UEs of the group (their addresses, and the multicast and broadcast addresses)
 * goes to the UPF internal interface, and the traffic that comes from it for this UE goes to the UE. Returns true when the session is a
 * member and its rules are in the PFCP session (for its Session Establishment Request).
 */
bool smf_vn_provision(struct smf_sess_s *sess, struct smf_bearer_s *qos_flow);

/* The packet delay budget (ms) of the standardised 5QI \p qi (Table 5.7.4-1 of TS 23.501), 0 if the 5QI is not standardised */
uint32_t smf_vn_5qi_pdb(uint8_t qi);

/*
 * The Non-GBR 5QI with the longest packet delay budget that is not above \p max_latency_ms (the one that asks the least of the access
 * network, and of the lowest priority when several have that budget), 0 if no standardised Non-GBR 5QI has a budget that short.
 */
uint8_t smf_vn_5qi_for_latency(uint32_t max_latency_ms);

/*
 * The default QoS flow of a member session carries the group traffic: a 5QI whose packet delay budget is longer than the latency that
 * the group needs is replaced by the 5QI that meets it.
 */
void smf_vn_apply_latency(struct smf_sess_s *sess);

/* The rules leave the PFCP session (the PFCP session is deleted or its QoS flows are rebuilt) */
void smf_vn_remove(struct smf_sess_s *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_VN_GROUP_H */
