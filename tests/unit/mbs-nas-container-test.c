/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

#include "ogs-ngap.h"
#include "core/abts.h"

#include "mbs-nas.h"

/* TS 24.501 V17.9.0 clause 9.11.4.30, header octet of one multicast MBS
 * session information entry: bits 1-2 "Type of multicast MBS session ID",
 * bits 3-4 "MBS operation", bits 5-8 spare. */
#define TEST_TYPE_TMGI      0x1
#define TEST_TYPE_SSM_IPV4  0x2
#define TEST_TYPE_RESERVED  0x0

#define TEST_OP_JOIN   SMF_MBS_NAS_OPERATION_JOIN
#define TEST_OP_LEAVE  SMF_MBS_NAS_OPERATION_LEAVE

static uint8_t make_header(uint8_t type, uint8_t operation)
{
    return (uint8_t)((type & 0x03) | ((operation & 0x03) << 2));
}

/*
 * Build one TMGI-form multicast MBS session information entry (7 octets: 1
 * header octet + 6 TMGI octets) into `out`, using the real NGAP-side TMGI
 * encoder (ogs_ngap_5gs_tmgi_to_ASN(), lib/ngap/conv.c) so the entry carries
 * a genuinely correctly-encoded TMGI rather than a hand-picked byte string.
 * Mirrors ngap_message_test6_tmgi_conv() in ngap-message-test.c.
 */
static void build_tmgi_entry(uint8_t *out, const char *mbs_service_id,
        uint8_t mcc1, uint8_t mcc2, uint8_t mcc3,
        uint8_t mnc1, uint8_t mnc2, uint8_t mnc3,
        uint8_t operation)
{
    ogs_tmgi_t tmgi;
    NGAP_TMGI_t asn_tmgi;

    memset(&tmgi, 0, sizeof(tmgi));
    memset(&asn_tmgi, 0, sizeof(asn_tmgi));

    tmgi.mbs_service_id = (char *)mbs_service_id;
    tmgi.plmn_id.mcc1 = mcc1;
    tmgi.plmn_id.mcc2 = mcc2;
    tmgi.plmn_id.mcc3 = mcc3;
    tmgi.plmn_id.mnc1 = mnc1;
    tmgi.plmn_id.mnc2 = mnc2;
    tmgi.plmn_id.mnc3 = mnc3;

    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &asn_tmgi);

    out[0] = make_header(TEST_TYPE_TMGI, operation);
    memcpy(out + 1, asn_tmgi.buf, 6);

    ogs_free(asn_tmgi.buf);
}

static void check_tmgi_entry(abts_case *tc, smf_mbs_nas_session_info_t *info,
        const char *mbs_service_id,
        uint8_t mcc1, uint8_t mcc2, uint8_t mcc3,
        uint8_t mnc1, uint8_t mnc2, uint8_t mnc3,
        smf_mbs_nas_operation_e operation)
{
    ABTS_TRUE(tc, info->recognized);
    ABTS_STR_EQUAL(tc, mbs_service_id, info->tmgi.mbs_service_id);
    ABTS_INT_EQUAL(tc, mcc1, info->tmgi.plmn_id.mcc1);
    ABTS_INT_EQUAL(tc, mcc2, info->tmgi.plmn_id.mcc2);
    ABTS_INT_EQUAL(tc, mcc3, info->tmgi.plmn_id.mcc3);
    ABTS_INT_EQUAL(tc, mnc1, info->tmgi.plmn_id.mnc1);
    ABTS_INT_EQUAL(tc, mnc2, info->tmgi.plmn_id.mnc2);
    ABTS_INT_EQUAL(tc, mnc3, info->tmgi.plmn_id.mnc3);
    ABTS_INT_EQUAL(tc, (int)operation, (int)info->operation);
}

/* (a) single TMGI + Join entry decodes correctly. */
static void mbs_nas_container_test1_tmgi_join(abts_case *tc, void *data)
{
    uint8_t buf[7];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    build_tmgi_entry(buf, "0A1B2C", 1, 2, 3, 4, 5, 6, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &list);
    ABTS_INT_EQUAL(tc, 1, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "0A1B2C", 1, 2, 3, 4, 5, 6, TEST_OP_JOIN);
    ABTS_PTR_EQUAL(tc, NULL, ogs_list_next(info));

    smf_mbs_nas_session_info_list_free(&list);
}

