/*
 * Unit tests of the paging area of the Multicast Group Paging that the AMF builds for the CM-IDLE UEs of an
 * EnableGroupReachability request (src/amf/namf-handler.c): the registration areas of the UEs, restricted to the MBS service
 * area when the request has one.
 *
 * Cases of board 84: 39471c6a373a (the paging area covers all the registration areas of the CM-IDLE UEs and is restricted to
 * the MBS service area), 3c701f1a66af (mbsServiceArea), 4e66f3395c59 (mbsServiceAreaInfoList). The paging differentiation of
 * the clause (ARP and 5QI, may) is not done: no clause gives the wire contract of a differentiation.
 *
 * Self-contained (its own main): `meson test amf-mbs-paging-area`.
 */

#include <unistd.h>

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "context.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "ngap-build.h"
#include "sbi-path.h"
#include "metrics.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 64\n"
    "amf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "        port: 7777\n"
    "    client:\n"
    "      nrf:\n"
    "        - uri: http://127.0.0.201:7777\n"
    "  ngap:\n"
    "    server:\n"
    "      - address: 127.0.0.5\n"
    "  guami:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      amf_id:\n"
    "        region: 2\n"
    "        set: 1\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: [1, 2, 3]\n"
    "  tai:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      tac: 10\n"
    "  plmn_support:\n"
    "    - plmn_id:\n"
    "        mcc: 999\n"
    "        mnc: 70\n"
    "      s_nssai:\n"
    "        - sst: 1\n"
    "  security:\n"
    "    integrity_order : [ NIA2, NIA1, NIA0 ]\n"
    "    ciphering_order : [ NEA0, NEA1, NEA2 ]\n"
    "  network_name:\n"
    "    full: Open5GS\n"
    "    short: Next\n"
    "  amf_name: open5gs-amf-test\n"
    "  time:\n"
    "    t3512:\n"
    "      value: 540\n";

static int amf_context_setup(void)
{
    char dir[] = "/tmp/amf-mbs-paging-area-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "amf-mbs-paging-area", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/amf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("amf") != OGS_OK) return OGS_ERROR;
    amf_metrics_init();
    ogs_sbi_context_init(OpenAPI_nf_type_AMF);
    amf_context_init();
    if (ogs_sbi_context_parse_config("amf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (amf_context_parse_config() != OGS_OK) return OGS_ERROR;
    return OGS_OK;
}


static ogs_5gs_tai_t make_tai(uint32_t tac)
{
    ogs_5gs_tai_t tai;

    memset(&tai, 0, sizeof(tai));
    ogs_plmn_id_build(&tai.plmn_id, 999, 70, 2);
    tai.tac.v = tac;
    return tai;
}

static bool paging_has(const amf_mt_paging_t *paging, uint32_t tac)
{
    int num = 0, i;
    const ogs_5gs_tai_t *tais = amf_namf_mt_paging_tais(paging, &num);

    for (i = 0; i < num; i++)
        if (tais[i].tac.v == tac)
            return true;
    return false;
}

static int paging_num(const amf_mt_paging_t *paging)
{
    int num = 0;

    amf_namf_mt_paging_tais(paging, &num);
    return num;
}

/* An EnableGroupReachability request as the AMF receives it, from its JSON */
static OpenAPI_enable_group_reachability_req_data_t *request_from(const char *extra)
{
    char text[2400];
    cJSON *json;
    OpenAPI_enable_group_reachability_req_data_t *request;

    snprintf(text, sizeof(text),
            "{\"ueInfoList\":[{\"ueList\":[\"imsi-999700000000001\"]}],"
            "\"tmgi\":{\"mbsServiceId\":\"000001\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}%s%s}",
            extra ? "," : "", extra ? extra : "");
    json = cJSON_Parse(text);
    request = json ? OpenAPI_enable_group_reachability_req_data_parseFromJSON(json) : NULL;
    if (json) cJSON_Delete(json);
    return request;
}

#define TAI_JSON(tac) "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"tac\":\"" tac "\"}"

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2: “If AMF determines that there are UEs in CM-IDLE state and involved in the multicast MBS Session, the AMF figures out the paging area covering all the registration areas of those UE(s), which need to be paged. The paging area needs to be further restricted to be within the MBS service area if received in step 3.”
 */
static void test_39471c6a373a_paging_area_is_the_registration_areas(void)
{
    ogs_5gs_tai_t area[8], ue;
    int n;

    /* the served TAI entry that holds the TAI of a UE is its registration area (TACs 1, 2 and 3; 10 is another one) */
    ue = make_tai(2);
    n = amf_registration_area_tais(&ue, area, 8);
    CHECK(n == 3);
    ue = make_tai(10);
    n = amf_registration_area_tais(&ue, area, 8);
    CHECK(n == 1 && area[0].tac.v == 10);
    ue = make_tai(99);
    CHECK(amf_registration_area_tais(&ue, area, 8) == -1);
    ue = make_tai(1);
    CHECK(amf_registration_area_tais(&ue, area, 2) == 2);

    {
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        CHECK(request && paging);
        /* a UE last seen in TAC 2 pages the three TACs of its registration area, not only the TAC it was last seen in */
        ue = make_tai(2);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 3 && paging_has(paging, 1) && paging_has(paging, 2) && paging_has(paging, 3));
        /* another UE of the same registration area adds nothing */
        ue = make_tai(3);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 3);
        /* a UE of another registration area adds that one */
        ue = make_tai(10);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 4 && paging_has(paging, 10));
        /* a UE whose TAI no served TAI holds is paged where it was last seen */
        ue = make_tai(99);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 5 && paging_has(paging, 99));
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }

    /* the area cannot hold more TAIs than the NGAP message can: the UE that does not fit is not paged */
    {
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(NULL);
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 2);

        ue = make_tai(2);
        CHECK(!amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) <= 2);
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
}

