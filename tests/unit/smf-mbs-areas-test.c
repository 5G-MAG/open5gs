/*
 * 5G-MAG Reference Tools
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
/* A location dependent MBS session: the N3mb transport of its MBS service areas */
#include "smf-mbs-harness.h"
#include "ogs-ngap.h"

static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n";

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define UPDATE MBS_SESSIONS "/contexts/update"
#define CONTEXTS "/namf-mbs-bc/v1/mbs-contexts"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TAI(tac) "{" PLMN ",\"tac\":\"" tac "\"}"
#define AREA(tais) "{\"taiList\":[" tais "]}"
#define RAN "{" PLMN ",\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"000001\"}}"
#define AMF_ID "00000000-aaaa-41ed-8000-000000000001"
#define SEARCH_RESULT "{\"validityPeriod\":3600,\"nfInstances\":[{\"nfInstanceId\":\"" AMF_ID "\",\"nfType\":\"AMF\"," \
    "\"nfStatus\":\"REGISTERED\",\"ipv4Addresses\":[\"127.0.1.1\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"001\"," \
    "\"guamiList\":[{" PLMN ",\"amfId\":\"020041\"}]},\"nfServiceList\":{\"b\":{\"serviceInstanceId\":\"b\"," \
    "\"serviceName\":\"namf-mbs-bc\",\"versions\":[{\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}]," \
    "\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\",\"ipEndPoints\":[{\"ipv4Address\":\"127.0.1.1\"," \
    "\"port\":7777}]}}}]}"

/* The part of a location dependent MBS session in one of its MBS service areas */
typedef struct part_s {
    char uri[128];
    int area_session_id;
    uint32_t c_teid;            /* that the MB-UPF gave */
} part_t;

static char service_id[8];

/* The first part gets the TMGI that the others are created with */
static void create_part(part_t *part, const char *service_type, const char *area, bool first)
{
    char body[1024], id[160] = "\"tmgiAllocReq\":true";
    cJSON *json = NULL;

    memset(part, 0, sizeof(*part));
    if (!first)
        ogs_snprintf(id, sizeof(id), "\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
                "\"mnc\":\"70\"}}}", service_id);
    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{%s,\"serviceType\":\"%s\",\"locationDependent\":true,"
            "\"mbsServiceArea\":%s,\"mbsServInfo\":{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":"
            "{\"5qi\":9}}}}}}", id, service_type, area);
    receive_request("POST", MBS_SESSIONS, body, NULL);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(part->uri, strstr(answer.location, MBS_SESSIONS), sizeof(part->uri));
    part->c_teid = mb_upf_c_teid;
    json = answer_json();
    ogs_assert(jpath(json, "mbsSession.areaSessionId"));
    part->area_session_id = jpath(json, "mbsSession.areaSessionId")->valueint;
    if (first)
        ogs_cpystrn(service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);
}

static void release_part(part_t *part)
{
    receive_request("DELETE", part->uri, NULL, NULL);
    mb_upf_accept_all();
    forget_sent();
}

static NGAP_UPTransportLayerInformation_t *tunnel_to_asn(uint32_t teid)
{
    NGAP_UPTransportLayerInformation_t *up = CALLOC(1, sizeof(*up));
    ogs_ip_t ip;

    memset(&ip, 0, sizeof(ip));
    ip.ipv4 = 1;
    ip.len = OGS_IPV4_LEN;
    ip.addr = inet_addr("10.20.30.40");
    up->present = NGAP_UPTransportLayerInformation_PR_gTPTunnel;
    up->choice.gTPTunnel = CALLOC(1, sizeof(*up->choice.gTPTunnel));
    ogs_asn_ip_to_BIT_STRING(&ip, &up->choice.gTPTunnel->transportLayerAddress);
    ogs_asn_uint32_to_OCTET_STRING(teid, &up->choice.gTPTunnel->gTP_TEID);
    return up;
}

/* The TACs of the TAI MBS Support List of the node, none without it */
static uint32_t node_tacs[2];
static int num_of_node_tacs;

