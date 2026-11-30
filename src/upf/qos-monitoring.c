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

#include "qos-monitoring.h"
#include "pfcp-path.h"
#include "gtp-path.h"

/*
 * QoS monitoring of a QoS flow (TS 29.244 V19.6.0 clauses 5.24.4 and 5.39).
 *
 * Packet delay (clause 5.24.4.3): the UPF sends a downlink packet with the QMP flag and a time stamp for each requested QoS flow and
 * measures the delay from the time stamps and delays in the uplink packet of the NG-RAN. TS 23.501 V19.9.0 clause 5.33.3.2 leaves the
 * measurement frequency to the PSA UPF; the UPF probes once a second, or once per Measurement Period when that is shorter.
 *
 * Congestion information (clause 5.39.3.3): the percentage that the NG-RAN gives in the uplink PDU SESSION INFORMATION frame; event
 * triggered reporting only. Data rate (clause 5.39.3.4): the UL and DL data rate of the QoS flow over the averaging window of its QER
 * (the default of the UPF when the QER has none), measured on ticks of 100 ms and rounded upwards to kbit/s; this tick and the window
 * being counted in whole ticks are choices of this implementation, as is reporting the available bitrate not at all (clause 5.39.3.5
 * needs the direct reporting of clause 5.33.5).
 *
 * Event triggered reports (clause 5.39.2): a result that matches or exceeds its Reporting threshold is reported; none follows within the
 * Minimum Wait Time; if one was seen within it, the most recent result is reported when the time is over.
 */
#define UPF_QOSMON_PROBE_INTERVAL_SEC 1
#define UPF_QOSMON_UNANSWERED_PROBE_SEC 10
#define UPF_QOSMON_RATE_TICK_MSEC 100

static struct upf_qosmon_s *qosmon_find(upf_sess_t *sess, uint8_t srr_id)
{
    int i;

    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++)
        if (sess->qosmon[i].used && sess->qosmon[i].srr_id == srr_id)
            return &sess->qosmon[i];
    return NULL;
}

static bool delay_requested(const ogs_pfcp_qos_monitoring_control_t *c) { return c->dl_delay || c->ul_delay || c->rt_delay; }
static bool con_requested(const ogs_pfcp_qos_monitoring_control_t *c) { return c->dl_congestion || c->ul_congestion; }
static bool rate_requested(const ogs_pfcp_qos_monitoring_control_t *c) { return c->dl_data_rate || c->ul_data_rate; }

/* a Measurement Period of zero is no period */
static ogs_time_t period_of(const ogs_pfcp_qos_monitoring_control_t *c)
{
    return (c->period_presence && c->period) ? ogs_time_from_sec(c->period) : 0;
}

/* the Minimum Wait Time is over, or there was no report yet */
static bool wait_over(ogs_time_t last_report, const ogs_pfcp_qos_monitoring_control_t *c, ogs_time_t now)
{
    return !last_report || !c->min_wait_presence || now - last_report >= ogs_time_from_sec(c->min_wait);
}

/* The downlink PDR of the QoS flow: where the packet with QMP goes */
static ogs_pfcp_pdr_t *qosmon_dl_pdr(upf_sess_t *sess, uint8_t qfi)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (pdr->src_if != OGS_PFCP_INTERFACE_CORE || !pdr->far || !pdr->qer)
            continue;
        if (pdr->qer->qfi != qfi || !pdr->far->gnode)
            continue;
        if (pdr->far->dst_if != OGS_PFCP_INTERFACE_ACCESS || !(pdr->far->apply_action & OGS_PFCP_APPLY_ACTION_FORW))
            continue;
        return pdr;
    }
    return NULL;
}

/* The averaging window of the data rate: the one of the QER of the QoS flow, else the default of the UPF (clause 5.39.3.4) */
static uint32_t qosmon_window_ms(upf_sess_t *sess, uint8_t qfi)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->qer && pdr->qer->qfi == qfi && pdr->qer->averaging_window)
            return pdr->qer->averaging_window;
    return upf_self()->qer_averaging_window;
}

