/*
 * Copyright (C) 2019-2022 by Sukchan Lee <acetcom@gmail.com>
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

#include "context.h"

static amf_timer_cfg_t g_amf_timer_cfg[MAX_NUM_OF_AMF_TIMER] = {
    /* Paging procedure for EPS services initiated */
    [AMF_TIMER_T3513] =
        { .have = true, .max_count = 2, .duration = ogs_time_from_sec(2) },

    /* DEREGISTRATION REQUEST sent */
    [AMF_TIMER_T3522] =
        { .have = true, .max_count = 4, .duration = ogs_time_from_sec(3) },

    /* REGISTRATION ACCEPT sent */
    [AMF_TIMER_T3550] =
        { .have = true, .max_count = 4, .duration = ogs_time_from_sec(6) },

    /* CONFIGURATION UPDATE COMMAND sent */
    [AMF_TIMER_T3555] =
        { .have = true, .max_count = 4, .duration = ogs_time_from_sec(6) },

    /* AUTHENTICATION REQUEST sent
     * SECURITY MODE COMMAND sent */
    [AMF_TIMER_T3560] =
        { .have = true, .max_count = 4, .duration = ogs_time_from_sec(6) },

    /* IDENTITY REQUEST sent */
    [AMF_TIMER_T3570] =
        { .have = true, .max_count = 4, .duration = ogs_time_from_sec(3) },

    [AMF_TIMER_NG_HOLDING] =
        { .have = true, .duration = ogs_time_from_sec(30) },

    /* MULTICAST GROUP PAGING sent, unless amf.mbs.paging_strategy says another. [Implementation-defined] Jaime (UPV): TS 23.247 V19.3.0 clause 7.2.5.2 NOTE 1 leaves the
     * paging strategy to the AMF. The group is paged three times, each with the time of a default paging cycle (2.56 s at
     * most) and of the access of the UE, before the UEs that did not answer are reported. */
    [AMF_TIMER_MBS_GROUP_PAGING] =
        { .have = true, .max_count = 2, .duration = ogs_time_from_sec(5) },

    /* N2 message of an N2MessageTransfer sent. [Implementation-defined] Jaime (UPV): no clause gives the NG-RAN nodes a
     * time to answer it; this one ends before the consumer stops waiting for the response. */
    [AMF_TIMER_MBS_TRANSFER] =
        { .have = true, .duration = ogs_time_from_sec(5) },
};

amf_timer_cfg_t *amf_timer_cfg(amf_timer_e id)
{
    ogs_assert(id < MAX_NUM_OF_AMF_TIMER);
    if (g_amf_timer_cfg[id].have != true) {
        ogs_fatal("No timer[%d] configuration", id);
        ogs_assert_if_reached();
    }
    return &g_amf_timer_cfg[id];
}

const char *amf_timer_get_name(int timer_id)
{
    switch (timer_id) {
    case OGS_TIMER_NF_INSTANCE_REGISTRATION_INTERVAL:
        return OGS_TIMER_NAME_NF_INSTANCE_REGISTRATION_INTERVAL;
    case OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL:
        return OGS_TIMER_NAME_NF_INSTANCE_HEARTBEAT_INTERVAL;
    case OGS_TIMER_NF_INSTANCE_NO_HEARTBEAT:
        return OGS_TIMER_NAME_NF_INSTANCE_NO_HEARTBEAT;
    case OGS_TIMER_NF_INSTANCE_VALIDITY:
        return OGS_TIMER_NAME_NF_INSTANCE_VALIDITY;
    case OGS_TIMER_SUBSCRIPTION_VALIDITY:
        return OGS_TIMER_NAME_SUBSCRIPTION_VALIDITY;
    case OGS_TIMER_SUBSCRIPTION_PATCH:
        return OGS_TIMER_NAME_SUBSCRIPTION_PATCH;
    case OGS_TIMER_SBI_CLIENT_WAIT:
        return OGS_TIMER_NAME_SBI_CLIENT_WAIT;
    case AMF_TIMER_NG_DELAYED_SEND:
        return "AMF_TIMER_NG_DELAYED_SEND";
    case AMF_TIMER_MBS_RESPONSE:
        return "AMF_TIMER_MBS_RESPONSE";
    case AMF_TIMER_MBS_REESTABLISH:
        return "AMF_TIMER_MBS_REESTABLISH";
    case AMF_TIMER_MBS_GROUP_PAGING:
        return "AMF_TIMER_MBS_GROUP_PAGING";
    case AMF_TIMER_MBS_TRANSFER:
        return "AMF_TIMER_MBS_TRANSFER";
    case AMF_TIMER_EVTS:
        return "AMF_TIMER_EVTS";
    case AMF_TIMER_MBSR:
        return "AMF_TIMER_MBSR";
    case AMF_TIMER_T3513:
        return "AMF_TIMER_T3513";
    case AMF_TIMER_T3522:
        return "AMF_TIMER_T3522";
    case AMF_TIMER_T3550:
        return "AMF_TIMER_T3550";
    case AMF_TIMER_T3555:
        return "AMF_TIMER_T3555";
    case AMF_TIMER_T3560:
        return "AMF_TIMER_T3560";
    case AMF_TIMER_T3570:
        return "AMF_TIMER_T3570";
    case AMF_TIMER_NG_HOLDING:
        return "AMF_TIMER_NG_HOLDING";
    case AMF_TIMER_MOBILE_REACHABLE:
        return "AMF_TIMER_MOBILE_REACHABLE";
    case AMF_TIMER_IMPLICIT_DEREGISTRATION:
        return "AMF_TIMER_IMPLICIT_DEREGISTRATION";
    default: 
        break;
    }

    ogs_error("Unknown Timer[%d]", timer_id);
    return "UNKNOWN_TIMER";
}

