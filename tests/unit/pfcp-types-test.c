/*
 * Parsing of the PFCP information elements whose octets come from a peer must report an error, not abort.
 */

#include "ogs-pfcp.h"
#include "core/abts.h"

/* Multicast Transport Information (TS 29.244 cl. 8.2.207): spare, C-TEID, destination address, source address;
 * each address is one octet (Address Type in bits 8-7, Address Length in bits 6-1) and the address. */
static void multicast_transport_information_func(abts_case *tc, void *data)
{
    static const uint8_t good4[] = {
        0x00, 0x00, 0x00, 0x00, 0x2a,
        0x04, 232, 1, 1, 1,
        0x04, 10, 1, 2, 3 };
    static const uint8_t good6[] = {
        0x00, 0x00, 0x00, 0x00, 0x2a,
        0x50, 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34,
        0x50, 0xfd, 0x99, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02 };
    ogs_pfcp_multicast_transport_information_t mti;
    ogs_tlv_octet_t octet;
    uint8_t buf[sizeof(good6) + 1];
    size_t n;

    ogs_log_install_domain(&__ogs_pfcp_domain, "pfcp", ogs_core()->log.level);

    /* well formed: IPv4 and IPv6 */
    octet.presence = 1;
    octet.data = (void *)good4;
    octet.len = sizeof(good4);
    ABTS_INT_EQUAL(tc, (int)sizeof(good4), ogs_pfcp_parse_multicast_transport_information(&mti, &octet));
    ABTS_INT_EQUAL(tc, 0, mti.ip_multicast_distribution_address.address_type);
    octet.data = (void *)good6;
    octet.len = sizeof(good6);
    ABTS_INT_EQUAL(tc, (int)sizeof(good6), ogs_pfcp_parse_multicast_transport_information(&mti, &octet));
    ABTS_INT_EQUAL(tc, 1, mti.ip_source_address.address_type);

    /* every truncation of a well formed string is an error */
    for (n = 0; n < sizeof(good4); n++) {
        octet.data = buf;
        octet.len = n;
        memcpy(buf, good4, n);
        ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_multicast_transport_information(&mti, &octet));
    }
    for (n = 0; n < sizeof(good6); n++) {
        octet.data = buf;
        octet.len = n;
        memcpy(buf, good6, n);
        ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_multicast_transport_information(&mti, &octet));
    }

    /* octets left over */
    memcpy(buf, good4, sizeof(good4));
    buf[sizeof(good4)] = 0;
    octet.data = buf;
    octet.len = sizeof(good4) + 1;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_multicast_transport_information(&mti, &octet));

    /* the length does not match the type */
    memcpy(buf, good4, sizeof(good4));
    buf[5] = 0x08;      /* IPv4, length 8 */
    octet.len = sizeof(good4);
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_multicast_transport_information(&mti, &octet));
    memcpy(buf, good4, sizeof(good4));
    buf[10] = 0x44;     /* a type that is neither IPv4 nor IPv6 */
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_multicast_transport_information(&mti, &octet));

    /* no octets at all */
    octet.data = NULL;
    octet.len = 0;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_multicast_transport_information(&mti, &octet));
}

/* TS 29.244 V19.6.0 clause 7.1: a field of several octets goes most significant octet first, so the C-TEID is in
 * octets 6 to 9 of the Multicast Transport Information as on the N3mb G-PDUs; the structure keeps it as received,
 * like the addresses beside it. */
static void multicast_transport_information_c_teid_func(abts_case *tc, void *data)
{
    ogs_pfcp_multicast_transport_information_t in, out;
    ogs_tlv_octet_t octet;
    uint8_t buf[64];
    const uint8_t *wire = buf;
    int16_t len;

    memset(&in, 0, sizeof(in));
    in.c_teid = htobe32(0x00006cfd);
    in.ip_multicast_distribution_address.address_type = 0;
    in.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    in.ip_multicast_distribution_address.ipv4_addr = htobe32(0xef000009);
    in.ip_source_address.address_type = 0;
    in.ip_source_address.address_length = OGS_IPV4_LEN;
    in.ip_source_address.ipv4_addr = htobe32(0x7f000007);

    len = ogs_pfcp_build_multicast_transport_information(&octet, &in, buf, sizeof(buf));
    ABTS_INT_EQUAL(tc, 15, len);
    ABTS_INT_EQUAL(tc, 0x00, wire[1]);
    ABTS_INT_EQUAL(tc, 0x00, wire[2]);
    ABTS_INT_EQUAL(tc, 0x6c, wire[3]);
    ABTS_INT_EQUAL(tc, 0xfd, wire[4]);
    ABTS_INT_EQUAL(tc, 0xef, wire[6]);

    octet.len = len;
    ABTS_INT_EQUAL(tc, len, ogs_pfcp_parse_multicast_transport_information(&out, &octet));
    ABTS_INT_EQUAL(tc, 0x00006cfd, be32toh(out.c_teid));
    ABTS_INT_EQUAL(tc, 0xef000009, be32toh(out.ip_multicast_distribution_address.ipv4_addr));
    ABTS_INT_EQUAL(tc, 0x7f000007, be32toh(out.ip_source_address.ipv4_addr));
}

