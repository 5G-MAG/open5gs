/*
 * Closed Access Group (CAG) control of the access of a UE, which is also the control of the access of a UE through an MBSR
 * (TS 23.501 clause 5.35A.7 and clause 5.30.3).
 *
 * The CAG information of the subscription (cagData of the Access and Mobility Subscription Data: the Allowed CAG list per PLMN
 * with the time validity information and the CAG-only indication) is kept for the UE, and the AMF verifies, when the UE goes
 * from CM-IDLE to CM-CONNECTED, whether the access through the cell is allowed: the CAG Identifier(s) of the cell come from
 * the NPN Access Information IE of the Initial UE Message.
 *
 * Not part of this file: the Allowed CAG list in the NGAP Mobility Restriction List, the update of the UE with the UE
 * Configuration Update procedure, the release of the NAS signalling connection when the time validity of an entry ends, and
 * the Nudm_SDM_Info acknowledgement of the update of the UE.
 */

#ifndef AMF_CAG_H
#define AMF_CAG_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Keeps a copy of \p cag_data (NULL: the subscription has no CAG information) in place of what the AMF had. */
void amf_ue_set_cag_data(amf_ue_t *amf_ue, OpenAPI_cag_data_t *cag_data);

/* Whether the CAG Identifier \p cag_id is allowed for the UE in the PLMN \p plmn_id at the time \p now: it is in the Allowed
 * CAG list of the PLMN, and its time validity information, if it has any, holds. */
bool amf_ue_cag_id_is_allowed(amf_ue_t *amf_ue, const ogs_plmn_id_t *plmn_id, uint32_t cag_id, ogs_time_t now);

/* Whether the UE is only allowed to access 5GS via CAG cells in the PLMN \p plmn_id. */
bool amf_ue_cag_only(amf_ue_t *amf_ue, const ogs_plmn_id_t *plmn_id);

/*
 * The access of the UE through the cell of \p ran_ue at the time \p now, verified against its CAG information:
 * OGS_5GMM_CAUSE_REQUEST_ACCEPTED when it is allowed, else the 5GMM cause of the rejection of the NAS request: #76 for a UE
 * that supports CAG, and another cause (5GS services not allowed) for a UE that does not.
 * A registration for emergency services is not verified.
 */
ogs_nas_5gmm_cause_t amf_ue_check_cag_access(amf_ue_t *amf_ue, ran_ue_t *ran_ue, ogs_time_t now);

/*
 * The contents of the CAG information list IE (TS 24.501 clause 9.11.3.18A) that gives the UE its CAG information at the time
 * \p now: per PLMN an entry with the CAG-only indication and the CAG Identifiers that are allowed (an entry with time validity
 * information that does not hold is not given). \p size is the size of \p buf.
 * Returns the length of the contents, or -1 when the AMF does not hold the complete CAG information, which is when the UDM has
 * not indicated a change of it (provisioningTime of the cagData is absent): the UDM may then give only what concerns the
 * serving PLMN, and the UE replaces what it has stored with what it is given.
 */
int amf_ue_build_cag_information_list(amf_ue_t *amf_ue, ogs_time_t now, uint8_t *buf, int size);

/*
 * The NGAP Mobility Restriction List IE that gives the NG-RAN node the Allowed CAG list of the UE (Allowed PNI-NPN List of the NPN
 * Mobility Information) for the PLMN the UE is registered through, with the CAG Identifiers that are allowed at the time \p now and
 * the CAG-only indication. NULL when the UE has no CAG Identifier that is allowed then: the NG-RAN node allows access to CAG cells
 * only when it has the list. To be put in the IE of the message (the encoder frees it).
 */
NGAP_MobilityRestrictionList_t *amf_ue_build_mobility_restriction_list(amf_ue_t *amf_ue, ogs_time_t now);

/*
 * Whether the CAG information \p new_data, which is to replace what the UE holds, ends the access that the UE had at the time \p now
 * through the serving PLMN: a CAG Identifier that was allowed no longer is, or the UE is only allowed to access 5GS via CAG cells
 * and was not. Call it before amf_ue_set_cag_data().
 */
bool amf_ue_cag_access_removed(amf_ue_t *amf_ue, OpenAPI_cag_data_t *new_data, ogs_time_t now);

/* The earliest time after \p now at which the evaluation of a time validity of the Allowed CAG list of the serving PLMN changes;
 * 0 if none does. */
ogs_time_t amf_ue_cag_next_validity_change(amf_ue_t *amf_ue, ogs_time_t now);

/* Runs the timer of the AMF to the next time at which the time validity of the Allowed CAG list of the UE changes. */
void amf_cag_schedule_validity(amf_ue_t *amf_ue);

/* The timer has run out: the UE and the NG-RAN node are updated (or the NAS signalling connection released) as the change of the
 * time validity requires, and the timer runs to the next change. */
void amf_cag_validity_expired(amf_ue_t *amf_ue);

/* The UDM has indicated that the CAG information of the UE changed (\p access_removed: an access of the UE ended): the UE is
 * updated with the UE Configuration Update procedure. */
int amf_cag_update_ue(amf_ue_t *amf_ue, bool access_removed);

/* The UE has acknowledged the CAG information that the AMF gave it: the UDM is told (Nudm_SDM_Info), and the NAS signalling
 * connection is released if an access ended. */
int amf_cag_ue_acknowledged(amf_ue_t *amf_ue);
/* Whether \p message is the answer of the UDM to the acknowledgement of the CAG information */
bool amf_cag_is_ack_response(const ogs_sbi_message_t *message);

/*
 * The Service Request of the UE is rejected for the CAG restrictions: the Service Reject with \p gmm_cause, and the release of
 * the NAS signalling connection (the AN release). The UE stays registered.
 */
int amf_cag_reject_service_request(ran_ue_t *ran_ue, amf_ue_t *amf_ue, ogs_nas_5gmm_cause_t gmm_cause);

#ifdef __cplusplus
}
#endif

#endif /* AMF_CAG_H */
