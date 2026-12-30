/*
 * Unit test of the IP Multicast Addressing Info of the Create PDR and the Update PDR IEs: the UPF stores it for the PDR, what it
 * stores replaces what it stored before, and several IEs (one for each IP multicast flow, each with several source specific
 * addresses) are all kept, built and read back.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test pfcp-update-pdr`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* IP Multicast Address (clause 8.2.137) and Source IP Address (clause 8.2.138) as they go on the wire: the flags, the addresses */
static uint8_t group_232_1_2_3[] = { 0x02, 232, 1, 2, 3 };
static uint8_t group_239_9_9_9[] = { 0x02, 239, 9, 9, 9 };
static uint8_t group_ff3e_1234[] = { 0x01, 0xff, 0x3e, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x12, 0x34 };
static uint8_t group_any[] = { 0x08 };
static uint8_t group_v4_and_v6[] = { 0x03, 232, 1, 2, 3 };
static uint8_t source_10_0_0_1[] = { 0x02, 10, 0, 0, 1 };
static uint8_t source_10_0_0_2[] = { 0x02, 10, 0, 0, 2 };
static uint8_t source_2001_db8_1[] = { 0x01, 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };

typedef ogs_pfcp_tlv_ip_multicast_addressing_info_within_pfcp_session_establishment_request_t tlv_info_t;

static void set_octet(ogs_tlv_octet_t *ie, uint8_t *data, size_t len)
{
    ie->presence = 1;
    ie->data = data;
    ie->len = len;
}

/* the idx-th IP Multicast Addressing Info of a message: the group, no source yet */
static tlv_info_t *tlv_flow(tlv_info_t *infos, int idx, uint8_t *group, size_t group_len)
{
    infos[idx].presence = 1;
    set_octet(&infos[idx].ip_multicast_address, group, group_len);
    return &infos[idx];
}

static void tlv_source(tlv_info_t *info, int idx, uint8_t *source, size_t source_len)
{
    set_octet(&info->source_ip_address[idx], source, source_len);
}

/* a flow of the PDR as the SMF sets it, for the group of the wire form above: the slot of its kind holds the address */
static ogs_pfcp_ip_multicast_addressing_info_t *pdr_flow(ogs_pfcp_pdr_t *pdr, const uint8_t *group, size_t group_len)
{
    ogs_pfcp_ip_multicast_addressing_info_t *flow = ogs_pfcp_pdr_add_ip_multicast_addressing_info(pdr);

    if (!flow)
        return NULL;
    if (group[0] & 0x08) {
        flow->ip_multicast_address.a = 1;
    } else if (group[0] & 0x02) {
        flow->ip_multicast_address.v4 = 1;
        memcpy(&flow->ip_multicast_address.s_ipv4_addr, group + 1, OGS_IPV4_LEN);
    } else {
        flow->ip_multicast_address.v6 = 1;
        memcpy(flow->ip_multicast_address.s_ipv6_addr, group + 1, OGS_IPV6_LEN);
    }
    flow->ip_multicast_address_len = group_len;
    return flow;
}

static void pdr_source(ogs_pfcp_ip_multicast_addressing_info_t *flow, const uint8_t *source, size_t source_len)
{
    int n = flow->num_of_source_ip_address++;

    if (source[0] & 0x02) {
        flow->source_ip_address[n].addr.v4 = 1;
        memcpy(&flow->source_ip_address[n].addr.ipv4_addr, source + 1, OGS_IPV4_LEN);
    } else {
        flow->source_ip_address[n].addr.v6 = 1;
        memcpy(flow->source_ip_address[n].addr.ipv6_addr, source + 1, OGS_IPV6_LEN);
    }
    flow->source_ip_address[n].len = source_len;
}

static bool wire_is(const ogs_tlv_octet_t *ie, const uint8_t *want, size_t want_len)
{
    return ie->presence && ie->len == want_len && memcmp(ie->data, want, want_len) == 0;
}