/* A PFCP Node Report Request without SEID: the header (version 1, type 12, length, sequence number) and the IEs. */
static ogs_pkbuf_t *node_report_request_pkbuf(const uint8_t *ies, size_t len)
{
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, OGS_MAX_SDU_LEN);
    uint8_t hdr[8];

    ogs_assert(pkbuf);
    hdr[0] = 0x20;
    hdr[1] = OGS_PFCP_NODE_REPORT_REQUEST_TYPE;
    hdr[2] = (4 + len) >> 8;
    hdr[3] = (4 + len) & 0xff;
    hdr[4] = hdr[5] = 0;
    hdr[6] = 1;
    hdr[7] = 0;
    ogs_pkbuf_put_data(pkbuf, hdr, sizeof(hdr));
    ogs_pkbuf_put_data(pkbuf, ies, len);
    return pkbuf;
}

/* User Plane Path Failure Report (TS 29.244 Table 7.4.5.1.2-1): "More than one IE with this type may be included to
 * represent multiple remote GTP-U peers towards which a user plane path failure has been detected." */
static void path_failure_report_peers_func(abts_case *tc, void *data)
{
    static const uint8_t ies[] = {
        0x00, 0x3c, 0x00, 0x05, 0x00, 127, 0, 0, 1,              /* Node ID */
        0x00, 0x65, 0x00, 0x01, 0x01,                            /* Node Report Type: UPFR */
        0x00, 0x66, 0x00, 0x27,                                  /* User Plane Path Failure Report */
          0x00, 0x67, 0x00, 0x09, 0x02, 0x00, 0x00, 10, 0, 0, 1, 0x00, 0x00,   /* flags V4, 10.0.0.1, no DI, no NI */
          0x00, 0x67, 0x00, 0x09, 0x02, 0x00, 0x00, 10, 0, 0, 2, 0x00, 0x00,
          0x00, 0x67, 0x00, 0x09, 0x02, 0x00, 0x00, 10, 0, 0, 3, 0x00, 0x00 };
    ogs_pfcp_message_t *message;
    ogs_pkbuf_t *pkbuf, *built, *with_header;
    ogs_pfcp_message_t *out;
    ogs_pfcp_node_id_t node_id;
    uint8_t peer_data[3][7];
    int i;

    ogs_log_install_domain(&__ogs_pfcp_domain, "pfcp", ogs_core()->log.level);

    pkbuf = node_report_request_pkbuf(ies, sizeof(ies));
    message = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, message);
    if (!message) {
        ogs_pkbuf_free(pkbuf);
        return;
    }
    for (i = 0; i < 3; i++) {
        ABTS_INT_EQUAL(tc, 1, message->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].presence);
        if (message->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].presence)
            ABTS_INT_EQUAL(tc, i + 1,
                ((uint8_t *)message->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].data)[6]);
    }
    ABTS_INT_EQUAL(tc, 0, message->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[3].presence);
    ogs_pfcp_message_free(message);
    ogs_pkbuf_free(pkbuf);

    /* the builder writes every peer */
    out = ogs_calloc(1, sizeof(*out));
    ogs_assert(out);
    memset(&node_id, 0, sizeof(node_id));
    out->pfcp_node_report_request.node_id.presence = 1;
    out->pfcp_node_report_request.node_id.data = &node_id;
    out->pfcp_node_report_request.node_id.len = 5;
    out->pfcp_node_report_request.node_report_type.presence = 1;
    out->pfcp_node_report_request.node_report_type.data = "\x01";
    out->pfcp_node_report_request.node_report_type.len = 1;
    for (i = 0; i < 3; i++) {
        memcpy(peer_data[i], "\x02\x00\x00\x0a\x00\x00\x00", 7);
        peer_data[i][6] = i + 1;
        out->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].presence = 1;
        out->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].data = peer_data[i];
        out->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].len = 7;
    }
    out->pfcp_node_report_request.user_plane_path_failure_report.presence = 1;
    out->h.type = OGS_PFCP_NODE_REPORT_REQUEST_TYPE;
    built = ogs_pfcp_build_msg(out);
    ABTS_PTR_NOTNULL(tc, built);
    ogs_free(out);
    if (!built)
        return;
    with_header = node_report_request_pkbuf(built->data, built->len);
    ogs_pkbuf_free(built);
    message = ogs_pfcp_parse_msg(with_header);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        for (i = 0; i < 3; i++)
            ABTS_INT_EQUAL(tc, 1, message->pfcp_node_report_request.user_plane_path_failure_report.remote_gtp_u_peers[i].presence);
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(with_header);
}

