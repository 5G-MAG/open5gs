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

abts_suite *test_pfcp_qosmon(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, qosmon_control_delay, NULL);
    abts_run_test(suite, qosmon_control_congestion_data_rate, NULL);
    abts_run_test(suite, qosmon_measurement, NULL);

    return suite;
}
