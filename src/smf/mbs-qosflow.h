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

#ifndef SMF_MBS_QOSFLOW_H
#define SMF_MBS_QOSFLOW_H

#include "context.h"
#include "mbs-ctxcons.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The QoS flows of a PDU session that are dedicated for multicast: for each QoS flow of a multicast MBS session that the PDU session
 * joined, a unicast QoS flow of the PDU session with an unused QFI and the QoS of the multicast QoS flow (the associated QoS flow). The
 * UE is given it in the Authorized QoS flow descriptions IE, the NG-RAN node in the mapping between the multicast QoS flow and the
 * associated unicast QoS flow, and the data of the session goes over it when the NG-RAN node does not support MBS.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3; 3GPP TS 24.501 V19.9.0, clause 6.3.2.2.
 */

/* What the UE and the NG-RAN node are to be told of the flow, and what they have been told */
typedef enum smf_mbs_assoc_flow_state_e {
    SMF_MBS_ASSOC_FLOW_TO_CREATE = 1,   /* the flow is new, no message has given it yet */
    SMF_MBS_ASSOC_FLOW_ACTIVE,          /* the UE and the NG-RAN node have it */
    SMF_MBS_ASSOC_FLOW_TO_DELETE,       /* it goes, no message has told that yet */
    SMF_MBS_ASSOC_FLOW_TO_MODIFY,       /* the UE and the NG-RAN node have it, with a QoS that is not the one of the multicast QoS flow any more */
} smf_mbs_assoc_flow_state_e;

typedef struct smf_mbs_assoc_flow_s {
    ogs_lnode_t lnode;
    ogs_tmgi_t tmgi;                    /* of the multicast MBS session (the service ID is a copy) */
    uint8_t mbs_qfi;                    /* the QFI of the multicast QoS flow */
    uint8_t qfi;                        /* the QFI of the associated unicast QoS flow, one that the PDU session had no use for */
    uint8_t *qfi_node;                  /* of the QFI pool of the PDU session */
    ogs_qos_t qos;                      /* 5QI, ARP and, for a GBR flow, GFBR and MFBR in the downlink, those of the multicast QoS flow */
    bool has_max_packet_loss_rate_dl;   /* a GBR flow with the Maximum Packet Loss Rate in the downlink (tenth of percent) of the multicast QoS flow */
    uint16_t max_packet_loss_rate_dl;
    smf_mbs_assoc_flow_state_e state;
    bool ngran_missing;                 /* the last PDU Session Resource Setup Request Transfer left the flow out (the multicast MBS session was
                                         * inactive and the NG-RAN node does not support MBS), so the NG-RAN node does not have it yet */
} smf_mbs_assoc_flow_t;

/* The most flows a PDU session is given: the QFI has 6 bits and 0 is not used, so a PDU session has up to OGS_MAX_QOS_FLOW_ID QoS flows, one
 * of them the default QoS flow (the messages hold as many descriptions as that). The QFI pool of the PDU session is what gives out the rest.
 * Basis: 3GPP TS 24.501 V19.9.0, clause 9.11.4.12. */
#define SMF_MBS_ASSOC_FLOW_MAX (OGS_MAX_QOS_FLOW_ID - 1)

/* Whether the 5QI is a standardized one of a GBR or a delay-critical GBR QoS flow.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.7.4. */
bool smf_mbs_five_qi_is_gbr(uint8_t five_qi);

/*
 * The Maximum Packet Loss Rate in the downlink (in tenth of percent, 0 to 1000) of a GBR QoS flow, by its 5QI: the operator's table
 * (smf.mbsMaxPacketLossRate), because no specification names a value per 5QI and the MBS service information of the AF gives none. A GBR flow
 * of which the 5QI is not in the table has none, and with an empty table (the default) no flow has one. configure() adds an entry
 * (\p five_qi 1 to 255, \p rate 0 to 1000) and returns false for one that is not valid.
 * Basis: 3GPP TS 23.501 V19.9.0, clause 5.7.2.8; 3GPP TS 38.413 V19.4.0, clauses 9.3.1.10 and 9.3.1.79.
 */
bool smf_mbs_packet_loss_rate_configure(const char *five_qi, const char *rate);
void smf_mbs_packet_loss_rate_reset(void);
bool smf_mbs_packet_loss_rate_of(uint8_t five_qi, uint16_t *rate);

