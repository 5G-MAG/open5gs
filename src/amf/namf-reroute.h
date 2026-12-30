/*
 * Registration with AMF re-allocation (TS 23.502 clause 4.2.2.2.3, TS 29.518 clause 5.2.2.3.5.2).
 *
 * The Initial AMF: the RegistrationContextContainer and the N1MessageNotification that carry the Registration Request and
 * what the Initial AMF knows from the 5G-AN, the asking of the NSSF (Nnssf_NSSelection_Get with the slice information of the
 * Registration) when the AMF cannot serve all the S-NSSAIs of the Requested NSSAI that the subscription permits, the finding
 * of the target AMF and the direct reroute (step 7(A)) to its N1 notification URI.
 *
 * The target AMF: the callback of the N1MessageNotify of the default notification subscription, which takes the Registration
 * Request in clear text as the Initial UE Message of the UE (step 8) and tells the 5G-AN the AMF name of the Initial AMF with
 * the first message.
 *
 * Not part of this file: the reroute via the (R)AN (step 7(B), NGAP Reroute NAS Request).
 */

#ifndef AMF_NAMF_REROUTE_H
#define AMF_NAMF_REROUTE_H

#include "context.h"
#include "model/n1_message_notification.h"
#include "model/registration_context_container.h"
#include "model/authorized_network_slice_info.h"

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

/*
 * The NSSF information that the Initial AMF has obtained (the Allowed NSSAI of the 3GPP access, the Configured NSSAI and the
 * rejected NSSAIs) goes into the RegistrationContextContainer of \p notification; the target AMF Set and the candidate AMFs do
 * not. Nothing is added when \p info is NULL.
 */
void amf_namf_comm_add_nssf_info(
        OpenAPI_n1_message_notification_t *notification, OpenAPI_authorized_network_slice_info_t *info);

/*
 * The complete Registration Request in clear text that the Initial AMF keeps (when it is configured to ask the NSSF) from the
 * decoded message \p registration_request; false when the message cannot be encoded.
 */
bool amf_reroute_save_registration_request(amf_ue_t *amf_ue, ogs_nas_5gs_registration_request_t *registration_request);

/*
 * The Initial AMF asks the NSSF (Nnssf_NSSelection_Get) when it is configured to do so, the Registration Request is kept,
 * and it cannot serve all the S-NSSAIs from the Requested NSSAI that the subscription permits. Returns true when the request
 * has been sent: the Registration then resumes with amf_reroute_handle_nssf_answer(). \p state is the state of the SBI
 * transaction that goes on when it does not reroute.
 */
bool amf_reroute_consult_nssf(amf_ue_t *amf_ue, int state);

/*
 * The answer of the NSSF to the request above. A target AMF Set or candidate AMFs that do not include this AMF start the
 * direct reroute; every other answer lets the Registration go on here.
 */
void amf_reroute_handle_nssf_answer(amf_ue_t *amf_ue, ogs_sbi_message_t *recvmsg);

/* The N1MessageNotify of a Registration with AMF re-allocation, at the target AMF (the callback of the default notification subscription) */
void amf_namf_callback_handle_n1_message_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_REROUTE_H */
