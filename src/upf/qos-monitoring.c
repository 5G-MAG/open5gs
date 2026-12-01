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
 * Packet delay (clause 5.24.4.3): "the UPF shall select one or more downlink payload packets pertaining to every requested QoS flow(s)
 * whenever available or create one or more dummy downlink GTP-U packets ... otherwise", with the time stamp and the QMP flag in the PDU
 * Session Container, and measures the delay from the time stamps and delays in the uplink packet of the NG-RAN. Implementation choices
 * (TS 23.501 clause 5.33.3.2 leaves the measurement frequency to the PSA UPF, and the text does not say how long a payload packet is
 * waited for): a probe is due once a second, or once per Measurement Period when that is shorter; it goes in the next downlink payload
 * packet of the QoS flow that the UPF forwards, and in a dummy packet when none comes within UPF_QOSMON_PAYLOAD_WAIT_MSEC; a probe that
 * is not answered is sent again after the Measurement Period, or after UPF_QOSMON_UNANSWERED_PROBE_SEC without one. Only a direction that
 * the NG-RAN gives a delay result for (DL Delay Result, UL Delay Result of TS 38.415 clauses 5.5.3.14 and 5.5.3.16: "the sum of the delay
 * incurred in NG-RAN ... and the delay over Uu interface") is measured, with the transport part of (T2-T1+T4-T3)/2 of TS 23.501 clause
 * 5.33.3.2 added; the round trip delay needs both.
 *
 * Congestion information (clause 5.39.3.3): the percentage that the NG-RAN gives in the uplink PDU SESSION INFORMATION frame; event
 * triggered reporting only. Data rate (clause 5.39.3.4): the UL and DL data rate of the QoS flow over the averaging window of its QER
 * (the default of the UPF when the QER has none), "over the last monitoring averaging window of the measurement period". Implementation
 * choices: the rate is measured on ticks of 100 ms, the window is counted in whole ticks and is at most UPF_QOSMON_RATE_SLOTS of them
 * (25.6 s), until the window has been filled the rate is the one of the time that has passed, and the octets are those of the IP packets
 * that pass the QER of the QoS flow; the result is rounded upwards to kbit/s. The available bitrate (clause 5.39.3.5) needs the
 * direct reporting of clause 5.33.5 and is refused with the feature QMABR not advertised.
 *
 * Event triggered reports (clause 5.39.2): a result that matches or exceeds its Reporting threshold is reported; none follows within the
 * Minimum Wait Time; if one was seen within it, the most recent result is reported when the time is over. Implementation choices: the
 * text says both "matches or exceeds" (clause 5.39.2) and "exceeds" (clauses 5.24.4.3, 5.39.3.3, 5.39.3.4); ">=" is used. The Reporting
 * threshold of a requested parameter that has none is 0 and the Minimum Wait Time that is missing is OGS_PFCP_QOS_MONITORING_DEFAULT_MIN_WAIT:
 * both IEs shall be provided with an event triggered reporting (tables 7.5.2.9-3), and one default for each keeps a UPF that gets less
 * from a CP function the same for the three parameters.
 */
#define UPF_QOSMON_PROBE_INTERVAL_SEC 1
#define UPF_QOSMON_UNANSWERED_PROBE_SEC 10
#define UPF_QOSMON_PAYLOAD_WAIT_MSEC 100
#define UPF_QOSMON_RATE_TICK_MSEC 100

static bool delay_requested(const ogs_pfcp_qos_monitoring_control_t *c) { return c->dl_delay || c->ul_delay || c->rt_delay; }
static bool con_requested(const ogs_pfcp_qos_monitoring_control_t *c) { return c->dl_congestion || c->ul_congestion; }
static bool rate_requested(const ogs_pfcp_qos_monitoring_control_t *c) { return c->dl_data_rate || c->ul_data_rate; }

/* which parameters the control asks for, to tell a control that is kept by an update from one that is new */
static int kind_of(const ogs_pfcp_qos_monitoring_control_t *c)
{
    return (delay_requested(c) ? 1 : 0) | (con_requested(c) ? 2 : 0) | (rate_requested(c) ? 4 : 0);
}

/* a Measurement Period of zero is no period */
static ogs_time_t period_of(const ogs_pfcp_qos_monitoring_control_t *c)
{
    return (c->period_presence && c->period) ? ogs_time_from_sec(c->period) : 0;
}

static ogs_time_t min_wait_of(const ogs_pfcp_qos_monitoring_control_t *c)
{
    return ogs_time_from_sec(c->min_wait_presence ? c->min_wait : OGS_PFCP_QOS_MONITORING_DEFAULT_MIN_WAIT);
}

/* the Minimum Wait Time is over, or there was no report yet */
static bool wait_over(ogs_time_t last_report, const ogs_pfcp_qos_monitoring_control_t *c, ogs_time_t now)
{
    return !last_report || now - last_report >= min_wait_of(c);
}

/* the Reporting thresholds of the requested parameters: 0 when there is none */
static uint32_t thr_delay(const ogs_pfcp_qos_monitoring_control_t *c, int dir)
{
    return dir == 0 ? (c->thr_dl_presence ? c->thr_dl : 0) : dir == 1 ? (c->thr_ul_presence ? c->thr_ul : 0) : (c->thr_rt_presence ? c->thr_rt : 0);
}
static uint16_t thr_con(const ogs_pfcp_qos_monitoring_control_t *c, bool uplink)
{
    return uplink ? (c->thr_con_ul_presence ? c->thr_con_ul : 0) : (c->thr_con_dl_presence ? c->thr_con_dl : 0);
}
static uint64_t thr_rate(const ogs_pfcp_qos_monitoring_control_t *c, bool uplink)
{
    return uplink ? (c->thr_rate_ul_presence ? c->thr_rate_ul : 0) : (c->thr_rate_dl_presence ? c->thr_rate_dl : 0);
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

static void qosmon_send(upf_sess_t *sess, struct upf_qosmon_s *mon, const ogs_pfcp_qos_monitoring_measurement_t *measurement)
{
    ogs_pfcp_user_plane_report_t report;

    memset(&report, 0, sizeof(report));
    report.type.session_report = 1;
    report.qos_monitoring.srr_id = mon->srr_id;
    report.qos_monitoring.qfi = mon->ctl.qfi;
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

static void qosmon_data_probe_flag(upf_sess_t *sess)
{
    int i;

    sess->qosmon_probe_pending = false;
    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++)
        if (sess->qosmon[i].used && sess->qosmon[i].probe_pending)
            sess->qosmon_probe_pending = true;
}

/* The dummy downlink packet (a G-PDU without T-PDU) that carries the probe when no payload packet of the QoS flow came */
static void qosmon_send_dummy_probe(upf_sess_t *sess, struct upf_qosmon_s *mon)
{
    ogs_pfcp_pdr_t *pdr = qosmon_dl_pdr(sess, mon->ctl.qfi);
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_time_t now = ogs_time_now();

    mon->probe_pending = false;
    qosmon_data_probe_flag(sess);
    if (!pdr) {
        ogs_debug("QoS monitoring: no downlink PDR for QFI[%d] yet", mon->ctl.qfi);
        return;
    }
    mon->t1 = now;
    mon->last_probe = now;
    mon->t1_ntp = ogs_gtpu_time_to_ntp64(now);
    pkbuf = ogs_gtpu_build_qos_monitoring_dl(pdr->far->outer_header_creation.teid, mon->ctl.qfi, mon->t1_ntp);
    ogs_pfcp_send_gtpu(pdr, pkbuf);
}

/* A probe is due: a downlink payload packet of the QoS flow carries it when one comes in time (upf_qos_monitoring_mark()) */
static void qosmon_probe(upf_sess_t *sess, struct upf_qosmon_s *mon)
{
    mon->probe_pending = true;
    mon->probe_since = ogs_time_now();
    sess->qosmon_probe_pending = true;
}

/*
 * A downlink payload packet of the QoS flow is about to go to the NG-RAN: when a probe is due it carries it (clause 5.24.4.3). The
 * encapsulation takes the mark; upf_qos_monitoring_marked() tells whether it did.
 */
void upf_qos_monitoring_mark(upf_sess_t *sess, ogs_pfcp_qer_t *qer)
{
    ogs_time_t now = ogs_time_now();
    uint64_t ntp = ogs_gtpu_time_to_ntp64(now);
    bool marked = false;
    int i;

    if (!sess->qosmon_probe_pending || !qer || !qer->qfi)
        return;
    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        struct upf_qosmon_s *mon = &sess->qosmon[i];

        if (!mon->used || !mon->probe_pending || mon->ctl.qfi != qer->qfi)
            continue;
        mon->t1 = now;
        mon->last_probe = now;
        mon->t1_ntp = ntp;
        mon->probe_pending = false;
        marked = true;
    }
    if (marked) {
        qer->qmp_mark.presence = true;
        qer->qmp_mark.dl_sending_ts = ntp;
        qosmon_data_probe_flag(sess);
    }
}

/* The packet did not take the mark (it was dropped, buffered or has PDU Set information): the probes are due again */
void upf_qos_monitoring_marked(upf_sess_t *sess, ogs_pfcp_qer_t *qer)
{
    int i;

    if (!qer || !qer->qmp_mark.presence)
        return;
    qer->qmp_mark.presence = false;
    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        struct upf_qosmon_s *mon = &sess->qosmon[i];

        if (mon->used && mon->t1_ntp == qer->qmp_mark.dl_sending_ts && mon->t1) {
            mon->t1 = 0;
            mon->probe_pending = true;
            mon->probe_since = ogs_time_now();
        }
    }
    qosmon_data_probe_flag(sess);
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
    uint32_t window = qosmon_window_ms(sess, mon->ctl.qfi);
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

static void qosmon_rate_report(upf_sess_t *sess, struct upf_qosmon_s *mon, int slots)
{
    ogs_pfcp_qos_monitoring_control_t *c = &mon->ctl;
    ogs_pfcp_qos_monitoring_measurement_t out;

    memset(&out, 0, sizeof(out));
    if (c->dl_data_rate) { out.dl_rate_presence = true; out.dl_rate = qosmon_rate_kbps(mon, false, slots); }
    if (c->ul_data_rate) { out.ul_rate_presence = true; out.ul_rate = qosmon_rate_kbps(mon, true, slots); }
    qosmon_send(sess, mon, &out);
}

static void qosmon_con_report(upf_sess_t *sess, struct upf_qosmon_s *mon)
{
    ogs_pfcp_qos_monitoring_control_t *c = &mon->ctl;
    ogs_pfcp_qos_monitoring_measurement_t out;

    memset(&out, 0, sizeof(out));
    if (c->dl_congestion && mon->con_dl_have) { out.dl_con_presence = true; out.dl_con = mon->con_dl; }
    if (c->ul_congestion && mon->con_ul_have) { out.ul_con_presence = true; out.ul_con = mon->con_ul; }
    if (out.dl_con_presence || out.ul_con_presence)
        qosmon_send(sess, mon, &out);
}

static void qosmon_timer_cb(void *data)
{
    struct upf_qosmon_s *mon = data;
    upf_sess_t *sess = NULL;
    ogs_pfcp_qos_monitoring_control_t *c = NULL;
    ogs_pfcp_qos_monitoring_measurement_t out;
    ogs_time_t now = ogs_time_now();
    ogs_time_t interval = ogs_time_from_sec(UPF_QOSMON_PROBE_INTERVAL_SEC), period, remaining;

    ogs_assert(mon);
    sess = upf_sess_find_by_id(mon->sess_id);
    if (!sess || !mon->used)
        return;
    c = &mon->ctl;
    period = period_of(c);

    if (delay_requested(c)) {
        if (period && period < interval)
            interval = period;

        /* periodic reporting: the result of the period, when the measurement period is over */
        if (c->periodic && period && now - mon->last_periodic >= period) {
            if (mon->fresh) {
                qosmon_requested(c, &mon->result, &out);
                qosmon_send(sess, mon, &out);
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
            qosmon_send(sess, mon, &out);
        }
        /* an event triggered result that waited for the Minimum Wait Time: the most recent result goes now */
        if (mon->pending && c->event_triggered && wait_over(mon->last_report, c, now)) {
            qosmon_requested(c, &mon->result, &out);
            mon->pending = false;
            mon->last_report = now;
            qosmon_send(sess, mon, &out);
        }
        /* a dummy packet carries the probe when no payload packet of the QoS flow came in time */
        if (mon->probe_pending && now - mon->probe_since >= ogs_time_from_msec(UPF_QOSMON_PAYLOAD_WAIT_MSEC))
            qosmon_send_dummy_probe(sess, mon);
        /* a probe is due when the last one was answered and the interval is over, or has been unanswered for a period (ten seconds without one) */
        if (!mon->probe_pending && (mon->t1 ? now - mon->t1 >= (period ? period : ogs_time_from_sec(UPF_QOSMON_UNANSWERED_PROBE_SEC)) :
                (!mon->last_probe || now - mon->last_probe >= interval - ogs_time_from_msec(5))))
            qosmon_probe(sess, mon);
        if (mon->probe_pending)
            interval = ogs_time_from_msec(UPF_QOSMON_PAYLOAD_WAIT_MSEC / 2);
        if (mon->pending) {
            remaining = min_wait_of(c) - (now - mon->last_report);
            if (remaining < ogs_time_from_msec(1))
                remaining = ogs_time_from_msec(1);
            if (remaining < interval)
                interval = remaining;
        }
    }

    if (con_requested(c) && c->event_triggered && mon->con_pending && wait_over(mon->con_last_report, c, now)) {
        mon->con_pending = false;
        mon->con_last_report = now;
        qosmon_con_report(sess, mon);
    }
    if (con_requested(c) && mon->con_pending) {
        remaining = min_wait_of(c) - (now - mon->con_last_report);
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
                qosmon_rate_report(sess, mon, slots);
            }
            if (c->event_triggered) {
                bool exceeded = (c->dl_data_rate && qosmon_rate_kbps(mon, false, slots) >= thr_rate(c, false)) ||
                    (c->ul_data_rate && qosmon_rate_kbps(mon, true, slots) >= thr_rate(c, true));

                if (exceeded)
                    mon->rate_pending = true;
                if (mon->rate_pending && wait_over(mon->rate_last_report, c, now)) {
                    mon->rate_pending = false;
                    mon->rate_last_report = now;
                    qosmon_rate_report(sess, mon, slots);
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
    qosmon_data_probe_flag(sess);
}

/* The instruction to stop: the delays that were detected are reported (clause 5.24.4.3), then the monitoring goes */
static void qosmon_stop(upf_sess_t *sess, struct upf_qosmon_s *mon)
{
    ogs_pfcp_qos_monitoring_measurement_t out;

    ogs_timer_stop(mon->timer);
    if (delay_requested(&mon->ctl) && mon->have_result) {
        qosmon_requested(&mon->ctl, &mon->result, &out);
        qosmon_send(sess, mon, &out);
    }
    qosmon_clear(sess, mon);
}

static struct upf_qosmon_s *qosmon_alloc(upf_sess_t *sess, uint8_t srr_id)
{
    struct upf_qosmon_s *mon = NULL;
    int i;

    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON && sess->qosmon[i].used; i++);
    if (i == UPF_MAX_NUM_OF_QOSMON) {
        ogs_error("Too many QoS monitoring rules [%d]", UPF_MAX_NUM_OF_QOSMON);
        return NULL;
    }
    mon = &sess->qosmon[i];
    memset(mon, 0, sizeof(*mon));
    mon->used = true;
    mon->sess_id = sess->id;
    mon->srr_id = srr_id;
    mon->timer = ogs_timer_add(ogs_app()->timer_mgr, qosmon_timer_cb, mon);
    ogs_assert(mon->timer);
    mon->result_ref = ogs_time_now();
    return mon;
}

/*
 * The controls of the SRR are its new list (clause 5.39.2: "the UPF shall replace any earlier list by the new received list"): a monitor
 * whose QoS flow and requested parameters are still in it goes on and takes the new thresholds, wait time and period (clause 5.24.4.3: "the
 * UPF shall consider its ongoing measurements against the new threshold"); a monitor that is not stops, with the report of the detected
 * delays; a control that is new starts one. An SRR without controls stops all of its monitors.
 */
void upf_qos_monitoring_configure(upf_sess_t *sess, ogs_pfcp_srr_t *srr)
{
    bool matched[OGS_PFCP_MAX_NUM_OF_QOS_MONITORING];
    int i, j;

    ogs_assert(sess);
    ogs_assert(srr);

    memset(matched, 0, sizeof(matched));
    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        struct upf_qosmon_s *mon = &sess->qosmon[i];

        if (!mon->used || mon->srr_id != srr->id)
            continue;
        for (j = 0; j < srr->num_of_qos_monitoring; j++) {
            if (!matched[j] && srr->qos_monitoring[j].qfi == mon->ctl.qfi &&
                    kind_of(&srr->qos_monitoring[j]) == kind_of(&mon->ctl))
                break;
        }
        if (j == srr->num_of_qos_monitoring) {
            qosmon_stop(sess, mon);
            continue;
        }
        matched[j] = true;
        memcpy(&mon->ctl, &srr->qos_monitoring[j], sizeof(mon->ctl));
        mon->last_periodic = ogs_time_now();
        ogs_timer_start(mon->timer, ogs_time_from_msec(1));
    }

    for (j = 0; j < srr->num_of_qos_monitoring; j++) {
        ogs_pfcp_qos_monitoring_control_t *c = &srr->qos_monitoring[j];
        struct upf_qosmon_s *mon = NULL;

        if (matched[j])
            continue;
        if (!delay_requested(c) && !con_requested(c) && !rate_requested(c)) {
            ogs_warn("QoS monitoring of SRR[%d] requests no parameter that this UPF measures", srr->id);
            continue;
        }
        mon = qosmon_alloc(sess, srr->id);
        if (!mon)
            continue;
        memcpy(&mon->ctl, c, sizeof(mon->ctl));
        if (rate_requested(c)) {
            mon->ring = ogs_calloc(2 * UPF_QOSMON_RATE_SLOTS, sizeof(uint32_t));
            ogs_assert(mon->ring);
            mon->rate_last_periodic = ogs_time_now();
        }
        mon->last_periodic = ogs_time_now();
        ogs_timer_start(mon->timer, ogs_time_from_msec(1));
    }
    qosmon_data_rate_flag(sess);
}

void upf_qos_monitoring_stop(upf_sess_t *sess, uint8_t srr_id)
{
    int i;

    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++)
        if (sess->qosmon[i].used && sess->qosmon[i].srr_id == srr_id)
            qosmon_stop(sess, &sess->qosmon[i]);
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

        if (!mon->used || !mon->ring || mon->ctl.qfi != qfi)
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
    ogs_time_t now = ogs_time_now();
    int i;

    ogs_assert(sess);
    ogs_assert(header_desc);

    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        struct upf_qosmon_s *mon = &sess->qosmon[i];
        ogs_pfcp_qos_monitoring_control_t *c = &mon->ctl;
        bool exceeded = false;

        if (!mon->used || c->qfi != header_desc->qos_flow_identifier || !con_requested(c) || !c->event_triggered)
            continue;

        if (header_desc->congestion.dl_presence) { mon->con_dl = header_desc->congestion.dl; mon->con_dl_have = true; }
        if (header_desc->congestion.ul_presence) { mon->con_ul = header_desc->congestion.ul; mon->con_ul_have = true; }

        /* a requested direction that this frame gives matches or exceeds its threshold */
        if (c->dl_congestion && header_desc->congestion.dl_presence && mon->con_dl >= thr_con(c, false))
            exceeded = true;
        if (c->ul_congestion && header_desc->congestion.ul_presence && mon->con_ul >= thr_con(c, true))
            exceeded = true;
        if (!exceeded)
            continue;
        if (wait_over(mon->con_last_report, c, now)) {
            mon->con_pending = false;
            mon->con_last_report = now;
            qosmon_con_report(sess, mon);
        } else {
            mon->con_pending = true;
            ogs_timer_start(mon->timer, ogs_time_from_msec(1) + min_wait_of(c) - (now - mon->con_last_report));
        }
    }
}

