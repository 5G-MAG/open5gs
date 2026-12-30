/*
 * Unit tests of the AMF (src/amf/qmc.c): the QMC Configuration Information of TS 38.413 V19.4.0 clause 9.3.1.223
 * built from the qmcConfigInfo of the subscription data (TS 29.571 V19.8.0 table 5.6.4.7-1). They need neither a
 * peer nor a running AMF. The path through the whole 5GC is tested by tests/registration/qmc-test.c.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test amf-qmc`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-ngap.h"
#include "context.h"
#include "qmc.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The PLMN of the UE's current TAI (999 70), as the octets of TS 38.413 clause 9.3.3.5. */
static ogs_plmn_id_t serving_plmn(void)
{
    ogs_plmn_id_t plmn_id;

    ogs_plmn_id_build(&plmn_id, 999, 70, 2);
    return plmn_id;
}

/* A job from the JSON of TS 29.571 QmcConfigInfo; NULL if the JSON is not that. */
static OpenAPI_qmc_config_info_t *job_from(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    OpenAPI_qmc_config_info_t *job = NULL;

    CHECK(root != NULL);
    if (root) {
        job = OpenAPI_qmc_config_info_parseFromJSON(root);
        cJSON_Delete(root);
    }
    return job;
}

#define BASE "\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\"," \
             "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}"

/* The IE built for the job, which the ASN.1 of NGAP must accept: its constraints hold and it encodes. */
static NGAP_QMCConfigInfo_t *build(const char *json, const char *name)
{
    OpenAPI_qmc_config_info_t *job = job_from(json);
    ogs_plmn_id_t plmn_id = serving_plmn();
    NGAP_QMCConfigInfo_t *info = NULL;
    char errbuf[256];
    size_t errlen = sizeof(errbuf);
    static uint8_t buffer[16384];
    asn_enc_rval_t encoded;

    if (!job) {
        fprintf(stderr, "FAIL %s: not a QmcConfigInfo\n", name);
        failures++;
        return NULL;
    }
    info = (NGAP_QMCConfigInfo_t *)amf_qmc_build_config_info(job, &plmn_id, "imsi-999700000000001");
    if (info) {
        checks++;
        if (asn_check_constraints(&asn_DEF_NGAP_QMCConfigInfo, info, errbuf, &errlen) != 0) {
            failures++;
            fprintf(stderr, "FAIL %s: constraints: %s\n", name, errbuf);
        }
        checks++;
        encoded = aper_encode_to_buffer(&asn_DEF_NGAP_QMCConfigInfo, NULL, info, buffer, sizeof(buffer));
        if (encoded.encoded <= 0) {
            failures++;
            fprintf(stderr, "FAIL %s: does not encode\n", name);
        }
    }
    OpenAPI_qmc_config_info_free(job);
    return info;
}

static NGAP_UEAppLayerMeasConfigInfo_t *config_of(NGAP_QMCConfigInfo_t *info)
{
    return info->uEAppLayerMeasInfoList->list.array[0]->uEAppLayerMeasConfigInfo;
}

static void expect_refused(const char *json, const char *name)
{
    NGAP_QMCConfigInfo_t *info = build(json, name);

    checks++;
    if (info) {
        failures++;
        fprintf(stderr, "FAIL %s: given, expected refused\n", name);
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }
}

/* No job: nothing to give. */
static void test_no_job(void)
{
    ogs_plmn_id_t plmn_id = serving_plmn();

    CHECK(amf_qmc_build_config_info(NULL, &plmn_id, "imsi-1") == NULL);
}

/* TS 38.413 V19.4.0 clause 9.3.1.224 mandatory IEs: the QoE reference, the service type, the address. Without one the
 * job is refused (and an error logged). */
static void test_mandatory_ies(void)
{
    expect_refused("{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\"}", "no address");
    expect_refused("{\"qoeReference\":\"999-70-0000a1\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", "no service type");
    expect_refused("{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv6Prefix\":\"2001:db8::/64\"}}", "prefix is not an address");
    expect_refused("{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\",\"ipv6Addr\":\"2001:db8::1\"}}",
            "both addresses");
    expect_refused("{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"not-an-address\"}}", "address that is not one");
}

/* The QoE reference: "MCC (3 digits), MNC (2 or 3 digits) and QMC ID (3 octets, encoded as 6 hexadecimal digits)"
 * (TS 29.571 V19.8.0 clause 5.6.2); six octets as the PLMN Identity and the QMC ID. */