static void *tai_mbs_support_list(void)
{
    NGAP_ProtocolExtensionContainer_14713P213_t *extensions = CALLOC(1, sizeof(*extensions));
    NGAP_MBS_DistributionSetupRequestTransfer_ExtIEs_t *ie = CALLOC(1, sizeof(*ie));
    NGAP_TAIMBSSupportList_t *list = CALLOC(1, sizeof(*list));
    ogs_5gs_tai_t tai;
    int i;

    ie->id = NGAP_ProtocolIE_ID_id_TAIMBSSupportList;
    ie->criticality = NGAP_Criticality_ignore;
    ie->extensionValue.present = NGAP_MBS_DistributionSetupRequestTransfer_ExtIEs__extensionValue_PR_TAIMBSSupportList;
    ie->extensionValue.choice.TAIMBSSupportList = list;
    ASN_SEQUENCE_ADD(&extensions->list, ie);
    ogs_plmn_id_build(&tai.plmn_id, 1, 1, 2);
    for (i = 0; i < num_of_node_tacs; i++) {
        NGAP_TAIMBSSupportItem_t *item = CALLOC(1, sizeof(*item));

        tai.tac.v = node_tacs[i];
        item->tAI = CALLOC(1, sizeof(*item->tAI));
        ogs_ngap_5gs_tai_to_ASN(&tai, item->tAI);
        ASN_SEQUENCE_ADD(&list->list, item);
    }
    return extensions;
}

/* The Distribution Setup (\p release false) or Release of the node for an area, by unicast transport unless \p teid is 0;
 * returns the status of the answer, 0 while the MB-SMF waits for the MB-UPF */
static int distribution(bool release, int area_session_id, uint32_t teid)
{
    NGAP_MBS_SessionID_t *session_id = CALLOC(1, sizeof(*session_id));
    ogs_pkbuf_t *n2 = NULL;
    ogs_tmgi_t tmgi;
    char body[640];

    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &session_id->tMGI);
    if (release) {
        NGAP_MBS_DistributionReleaseRequestTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        transfer.mBS_SessionID = session_id;
        transfer.mBS_AreaSessionID = CALLOC(1, sizeof(*transfer.mBS_AreaSessionID));
        *transfer.mBS_AreaSessionID = area_session_id;
        transfer.sharedNGU_UnicastTNLInformation = teid ? tunnel_to_asn(teid) : NULL;
        transfer.cause = CALLOC(1, sizeof(*transfer.cause));
        transfer.cause->present = NGAP_Cause_PR_radioNetwork;
        transfer.cause->choice.radioNetwork = NGAP_CauseRadioNetwork_unspecified;
        n2 = ogs_asn_encode(&asn_DEF_NGAP_MBS_DistributionReleaseRequestTransfer, &transfer);
    } else {
        NGAP_MBS_DistributionSetupRequestTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        transfer.mBS_SessionID = session_id;
        transfer.mBS_AreaSessionID = CALLOC(1, sizeof(*transfer.mBS_AreaSessionID));
        *transfer.mBS_AreaSessionID = area_session_id;
        transfer.sharedNGU_UnicastTNLInformation = teid ? tunnel_to_asn(teid) : NULL;
        transfer.iE_Extensions = num_of_node_tacs ? tai_mbs_support_list() : NULL;
        n2 = ogs_asn_encode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer);
    }
    ogs_snprintf(body, sizeof(body), "{\"nfcInstanceId\":\"" AMF_ID "\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":"
            "\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"areaSessionId\":%d,\"ranNodeId\":" RAN
            ",\"n2MbsSmInfo\":{\"ngapIeType\":\"%s\",\"ngapData\":{\"contentId\":\"ngap-sm\"}}}", service_id,
            area_session_id, release ? "MBS_DIS_REL_REQ" : "MBS_DIS_SETUP_REQ");
    return receive_request_n2("POST", UPDATE, body, n2);
}