static void qosmon_send(upf_sess_t *sess, ogs_pfcp_srr_t *srr, const ogs_pfcp_qos_monitoring_measurement_t *measurement)
{
    ogs_pfcp_user_plane_report_t report;

    memset(&report, 0, sizeof(report));
    report.type.session_report = 1;
    report.qos_monitoring.srr_id = srr->id;
    report.qos_monitoring.qfi = srr->qos_monitoring.qfi;
    memcpy(&report.qos_monitoring.measurement, measurement, sizeof(*measurement));
    ogs_assert(OGS_OK == upf_pfcp_send_session_report_request(sess, &report));
}

/* What was requested of a packet delay measurement */
static void qosmon_requested(const ogs_pfcp_qos_monitoring_control_t *c,
        const ogs_pfcp_qos_monitoring_measurement_t *in, ogs_pfcp_qos_monitoring_measurement_t *out)
{
    memset(out, 0, sizeof(*out));
    if (c->dl_delay && in->dl_presence) { out->dl_presence = true; out->dl = in->dl; }
    if (c->ul_delay && in->ul_presence) { out->ul_presence = true; out->ul = in->ul; }
    if (c->rt_delay && in->rt_presence) { out->rt_presence = true; out->rt = in->rt; }
    out->failure = in->failure;
}

static void qosmon_probe(upf_sess_t *sess, struct upf_qosmon_s *mon, ogs_pfcp_srr_t *srr)
{
    ogs_pfcp_pdr_t *pdr = qosmon_dl_pdr(sess, srr->qos_monitoring.qfi);
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_time_t now = ogs_time_now();

    if (!pdr) {
        ogs_debug("QoS monitoring: no downlink PDR for QFI[%d] yet", srr->qos_monitoring.qfi);
        return;
    }
    mon->t1 = now;
    mon->last_probe = now;
    mon->t1_ntp = ogs_gtpu_time_to_ntp64(now);
    pkbuf = ogs_gtpu_build_qos_monitoring_dl(pdr->far->outer_header_creation.teid, srr->qos_monitoring.qfi, mon->t1_ntp);
    ogs_pfcp_send_gtpu(pdr, pkbuf);
}

/* The data rate of one direction over the averaging window, in kbit/s rounded upwards (clause 5.39.3.4) */
static uint64_t qosmon_rate_kbps(struct upf_qosmon_s *mon, bool uplink, int slots)
{
    uint64_t sum = 0, bps;
    uint32_t *ring = mon->ring + (uplink ? UPF_QOSMON_RATE_SLOTS : 0);
    int i;

    for (i = 1; i <= slots; i++)
        sum += ring[(mon->head - i + UPF_QOSMON_RATE_SLOTS) % UPF_QOSMON_RATE_SLOTS];
    bps = sum * 8 * 1000 / ((uint64_t)slots * UPF_QOSMON_RATE_TICK_MSEC);
    return (bps + 999) / 1000;
}

/* The ring takes the bytes of the ticks that have passed; returns the number of ticks that the window covers (0 when there are none yet) */
static int qosmon_rate_advance(upf_sess_t *sess, struct upf_qosmon_s *mon, ogs_time_t now)
{
    ogs_time_t tick = ogs_time_from_msec(UPF_QOSMON_RATE_TICK_MSEC);
    uint32_t window = qosmon_window_ms(sess, mon->qfi);
    int slots = window / UPF_QOSMON_RATE_TICK_MSEC, passed = 0;

    if (!mon->last_tick)
        mon->last_tick = now;
    while (now - mon->last_tick >= tick && passed < UPF_QOSMON_RATE_SLOTS) {
        mon->ring[mon->head] = mon->acc_dl;
        mon->ring[UPF_QOSMON_RATE_SLOTS + mon->head] = mon->acc_ul;
        mon->acc_dl = mon->acc_ul = 0;
        mon->head = (mon->head + 1) % UPF_QOSMON_RATE_SLOTS;
        if (mon->filled < UPF_QOSMON_RATE_SLOTS)
            mon->filled++;
        mon->last_tick += tick;
        passed++;
    }
    if (now - mon->last_tick >= tick) /* a long stall: start again */
        mon->last_tick = now;
    if (slots < 1)
        slots = 1;
    if (slots > UPF_QOSMON_RATE_SLOTS)
        slots = UPF_QOSMON_RATE_SLOTS;
    return slots < mon->filled ? slots : mon->filled;
}