void amf_timer_ng_delayed_send(void *data)
{
    int rv;
    amf_event_t *e = data;
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_NG_DELAYED_SEND;

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_timer_delete(e->timer);
        ogs_event_free(e);
    }
}

static void gmm_timer_event_send(
        amf_timer_e timer_id, void *data)
{
    int rv;
    amf_event_t *e = NULL;

    ogs_assert(data);

    e = amf_event_new(AMF_EVENT_5GMM_TIMER);
    ogs_assert(e);
    e->h.timer_id = timer_id;
    e->amf_ue_id = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d in %s",
                (int)rv, amf_timer_get_name(timer_id));
        ogs_event_free(e);
    }
}

void amf_timer_t3513_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_T3513, data);
}
void amf_timer_t3522_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_T3522, data);
}
void amf_timer_t3550_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_T3550, data);
}
void amf_timer_t3555_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_T3555, data);
}
void amf_timer_t3560_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_T3560, data);
}
void amf_timer_t3570_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_T3570, data);
}

void amf_timer_ng_holding_timer_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    ogs_assert(data);

    e = amf_event_new(AMF_EVENT_NGAP_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_NG_HOLDING;
    e->ran_ue_id = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}

void amf_timer_mobile_reachable_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_MOBILE_REACHABLE, data);
}

void amf_timer_implicit_deregistration_expire(void *data)
{
    gmm_timer_event_send(AMF_TIMER_IMPLICIT_DEREGISTRATION, data);
}

/*
 * The maximum response time of a broadcast MBS session context has elapsed (TS 29.518 V18.14.0 cl. 5.6.2.2). \p data
 * is the index of the context; the context may be gone by the time the event is handled.
 */
void amf_timer_mbs_response_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    e = amf_event_new(AMF_EVENT_MBS_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_MBS_RESPONSE;
    e->mbs_context_index = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}

/*
 * The time after which the session is established again in the NG-RANs that asked for its release has elapsed
 * (amf.mbs.reestablish_after). \p data is the index of the context; the context may be gone by the time the event is
 * handled.
 */
void amf_timer_mbs_reestablish_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    e = amf_event_new(AMF_EVENT_MBS_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_MBS_REESTABLISH;
    e->mbs_context_index = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}

/* The UEs of a multicast group paging had their time to answer. \p data is the id of the paging, which may be gone by the
 * time the event is handled. */
void amf_timer_mbs_group_paging_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    e = amf_event_new(AMF_EVENT_MBS_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_MBS_GROUP_PAGING;
    e->mbs_group_paging_id = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}

/* The NG-RAN nodes had their time to answer an N2MessageTransfer. \p data is the id of the transfer, which may be gone by
 * the time the event is handled. */
void amf_timer_mbs_transfer_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    e = amf_event_new(AMF_EVENT_MBS_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_MBS_TRANSFER;
    e->mbs_comm_transfer_id = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}

/* A Namf_EventExposure subscription has something to do. \p data is its id; it may be gone by the time the event is
 * handled. */
void amf_timer_evts_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    e = amf_event_new(AMF_EVENT_EVTS_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_EVTS;
    e->evts_subscription_id = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}

/* \p data is the id of the UE context of an MBSR, that may be gone by the time the event is handled */
void amf_timer_mbsr_expire(void *data)
{
    int rv;
    amf_event_t *e = NULL;

    e = amf_event_new(AMF_EVENT_MBSR_TIMER);
    ogs_assert(e);

    e->h.timer_id = AMF_TIMER_MBSR;
    e->amf_ue_id = OGS_POINTER_TO_UINT(data);

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);
        ogs_event_free(e);
    }
}
