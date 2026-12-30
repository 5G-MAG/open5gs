/*
 * Registration with AMF re-allocation, the side of the Initial AMF: the RegistrationContextContainer and the
 * N1MessageNotification that carry the Registration Request and what the Initial AMF knows from the 5G-AN to the target
 * AMF (TS 29.518 clause 5.2.2.3.5.2). The deciding step (the Nnssf_NSSelection answer that names the target AMF) and the
 * sending of the notification are not part of this file.
 */

#ifndef AMF_NAMF_REROUTE_H
#define AMF_NAMF_REROUTE_H

#include "context.h"
#include "model/n1_message_notification.h"
#include "model/registration_context_container.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The RegistrationContextContainer of the UE \p ran_ue that is registering through the NG-RAN node of \p ran_ue: the access
 * type, the RAN UE NGAP ID, the Global RAN Node ID, the AMF name and the AMF UE NGAP ID of this (initial) AMF, the user
 * location and the N2 address of the NG-RAN node, and the node indication: mbsrNodeInd is true when the NG-RAN node is an
 * MBSR (the Mobile IAB Node Indication of the Initial UE Message) and iabNodeInd is then absent.
 * \p ue_context is the UeContext of the UE; the container owns it from the call on (the free of the container frees it).
 * NULL when \p ue_context is NULL or the NG-RAN node has no usable Global RAN Node ID.
 */
OpenAPI_registration_context_container_t *amf_namf_comm_build_registration_context_container(
        ran_ue_t *ran_ue, OpenAPI_ue_context_t *ue_context);

/*
 * The N1MessageNotification that the Initial AMF sends to the target AMF: the N1 message class 5GMM, the content id of the
 * binary part with the Registration Request, and the RegistrationContextContainer of \p ran_ue (see above).
 * The notification owns \p ue_context from the call on. NULL as above.
 */
OpenAPI_n1_message_notification_t *amf_namf_comm_build_n1_message_notification(
        ran_ue_t *ran_ue, OpenAPI_ue_context_t *ue_context, const char *n1_content_id);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_REROUTE_H */