static void qosmon_rate_report(upf_sess_t *sess, struct upf_qosmon_s *mon, ogs_pfcp_srr_t *srr, int slots)
{
    ogs_pfcp_qos_monitoring_control_t *c = &srr->qos_monitoring;
    ogs_pfcp_qos_monitoring_measurement_t out;

    memset(&out, 0, sizeof(out));
    if (c->dl_data_rate) { out.dl_rate_presence = true; out.dl_rate = qosmon_rate_kbps(mon, false, slots); }
    if (c->ul_data_rate) { out.ul_rate_presence = true; out.ul_rate = qosmon_rate_kbps(mon, true, slots); }
    qosmon_send(sess, srr, &out);
}

static void qosmon_con_report(upf_sess_t *sess, struct upf_qosmon_s *mon, ogs_pfcp_srr_t *srr)
{
    ogs_pfcp_qos_monitoring_control_t *c = &srr->qos_monitoring;
    ogs_pfcp_qos_monitoring_measurement_t out;

    memset(&out, 0, sizeof(out));
    if (c->dl_congestion && mon->con_dl_have) { out.dl_con_presence = true; out.dl_con = mon->con_dl; }
    if (c->ul_congestion && mon->con_ul_have) { out.ul_con_presence = true; out.ul_con = mon->con_ul; }
    if (out.dl_con_presence || out.ul_con_presence)
        qosmon_send(sess, srr, &out);
}

static void qosmon_timer_cb(void *data)
{
    struct upf_qosmon_s *mon = data;
    upf_sess_t *sess = NULL;
    ogs_pfcp_srr_t *srr = NULL;
    ogs_pfcp_qos_monitoring_control_t *c = NULL;
    ogs_pfcp_qos_monitoring_measurement_t out;
    ogs_time_t now = ogs_time_now();
    ogs_time_t interval = ogs_time_from_sec(UPF_QOSMON_PROBE_INTERVAL_SEC), period, remaining;

    ogs_assert(mon);
    sess = upf_sess_find_by_id(mon->sess_id);
    if (!sess || !mon->used)
        return;
    srr = ogs_pfcp_srr_find(&sess->pfcp, mon->srr_id);
    if (!srr || !srr->qos_monitoring_presence)
        return;
    c = &srr->qos_monitoring;
    period = period_of(c);

    if (delay_requested(c)) {
        if (period && period < interval)
            interval = period;

        /* periodic reporting: the result of the period, when the measurement period is over */
        if (c->periodic && period && now - mon->last_periodic >= period) {
            if (mon->fresh) {
                qosmon_requested(c, &mon->result, &out);
                qosmon_send(sess, srr, &out);
            }
            mon->fresh = false;
            mon->last_periodic = now;
        }
        /* no uplink packet with the time stamps within the Measurement Period: a measurement failure (clause 5.24.4.3) */
        if (period && (c->periodic || c->event_triggered) && now - mon->result_ref >= period) {
            memset(&out, 0, sizeof(out));
            out.failure = true;
            mon->t1 = 0;
            mon->fresh = false;
            mon->result_ref = now;
            qosmon_send(sess, srr, &out);
        }
        /* an event triggered result that waited for the Minimum Wait Time: the most recent result goes now */
        if (mon->pending && c->event_triggered && wait_over(mon->last_report, c, now)) {
            qosmon_requested(c, &mon->result, &out);
            mon->pending = false;
            mon->last_report = now;
            qosmon_send(sess, srr, &out);
        }
        /* a probe goes when the last one was answered and the interval is over, or has been unanswered for a period (ten seconds without one) */
        if (mon->t1 ? now - mon->t1 >= (period ? period : ogs_time_from_sec(UPF_QOSMON_UNANSWERED_PROBE_SEC)) :
                (!mon->last_probe || now - mon->last_probe >= interval - ogs_time_from_msec(5)))
            qosmon_probe(sess, mon, srr);
        if (mon->pending && c->min_wait_presence) {
            remaining = ogs_time_from_sec(c->min_wait) - (now - mon->last_report);
            if (remaining < ogs_time_from_msec(1))
                remaining = ogs_time_from_msec(1);
            if (remaining < interval)
                interval = remaining;
        }
    }

    if (con_requested(c) && c->event_triggered && mon->con_pending && wait_over(mon->con_last_report, c, now)) {
        mon->con_pending = false;
        mon->con_last_report = now;
        qosmon_con_report(sess, mon, srr);
    }
    if (con_requested(c) && mon->con_pending && c->min_wait_presence) {
        remaining = ogs_time_from_sec(c->min_wait) - (now - mon->con_last_report);
        if (remaining < ogs_time_from_msec(1))
            remaining = ogs_time_from_msec(1);
        if (remaining < interval)
            interval = remaining;
    }

    if (rate_requested(c) && mon->ring) {
        int slots = qosmon_rate_advance(sess, mon, now);

        interval = ogs_time_from_msec(UPF_QOSMON_RATE_TICK_MSEC);
        if (slots > 0) {
            if (c->periodic && period && now - mon->rate_last_periodic >= period) {
                mon->rate_last_periodic = now;
                qosmon_rate_report(sess, mon, srr, slots);
            }
            if (c->event_triggered) {
                bool exceeded = (c->dl_data_rate && c->thr_rate_dl_presence && qosmon_rate_kbps(mon, false, slots) >= c->thr_rate_dl) ||
                    (c->ul_data_rate && c->thr_rate_ul_presence && qosmon_rate_kbps(mon, true, slots) >= c->thr_rate_ul);

                if (exceeded)
                    mon->rate_pending = true;
                if (mon->rate_pending && wait_over(mon->rate_last_report, c, now)) {
                    mon->rate_pending = false;
                    mon->rate_last_report = now;
                    qosmon_rate_report(sess, mon, srr, slots);
                }
            }
        }
    }
    ogs_timer_start(mon->timer, interval);
}