/* The TEID of the tunnel that the only request to the MB-UPF adds; with \p removes it ends one, and the result is 0 */
static uint32_t only_tunnel_change(bool removes)
{
    ogs_pfcp_tlv_update_far_t *far = NULL;
    const uint8_t *ohc = NULL;

    CHECK(num_of_pfcp_sent == 1);
    if (num_of_pfcp_sent != 1 || pfcp_sent[0].message->h.type != OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE)
        return 0;
    far = &pfcp_sent[0].message->pfcp_session_modification_request.update_far[0];
    CHECK((bool)far->remove_mbs_unicast_parameters[0].presence == removes);
    CHECK((bool)far->add_mbs_unicast_parameters[0].presence == !removes);
    if (removes || !far->add_mbs_unicast_parameters[0].presence)
        return 0;
    ohc = far->add_mbs_unicast_parameters[0].outer_header_creation.data;
    return (uint32_t)ohc[2] << 24 | ohc[3] << 16 | ohc[4] << 8 | ohc[5];
}

static uint64_t seid_of_request(void)
{
    return num_of_pfcp_sent ? pfcp_sent[0].message->h.seid : 0;
}

/* The items of an MBS Service Area, each with one TAI: Area Session IDs in \p id and TACs in \p tac. Returns how many, -1
 * when it is not that of a location dependent session. */
static int service_areas(const NGAP_MBS_ServiceArea_t *area, int *id, uint32_t *tac, int max)
{
    int i;

    if (!area || area->present != NGAP_MBS_ServiceArea_PR_locationdependent)
        return -1;
    for (i = 0; i < area->choice.locationdependent->list.count && i < max; i++) {
        NGAP_MBS_ServiceAreaInformationItem_t *item = area->choice.locationdependent->list.array[i];
        NGAP_MBS_ServiceAreaTAIList_t *tais = item->mBS_ServiceAreaInformation->mBS_ServiceAreaTAIList;
        NGAP_TAI_t *tai = tais && tais->list.count == 1 ? tais->list.array[0] : NULL;

        id[i] = item->mBS_AreaSessionID;
        tac[i] = tai && tai->tAC.size == 3 ? tai->tAC.buf[0] << 16 | tai->tAC.buf[1] << 8 | tai->tAC.buf[2] : 0;
    }
    return area->choice.locationdependent->list.count;
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.3: a node serves an area while it goes on with another one, and leaves one without
 * touching the other. Each area has its own tunnel at the MB-UPF. */
static void test_shared_delivery_of_two_areas(void)
{
    NGAP_MBS_DistributionSetupResponseTransfer_t transfer;
    part_t one, two;
    uint64_t seid_one, seid_two;
    int id[4];
    uint32_t tac[4], teid = 0;

    create_part(&one, "MULTICAST", AREA(TAI("000001")), true);
    create_part(&two, "MULTICAST", AREA(TAI("000002")), false);
    CHECK(one.area_session_id != two.area_session_id);

    CHECK(distribution(false, one.area_session_id, 0x11) == 0);
    CHECK(only_tunnel_change(false) == 0x11);
    seid_one = seid_of_request();
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);

    /* clause 7.2.4.2.1: the areas of the session go to the node */
    CHECK(answer.n2 != NULL);
    if (answer.n2 && ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer),
                answer.n2) == OGS_OK) {
        CHECK(service_areas(transfer.mBS_ServiceArea, id, tac, 4) == 2);
        if (service_areas(transfer.mBS_ServiceArea, id, tac, 4) == 2) {
            CHECK(id[0] == one.area_session_id && tac[0] == 1);
            CHECK(id[1] == two.area_session_id && tac[1] == 2);
        }
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
    }

    /* the new area, with the other one active */
    CHECK(distribution(false, two.area_session_id, 0x12) == 0);
    CHECK(only_tunnel_change(false) == 0x12);
    seid_two = seid_of_request();
    CHECK(seid_one && seid_two && seid_one != seid_two);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);

    /* both are there: the same setup changes nothing at the MB-UPF */
    CHECK(distribution(false, one.area_session_id, 0x11) == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);
    CHECK(distribution(false, two.area_session_id, 0x12) == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);

    /* the node leaves the first one */
    CHECK(distribution(true, one.area_session_id, 0x11) == 0);
    only_tunnel_change(true);
    CHECK(seid_of_request() == seid_one);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(distribution(false, two.area_session_id, 0x12) == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);

    /* by multicast transport, the address and TEID are those of the area */
    CHECK(distribution(false, one.area_session_id, 0) == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);
    if (answer.n2 && ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer),
                answer.n2) == OGS_OK) {
        if (transfer.sharedNGU_MulticastTNLInformation)
            ogs_asn_OCTET_STRING_to_uint32(&transfer.sharedNGU_MulticastTNLInformation->gTP_TEID, &teid);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
    }
    CHECK(teid == one.c_teid && one.c_teid != two.c_teid);

    CHECK(distribution(false, 999, 0x13) == OGS_SBI_HTTP_STATUS_NOT_FOUND);
    release_part(&one);

    /* a part that is gone is not an area of the session any more */
    CHECK(distribution(false, two.area_session_id, 0x12) == OGS_SBI_HTTP_STATUS_OK);
    if (answer.n2 && ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer),
                answer.n2) == OGS_OK) {
        CHECK(service_areas(transfer.mBS_ServiceArea, id, tac, 4) == 1 && id[0] == two.area_session_id);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
    }
    release_part(&two);
}