/* UP Function Features (TS 29.244 cl. 8.2.25): the octets up to 15 are read and kept: "14/1 MBSCH", "12/8 EML4S", "13/1 PDUSM", "15/3 ULM" */
static void up_function_features_func(abts_case *tc, void *data)
{
    ogs_pfcp_up_function_features_t f;
    uint8_t octets[10];     /* octets 5 to 14 of the IE */

    ABTS_INT_EQUAL(tc, 10, (int)sizeof(f));

    memset(octets, 0, sizeof(octets));
    octets[14 - 5] = 0x01;
    memcpy(&f, octets, sizeof(f));
    ABTS_INT_EQUAL(tc, 1, f.mbsch);
    ABTS_INT_EQUAL(tc, 0, f.octet12 | f.octet13);

    memset(octets, 0, sizeof(octets));
    octets[12 - 5] = 0x80;
    octets[13 - 5] = 0x01;
    memcpy(&f, octets, sizeof(f));
    ABTS_INT_EQUAL(tc, 1, f.eml4s);
    ABTS_INT_EQUAL(tc, 1, f.pdusm);
    ABTS_INT_EQUAL(tc, 0, f.mbsch);

    /* the flag set in the structure is the bit of the octet */
    memset(&f, 0, sizeof(f));
    f.mbsch = 1;
    ABTS_INT_EQUAL(tc, 0x01, f.octet14);
    ABTS_INT_EQUAL(tc, 0, f.octet5 | f.octet11 | f.octet12 | f.octet13);
}

/* An SDF Filter whose Flow Description cannot be compiled is a semantically invalid value (TS 29.244 V19.6.0 clause 7.6.8:
 * "the receiver of a PFCP signalling message Request including a mandatory or a verifiable conditional information element
 * with a semantically invalid Value shall discard the request"): it is reported, also when the Flow Description is empty */
static void sdf_filter_flow_description_func(abts_case *tc, void *data)
{
    static const char *const invalid[] = { "", "permit", "garbage" };
    uint8_t octets[64];
    ogs_pfcp_tlv_pdi_t pdi;
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(invalid); i++) {
        size_t len = strlen(invalid[i]);

        memset(octets, 0, sizeof(octets));
        octets[0] = 0x01;       /* FD */
        octets[2] = (uint8_t)(len >> 8);
        octets[3] = (uint8_t)len;
        memcpy(octets + 4, invalid[i], len);
        memset(&pdi, 0, sizeof(pdi));
        pdi.sdf_filter[0].presence = 1;
        pdi.sdf_filter[0].data = octets;
        pdi.sdf_filter[0].len = (uint16_t)(4 + len);
        ABTS_INT_EQUAL(tc, OGS_ERROR, ogs_pfcp_check_sdf_filters(&pdi));
    }
}

/* TS 29.244 V19.6.0 clause 8.1.1: "Length: this field contains the length of the IE excluding the first four octets, which
 * are common for all IEs (Type and Length) and is denoted "n" in Figure 8.1.1-1 and in Figure 8.1.1-2." A grouped IE of
 * length 0 is present with no member, and the message is parsed, the IEs after it too: its handler answers the missing
 * members (clause 7.6.6). */
static void empty_grouped_ie_func(abts_case *tc, void *data)
{
    static const uint8_t octets[] = {
        0x21, 50, 0x00, 37,                         /* Session Establishment Request with a SEID, length */
        0, 0, 0, 0, 0, 0, 0, 0,                     /* SEID */
        0x00, 0x00, 0x01, 0x00,                     /* sequence number, spare */
        0x00, 60, 0x00, 5, 0x00, 127, 0, 0, 1,      /* Node ID: IPv4 127.0.0.1 */
        0x00, 1, 0x00, 0,                           /* Create PDR of length 0 */
        0x00, 3, 0x00, 8, 0x00, 108, 0x00, 4, 0, 0, 0, 1,  /* Create FAR: FAR ID 1 */
    };
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, sizeof(octets));
    ogs_pfcp_message_t *message = NULL;

    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_pkbuf_put_data(pkbuf, octets, sizeof(octets));
    message = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;

        ABTS_INT_EQUAL(tc, 1, req->node_id.presence);
        ABTS_INT_EQUAL(tc, 1, req->create_pdr[0].presence);
        ABTS_INT_EQUAL(tc, 0, req->create_pdr[0].pdr_id.presence);
        ABTS_INT_EQUAL(tc, 0, req->create_pdr[0].pdi.presence);
        ABTS_INT_EQUAL(tc, 1, req->create_far[0].presence);
        ABTS_INT_EQUAL(tc, 1, req->create_far[0].far_id.presence);
        ABTS_INT_EQUAL(tc, 1, req->create_far[0].far_id.u32);
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);
}

static void mbs_session_identifier_of(ogs_pfcp_mbs_session_identifier_t *id, uint32_t service_id)
{
    const uint8_t plmn_id_901_70[] = { 0x09, 0xf1, 0x07 };

    memset(id, 0, sizeof(*id));
    id->tmgif = 1;
    id->tmgi.mbs_service_id[0] = service_id >> 16;
    id->tmgi.mbs_service_id[1] = service_id >> 8;
    id->tmgi.mbs_service_id[2] = service_id;
    memcpy(id->tmgi.plmn_id, plmn_id_901_70, sizeof(plmn_id_901_70));
}

/*
 * TS 29.244 V19.6.0 tables 7.5.4.1-1 and 7.5.5.1-1: a PDU session may take part in several MBS sessions, "Several IEs within
 * the same IE type may be present" for the MBS Session N4 Control Information and the MBS Session N4 Information, and the PDI of a
 * PDR names one of them.
 */