/* what the stored flow encodes to */
static bool stored_group_is(const ogs_pfcp_ip_multicast_addressing_info_t *flow, const uint8_t *want, size_t want_len)
{
    uint8_t wire[OGS_PFCP_IP_MULTICAST_ADDRESS_MAX_LEN];
    int16_t len = ogs_pfcp_build_ip_multicast_address(wire, &flow->ip_multicast_address);

    return len == (int16_t)want_len && memcmp(wire, want, want_len) == 0;
}

static bool stored_source_is(const ogs_pfcp_ip_multicast_addressing_info_t *flow, int idx, const uint8_t *want, size_t want_len)
{
    uint8_t wire[OGS_PFCP_SOURCE_IP_ADDRESS_MAX_LEN];
    int16_t len;

    if (idx >= flow->num_of_source_ip_address)
        return false;
    len = ogs_pfcp_build_source_ip_address(wire, &flow->source_ip_address[idx].addr);
    return len == (int16_t)want_len && memcmp(wire, want, want_len) == 0;
}

static ogs_pfcp_message_t *parsed(ogs_pkbuf_t *pkbuf, uint8_t type)
{
    ogs_pfcp_header_t h;

    if (!pkbuf) return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = type;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    return ogs_pfcp_parse_msg(pkbuf);
}

static void setup_pfcp(ogs_pfcp_sess_t *sess)
{
    ogs_app()->pool.sess = 4;
    ogs_app()->pool.nf = 4;
    ogs_pfcp_context_init();
    memset(sess, 0, sizeof(*sess));
    ogs_pfcp_pool_init(sess);
}

static void teardown_pfcp(ogs_pfcp_sess_t *sess)
{
    ogs_pfcp_sess_clear(sess);
    ogs_pfcp_pool_final(sess);
    ogs_pfcp_context_final();
}

/*
 * The Update PDR of a PDR that has no IP Multicast Addressing Info gives it the addresses of the IE; the next Update PDR with the
 * IE replaces them, with an address and no source, and one without the IE leaves them as they are.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.2: “When present, the UPF shall replace any IP multicast address(es) previously stored for this PDR by the IP multicast address(es) received in this IE.”
 */
static void test_149981b85376_47f136f57bf0_the_update_pdr_stores_the_ip_multicast_addressing_info(void)
{
    ogs_pfcp_sess_t sess;
    ogs_pfcp_pdr_t *pdr, *updated;
    ogs_pfcp_tlv_update_pdr_t tlv;
    uint8_t cause = 0;
    uint16_t offending = 0;

    setup_pfcp(&sess);

    pdr = ogs_pfcp_pdr_find_or_add(&sess, 1);
    CHECK(pdr != NULL);
    if (!pdr)
        goto done;
    CHECK(pdr->num_of_ip_multicast_addressing_info == 0);

    /* an address and a source */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    tlv_source(tlv_flow(tlv.ip_multicast_addressing_info, 0, group_232_1_2_3, sizeof(group_232_1_2_3)),
            0, source_10_0_0_1, sizeof(source_10_0_0_1));
    updated = ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending);
    CHECK(updated == pdr);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 1);
    CHECK(stored_group_is(&pdr->ip_multicast_addressing_info[0], group_232_1_2_3, sizeof(group_232_1_2_3)));
    CHECK(pdr->ip_multicast_addressing_info[0].num_of_source_ip_address == 1);
    CHECK(stored_source_is(&pdr->ip_multicast_addressing_info[0], 0, source_10_0_0_1, sizeof(source_10_0_0_1)));

    /* another address and no source replace them */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    tlv_flow(tlv.ip_multicast_addressing_info, 0, group_239_9_9_9, sizeof(group_239_9_9_9));
    updated = ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending);
    CHECK(updated == pdr);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 1);
    CHECK(stored_group_is(&pdr->ip_multicast_addressing_info[0], group_239_9_9_9, sizeof(group_239_9_9_9)));
    CHECK(pdr->ip_multicast_addressing_info[0].num_of_source_ip_address == 0);

    /* an Update PDR without the IE leaves them */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    updated = ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending);
    CHECK(updated == pdr);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 1);
    CHECK(stored_group_is(&pdr->ip_multicast_addressing_info[0], group_239_9_9_9, sizeof(group_239_9_9_9)));