/* The Area Session IDs of the MBS Service Area of the last answer */
static int areas_of_the_answer(int *id, int max)
{
    NGAP_MBS_DistributionSetupResponseTransfer_t transfer;
    uint32_t tac[4];
    int count = -1;

    ogs_assert(max <= 4);
    if (answer.n2 && ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer),
                answer.n2) == OGS_OK) {
        count = service_areas(transfer.mBS_ServiceArea, id, tac, max);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
    }
    return count;
}

/* TS 23.247 V19.3.0 clause 7.2.4.2.1: “MB-SMF may either provide only the service areas concerning the target RAN node or all service areas associated with the MBS session.” */
static void test_areas_of_the_tais_of_the_node(void)
{
    part_t one, cells, other;
    int id[4];

    create_part(&one, "MULTICAST", AREA(TAI("000001")), true);
    create_part(&cells, "MULTICAST", "{\"ncgiList\":[{\"tai\":" TAI("2") ",\"cellList\":[{" PLMN ",\"nrCellId\":\"000000010\"}]}]}",
            false);
    create_part(&other, "MULTICAST", AREA(TAI("000003")), false);

    /* the unicast tunnel waits for the MB-UPF, and the node may repeat its request with other TAIs */
    node_tacs[0] = 1;
    node_tacs[1] = 2;
    num_of_node_tacs = 2;
    CHECK(distribution(false, one.area_session_id, 0x21) == 0);
    mb_upf_accept_all();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_OK);
    CHECK(areas_of_the_answer(id, 4) == 2 && id[0] == one.area_session_id && id[1] == cells.area_session_id);
    node_tacs[1] = 3;
    CHECK(distribution(false, one.area_session_id, 0x21) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(areas_of_the_answer(id, 4) == 2 && id[0] == one.area_session_id && id[1] == other.area_session_id);

    /* multicast transport; the area that the node asks for goes always */
    num_of_node_tacs = 1;
    CHECK(distribution(false, one.area_session_id, 0) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(areas_of_the_answer(id, 4) == 1 && id[0] == one.area_session_id);
    CHECK(distribution(false, cells.area_session_id, 0) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(areas_of_the_answer(id, 4) == 2 && id[0] == cells.area_session_id && id[1] == one.area_session_id);
    num_of_node_tacs = 0;
    CHECK(distribution(false, one.area_session_id, 0) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(areas_of_the_answer(id, 4) == 3);

    release_part(&one);
    release_part(&cells);
    release_part(&other);
}

/* The Area Session IDs and TEIDs of the MBS Session TNL Information 5GC that goes to the AMF. Returns how many, -1 without a
 * list. */
static int areas_with_transport(const sent_request_t *s, int *id, uint32_t *teid, int max)
{
    NGAP_MBSSessionSetupOrModRequestTransfer_t transfer;
    ogs_pkbuf_t *n2 = sent_n2(s);
    int i, j, count = -1;

    if (!n2)
        return -1;
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer, sizeof(transfer), n2) == OGS_OK) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(transfer.protocolIEs); i++) {
            NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(transfer.protocolIEs, i);
            NGAP_MBS_SessionTNLInfo5GC_t *info = NULL;

            if (ie->id != NGAP_ProtocolIE_ID_id_MBS_SessionTNLInfo5GC)
                continue;
            info = ie->value.choice.MBS_SessionTNLInfo5GC;
            if (info->present != NGAP_MBS_SessionTNLInfo5GC_PR_locationdependent)
                continue;
            count = info->choice.locationdependent->list.count;
            for (j = 0; j < count && j < max; j++) {
                NGAP_MBS_SessionTNLInfo5GCItem_t *item = info->choice.locationdependent->list.array[j];

                id[j] = item->mBS_AreaSessionID;
                ogs_asn_OCTET_STRING_to_uint32(&item->sharedNGU_MulticastTNLInformation->gTP_TEID, &teid[j]);
            }
        }
        ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer);
    }
    ogs_pkbuf_free(n2);
    return count;
}

