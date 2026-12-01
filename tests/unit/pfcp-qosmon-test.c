/*
 * Copyright (C) 2026 5G-MAG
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

#include "ogs-pfcp.h"
#include "core/abts.h"

/*
 * QoS Monitoring per QoS flow Control Information (TS 29.244 V19.6.0 table 7.5.2.9-3, clauses 8.2.167 to 8.2.170 and 8.2.240) and
 * QoS Monitoring Measurement (clause 8.2.171): packet delay, congestion information and data rate.
 */

static void find_ie(abts_case *tc, const uint8_t *p, int len, uint16_t type, int *value_len, const uint8_t **value)
{
    int pos = 0;

    *value = NULL;
    *value_len = 0;
    while (pos + 4 <= len) {
        uint16_t t = (p[pos] << 8) | p[pos + 1];
        uint16_t l = (p[pos + 2] << 8) | p[pos + 3];

        if (t == type) {
            *value = p + pos + 4;
            *value_len = l;
            return;
        }
        pos += 4 + l;
    }
}

static void qosmon_control_delay(abts_case *tc, void *data)
{
    ogs_pfcp_qos_monitoring_control_t in, out;
    ogs_tlv_octet_t octet;
    uint8_t buf[128];
    const uint8_t *v;
    int l;

    memset(&in, 0, sizeof(in));
    in.qfi = 5;
    in.dl_delay = in.ul_delay = in.rt_delay = true;
    in.event_triggered = in.periodic = true;
    in.thr_dl_presence = in.thr_rt_presence = true;
    in.thr_dl = 30;
    in.thr_rt = 60;
    in.min_wait_presence = true;
    in.min_wait = 2;
    in.period_presence = true;
    in.period = 7;
    ABTS_TRUE(tc, ogs_pfcp_build_qos_monitoring_control(&octet, &in, buf, sizeof(buf)) > 0);

    /* Requested QoS Monitoring: DLPD, ULPD and RPPD in octet 5, octet 6 empty; Reporting Frequency EVETT and PERIO */
    find_ie(tc, octet.data, octet.len, OGS_PFCP_REQUESTED_QOS_MONITORING_TYPE, &l, &v);
    ABTS_INT_EQUAL(tc, 2, l);
    ABTS_INT_EQUAL(tc, 0x07, v[0]);
    ABTS_INT_EQUAL(tc, 0x00, v[1]);
    find_ie(tc, octet.data, octet.len, OGS_PFCP_REPORTING_FREQUENCY_TYPE, &l, &v);
    ABTS_INT_EQUAL(tc, 0x03, v[0]);
    /* no Reporting Thresholds for packet delay */
    find_ie(tc, octet.data, octet.len, OGS_PFCP_REPORTING_THRESHOLDS_TYPE, &l, &v);
    ABTS_TRUE(tc, v == NULL);

    ABTS_TRUE(tc, ogs_pfcp_parse_qos_monitoring_control(&out, &octet) > 0);
    ABTS_TRUE(tc, !memcmp(&in, &out, sizeof(in)));
}