static void mbs_session_n4_information_func(abts_case *tc, void *data)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message)), *parsed = NULL;
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
    ogs_pfcp_session_modification_response_t *rsp = &message->pfcp_session_modification_response;
    ogs_pfcp_mbs_session_identifier_t id;
    ogs_pfcp_mbs_n4_control_information_t control[2], control_read;
    ogs_pfcp_mbs_n4_information_t info[2], info_read;
    ogs_pfcp_mbs_ref_t ref;
    ogs_pkbuf_t *pkbuf = NULL;
    uint16_t offending = 0;
    int i;

    memset(control, 0, sizeof(control));
    mbs_session_identifier_of(&id, 0x010203);
    ogs_pfcp_mbs_ref_set(&control[0].ref, &id, true, 0x0102);
    control[0].has_multicast_transport = true;
    control[0].multicast_transport.c_teid = htobe32(0x00010009);
    control[0].multicast_transport.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    control[0].multicast_transport.ip_multicast_distribution_address.ipv4_addr = inet_addr("232.1.1.1");
    control[0].multicast_transport.ip_source_address.address_length = OGS_IPV4_LEN;
    control[0].multicast_transport.ip_source_address.ipv4_addr = inet_addr("127.0.0.7");
    mbs_session_identifier_of(&id, 0x040506);
    ogs_pfcp_mbs_ref_set(&control[1].ref, &id, false, 0);

    for (i = 0; i < 2; i++)
        ogs_pfcp_build_mbs_n4_control_information(&req->mbs_session_n4_control_information[i], &control[i]);
    message->h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    pkbuf = ogs_pfcp_build_msg(message);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memset(pkbuf->data, 0, OGS_PFCP_HEADER_LEN);
    ((ogs_pfcp_header_t *)pkbuf->data)->seid_presence = 1;
    ((ogs_pfcp_header_t *)pkbuf->data)->type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    parsed = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, parsed);
    for (i = 0; i < 2; i++) {
        ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, ogs_pfcp_parse_mbs_n4_control_information(&control_read,
                &parsed->pfcp_session_modification_request.mbs_session_n4_control_information[i], &offending));
        ABTS_TRUE(tc, ogs_pfcp_mbs_ref_equal(&control_read.ref, &control[i].ref));
        ABTS_TRUE(tc, !ogs_pfcp_mbs_ref_equal(&control_read.ref, &control[1-i].ref));
        ABTS_INT_EQUAL(tc, i == 0, control_read.has_multicast_transport);
        if (i == 0)
            ABTS_TRUE(tc, control_read.multicast_transport.c_teid == htobe32(0x00010009) &&
                    control_read.multicast_transport.ip_source_address.ipv4_addr == inet_addr("127.0.0.7"));
    }
    ABTS_INT_EQUAL(tc, 0, parsed->pfcp_session_modification_request.mbs_session_n4_control_information[2].presence);
    ogs_pfcp_message_free(parsed);
    ogs_pkbuf_free(pkbuf);

    /* the same MBS session with another Area Session ID is another reception */
    ref = control[0].ref;
    ref.area_session_id[1]++;
    ABTS_TRUE(tc, !ogs_pfcp_mbs_ref_equal(&ref, &control[0].ref));
    ref.has_area_session_id = false;
    ABTS_TRUE(tc, !ogs_pfcp_mbs_ref_equal(&ref, &control[0].ref));

    memset(message, 0, sizeof(*message));
    memset(info, 0, sizeof(info));
    info[0].ref = control[0].ref;
    info[0].n19mb_dl_tunnel_len = 5 + OGS_IPV4_LEN;
    info[0].n19mb_dl_tunnel.ipv4 = 1;
    info[0].n19mb_dl_tunnel.teid = 0x11223344;
    info[0].n19mb_dl_tunnel.addr = inet_addr("127.0.0.8");
    info[0].flags.new_n19mb_dl_tunnel = 1;
    info[1].ref = control[1].ref;
    info[1].flags.n19mb_dl_tunnel_removal = 1;
    for (i = 0; i < 2; i++)
        ogs_pfcp_build_mbs_n4_information(&rsp->mbs_session_n4_information[i], &info[i]);
    message->h.type = OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE;
    pkbuf = ogs_pfcp_build_msg(message);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memset(pkbuf->data, 0, OGS_PFCP_HEADER_LEN);
    ((ogs_pfcp_header_t *)pkbuf->data)->seid_presence = 1;
    ((ogs_pfcp_header_t *)pkbuf->data)->type = OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE;
    parsed = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, parsed);
    rsp = &parsed->pfcp_session_modification_response;

    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED,
            ogs_pfcp_parse_mbs_n4_information(&info_read, &rsp->mbs_session_n4_information[0], &offending));
    ABTS_TRUE(tc, ogs_pfcp_mbs_ref_equal(&info_read.ref, &control[0].ref));
    ABTS_INT_EQUAL(tc, 5 + OGS_IPV4_LEN, info_read.n19mb_dl_tunnel_len);
    ABTS_INT_EQUAL(tc, 0x11223344, (int)info_read.n19mb_dl_tunnel.teid);
    ABTS_TRUE(tc, info_read.n19mb_dl_tunnel.addr == inet_addr("127.0.0.8"));
    /* clause 8.2.211: bit 1 NN19DT, bit 3 N19DTR */
    ABTS_INT_EQUAL(tc, 0x01, info_read.flags.value);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED,
            ogs_pfcp_parse_mbs_n4_information(&info_read, &rsp->mbs_session_n4_information[1], &offending));
    ABTS_INT_EQUAL(tc, 0, info_read.n19mb_dl_tunnel_len);
    ABTS_INT_EQUAL(tc, 0x04, info_read.flags.value);

    /* a tunnel shorter than its flags tell, and an Area Session ID that has not two octets, are refused */
    rsp->mbs_session_n4_information[0].n19mb_dl_tunnel_id.len -= 1;
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT,
            ogs_pfcp_parse_mbs_n4_information(&info_read, &rsp->mbs_session_n4_information[0], &offending));
    ABTS_INT_EQUAL(tc, OGS_PFCP_F_TEID_TYPE, offending);
    rsp->mbs_session_n4_information[0].area_session_id.len = 1;
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT,
            ogs_pfcp_parse_mbs_n4_information(&info_read, &rsp->mbs_session_n4_information[0], &offending));
    rsp->mbs_session_n4_information[1].mbs_session_identifier.presence = 0;
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_MANDATORY_IE_MISSING,
            ogs_pfcp_parse_mbs_n4_information(&info_read, &rsp->mbs_session_n4_information[1], &offending));
    ABTS_INT_EQUAL(tc, OGS_PFCP_MBS_SESSION_IDENTIFIER_TYPE, offending);

    ogs_pfcp_message_free(parsed);
    ogs_pkbuf_free(pkbuf);
    ogs_free(message);
}