static void qosmon_data_rate_flag(upf_sess_t *sess)
{
    int i;

    sess->qosmon_data_rate = false;
    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++)
        if (sess->qosmon[i].used && sess->qosmon[i].ring)
            sess->qosmon_data_rate = true;
}

static void qosmon_clear(upf_sess_t *sess, struct upf_qosmon_s *mon)
{
    ogs_timer_delete(mon->timer);
    if (mon->ring)
        ogs_free(mon->ring);
    memset(mon, 0, sizeof(*mon));
    qosmon_data_rate_flag(sess);
}

void upf_qos_monitoring_configure(upf_sess_t *sess, ogs_pfcp_srr_t *srr)
{
    struct upf_qosmon_s *mon = NULL;
    ogs_pfcp_qos_monitoring_control_t *c = NULL;
    int i;

    ogs_assert(sess);
    ogs_assert(srr);
    if (!srr->qos_monitoring_presence)
        return;
    c = &srr->qos_monitoring;
    if (c->dl_avail_bitrate || c->ul_avail_bitrate)
        ogs_warn("QoS monitoring of SRR[%d]: the available bitrate is not measured by this UPF", srr->id);
    mon = qosmon_find(sess, srr->id);
    if (!delay_requested(c) && !con_requested(c) && !rate_requested(c)) {
        ogs_warn("QoS monitoring of SRR[%d] requests no parameter that this UPF measures", srr->id);
        if (mon)
            qosmon_clear(sess, mon);
        return;
    }

    if (!mon) {
        for (i = 0; i < UPF_MAX_NUM_OF_QOSMON && sess->qosmon[i].used; i++);
        if (i == UPF_MAX_NUM_OF_QOSMON) {
            ogs_error("Too many QoS monitoring rules [%d]", UPF_MAX_NUM_OF_QOSMON);
            return;
        }
        mon = &sess->qosmon[i];
        memset(mon, 0, sizeof(*mon));
        mon->used = true;
        mon->sess_id = sess->id;
        mon->srr_id = srr->id;
        mon->timer = ogs_timer_add(ogs_app()->timer_mgr, qosmon_timer_cb, mon);
        ogs_assert(mon->timer);
        mon->result_ref = ogs_time_now();
    }
    mon->qfi = c->qfi;
    if (rate_requested(c) && !mon->ring) {
        mon->ring = ogs_calloc(2 * UPF_QOSMON_RATE_SLOTS, sizeof(uint32_t));
        ogs_assert(mon->ring);
        mon->head = mon->filled = 0;
        mon->last_tick = 0;
        mon->rate_last_periodic = ogs_time_now();
    } else if (!rate_requested(c) && mon->ring) {
        ogs_free(mon->ring);
        mon->ring = NULL;
    }
    qosmon_data_rate_flag(sess);
    /* a new threshold applies to the measurements that are ongoing (clause 5.24.4.3): the state is kept */
    mon->last_periodic = ogs_time_now();
    ogs_timer_start(mon->timer, ogs_time_from_msec(1));
}