static void qosmon_control_congestion_data_rate(abts_case *tc, void *data)
{
    ogs_pfcp_qos_monitoring_control_t in, out;
    ogs_tlv_octet_t octet;
    uint8_t buf[128];
    const uint8_t *v;
    int l;

    memset(&in, 0, sizeof(in));
    in.qfi = 9;
    in.dl_congestion = in.ul_congestion = true;
    in.dl_data_rate = in.ul_data_rate = true;
    in.event_triggered = true;
    in.thr_con_dl_presence = in.thr_con_ul_presence = true;
    in.thr_con_dl = 7500;       /* 75.00 % */
    in.thr_con_ul = 1000;
    in.thr_rate_dl_presence = in.thr_rate_ul_presence = true;
    in.thr_rate_dl = 8000000000ULL; /* needs the fifth octet */
    in.thr_rate_ul = 2500;
    in.min_wait_presence = true;
    in.min_wait = 3;
    ABTS_TRUE(tc, ogs_pfcp_build_qos_monitoring_control(&octet, &in, buf, sizeof(buf)) > 0);

    /* DLCI 0x10, ULCI 0x20, DLDR 0x40, ULDR 0x80 */
    find_ie(tc, octet.data, octet.len, OGS_PFCP_REQUESTED_QOS_MONITORING_TYPE, &l, &v);
    ABTS_INT_EQUAL(tc, 0xf0, v[0]);
    /* Reporting Thresholds: flags DLCI, ULCI, DLDR, ULDR; 2, 2, 5 and 5 octets of values */
    find_ie(tc, octet.data, octet.len, OGS_PFCP_REPORTING_THRESHOLDS_TYPE, &l, &v);
    ABTS_INT_EQUAL(tc, 1 + 2 + 2 + 5 + 5, l);
    ABTS_INT_EQUAL(tc, 0x0f, v[0]);
    ABTS_INT_EQUAL(tc, 7500, (v[1] << 8) | v[2]);
    /* no Packet Delay Thresholds, no Measurement Period */
    find_ie(tc, octet.data, octet.len, OGS_PFCP_PACKET_DELAY_THRESHOLDS_TYPE, &l, &v);
    ABTS_TRUE(tc, v == NULL);
    find_ie(tc, octet.data, octet.len, OGS_PFCP_MEASUREMENT_PERIOD_TYPE, &l, &v);
    ABTS_TRUE(tc, v == NULL);

    ABTS_TRUE(tc, ogs_pfcp_parse_qos_monitoring_control(&out, &octet) > 0);
    ABTS_TRUE(tc, !memcmp(&in, &out, sizeof(in)));

    /* available bitrate is in octet 6 */
    memset(&in, 0, sizeof(in));
    in.qfi = 9;
    in.dl_avail_bitrate = true;
    in.event_triggered = true;
    ABTS_TRUE(tc, ogs_pfcp_build_qos_monitoring_control(&octet, &in, buf, sizeof(buf)) > 0);
    find_ie(tc, octet.data, octet.len, OGS_PFCP_REQUESTED_QOS_MONITORING_TYPE, &l, &v);
    ABTS_INT_EQUAL(tc, 0x00, v[0]);
    ABTS_INT_EQUAL(tc, 0x01, v[1]);
}

static void qosmon_measurement(abts_case *tc, void *data)
{
    ogs_pfcp_qos_monitoring_measurement_t in, out;
    ogs_tlv_octet_t octet;
    uint8_t buf[32];
    const uint8_t *v;

    /* delays: flags DLPD, ULPD, RPPD and the three fields in this order */
    memset(&in, 0, sizeof(in));
    in.dl_presence = in.ul_presence = in.rt_presence = true;
    in.dl = 11; in.ul = 22; in.rt = 33;
    ABTS_INT_EQUAL(tc, 13, ogs_pfcp_build_qos_monitoring_measurement(&octet, &in, buf, sizeof(buf)));
    v = octet.data;
    ABTS_INT_EQUAL(tc, 0x07, v[0]);
    ABTS_INT_EQUAL(tc, 11, v[4]);
    ABTS_INT_EQUAL(tc, 22, v[8]);
    ABTS_INT_EQUAL(tc, 33, v[12]);
    ABTS_TRUE(tc, ogs_pfcp_parse_qos_monitoring_measurement(&out, &octet) == 13);
    ABTS_TRUE(tc, !memcmp(&in, &out, sizeof(in)));

    /* measurement failure: PLMF alone, no delay fields */
    memset(&in, 0, sizeof(in));
    in.failure = true;
    ABTS_INT_EQUAL(tc, 1, ogs_pfcp_build_qos_monitoring_measurement(&octet, &in, buf, sizeof(buf)));
    ABTS_INT_EQUAL(tc, 0x08, ((uint8_t *)octet.data)[0]);

    /* congestion information (two octets, 9574 is 95.74 %) and average data rate (five octets in kbit/s) */
    memset(&in, 0, sizeof(in));
    in.dl_con_presence = in.ul_con_presence = true;
    in.dl_con = 9574; in.ul_con = 10000;
    in.dl_rate_presence = in.ul_rate_presence = true;
    in.dl_rate = 5000000000ULL; in.ul_rate = 1234;
    ABTS_INT_EQUAL(tc, 1 + 2 + 2 + 5 + 5, ogs_pfcp_build_qos_monitoring_measurement(&octet, &in, buf, sizeof(buf)));
    v = octet.data;
    ABTS_INT_EQUAL(tc, 0xf0, v[0]);
    ABTS_INT_EQUAL(tc, 9574, (v[1] << 8) | v[2]);
    ABTS_INT_EQUAL(tc, 10000, (v[3] << 8) | v[4]);
    ABTS_TRUE(tc, ogs_pfcp_parse_qos_monitoring_measurement(&out, &octet) == 15);
    ABTS_TRUE(tc, !memcmp(&in, &out, sizeof(in)));

    /* a truncated measurement is refused */
    octet.len = 3;
    ABTS_TRUE(tc, ogs_pfcp_parse_qos_monitoring_measurement(&out, &octet) < 0);
}