static ogs_ip_t ip_of(const char *address)
{
    ogs_ip_t ip;

    memset(&ip, 0, sizeof(ip));
    if (strchr(address, ':')) {
        ip.ipv6 = 1;
        ip.len = OGS_IPV6_LEN;
        ogs_assert(inet_pton(AF_INET6, address, ip.addr6) == 1);
    } else {
        ip.ipv4 = 1;
        ip.len = OGS_IPV4_LEN;
        ip.addr = inet_addr(address);
    }
    return ip;
}

static bool flow_has(const ogs_pfcp_ip_multicast_flow_t *flow, const char *group, const char *source)
{
    ogs_ip_t g = ip_of(group), s;

    if (source)
        s = ip_of(source);
    return ogs_pfcp_ip_multicast_flow_match(flow, g.ipv6 ? AF_INET6 : AF_INET,
            g.ipv6 ? (void *)g.addr6 : (void *)&g.addr, !source ? NULL : s.ipv6 ? (void *)s.addr6 : (void *)&s.addr);
}

static ogs_pfcp_message_t *sent_and_read(ogs_pfcp_message_t *message, uint8_t type, ogs_pkbuf_t **pkbuf)
{
    message->h.type = type;
    *pkbuf = ogs_pfcp_build_msg(message);
    ogs_assert(*pkbuf);
    ogs_pkbuf_push(*pkbuf, OGS_PFCP_HEADER_LEN);
    memset((*pkbuf)->data, 0, OGS_PFCP_HEADER_LEN);
    ((ogs_pfcp_header_t *)(*pkbuf)->data)->seid_presence = 1;
    ((ogs_pfcp_header_t *)(*pkbuf)->data)->type = type;
    return ogs_pfcp_parse_msg(*pkbuf);
}