/*
 * The response of the NG-RAN to a probe, or an uplink packet that has the time stamps. The delay of a direction is the result of the NG-RAN
 * plus half of (T2-T1+T4-T3), the transport part between the NG-RAN and the UPF when they are not time synchronised (TS 23.501 clause
 * 5.33.3.2); a direction without a delay result is not measured and the round trip needs both.
 */
void upf_qos_monitoring_uplink(upf_sess_t *sess, ogs_gtp2_header_desc_t *header_desc, ogs_time_t t4)
{
    ogs_pfcp_qos_monitoring_measurement_t result, out;
    ogs_time_t t1, t2, t3, now;
    int64_t transport_us;
    uint32_t transport_ms;
    int i;

    ogs_assert(sess);
    ogs_assert(header_desc);

    t1 = ogs_gtpu_ntp64_to_time(header_desc->qm.dl_sending_ts);
    t2 = ogs_gtpu_ntp64_to_time(header_desc->qm.dl_received_ts);
    t3 = ogs_gtpu_ntp64_to_time(header_desc->qm.ul_sending_ts);
    transport_us = ((int64_t)(t2 - t1) + (int64_t)(t4 - t3)) / 2;
    if (transport_us < 0)
        transport_us = 0;
    transport_ms = (uint32_t)((transport_us + 500) / 1000);

    for (i = 0; i < UPF_MAX_NUM_OF_QOSMON; i++) {
        struct upf_qosmon_s *mon = &sess->qosmon[i];
        ogs_pfcp_qos_monitoring_control_t *c = &mon->ctl;
        bool exceeded = false;

        if (!mon->used || c->qfi != header_desc->qos_flow_identifier || !delay_requested(c))
            continue;

        if (mon->t1_ntp == header_desc->qm.dl_sending_ts)
            mon->t1 = 0; /* the response to the packet that was sent: the next one may go */

        memset(&result, 0, sizeof(result));
        if (header_desc->qm.dl_delay_ind) {
            result.dl_presence = true;
            result.dl = header_desc->qm.dl_delay_result + transport_ms;
        }
        if (header_desc->qm.ul_delay_ind) {
            result.ul_presence = true;
            result.ul = header_desc->qm.ul_delay_result + transport_ms;
        }
        if (result.dl_presence && result.ul_presence) {
            result.rt_presence = true;
            result.rt = result.dl + result.ul;
        }
        /* no delay result of the NG-RAN: nothing was measured */
        if (!result.dl_presence && !result.ul_presence)
            continue;

        now = ogs_time_now();
        memcpy(&mon->result, &result, sizeof(result));
        mon->have_result = true;
        mon->fresh = true;
        mon->result_ref = now;

        /* event triggered: a delay that matches or exceeds its threshold, and not within the Minimum Wait Time */
        if (c->event_triggered) {
            if (c->dl_delay && result.dl_presence && result.dl >= thr_delay(c, 0)) exceeded = true;
            if (c->ul_delay && result.ul_presence && result.ul >= thr_delay(c, 1)) exceeded = true;
            if (c->rt_delay && result.rt_presence && result.rt >= thr_delay(c, 2)) exceeded = true;
            if (exceeded) {
                if (wait_over(mon->last_report, c, now)) {
                    qosmon_requested(c, &result, &out);
                    mon->pending = false;
                    mon->last_report = now;
                    qosmon_send(sess, mon, &out);
                } else {
                    /* reported when the Minimum Wait Time is over (the timer of the monitoring looks at it) */
                    mon->pending = true;
                    ogs_timer_start(mon->timer, ogs_time_from_msec(1) + min_wait_of(c) - (now - mon->last_report));
                }
            }
        }
    }
}
