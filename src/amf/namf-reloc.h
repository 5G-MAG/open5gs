/*
 * The target AMF of an N2 based handover with AMF relocation: Namf_Communication_CreateUEContext (TS 29.518 clause
 * 5.2.2.2.3) for the UE context of an MBSR that operates without PDU sessions (TS 23.501 clause 5.35A.3.4).
 */

#ifndef AMF_NAMF_RELOC_H
#define AMF_NAMF_RELOC_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The PUT request of the source AMF on the individual ueContext resource: the target AMF creates the UE context and asks
 * the target NG-RAN node for the handover, and answers the source AMF when the target NG-RAN node has answered. */
int amf_namf_comm_handle_create_ue_context(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The HANDOVER REQUEST ACKNOWLEDGE of the target NG-RAN node arrived (\p target_to_source is its Target to Source
 * Transparent Container): the 201 Created answer of the pending CreateUEContext request */
int amf_namf_comm_send_ue_context_created(
        amf_ue_t *amf_ue, const OCTET_STRING_t *target_to_source);

/* The HANDOVER NOTIFY of the target NG-RAN node arrived: the N2 Information Notification with the reason
 * HANDOVER_COMPLETED to the N2 notification URI of the source AMF */
int amf_namf_comm_send_handover_completed(amf_ue_t *amf_ue);

/* The target NG-RAN node refused the handover: the 403 Forbidden answer of the pending CreateUEContext request */
int amf_namf_comm_send_ue_context_create_error(amf_ue_t *amf_ue);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_RELOC_H */
