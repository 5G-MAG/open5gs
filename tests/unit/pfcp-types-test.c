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

/* TS 29.244 V19.6.0 clause 8.1.1: “Length: this field contains the length of the IE excluding the first four octets, which
 * are common for all IEs (Type and Length) and is denoted "n" in Figure 8.1.1-1 and in Figure 8.1.1-2.” A grouped IE of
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

/*
 * MBSN4Resp-Flags, the answer of the UPF to a PFCP session that is associated with an MBS session. Cases 9e5900387b03 (NN19DT),
 * 9348357e564c (JMTI) and b94c4e56ad40 (N19DTR) of card #477.
 *
 * TS 29.244 V19.6.0 clause 8.2.211: “- Bit 1 – NN19DT (New N19mb Downlink Tunnel): if this bit is set to "1", it indicates that the UPF has allocated a new N19mb DL Tunnel ID for the MBS Session;”
 *
 * TS 29.244 V19.6.0 clause 8.2.211: “- Bit 2 – JMTI (Joined N19mb Multicast Tree Indication): if this bit is set to "1", it indicates that the UPF has joined the multicast tree from MB-UPF;”
 *
 * TS 29.244 V19.6.0 clause 8.2.211: “- Bit 3 – N19DTR (N19mb Downlink Tunnel Removal): if this bit is set to "1", it indicates that the UPF is going to remove the N19mb DL Tunnel for receiving the MBS session data, because the PFCP session removing the PDR is the last PFCP session which was associated with the N19mb DL Tunnel in the UPF;”
 */
static void mbsn4resp_flags_func(abts_case *tc, void *data)
{
    ogs_pfcp_mbsn4resp_flags_t flags;
    ogs_pfcp_message_t *message = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    ogs_pfcp_message_t *rsp = ogs_calloc(1, sizeof(*rsp));
    ogs_pfcp_session_modification_response_t *r = &rsp->pfcp_session_modification_response;
    ogs_pfcp_header_t h;
    uint8_t octet;

    ogs_log_install_domain(&__ogs_pfcp_domain, "pfcp", ogs_core()->log.level);

    /* the bit of each indication in octet 5 */
    memset(&flags, 0, sizeof(flags));
    flags.nn19dt = 1;
    ABTS_INT_EQUAL(tc, 0x01, flags.value);
    memset(&flags, 0, sizeof(flags));
    flags.jmti = 1;
    ABTS_INT_EQUAL(tc, 0x02, flags.value);
    memset(&flags, 0, sizeof(flags));
    flags.n19dtr = 1;
    ABTS_INT_EQUAL(tc, 0x04, flags.value);
    ABTS_INT_EQUAL(tc, 1, (int)sizeof(flags));

    /* the three IEs of the MBS Session N4 Information of a Session Modification Response survive the codec */
    r->cause.presence = 1;
    r->cause.u8 = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;
    r->mbs_session_n4_information[0].presence = 1;
    octet = 0x07;
    r->mbs_session_n4_information[0].mbsn4resp_flags.presence = 1;
    r->mbs_session_n4_information[0].mbsn4resp_flags.data = &octet;
    r->mbs_session_n4_information[0].mbsn4resp_flags.len = 1;
    rsp->h.type = OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE;
    pkbuf = ogs_pfcp_build_msg(rsp);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_free(rsp);
    if (!pkbuf)
        return;
    /* the builder gives the body; the transaction layer adds the header */
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_MODIFICATION_RESPONSE_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    message = ogs_pfcp_parse_msg(pkbuf);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        ogs_pfcp_tlv_mbsn4resp_flags_t *f = &message->pfcp_session_modification_response.mbs_session_n4_information[0].mbsn4resp_flags;

        ABTS_INT_EQUAL(tc, 1, f->presence);
        ABTS_INT_EQUAL(tc, 1, f->len);
        if (f->presence && f->len == 1) {
            memcpy(&flags, f->data, 1);
            ABTS_INT_EQUAL(tc, 1, flags.nn19dt);
            ABTS_INT_EQUAL(tc, 1, flags.jmti);
            ABTS_INT_EQUAL(tc, 1, flags.n19dtr);
        }
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);
}