void upf_qos_monitoring_stop(upf_sess_t *sess, uint8_t srr_id)
{
    struct upf_qosmon_s *mon = qosmon_find(sess, srr_id);
    ogs_pfcp_srr_t *srr = ogs_pfcp_srr_find(&sess->pfcp, srr_id);
    ogs_pfcp_qos_monitoring_measurement_t out;

    if (!mon)
        return;
    ogs_timer_stop(mon->timer);
    /* the instruction to stop: the delays that were detected are reported (clause 5.24.4.3) */
    if (srr && srr->qos_monitoring_presence && delay_requested(&srr->qos_monitoring) && mon->have_result) {
        qosmon_requested(&srr->qos_monitoring, &mon->result, &out);
        qosmon_send(sess, srr, &out);
    }
    qosmon_clear(sess, mon);
}

void upf_qos_monitoring_remove_all(upf_sess_t *sess)
{
    int i;

    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        if (!sess->qosmon[i].used)
            continue;
        qosmon_clear(sess, &sess->qosmon[i]);
    }
}

/* The packets of the data path of a QoS flow are counted for its data rate measurement */
void upf_qos_monitoring_data(upf_sess_t *sess, uint8_t qfi, uint32_t octets, bool uplink)
{
    int i;

    if (!sess->qosmon_data_rate)
        return;
    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        struct upf_qosmon_s *mon = &sess->qosmon[i];

        if (!mon->used || !mon->ring || mon->qfi != qfi)
            continue;
        if (uplink)
            mon->acc_ul += octets;
        else
            mon->acc_dl += octets;
    }
}

/* The congestion information of the NG-RAN in an uplink packet (TS 38.415 clause 5.5.3.25 and 5.5.3.26) */
void upf_qos_monitoring_congestion(upf_sess_t *sess, const ogs_gtp2_header_desc_t *header_desc)
{
    ogs_pfcp_srr_t *srr = NULL;
    ogs_time_t now = ogs_time_now();

    ogs_assert(sess);
    ogs_assert(header_desc);

    ogs_list_for_each(&sess->pfcp.srr_list, srr) {
        struct upf_qosmon_s *mon = NULL;
        ogs_pfcp_qos_monitoring_control_t *c = &srr->qos_monitoring;
        bool exceeded = false, thresholds;

        if (!srr->qos_monitoring_presence || srr->qos_monitoring.qfi != header_desc->qos_flow_identifier ||
                !con_requested(c) || !c->event_triggered)
            continue;
        mon = qosmon_find(sess, srr->id);
        if (!mon)
            continue;

        if (header_desc->congestion.dl_presence) { mon->con_dl = header_desc->congestion.dl; mon->con_dl_have = true; }
        if (header_desc->congestion.ul_presence) { mon->con_ul = header_desc->congestion.ul; mon->con_ul_have = true; }

        /* a threshold is matched or exceeded; without a threshold every congestion information is an event */
        thresholds = (c->dl_congestion && c->thr_con_dl_presence) || (c->ul_congestion && c->thr_con_ul_presence);
        if (!thresholds)
            exceeded = true;
        if (c->dl_congestion && c->thr_con_dl_presence && header_desc->congestion.dl_presence && mon->con_dl >= c->thr_con_dl)
            exceeded = true;
        if (c->ul_congestion && c->thr_con_ul_presence && header_desc->congestion.ul_presence && mon->con_ul >= c->thr_con_ul)
            exceeded = true;
        if (!exceeded)
            continue;
        if (wait_over(mon->con_last_report, c, now)) {
            mon->con_pending = false;
            mon->con_last_report = now;
            qosmon_con_report(sess, mon, srr);
        } else {
            mon->con_pending = true;
            ogs_timer_start(mon->timer, ogs_time_from_msec(1) +
                    ogs_time_from_sec(c->min_wait) - (now - mon->con_last_report));
        }
    }
}

