/*
 * Namf_EventExposure service of the AMF (TS 29.518 clause 5.3 and 6.2): the subscriptions of the NF service consumers
 * (the SMF for the UE moving in or out of an Area Of Interest, TS 23.247 clauses 7.2.4.2 and 7.2.4.3) to the events
 * Presence-In-AOI-Report and Location-Report, and the notifications that the AMF sends for them.
 */

#ifndef AMF_NAMF_EVTS_H
#define AMF_NAMF_EVTS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The features of the Namf_EventExposure service that the AMF supports (TS 29.518 V19.8.0 Table 6.2.8-1): ES3XX (4)
 * and MPRA (9); the bit of feature n is 1 << (n - 1) */
#define AMF_EVTS_FEATURE_ES3XX 0x008ULL
#define AMF_EVTS_FEATURE_MPRA 0x100ULL

int amf_namf_evts_handle_subscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
int amf_namf_evts_handle_modify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);
int amf_namf_evts_handle_unsubscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

/* The AMF has become aware of the location of the UE (its User Location Information, its Registration Area) or of its
 * connection management state: the events of the subscriptions that target the UE are evaluated and the reports are
 * notified */
void amf_evts_ue_location_changed(amf_ue_t *amf_ue);

/* The UE context is removed: what the subscriptions kept of the UE goes */
void amf_evts_ue_removed(amf_ue_t *amf_ue);

/* The subscriptions of the AMF that have not expired or ended */
int amf_evts_num_of_subscriptions(void);

void amf_evts_final(void);

#ifdef __cplusplus
}
#endif

#endif /* AMF_NAMF_EVTS_H */
