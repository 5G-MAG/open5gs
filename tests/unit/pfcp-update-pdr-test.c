/*
 * Unit test of the IP Multicast Addressing Info of the Update PDR IE: the UPF stores it for the PDR, and what it stores replaces
 * what it stored before.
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

/* IP Multicast Address (clause 8.2.137) and Source IP Address (clause 8.2.138) with an IPv4 address: the V4 flag, the address */
static uint8_t group_232_1_2_3[] = { 0x02, 232, 1, 2, 3 };
static uint8_t group_239_9_9_9[] = { 0x02, 239, 9, 9, 9 };
static uint8_t source_10_0_0_1[] = { 0x02, 10, 0, 0, 1 };

static void set_multicast_info(ogs_pfcp_tlv_update_pdr_t *tlv, uint8_t *group, size_t group_len, uint8_t *source, size_t source_len)
{
    tlv->ip_multicast_addressing_info.presence = 1;
    tlv->ip_multicast_addressing_info.ip_multicast_address.presence = 1;
    tlv->ip_multicast_addressing_info.ip_multicast_address.data = group;
    tlv->ip_multicast_addressing_info.ip_multicast_address.len = group_len;
    if (source) {
        tlv->ip_multicast_addressing_info.source_ip_address.presence = 1;
        tlv->ip_multicast_addressing_info.source_ip_address.data = source;
        tlv->ip_multicast_addressing_info.source_ip_address.len = source_len;
    }
}

/*
 * The Update PDR of a PDR that has no IP Multicast Addressing Info gives it the addresses of the IE; the next Update PDR with the
 * IE replaces them, with an address and no source, and one without the IE leaves them as they are.
 *
 * TS 29.244 V19.6.0 clause 7.5.4.2: “When present, the UPF shall replace any IP multicast address(es) previously stored for this PDR by the IP multicast address(es) received in this IE.”
 */
static void test_149981b85376_the_update_pdr_stores_the_ip_multicast_addressing_info(void)
{
    ogs_pfcp_sess_t sess;
    ogs_pfcp_pdr_t *pdr, *updated;
    ogs_pfcp_tlv_update_pdr_t tlv;
    uint8_t cause = 0;
    uint16_t offending = 0;

    ogs_app()->pool.sess = 4;
    ogs_app()->pool.nf = 4;
    ogs_pfcp_context_init();
    memset(&sess, 0, sizeof(sess));
    ogs_pfcp_pool_init(&sess);

    pdr = ogs_pfcp_pdr_find_or_add(&sess, 1);
    CHECK(pdr != NULL);
    if (!pdr)
        goto done;
    CHECK(pdr->ip_multicast_addressing_info_len == 0);

    /* an address and a source */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    set_multicast_info(&tlv, group_232_1_2_3, sizeof(group_232_1_2_3), source_10_0_0_1, sizeof(source_10_0_0_1));
    updated = ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending);
    CHECK(updated == pdr);
    CHECK(pdr->ip_multicast_addressing_info.ip_multicast_address_len == sizeof(group_232_1_2_3));
    CHECK(memcmp(&pdr->ip_multicast_addressing_info.ip_multicast_address, group_232_1_2_3, sizeof(group_232_1_2_3)) == 0);
    CHECK(pdr->ip_multicast_addressing_info.source_ip_address_len == sizeof(source_10_0_0_1));
    CHECK(memcmp(&pdr->ip_multicast_addressing_info.source_ip_address, source_10_0_0_1, sizeof(source_10_0_0_1)) == 0);
    CHECK(pdr->ip_multicast_addressing_info_len == (int)(sizeof(group_232_1_2_3) + sizeof(source_10_0_0_1)));

    /* another address and no source replace them */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    set_multicast_info(&tlv, group_239_9_9_9, sizeof(group_239_9_9_9), NULL, 0);
    updated = ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending);
    CHECK(updated == pdr);
    CHECK(pdr->ip_multicast_addressing_info.ip_multicast_address_len == sizeof(group_239_9_9_9));
    CHECK(memcmp(&pdr->ip_multicast_addressing_info.ip_multicast_address, group_239_9_9_9, sizeof(group_239_9_9_9)) == 0);
    CHECK(pdr->ip_multicast_addressing_info.source_ip_address_len == 0);
    CHECK(pdr->ip_multicast_addressing_info_len == (int)sizeof(group_239_9_9_9));

    /* an Update PDR without the IE leaves them */
    memset(&tlv, 0, sizeof(tlv));
    tlv.presence = 1;
    tlv.pdr_id.presence = 1;
    tlv.pdr_id.u16 = 1;
    updated = ogs_pfcp_handle_update_pdr(&sess, &tlv, &cause, &offending);
    CHECK(updated == pdr);
    CHECK(pdr->ip_multicast_addressing_info.ip_multicast_address_len == sizeof(group_239_9_9_9));
    CHECK(memcmp(&pdr->ip_multicast_addressing_info.ip_multicast_address, group_239_9_9_9, sizeof(group_239_9_9_9)) == 0);
    CHECK(pdr->ip_multicast_addressing_info_len == (int)sizeof(group_239_9_9_9));

done:
    ogs_pfcp_sess_clear(&sess);
    ogs_pfcp_pool_final(&sess);
    ogs_pfcp_context_final();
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

    test_149981b85376_the_update_pdr_stores_the_ip_multicast_addressing_info();

    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