/* A control IE with the QFIs given: the IE of the first one and a QFI IE of each of the others appended (table 7.5.2.9-3: several QFI IEs may be present) */
static void control_with_qfis(ogs_tlv_octet_t *octet, uint8_t *buf, ogs_pfcp_qos_monitoring_control_t *c, const uint8_t *qfis, int n)
{
    int i, len;

    c->qfi = qfis[0];
    ogs_pfcp_build_qos_monitoring_control(octet, c, buf, 128);
    len = octet->len;
    for (i = 1; i < n; i++) {
        buf[len++] = OGS_PFCP_QFI_TYPE >> 8; buf[len++] = OGS_PFCP_QFI_TYPE & 0xff;
        buf[len++] = 0; buf[len++] = 1;
        buf[len++] = qfis[i];
    }
    octet->len = len;
}

/* TS 29.244 table 7.5.2.9-3: the QFI IEs of one control IE are all QoS flows to monitor */
static void qosmon_control_qfis(abts_case *tc, void *data)
{
    ogs_pfcp_qos_monitoring_control_t c;
    ogs_tlv_octet_t octet;
    uint8_t buf[256], qfis[8];
    const uint8_t in[3] = { 5, 9, 12 };

    memset(&c, 0, sizeof(c));
    c.dl_delay = true;
    c.event_triggered = true;
    control_with_qfis(&octet, buf, &c, in, 3);
    ABTS_INT_EQUAL(tc, 3, ogs_pfcp_parse_qos_monitoring_qfis(qfis, 8, &octet));
    ABTS_INT_EQUAL(tc, 5, qfis[0]);
    ABTS_INT_EQUAL(tc, 9, qfis[1]);
    ABTS_INT_EQUAL(tc, 12, qfis[2]);
    ABTS_INT_EQUAL(tc, 2, ogs_pfcp_parse_qos_monitoring_qfis(qfis, 2, &octet));

    /* GTPUPM is bit 4 of the first octet of the Requested QoS Monitoring */
    memset(&c, 0, sizeof(c));
    c.qfi = 1;
    c.rt_delay = true;
    c.gtpu_path_monitoring = true;
    ABTS_TRUE(tc, ogs_pfcp_build_qos_monitoring_control(&octet, &c, buf, 128) > 0);
    {
        ogs_pfcp_qos_monitoring_control_t out;
        const uint8_t *v;
        int l;

        find_ie(tc, octet.data, octet.len, OGS_PFCP_REQUESTED_QOS_MONITORING_TYPE, &l, &v);
        ABTS_INT_EQUAL(tc, 0x0c, v[0]);
        ABTS_TRUE(tc, ogs_pfcp_parse_qos_monitoring_control(&out, &octet) > 0);
        ABTS_TRUE(tc, out.gtpu_path_monitoring && out.rt_delay);
    }
}

/*
 * TS 29.244 clauses 5.39.2 and 7.5.2.9: a Create SRR or Update SRR with several control IEs (each with its QFIs) is a list of QoS flows; the
 * controls of an Update SRR replace the list; an Update SRR without a control IE leaves none (the monitoring stops); a control for the
 * available bitrate, or for GTP-U path monitoring with no GPQM feature, is refused.
 */
