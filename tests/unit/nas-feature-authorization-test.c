/*
 * Unit test of the Feature authorization indication information element of the 5GS NAS (lib/nas/5gs/types.h): the
 * MBSRAI field takes two bits and the HPASE field the third bit of octet 3.
 *
 * Case of board 84: 259601cd2530 (card 375, the AMF shall set the MBSRAI field to "authorized to operate as MBSR";
 * the value 2 does not fit a one bit field).
 *
 * This file is self-contained (its own main): it runs on its own with `meson test nas-feature-authorization`.
 */

#include "ogs-core.h"
#include "ogs-nas-5gs.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The IE of a REGISTRATION ACCEPT, found in the encoded message: IEI, length, octet 3 */
static const uint8_t *find_ie(const ogs_pkbuf_t *pkbuf)
{
    int i;

    for (i = 0; i + 2 < (int)pkbuf->len; i++)
        if (pkbuf->data[i] == OGS_NAS_5GS_REGISTRATION_ACCEPT_FEATURE_AUTHORIZATION_INDICATION_TYPE &&
            pkbuf->data[i + 1] == 1)
            return &pkbuf->data[i];
    return NULL;
}

static ogs_pkbuf_t *encode_registration_accept(uint8_t mbsrai, uint8_t hpase)
{
    ogs_nas_5gs_message_t message;
    ogs_nas_5gs_registration_accept_t *accept = &message.gmm.registration_accept;

    memset(&message, 0, sizeof(message));
    message.gmm.h.extended_protocol_discriminator = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GMM;
    message.gmm.h.message_type = OGS_NAS_5GS_REGISTRATION_ACCEPT;
    accept->registration_result.length = 1;
    accept->registration_result.value = 1;
    accept->presencemask |= OGS_NAS_5GS_REGISTRATION_ACCEPT_FEATURE_AUTHORIZATION_INDICATION_PRESENT;
    accept->feature_authorization_indication.length = 1;
    accept->feature_authorization_indication.mbsrai = mbsrai;
    accept->feature_authorization_indication.hpase = hpase;
    return ogs_nas_5gs_plain_encode(&message);
}

/* TS 24.501 V19.9.0 clause 9.11.3.105: "MBSR authorization indication (MBSRAI) (octet 3, bit 1 to bit 2)". The values are
 * 00 no information, 01 not authorized to operate as MBSR but allowed to operate as a UE, 10 authorized to operate as MBSR.
 * TS 24.501 V19.9.0 clause 9.11.3.105: "High priority access service area restriction exempt (HPASE) (octet 3, bit 3)", and
 * TS 24.501 V19.9.0 clause 9.11.3.105: "Bits 4 to 8 of octet 3 are spare and shall be coded as zero." */
static void test_259601cd2530_mbsrai_is_two_bits_of_octet_3(void)
{
    static const struct { uint8_t mbsrai, hpase, octet3; } rows[] = {
        { 0, 0, 0x00 },     /* no information */
        { 1, 0, 0x01 },     /* not authorized to operate as MBSR but allowed to operate as a UE */
        { 2, 0, 0x02 },     /* authorized to operate as MBSR */
        { 0, 1, 0x04 },     /* HPASE alone is bit 3 */
        { 2, 1, 0x06 },
    };
    size_t i;

    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        ogs_pkbuf_t *pkbuf = encode_registration_accept(rows[i].mbsrai, rows[i].hpase);
        const uint8_t *ie;
        ogs_nas_5gs_message_t decoded;

        CHECK(pkbuf != NULL);
        if (!pkbuf)
            continue;
        ie = find_ie(pkbuf);
        CHECK(ie != NULL);
        if (ie)
            CHECK(ie[2] == rows[i].octet3);

        /* and the AMF reads the field back */
        memset(&decoded, 0, sizeof(decoded));
        CHECK(ogs_nas_5gmm_decode(&decoded, pkbuf) == OGS_OK);
        CHECK(decoded.gmm.registration_accept.feature_authorization_indication.mbsrai == rows[i].mbsrai);
        CHECK(decoded.gmm.registration_accept.feature_authorization_indication.hpase == rows[i].hpase);
        ogs_pkbuf_free(pkbuf);
    }
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_nas_domain, "nas", OGS_LOG_FATAL);

    test_259601cd2530_mbsrai_is_two_bits_of_octet_3();

    ogs_core_terminate();

    printf("nas-feature-authorization: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