/* TS 29.244 V19.6.0 clause 5.25: an uplink PDR that controls IGMP or MLD has its flows next to the PDI, a downlink one in it */
static void ip_multicast_of_pdr_func(abts_case *tc, void *data)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message)), *parsed = NULL;
    ogs_pfcp_session_modification_request_t *req = &message->pfcp_session_modification_request;
    ogs_pfcp_ip_multicast_flow_t flow[3], read;
    ogs_pfcp_pdr_t *pdr = ogs_calloc(2, sizeof(*pdr));
    ogs_pfcp_far_t far;
    ogs_pfcp_urr_t urr[2];
    ogs_pfcp_sess_t sess;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_ip_t group, source;
    uint8_t cause = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    uint16_t offending = 0;
    int i;

    group = ip_of("239.1.1.1");
    ogs_pfcp_ip_multicast_flow_set(&flow[0], &group, NULL);
    group = ip_of("ff3e::1");
    source = ip_of("2001:db8::1");
    ogs_pfcp_ip_multicast_flow_set(&flow[1], &group, &source);
    group = ip_of("232.0.0.0");
    source = ip_of("10.1.0.0");
    ogs_pfcp_ip_multicast_flow_set(&flow[2], &group, &source);
    flow[2].group.range = true;
    flow[2].group.end = ip_of("232.0.0.255");
    flow[2].source[0].has_mask_prefix_len = true;
    flow[2].source[0].mask_prefix_len = 17;
    flow[2].source[1].addr = ip_of("192.0.2.7");
    flow[2].num_of_source = 2;

    memset(&far, 0, sizeof(far));
    far.id = 1;
    memset(urr, 0, sizeof(urr));
    for (i = 0; i < 2; i++) {
        urr[i].id = i + 1;
        pdr[0].urr[i] = &urr[i];
        pdr[i].id = i + 1;
        pdr[i].far = &far;
    }
    pdr[0].num_of_urr = 2;
    pdr[0].src_if = OGS_PFCP_INTERFACE_ACCESS;
    pdr[0].predefined_rule[0] = (char *)"igmp";
    pdr[0].predefined_rule[1] = (char *)"mld";
    ogs_pfcp_pdr_set_ip_multicast(&pdr[0], flow, 3);
    pdr[1].src_if = OGS_PFCP_INTERFACE_CORE;
    pdr[1].src_if_type_presence = true;
    pdr[1].src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;
    pdr[1].dnn = ogs_strdup("iptv");
    ogs_pfcp_pdr_set_ip_multicast(&pdr[1], &flow[1], 1);

    ogs_pfcp_pdrbuf_init();
    for (i = 0; i < 2; i++)
        ogs_pfcp_build_create_pdr(&req->create_pdr[i], i, &pdr[i]);
    parsed = sent_and_read(message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, &pkbuf);
    ABTS_PTR_NOTNULL(tc, parsed);
    ogs_pfcp_pdrbuf_clear();
    req = &parsed->pfcp_session_modification_request;

    ABTS_INT_EQUAL(tc, 0, req->create_pdr[0].pdi.ip_multicast_addressing_info[0].presence);
    ABTS_INT_EQUAL(tc, 1, req->create_pdr[0].ip_multicast_addressing_info[2].presence);
    ABTS_INT_EQUAL(tc, 0, req->create_pdr[0].ip_multicast_addressing_info[3].presence);
    ABTS_INT_EQUAL(tc, 4, req->create_pdr[0].activate_predefined_rules[0].len);
    ABTS_TRUE(tc, memcmp(req->create_pdr[0].activate_predefined_rules[1].data, "mld", 3) == 0);
    ABTS_INT_EQUAL(tc, 0, req->create_pdr[1].ip_multicast_addressing_info[0].presence);
    ABTS_INT_EQUAL(tc, 1, req->create_pdr[1].pdi.ip_multicast_addressing_info[0].presence);

    for (i = 0; i < 3; i++) {
        ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, ogs_pfcp_parse_ip_multicast_flow(&read,
                &req->create_pdr[0].ip_multicast_addressing_info[i].ip_multicast_address,
                req->create_pdr[0].ip_multicast_addressing_info[i].source_ip_address, &offending));
        ABTS_INT_EQUAL(tc, flow[i].num_of_source, read.num_of_source);
        ABTS_TRUE(tc, flow_has(&read, "239.1.1.1", NULL) == (i == 0));
        ABTS_TRUE(tc, flow_has(&read, "239.1.1.1", "192.0.2.1") == (i == 0));
        ABTS_TRUE(tc, flow_has(&read, "ff3e::1", "2001:db8::1") == (i == 1));
        ABTS_TRUE(tc, !flow_has(&read, "ff3e::1", "2001:db8::2"));
        ABTS_TRUE(tc, !flow_has(&read, "ff3e::1", NULL));
        ABTS_TRUE(tc, flow_has(&read, "232.0.0.200", "10.1.127.1") == (i == 2));
        ABTS_TRUE(tc, flow_has(&read, "232.0.0.0", "192.0.2.7") == (i == 2));
        ABTS_TRUE(tc, !flow_has(&read, "232.0.0.200", "10.1.128.1"));
        ABTS_TRUE(tc, !flow_has(&read, "232.0.1.0", "192.0.2.7"));
    }

    /* the flows of an Update PDR replace those of the PDR; without any the PDR keeps its own */
    memset(message, 0, sizeof(*message));
    req = &message->pfcp_session_modification_request;
    ogs_pfcp_message_free(parsed);
    ogs_pkbuf_free(pkbuf);
    ogs_pfcp_pdr_set_ip_multicast(&pdr[0], &flow[2], 1);
    ogs_pfcp_pdr_set_ip_multicast(&pdr[1], &flow[0], 2);
    pdr[0].num_of_urr = 0;
    ogs_pfcp_pdrbuf_init();
    for (i = 0; i < 2; i++)
        ogs_pfcp_build_update_pdr(&req->update_pdr[i], i, &pdr[i], OGS_PFCP_MODIFY_IP_MULTICAST);
    req->update_pdr[2].presence = 1;
    req->update_pdr[2].pdr_id.presence = 1;
    req->update_pdr[2].pdr_id.u16 = 2;
    parsed = sent_and_read(message, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE, &pkbuf);
    ABTS_PTR_NOTNULL(tc, parsed);
    ogs_pfcp_pdrbuf_clear();
    req = &parsed->pfcp_session_modification_request;

    /* the PDI replaces the one of the Create PDR */
    ABTS_INT_EQUAL(tc, 0, req->update_pdr[0].pdi.presence);
    ABTS_INT_EQUAL(tc, OGS_PFCP_INTERFACE_CORE, req->update_pdr[1].pdi.source_interface.u8);
    ABTS_INT_EQUAL(tc, 1, req->update_pdr[1].pdi.source_interface_type.presence);
    ABTS_INT_EQUAL(tc, OGS_PFCP_3GPP_INTERFACE_TYPE_N6, req->update_pdr[1].pdi.source_interface_type.u8);
    ABTS_INT_EQUAL(tc, 5, req->update_pdr[1].pdi.network_instance.len);
    ABTS_TRUE(tc, req->update_pdr[1].pdi.network_instance.presence &&
            !memcmp(req->update_pdr[1].pdi.network_instance.data, "\004iptv", 5));

    memset(&sess, 0, sizeof(sess));
    for (i = 0; i < 2; i++) {
        pdr[i].sess = &sess;
        ogs_list_add(&sess.pdr_list, &pdr[i]);
        ogs_pfcp_pdr_set_ip_multicast(&pdr[i], flow, 3);
    }
    for (i = 0; i < 3; i++)
        ABTS_PTR_NOTNULL(tc, ogs_pfcp_handle_update_pdr(&sess, &req->update_pdr[i], &cause, &offending));
    ABTS_INT_EQUAL(tc, 1, pdr[0].num_of_ip_multicast);
    ABTS_TRUE(tc, flow_has(&pdr[0].ip_multicast[0], "232.0.0.200", "10.1.127.1"));
    ABTS_INT_EQUAL(tc, 2, pdr[1].num_of_ip_multicast);
    ABTS_TRUE(tc, flow_has(&pdr[1].ip_multicast[1], "ff3e::1", "2001:db8::1"));

    /* an information without group, or that is shorter than its flags tell, refuses the request */
    req->update_pdr[0].ip_multicast_addressing_info[0].source_ip_address[1].len -= 1;
    ABTS_TRUE(tc, !ogs_pfcp_handle_update_pdr(&sess, &req->update_pdr[0], &cause, &offending));
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT, cause);
    ABTS_INT_EQUAL(tc, OGS_PFCP_SOURCE_IP_ADDRESS_TYPE, offending);
    req->update_pdr[1].pdi.ip_multicast_addressing_info[1].ip_multicast_address.presence = 0;
    ABTS_TRUE(tc, !ogs_pfcp_handle_update_pdr(&sess, &req->update_pdr[1], &cause, &offending));
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_MANDATORY_IE_MISSING, cause);
    ABTS_INT_EQUAL(tc, OGS_PFCP_IP_MULTICAST_ADDRESS_TYPE, offending);
    ABTS_INT_EQUAL(tc, 2, pdr[1].num_of_ip_multicast);

    for (i = 0; i < 2; i++)
        ogs_pfcp_pdr_set_ip_multicast(&pdr[i], NULL, 0);
    ogs_free(pdr[1].dnn);
    ogs_pfcp_message_free(parsed);
    ogs_pkbuf_free(pkbuf);
    ogs_free(pdr);
    ogs_free(message);
}