done:
    teardown_pfcp(&sess);
}

/*
 * A PDR with three IP multicast flows (an IPv4 group with two sources, an IPv6 group with an IPv6 source, and any group) goes on
 * the wire as three IP Multicast Addressing Info IEs, the first with two Source IP Address IEs, and the PFCP session that receives
 * the Create PDR keeps all three, with their sources.
 *
 * TS 29.244 V19.6.0 clause 7.5.2.2: “Several IEs with the same IE type may be present to represent multiple IP multicast flows.”
 * TS 29.244 V19.6.0 clause 7.5.2.2: “Several IEs with the same IE type may be present to represent multiple source specific addresses.”
 */
static void test_aea01910ad81_5b269396c22f_6df3a3e695ab_several_ip_multicast_addressing_info_in_a_create_pdr_are_all_kept(void)
{
    ogs_pfcp_sess_t sender, receiver;
    ogs_pfcp_pdr_t *pdr, *received;
    ogs_pfcp_far_t *far;
    ogs_pfcp_ip_multicast_addressing_info_t *flow;
    ogs_pfcp_message_t *message = NULL, *got = NULL;
    ogs_pkbuf_t *pkbuf;
    ogs_pfcp_tlv_create_pdr_t *create;
    uint8_t cause = 0;
    uint16_t offending = 0;

    setup_pfcp(&sender);
    memset(&receiver, 0, sizeof(receiver));
    ogs_pfcp_pool_init(&receiver);

    pdr = ogs_pfcp_pdr_add(&sender);
    far = ogs_pfcp_far_add(&sender);
    CHECK(pdr != NULL && far != NULL);
    if (!pdr || !far)
        goto done;
    pdr->src_if = OGS_PFCP_INTERFACE_CORE;
    pdr->precedence = 1;
    ogs_pfcp_pdr_associate_far(pdr, far);

    flow = pdr_flow(pdr, group_232_1_2_3, sizeof(group_232_1_2_3));
    CHECK(flow != NULL);
    pdr_source(flow, source_10_0_0_1, sizeof(source_10_0_0_1));
    pdr_source(flow, source_10_0_0_2, sizeof(source_10_0_0_2));
    flow = pdr_flow(pdr, group_ff3e_1234, sizeof(group_ff3e_1234));
    CHECK(flow != NULL);
    pdr_source(flow, source_2001_db8_1, sizeof(source_2001_db8_1));
    flow = pdr_flow(pdr, group_any, sizeof(group_any));
    CHECK(flow != NULL);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 3);

    message = ogs_calloc(1, sizeof(*message));
    ogs_assert(message);
    message->h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    ogs_pfcp_build_create_pdr(&message->pfcp_session_establishment_request.create_pdr[0], 0, pdr);
    pkbuf = ogs_pfcp_build_msg(message);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        goto done;
    got = parsed(pkbuf, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE);
    CHECK(got != NULL);
    if (!got)
        goto done;

    create = &got->pfcp_session_establishment_request.create_pdr[0];
    CHECK(create->pdi.ip_multicast_addressing_info[0].presence);
    CHECK(create->pdi.ip_multicast_addressing_info[1].presence);
    CHECK(create->pdi.ip_multicast_addressing_info[2].presence);
    CHECK(!create->pdi.ip_multicast_addressing_info[3].presence);
    CHECK(wire_is(&create->pdi.ip_multicast_addressing_info[0].ip_multicast_address, group_232_1_2_3, sizeof(group_232_1_2_3)));
    CHECK(wire_is(&create->pdi.ip_multicast_addressing_info[1].ip_multicast_address, group_ff3e_1234, sizeof(group_ff3e_1234)));
    CHECK(wire_is(&create->pdi.ip_multicast_addressing_info[2].ip_multicast_address, group_any, sizeof(group_any)));
    CHECK(wire_is(&create->pdi.ip_multicast_addressing_info[0].source_ip_address[0], source_10_0_0_1, sizeof(source_10_0_0_1)));
    CHECK(wire_is(&create->pdi.ip_multicast_addressing_info[0].source_ip_address[1], source_10_0_0_2, sizeof(source_10_0_0_2)));
    CHECK(!create->pdi.ip_multicast_addressing_info[0].source_ip_address[2].presence);
    CHECK(wire_is(&create->pdi.ip_multicast_addressing_info[1].source_ip_address[0], source_2001_db8_1, sizeof(source_2001_db8_1)));
    CHECK(!create->pdi.ip_multicast_addressing_info[2].source_ip_address[0].presence);

    received = ogs_pfcp_handle_create_pdr(&receiver, create, NULL, &cause, &offending);
    CHECK(received != NULL);
    if (received) {
        CHECK(received->num_of_ip_multicast_addressing_info == 3);
        CHECK(stored_group_is(&received->ip_multicast_addressing_info[0], group_232_1_2_3, sizeof(group_232_1_2_3)));
        CHECK(received->ip_multicast_addressing_info[0].num_of_source_ip_address == 2);
        CHECK(stored_source_is(&received->ip_multicast_addressing_info[0], 0, source_10_0_0_1, sizeof(source_10_0_0_1)));
        CHECK(stored_source_is(&received->ip_multicast_addressing_info[0], 1, source_10_0_0_2, sizeof(source_10_0_0_2)));
        CHECK(stored_group_is(&received->ip_multicast_addressing_info[1], group_ff3e_1234, sizeof(group_ff3e_1234)));
        CHECK(received->ip_multicast_addressing_info[1].num_of_source_ip_address == 1);
        CHECK(stored_source_is(&received->ip_multicast_addressing_info[1], 0, source_2001_db8_1, sizeof(source_2001_db8_1)));
        CHECK(stored_group_is(&received->ip_multicast_addressing_info[2], group_any, sizeof(group_any)));
        CHECK(received->ip_multicast_addressing_info[2].num_of_source_ip_address == 0);
    }