/* The codec wraps the body in the header the transaction layer adds, and the message is read back */
static ogs_pfcp_message_t *mbs_roundtrip(ogs_pkbuf_t *pkbuf, uint8_t type)
{
    ogs_pfcp_header_t h;

    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = type;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);

    return ogs_pfcp_parse_msg(pkbuf);
}

/*
 * A PFCP session can be associated with several MBS sessions, so the IEs of the MBS Session N4 Control Information and of the MBS Session
 * N4 Information are present as many times as there are MBS sessions:
 * TS 29.244 V19.6.0 clause 7.5.2.1: “Several IEs with the same IE type may be present to provide N4 control information for several MBS sessions, e.g., when the UE requests to join several MBS sessions.”
 *
 * TS 29.244 V19.6.0 clause 7.5.3.1: “Several IE with the same IE type may be present to contain N4 Information for several MBS Sessions respectively.”
 *
 * TS 29.244 V19.6.0 clause 7.5.7.1: “Several IE with the same IE type may be present to contain N4 Information for several MBS Sessions.”
 */
static void mbs_session_n4_ies_repeat_func(abts_case *tc, void *data)
{
    static const uint8_t tmgi1[] = { 0x01, 0x00, 0x00, 0x01, 0x00, 0xf1, 0x10 };
    static const uint8_t tmgi2[] = { 0x01, 0x00, 0x00, 0x02, 0x00, 0xf1, 0x10 };
    static const uint8_t area[] = { 0x00, 0x07 };
    ogs_pfcp_message_t *rsp = ogs_calloc(1, sizeof(*rsp));
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_session_establishment_request_t *req = &rsp->pfcp_session_establishment_request;
    ogs_pfcp_mbs_session_n4_info_t info[2];
    ogs_pfcp_user_plane_report_t report;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_log_install_domain(&__ogs_pfcp_domain, "pfcp", ogs_core()->log.level);

    /* two MBS Session N4 Control Information IEs of a Session Establishment Request */
    req->mbs_session_n4_control_information[0].presence = 1;
    req->mbs_session_n4_control_information[0].mbs_session_identifier.presence = 1;
    req->mbs_session_n4_control_information[0].mbs_session_identifier.data = (void *)tmgi1;
    req->mbs_session_n4_control_information[0].mbs_session_identifier.len = sizeof(tmgi1);
    req->mbs_session_n4_control_information[1].presence = 1;
    req->mbs_session_n4_control_information[1].mbs_session_identifier.presence = 1;
    req->mbs_session_n4_control_information[1].mbs_session_identifier.data = (void *)tmgi2;
    req->mbs_session_n4_control_information[1].mbs_session_identifier.len = sizeof(tmgi2);
    req->mbs_session_n4_control_information[1].area_session_id.presence = 1;
    req->mbs_session_n4_control_information[1].area_session_id.data = (void *)area;
    req->mbs_session_n4_control_information[1].area_session_id.len = sizeof(area);
    rsp->h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    pkbuf = ogs_pfcp_build_msg(rsp);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    ogs_free(rsp);
    if (!pkbuf)
        return;
    message = mbs_roundtrip(pkbuf, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *c = message->pfcp_session_establishment_request.mbs_session_n4_control_information;

        ABTS_INT_EQUAL(tc, 1, c[0].presence);
        ABTS_INT_EQUAL(tc, (int)sizeof(tmgi1), c[0].mbs_session_identifier.len);
        ABTS_INT_EQUAL(tc, 0, c[0].area_session_id.presence);
        ABTS_INT_EQUAL(tc, 1, c[1].presence);
        ABTS_INT_EQUAL(tc, (int)sizeof(tmgi2), c[1].mbs_session_identifier.len);
        if (c[1].mbs_session_identifier.len == sizeof(tmgi2))
            ABTS_TRUE(tc, memcmp(c[1].mbs_session_identifier.data, tmgi2, sizeof(tmgi2)) == 0);
        ABTS_INT_EQUAL(tc, 1, c[1].area_session_id.presence);
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);

    /* two MBS Session N4 Information IEs of a Session Deletion Response, the second without flags */
    memset(info, 0, sizeof(info));
    info[0].id_len = sizeof(tmgi1);
    memcpy(info[0].id, tmgi1, sizeof(tmgi1));
    info[0].flags.n19dtr = 1;
    info[1].id_len = sizeof(tmgi2);
    memcpy(info[1].id, tmgi2, sizeof(tmgi2));
    info[1].area_session_id_presence = true;
    memcpy(info[1].area_session_id, area, sizeof(area));
    info[1].n19mb_dl_tunnel_presence = true;
    info[1].n19mb_dl_tunnel.ipv4 = 1;
    info[1].n19mb_dl_tunnel.teid = htobe32(0x01020304);
    info[1].n19mb_dl_tunnel.addr = htobe32(0x7f00001f);
    info[1].n19mb_dl_tunnel_len = 9;
    memset(&report, 0, sizeof(report));
    pkbuf = ogs_pfcp_build_session_deletion_response_n4(OGS_PFCP_SESSION_DELETION_RESPONSE_TYPE,
            OGS_PFCP_CAUSE_REQUEST_ACCEPTED, &report, info, 2);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    if (!pkbuf)
        return;
    message = mbs_roundtrip(pkbuf, OGS_PFCP_SESSION_DELETION_RESPONSE_TYPE);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        ogs_pfcp_tlv_mbs_session_n4_information_t *n = message->pfcp_session_deletion_response.mbs_session_n4_information;

        ABTS_INT_EQUAL(tc, 1, n[0].presence);
        ABTS_INT_EQUAL(tc, 1, n[0].mbsn4resp_flags.presence);
        if (n[0].mbsn4resp_flags.presence)
            ABTS_INT_EQUAL(tc, 0x04, ((uint8_t *)n[0].mbsn4resp_flags.data)[0]);
        ABTS_INT_EQUAL(tc, 0, n[0].n19mb_dl_tunnel_id.presence);
        ABTS_INT_EQUAL(tc, 1, n[1].presence);
        ABTS_INT_EQUAL(tc, 0, n[1].mbsn4resp_flags.presence);
        ABTS_INT_EQUAL(tc, 1, n[1].area_session_id.presence);
        ABTS_INT_EQUAL(tc, 1, n[1].n19mb_dl_tunnel_id.presence);
        ABTS_INT_EQUAL(tc, 9, n[1].n19mb_dl_tunnel_id.len);
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);
}