/* TS 29.244 V19.6.0 clause 5.25: the flows joined and left, in the Usage Report of the URR that reports them */
static void ip_multicast_of_usage_report_func(abts_case *tc, void *data)
{
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_ip_multicast_flow_t join[2], leave, read;
    ogs_pfcp_message_t *parsed = NULL;
    ogs_pfcp_tlv_usage_report_session_report_request_t *usage = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_ip_t group, source;
    uint16_t offending = 0;

    group = ip_of("239.1.1.1");
    ogs_pfcp_ip_multicast_flow_set(&join[0], &group, NULL);
    source = ip_of("192.0.2.1");
    group = ip_of("232.1.1.1");
    ogs_pfcp_ip_multicast_flow_set(&join[1], &group, &source);
    join[1].source[1].addr = ip_of("192.0.2.2");
    join[1].num_of_source = 2;
    group = ip_of("239.1.1.2");
    ogs_pfcp_ip_multicast_flow_set(&leave, &group, NULL);

    memset(&report, 0, sizeof(report));
    report.type.usage_report = 1;
    report.num_of_usage_report = 1;
    report.usage_report[0].id = 3;
    report.usage_report[0].rep_trigger.ip_multicast_join_leave = 1;
    report.join = join;
    report.num_of_join = 2;
    report.leave = &leave;
    report.num_of_leave = 1;
    pkbuf = ogs_pfcp_build_session_report_request(OGS_PFCP_SESSION_REPORT_REQUEST_TYPE, &report);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memset(pkbuf->data, 0, OGS_PFCP_HEADER_LEN);
    ((ogs_pfcp_header_t *)pkbuf->data)->seid_presence = 1;
    ((ogs_pfcp_header_t *)pkbuf->data)->type = OGS_PFCP_SESSION_REPORT_REQUEST_TYPE;
    parsed = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, parsed);
    usage = &parsed->pfcp_session_report_request.usage_report[0];

    ABTS_INT_EQUAL(tc, 0x000004, usage->usage_report_trigger.u24);
    ABTS_INT_EQUAL(tc, 1, usage->join_ip_muticast_information[1].presence);
    ABTS_INT_EQUAL(tc, 0, usage->join_ip_muticast_information[2].presence);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, ogs_pfcp_parse_ip_multicast_flow(&read,
            &usage->join_ip_muticast_information[1].ip_multicast_address,
            usage->join_ip_muticast_information[1].source_ip_address, &offending));
    ABTS_TRUE(tc, flow_has(&read, "232.1.1.1", "192.0.2.2") && !flow_has(&read, "232.1.1.1", "192.0.2.3"));
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_REQUEST_ACCEPTED, ogs_pfcp_parse_ip_multicast_flow(&read,
            &usage->leave_ip_muticast_information[0].ip_multicast_address,
            usage->leave_ip_muticast_information[0].source_ip_address, &offending));
    ABTS_TRUE(tc, flow_has(&read, "239.1.1.2", NULL));

    ogs_pfcp_message_free(parsed);
    ogs_pkbuf_free(pkbuf);
}