static void test_reference(void)
{
    static const uint8_t two_digit_mnc[6] = { 0x99, 0xf9, 0x07, 0x00, 0x00, 0xa1 };
    static const uint8_t three_digit_mnc[6] = { 0x21, 0x43, 0x65, 0xff, 0x00, 0x10 };
    NGAP_QMCConfigInfo_t *info;
    OpenAPI_qmc_config_info_t *job;
    uint8_t octets[6];

    info = build("{" BASE "}", "reference");
    CHECK(info != NULL);
    if (info) {
        CHECK(config_of(info)->qoEReference.size == 6);
        CHECK(config_of(info)->qoEReference.size == 6 && memcmp(config_of(info)->qoEReference.buf, two_digit_mnc, 6) == 0);
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* a three digit MNC: MCC 123, MNC 456 */
    job = job_from("{\"qoeReference\":\"123-456-ff0010\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}");
    CHECK(job != NULL);
    if (job) {
        CHECK(amf_qmc_reference_to_octets(job, octets));
        CHECK(memcmp(octets, three_digit_mnc, 6) == 0);
        OpenAPI_qmc_config_info_free(job);
    }

    /* what is not of the pattern is refused: the pattern of the type is '^[0-9]{3}-[0-9]{2,3}-[A-Fa-f0-9]{6}$' */
    expect_refused("{\"qoeReference\":\"99970-0000a1\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", "no separator");
    expect_refused("{\"qoeReference\":\"999-7-0000a1\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", "one digit MNC");
    expect_refused("{\"qoeReference\":\"999-70-0000a\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", "five digit QMC ID");
    expect_refused("{\"qoeReference\":\"999-70-0000ag\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", "QMC ID not hex");
    expect_refused("{\"qoeReference\":\"999-70-0000a1-\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", "trailing separator");
}

/* TS 29.571 V19.8.0 table 5.6.3.21-1 "DASH", "MTSI", "VR"; TS 38.413 clause 9.3.1.224 "ENUMERATED (QMC for DASH
 * streaming, QMC for MTSI, QMC for VR, ...)". */
static void test_service_type(void)
{
    static const struct { const char *name; long expected; } types[] = {
        { "DASH", NGAP_ServiceType_streaming }, { "MTSI", NGAP_ServiceType_mTSI }, { "VR", NGAP_ServiceType_vR },
    };
    size_t i;

    for (i = 0; i < OGS_ARRAY_SIZE(types); i++) {
        char json[256];
        NGAP_QMCConfigInfo_t *info;

        ogs_snprintf(json, sizeof(json), "{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"%s\","
                "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}", types[i].name);
        info = build(json, types[i].name);
        CHECK(info != NULL);
        if (info) {
            CHECK(config_of(info)->serviceType == types[i].expected);
            ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
        }
    }
}

/* The address as a Transport Layer Address: 32 bits for IPv4, 128 bits for IPv6. */
static void test_address(void)
{
    NGAP_QMCConfigInfo_t *info;
    static const uint8_t v6[16] = { 0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 };

    info = build("{" BASE "}", "ipv4");
    CHECK(info != NULL);
    if (info) {
        CHECK(config_of(info)->measCollEntityIPAddress.size == 4);
        CHECK(config_of(info)->measCollEntityIPAddress.bits_unused == 0);
        CHECK(config_of(info)->measCollEntityIPAddress.size == 4 &&
                memcmp(config_of(info)->measCollEntityIPAddress.buf, "\x0a\x63\x00\x01", 4) == 0);
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    info = build("{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\","
            "\"qoeCollectionEntityAddress\":{\"ipv6Addr\":\"2001:db8::1\"}}", "ipv6");
    CHECK(info != NULL);
    if (info) {
        CHECK(config_of(info)->measCollEntityIPAddress.size == 16);
        CHECK(config_of(info)->measCollEntityIPAddress.size == 16 &&
                memcmp(config_of(info)->measCollEntityIPAddress.buf, v6, 16) == 0);
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }
}

/* The area scope: one of the lists; TS 28.405 V19.4.0 clause 5.4 "The area scope parameter in NR is either:". */
static void test_area_scope(void)
{
    NGAP_QMCConfigInfo_t *info;
    NGAP_AreaScopeOfQMC_t *area;

    /* cells: NR cell identity of 36 bits, with the PLMN of the UE */
    info = build("{" BASE ",\"areaScope\":{\"nrCellIdList\":[\"0000a1b2c\",\"fffffffff\"]}}", "cells");
    CHECK(info != NULL);
    if (info) {
        area = config_of(info)->areaScopeOfQMC;
        CHECK(area && area->present == NGAP_AreaScopeOfQMC_PR_cellBased);
        if (area && area->present == NGAP_AreaScopeOfQMC_PR_cellBased) {
            NGAP_CellIdListforQMC_t *list = area->choice.cellBased->cellIdListforQMC;
            NGAP_NR_CGI_t *cgi;

            CHECK(list->list.count == 2);
            cgi = list->list.array[0]->choice.nR_CGI;
            CHECK(list->list.array[0]->present == NGAP_NGRAN_CGI_PR_nR_CGI);
            CHECK(cgi->pLMNIdentity.size == 3 && memcmp(cgi->pLMNIdentity.buf, "\x99\xf9\x07", 3) == 0);
            CHECK(cgi->nRCellIdentity.size == 5 && cgi->nRCellIdentity.bits_unused == 4);
            CHECK(cgi->nRCellIdentity.size == 5 && memcmp(cgi->nRCellIdentity.buf, "\x00\x00\xa1\xb2\xc0", 5) == 0);
            cgi = list->list.array[1]->choice.nR_CGI;
            CHECK(cgi->nRCellIdentity.size == 5 && memcmp(cgi->nRCellIdentity.buf, "\xff\xff\xff\xff\xf0", 5) == 0);
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* TACs: six digits are three octets, four digits (the EPS TAC) are padded on the left */
    info = build("{" BASE ",\"areaScope\":{\"tacList\":[\"000001\",\"00ab\"]}}", "tacs");
    CHECK(info != NULL);
    if (info) {
        area = config_of(info)->areaScopeOfQMC;
        CHECK(area && area->present == NGAP_AreaScopeOfQMC_PR_tABased);
        if (area && area->present == NGAP_AreaScopeOfQMC_PR_tABased) {
            NGAP_TAListforQMC_t *list = area->choice.tABased->tAListforQMC;

            CHECK(list->list.count == 2);
            CHECK(list->list.array[0]->size == 3 && memcmp(list->list.array[0]->buf, "\x00\x00\x01", 3) == 0);
            CHECK(list->list.array[1]->size == 3 && memcmp(list->list.array[1]->buf, "\x00\x00\xab", 3) == 0);
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* TAIs */
    info = build("{" BASE ",\"areaScope\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"000102\"}]}}",
            "tais");
    CHECK(info != NULL);
    if (info) {
        area = config_of(info)->areaScopeOfQMC;
        CHECK(area && area->present == NGAP_AreaScopeOfQMC_PR_tAIBased);
        if (area && area->present == NGAP_AreaScopeOfQMC_PR_tAIBased) {
            NGAP_TAI_t *tai = area->choice.tAIBased->tAIListforQMC->list.array[0];

            CHECK(tai->pLMNIdentity.size == 3 && memcmp(tai->pLMNIdentity.buf, "\x00\xf1\x10", 3) == 0);
            CHECK(tai->tAC.size == 3 && memcmp(tai->tAC.buf, "\x00\x01\x02", 3) == 0);
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* PLMNs, with a three digit MNC: TS 38.413 V19.4.0 clause 9.3.3.5 "bits 4 to 1 of octet n encoding digit 2n-1 - bits 8 to 5
     * of octet n encoding digit 2n" of MCC1 MCC2 MCC3 MNC1 MNC2 MNC3 */
    info = build("{" BASE ",\"areaScope\":{\"plmnList\":[{\"mcc\":\"310\",\"mnc\":\"260\"}]}}", "plmns");
    CHECK(info != NULL);
    if (info) {
        area = config_of(info)->areaScopeOfQMC;
        CHECK(area && area->present == NGAP_AreaScopeOfQMC_PR_pLMNAreaBased);
        if (area && area->present == NGAP_AreaScopeOfQMC_PR_pLMNAreaBased) {
            NGAP_PLMNIdentity_t *plmn = area->choice.pLMNAreaBased->plmnListforQMC->list.array[0];

            CHECK(plmn->size == 3 && memcmp(plmn->buf, "\x13\x20\x06", 3) == 0);
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* no area scope, and a scope without a list: throughout the PLMN ("If the parameter is not present the QMC shall
     * be done throughout the PLMN specified in PLMN target.") */
    info = build("{" BASE "}", "no scope");
    CHECK(info != NULL && config_of(info)->areaScopeOfQMC == NULL);
    if (info)
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    info = build("{" BASE ",\"areaScope\":{}}", "empty scope");
    CHECK(info != NULL && config_of(info)->areaScopeOfQMC == NULL);
    if (info)
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);

    /* what cannot be carried */
    expect_refused("{" BASE ",\"areaScope\":{\"tacList\":[\"000001\"],\"nrCellIdList\":[\"0000a1b2c\"]}}",
            "two lists");
    expect_refused("{" BASE ",\"areaScope\":{\"tacList\":[\"0001\",\"zz0001\"]}}", "TAC not hex");
    expect_refused("{" BASE ",\"areaScope\":{\"tacList\":[\"00001\"]}}", "TAC of five digits");
    expect_refused("{" BASE ",\"areaScope\":{\"nrCellIdList\":[\"0000a1b2\"]}}", "cell of eight digits");
    expect_refused("{" BASE ",\"areaScope\":{\"nrCellIdList\":[\"0000a1b2g\"]}}", "cell not hex");
    expect_refused("{" BASE ",\"areaScope\":{\"taiList\":[{\"plmnId\":{\"mcc\":\"1\",\"mnc\":\"01\"},\"tac\":\"000102\"}]}}",
            "TAI with a bad MCC");
    expect_refused("{" BASE ",\"areaScope\":{\"plmnList\":[{\"mcc\":\"310\",\"mnc\":\"2\"}]}}", "PLMN with a bad MNC");
}

/* The bounds of the lists: "Maximum no. of Cell ID subject for QMC scope. Value is 32." and "Maximum no. of TA subject
 * for QMC scope. Value is 8." (TS 38.413 V19.4.0 clause 9.3.1.223, range bounds). */
static void test_list_bounds(void)
{
    char json[2048], *p;
    int i;
    NGAP_QMCConfigInfo_t *info;

    p = json + ogs_snprintf(json, sizeof(json), "{" BASE ",\"areaScope\":{\"nrCellIdList\":[");
    for (i = 0; i < 32; i++)
        p += ogs_snprintf(p, sizeof(json) - (p - json), "%s\"%09x\"", i ? "," : "", i);
    ogs_snprintf(p, sizeof(json) - (p - json), "]}}");
    info = build(json, "32 cells");
    CHECK(info != NULL);
    if (info)
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);

    p = json + ogs_snprintf(json, sizeof(json), "{" BASE ",\"areaScope\":{\"nrCellIdList\":[");
    for (i = 0; i < 33; i++)
        p += ogs_snprintf(p, sizeof(json) - (p - json), "%s\"%09x\"", i ? "," : "", i);
    ogs_snprintf(p, sizeof(json) - (p - json), "]}}");
    expect_refused(json, "33 cells");

    p = json + ogs_snprintf(json, sizeof(json), "{" BASE ",\"areaScope\":{\"tacList\":[");
    for (i = 0; i < 9; i++)
        p += ogs_snprintf(p, sizeof(json) - (p - json), "%s\"%06x\"", i ? "," : "", i);
    ogs_snprintf(p, sizeof(json) - (p - json), "]}}");
    expect_refused(json, "9 TACs");

    p = json + ogs_snprintf(json, sizeof(json), "{" BASE ",\"sliceScope\":[");
    for (i = 0; i < 17; i++)
        p += ogs_snprintf(p, sizeof(json) - (p - json), "%s{\"sst\":%d}", i ? "," : "", i);
    ogs_snprintf(p, sizeof(json) - (p - json), "]}");
    expect_refused(json, "17 slices");
}

/* The container: "Container for Application Layer Measurement Configuration | O | | OCTET STRING (SIZE(1.. 8000))". */
static void test_container(void)
{
    NGAP_QMCConfigInfo_t *info;
    static char *json = NULL;
    uint8_t *octets;
    char *base64;
    size_t json_size = 40000;
    int len;

    json = ogs_malloc(json_size);
    octets = ogs_calloc(1, 8001);
    base64 = ogs_malloc(ogs_base64_encoded_size(8001) + 1);
    ogs_assert(json && octets && base64);

    len = ogs_base64_encode_from_buffer(base64, ogs_base64_encoded_size(8000) + 1, octets, 8000);
    CHECK(len > 0);
    ogs_snprintf(json, json_size, "{" BASE ",\"containerForAppLayerMeasConfig\":\"%s\"}", base64);
    info = build(json, "8000 octets");
    CHECK(info != NULL);
    if (info) {
        CHECK(config_of(info)->containerForAppLayerMeasConfig &&
                config_of(info)->containerForAppLayerMeasConfig->size == 8000);
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    len = ogs_base64_encode_from_buffer(base64, ogs_base64_encoded_size(8001) + 1, octets, 8001);
    CHECK(len > 0);
    ogs_snprintf(json, json_size, "{" BASE ",\"containerForAppLayerMeasConfig\":\"%s\"}", base64);
    expect_refused(json, "8001 octets");

    expect_refused("{" BASE ",\"containerForAppLayerMeasConfig\":\"\"}", "no octets");

    /* no container: the IE is left out */
    info = build("{" BASE "}", "no container");
    CHECK(info != NULL && config_of(info)->containerForAppLayerMeasConfig == NULL);
    if (info)
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);

    ogs_free(json);
    ogs_free(octets);
    ogs_free(base64);
}

/* The slice scope (S-NSSAIs), the MDT alignment, the RAN visible metrics and the communication service type. */
static void test_33002fc58c29_4f98b52f7eb7_other_ies(void)
{
    NGAP_QMCConfigInfo_t *info;
    NGAP_UEAppLayerMeasConfigInfo_t *config;

    info = build("{" BASE ",\"sliceScope\":[{\"sst\":1,\"sd\":\"0000FF\"},{\"sst\":255}],"
            "\"mdtAlignmentInfo\":\"001-01-abcdef-0102\","
            "\"availableRanVisibleQoeMetrics\":[\"PLAYOUT_DELAY_FOR_MEDIA_STARTUP\"],"
            "\"mbsCommunicationServiceType\":\"MULTICAST\"}", "other");
    CHECK(info != NULL);
    if (info) {
        config = config_of(info);
        CHECK(config->sliceSupportListQMC && config->sliceSupportListQMC->list.count == 2);
        if (config->sliceSupportListQMC && config->sliceSupportListQMC->list.count == 2) {
            NGAP_S_NSSAI_t *a = config->sliceSupportListQMC->list.array[0]->s_NSSAI;
            NGAP_S_NSSAI_t *b = config->sliceSupportListQMC->list.array[1]->s_NSSAI;

            CHECK(a->sST.size == 1 && a->sST.buf[0] == 1);
            CHECK(a->sD && a->sD->size == 3 && memcmp(a->sD->buf, "\x00\x00\xff", 3) == 0);
            CHECK(b->sST.size == 1 && b->sST.buf[0] == 255 && b->sD == NULL);
        }
        CHECK(config->mDT_AlignmentInfo && config->mDT_AlignmentInfo->present == NGAP_MDT_AlignmentInfo_PR_s_basedMDT);
        if (config->mDT_AlignmentInfo)
            CHECK(config->mDT_AlignmentInfo->choice.s_basedMDT.size == 8 &&
                    memcmp(config->mDT_AlignmentInfo->choice.s_basedMDT.buf,
                        "\x00\xf1\x10\xab\xcd\xef\x01\x02", 8) == 0);
        CHECK(config->availableRANVisibleQoEMetrics &&
                config->availableRANVisibleQoEMetrics->applicationLayerBufferLevelList == NULL &&
                config->availableRANVisibleQoEMetrics->playoutDelayForMediaStartup != NULL);
        CHECK(config->iE_Extensions != NULL);
        if (config->iE_Extensions) {
            NGAP_ProtocolExtensionContainer_14713P438_t *ext =
                (NGAP_ProtocolExtensionContainer_14713P438_t *)config->iE_Extensions;

            CHECK(ext->list.count == 1);
            CHECK(ext->list.array[0]->id == NGAP_ProtocolIE_ID_id_MBSCommServiceType);
            CHECK(*ext->list.array[0]->extensionValue.choice.MBSCommServiceType == NGAP_MBSCommServiceType_multicast);
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* the other value of the attribute */
    info = build("{" BASE ",\"mbsCommunicationServiceType\":\"BROADCAST\"}", "broadcast");
    CHECK(info != NULL);
    if (info) {
        NGAP_ProtocolExtensionContainer_14713P438_t *ext =
            (NGAP_ProtocolExtensionContainer_14713P438_t *)config_of(info)->iE_Extensions;

        CHECK(ext != NULL && ext->list.count == 1);
        if (ext && ext->list.count == 1) {
            CHECK(ext->list.array[0]->id == NGAP_ProtocolIE_ID_id_MBSCommServiceType);
            CHECK(*ext->list.array[0]->extensionValue.choice.MBSCommServiceType == NGAP_MBSCommServiceType_broadcast);
        }
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    /* none of them in the job: none in the IE */
    info = build("{" BASE "}", "none");
    CHECK(info != NULL);
    if (info) {
        config = config_of(info);
        CHECK(config->sliceSupportListQMC == NULL && config->mDT_AlignmentInfo == NULL &&
                config->availableRANVisibleQoEMetrics == NULL && config->iE_Extensions == NULL);
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    }

    expect_refused("{" BASE ",\"sliceScope\":[{\"sst\":1,\"sd\":\"0000F\"}]}", "SD of five digits");
    expect_refused("{" BASE ",\"sliceScope\":[{\"sst\":256}]}", "SST of 256");
    expect_refused("{" BASE ",\"mdtAlignmentInfo\":\"001-01-abcdef\"}", "MDT without the session reference");
    expect_refused("{" BASE ",\"mdtAlignmentInfo\":\"001-01-abcdef-01\"}", "MDT with a short session reference");
}

/* A ChangeItem (TS 29.503 V19.7.0, type ChangeItem) from its JSON. */
static OpenAPI_change_item_t *change_from(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    OpenAPI_change_item_t *change = NULL;

    CHECK(root != NULL);
    if (root) {
        change = OpenAPI_change_item_parseFromJSON(root);
        cJSON_Delete(root);
    }
    CHECK(change != NULL);
    return change;
}

#define JOB_A "{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\"," \
              "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}"
#define JOB_B "{\"qoeReference\":\"999-70-0000b2\",\"serviceType\":\"DASH\"," \
              "\"qoeCollectionEntityAddress\":{\"ipv4Addr\":\"10.99.0.1\"}}"

/* Applies the change to \p job and returns the result; \p out is cleared first. */
static int apply(OpenAPI_qmc_config_info_t **job, const char *change_json, amf_qmc_change_t *out)
{
    OpenAPI_change_item_t *change = change_from(change_json);
    int rv = OGS_ERROR;

    memset(out, 0, sizeof(*out));
    if (change) {
        rv = amf_qmc_apply_change(job, change, out, "imsi-999700000000001");
        OpenAPI_change_item_free(change);
    }
    return rv;
}

/* A change of the AM data and what it makes of the job: given, replaced (the old one deactivated), removed, the same job
 * again, below the attribute, a value that is not a job, other data. */
static void test_apply_change(void)
{
    static const uint8_t a[6] = { 0x99, 0xf9, 0x07, 0x00, 0x00, 0xa1 };
    static const uint8_t b[6] = { 0x99, 0xf9, 0x07, 0x00, 0x00, 0xb2 };
    OpenAPI_qmc_config_info_t *job = NULL;
    amf_qmc_change_t out;

    /* added to a UE without a job: only given */
    CHECK(apply(&job, "{\"op\":\"ADD\",\"path\":\"/qmcConfigInfo\",\"newValue\":" JOB_A "}", &out) == OGS_OK);
    CHECK(job != NULL && out.configure && !out.deactivate);
    CHECK(job && strcmp(job->qoe_reference, "999-70-0000a1") == 0);

    /* the same job again: no change */
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/qmcConfigInfo\",\"newValue\":" JOB_A "}", &out) == OGS_OK);
    CHECK(job != NULL && !out.configure && !out.deactivate);

    /* another job: the old one deactivated, the new one given */
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/qmcConfigInfo\",\"newValue\":" JOB_B "}", &out) == OGS_OK);
    CHECK(job && strcmp(job->qoe_reference, "999-70-0000b2") == 0);
    CHECK(out.configure && out.deactivate && memcmp(out.old_reference, a, 6) == 0);

    /* the whole data with the same job: no change; with another: replaced; the whole data without a job: removed */
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":{\"qmcConfigInfo\":" JOB_B "}}", &out) == OGS_OK);
    CHECK(job != NULL && !out.configure && !out.deactivate);
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":{\"qmcConfigInfo\":" JOB_A "}}", &out) == OGS_OK);
    CHECK(job && out.configure && out.deactivate && memcmp(out.old_reference, b, 6) == 0);
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":{\"gpsis\":[\"msisdn-1\"]}}", &out) == OGS_OK);
    CHECK(job == NULL && !out.configure && out.deactivate && memcmp(out.old_reference, a, 6) == 0);

    /* the whole data without a job, for a UE without one: nothing */
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"\",\"newValue\":{\"gpsis\":[\"msisdn-1\"]}}", &out) == OGS_OK);
    CHECK(job == NULL && !out.configure && !out.deactivate);

    /* removed when there is none: nothing; removed when there is one: only deactivated */
    CHECK(apply(&job, "{\"op\":\"REMOVE\",\"path\":\"/qmcConfigInfo\"}", &out) == OGS_OK);
    CHECK(job == NULL && !out.configure && !out.deactivate);
    CHECK(apply(&job, "{\"op\":\"ADD\",\"path\":\"/qmcConfigInfo\",\"newValue\":" JOB_B "}", &out) == OGS_OK);
    CHECK(job != NULL && out.configure);
    CHECK(apply(&job, "{\"op\":\"REMOVE\",\"path\":\"/qmcConfigInfo\"}", &out) == OGS_OK);
    CHECK(job == NULL && !out.configure && out.deactivate && memcmp(out.old_reference, b, 6) == 0);

    /* a value that is not a job: refused, the job it had is kept */
    CHECK(apply(&job, "{\"op\":\"ADD\",\"path\":\"/qmcConfigInfo\",\"newValue\":" JOB_A "}", &out) == OGS_OK);
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/qmcConfigInfo\",\"newValue\":{\"serviceType\":\"DASH\"}}", &out) == OGS_ERROR);
    CHECK(job && strcmp(job->qoe_reference, "999-70-0000a1") == 0 && !out.configure && !out.deactivate);
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/qmcConfigInfo\"}", &out) == OGS_ERROR);

    /* below the attribute, other attributes, an operation that is not one of the three: not a concern of the job */
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/qmcConfigInfo/serviceType\",\"newValue\":\"MTSI\"}", &out) == OGS_OK);
    CHECK(job && job->service_type == OpenAPI_qoe_service_type_DASH && !out.configure && !out.deactivate);
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/subscribedUeAmbr\",\"newValue\":{\"uplink\":\"1 Mbps\",\"downlink\":\"1 Mbps\"}}",
            &out) == OGS_OK);
    CHECK(job && !out.configure && !out.deactivate);
    CHECK(apply(&job, "{\"op\":\"MOVE\",\"path\":\"/qmcConfigInfo\",\"from\":\"/x\"}", &out) == OGS_OK);
    CHECK(job && !out.configure && !out.deactivate);

    /* a job whose reference the AMF could never have given is replaced without a deactivation */
    OpenAPI_qmc_config_info_free(job);
    job = job_from("{\"qoeReference\":\"999-70-0000a1\",\"serviceType\":\"DASH\"}");
    ogs_free(job->qoe_reference);
    job->qoe_reference = ogs_strdup("not-a-reference");
    CHECK(apply(&job, "{\"op\":\"REPLACE\",\"path\":\"/qmcConfigInfo\",\"newValue\":" JOB_B "}", &out) == OGS_OK);
    CHECK(job && out.configure && !out.deactivate);

    OpenAPI_qmc_config_info_free(job);
}

int main(int argc, const char *argv[])
{
    ogs_pkbuf_config_t config;

    ogs_core_initialize();
    ogs_pkbuf_default_init(&config);
    ogs_pkbuf_default_create(&config);
    ogs_sbi_message_init(32, 32);

    /* the refusals log errors, which the tests expect */
    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", OGS_LOG_FATAL);
    ogs_log_install_domain(&__amf_log_domain, "amf", OGS_LOG_FATAL);
    ogs_log_install_domain(&__ogs_ngap_domain, "ngap", OGS_LOG_FATAL);

    test_no_job();
    test_mandatory_ies();
    test_reference();
    test_service_type();
    test_address();
    test_area_scope();
    test_list_bounds();
    test_container();
    test_33002fc58c29_4f98b52f7eb7_other_ies();
    test_apply_change();

    ogs_sbi_message_final();
    ogs_pkbuf_default_destroy();
    ogs_core_terminate();

    printf("amf-qmc: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