done:
    if (got) ogs_pfcp_message_free(got);
    if (message) ogs_free(message);
    ogs_pfcp_sess_clear(&receiver);
    ogs_pfcp_pool_final(&receiver);
    teardown_pfcp(&sender);
}

/*
 * The Update PDR with several IP Multicast Addressing Info IEs replaces all the flows the PDR had by the ones it carries: two
 * flows take the place of three, and the earlier ones are not there any more.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.2: “Several IEs with the same IE type may be present to represent multiple IP multicast flows. When present, the UPF shall replace any IP multicast address(es) previously stored for this PDR by the IP multicast address(es) received in this IE.”
 */
static void test_aea01910ad81_the_update_pdr_with_several_flows_replaces_all_the_flows_of_the_pdr(void)
{
    ogs_pfcp_sess_t sess;
    ogs_pfcp_pdr_t *pdr;
    ogs_pfcp_tlv_update_pdr_t tlv;
    uint8_t cause = 0;
    uint16_t offending = 0;

    setup_pfcp(&sess);

    pdr = ogs_pfcp_pdr_find_or_add(&sess, 1);
    CHECK(pdr != NULL);
    if (!pdr)
        goto done;
    CHECK(pdr_flow(pdr, group_232_1_2_3, sizeof(group_232_1_2_3)) != NULL);
    CHECK(pdr_flow(pdr, group_ff3e_1234, sizeof(group_ff3e_1234)) != NULL);
    CHECK(pdr_flow(pdr, group_any, sizeof(group_any)) != NULL);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 3);

    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    tlv_source(tlv_flow(tlv.ip_multicast_addressing_info, 0, group_239_9_9_9, sizeof(group_239_9_9_9)),
            0, source_10_0_0_1, sizeof(source_10_0_0_1));
    tlv_flow(tlv.ip_multicast_addressing_info, 1, group_ff3e_1234, sizeof(group_ff3e_1234));
    CHECK(ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending) == pdr);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 2);
    CHECK(stored_group_is(&pdr->ip_multicast_addressing_info[0], group_239_9_9_9, sizeof(group_239_9_9_9)));
    CHECK(pdr->ip_multicast_addressing_info[0].num_of_source_ip_address == 1);
    CHECK(stored_group_is(&pdr->ip_multicast_addressing_info[1], group_ff3e_1234, sizeof(group_ff3e_1234)));
    CHECK(pdr->ip_multicast_addressing_info[1].num_of_source_ip_address == 0);

