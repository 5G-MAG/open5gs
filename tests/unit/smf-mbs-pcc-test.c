/*
 * Unit tests of the QoS parameters that the MB-SMF gives the MB-UPF and the NG-RAN for the MBS QoS flows (src/smf/context.c,
 * n4mb-build.c): the bit rates that leave the MBS service information. Functions that take their input as arguments:
 * neither a peer nor a running SMF is needed.
 *
 * This file is self-contained (its own main): it runs on its own with `meson test smf-mbs-pcc`.
 */

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-pfcp.h"
#include "ogs-gtp.h"
#include "ogs-sbi.h"
#include "context.h"
#include "n4mb-build.h"
#include "smf-sm.h"
#include "sbi-path.h"
#include "pfcp-path.h"
#include "n4mb-handler.h"
#include "n4mb-handler.h"
#include "ngap-build.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "nmbsmf-handler.h"
#include "mbs-update.h"
#include "mbs-subsc.h"
#include "mbs-n3mb.h"
#include "mbs-restore.h"
#include "mbs-charging.h"
#include "mbs-pcf.h"
#include "mbs-chf.h"
#include "asn_internal.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

#define CHECK_STR(expected, actual) do { \
    const char *a_ = (actual); \
    checks++; \
    if (!a_ || strcmp((expected), a_) != 0) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: expected [%s] got [%s]\n", \
                __FILE__, __LINE__, (expected), a_ ? a_ : "(null)"); \
    } \
} while (0)

/* A configuration that gives the SMF context what the MBS functions read: two tracking areas of two
 * PLMNs (the first listed is 001/01), one slice. No socket is opened. */
static const char *test_config =
    "logger:\n"
    "  level: error\n"
    "global:\n"
    "  max:\n"
    "    ue: 1024\n"
    "smf:\n"
    "  sbi:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "        port: 7777\n"
    "  pfcp:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "    client:\n"
    "      upf:\n"
    "        - address: 127.0.0.7\n"
    "  gtpc:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  gtpu:\n"
    "    server:\n"
    "      - address: 127.0.0.4\n"
    "  session:\n"
    "    - subnet: 10.45.0.0/16\n"
    "      gateway: 10.45.0.1\n"
    "  dns:\n"
    "    - 8.8.8.8\n"
    "  mbsAcceptForeignTmgi: true\n"
    "  mbsFsaIds:\n"
    "    - 00A001\n"
    "    - 00a002\n"
    "  info:\n"
    "    - s_nssai:\n"
    "        - sst: 1\n"
    "          sd: 1\n"
    "          dnn:\n"
    "            - internet\n"
    "      tai:\n"
    "        - plmn_id:\n"
    "            mcc: 001\n"
    "            mnc: 01\n"
    "          tac: 1\n"
    "        - plmn_id:\n"
    "            mcc: 002\n"
    "            mnc: 02\n"
    "          tac: 2\n";

static int smf_context_setup(void)
{
    char dir[] = "/tmp/smf-mbs-test-XXXXXX";
    char path[64];
    FILE *fp;
    const char *argv[] = { "smf-mbs", "-c", path, NULL };

    if (!mkdtemp(dir)) return OGS_ERROR;
    snprintf(path, sizeof(path), "%s/smf.yaml", dir);
    fp = fopen(path, "w");
    if (!fp) return OGS_ERROR;
    fputs(test_config, fp);
    fclose(fp);

    if (ogs_app_initialize(NULL, path, argv) != OGS_OK) return OGS_ERROR;
    unlink(path);
    rmdir(dir);

    if (ogs_app_parse_local_conf("smf") != OGS_OK) return OGS_ERROR;
    ogs_gtp_context_init(ogs_app()->pool.nf * OGS_MAX_NUM_OF_GTPU_RESOURCE);
    ogs_pfcp_context_init();
    ogs_sbi_context_init(OpenAPI_nf_type_SMF);
    smf_context_init();
    if (ogs_gtp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_pfcp_context_parse_config("smf", "upf") != OGS_OK) return OGS_ERROR;
    if (ogs_sbi_context_parse_config("smf", "nrf", "scp") != OGS_OK) return OGS_ERROR;
    if (smf_context_parse_config() != OGS_OK) return OGS_ERROR;

    /* the local PFCP address is learned when the socket is opened; here it is taken from the configuration */
    {
        ogs_socknode_t *node = ogs_list_first(&ogs_pfcp_self()->pfcp_list);
        if (!node) return OGS_ERROR;
        ogs_pfcp_self()->pfcp_addr = node->addr;
    }
    return OGS_OK;
}

static OpenAPI_patch_item_t *patch_item(OpenAPI_patch_operation_e op, const char *path, const char *from,
        const char *value_json)
{
    cJSON *value = value_json ? cJSON_Parse(value_json) : NULL;
    OpenAPI_any_type_t *any = value ? OpenAPI_any_type_create(value) : NULL;

    if (value) cJSON_Delete(value);
    return OpenAPI_patch_item_create(op, ogs_strdup(path), from ? ogs_strdup(from) : NULL, false, any);
}