/*
 * TS 23.247 V19.3.0 clause 7.2.5.2: “The paging area needs to be further restricted to be within the MBS service area if received in step 3.”
 *
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: “MBS Service Area for a local MBS session”
 */
static void test_3c701f1a66af_paging_area_is_inside_the_service_area(void)
{
    ogs_5gs_tai_t ue;

    {   /* a TAI list: of the registration area of TACs 1, 2 and 3 only TAC 2 is inside */
        OpenAPI_enable_group_reachability_req_data_t *request =
                request_from("\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("000002") "]}");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        CHECK(request && request->mbs_service_area);
        ue = make_tai(1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 1 && paging_has(paging, 2));
        /* a UE whose registration area has nothing inside the area is not paged at all */
        ue = make_tai(10);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 1 && !paging_has(paging, 10));
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
    {   /* the TAI that comes with a cell of the NCGI list counts as well */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from(
                "\"mbsServiceArea\":{\"ncgiList\":[{\"tai\":" TAI_JSON("000003") ",\"cellList\":["
                "{\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"},\"nrCellId\":\"000000010\"}]}]}");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        CHECK(request && request->mbs_service_area);
        ue = make_tai(1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 1 && paging_has(paging, 3));
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
    {   /* an area that names no TAI does not narrow the choice */
        OpenAPI_enable_group_reachability_req_data_t *request = request_from("\"mbsServiceArea\":{}");
        amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

        ue = make_tai(1);
        CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
        CHECK(paging_num(paging) == 3);
        amf_namf_mt_paging_free(paging);
        OpenAPI_enable_group_reachability_req_data_free(request);
    }
}

/*
 * TS 29.518 V19.8.0 clause 6.3.6.2.7: “List of MBS Service Area and related Area Session ID for location dependent content.”
 *
 * TS 23.247 V19.3.0 clause 7.2.5.2: “The paging area needs to be further restricted to be within the MBS service area if received in step 3.”
 */
static void test_4e66f3395c59_paging_area_is_inside_the_areas_of_the_list(void)
{
    ogs_5gs_tai_t ue;
    OpenAPI_enable_group_reachability_req_data_t *request = request_from(
            "\"mbsServiceAreaInfoList\":[{\"areaSessionId\":1,\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("000001") "]}},"
            "{\"areaSessionId\":2,\"mbsServiceArea\":{\"taiList\":[" TAI_JSON("00000A") "]}}]");
    amf_mt_paging_t *paging = amf_namf_mt_paging_create(request, 8);

    CHECK(request && request->mbs_service_area_info_list && request->mbs_service_area_info_list->count == 2);
    /* the service area of a location dependent session is the union of the areas of the list */
    ue = make_tai(3);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
    ue = make_tai(10);
    CHECK(amf_namf_mt_paging_add_ue(paging, &ue));
    CHECK(paging_num(paging) == 2 && paging_has(paging, 1) && paging_has(paging, 10));
    amf_namf_mt_paging_free(paging);
    OpenAPI_enable_group_reachability_req_data_free(request);
}

int main(void)
{
    if (amf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the AMF context\n");
        return 2;
    }

    test_39471c6a373a_paging_area_is_the_registration_areas();
    test_3c701f1a66af_paging_area_is_inside_the_service_area();
    test_4e66f3395c59_paging_area_is_inside_the_areas_of_the_list();

    amf_context_final();
    ogs_sbi_context_final();
    amf_metrics_final();
    ogs_app_terminate();

    printf("amf-mbs-paging-area: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