static void qosmon_srr_lists(abts_case *tc, void *data)
{
    ogs_pfcp_sess_t sess;
    ogs_pfcp_srr_t *srr = NULL;
    ogs_pfcp_qos_monitoring_control_t c;
    ogs_tlv_octet_t controls[4];
    uint8_t bufs[4][256], id = 7, cause = 0, offending = 0;
    ogs_tlv_octet_t srr_id;
    const uint8_t a[2] = { 5, 6 }, b[1] = { 9 };

    ogs_app()->pool.sess = 4;
    ogs_app()->pool.nf = 4;
    ogs_pfcp_context_init();
    memset(&sess, 0, sizeof(sess));
    srr_id.data = &id;
    srr_id.len = 1;
    memset(controls, 0, sizeof(controls));

    memset(&c, 0, sizeof(c));
    c.dl_delay = c.ul_delay = true;
    c.periodic = true;
    c.period_presence = true;
    c.period = 4;
    control_with_qfis(&controls[0], bufs[0], &c, a, 2);
    memset(&c, 0, sizeof(c));
    c.dl_data_rate = true;
    c.event_triggered = true;
    c.thr_rate_dl_presence = true;
    c.thr_rate_dl = 100;
    control_with_qfis(&controls[1], bufs[1], &c, b, 1);

    cause = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    srr = ogs_pfcp_handle_srr(&sess, true, &srr_id, controls, 4, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, srr);
    ABTS_INT_EQUAL(tc, 3, srr->num_of_qos_monitoring);
    ABTS_INT_EQUAL(tc, 5, srr->qos_monitoring[0].qfi);
    ABTS_INT_EQUAL(tc, 6, srr->qos_monitoring[1].qfi);
    ABTS_TRUE(tc, srr->qos_monitoring[1].dl_delay && srr->qos_monitoring[1].period == 4);
    ABTS_INT_EQUAL(tc, 9, srr->qos_monitoring[2].qfi);
    ABTS_TRUE(tc, srr->qos_monitoring[2].dl_data_rate && srr->qos_monitoring[2].thr_rate_dl == 100);

    /* an Update SRR gives the new list: one control */
    memset(&controls[1], 0, sizeof(controls[1]));
    srr = ogs_pfcp_handle_srr(&sess, false, &srr_id, controls, 4, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, srr);
    ABTS_INT_EQUAL(tc, 2, srr->num_of_qos_monitoring);

    /* an Update SRR without the control IE: no QoS monitoring is left */
    memset(controls, 0, sizeof(controls));
    srr = ogs_pfcp_handle_srr(&sess, false, &srr_id, controls, 4, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, srr);
    ABTS_INT_EQUAL(tc, 0, srr->num_of_qos_monitoring);

    /* the available bitrate, and GTP-U path monitoring that the UPF does not advertise, are refused and the rule is left as it was */
    memset(&c, 0, sizeof(c));
    c.dl_avail_bitrate = true;
    c.event_triggered = true;
    control_with_qfis(&controls[0], bufs[0], &c, b, 1);
    cause = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    ABTS_TRUE(tc, ogs_pfcp_handle_srr(&sess, false, &srr_id, controls, 4, &cause, &offending) == NULL);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_RULE_CREATION_MODIFICATION_FAILURE, cause);
    ABTS_INT_EQUAL(tc, OGS_PFCP_QOS_MONITORING_PER_QOS_FLOW_CONTROL_INFORMATION_TYPE, offending);
    memset(&c, 0, sizeof(c));
    c.rt_delay = true;
    c.gtpu_path_monitoring = true;
    control_with_qfis(&controls[0], bufs[0], &c, b, 1);
    cause = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    ABTS_TRUE(tc, ogs_pfcp_handle_srr(&sess, false, &srr_id, controls, 4, &cause, &offending) == NULL);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_RULE_CREATION_MODIFICATION_FAILURE, cause);

    ogs_pfcp_srr_remove_all(&sess);
    ogs_pfcp_context_final();
}

