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

#ifndef SMF_MBS_ASSOC_H
#define SMF_MBS_ASSOC_H

#include "context.h"
#include "mbs-nas.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What a PDU session holds of the multicast MBS sessions it joined.
 *
 * TS 23.247 V19.3.0 clause 3.1: “A unicast QoS Flow that belongs to the associated PDU Session and is used for 5GC Individual MBS traffic delivery method.”
 *
 * Only state is here: mbs-individual.c tells the UE, the NG-RAN and the UPF.
 */

/* An associated QoS flow, dedicated for the data of one QoS flow of the MBS session */
typedef struct smf_mbs_assoc_flow_s {
    ogs_lnode_t lnode;

    smf_mbs_qos_flow_t mbs;     /* the QFI and the QoS of the MBS QoS flow; only the values, no list nor pointer */
    uint8_t *qfi_node;          /* of the QFIs of the PDU session */
    uint8_t qfi;

    bool removing;              /* the MBS session has it no more: freed once the UE and the NG-RAN are told */

    bool in_ue;
    bool changed_in_ue;         /* the UE has an earlier QoS */
    bool ue_told_by_ran;        /* the NG-RAN has yet to say whether it gave the UE the last command; before it, the UE was: */
    bool was_in_ue, was_changed_in_ue;

    enum {
        SMF_MBS_FLOW_NOT_IN_RAN = 0,
        SMF_MBS_FLOW_SENT_TO_RAN,
        SMF_MBS_FLOW_IN_RAN,
        SMF_MBS_FLOW_REFUSED_BY_RAN,
    } ran;
    bool changed_in_ran;        /* the NG-RAN has an earlier QoS */
    bool modified_in_ran;       /* the NG-RAN had it before the last request, and keeps it if it refuses */
    bool in_setup_request;      /* the last set up of the PDU session that an NG-RAN node was asked for has it */
    bool in_target_ran;         /* accepted by the target of the N2 handover that is being prepared */

    /* the rules of the UPF, NULL without 5GC Individual MBS traffic delivery */
    ogs_pfcp_pdr_t *pdr;
    ogs_pfcp_qer_t *qer;
    ogs_pfcp_urr_t *urr;
    bool changed_in_upf;
    bool dropped;               /* with the FAR that drops, not that of the PDU session */
    bool far_refused;           /* the UPF did not take the change of the FAR: the rules are to go */
    uint32_t far_xid;           /* the request with that change, while it is not answered */
    uint32_t n4_xid;            /* the request that made them, while it is not answered */
    bool refused_by_upf;
    bool with_known_tunnel;     /* the request named the N19mb DL tunnel that the SMF knew */
} smf_mbs_assoc_flow_t;

typedef struct smf_mbs_assoc_s {
    ogs_lnode_t lnode;

    ogs_pool_id_t mbs_sess_id;
    ogs_tmgi_t tmgi;
    char nid[OGS_NID_STRLEN+1];     /* of the MBS session, empty without one */
    bool has_area_session_id;
    uint16_t area_session_id;

    bool active;                /* the activity status of the MBS session */
    bool outside;               /* the UE is out of the MBS service area of the MBS session */
    bool leaving;               /* the PDU session is no more in the MBS session */
    bool ran_informed;          /* the NG-RAN node that serves the UE has the MBS session of the PDU session */
    bool ran_lacks_assistance_info;     /* but not its MBS assistance information */
    bool ran_to_answer;         /* it was given the MBS session with a modification that it has not answered */
    bool ran_refused;           /* that modification */
    bool multicast_changed;     /* the UPF is to join another low layer SSM */

    bool in_setup_request;      /* as that of the QoS flows */

    ogs_list_t flow_list;
} smf_mbs_assoc_t;

/* The most associated QoS flows of a PDU session: the QERs that its other QoS flows leave */
#define SMF_MBS_MAX_ASSOC_FLOW (OGS_MAX_NUM_OF_QER - OGS_MAX_NUM_OF_BEARER)

smf_mbs_assoc_t *smf_mbs_assoc_find(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
/* The one that an entry of a Requested MBS container, or a removal, is about; NULL for none */
smf_mbs_assoc_t *smf_mbs_assoc_find_by_info(smf_sess_t *sess, const smf_mbs_nas_session_info_t *info);

/* The association of \p sess with \p mbs_sess, made if there is none, with the QoS flows that the MBS session has now (none
 * when the SMF does not prepare 5GC Individual MBS traffic delivery) */
smf_mbs_assoc_t *smf_mbs_assoc_set(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
/* The PDU session goes on in another part of a location dependent MBS session */
void smf_mbs_assoc_move(smf_sess_t *sess, smf_mbs_sess_t *from, smf_mbs_sess_t *to);
/* The PDU session leaves the MBS session: its QoS flows are to be removed */
void smf_mbs_assoc_leave(smf_mbs_assoc_t *assoc);
/* Every association is as the MBS sessions that the PDU session joined are now */
void smf_mbs_assoc_sync(smf_sess_t *sess);

/* The UE is no longer in 5GS: it and the NG-RAN hold nothing of the association, and the PDU session leaves the MBS session */
void smf_mbs_assoc_leave_locally(smf_mbs_assoc_t *assoc);

/* The NG-RAN is to have the QoS flow */
bool smf_mbs_assoc_flow_wanted_in_ran(smf_sess_t *sess, const smf_mbs_assoc_t *assoc, const smf_mbs_assoc_flow_t *flow);
/* What a PDU session modification is to tell the NG-RAN of the QoS flow */
bool smf_mbs_assoc_flow_to_add_in_ran(smf_sess_t *sess, const smf_mbs_assoc_t *assoc, const smf_mbs_assoc_flow_t *flow);
bool smf_mbs_assoc_flow_to_release_in_ran(smf_sess_t *sess, const smf_mbs_assoc_t *assoc, const smf_mbs_assoc_flow_t *flow);

/* A set up of the PDU session is asked for, with every association and the QoS flows that the NG-RAN is to have */
void smf_mbs_assoc_in_setup_request(smf_sess_t *sess);

/* The UE (\p ue) and the NG-RAN (\p ran) have been sent the changes of the association; what is removed and no longer held by
 * either, nor by the UPF, is freed, and \p assoc with it */
void smf_mbs_assoc_signalled(smf_sess_t *sess, smf_mbs_assoc_t *assoc, bool ue, bool ran);
/* The NG-RAN answered the last request: \p forwarded, the UE got the command that went with it, else it has what it had */
void smf_mbs_assoc_ue_told(smf_sess_t *sess, bool forwarded);
/* Frees what is removed and nobody holds */
void smf_mbs_assoc_clean(smf_sess_t *sess);

smf_mbs_assoc_flow_t *smf_mbs_assoc_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi);

/* The rules of the UPF for the QoS flow are gone */
void smf_mbs_assoc_flow_remove_rules(smf_mbs_assoc_flow_t *flow);

void smf_mbs_assoc_remove_all(smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_ASSOC_H */