static void free_patch_items(OpenAPI_list_t *items)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
}

static const char *const area_1_text =
    "{\"taiList\":[{\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"},\"tac\":\"1\"}]}";

/* A session as the Create handler leaves it: flows from the service information, QFIs in order, user plane
 * rules, the documents as sent. */
static smf_mbs_sess_t *make_session(const char *serv_info, const char *area)
{
    char *expiration = smf_tmgi_gen_expiration_time(60);
    ogs_tmgi_t *tmgi = smf_tmgi_allocate(expiration);
    smf_mbs_sess_t *mbs_sess;
    OpenAPI_mbs_service_info_t *info = NULL;
    smf_mbs_qos_flow_t *flow;
    uint8_t qfi = 1;

    ogs_free(expiration);
    if (!tmgi) return NULL;
    mbs_sess = smf_mbs_sess_create(tmgi, true, NULL, "BROADCAST", NULL, NULL, false, NULL);
    if (!mbs_sess) return NULL;
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    {
        ogs_pfcp_node_t *node = NULL;
    }
    if (serv_info) {
        cJSON *json = cJSON_Parse(serv_info);
        info = OpenAPI_mbs_service_info_parseFromJSON(json);
        cJSON_Delete(json);
    }
    smf_mbs_qos_flows_from_service_info(info, &mbs_sess->mbs_qos_flow_list);
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        flow->qfi = qfi++;
    mbs_sess->mbs_serv_info_json = smf_mbs_service_info_to_json(info);
    if (info) OpenAPI_mbs_service_info_free(info);
    if (area) {
        cJSON *json = cJSON_Parse(area);
        OpenAPI_mbs_service_area_t *api_area = OpenAPI_mbs_service_area_parseFromJSON(json);
        cJSON_Delete(json);
        smf_mbs_service_area_from_openapi(api_area, &mbs_sess->mbs_service_area);
        mbs_sess->mbs_service_area_json = smf_mbs_service_area_to_json(api_area);
        OpenAPI_mbs_service_area_free(api_area);
    }
    smf_mbs_sess_create_mbs_data_forwarding(mbs_sess);
    /* the session is held by the MB-UPF, which knows its flows: a change of them goes in a Session Modification Request */
    mbs_sess->upf_n4mb_seid = 1;
    return mbs_sess;
}

static smf_mbs_qos_flow_t *flow_of(smf_mbs_sess_t *mbs_sess, const char *key)
{
    smf_mbs_qos_flow_t *flow;

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        if (flow->med_comp_num && strcmp(flow->med_comp_num, key) == 0)
            return flow;
    return NULL;
}

static smf_mbs_update_result_e update_with(smf_mbs_sess_t *mbs_sess, smf_mbs_update_t *update, const char **detail,
        OpenAPI_patch_operation_e op, const char *path, const char *value_json)
{
    OpenAPI_list_t *items = OpenAPI_list_create();
    smf_mbs_update_result_e result;

    OpenAPI_list_add(items, patch_item(op, path, NULL, value_json));
    result = smf_mbs_sess_update(mbs_sess, items, update, detail);
    free_patch_items(items);
    return result;
}

/* Parses the N4mb Session Modification Request built for the change of the flows of mbs_sess. */
static ogs_pfcp_message_t *build_and_parse_modification_of(smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod)
{
    static ogs_pfcp_message_t *message;
    static ogs_pkbuf_t *pkbuf;
    ogs_pfcp_header_t h;

    if (message) { ogs_pfcp_message_free(message); message = NULL; }
    if (pkbuf) { ogs_pkbuf_free(pkbuf); pkbuf = NULL; }

    pkbuf = smf_n4mb_build_session_modification_request(mbs_sess, mod);
    if (!pkbuf) return NULL;
    memset(&h, 0, sizeof(h));
    h.version = 1;
    h.seid_presence = 1;
    h.type = OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE;
    h.length = htobe16(pkbuf->len + OGS_PFCP_HEADER_LEN - 4);
    ogs_pkbuf_push(pkbuf, OGS_PFCP_HEADER_LEN);
    memcpy(pkbuf->data, &h, OGS_PFCP_HEADER_LEN);
    message = ogs_pfcp_parse_msg(pkbuf);
    return message;
}

static ogs_pfcp_message_t *build_and_parse_modification(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *flows)
{
    smf_n4mb_modification_t mod;

    memset(&mod, 0, sizeof(mod));
    mod.flows = flows;
    return build_and_parse_modification_of(mbs_sess, &mod);
}

/* --- the MBS Policy Decision as JSON text, and its installation --- */

/* The Maximum Bitrate and Guaranteed Bitrate IEs of the Update QER of the QER qer_id in the N4mb Session Modification Request
 * of the flow change: 1 when the QER has an Update QER, with the length of each IE (-1 when it is not there). */