/* The answer of the node, with a tunnel for each of the two areas that is not 0 */
static ogs_pkbuf_t *response_transfer(const part_t *one, uint32_t teid_one, const part_t *two, uint32_t teid_two)
{
    NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;
    NGAP_MBS_SessionTNLInfoNGRANList_t *list = CALLOC(1, sizeof(*list));
    int i;

    for (i = 0; i < 2; i++) {
        NGAP_MBS_SessionTNLInfoNGRANItem_t *item = NULL;
        uint32_t teid = i ? teid_two : teid_one;

        if (!teid)
            continue;
        item = CALLOC(1, sizeof(*item));
        item->mBS_AreaSessionID = i ? two->area_session_id : one->area_session_id;
        item->sharedNGU_UnicastTNLInformation = tunnel_to_asn(teid);
        ASN_SEQUENCE_ADD(&list->list, item);
    }
    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionTNLInfoNGRAN = CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN));
    transfer.mBS_SessionTNLInfoNGRAN->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationdependent;
    transfer.mBS_SessionTNLInfoNGRAN->choice.locationdependent = list;
    return ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
}

/* The AMF answers its ContextCreate with what the node said */
static void amf_accepts(sent_request_t *request, const char *ref, ogs_pkbuf_t *n2)
{
    char body[640], location[128];

    ogs_snprintf(location, sizeof(location), "http://127.0.1.1:7777" CONTEXTS "/%s", ref);
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}},\"n2MbsSmInfoList\":[{\"ngapIeType\":\"MBS_SES_RSP\",\"ranId\":" RAN ",\"ngapData\":"
            "{\"contentId\":\"ngap-sm\"}}],\"operationStatus\":\"MBS_SESSION_START_COMPLETE\"}", service_id);
    answer_sent_n2(request, OGS_SBI_HTTP_STATUS_CREATED, location, body, n2);
}

static sent_request_t *context_create(void)
{
    sent_request_t *request = find_sent("GET", "/nnrf-disc/v1/nf-instances");

    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, SEARCH_RESULT);
    request = find_sent("POST", CONTEXTS);
    CHECK(request != NULL);
    ogs_assert(request);
    return request;
}

/* TS 38.413 V19.4.0 clause 8.17.2.2: the MBS Session TNL Information 5GC that a node receives replaces the one that it had, so
 * that of an area comes with those of the others; and the node answers with the tunnels of all of them */