done:
    teardown_pfcp(&sess);
}

/*
 * An IP Multicast Address whose flags are not valid (the V4 and the V6 flag together) is refused with Mandatory IE incorrect and
 * the IE as the offending one, whether it comes in a Create PDR or in an Update PDR, and nothing of the PDR changes.
 *
 * TS 29.244 V19.6.0 clause 8.2.137: “One and only one of the V6, V4 and A flags shall be set to "1".”
 */
static void test_aea01910ad81_an_ip_multicast_address_that_is_not_valid_is_refused(void)
{
    ogs_pfcp_sess_t sess;
    ogs_pfcp_pdr_t *pdr;
    ogs_pfcp_tlv_update_pdr_t update;
    ogs_pfcp_tlv_create_pdr_t create;
    uint8_t cause = 0;
    uint16_t offending = 0;

    setup_pfcp(&sess);

    pdr = ogs_pfcp_pdr_find_or_add(&sess, 1);
    CHECK(pdr != NULL);
    if (!pdr)
        goto done;
    CHECK(pdr_flow(pdr, group_232_1_2_3, sizeof(group_232_1_2_3)) != NULL);

    memset(&update, 0, sizeof(update));
    update.presence = 1;
    update.pdr_id.presence = 1;
    update.pdr_id.u16 = 1;
    tlv_flow(update.ip_multicast_addressing_info, 0, group_239_9_9_9, sizeof(group_239_9_9_9));
    tlv_flow(update.ip_multicast_addressing_info, 1, group_v4_and_v6, sizeof(group_v4_and_v6));
    CHECK(ogs_pfcp_handle_update_pdr(&sess, &update, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT);
    CHECK(offending == OGS_PFCP_IP_MULTICAST_ADDRESS_TYPE);
    CHECK(pdr->num_of_ip_multicast_addressing_info == 1);
    CHECK(stored_group_is(&pdr->ip_multicast_addressing_info[0], group_232_1_2_3, sizeof(group_232_1_2_3)));

    memset(&create, 0, sizeof(create));
    create.presence = 1;
    create.pdr_id.presence = 1;
    create.pdr_id.u16 = 2;
    create.far_id.presence = 1;
    create.far_id.u32 = 1;
    create.pdi.presence = 1;
    create.pdi.source_interface.presence = 1;
    tlv_flow(create.pdi.ip_multicast_addressing_info, 0, group_v4_and_v6, sizeof(group_v4_and_v6));
    cause = 0;
    offending = 0;
    CHECK(ogs_pfcp_handle_create_pdr(&sess, &create, NULL, &cause, &offending) == NULL);
    CHECK(cause == OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT);
    CHECK(offending == OGS_PFCP_IP_MULTICAST_ADDRESS_TYPE);
    CHECK(ogs_pfcp_pdr_find(&sess, 2) == NULL);

done:
    teardown_pfcp(&sess);
}

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n";

static int setup(void)
{
    char dir[] = "/tmp/pfcp-update-pdr-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "pfcp-update-pdr", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/test.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);
    return OGS_OK;
}

int main(void)
{
    if (setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the application context\n");
        return 2;
    }

    test_149981b85376_47f136f57bf0_the_update_pdr_stores_the_ip_multicast_addressing_info();
    test_aea01910ad81_5b269396c22f_6df3a3e695ab_several_ip_multicast_addressing_info_in_a_create_pdr_are_all_kept();
    test_aea01910ad81_the_update_pdr_with_several_flows_replaces_all_the_flows_of_the_pdr();
    test_aea01910ad81_an_ip_multicast_address_that_is_not_valid_is_refused();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