/* TS 29.244 tables 7.5.2.1-1 and 7.5.4.1-1: several Create SRR, Update SRR and Remove SRR IEs, and several control IEs in one SRR, go through the codec */
static void qosmon_message_lists(abts_case *tc, void *data)
{
    ogs_pfcp_message_t *msg = ogs_calloc(1, sizeof(*msg)), *out = NULL;
    ogs_pfcp_session_modification_request_t *req = &msg->pfcp_session_modification_request;
    ogs_pfcp_srr_t srr[3];
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t ids[3] = { 2, 66, 130 }, bufs[3][512], rid[2] = { 70, 71 };
    int i;

    memset(srr, 0, sizeof(srr));
    for (i = 0; i < 3; i++) {
        srr[i].id = ids[i];
        srr[i].num_of_qos_monitoring = 2;
        srr[i].qos_monitoring[0].qfi = 2 + i;
        srr[i].qos_monitoring[0].dl_delay = true;
        srr[i].qos_monitoring[1].qfi = 3 + i;
        srr[i].qos_monitoring[1].dl_congestion = true;
        srr[i].qos_monitoring[1].event_triggered = true;
    }
    ogs_pfcp_build_create_srr(&req->create_srr[0], &srr[0], bufs[0], sizeof(bufs[0]));
    ogs_pfcp_build_create_srr(&req->create_srr[1], &srr[1], bufs[1], sizeof(bufs[1]));
    ogs_pfcp_build_update_srr(&req->update_srr[0], &srr[2], bufs[2], sizeof(bufs[2]));
    for (i = 0; i < 2; i++) {
        req->remove_srr[i].presence = 1;
        req->remove_srr[i].srr_id.presence = 1;
        req->remove_srr[i].srr_id.data = &rid[i];
        req->remove_srr[i].srr_id.len = 1;
    }
    msg->h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    pkbuf = ogs_pfcp_build_msg(msg);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_free(msg);
    /* the PFCP header without SEID (the transaction adds it on the way out): version 1, type, length of what follows the first four octets, sequence number, spare */
    {
        uint8_t *h = ogs_pkbuf_push(pkbuf, 8);
        uint16_t length = pkbuf->len - 4;

        memset(h, 0, 8);
        h[0] = 0x20;
        h[1] = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
        h[2] = length >> 8;
        h[3] = length & 0xff;
    }

    out = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, out);
    req = &out->pfcp_session_modification_request;
    ABTS_TRUE(tc, req->create_srr[0].presence && req->create_srr[1].presence && !req->create_srr[2].presence);
    ABTS_TRUE(tc, req->update_srr[0].presence && !req->update_srr[1].presence);
    ABTS_TRUE(tc, req->remove_srr[0].presence && req->remove_srr[1].presence && !req->remove_srr[2].presence);
    ABTS_INT_EQUAL(tc, 66, ((uint8_t *)req->create_srr[1].srr_id.data)[0]);
    ABTS_INT_EQUAL(tc, 71, ((uint8_t *)req->remove_srr[1].srr_id.data)[0]);
    ABTS_TRUE(tc, req->create_srr[0].qos_monitoring_per_qos_flow_control_information[0].len > 0);
    ABTS_TRUE(tc, req->create_srr[0].qos_monitoring_per_qos_flow_control_information[1].len > 0);
    ABTS_TRUE(tc, req->update_srr[0].qos_monitoring_per_qos_flow_control_information[1].len > 0);
    ABTS_INT_EQUAL(tc, 0, req->create_srr[0].qos_monitoring_per_qos_flow_control_information[2].len);
    ogs_free(out);
    ogs_pkbuf_free(pkbuf);
}

abts_suite *test_pfcp_qosmon(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, qosmon_control_delay, NULL);
    abts_run_test(suite, qosmon_control_congestion_data_rate, NULL);
    abts_run_test(suite, qosmon_measurement, NULL);
    abts_run_test(suite, qosmon_control_qfis, NULL);
    abts_run_test(suite, qosmon_srr_lists, NULL);
    abts_run_test(suite, qosmon_message_lists, NULL);

    return suite;
}