/* TS 29.244 V19.6.0 clause 8.2.3: the flags of an F-TEID tell which octets it has, and any others may follow */
static void f_teid_length_func(abts_case *tc, void *data)
{
    static const struct {
        uint8_t octet[200];
        int len;
        int needed;     /* 0: it is refused */
        uint8_t cause;
        bool created;   /* the UP function may send it */
    } f_teid[] = {
        { { 0x01, 0, 0, 0, 7, 127, 0, 0, 7 }, 9, 9, 0, true },
        { { 0x01, 0, 0, 0, 7, 127, 0, 0, 7 }, 200, 9, 0, true },
        { { 0x03, 0, 0, 0, 7, 127, 0, 0, 7, 0x20, 0x01 }, 25, 25, 0, true },
        { { 0x03, 0, 0, 0, 7, 127, 0, 0, 7, 0x20, 0x01 }, 24, 0, OGS_PFCP_CAUSE_INVALID_LENGTH, true },
        { { 0x02, 0, 0, 0, 7, 0x20, 0x01 }, 21, 21, 0, true },
        { { 0x02, 0, 0, 0, 7, 0x20, 0x01 }, 9, 0, OGS_PFCP_CAUSE_INVALID_LENGTH, true },
        { { 0x01 }, 1, 0, OGS_PFCP_CAUSE_INVALID_LENGTH, true },
        { { 0x01 }, 0, 0, OGS_PFCP_CAUSE_INVALID_LENGTH, true },
        { { 0x00, 0, 0, 0, 7 }, 5, 0, OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT, true },
        { { 0x05 }, 1, 1, 0, false },
        { { 0x0d, 5 }, 2, 2, 0, false },
        { { 0x0d }, 1, 0, OGS_PFCP_CAUSE_INVALID_LENGTH, false },
    };
    ogs_pfcp_pdr_t *pdr = ogs_calloc(1, sizeof(*pdr));
    ogs_pfcp_sess_t *sess = ogs_calloc(1, sizeof(*sess));
    ogs_pfcp_tlv_created_pdr_t *created = ogs_calloc(1, sizeof(*created));
    ogs_pfcp_tlv_update_pdr_t *update = ogs_calloc(1, sizeof(*update));
    int i, step;

    pdr->id = 1;
    pdr->sess = sess;
    ogs_list_add(&sess->pdr_list, pdr);
    created->presence = created->pdr_id.presence = 1;
    created->pdr_id.u16 = 1;
    update->presence = update->pdr_id.presence = 1;
    update->pdr_id.u16 = 1;
    update->pdi.presence = update->pdi.source_interface.presence = 1;

    for (i = 0; i < OGS_ARRAY_SIZE(f_teid); i++) {
        ogs_tlv_octet_t octet = { .presence = 1, .data = (void *)f_teid[i].octet, .len = f_teid[i].len };

        for (step = f_teid[i].created ? 0 : 1; step < 2; step++) {
            uint8_t cause = 0;
            uint16_t offending = 0;
            ogs_pfcp_pdr_t *found = NULL;

            memset(&pdr->f_teid, 0, sizeof(pdr->f_teid));
            pdr->f_teid_len = 0;
            if (step == 0) {
                created->local_f_teid = octet;
                found = ogs_pfcp_handle_created_pdr(sess, created, &cause, &offending);
            } else {
                update->pdi.local_f_teid = octet;
                found = ogs_pfcp_handle_update_pdr(sess, update, &cause, &offending);
            }
            ABTS_INT_EQUAL(tc, f_teid[i].needed, pdr->f_teid_len);
            ABTS_TRUE(tc, (found != NULL) == (f_teid[i].needed != 0));
            ABTS_INT_EQUAL(tc, f_teid[i].cause, cause);
            ABTS_INT_EQUAL(tc, f_teid[i].cause ? OGS_PFCP_F_TEID_TYPE : 0, offending);
            if (f_teid[i].needed > 2)
                ABTS_INT_EQUAL(tc, 7, pdr->f_teid.teid);
            else if (f_teid[i].needed == 2)
                ABTS_INT_EQUAL(tc, 5, pdr->f_teid.choose_id);
        }
    }

    ogs_free(update);
    ogs_free(created);
    ogs_free(sess);
    ogs_free(pdr);
}

abts_suite *test_pfcp_types(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, multicast_transport_information_func, NULL);
    abts_run_test(suite, multicast_transport_information_c_teid_func, NULL);
    abts_run_test(suite, path_failure_report_peers_func, NULL);
    abts_run_test(suite, up_function_features_func, NULL);
    abts_run_test(suite, sdf_filter_flow_description_func, NULL);
    abts_run_test(suite, empty_grouped_ie_func, NULL);
    abts_run_test(suite, mbs_session_n4_information_func, NULL);
    abts_run_test(suite, ip_multicast_of_pdr_func, NULL);
    abts_run_test(suite, ip_multicast_of_usage_report_func, NULL);
    abts_run_test(suite, f_teid_length_func, NULL);

    return suite;
}
