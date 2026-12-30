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
 * Build one TMGI-form multicast MBS session information entry (8 octets: 1
 * header octet, the length octet 6 of the TMGI and its 6 octets, TS 24.008
 * clause 10.5.6.13 from octet 2) into `out`, with the MCC and MNC in NAS
 * order (ogs_nas_from_plmn_id()). The vectors of
 * mbs_nas_container_test7_spec_vector() and
 * mbs_nas_container_test15_three_digit_mnc() are written by hand from the
 * clause instead.
 */
#define TEST_TMGI_ENTRY_LEN 8
static void build_tmgi_entry(uint8_t *out, const char *mbs_service_id,
        uint8_t mcc1, uint8_t mcc2, uint8_t mcc3,
        uint8_t mnc1, uint8_t mnc2, uint8_t mnc3,
        uint8_t operation)
{
    ogs_plmn_id_t plmn_id;
    ogs_nas_plmn_id_t nas_plmn_id;

    plmn_id.mcc1 = mcc1;
    plmn_id.mcc2 = mcc2;
    plmn_id.mcc3 = mcc3;
    plmn_id.mnc1 = mnc1;
    plmn_id.mnc2 = mnc2;
    plmn_id.mnc3 = mnc3;

    out[0] = make_header(TEST_TYPE_TMGI, operation);
    out[1] = 6;
    ogs_ascii_to_hex((char *)mbs_service_id, (int)strlen(mbs_service_id),
            out + 2, 3);
    ogs_nas_from_plmn_id(&nas_plmn_id, &plmn_id);
    memcpy(out + 5, &nas_plmn_id, OGS_PLMN_ID_LEN);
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

static ogs_plmn_id_t serving_plmn_id;

/* (a) single TMGI + Join entry decodes correctly. */
static void mbs_nas_container_test1_tmgi_join(abts_case *tc, void *data)
{
    uint8_t buf[TEST_TMGI_ENTRY_LEN];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    build_tmgi_entry(buf, "0A1B2C", 1, 2, 3, 4, 5, 6, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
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
    uint8_t buf[TEST_TMGI_ENTRY_LEN];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    build_tmgi_entry(buf, "FEDCBA", 7, 8, 9, 1, 0, 2, TEST_OP_LEAVE);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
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
    uint8_t buf[2 * TEST_TMGI_ENTRY_LEN];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    build_tmgi_entry(buf, "111111", 1, 1, 1, 1, 1, 1, TEST_OP_JOIN);
    build_tmgi_entry(buf + TEST_TMGI_ENTRY_LEN, "222222", 2, 2, 2, 2, 2, 2, TEST_OP_LEAVE);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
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

/* (d) SSM-IPv4 entry followed by a TMGI entry: the SSM entry has its
 * addresses and is not recognized until it has a TMGI; the following TMGI
 * entry is recognized. */
static void mbs_nas_container_test4_ssm_then_tmgi(abts_case *tc, void *data)
{
    uint8_t buf[9 + TEST_TMGI_ENTRY_LEN];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    buf[0] = make_header(TEST_TYPE_SSM_IPV4, TEST_OP_JOIN);
    /* 4 octets source + 4 octets destination IPv4 */
    memset(buf + 1, 0xAA, 4);
    memset(buf + 5, 0xBB, 4);

    build_tmgi_entry(buf + 9, "333333", 3, 3, 3, 3, 3, 3, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
    ABTS_INT_EQUAL(tc, 2, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    ABTS_TRUE(tc, !info->recognized);
    ABTS_TRUE(tc, info->has_ssm);
    ABTS_INT_EQUAL(tc, TEST_OP_JOIN, info->operation);
    ABTS_TRUE(tc, info->ssm.src_ip_addr.ipv4 && !info->ssm.src_ip_addr.ipv6);
    ABTS_TRUE(tc, info->ssm.src_ip_addr.addr == 0xAAAAAAAA);
    ABTS_TRUE(tc, info->ssm.dest_ip_addr.ipv4 &&
            info->ssm.dest_ip_addr.addr == 0xBBBBBBBB);

    info = ogs_list_next(info);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "333333", 3, 3, 3, 3, 3, 3, TEST_OP_JOIN);

    smf_mbs_nas_session_info_list_free(&list);
}

/* (e) a truncated TMGI entry (declares TMGI type and the length 6 but has
 * fewer than 6 octets remaining) -- confirms clean stop, count reflects only
 * entries fully parsed before truncation, no crash. */
static void mbs_nas_container_test5_truncated(abts_case *tc, void *data)
{
    uint8_t buf[4]; /* header, length, 2 octets: needs 8, only 4 present */
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    int count;

    buf[0] = make_header(TEST_TYPE_TMGI, TEST_OP_JOIN);
    buf[1] = 6;
    buf[2] = 0x02;
    buf[3] = 0x03;

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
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
    uint8_t buf[1 + TEST_TMGI_ENTRY_LEN];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    int count;

    buf[0] = make_header(TEST_TYPE_RESERVED, TEST_OP_JOIN);
    build_tmgi_entry(buf + 1, "444444", 4, 4, 4, 4, 4, 4, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
    ABTS_INT_EQUAL(tc, 0, count);
    ABTS_PTR_EQUAL(tc, NULL, ogs_list_first(&list));

    smf_mbs_nas_session_info_list_free(&list);
}

/* The TMGI of the vector of test 7 by the digits of its PLMN, not by the
 * names of the fields of ogs_plmn_id_t (they are laid out as Open5GS has
 * them: mnc1 is the nibble of the MNC digit 3 of octet 7 of the figure). */
static void check_hand_written_tmgi_entry(abts_case *tc,
        smf_mbs_nas_session_info_t *info, smf_mbs_nas_operation_e operation)
{
    char *mcc, *mnc;

    ABTS_TRUE(tc, info->recognized);
    ABTS_STR_EQUAL(tc, "AF0ECE", info->tmgi.mbs_service_id);
    mcc = ogs_plmn_id_mcc_string(&info->tmgi.plmn_id);
    mnc = ogs_plmn_id_mnc_string(&info->tmgi.plmn_id);
    ABTS_STR_EQUAL(tc, "001", mcc);
    ABTS_STR_EQUAL(tc, "01", mnc);
    ogs_free(mcc);
    ogs_free(mnc);
    ABTS_INT_EQUAL(tc, (int)operation, (int)info->operation);
}

/* (g) the entry written by hand from TS 24.501 V19.8.0 clause 9.11.4.30 and
 * TS 24.008 V18.8.0 clause 10.5.6.13 (starting from octet 2): the header
 * octet 05 (MBS operation "Join multicast MBS session" 01, type "Temporary
 * Mobile Group Identity (TMGI)" 01), the length octet 06, the MBMS Service
 * ID af 0e ce, and the MCC 001 and MNC 01 as octets 00 f1 10 (octet 6: MCC
 * digit 2 and 1; octet 7: MNC digit 3, "1111" for a MNC of two digits, and
 * MCC digit 3; octet 8: MNC digit 2 and 1). Then the same with the leave
 * (09), in one container of 16 octets: the IE is 8 octets at least with its
 * IEI and the two octets of length, of which 5 are octet 4 and the TMGI of
 * length 3. */
static void mbs_nas_container_test7_spec_vector(abts_case *tc, void *data)
{
    static const uint8_t buf[] = {
        0x05, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x09, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    container.length = sizeof(buf);
    container.buffer = (void *)buf;

    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
    ABTS_INT_EQUAL(tc, 2, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    check_hand_written_tmgi_entry(tc, info, TEST_OP_JOIN);

    info = ogs_list_next(info);
    ABTS_PTR_NOTNULL(tc, info);
    check_hand_written_tmgi_entry(tc, info, TEST_OP_LEAVE);

    smf_mbs_nas_session_info_list_free(&list);
}

/* (h) a TMGI of length 3 (no MCC and MNC) is an entry of 5 octets, and a
 * TMGI of the serving PLMN; the entry after it keeps its own PLMN. */
static void mbs_nas_container_test8_tmgi_without_plmn(abts_case *tc,
        void *data)
{
    uint8_t buf[5 + TEST_TMGI_ENTRY_LEN];
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    int count;

    buf[0] = make_header(TEST_TYPE_TMGI, TEST_OP_JOIN);
    buf[1] = 3;
    buf[2] = 0xaf;
    buf[3] = 0x0e;
    buf[4] = 0xce;
    build_tmgi_entry(buf + 5, "555555", 5, 5, 5, 5, 5, 5, TEST_OP_JOIN);

    container.length = sizeof(buf);
    container.buffer = buf;

    ogs_plmn_id_build(&serving_plmn_id, 1, 1, 2);
    count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
    ABTS_INT_EQUAL(tc, 2, count);

    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    ABTS_TRUE(tc, info->recognized);
    check_hand_written_tmgi_entry(tc, info, TEST_OP_JOIN);

    info = ogs_list_next(info);
    ABTS_PTR_NOTNULL(tc, info);
    check_tmgi_entry(tc, info, "555555", 5, 5, 5, 5, 5, 5, TEST_OP_JOIN);

    smf_mbs_nas_session_info_list_free(&list);
}

/* (i) a TMGI of a length that TS 24.008 figure 10.5.154 does not allow (4,
 * and 0) gives no entry length: scanning stops at it, the entries before it
 * are kept, the ones after are not parsed. */
static void mbs_nas_container_test9_bad_tmgi_length(abts_case *tc, void *data)
{
    uint8_t lengths[] = { 4, 0, 7 };
    uint8_t buf[TEST_TMGI_ENTRY_LEN + 8 + TEST_TMGI_ENTRY_LEN];
    int i;

    for (i = 0; i < (int)sizeof(lengths); i++) {
        ogs_nas_requested_mbs_container_t container;
        ogs_list_t list;
        int count;

        build_tmgi_entry(buf, "666666", 6, 6, 6, 6, 6, 6, TEST_OP_JOIN);
        memset(buf + TEST_TMGI_ENTRY_LEN, 0, 8);
        buf[TEST_TMGI_ENTRY_LEN] = make_header(TEST_TYPE_TMGI, TEST_OP_JOIN);
        buf[TEST_TMGI_ENTRY_LEN + 1] = lengths[i];
        build_tmgi_entry(buf + TEST_TMGI_ENTRY_LEN + 8, "777777", 7, 7, 7, 7,
                7, 7, TEST_OP_JOIN);

        container.length = sizeof(buf);
        container.buffer = buf;

        count = smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list);
        ABTS_INT_EQUAL(tc, 1, count);
        check_tmgi_entry(tc, ogs_list_first(&list), "666666", 6, 6, 6, 6, 6,
                6, TEST_OP_JOIN);

        smf_mbs_nas_session_info_list_free(&list);
    }
}

/* The Received MBS container that answers a Requested MBS container, written
 * by hand from TS 24.501 V19.8.0 clause 9.11.4.31, figure 9.11.4.31.2: octet
 * 4 is "Rejection cause | MSAI | MD" and octet 5 "0 0 0 | IPAT | MSCI | MTI |
 * IPAE", then the TMGI from octet 2 of TS 24.008 figure 10.5.154 (length
 * octet 06, af 0e ce, 00 f1 10 for MCC 001 and MNC 01). The MBS decision is
 * 010 "MBS join is accepted", 011 "MBS join is rejected" and 100 "Remove UE
 * from multicast MBS session"; the Rejection cause 101 is "Session context
 * not found": a join that is accepted is 02 00, one that is rejected for it
 * 1010 0011 = a3 00, a leave 04 00. The container is 9 octets for one
 * information, as the clause gives for the IE with its IEI and two octets of
 * length as the least. */
static void mbs_nas_container_test10_received_accepted(abts_case *tc,
        void *data)
{
    static const uint8_t request[] = {
        0x05, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10 };
    static const uint8_t expected[] = {
        0x02, 0x00, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    uint8_t *buffer = NULL;
    uint16_t length = 0;
    int count;

    container.length = sizeof(request);
    container.buffer = (void *)request;
    ABTS_INT_EQUAL(tc, 1,
            smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list));
    info = ogs_list_first(&list);
    info->mbs_sess_found = true;

    count = smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length);
    ABTS_INT_EQUAL(tc, 1, count);
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }

    smf_mbs_nas_session_info_list_free(&list);
}

static void mbs_nas_container_test11_received_rejected_and_leave(
        abts_case *tc, void *data)
{
    static const uint8_t request[] = {
        0x05, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x09, 0x06, 0x00, 0x00, 0x01, 0x00, 0xf1, 0x10 };
    static const uint8_t expected[] = {
        0xa3, 0x00, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x04, 0x00, 0x06, 0x00, 0x00, 0x01, 0x00, 0xf1, 0x10 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    uint8_t *buffer = NULL;
    uint16_t length = 0;
    int count;

    container.length = sizeof(request);
    container.buffer = (void *)request;
    ABTS_INT_EQUAL(tc, 2,
            smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list));
    /* neither entry correlated: the join is for a TMGI this SMF holds no MBS
     * Session for, the leave names none either and is still answered */

    count = smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length);
    ABTS_INT_EQUAL(tc, 2, count);
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }

    smf_mbs_nas_session_info_list_free(&list);
}

/* An entry that is not recognized (here a source specific IP multicast
 * address, which names no TMGI) has no Received MBS information, and a
 * container of none is not built. */
static void mbs_nas_container_test12_received_none(abts_case *tc, void *data)
{
    static const uint8_t request[] = {
        0x06, 0xc0, 0x00, 0x02, 0x01, 0xe8, 0x00, 0x00, 0x45 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    uint8_t *buffer = (uint8_t *)request;
    uint16_t length = 99;

    container.length = sizeof(request);
    container.buffer = (void *)request;
    ABTS_INT_EQUAL(tc, 1,
            smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list));

    ABTS_INT_EQUAL(tc, 0,
            smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length));
    ABTS_PTR_EQUAL(tc, NULL, buffer);
    ABTS_INT_EQUAL(tc, 0, length);

    smf_mbs_nas_session_info_list_free(&list);
}

/* TS 24.501 V19.8.0 clause 6.3.2.2: the SMF "may include in the Received MBS
 * container IE the MBS service area for each multicast MBS session and include
 * in it the MBS TAI list, the NR CGI list or both, that identify the service
 * area(s) for the local MBS service;". An accepted join carries the area of
 * its session: the MSAI says both lists, the TAI list is a 5GS TAI list from
 * its length octet, the NR CGI list a length and NR CGIs of 8 octets. A
 * rejected join carries none. */
static void mbs_nas_container_test13_received_accepted_with_area(
        abts_case *tc, void *data)
{
    static const uint8_t request[] = {
        0x05, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x05, 0x06, 0x00, 0x00, 0x01, 0x00, 0xf1, 0x10 };
    static const uint8_t expected[] = {
        0x1a, 0x00, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        /* MBS TAI list: length, type 2 with one TAI, PLMN, TAC 000001 */
        0x07, 0x40, 0x00, 0xf1, 0x10, 0x00, 0x00, 0x01,
        /* NR CGI list: length, NR Cell ID 123456789 and 00000000A, PLMN */
        0x10, 0x12, 0x34, 0x56, 0x78, 0x90, 0x00, 0xf1, 0x10,
              0x00, 0x00, 0x00, 0x00, 0xa0, 0x00, 0xf1, 0x10,
        /* the join that is rejected */
        0xa3, 0x00, 0x06, 0x00, 0x00, 0x01, 0x00, 0xf1, 0x10 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list, tai_list, ncgi_tai_list;
    ogs_mbs_service_area_t area;
    ogs_tai_t tai;
    ogs_ncgi_tai_t ncgi_tai;
    ogs_ncgi_t cell1, cell2;
    ogs_plmn_id_t plmn_id;
    smf_mbs_nas_session_info_t *info = NULL;
    uint8_t *buffer = NULL;
    uint16_t length = 0;

    ogs_plmn_id_build(&plmn_id, 1, 1, 2);
    memset(&tai, 0, sizeof(tai));
    tai.plmn_id = plmn_id;
    tai.tac = (char *)"1";
    memset(&cell1, 0, sizeof(cell1));
    cell1.plmn_id = plmn_id;
    cell1.nr_cell_id = (char *)"123456789";
    memset(&cell2, 0, sizeof(cell2));
    cell2.plmn_id = plmn_id;
    cell2.nr_cell_id = (char *)"00000000a";
    memset(&ncgi_tai, 0, sizeof(ncgi_tai));
    ncgi_tai.tai = tai;
    ogs_list_init(&ncgi_tai.cell_list);
    ogs_list_add(&ncgi_tai.cell_list, &cell1);
    ogs_list_add(&ncgi_tai.cell_list, &cell2);
    ogs_list_init(&tai_list);
    ogs_list_add(&tai_list, &tai);
    ogs_list_init(&ncgi_tai_list);
    ogs_list_add(&ncgi_tai_list, &ncgi_tai);
    memset(&area, 0, sizeof(area));
    area.tai_list = &tai_list;
    area.ncgi_tai_list = &ncgi_tai_list;

    container.length = sizeof(request);
    container.buffer = (void *)request;
    ABTS_INT_EQUAL(tc, 2,
            smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list));
    info = ogs_list_first(&list);
    info->mbs_sess_found = true;
    info->service_area = &area;
    /* the second join names no MBS Session: no area even if one is given */
    info = ogs_list_next(info);
    info->service_area = &area;

    ABTS_INT_EQUAL(tc, 2,
            smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length));
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, length == sizeof(expected) &&
                memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }

    smf_mbs_nas_session_info_list_free(&list);
}