/* Whether the flow has the GFBR and the MFBR of a GBR QoS flow (qos.gbr.downlink and qos.mbr.downlink; those in the uplink are 0) */
bool smf_mbs_assoc_flow_is_gbr(const smf_mbs_assoc_flow_t *flow);

/* Whether the multicast MBS session of the TMGI is in Inactive state: it is one that this SMF holds (as the MB-SMF), or the SMF holds the context
 * of the session of another MB-SMF */
bool smf_mbs_session_inactive(const ogs_tmgi_t *tmgi);

/*
 * Whether the flow is left out of the N2 SM information that activates the user plane of the PDU session (the Service Request): the
 * multicast MBS session of the flow is in Inactive state and the NG-RAN node of the PDU session does not support MBS. The N2 SM
 * information that activates the multicast MBS session gives such a flow to the NG-RAN node later (smf_mbs_assoc_flows_count_missing()).
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.8.
 */
bool smf_mbs_assoc_flow_held_back(smf_sess_t *sess, const smf_mbs_assoc_flow_t *flow);

/* The flows that the NG-RAN node has not got (ngran_missing) and that are not held back (any more): the next PDU Session Resource Modify
 * Request Transfer gives them to it, and clears the mark. The flows that are to be deleted are not counted. */
int smf_mbs_assoc_flows_count_missing(smf_sess_t *sess);

/* The PDU session joined the multicast MBS session: each of its multicast QoS flows that the PDU session has no flow for gets one (to be
 * created, nothing is sent here). \p flows is the list of the session: smf_mbs_qos_flow_t of an MBS session this SMF holds, or
 * smf_mbs_cons_flow_t of the context of another MB-SMF. Returns the number of flows added. */
int smf_mbs_assoc_flows_join(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows);
int smf_mbs_assoc_flows_join_cons(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows);

/* The QoS flows of the multicast MBS session changed (an update of its QoS): the flows of the PDU session follow them. A multicast QoS flow
 * that is new gets a flow to create, one whose QoS changed has its flow to modify (a flow that no message has given keeps being created, with the
 * new QoS), and a flow whose multicast QoS flow is gone is to be deleted (one that no message has given goes at once). \p flows is as for
 * smf_mbs_assoc_flows_join(). Returns the number of flows that changed.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.6. */
int smf_mbs_assoc_flows_update(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows);
int smf_mbs_assoc_flows_update_cons(smf_sess_t *sess, const ogs_tmgi_t *tmgi, ogs_list_t *flows);

/* The PDU session leaves the multicast MBS session (or is removed from it): its flows go. A flow that no message has given goes at once, the
 * others are to be deleted. Returns the number of flows that are to be deleted. */
int smf_mbs_assoc_flows_leave(smf_sess_t *sess, const ogs_tmgi_t *tmgi);

/* The flows that the UE and the NG-RAN node have (no message is to give them any more) of the multicast MBS sessions that \p select picks, by
 * their TMGI, are to be deleted. Returns the number of flows that are to be deleted. */
typedef bool (*smf_mbs_assoc_flow_select_f)(const ogs_tmgi_t *tmgi);
int smf_mbs_assoc_flows_release_if(smf_sess_t *sess, smf_mbs_assoc_flow_select_f select);

/* The NG-RAN node rejected the QoS flow with the QFI (it failed to set it up or to add it): a flow dedicated for multicast is released, the UE is
 * to be told (the flow is to be deleted; one that no message has given the UE is freed at once). Returns true when the flow is to be deleted.
 * Basis: 3GPP TS 23.502 V19.10.0, clauses 4.3.2.2.1 and 4.3.3.2. */
bool smf_mbs_assoc_flow_rejected(smf_sess_t *sess, uint8_t qfi);

smf_mbs_assoc_flow_t *smf_mbs_assoc_flow_find(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint8_t mbs_qfi);
smf_mbs_assoc_flow_t *smf_mbs_assoc_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi);
int smf_mbs_assoc_flows_count(smf_sess_t *sess, smf_mbs_assoc_flow_state_e state);

/* The messages that carry what is to be created, modified and deleted have been built: the flows to create and to modify are active, those to
 * delete are gone. */
void smf_mbs_assoc_flows_confirm(smf_sess_t *sess);

/* The PDU session goes (before its QFI pool does) */
void smf_mbs_assoc_flows_remove_all(smf_sess_t *sess);

bool smf_mbs_tmgi_equal(const ogs_tmgi_t *a, const ogs_tmgi_t *b);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_QOSFLOW_H */