/*
 * What the SMF sends and reads of 5GC Individual MBS traffic delivery goes through the builders and the parser of the library: the MBS
 * Session N4 Control Information of a request with the Multicast Transport Information of IP multicast transport over N19mb, and the
 * MBS Session N4 Information of a response with the N19mb DL Tunnel ID the UPF allocated and the MBSN4Resp-Flags.
 * TS 29.244 V19.6.0 clause 5.34.3.2: “the allocated "N19mb DL Tunnel ID" if it was requested;”
 */
static void mbs_session_n4_builders_8c548d93dab5_ede3eb4c5e03_func(abts_case *tc, void *data)
{
    static const uint8_t tmgi[] = { 0x01, 0x00, 0x00, 0x01, 0x00, 0xf1, 0x10 };
    static const uint8_t area[] = { 0x00, 0x07 };
    ogs_pfcp_message_t *msg = ogs_calloc(1, sizeof(*msg));
    ogs_pfcp_message_t *message = NULL;
    ogs_pfcp_mbs_session_n4_ctrl_t ctrl;
    ogs_pfcp_mbs_session_n4_info_t info, back;
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_tlv_mbs_session_n4_information_t tlv;
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t octets[32];

    ogs_log_install_domain(&__ogs_pfcp_domain, "pfcp", ogs_core()->log.level);

    /* the request: the identifier, the Area Session ID and the low layer SSM address with the C-TEID */
    memset(&ctrl, 0, sizeof(ctrl));
    ctrl.id_len = sizeof(tmgi);
    memcpy(ctrl.id, tmgi, sizeof(tmgi));
    ctrl.area_session_id_presence = true;
    memcpy(ctrl.area_session_id, area, sizeof(area));
    ctrl.multicast_transport_information_presence = true;
    ctrl.multicast_transport_information.c_teid = htobe32(0x0a0b0c0d);
    ctrl.multicast_transport_information.ip_multicast_distribution_address.address_type = 0;
    ctrl.multicast_transport_information.ip_multicast_distribution_address.address_length = OGS_IPV4_LEN;
    ctrl.multicast_transport_information.ip_multicast_distribution_address.ipv4_addr = htobe32(0xe8010203);
    ctrl.multicast_transport_information.ip_source_address.address_type = 0;
    ctrl.multicast_transport_information.ip_source_address.address_length = OGS_IPV4_LEN;
    ctrl.multicast_transport_information.ip_source_address.ipv4_addr = htobe32(0x0a000001);
    ogs_pfcp_build_mbs_session_n4_control_information(
            &msg->pfcp_session_modification_request.mbs_session_n4_control_information[0], &ctrl);
    msg->h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    pkbuf = ogs_pfcp_build_msg(msg);
    ogs_free(msg);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    if (!pkbuf)
        return;
    message = mbs_roundtrip(pkbuf, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        ogs_pfcp_tlv_mbs_session_n4_control_information_t *c =
            &message->pfcp_session_modification_request.mbs_session_n4_control_information[0];
        ogs_pfcp_multicast_transport_information_t mti;

        ABTS_INT_EQUAL(tc, 1, c->presence);
        ABTS_INT_EQUAL(tc, (int)sizeof(tmgi), c->mbs_session_identifier.len);
        if (c->mbs_session_identifier.len == sizeof(tmgi))
            ABTS_TRUE(tc, memcmp(c->mbs_session_identifier.data, tmgi, sizeof(tmgi)) == 0);
        ABTS_INT_EQUAL(tc, 2, c->area_session_id.len);
        if (c->area_session_id.len == 2)
            ABTS_TRUE(tc, memcmp(c->area_session_id.data, area, sizeof(area)) == 0);
        ABTS_INT_EQUAL(tc, 1, c->multicast_transport_information.presence);
        ABTS_TRUE(tc, ogs_pfcp_parse_multicast_transport_information(&mti, &c->multicast_transport_information) > 0);
        ABTS_TRUE(tc, mti.ip_multicast_distribution_address.ipv4_addr == htobe32(0xe8010203));
        ABTS_TRUE(tc, mti.ip_source_address.ipv4_addr == htobe32(0x0a000001));
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);

    /* the response: the tunnel the UPF allocated, new, and the information back as it was built */
    memset(&info, 0, sizeof(info));
    info.id_len = sizeof(tmgi);
    memcpy(info.id, tmgi, sizeof(tmgi));
    info.area_session_id_presence = true;
    memcpy(info.area_session_id, area, sizeof(area));
    info.n19mb_dl_tunnel_presence = true;
    info.n19mb_dl_tunnel.ipv4 = 1;
    info.n19mb_dl_tunnel.teid = htobe32(0x01020304);
    info.n19mb_dl_tunnel.addr = htobe32(0x7f00001f);
    info.n19mb_dl_tunnel_len = 9;
    info.flags.nn19dt = 1;
    info.flags.jmti = 1;
    memset(&report, 0, sizeof(report));
    pkbuf = ogs_pfcp_build_session_deletion_response_n4(OGS_PFCP_SESSION_DELETION_RESPONSE_TYPE,
            OGS_PFCP_CAUSE_REQUEST_ACCEPTED, &report, &info, 1);
    ABTS_PTR_NOTNULL(tc, pkbuf);
    if (!pkbuf)
        return;
    message = mbs_roundtrip(pkbuf, OGS_PFCP_SESSION_DELETION_RESPONSE_TYPE);
    ABTS_PTR_NOTNULL(tc, message);
    if (message) {
        ABTS_INT_EQUAL(tc, 0, ogs_pfcp_parse_mbs_session_n4_information(&back,
                    &message->pfcp_session_deletion_response.mbs_session_n4_information[0]));
        ABTS_INT_EQUAL(tc, info.id_len, back.id_len);
        ABTS_TRUE(tc, memcmp(back.id, info.id, info.id_len) == 0);
        ABTS_TRUE(tc, back.area_session_id_presence);
        ABTS_TRUE(tc, memcmp(back.area_session_id, area, sizeof(area)) == 0);
        ABTS_TRUE(tc, back.n19mb_dl_tunnel_presence);
        ABTS_INT_EQUAL(tc, 9, back.n19mb_dl_tunnel_len);
        ABTS_TRUE(tc, back.n19mb_dl_tunnel.ipv4 && !back.n19mb_dl_tunnel.ipv6 && !back.n19mb_dl_tunnel.ch);
        ABTS_TRUE(tc, back.n19mb_dl_tunnel.teid == htobe32(0x01020304));
        ABTS_TRUE(tc, back.n19mb_dl_tunnel.addr == htobe32(0x7f00001f));
        ABTS_INT_EQUAL(tc, 1, back.flags.nn19dt);
        ABTS_INT_EQUAL(tc, 1, back.flags.jmti);
        ABTS_INT_EQUAL(tc, 0, back.flags.n19dtr);
        ogs_pfcp_message_free(message);
    }
    ogs_pkbuf_free(pkbuf);

    /* an IE whose fields are not as long as they have to be is refused */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));

    tlv.mbs_session_identifier.presence = 1;
    tlv.mbs_session_identifier.data = (void *)tmgi;
    tlv.mbs_session_identifier.len = sizeof(tmgi);
    ABTS_INT_EQUAL(tc, 0, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));
    ABTS_TRUE(tc, !back.area_session_id_presence && !back.n19mb_dl_tunnel_presence && back.flags.value == 0);

    tlv.area_session_id.presence = 1;
    tlv.area_session_id.data = octets;
    tlv.area_session_id.len = 3;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));
    tlv.area_session_id.presence = 0;

    memset(octets, 0, sizeof(octets));
    tlv.n19mb_dl_tunnel_id.presence = 1;
    tlv.n19mb_dl_tunnel_id.data = octets;
    octets[0] = 0x01;           /* IPv4 flagged, the TEID and the address missing */
    tlv.n19mb_dl_tunnel_id.len = 5;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));
    octets[0] = 0x04;           /* CHOOSE is a request, not an allocated tunnel */
    tlv.n19mb_dl_tunnel_id.len = 1;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));
    octets[0] = 0x01;
    tlv.n19mb_dl_tunnel_id.len = 9;
    ABTS_INT_EQUAL(tc, 0, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));
    tlv.n19mb_dl_tunnel_id.presence = 0;

    tlv.mbsn4resp_flags.presence = 1;
    tlv.mbsn4resp_flags.data = octets;
    tlv.mbsn4resp_flags.len = 0;
    ABTS_INT_EQUAL(tc, -1, ogs_pfcp_parse_mbs_session_n4_information(&back, &tlv));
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
    abts_run_test(suite, mbsn4resp_flags_func, NULL);
    abts_run_test(suite, mbs_session_n4_ies_repeat_func, NULL);
    abts_run_test(suite, mbs_session_n4_builders_8c548d93dab5_ede3eb4c5e03_func, NULL);
    abts_run_test(suite, f_teid_length_func, NULL);

    return suite;
}
