/*
 * The AMF set and the broadcast MBS session contexts (TS 23.527 V19.5.0 clause 8.3.2.4, "Selecting an alternative AMF for a
 * Broadcast MBS Session at AMF failure"): the AMF that holds the context of a broadcast MBS session keeps a copy of it in
 * the other AMFs of its AMF set, and when it fails one of them, selected by a mechanism of this AMF, becomes the AMF of the
 * session and tells the MB-SMF with a Namf_MBSBroadcast_ContextStatusNotify that has an operation event of the type
 * AMF_CHANGE and its own NF instance ID as amfId (TS 29.518 V19.8.0 clause 5.6.2.5, table 6.5.6.2.8-1).
 *
 * The copies are an implementation specific mechanism of the AMF, as the clause says: the AMF sends the other AMFs of its set
 * a PUT of /namf-mbs-bc/v1/mbs-contexts/{mbsContextRef}/replica with the state of the context as JSON (a DELETE of the same
 * resource ends the copy). The AMFs of the set are those that the NRF has told this AMF of (NF status notifications of the
 * type AMF), and whose NF profile has the AMF set and the AMF region of this AMF.
 */

#ifndef AMF_NAMF_MBS_SET_H
#define AMF_NAMF_MBS_SET_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The name of the resource of the copy of a context, below /mbs-contexts/{mbsContextRef} */
#define AMF_MBS_SET_RESOURCE_NAME_REPLICA "replica"

/* The state of the context \p mbs_context is sent to the other AMFs of the AMF set that are known, as it is now (a context of
 * this AMF, not a copy). Called when a context has been created or changed. */
void amf_mbs_set_context_changed(amf_mbs_context_t *mbs_context);

/* The context \p mbs_context ends in this AMF: the AMFs that hold a copy of it forget it. Called before it is removed. */
void amf_mbs_set_context_ended(amf_mbs_context_t *mbs_context);

/* Whether the request \p message is for the resource of the copy of a context: PUT or DELETE of
 * /namf-mbs-bc/v1/mbs-contexts/{mbsContextRef}/replica */
bool amf_mbs_set_is_replica_request(const ogs_sbi_message_t *message);

/* The PUT (store the copy of a context) or the DELETE (forget it) of an AMF of the set, on the resource of the copy. \p
 * content is the body of the PUT. Returns true when the request was answered with a success. */
bool amf_namf_handle_mbs_broadcast_replica(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content);

/* The NRF told this AMF that the NF instance \p instance_id is registered (\p registered) or gone: a new AMF of the set gets
 * the contexts of this AMF; when an AMF is gone, the copies of its contexts are taken over by the AMF that is selected. */
void amf_mbs_set_nf_status(const char *instance_id, bool registered);

/* The NRF's NF status notification \p notification was handled (\p handled: the NF instances of this AMF are changed as it says):
 * amf_mbs_set_nf_status() for an AMF that is registered, or for an NF instance that is gone, which is known to this AMF or not (an
 * AMF that registered before this AMF subscribed is not, and its contexts are taken over when it is gone all the same). */
void amf_mbs_set_nf_status_notified(const OpenAPI_notification_data_t *notification, bool handled);

/* This AMF becomes the AMF of the context \p mbs_context, which is a copy of the context of another AMF: it is no copy any
 * more, and the NG-RAN nodes that serve its service area are the ones that hold the session. When \p report is true the
 * MB-SMF is told with a ContextStatusNotify that has the operation event AMF_CHANGE (a takeover that this AMF decided on); it
 * is not when the MB-SMF itself chose this AMF with a ContextUpdate or a ContextRelease. */
void amf_mbs_context_take_over(amf_mbs_context_t *mbs_context, bool report);

/* Nothing is sent to other AMFs any more (the AMF closes) */
void amf_mbs_set_final(void);

/* The NF instance IDs of the AMFs of the set that are known (not this one): the ones the contexts are sent to. Fills \p ids
 * (owned by the NF instances) with at most \p max and returns how many. */
int amf_mbs_set_peers(const char **ids, int max);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_MBS_SET_H */