/* The Received MBS information of an MBS service area update: MD 001 with the
 * area; none when there is no area or it does not fit (17 TAIs, more than a
 * 5GS TAI list holds). */
static void mbs_nas_container_test14_service_area_update(
        abts_case *tc, void *data)
{
    static const uint8_t expected[] = {
        0x09, 0x00, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x07, 0x40, 0x00, 0xf1, 0x10, 0x00, 0x00, 0x2a };
    ogs_tmgi_t tmgi;
    ogs_list_t tai_list;
    ogs_mbs_service_area_t area;
    ogs_tai_t tai[17];
    uint8_t *buffer = NULL;
    uint16_t length = 0;
    int i;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"AF0ECE";
    ogs_plmn_id_build(&tmgi.plmn_id, 1, 1, 2);
    memset(tai, 0, sizeof(tai));
    ogs_list_init(&tai_list);
    for (i = 0; i < 17; i++) {
        tai[i].plmn_id = tmgi.plmn_id;
        tai[i].tac = (char *)"2a";
    }
    ogs_list_add(&tai_list, &tai[0]);
    memset(&area, 0, sizeof(area));
    area.tai_list = &tai_list;

    ABTS_INT_EQUAL(tc, 1, smf_mbs_nas_build_service_area_update(
                &tmgi, &area, &buffer, &length));
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, length == sizeof(expected) &&
                memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }

    ABTS_INT_EQUAL(tc, 0, smf_mbs_nas_build_service_area_update(
                &tmgi, NULL, &buffer, &length));
    ABTS_PTR_EQUAL(tc, NULL, buffer);
    for (i = 1; i < 17; i++)
        ogs_list_add(&tai_list, &tai[i]);
    ABTS_INT_EQUAL(tc, 0, smf_mbs_nas_build_service_area_update(
                &tmgi, &area, &buffer, &length));
    ABTS_PTR_EQUAL(tc, NULL, buffer);
    ABTS_INT_EQUAL(tc, 0, length);
}