/* (b) single TMGI + Leave entry decodes correctly. */
static void mbs_nas_container_test2_tmgi_leave(abts_case *tc, void *data)
{
    uint8_t buf[7];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    build_tmgi_entry(buf, "FEDCBA", 7, 8, 9, 1, 0, 2, TEST_OP_LEAVE);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &list);
    ABTS_INT_EQUAL(tc, 1, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "FEDCBA", 7, 8, 9, 1, 0, 2, TEST_OP_LEAVE);

    smf_mbs_nas_session_info_list_free(&list);
}

/* (c) two entries (one Join, one Leave, different TMGIs) -- confirms
 * multi-entry walking and ordering. */
static void mbs_nas_container_test3_two_entries(abts_case *tc, void *data)
{
    uint8_t buf[14];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    build_tmgi_entry(buf, "111111", 1, 1, 1, 1, 1, 1, TEST_OP_JOIN);
    build_tmgi_entry(buf + 7, "222222", 2, 2, 2, 2, 2, 2, TEST_OP_LEAVE);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &list);
    ABTS_INT_EQUAL(tc, 2, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "111111", 1, 1, 1, 1, 1, 1, TEST_OP_JOIN);

    info = ogs_list_next(info);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "222222", 2, 2, 2, 2, 2, 2, TEST_OP_LEAVE);

    ABTS_PTR_EQUAL(tc, NULL, ogs_list_next(info));

    smf_mbs_nas_session_info_list_free(&list);
}

/* (d) SSM-IPv4 entry followed by a TMGI entry -- confirms skip-and-continue
 * and that the SSM entry is marked unrecognized while the following TMGI
 * entry is still correctly recognized. */
static void mbs_nas_container_test4_ssm_then_tmgi(abts_case *tc, void *data)
{
    uint8_t buf[9 + 7];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    buf[0] = make_header(TEST_TYPE_SSM_IPV4, TEST_OP_JOIN);
    /* 4 octets source + 4 octets destination IPv4, content irrelevant --
     * this SMF does not act on SSM session IDs (TMGI only). */
    memset(buf + 1, 0xAA, 8);

    build_tmgi_entry(buf + 9, "333333", 3, 3, 3, 3, 3, 3, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &list);
    ABTS_INT_EQUAL(tc, 2, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    ABTS_TRUE(tc, !info->recognized);

    info = ogs_list_next(info);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "333333", 3, 3, 3, 3, 3, 3, TEST_OP_JOIN);

    smf_mbs_nas_session_info_list_free(&list);
}

/* (e) a truncated TMGI entry (declares TMGI type but has fewer than 6
 * octets remaining) -- confirms clean stop, count reflects only entries
 * fully parsed before truncation, no crash. */
static void mbs_nas_container_test5_truncated(abts_case *tc, void *data)
{
    uint8_t buf[4]; /* header + 3 octets: needs 7, only 4 present */
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    int count;

    buf[0] = make_header(TEST_TYPE_TMGI, TEST_OP_JOIN);
    buf[1] = 0x01;
    buf[2] = 0x02;
    buf[3] = 0x03;

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &list);
    ABTS_INT_EQUAL(tc, 0, count);
    ABTS_PTR_EQUAL(tc, NULL, ogs_list_first(&list));

    smf_mbs_nas_session_info_list_free(&list);
}

/* (f) a reserved-Type entry (00) followed by what would otherwise be a
 * valid TMGI entry -- confirms scanning stops at the reserved-type entry
 * (TS 24.501 V17.9.0 clause 9.11.4.30 defines an entry's length from its
 * type, so a reserved type's length cannot be determined) and the
 * following entry is NOT parsed. */
static void mbs_nas_container_test6_reserved_type_stops(abts_case *tc,
        void *data)
{
    uint8_t buf[1 + 7];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    int count;

    buf[0] = make_header(TEST_TYPE_RESERVED, TEST_OP_JOIN);
    build_tmgi_entry(buf + 1, "444444", 4, 4, 4, 4, 4, 4, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &list);
    ABTS_INT_EQUAL(tc, 0, count);
    ABTS_PTR_EQUAL(tc, NULL, ogs_list_first(&list));

    smf_mbs_nas_session_info_list_free(&list);
}

abts_suite *test_mbs_nas_container(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, mbs_nas_container_test1_tmgi_join, NULL);
    abts_run_test(suite, mbs_nas_container_test2_tmgi_leave, NULL);
    abts_run_test(suite, mbs_nas_container_test3_two_entries, NULL);
    abts_run_test(suite, mbs_nas_container_test4_ssm_then_tmgi, NULL);
    abts_run_test(suite, mbs_nas_container_test5_truncated, NULL);
    abts_run_test(suite, mbs_nas_container_test6_reserved_type_stops, NULL);

    return suite;
}