static void test_broadcast_in_two_areas(void)
{
    part_t one, two;
    sent_request_t *request = NULL;
    int id[4], i;
    uint32_t teid[4], tunnel[2] = { 0, 0 };

    forget_sent();
    create_part(&one, "BROADCAST", AREA(TAI("000001")), true);
    request = context_create();
    CHECK(areas_with_transport(request, id, teid, 4) == 1 && id[0] == one.area_session_id && teid[0] == one.c_teid);
    amf_accepts(request, "c1", response_transfer(&one, 0x11, NULL, 0));
    CHECK(only_tunnel_change(false) == 0x11);
    mb_upf_accept_all();
    forget_sent();

    create_part(&two, "BROADCAST", AREA(TAI("000002")), false);
    request = context_create();
    CHECK(areas_with_transport(request, id, teid, 4) == 2);
    CHECK(id[0] == two.area_session_id && teid[0] == two.c_teid && id[1] == one.area_session_id && teid[1] == one.c_teid);

    /* the node gives another tunnel for the first area too: each goes to the N4mb session of its area */
    amf_accepts(request, "c2", response_transfer(&one, 0x21, &two, 0x22));
    CHECK(num_of_pfcp_sent == 2);
    for (i = 0; i < num_of_pfcp_sent && i < 2; i++) {
        ogs_pfcp_tlv_update_far_t *far = &pfcp_sent[i].message->pfcp_session_modification_request.update_far[0];
        const uint8_t *ohc = far->add_mbs_unicast_parameters[0].outer_header_creation.data;

        if (far->add_mbs_unicast_parameters[0].presence)
            tunnel[far->remove_mbs_unicast_parameters[0].presence ? 0 : 1] =
                (uint32_t)ohc[2] << 24 | ohc[3] << 16 | ohc[4] << 8 | ohc[5];
    }
    CHECK(tunnel[0] == 0x21 && tunnel[1] == 0x22);
    CHECK(num_of_pfcp_sent < 2 || pfcp_sent[0].message->h.seid != pfcp_sent[1].message->h.seid);
    mb_upf_accept_all();
    forget_sent();

    /* the modification of one of them lists both */
    CHECK(receive_request("PATCH", one.uri, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":"
                AREA(TAI("000001") "," TAI("000003")) "}]", OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    request = find_sent("POST", CONTEXTS "/c1/update");
    CHECK(request && areas_with_transport(request, id, teid, 4) == 2 && id[0] == one.area_session_id &&
            id[1] == two.area_session_id);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    forget_sent();

    /* the second one is released: the modification of the first does not name it */
    receive_request("DELETE", two.uri, NULL, NULL);
    CHECK(find_sent("DELETE", CONTEXTS "/c2") != NULL && find_sent("DELETE", CONTEXTS "/c1") == NULL);
    CHECK(receive_request("PATCH", one.uri, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":"
                AREA(TAI("000001")) "}]", OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    request = find_sent("POST", CONTEXTS "/c1/update");
    CHECK(request && areas_with_transport(request, id, teid, 4) == 1 && id[0] == one.area_session_id);
    mb_upf_accept_all();
    forget_sent();
    release_part(&one);
}

/* TS 23.247 V19.3.0 clause 6.2.3: “MB-SMF needs to further ensure there is no MBS service area overlapping with other MBS service areas that share the same MBS Session ID.” */
static void test_update_to_the_area_of_another_part(void)
{
    part_t one, two;
    cJSON *json = NULL;

    create_part(&one, "MULTICAST", AREA(TAI("000001")), true);
    create_part(&two, "MULTICAST", AREA(TAI("000002")), false);
    CHECK(receive_request("PATCH", one.uri, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":"
                AREA(TAI("000001") "," TAI("000002")) "}]", OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_FORBIDDEN);
    json = answer_json();
    CHECK(json && jpath(json, "cause") && !strcmp(jpath(json, "cause")->valuestring, "OVERLAPPING_MBS_SERVICE_AREA"));
    cJSON_Delete(json);

    /* its own area does not count */
    CHECK(receive_request("PATCH", one.uri, "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":"
                AREA(TAI("000001") "," TAI("000003")) "}]", OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    release_part(&two);
    release_part(&one);
}

#define NID(nid) ",\"nid\":\"" nid "\""
#define SNPN_TAI(tac, nid) "{" PLMN ",\"tac\":\"" tac "\"" NID(nid) "}"
#define CELL(cell, more) "{\"ncgiList\":[{\"tai\":" TAI("000001") ",\"cellList\":[{" PLMN ",\"nrCellId\":\"" cell "\"" more "}]}]}"

/* TS 29.571 V19.8.0 clause 5.4.2: “Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F" and shall represent 4 bits.” */
static void test_the_same_area_in_other_letters(void)
{
    static const struct { const char *area, *same, *other; } areas[] = {
        { CELL("00000abcd", ""), CELL("00000ABCD", ""), CELL("00000ABCE", "") },
        { CELL("00000abcd", NID("0000000000a")), CELL("00000abcd", NID("0000000000A")), CELL("00000abcd", NID("0000000000B")) },
        { AREA(SNPN_TAI("000001", "0000000000a")), AREA(SNPN_TAI("000001", "0000000000A")),
            AREA(SNPN_TAI("000001", "0000000000B")) },
    };
    part_t one, two;
    char patch[512];
    unsigned int i;

    for (i = 0; i < OGS_ARRAY_SIZE(areas); i++) {
        create_part(&one, "MULTICAST", areas[i].area, true);
        create_part(&two, "MULTICAST", AREA(TAI("000002")), false);
        ogs_snprintf(patch, sizeof(patch), "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":%s}]", areas[i].same);
        CHECK(receive_request("PATCH", two.uri, patch, OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_FORBIDDEN);
        ogs_snprintf(patch, sizeof(patch), "[{\"op\":\"replace\",\"path\":\"/mbsServiceArea\",\"value\":%s}]", areas[i].other);
        CHECK(receive_request("PATCH", two.uri, patch, OGS_SBI_CONTENT_PATCH_TYPE) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
        release_part(&two);
        release_part(&one);
    }
}

/* TS 23.247 V19.3.0 clause 6.2.3: “MB-SMF allocates Area Session ID for each MBS services area which is unique within the MBS session.”
 * They are of the range of this MB-SMF, and there may be none left. */
static void test_range_of_area_session_ids(void)
{
    static const char *not_a_range[][2] = {
        { NULL, NULL }, { "1", NULL }, { NULL, "2" }, { "2", "1" }, { "0", "65536" }, { "-1", "2" }, { "1", "2x" }, { "", "2" },
        { "1", "99999999999999999999" }
    };
    part_t one, two, three;
    char body[512];
    unsigned int i;
    cJSON *problem = NULL;

    CHECK(smf_mbs_area_session_id_range_configure("500", "501"));
    for (i = 0; i < OGS_ARRAY_SIZE(not_a_range); i++)
        CHECK(!smf_mbs_area_session_id_range_configure(not_a_range[i][0], not_a_range[i][1]));

    create_part(&one, "BROADCAST", AREA(TAI("1")), true);
    create_part(&two, "BROADCAST", AREA(TAI("2")), false);
    CHECK(one.area_session_id == 500 && two.area_session_id == 501);

    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":"
            "{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"serviceType\":\"BROADCAST\",\"locationDependent\":true,"
            "\"mbsServiceArea\":" AREA(TAI("3")) "}}", service_id);
    CHECK(receive_request("POST", MBS_SESSIONS, body, NULL) == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    problem = answer_json();
    CHECK(jstr_is(problem, "cause", "INSUFFICIENT_RESOURCES"));
    cJSON_Delete(problem);

    /* the one that is released is free again */
    release_part(&one);
    create_part(&three, "BROADCAST", AREA(TAI("3")), false);
    CHECK(three.area_session_id == 500);

    release_part(&two);
    release_part(&three);
    CHECK(smf_mbs_area_session_id_range_configure("1", "65535"));
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_shared_delivery_of_two_areas();
    test_areas_of_the_tais_of_the_node();
    test_broadcast_in_two_areas();
    test_update_to_the_area_of_another_part();
    test_the_same_area_in_other_letters();
    test_range_of_area_session_ids();

    printf("smf-mbs-areas: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
