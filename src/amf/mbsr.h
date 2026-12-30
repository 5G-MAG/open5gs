/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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


#ifndef AMF_MBSR_H
#define AMF_MBSR_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Mobile Base Station Relays, a UE with a mobile IAB-node (TS 23.501 V19.9.0 clause 5.35A) */

/*
 * Whether the subscription lets the UE operate as an MBSR in \p tai at \p now. \p change, if not NULL, is the next
 * instant when the time restrictions may give another answer, or 0.
 */
bool amf_mbsr_allowed(const OpenAPI_mbsr_operation_allowed_t *subscription,
        const ogs_5gs_tai_t *tai, ogs_time_t now, ogs_time_t *change);

/* The UE sends a REGISTRATION REQUEST, with the mobile IAB-indication of its NG-RAN node or without it */
void amf_mbsr_registering(amf_ue_t *amf_ue, bool mobile_iab);
/* [Implementation-defined] Jaime (UPV): TS 23.501 V19.9.0 clause 5.35A.4 gives no cause: "The AMF may reject the
 * Registration (if the PLMN does not allow the MBSR IAB-UE to be registered in the PLMN)." The cause #36 is for the
 * IAB-nodes only. */
#define AMF_MBSR_REJECT_CAUSE OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED
/* Whether the PLMN does not let an MBSR that is not authorized register. A UE without a subscription is not authorized:
 * it is asked once the UDM has answered. */
bool amf_mbsr_registration_refused(amf_ue_t *amf_ue);
/* Decides on the authorization that the REGISTRATION ACCEPT gives */
void amf_mbsr_authorize(amf_ue_t *amf_ue);

/*
 * The authorization of a registered MBSR may have changed: tells it, and the NG-RAN, if so. Looks again when a time
 * restriction starts or ends.
 */
void amf_mbsr_check(amf_ue_t *amf_ue);
/* Applies a change of the Access and Mobility Subscription Data; OGS_ERROR if it is of the MBSR and cannot be applied */
int amf_mbsr_apply_change(amf_ue_t *amf_ue, const OpenAPI_change_item_t *change, bool *changed);
/* \p amf_ue is NULL if the UE context has gone */
void amf_mbsr_timer_expired(amf_ue_t *amf_ue);

/* The network deregisters the UE. True if it is to be done later: its NG-RAN node moves the UEs of an MBSR first. */
bool amf_mbsr_deregistering(amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e reason, ogs_nas_5gmm_cause_t gmm_cause);
/* The NG-RAN node asks for the release of the UE. True if it was awaited to deregister the UE, which starts. */
bool amf_mbsr_released_by_the_node(amf_ue_t *amf_ue, const NGAP_Cause_t *cause);

/* Whether it operates without PDU sessions (TS 23.501 V19.9.0 clause 5.35A.3.4): the ones that a node sends are not
 * such */
bool amf_mbsr_without_pdu_session(amf_ue_t *amf_ue);

/* Leaves in \p tai, the \p num TAIs of a Registration Area, those of one for the MBSR; returns their number */
int amf_mbsr_registration_area(amf_ue_t *amf_ue, ogs_5gs_tai_t *tai, int num);

#ifdef __cplusplus
}
#endif

#endif /* AMF_MBSR_H */
