/*
 * Unit test of the Apply Action IE as the PFCP library puts it on the wire for the N4mb flags of 5MBS: FSSM and MBSU are bits 4 and
 * 5 of octet 6, and bits 6 to 8 of that octet stay zero (TS 29.244 clause 8.2.26). The Create FAR of a PFCP Session Establishment
 * Request is built and encoded by the library; the octets of the Apply Action IE are read from the encoded message.
 *
 * Case 5c79932cf5a6 (card 654, shall).
 *
 * Self-contained (its own main): `meson test pfcp-apply-action`.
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

/*
 * The Apply Action IE of the Create FAR of a Session Establishment Request with the given flags, as the library encodes it: the two
 * octets after the header of the IE (type 44, length 2). Returns false when the IE is not in the message.
 */
static bool encoded_apply_action(uint16_t flags, uint8_t *octet5, uint8_t *octet6)
{
    ogs_pfcp_message_t *msg = ogs_calloc(1, sizeof(*msg));
    ogs_pkbuf_t *pkbuf = NULL;
    uint8_t *p;
    bool found = false;
    int i;

    ogs_assert(msg);
    msg->h.type = OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE;
    msg->pfcp_session_establishment_request.create_far[0].presence = 1;
    msg->pfcp_session_establishment_request.create_far[0].far_id.presence = 1;
    msg->pfcp_session_establishment_request.create_far[0].far_id.u32 = 1;
    msg->pfcp_session_establishment_request.create_far[0].apply_action.presence = 1;
    msg->pfcp_session_establishment_request.create_far[0].apply_action.u16 = flags;
    pkbuf = ogs_pfcp_build_msg(msg);
    ogs_free(msg);
    CHECK(pkbuf != NULL);
    if (!pkbuf)
        return false;

    p = pkbuf->data;
    for (i = 0; i + 6 <= (int)pkbuf->len; i++) {
        if (p[i] == 0x00 && p[i + 1] == OGS_PFCP_APPLY_ACTION_TYPE && p[i + 2] == 0x00 && p[i + 3] == 0x02) {
            *octet5 = p[i + 4];
            *octet6 = p[i + 5];
            found = true;
            break;
        }
    }
    ogs_pkbuf_free(pkbuf);
    return found;
}

/*
 * - TS 29.244 V19.6.0 clause 8.2.26: “- Bit 4 - FSSM (Forward packets to lower layer SSM): used for 5MBS; when set to "1", this indicates a request to the MB-UPF to forward MBS session data towards a low layer SSM address allocated by the MB-UPF using multicast transport (see clause 5.34.2).”
 * - TS 29.244 V19.6.0 clause 8.2.26: “- Bit 5 – MBSU (Forward and replicate MBS data using Unicast transport): used for 5MBS; when set to "1", this indicates a request to forward and replicate MBS session data towards multiple remote GTP-U peers using unicast transport(see clause 5.34.2).”
 * - TS 29.244 V19.6.0 clause 8.2.26: “- Bit 6 to 8 – Spare, for future use and seto to "0".”
 * FSSM alone is octet 6 = 00001000, MBSU alone 00010000, both 00011000; no other bit of the two octets is set, and DROP (bit 1 of
 * octet 5) is a different bit of a different octet.
 */
static void test_5c79932cf5a6_fssm_and_mbsu_are_bits_4_and_5_of_octet_6(void)
{
    uint8_t o5 = 0xff, o6 = 0xff;

    CHECK(encoded_apply_action(OGS_PFCP_APPLY_ACTION_FSSM, &o5, &o6));
    CHECK(o5 == 0x00 && o6 == 0x08);
    CHECK(encoded_apply_action(OGS_PFCP_APPLY_ACTION_MBSU, &o5, &o6));
    CHECK(o5 == 0x00 && o6 == 0x10);
    CHECK(encoded_apply_action(OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU, &o5, &o6));
    CHECK(o5 == 0x00 && o6 == 0x18);
    CHECK(encoded_apply_action(OGS_PFCP_APPLY_ACTION_DROP, &o5, &o6));
    CHECK(o5 == 0x01 && o6 == 0x00);
}

int main(void)
{
    char dir[] = "/tmp/pfcp-apply-action-test-XXXXXX";
    char path[96];
    FILE *fp;
    const char *argv[] = { "pfcp-apply-action", "-c", path, NULL };

    if (!mkdtemp(dir)) return 2;
    snprintf(path, sizeof(path), "%s/test.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return 2;
    fputs("logger:\n  level: error\nglobal:\n  max:\n    ue: 8\n", fp);
    fclose(fp);
    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot initialise the application\n");
        return 2;
    }
    unlink(path);
    rmdir(dir);

    test_5c79932cf5a6_fssm_and_mbsu_are_bits_4_and_5_of_octet_6();

    fprintf(stderr, "pfcp-apply-action: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