/* (T2-T1+T4-T3)/2 for each direction between the NG-RAN and the UPF, which are not assumed to be time synchronised (TS 23.501 clause 5.33.3.2) */
void upf_qos_monitoring_uplink(upf_sess_t *sess, ogs_gtp2_header_desc_t *header_desc, ogs_time_t t4)
{
    struct upf_qosmon_s *mon = NULL;
    ogs_pfcp_srr_t *srr = NULL;
    ogs_pfcp_qos_monitoring_control_t *c = NULL;
    ogs_pfcp_qos_monitoring_measurement_t result, out;
    ogs_time_t t1, t2, t3, now;
    int64_t transport_us;

    ogs_assert(sess);
    ogs_assert(header_desc);

    ogs_list_for_each(&sess->pfcp.srr_list, srr) {
        bool exceeded = false;

        if (!srr->qos_monitoring_presence || srr->qos_monitoring.qfi != header_desc->qos_flow_identifier ||
                !delay_requested(&srr->qos_monitoring))
            continue;
        mon = qosmon_find(sess, srr->id);
        if (!mon)
            continue;
        c = &srr->qos_monitoring;

        t1 = ogs_gtpu_ntp64_to_time(header_desc->qm.dl_sending_ts);
        t2 = ogs_gtpu_ntp64_to_time(header_desc->qm.dl_received_ts);
        t3 = ogs_gtpu_ntp64_to_time(header_desc->qm.ul_sending_ts);
        transport_us = ((int64_t)(t2 - t1) + (int64_t)(t4 - t3)) / 2;
        if (transport_us < 0)
            transport_us = 0;

        memset(&result, 0, sizeof(result));
        result.dl_presence = true;
        result.dl = (header_desc->qm.dl_delay_ind ? header_desc->qm.dl_delay_result : 0) + (uint32_t)((transport_us + 500) / 1000);
        result.ul_presence = true;
        result.ul = (header_desc->qm.ul_delay_ind ? header_desc->qm.ul_delay_result : 0) + (uint32_t)((transport_us + 500) / 1000);
        result.rt_presence = true;
        result.rt = result.dl + result.ul;

        now = ogs_time_now();
        memcpy(&mon->result, &result, sizeof(result));
        mon->have_result = true;
        mon->fresh = true;
        mon->result_ref = now;
        if (mon->t1_ntp == header_desc->qm.dl_sending_ts)
            mon->t1 = 0; /* the response to the packet that was sent: the next one may go */

        /* event triggered: a delay that matches or exceeds its threshold, and not within the Minimum Wait Time */
        if (c->event_triggered) {
            if (!(c->thr_dl_presence || c->thr_ul_presence || c->thr_rt_presence))
                exceeded = true; /* no threshold: every measurement */
            if (c->dl_delay && c->thr_dl_presence && result.dl >= c->thr_dl) exceeded = true;
            if (c->ul_delay && c->thr_ul_presence && result.ul >= c->thr_ul) exceeded = true;
            if (c->rt_delay && c->thr_rt_presence && result.rt >= c->thr_rt) exceeded = true;
            if (exceeded) {
                if (wait_over(mon->last_report, c, now)) {
                    qosmon_requested(c, &result, &out);
                    mon->pending = false;
                    mon->last_report = now;
                    qosmon_send(sess, srr, &out);
                } else {
                    /* reported when the Minimum Wait Time is over (the timer of the monitoring looks at it) */
                    mon->pending = true;
                    ogs_timer_start(mon->timer, ogs_time_from_msec(1) +
                            ogs_time_from_sec(c->min_wait) - (now - mon->last_report));
                }
            }
        }
    }
}