/* MCC 310 and MNC 410, of three digits, as octets 13 00 14 (TS 24.008
 * figure 10.5.154: octet 7 MNC digit 3 and MCC digit 3; octet 8 MNC digit 2
 * and 1): decoded from the join and encoded back in the answer. */
static void mbs_nas_container_test15_three_digit_mnc(abts_case *tc,
        void *data)
{
    static const uint8_t request[] = {
        0x05, 0x06, 0xaf, 0x0e, 0xce, 0x13, 0x00, 0x14 };
    static const uint8_t expected[] = {
        0x02, 0x00, 0x06, 0xaf, 0x0e, 0xce, 0x13, 0x00, 0x14 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    uint8_t *buffer = NULL;
    uint16_t length = 0;
    char *mcc, *mnc;

    container.length = sizeof(request);
    container.buffer = (void *)request;
    ABTS_INT_EQUAL(tc, 1,
            smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list));
    info = ogs_list_first(&list);
    ABTS_PTR_NOTNULL(tc, info);
    mcc = ogs_plmn_id_mcc_string(&info->tmgi.plmn_id);
    mnc = ogs_plmn_id_mnc_string(&info->tmgi.plmn_id);
    ABTS_STR_EQUAL(tc, "310", mcc);
    ABTS_STR_EQUAL(tc, "410", mnc);
    ogs_free(mcc);
    ogs_free(mnc);
    info->mbs_sess_found = true;

    ABTS_INT_EQUAL(tc, 1,
            smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length));
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, length == sizeof(expected) &&
                memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }

    smf_mbs_nas_session_info_list_free(&list);
}