static int update_qer_rates(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *change, uint32_t qer_id, int *mbr_len,
        int *gbr_len)
{
    ogs_pfcp_message_t *msg = build_and_parse_modification(mbs_sess, change);
    ogs_pfcp_session_modification_request_t *req;
    int i;

    if (!msg)
        return 0;
    req = &msg->pfcp_session_modification_request;
    for (i = 0; i < OGS_MAX_NUM_OF_QER && req->update_qer[i].presence; i++) {
        if (req->update_qer[i].qer_id.u32 != qer_id)
            continue;
        *mbr_len = req->update_qer[i].maximum_bitrate.presence ? (int)req->update_qer[i].maximum_bitrate.len : -1;
        *gbr_len = req->update_qer[i].guaranteed_bitrate.presence ? (int)req->update_qer[i].guaranteed_bitrate.len : -1;
        return 1;
    }
    return 0;
}

/* Cases 749facc3dbd3 and 5f87373b3f91: a rate that the update of the MBS service information takes away is taken from the
 * QER of the MB-UPF with an IE of null length; the rate that stays keeps its value in the Update QER.
 * TS 29.244 V19.6.0 clause 5.6.3: “updating the Rule including the IEs to be removed with a null length” */
static void test_749facc3dbd3_5f87373b3f91_a_removed_rate_is_removed_with_a_null_length(void)
{
    static const char *const gbr_and_non_gbr =
        "{\"mbsSessionAmbr\":\"1 Mbps\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":4,"
        "\"guarBitRate\":\"2 Mbps\",\"maxBitRate\":\"4.5 Mbps\"}},"
        "\"2\":{\"mbsMedCompNum\":2,\"mbsQoSReq\":{\"5qi\":9}}}}";
    smf_mbs_sess_t *mbs_sess = make_session(gbr_and_non_gbr, area_1_text);
    smf_mbs_update_t update;
    const char *detail = NULL;
    ogs_pfcp_pdr_t *gbr_pdr, *non_gbr_pdr;      /* the rules stay with a flow that stays; the flow structures do not */
    int mbr_len = 0, gbr_len = 0;

    CHECK(mbs_sess != NULL);
    if (!mbs_sess) return;
    CHECK(flow_of(mbs_sess, "1") && flow_of(mbs_sess, "1")->pdr && flow_of(mbs_sess, "1")->pdr->qer);
    CHECK(flow_of(mbs_sess, "2") && flow_of(mbs_sess, "2")->pdr && flow_of(mbs_sess, "2")->pdr->qer);
    if (!flow_of(mbs_sess, "1") || !flow_of(mbs_sess, "2")) { smf_mbs_sess_release(mbs_sess); return; }
    gbr_pdr = flow_of(mbs_sess, "1")->pdr;
    non_gbr_pdr = flow_of(mbs_sess, "2")->pdr;
    CHECK(gbr_pdr->qer->mbr.downlink == 4500000 && gbr_pdr->qer->gbr.downlink == 2000000);
    CHECK(non_gbr_pdr->qer->mbr.downlink == 1000000);

    /* the Session-AMBR goes: the Maximum Bitrate of the QER of the non-GBR flow is taken away, and nothing else */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation__remove, "/mbsServInfo/mbsSessionAmbr", NULL) ==
            SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 1 && update.flow_change.updated[0] == non_gbr_pdr);
    CHECK(update.flow_change.updated_mbr_removed[0] && !update.flow_change.updated_gbr_removed[0]);
    CHECK(non_gbr_pdr->qer->mbr.downlink == 0);
    CHECK(update_qer_rates(mbs_sess, &update.flow_change, non_gbr_pdr->qer->id, &mbr_len, &gbr_len));
    CHECK(mbr_len == 0);        /* the IE is there, with no value */
    CHECK(gbr_len == -1);

    /* the GBR flow becomes a non-GBR one: both of its rates go, the Maximum Bitrate and the Guaranteed Bitrate */
    CHECK(update_with(mbs_sess, &update, &detail, OpenAPI_patch_operation_replace,
            "/mbsServInfo/mbsMediaComps/1/mbsQoSReq", "{\"5qi\":8}") == SMF_MBS_UPDATE_OK);
    CHECK(update.flow_change.num_updated == 1 && update.flow_change.updated[0] == gbr_pdr);
    CHECK(update.flow_change.updated_mbr_removed[0] && update.flow_change.updated_gbr_removed[0]);
    CHECK(update_qer_rates(mbs_sess, &update.flow_change, gbr_pdr->qer->id, &mbr_len, &gbr_len));
    CHECK(mbr_len == 0 && gbr_len == 0);
    smf_mbs_sess_release(mbs_sess);
}

int main(void)
{
    /* ogs_app_initialize() initialises the core library itself */
    if (smf_context_setup() != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_749facc3dbd3_5f87373b3f91_a_removed_rate_is_removed_with_a_null_length();

    printf("smf-mbs-pcc: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