/* The same PLMN, built by the SMF, encoded as octets 13 00 14 in the TMGI and
 * in the TAI of the area of an MBS service area update. */
static void mbs_nas_container_test16_three_digit_mnc_encode(abts_case *tc,
        void *data)
{
    static const uint8_t expected[] = {
        0x09, 0x00, 0x06, 0xaf, 0x0e, 0xce, 0x13, 0x00, 0x14,
        0x07, 0x40, 0x13, 0x00, 0x14, 0x00, 0x00, 0x2a };
    ogs_tmgi_t tmgi;
    ogs_list_t tai_list;
    ogs_mbs_service_area_t area;
    ogs_tai_t tai;
    uint8_t *buffer = NULL;
    uint16_t length = 0;

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = (char *)"AF0ECE";
    ogs_plmn_id_build(&tmgi.plmn_id, 310, 410, 3);
    memset(&tai, 0, sizeof(tai));
    tai.plmn_id = tmgi.plmn_id;
    tai.tac = (char *)"2a";
    ogs_list_init(&tai_list);
    ogs_list_add(&tai_list, &tai);
    memset(&area, 0, sizeof(area));
    area.tai_list = &tai_list;

    ABTS_INT_EQUAL(tc, 1, smf_mbs_nas_build_service_area_update(
                &tmgi, &area, &buffer, &length));
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, length == sizeof(expected) &&
                memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }
}

/* TS 24.501 V19.8.0 clause 6.3.2.2: “If the UE has set the Type of multicast MBS session ID to "Source specific IP multicast address" in the Requested MBS container IE for certain multicast MBS session(s) in the PDU SESSION MODIFICATION REQUEST message, the SMF shall include the Source IP address information and Destination IP address information in the Received MBS information together with the TMGI for each of those multicast MBS sessions.” */

/* (q) a join by an IPv4 SSM and a leave by an IPv6 SSM, each given the TMGI
 * of its session, and a join by an SSM of no session: for a join octet 5
 * carries IPAE (bit 1) and, for IPv6, IPAT (bit 5), and the addresses follow
 * the TMGI; the leave (Remove UE) carries neither (TS 24.501 clause
 * 9.11.4.31, NOTE 1); the SSM without a TMGI gets no Received MBS
 * information. */
static void mbs_nas_container_test17_received_for_ssm(abts_case *tc,
        void *data)
{
    static const uint8_t request[] = {
        0x06, 0x0a, 0x00, 0x00, 0x09, 0xe8, 0x01, 0x02, 0x03,
        0x0b,
        0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01,
        0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34,
        0x06, 0x0a, 0x00, 0x00, 0x0a, 0xe8, 0x01, 0x02, 0x04 };
    static const uint8_t expected[] = {
        0x02, 0x01, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x0a, 0x00, 0x00, 0x09, 0xe8, 0x01, 0x02, 0x03,
        0x04, 0x00, 0x06, 0xaf, 0x0e, 0xcf, 0x00, 0xf1, 0x10 };
    static const uint8_t expected_joins[] = {
        0x02, 0x01, 0x06, 0xaf, 0x0e, 0xce, 0x00, 0xf1, 0x10,
        0x0a, 0x00, 0x00, 0x09, 0xe8, 0x01, 0x02, 0x03,
        0x02, 0x11, 0x06, 0xaf, 0x0e, 0xcf, 0x00, 0xf1, 0x10,
        0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01,
        0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
    ogs_nas_requested_mbs_container_t container;
    ogs_list_t list;
    smf_mbs_nas_session_info_t *info = NULL;
    ogs_tmgi_t tmgi;
    uint8_t *buffer = NULL;
    uint16_t length = 0;

    container.length = sizeof(request);
    container.buffer = (void *)request;
    ABTS_INT_EQUAL(tc, 3,
            smf_mbs_nas_parse_requested_mbs_container(&container, &serving_plmn_id, &list));

    memset(&tmgi, 0, sizeof(tmgi));
    ogs_plmn_id_build(&tmgi.plmn_id, 1, 1, 2);
    info = ogs_list_first(&list);
    ABTS_TRUE(tc, info->has_ssm && !info->recognized);
    tmgi.mbs_service_id = (char *)"af0ece";
    smf_mbs_nas_session_info_set_tmgi(info, &tmgi);
    ABTS_TRUE(tc, info->recognized);
    info->mbs_sess_found = true;
    info = ogs_list_next(info);
    ABTS_TRUE(tc, info->has_ssm && info->ssm.src_ip_addr.ipv6);
    ABTS_INT_EQUAL(tc, TEST_OP_LEAVE, info->operation);
    tmgi.mbs_service_id = (char *)"af0ecf";
    smf_mbs_nas_session_info_set_tmgi(info, &tmgi);

    ABTS_INT_EQUAL(tc, 2,
            smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length));
    ABTS_INT_EQUAL(tc, (int)sizeof(expected), length);
    ABTS_PTR_NOTNULL(tc, buffer);
    if (buffer) {
        ABTS_TRUE(tc, length == sizeof(expected) &&
                memcmp(buffer, expected, sizeof(expected)) == 0);
        ogs_free(buffer);
    }

    /* the IPv6 SSM as a join */
    info->operation = TEST_OP_JOIN;
    info->mbs_sess_found = true;
    buffer = NULL;
    ABTS_INT_EQUAL(tc, 2,
            smf_mbs_nas_build_received_mbs_container(&list, &buffer, &length));
    ABTS_INT_EQUAL(tc, (int)sizeof(expected_joins), length);
    if (buffer) {
        ABTS_TRUE(tc, length == sizeof(expected_joins) &&
                memcmp(buffer, expected_joins, sizeof(expected_joins)) == 0);
        ogs_free(buffer);
    }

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
    abts_run_test(suite, mbs_nas_container_test7_spec_vector, NULL);
    abts_run_test(suite, mbs_nas_container_test8_tmgi_without_plmn, NULL);
    abts_run_test(suite, mbs_nas_container_test9_bad_tmgi_length, NULL);
    abts_run_test(suite, mbs_nas_container_test10_received_accepted, NULL);
    abts_run_test(suite, mbs_nas_container_test11_received_rejected_and_leave,
            NULL);
    abts_run_test(suite, mbs_nas_container_test12_received_none, NULL);
    abts_run_test(suite, mbs_nas_container_test13_received_accepted_with_area,
            NULL);
    abts_run_test(suite, mbs_nas_container_test14_service_area_update, NULL);
    abts_run_test(suite, mbs_nas_container_test15_three_digit_mnc, NULL);
    abts_run_test(suite, mbs_nas_container_test16_three_digit_mnc_encode,
            NULL);
    abts_run_test(suite, mbs_nas_container_test17_received_for_ssm, NULL);

    return suite;
}
