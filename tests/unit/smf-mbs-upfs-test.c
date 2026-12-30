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


#include "smf-mbs-harness.h"
#include "ogs-ngap.h"
#include "n4mb-handler.h"
#include "mbs-chf.h"
#include "mbs-pcf.h"
#include "mbs-removal.h"
#include "mbs-restore.h"
#include "mbs-upf-group.h"

/* An MBS session that several of them serve together, by TS 29.571 V19.8.0 clause 5.9.4.6: “the MB-SMF needs to find other
 * MB-UPF(s) to cover the whole MBS service area for the MBS session” */

#define CONFIG_TAI(tac) "        - plmn_id:\n            mcc: 001\n            mnc: 01\n          tac: \"" tac "\"\n"

/* .7: TAC 1; .8: TAC 2 and 3; .9: TAC 3 and 4; .10: TAC 2; .11 is not an MB-UPF. .10 serves TAC 6 to 11 too, .7 those from 7 to 10,
 * .8 those from 6 to 8 and .9 those from 9 to 11. None serves TAC 5. */
static const char *test_config =
    "logger:\n  level: fatal\n"
    "global:\n  max:\n    ue: 16\n    mbs:\n      mbs_sessions: 8\n"
    "smf:\n"
    "  sbi:\n    server:\n      - address: 127.0.0.4\n        port: 7777\n"
    "    client:\n      nrf:\n        - uri: http://127.0.0.10:7777\n"
    "  pfcp:\n    server:\n      - address: 127.0.0.4\n    client:\n      upf:\n        - address: 127.0.0.7\n"
    "        - address: 127.0.0.8\n        - address: 127.0.0.9\n        - address: 127.0.0.10\n        - address: 127.0.0.11\n"
    "  gtpc:\n    server:\n      - address: 127.0.0.4\n"
    "  gtpu:\n    server:\n      - address: 127.0.0.4\n"
    "  session:\n    - subnet: 10.45.0.0/16\n      gateway: 10.45.0.1\n"
    "  dns:\n    - 8.8.8.8\n"
    "  serving:\n    - plmn_id:\n        mcc: 999\n        mnc: 70\n"
    "  info:\n    - s_nssai:\n        - sst: 1\n          dnn:\n            - internet\n"
    "  mbsCharging:\n    enabled: true\n    volumeThreshold: 1000000\n    period: 3600\n"
    "  mbsInactivityTime: 30\n"
    "  mbUpf:\n"
    "    - address: 127.0.0.7\n      taiList:\n" CONFIG_TAI("000001") CONFIG_TAI("000007") CONFIG_TAI("000008")
        CONFIG_TAI("000009") CONFIG_TAI("00000A")
    "    - address: 127.0.0.8\n      taiList:\n" CONFIG_TAI("000002") CONFIG_TAI("000003") CONFIG_TAI("000006")
        CONFIG_TAI("000007") CONFIG_TAI("000008")
    "    - address: 127.0.0.9\n      taiList:\n" CONFIG_TAI("000003") CONFIG_TAI("000004") CONFIG_TAI("000009")
        CONFIG_TAI("00000A") CONFIG_TAI("00000B")
    "    - address: 127.0.0.10\n      taiList:\n" CONFIG_TAI("000002") CONFIG_TAI("000006") CONFIG_TAI("000007")
        CONFIG_TAI("000008") CONFIG_TAI("000009") CONFIG_TAI("00000A") CONFIG_TAI("00000B");

#define MBS_SESSIONS "/nmbsmf-mbssession/v1/mbs-sessions"
#define UPDATE MBS_SESSIONS "/contexts/update"
#define DISCOVERY "/nnrf-disc/v1/nf-instances"
#define CONTEXTS "/namf-mbs-bc/v1/mbs-contexts"
#define TRANSFER "/namf-mbs-comm/v1/n2-messages/transfer"

#define PLMN "\"plmnId\":{\"mcc\":\"001\",\"mnc\":\"01\"}"
#define TAI(tac) "{" PLMN ",\"tac\":\"00000" tac "\"}"
#define AREA(tais) ",\"mbsServiceArea\":{\"taiList\":[" tais "]}"
#define INGRESS ",\"ingressTunAddrReq\":true"

/* The AMF number n has the address 127.0.1.n */
#define AMF_ID(n) "00000000-aaaa-41ed-8000-00000000000" n
#define SERVICE_WITH(name, n, more) "\"" name "\":{\"serviceInstanceId\":\"" name "\",\"serviceName\":\"" name "\"" more ",\"versions\":[{" \
    "\"apiVersionInUri\":\"v1\",\"apiFullVersion\":\"1.0.0\"}],\"scheme\":\"http\",\"nfServiceStatus\":\"REGISTERED\"," \
    "\"ipEndPoints\":[{\"ipv4Address\":\"127.0.1." n "\",\"port\":7777}]}"
#define SERVICE(name, n) SERVICE_WITH(name, n, "")
#define AMF_PROFILE(n, tais, more) "\"nfInstanceId\":\"" AMF_ID(n) "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.1." n "\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"00" n "\",\"guamiList\":[{" \
    PLMN ",\"amfId\":\"02004" n "\"}],\"taiList\":[" tais "]},\"nfServiceList\":{" SERVICE_WITH("namf-mbs-bc", n, more) "," \
    SERVICE("namf-mbs-comm", n) "}"
#define AMF_WITH(n, tais, more) "{" AMF_PROFILE(n, tais, more) "}"
#define AMF(n, tais) AMF_WITH(n, tais, "")
#define SEARCH_RESULT(amfs) "{\"validityPeriod\":3600,\"nfInstances\":[" amfs "]}"
#define AMF_1 AMF("1", TAI("1"))
#define AMF_2 AMF("2", TAI("2") "," TAI("3"))
#define RAN(id) "{" PLMN ",\"gNbId\":{\"bitLength\":24,\"gNBValue\":\"" id "\"}}"

static char session_uri[128], service_id[8];
static uint32_t c_teid[11];     /* by the last octet of the address of the MB-UPF */
static uint64_t seid[11];       /* that the MB-SMF gave */

/* === The MB-UPFs === */

static int upf_of(const pfcp_request_t *r)
{
    return be32toh(r->node->config_addr->sin.sin_addr.s_addr) & 0xff;
}

static ogs_pfcp_node_t *node_of(int upf)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if ((int)(be32toh(node->config_addr->sin.sin_addr.s_addr) & 0xff) == upf)
            return node;
    return NULL;
}

/* The request to the MB-UPF \p upf that is not answered yet, NULL for none */
static pfcp_request_t *request_to(int upf, int type)
{
    int i;

    for (i = 0; i < num_of_pfcp_sent; i++)
        if (!pfcp_sent[i].answered && upf_of(&pfcp_sent[i]) == upf && pfcp_sent[i].message->h.type == type)
            return &pfcp_sent[i];
    return NULL;
}
#define ESTABLISHMENT(upf) request_to(upf, OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE)
#define MODIFICATION(upf) request_to(upf, OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE)
#define DELETION(upf) request_to(upf, OGS_PFCP_SESSION_DELETION_REQUEST_TYPE)

static void upf_answers(pfcp_request_t *r, uint8_t cause)
{
    CHECK(r != NULL);
    if (!r)
        return;
    if (r->message->h.type == OGS_PFCP_SESSION_ESTABLISHMENT_REQUEST_TYPE) {
        ogs_pfcp_f_seid_t f_seid;

        memcpy(&f_seid, r->message->pfcp_session_establishment_request.cp_f_seid.data, 9);
        seid[upf_of(r)] = be64toh(f_seid.seid);
        c_teid[upf_of(r)] = mb_upf_c_teid + 1;
    }
    mb_upf_answer(r, cause);
}
#define ACCEPTS(r) upf_answers(r, OGS_PFCP_CAUSE_REQUEST_ACCEPTED)

/* The Apply Action of the first FAR of the request, 0 when it has none */
static uint16_t apply_action(const pfcp_request_t *r)
{
    ogs_pfcp_tlv_update_far_t *far = r ? &r->message->pfcp_session_modification_request.update_far[0] : NULL;

    return far && far->presence && far->apply_action.presence ? far->apply_action.u16 : 0;
}

/* The TEID of the DL tunnel that the request adds, 0 for none */
static uint32_t added_teid(const pfcp_request_t *r)
{
    ogs_pfcp_tlv_update_far_t *far = r ? &r->message->pfcp_session_modification_request.update_far[0] : NULL;
    const uint8_t *ohc = NULL;

    if (!far || !far->presence || !far->add_mbs_unicast_parameters[0].presence)
        return 0;
    ohc = far->add_mbs_unicast_parameters[0].outer_header_creation.data;
    return (uint32_t)ohc[2] << 24 | ohc[3] << 16 | ohc[4] << 8 | ohc[5];
}

static void mb_upf_accepts_all(void)
{
    int i;

    for (i = 0; i < num_of_pfcp_sent; i++)
        if (!pfcp_sent[i].answered)
            ACCEPTS(&pfcp_sent[i]);
    forget_pfcp_sent();
}

/* === The MBS session === */

static void request_session(const char *service_type, const char *rest)
{
    char body[1024];

    session_uri[0] = 0;
    answer.status = 0;
    ogs_snprintf(body, sizeof(body), "{\"mbsSession\":{\"serviceType\":\"%s\",\"tmgiAllocReq\":true,\"mbsServInfo\":{"
            "\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}}}}%s}}", service_type, rest);
    receive_request("POST", MBS_SESSIONS, body, NULL);
}

static void take_created(void)
{
    cJSON *json = NULL;

    CHECK(answer.status == OGS_SBI_HTTP_STATUS_CREATED && answer.location);
    ogs_assert(answer.location);
    ogs_cpystrn(session_uri, strstr(answer.location, MBS_SESSIONS), sizeof(session_uri));
    json = answer_json();
    ogs_cpystrn(service_id, jpath(json, "mbsSession.mbsSessionId.tmgi.mbsServiceId")->valuestring, sizeof(service_id));
    cJSON_Delete(json);
}

static void create_session(const char *service_type, const char *rest)
{
    request_session(service_type, rest);
    mb_upf_accepts_all();
    take_created();
}

#define PATCH(path, value) receive_request("PATCH", session_uri, "[{\"op\":\"replace\",\"path\":\"" path "\",\"value\":" value \
        "}]", OGS_SBI_CONTENT_PATCH_TYPE)

static void release_session(void)
{
    receive_request("DELETE", session_uri, NULL, NULL);
    mb_upf_accepts_all();
    CHECK(smf_mbs_sess_find_by_mbs_session_ref(strrchr(session_uri, '/') + 1) == NULL);
    forget_sent();
}

static bool is_refused(const char *cause)
{
    cJSON *json = answer_json();
    bool refused = answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && jstr_is(json, "cause", cause);

    cJSON_Delete(json);
    return refused;
}

static int num_of_sessions(void)
{
    return ogs_list_count(&smf_self()->smf_mbs_sess_list);
}

/* The ingress tunnel address number \p i of the MBS session, as the last octet of its address */
static int ingress_of(const char *path, int i)
{
    cJSON *json = answer_json(), *address = NULL;
    char item[96];
    int upf = 0;

    ogs_snprintf(item, sizeof(item), "%s.%d.ipv4Addr", path, i);
    address = jpath(json, item);
    if (cJSON_IsString(address)) {
        upf = atoi(strrchr(address->valuestring, '.') + 1);
        ogs_snprintf(item, sizeof(item), "%s.%d.portNumber", path, i);
        CHECK(jnum_is(json, item, MB_UPF_INGRESS_PORT));
    }
    cJSON_Delete(json);
    return upf;
}

/* TS 29.571 V19.8.0 clause 5.9.4.6: “multiple ingress addresses of all MB-UPFs need to be allocated for an MBS
 * session” */
static void test_create_and_release(void)
{
    request_session("BROADCAST", INGRESS AREA(TAI("1") "," TAI("2") "," TAI("3")));
    CHECK(num_of_pfcp_sent == 2 && ESTABLISHMENT(7) && ESTABLISHMENT(8));
    ACCEPTS(ESTABLISHMENT(8));
    CHECK(answer.status == 0);      /* the other one has not given its address */
    ACCEPTS(ESTABLISHMENT(7));
    take_created();
    CHECK(ingress_of("mbsSession.ingressTunAddr", 0) + ingress_of("mbsSession.ingressTunAddr", 1) == 7 + 8);
    CHECK(ingress_of("mbsSession.ingressTunAddr", 0) != ingress_of("mbsSession.ingressTunAddr", 1));
    CHECK(ingress_of("mbsSession.ingressTunAddr", 2) == 0);
    CHECK(seid[7] != seid[8]);
    forget_pfcp_sent();

    receive_request("DELETE", session_uri, NULL, NULL);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && num_of_pfcp_sent == 2 && DELETION(7) && DELETION(8));
    ACCEPTS(DELETION(7));
    CHECK(num_of_sessions() == 1);
    ACCEPTS(DELETION(8));
    CHECK(num_of_sessions() == 0);
    forget_pfcp_sent();

    /* one MB-UPF is enough for the area; three are needed */
    request_session("MULTICAST", AREA(TAI("2") "," TAI("3")));
    CHECK(num_of_pfcp_sent == 1 && ESTABLISHMENT(8));
    mb_upf_accepts_all();
    take_created();
    release_session();
    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("4")));
    CHECK(smf_mbs_upf_find_by_seid(seid[7]) && smf_mbs_upf_find_by_seid(seid[9]));
    release_session();

    /* no MB-UPF serves a part of it */
    request_session("MULTICAST", AREA(TAI("1") "," TAI("5")));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && num_of_pfcp_sent == 0 && num_of_sessions() == 0);
    forget_sent();
}

/* Nothing is left half done when an MB-UPF does not take the MBS session */
static void test_refused_create(void)
{
    /* the refusal comes last */
    request_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    ACCEPTS(ESTABLISHMENT(7));
    CHECK(answer.status == 0);
    upf_answers(ESTABLISHMENT(8), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && DELETION(7));
    CHECK(num_of_sessions() == 1);
    ACCEPTS(DELETION(7));
    CHECK(num_of_sessions() == 0);
    forget_pfcp_sent();

    /* it comes first: the other MB-UPF accepts a session that is not wanted any more */
    request_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    upf_answers(ESTABLISHMENT(8), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && !DELETION(7) && num_of_sessions() == 1);
    answer.status = 0;
    ACCEPTS(ESTABLISHMENT(7));
    CHECK(answer.status == 0 && DELETION(7));
    ACCEPTS(DELETION(7));
    CHECK(num_of_sessions() == 0 && !find_sent("GET", DISCOVERY));
    forget_pfcp_sent();

    /* both refuse */
    request_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    upf_answers(ESTABLISHMENT(8), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    upf_answers(ESTABLISHMENT(7), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    CHECK(num_of_sessions() == 0);
    forget_pfcp_sent();
    forget_sent();
}

/* === The AMFs === */

static void amfs_found(const char *service, const char *search_result)
{
    sent_request_t *request = find_sent("GET", DISCOVERY);

    CHECK(request && strstr(request->uri, "target-nf-type=AMF") && strstr(request->uri, service));
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, search_result);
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

/* The request that the AMF got about its context, NULL for none */
static sent_request_t *request_to_amf(const char *method, const char *n, const char *rest)
{
    char uri[128];

    ogs_snprintf(uri, sizeof(uri), "127.0.1.%s:7777%s", n, rest);
    return find_sent(method, uri);
}

/* The AMF accepts the ContextCreate; with \p teid one of its NG-RAN nodes, \p ran, has a unicast tunnel */
static void amf_accepts(const char *n, const char *ran, uint32_t teid)
{
    sent_request_t *request = request_to_amf("POST", n, CONTEXTS);
    char body[640], location[128], info[320] = "";
    ogs_pkbuf_t *n2 = NULL;

    CHECK(request != NULL);
    if (!request)
        return;
    if (teid) {
        NGAP_MBSSessionSetupOrModResponseTransfer_t transfer;

        memset(&transfer, 0, sizeof(transfer));
        transfer.mBS_SessionTNLInfoNGRAN = CALLOC(1, sizeof(*transfer.mBS_SessionTNLInfoNGRAN));
        transfer.mBS_SessionTNLInfoNGRAN->present = NGAP_MBS_SessionTNLInfoNGRAN_PR_locationindependent;
        transfer.mBS_SessionTNLInfoNGRAN->choice.locationindependent = tunnel_to_asn(teid);
        n2 = ogs_asn_encode(&asn_DEF_NGAP_MBSSessionSetupOrModResponseTransfer, &transfer);
        ogs_snprintf(info, sizeof(info), ",\"n2MbsSmInfoList\":[{\"ngapIeType\":\"MBS_SES_RSP\",\"ranId\":%s,"
                "\"ngapData\":{\"contentId\":\"ngap-sm\"}}]", ran);
    }
    ogs_snprintf(location, sizeof(location), "http://127.0.1.%s:7777" CONTEXTS "/%s%s", n, n, n);
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}}%s}", service_id, info);
    answer_sent_n2(request, OGS_SBI_HTTP_STATUS_CREATED, location, body, n2);
}

/* The TEID of the N3mb multicast transport that the N2 information of the broadcast session gives, 0 for none */
static uint32_t c_teid_of_transfer(const sent_request_t *s)
{
    NGAP_MBSSessionSetupOrModRequestTransfer_t transfer;
    ogs_pkbuf_t *n2 = s ? sent_n2(s) : NULL;
    uint32_t teid = 0;
    int i;

    if (!n2)
        return 0;
    if (ogs_asn_decode(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer, sizeof(transfer), n2) == OGS_OK) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(transfer.protocolIEs); i++) {
            NGAP_MBSSessionSetupOrModRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(transfer.protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_SessionTNLInfo5GC)
                ogs_asn_OCTET_STRING_to_uint32(
                        &ie->value.choice.MBS_SessionTNLInfo5GC->choice.locationindependent->gTP_TEID, &teid);
        }
        ogs_asn_free(&asn_DEF_NGAP_MBSSessionSetupOrModRequestTransfer, &transfer);
    }
    ogs_pkbuf_free(n2);
    return teid;
}

/* An AMF gets the N3mb transport of the MB-UPF that serves its TAIs, and the tunnels of its NG-RAN nodes go to that MB-UPF */
static void test_broadcast_transport_of_each_amf(void)
{
    pfcp_request_t *request = NULL;

    create_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    CHECK(c_teid[7] != c_teid[8]);
    CHECK(c_teid_of_transfer(request_to_amf("POST", "1", CONTEXTS)) == c_teid[7]);
    CHECK(c_teid_of_transfer(request_to_amf("POST", "2", CONTEXTS)) == c_teid[8]);

    amf_accepts("1", RAN("000001"), 0x11);
    CHECK(num_of_pfcp_sent == 1 && added_teid(MODIFICATION(7)) == 0x11);
    CHECK(apply_action(MODIFICATION(7)) == (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU));
    mb_upf_accepts_all();
    /* the same endpoint is another tunnel for the other MB-UPF, whose FARs send by unicast now too */
    amf_accepts("2", RAN("000002"), 0x11);
    CHECK(num_of_pfcp_sent == 1 && added_teid(MODIFICATION(8)) == 0x11);
    CHECK(apply_action(MODIFICATION(8)) == (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU));
    mb_upf_accepts_all();

    /* a GTP-U Error Indication is about the tunnel of the MB-UPF that reports it */
    {
        ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
        ogs_pfcp_session_report_request_t *req = &message->pfcp_session_report_request;
        ogs_pfcp_f_teid_t f_teid;

        memset(&f_teid, 0, sizeof(f_teid));
        f_teid.ipv4 = 1;
        f_teid.teid = htobe32(0x11);
        f_teid.addr = inet_addr("10.20.30.40");
        req->report_type.presence = 1;
        req->report_type.u8 = 0x04;     /* ERIR */
        req->error_indication_report.presence = 1;
        req->error_indication_report.remote_f_teid.presence = 1;
        req->error_indication_report.remote_f_teid.data = &f_teid;
        req->error_indication_report.remote_f_teid.len = 9;
        mb_upf_report(smf_mbs_upf_find_by_seid(seid[8])->pfcp_node, seid[8], message);
        CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
    }
    request = MODIFICATION(8);
    CHECK(num_of_pfcp_sent == 1 && request &&
            request->message->pfcp_session_modification_request.update_far[0].remove_mbs_unicast_parameters[0].presence);
    CHECK(apply_action(request) == OGS_PFCP_APPLY_ACTION_FSSM);
    CHECK(request_to_amf("POST", "2", CONTEXTS "/22/update") && !request_to_amf("POST", "1", CONTEXTS "/11/update"));
    mb_upf_accepts_all();
    release_session();
}

#define NF_STATUS "/nnrf-nfm/v1/nf-status-notify"
#define NF_STATUS_BODY(event, n, more) "{\"event\":\"" event "\",\"nfInstanceUri\":\"http://127.0.0.10:7777/nnrf-nfm/v1/nf-instances/" \
    AMF_ID(n) "\"" more "}"
#define AMF_FAILS(n) receive_request("POST", NF_STATUS, NF_STATUS_BODY("NF_DEREGISTERED", n, ""), NULL)
#define AMF_REGISTERS(n, tais) receive_request("POST", NF_STATUS, \
        NF_STATUS_BODY("NF_REGISTERED", n, ",\"nfProfile\":" AMF_OF_SET_5(n, tais)), NULL)
#define AMF_OF_SET_5(n, tais) "{\"nfInstanceId\":\"" AMF_ID(n) "\",\"nfType\":\"AMF\",\"nfStatus\":\"REGISTERED\"," \
    "\"ipv4Addresses\":[\"127.0.1." n "\"],\"amfInfo\":{\"amfRegionId\":\"02\",\"amfSetId\":\"005\",\"guamiList\":[{" \
    PLMN ",\"amfId\":\"02014" n "\"}],\"taiList\":[" tais "]},\"nfServiceList\":{" SERVICE("namf-mbs-bc", n) "}}"

/* TS 23.527 V19.5.0 clause 8.3.2.4: “The MB-SMF selects an alternative AMF pertaining to the same AMF set using the Binding Indication
 * provided by the old AMF or using the NF profile of the old AMF.” The AMFs 1 and 2 have the MBS session, each one for its TAIs: the
 * context of the AMF 2 goes to the AMF 3, with the MB-UPF that it had, and to nobody when there is no other one. */
static void test_context_that_goes_to_another_amf(void)
{
    sent_request_t *request = NULL;
    char uri[128], body[384];
    cJSON *json = NULL;

    create_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_OF_SET_5("1", TAI("1")) "," AMF_OF_SET_5("2", TAI("2") "," TAI("3"))));
    request = request_to_amf("POST", "2", CONTEXTS);
    ogs_assert(request);
    json = sent_json(request);
    ogs_cpystrn(uri, strstr(jpath(json, "notifyUri")->valuestring, "/namf-mbs-bc"), sizeof(uri));
    cJSON_Delete(json);
    amf_accepts("1", RAN("000001"), 0x11);
    amf_accepts("2", RAN("000002"), 0x12);
    mb_upf_accepts_all();
    AMF_REGISTERS("3", TAI("2") "," TAI("3"));
    forget_sent();

    AMF_FAILS("2");
    CHECK(num_of_sent == 1);
    request = request_to_amf("POST", "3", CONTEXTS "/22/update");
    CHECK(request && c_teid_of_transfer(request) == c_teid[8]);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    ogs_snprintf(body, sizeof(body), "{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\","
            "\"mnc\":\"70\"}}},\"operationEvents\":[{\"opEventType\":\"AMF_CHANGE\",\"amfId\":\"" AMF_ID("3") "\"}]}", service_id);
    CHECK(receive_request("POST", uri, body, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_sent == 1 && num_of_pfcp_sent == 0);
    forget_sent();

    AMF_FAILS("3");
    CHECK(!request_to_amf("POST", "1", "") && !find_sent("POST", "/update"));
    release_session();
    CHECK(!request_to_amf("DELETE", "3", ""));
    AMF_FAILS("1");
}

/* The AMF fails, its NG-RAN node does not: its tunnel stays in its MB-UPF until the node tells another AMF of one */
static void test_tunnel_of_an_amf_that_failed(void)
{
    create_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    amf_accepts("1", RAN("000001"), 0x11);
    amf_accepts("2", RAN("000002"), 0x12);
    mb_upf_accepts_all();
    forget_sent();

    AMF_FAILS("1");
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF("4", TAI("1"))));
    amf_accepts("4", RAN("000004"), 0);
    CHECK(num_of_pfcp_sent == 0);
    release_session();
    AMF_FAILS("4");
}

/* The Distribution Setup of the NG-RAN node through the AMF, by unicast transport unless \p teid is 0. Returns the status of the
 * answer, 0 while the MB-SMF waits for the MB-UPF. */
static int distribution_setup(const char *amf_id, const char *ran, uint32_t teid)
{
    NGAP_MBS_DistributionSetupRequestTransfer_t transfer;
    ogs_pkbuf_t *n2 = NULL;
    ogs_tmgi_t tmgi;
    char body[640];

    memset(&transfer, 0, sizeof(transfer));
    transfer.mBS_SessionID = CALLOC(1, sizeof(*transfer.mBS_SessionID));
    memset(&tmgi, 0, sizeof(tmgi));
    tmgi.mbs_service_id = service_id;
    ogs_plmn_id_build(&tmgi.plmn_id, 999, 70, 2);
    ogs_ngap_5gs_tmgi_to_ASN(&tmgi, &transfer.mBS_SessionID->tMGI);
    transfer.sharedNGU_UnicastTNLInformation = teid ? tunnel_to_asn(teid) : NULL;
    n2 = ogs_asn_encode(&asn_DEF_NGAP_MBS_DistributionSetupRequestTransfer, &transfer);
    ogs_snprintf(body, sizeof(body), "{\"nfcInstanceId\":\"%s\",\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":"
            "\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"ranNodeId\":%s,"
            "\"n2MbsSmInfo\":{\"ngapIeType\":\"MBS_DIS_SETUP_REQ\",\"ngapData\":{\"contentId\":\"ngap-sm\"}}}",
            amf_id, service_id, ran);
    return receive_request_n2("POST", UPDATE, body, n2);
}

static bool transfer_fails = false;

ogs_pkbuf_t *__real_ngap_build_distribution_setup_response_transfer(
        smf_mbs_upf_t *upf, bool unicast, const ogs_mbs_service_area_t *node_tais);
ogs_pkbuf_t *__wrap_ngap_build_distribution_setup_response_transfer(
        smf_mbs_upf_t *upf, bool unicast, const ogs_mbs_service_area_t *node_tais);
ogs_pkbuf_t *__wrap_ngap_build_distribution_setup_response_transfer(
        smf_mbs_upf_t *upf, bool unicast, const ogs_mbs_service_area_t *node_tais)
{
    return transfer_fails ? NULL : __real_ngap_build_distribution_setup_response_transfer(upf, unicast, node_tais);
}

/* The TEID of the multicast transport in the answer to the Distribution Setup, 0 for none */
static uint32_t c_teid_of_answer(void)
{
    NGAP_MBS_DistributionSetupResponseTransfer_t transfer;
    uint32_t teid = 0;

    if (answer.n2 && ogs_asn_decode(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer, sizeof(transfer),
                answer.n2) == OGS_OK) {
        if (transfer.sharedNGU_MulticastTNLInformation)
            ogs_asn_OCTET_STRING_to_uint32(&transfer.sharedNGU_MulticastTNLInformation->gTP_TEID, &teid);
        ogs_asn_free(&asn_DEF_NGAP_MBS_DistributionSetupResponseTransfer, &transfer);
    }
    return teid;
}

/* The TEID of the multicast transport in a Multicast Session Update, 0 for none */
static uint32_t c_teid_of_update(const sent_request_t *s)
{
    NGAP_MulticastSessionUpdateRequestTransfer_t transfer;
    ogs_pkbuf_t *n2 = s ? sent_n2(s) : NULL;
    uint32_t teid = 0;
    int i;

    if (!n2)
        return 0;
    if (ogs_asn_decode(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &transfer, sizeof(transfer), n2) == OGS_OK) {
        for (i = 0; i < OGS_ASN_LIST_COUNT(transfer.protocolIEs); i++) {
            NGAP_MulticastSessionUpdateRequestTransferIEs_t *ie = OGS_ASN_LIST_GET(transfer.protocolIEs, i);

            if (ie->id == NGAP_ProtocolIE_ID_id_MBS_SessionTNLInfo5GC)
                ogs_asn_OCTET_STRING_to_uint32(
                        &ie->value.choice.MBS_SessionTNLInfo5GC->choice.locationindependent->gTP_TEID, &teid);
        }
        ogs_asn_free(&asn_DEF_NGAP_MulticastSessionUpdateRequestTransfer, &transfer);
    }
    ogs_pkbuf_free(n2);
    return teid;
}

/* The broadcast MBS session of TAC 1 goes to one of the two AMFs that serve it: returns whether it is the AMF number 3 */
static bool goes_to_amf_3(const char *search_result)
{
    bool third;

    create_session("BROADCAST", AREA(TAI("1")));
    amfs_found("namf-mbs-bc", search_result);
    third = request_to_amf("POST", "3", CONTEXTS) != NULL;
    CHECK(third != (request_to_amf("POST", "1", CONTEXTS) != NULL));
    amf_accepts(third ? "3" : "1", RAN("000001"), 0);
    release_session();
    return third;
}

/* TS 29.510 V19.8.0 clause 6.1.6.2.2: “Priority in the nfServiceList has precedence over the priority in this attribute” */
static void test_amfs_of_the_same_area(void)
{
    static const char *const by_priority = SEARCH_RESULT(AMF_WITH("1", TAI("1"), ",\"priority\":5") ","
            AMF_WITH("3", TAI("1"), ",\"priority\":2,\"capacity\":1"));
    static const char *const by_capacity = SEARCH_RESULT(AMF_WITH("1", TAI("1"), ",\"priority\":2,\"capacity\":100") ","
            AMF_WITH("3", TAI("1"), ",\"priority\":2,\"capacity\":100"));
    static const char *const by_locality = SEARCH_RESULT(AMF_WITH("1", TAI("1"), ",\"priority\":2") ","
            "{\"locality\":\"north\"," AMF_PROFILE("3", TAI("1"), ",\"priority\":5") "}");
    int i, third = 0;

    for (i = 0; i < 5; i++)
        CHECK(goes_to_amf_3(by_priority));
    CHECK(!goes_to_amf_3(by_locality));
    ogs_sbi_self()->nf_profile.locality = (char *)"north";
    CHECK(goes_to_amf_3(by_locality));
    ogs_sbi_self()->nf_profile.locality = NULL;
    /* a thousand million to one that all go to the same one */
    for (i = 0; i < 31; i++)
        third += goes_to_amf_3(by_capacity) ? 1 : 0;
    CHECK(third > 0 && third < 31);

    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)AMF_ID("1")));
    ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_find((char *)AMF_ID("3")));
}

/* The shared delivery of a multicast MBS session, and an AMF whose TAIs are known after it asked for it */
static void test_multicast_transport_of_each_amf(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)AMF_ID("1"));

    if (nf_instance)
        ogs_sbi_nf_instance_remove(nf_instance);
    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    CHECK(distribution_setup(AMF_ID("2"), RAN("000001"), 0) == OGS_SBI_HTTP_STATUS_OK && c_teid_of_answer() == c_teid[8]);
    /* that of the first MB-UPF */
    CHECK(distribution_setup(AMF_ID("1"), RAN("000002"), 0) == OGS_SBI_HTTP_STATUS_OK && c_teid_of_answer() == c_teid[8]);
    CHECK(distribution_setup(AMF_ID("1"), RAN("000003"), 0x12) == 0 && added_teid(MODIFICATION(8)) == 0x12);
    mb_upf_accepts_all();

    amfs_found("namf-mbs-comm", SEARCH_RESULT(AMF_1 "," AMF_2));
    CHECK(c_teid_of_update(request_to_amf("POST", "1", TRANSFER)) == c_teid[7]);
    CHECK(!request_to_amf("POST", "2", TRANSFER));
    CHECK(num_of_pfcp_sent == 2 && added_teid(MODIFICATION(7)) == 0x12 && !added_teid(MODIFICATION(8)));
    CHECK(apply_action(MODIFICATION(8)) == OGS_PFCP_APPLY_ACTION_FSSM);
    CHECK(apply_action(MODIFICATION(7)) == (OGS_PFCP_APPLY_ACTION_FSSM | OGS_PFCP_APPLY_ACTION_MBSU));
    mb_upf_accepts_all();
    forget_sent();

    CHECK(distribution_setup(AMF_ID("1"), RAN("000004"), 0) == OGS_SBI_HTTP_STATUS_OK && c_teid_of_answer() == c_teid[7]);
    release_session();
}

/* The AMFs of all the MB-UPFs deactivate the MBS session before the MB-UPFs release it */
static void test_deactivation_before_the_release(void)
{
    static const char *const amfs[] = { "1", "2" };
    int i;

    CHECK(smf_mbs_deactivate_on_release_configure("true"));
    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0) == OGS_SBI_HTTP_STATUS_OK && c_teid_of_answer() == c_teid[7]);
    CHECK(distribution_setup(AMF_ID("2"), RAN("000002"), 0) == OGS_SBI_HTTP_STATUS_OK && c_teid_of_answer() == c_teid[8]);
    forget_sent();

    receive_request("DELETE", session_uri, NULL, NULL);
    for (i = 0; i < OGS_ARRAY_SIZE(amfs); i++) {
        sent_request_t *request = request_to_amf("POST", amfs[i], TRANSFER);
        cJSON *json = request ? sent_json(request) : NULL;

        CHECK(jstr_is(json, "n2MbsSmInfo.ngapIeType", "MBS_SES_DEACT_REQ"));
        cJSON_Delete(json);
    }
    CHECK(num_of_pfcp_sent == 2 && DELETION(7) && DELETION(8));
    mb_upf_accepts_all();
    CHECK(num_of_sessions() == 0);
    forget_sent();
    CHECK(smf_mbs_deactivate_on_release_configure("false"));
}

static int id_of(const ogs_pfcp_tlv_mbs_unicast_parameters_id_t *id)
{
    const uint8_t *data = id->data;

    return id->presence && id->len == 2 ? data[0] << 8 | data[1] : -1;
}

/* TS 23.527 V19.5.0 clause 8.4.1.2: the node leaves the MBS session, and its tunnel the MB-UPF that has it */
static void test_node_that_the_amf_does_not_reach(void)
{
    sent_request_t *request = NULL;
    int id = 0;

    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    amfs_found("namf-mbs-comm", SEARCH_RESULT(AMF_1 "," AMF_2));
    distribution_setup(AMF_ID("1"), RAN("000001"), 0x11);
    distribution_setup(AMF_ID("2"), RAN("000002"), 0x12);
    mb_upf_accepts_all();
    distribution_setup(AMF_ID("2"), RAN("000003"), 0x13);
    CHECK(num_of_pfcp_sent == 1 && added_teid(MODIFICATION(8)) == 0x13);
    if (MODIFICATION(8))
        id = id_of(&MODIFICATION(8)->message->pfcp_session_modification_request.update_far[0].add_mbs_unicast_parameters[0].
                mbs_unicast_parameters_id);
    mb_upf_accepts_all();
    forget_sent();

    PATCH("/activityStatus", "\"INACTIVE\"");
    mb_upf_accepts_all();
    request = request_to_amf("POST", "2", TRANSFER);
    CHECK(request != NULL);
    if (request)
        answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, "{\"result\":\"PARTIAL_N2_INFO_TRANSFER\",\"failureList\":[{\"ranId\":"
                RAN("000003") ",\"ranFailureIndication\":\"NG_RAN_NOT_REACHABLE\"}]}");
    CHECK(num_of_pfcp_sent == 1 && MODIFICATION(8));
    if (MODIFICATION(8)) {
        ogs_pfcp_tlv_remove_mbs_unicast_parameters_t *removed =
            &MODIFICATION(8)->message->pfcp_session_modification_request.update_far[0].remove_mbs_unicast_parameters[0];

        CHECK(removed->presence && id_of(&removed->mbs_unicast_parameters_id) == id);
    }
    mb_upf_accepts_all();
    release_session();
}

/* TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to generic error condition in the NF.” */
static void test_context_update_that_fails(void)
{
    cJSON *problem = NULL;

    create_session("MULTICAST", AREA(TAI("1")));
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0x11) == 0);
    upf_answers(MODIFICATION(7), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    forget_pfcp_sent();
    problem = answer_json();
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && jstr_is(problem, "cause", "SYSTEM_FAILURE"));
    cJSON_Delete(problem);

    transfer_fails = true;
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0) == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    transfer_fails = false;
    problem = answer_json();
    CHECK(jstr_is(problem, "cause", "SYSTEM_FAILURE"));
    cJSON_Delete(problem);
    mb_upf_accepts_all();
    release_session();
}

/* TS 29.571 V19.8.0 table 5.4.4.29-1: “Each character in the string shall take a value of "0" to "9", "a" to "f" or "A" to "F" and shall represent 4 bits.” */
static void test_node_that_two_amfs_write_in_other_letters(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    create_session("MULTICAST", AREA(TAI("1")));
    mbs_sess = ogs_list_first(&smf_self()->smf_mbs_sess_list);
    CHECK(distribution_setup(AMF_ID("1"), RAN("0000AB"), 0x11) == 0);
    mb_upf_accepts_all();
    CHECK(distribution_setup(AMF_ID("2"), RAN("0000ab"), 0x11) == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);
    CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
    CHECK(distribution_setup(AMF_ID("1"), RAN("0000AC"), 0x11) == OGS_SBI_HTTP_STATUS_OK);
    CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 2);
    release_session();
}

/* Two NG-RAN nodes with a common user plane entity give the same tunnel, and the MB-UPF never answers: both ContextUpdates fail,
 * and the tunnel is not kept, so that the next one is sent */
static void test_mb_upf_that_does_not_answer(void)
{
    ogs_pfcp_xact_t *xact = NULL;
    int count;

    create_session("MULTICAST", AREA(TAI("1")));
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0x11) == 0 && added_teid(MODIFICATION(7)) == 0x11);
    CHECK(distribution_setup(AMF_ID("1"), RAN("000002"), 0x11) == 0 && num_of_pfcp_sent == 1);
    count = answer.count;
    xact = ogs_list_last(&pfcp_sent[0].node->local_list);
    ogs_assert(xact && xact->cb);
    xact->cb(xact, xact->data);
    ogs_pfcp_xact_delete(xact);
    CHECK(answer.count == count + 2 && answer.status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
    forget_pfcp_sent();

    CHECK(distribution_setup(AMF_ID("1"), RAN("000002"), 0x11) == 0 && added_teid(MODIFICATION(7)) == 0x11);
    mb_upf_accepts_all();
    CHECK(answer.count == count + 3 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    release_session();
}

/* Two NG-RAN nodes wait for the same tunnel, and the one that asked for it first has another one before the MB-UPF answers */
static void test_same_tunnel_that_one_leaves(void)
{
    pfcp_request_t *first = NULL;
    int count;

    create_session("MULTICAST", AREA(TAI("1")));
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0x11) == 0 && distribution_setup(AMF_ID("1"), RAN("000002"), 0x11) == 0);
    first = MODIFICATION(7);
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0x21) == 0 && num_of_pfcp_sent == 2);
    count = answer.count;
    ACCEPTS(first);
    CHECK(answer.count == count + 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    ACCEPTS(MODIFICATION(7));
    CHECK(answer.count == count + 3 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    forget_pfcp_sent();

    /* multicast transport */
    CHECK(distribution_setup(AMF_ID("1"), RAN("000003"), 0x31) == 0 && distribution_setup(AMF_ID("1"), RAN("000004"), 0x31) == 0);
    count = answer.count;
    CHECK(distribution_setup(AMF_ID("1"), RAN("000003"), 0) == OGS_SBI_HTTP_STATUS_OK && c_teid_of_answer() == c_teid[7]);
    CHECK(answer.count == count + 2 && num_of_pfcp_sent == 1);
    mb_upf_accepts_all();
    CHECK(answer.count == count + 3 && answer.status == OGS_SBI_HTTP_STATUS_OK && !c_teid_of_answer());
    release_session();
}

/* The ContextUpdates wait for an MB-UPF, and the NG-RAN node gets another one */
static void test_mb_upf_that_changes_meanwhile(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find((char *)AMF_ID("1"));
    pfcp_request_t *first = NULL;
    int count;

    if (nf_instance)
        ogs_sbi_nf_instance_remove(nf_instance);
    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    CHECK(distribution_setup(AMF_ID("1"), RAN("000003"), 0x12) == 0 && distribution_setup(AMF_ID("2"), RAN("000005"), 0x12) == 0);
    first = MODIFICATION(8);
    CHECK(num_of_pfcp_sent == 1 && first);
    count = answer.count;
    amfs_found("namf-mbs-comm", SEARCH_RESULT(AMF_1 "," AMF_2));
    CHECK(added_teid(MODIFICATION(7)) == 0x12);
    /* only the node that it still serves is without the tunnel */
    upf_answers(first, OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    CHECK(answer.count == count + 2);
    mb_upf_accepts_all();
    CHECK(distribution_setup(AMF_ID("1"), RAN("000003"), 0x12) == OGS_SBI_HTTP_STATUS_OK && num_of_pfcp_sent == 0);
    CHECK(distribution_setup(AMF_ID("2"), RAN("000005"), 0x12) == 0 && added_teid(MODIFICATION(8)) == 0x12);
    mb_upf_accepts_all();
    release_session();

    /* the former one leaves the MBS session, and answers only that */
    create_session("MULTICAST", AREA(TAI("1")));
    CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0x13) == 0 && MODIFICATION(7));
    PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("2") "," TAI("3") "]}");
    ACCEPTS(ESTABLISHMENT(8));
    count = answer.count;
    CHECK(added_teid(MODIFICATION(8)) == 0x13);
    ACCEPTS(DELETION(7));
    CHECK(answer.count == count + 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);
    ACCEPTS(MODIFICATION(8));
    forget_pfcp_sent();
    release_session();
}

/* The MB-UPF fails, or restarts, with a tunnel on its way: the PFCP session that comes instead has the tunnel from its establishment, and
 * the end of the first request is not its end */
static void test_mb_upf_that_fails_meanwhile(void)
{
    ogs_pfcp_xact_t *xact = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    int count, i, from, to;

    for (i = 0; i < 2; i++) {
        create_session("MULTICAST", AREA(TAI("3")));
        mbs_sess = ogs_list_first(&smf_self()->smf_mbs_sess_list);
        from = smf_mbs_sess_upf_of_node(mbs_sess, node_of(8)) ? 8 : 9;
        to = i ? from : 17 - from;
        CHECK(distribution_setup(AMF_ID("1"), RAN("000001"), 0x11) == 0 && added_teid(MODIFICATION(from)) == 0x11);
        xact = ogs_list_last(&node_of(from)->local_list);
        ogs_assert(xact && xact->cb);
        count = answer.count;

        if (i)
            CHECK(smf_mbs_sess_restore_n4mb(mbs_sess->upf) == OGS_OK);
        else
            CHECK(smf_mbs_node_failed(node_of(from)) == 1);
        CHECK(ESTABLISHMENT(to) && ESTABLISHMENT(to)->message->pfcp_session_establishment_request.create_far[0].
                add_mbs_unicast_parameters[0].presence);
        if (ESTABLISHMENT(to))
            ACCEPTS(ESTABLISHMENT(to));
        xact->cb(xact, xact->data);
        ogs_pfcp_xact_delete(xact);
        CHECK(answer.count == count + 1 && answer.status == OGS_SBI_HTTP_STATUS_OK);
        CHECK(ogs_list_count(&mbs_sess->dl_tunnel_list) == 1);
        forget_pfcp_sent();
        release_session();
    }
}

/* === What goes to all the MB-UPFs === */

static void test_updates_of_all(void)
{
    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    forget_sent();

    CHECK(PATCH("/mbsServInfo", "{\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{\"5qi\":9}},\"2\":{"
                "\"mbsMedCompNum\":2,\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.0.0.1 5000\"],"
                "\"mbsQoSReq\":{\"5qi\":7}}}}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_pfcp_sent == 2 && MODIFICATION(7) && MODIFICATION(8));
    CHECK(MODIFICATION(7) && MODIFICATION(7)->message->pfcp_session_modification_request.create_pdr[0].presence);
    CHECK(MODIFICATION(8) && MODIFICATION(8)->message->pfcp_session_modification_request.create_pdr[0].presence);
    mb_upf_accepts_all();

    PATCH("/activityStatus", "\"INACTIVE\"");
    CHECK(num_of_pfcp_sent == 2 && apply_action(MODIFICATION(7)) == OGS_PFCP_APPLY_ACTION_DROP &&
            apply_action(MODIFICATION(8)) == OGS_PFCP_APPLY_ACTION_DROP);
    mb_upf_accepts_all();
    PATCH("/activityStatus", "\"ACTIVE\"");
    CHECK(num_of_pfcp_sent == 2 && apply_action(MODIFICATION(7)) == OGS_PFCP_APPLY_ACTION_FSSM &&
            apply_action(MODIFICATION(8)) == OGS_PFCP_APPLY_ACTION_FSSM);
    mb_upf_accepts_all();
    release_session();
}

#define FLOW(n) "\"" n "\":{\"mbsMedCompNum\":" n ",\"mbsFlowDescs\":[\"permit out 17 from 10.0.0.1 to 232.0.0.1 500" n "\"]," \
    "\"mbsQoSReq\":{\"5qi\":7}}"
#define PATCH_FLOWS(flows) CHECK(PATCH("/mbsServInfo", "{\"mbsMediaComps\":{" flows "}}") == OGS_SBI_HTTP_STATUS_NO_CONTENT)

/* The PDR ID of the flow that the request removes, 0 for none, and that it has nothing else */
static int only_removes(const pfcp_request_t *r)
{
    const ogs_pfcp_session_modification_request_t *req = r ? &r->message->pfcp_session_modification_request : NULL;

    if (!req || !req->remove_pdr[0].presence || !req->remove_far[0].presence || !req->remove_qer[0].presence)
        return 0;
    CHECK(!req->remove_pdr[1].presence && !req->create_pdr[0].presence && !req->update_far[0].presence);
    return req->remove_pdr[0].pdr_id.u16;
}

/* The MB-UPF does not answer */
static void no_answer(pfcp_request_t *r)
{
    ogs_pfcp_xact_t *xact = NULL;

    ogs_assert(r);
    r->answered = true;
    ogs_list_for_each(&r->node->local_list, xact)
        if (OGS_PFCP_XID_TO_SQN(xact->xid) == r->message->h.sqn)
            break;
    ogs_assert(xact && xact->cb);
    xact->cb(xact, xact->data);
    ogs_pfcp_xact_delete(xact);
}

/* TS 29.537 V19.4.0 clause 5.2.4.1: “the removal of MBS PCC rule(s) shall not fail. The NF service consumer (MB-SMF) shall retain the MBS PCC rule(s) removal request and perform the related necessary actions/procedures in the network when it is possible.” */
static void test_flow_that_an_mb_upf_does_not_remove(void)
{
    const ogs_pfcp_session_modification_request_t *req = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;
    smf_mbs_qos_flow_t *flow = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_upf_t *first = NULL, *second = NULL;
    int removed, i;

    create_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    first = smf_mbs_upf_find_by_seid(seid[7]);
    second = smf_mbs_upf_find_by_seid(seid[8]);
    mbs_sess = first->mbs_sess;
    PATCH_FLOWS(FLOW("1") "," FLOW("2"));
    mb_upf_accepts_all();

    /* one removes it, the other one refuses it twice */
    PATCH_FLOWS(FLOW("1"));
    removed = only_removes(MODIFICATION(7));
    CHECK(removed && num_of_pfcp_sent == 2 && only_removes(MODIFICATION(8)) == removed);
    ACCEPTS(MODIFICATION(7));
    upf_answers(MODIFICATION(8), OGS_PFCP_CAUSE_SYSTEM_FAILURE);
    forget_pfcp_sent();
    smf_mbs_flow_removals_send_again(first);
    CHECK(num_of_pfcp_sent == 0);
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 1 && only_removes(MODIFICATION(8)) == removed);
    CHECK(second->t_removal && second->t_removal->running);
    /* it is on its way */
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 1);
    upf_answers(MODIFICATION(8), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);

    /* no flow that comes has the QFI or the rules that it still has */
    for (i = 0; i < 40; i++) {
        PATCH_FLOWS(FLOW("1") "," FLOW("3"));
        req = MODIFICATION(8) ? &MODIFICATION(8)->message->pfcp_session_modification_request : NULL;
        CHECK(req && req->create_pdr[0].presence && req->create_pdr[0].pdr_id.u16 != removed);
        ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
            CHECK(flow->qfi != 2);
        mb_upf_accepts_all();
        PATCH_FLOWS(FLOW("1"));
        mb_upf_accepts_all();
    }
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 1 && only_removes(MODIFICATION(8)) == removed);
    mb_upf_accepts_all();
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 0);
    PATCH_FLOWS(FLOW("1") "," FLOW("2"));
    ogs_list_for_each(&mbs_sess->pfcp.pdr_list, pdr)
        CHECK(pdr->qer->qfi <= 2);
    mb_upf_accepts_all();

    /* it does not answer: it may have removed it */
    PATCH_FLOWS(FLOW("1"));
    ACCEPTS(MODIFICATION(7));
    removed = only_removes(MODIFICATION(8));
    no_answer(MODIFICATION(8));
    forget_pfcp_sent();
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 1 && only_removes(MODIFICATION(8)) == removed);
    mb_upf_offending_ie = OGS_PFCP_PDR_ID_TYPE;
    upf_answers(MODIFICATION(8), OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT);
    mb_upf_offending_ie = 0;
    forget_pfcp_sent();
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 0);

    /* a restored N4mb session has the flows that the MBS session has */
    PATCH_FLOWS(FLOW("1") "," FLOW("2"));
    mb_upf_accepts_all();
    PATCH_FLOWS(FLOW("1"));
    ACCEPTS(MODIFICATION(7));
    upf_answers(MODIFICATION(8), OGS_PFCP_CAUSE_SYSTEM_FAILURE);
    CHECK(smf_mbs_sess_restore_n4mb(second) == OGS_OK);
    CHECK(ESTABLISHMENT(8) && !ESTABLISHMENT(8)->message->pfcp_session_establishment_request.create_pdr[1].presence);
    mb_upf_accepts_all();
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 0);

    /* an MB-UPF without the N4mb session has none of its flows */
    PATCH_FLOWS(FLOW("1") "," FLOW("2"));
    mb_upf_accepts_all();
    PATCH_FLOWS(FLOW("1"));
    ACCEPTS(MODIFICATION(7));
    upf_answers(MODIFICATION(8), OGS_PFCP_CAUSE_SESSION_CONTEXT_NOT_FOUND);
    forget_pfcp_sent();
    smf_mbs_flow_removals_send_again(second);
    CHECK(num_of_pfcp_sent == 0);

    /* and the MBS session is released with one that is still there */
    PATCH_FLOWS(FLOW("1") "," FLOW("2"));
    mb_upf_accepts_all();
    PATCH_FLOWS(FLOW("1"));
    upf_answers(MODIFICATION(7), OGS_PFCP_CAUSE_SYSTEM_FAILURE);
    mb_upf_accepts_all();
    release_session();
}

/* The Maximum Bitrate of the QER without a QFI, 0 for none, and that it is of the only PDR */
static uint64_t session_ambr_of(const pfcp_request_t *r)
{
    const ogs_pfcp_session_establishment_request_t *req = r ? &r->message->pfcp_session_establishment_request : NULL;
    ogs_pfcp_bitrate_t rate;
    int i;

    for (i = 0; req && i < OGS_MAX_NUM_OF_QER && req->create_qer[i].presence; i++) {
        if (req->create_qer[i].qos_flow_identifier.presence)
            continue;
        CHECK(req->create_pdr[0].qer_id[1].presence && req->create_pdr[0].qer_id[1].u32 == req->create_qer[i].qer_id.u32);
        ogs_pfcp_parse_bitrate(&rate, (ogs_tlv_octet_t *)&req->create_qer[i].maximum_bitrate);
        return rate.downlink;
    }
    return 0;
}

/* The same of an Update QER, the only one */
static uint64_t updated_mbr(const pfcp_request_t *r)
{
    const ogs_pfcp_session_modification_request_t *req = r ? &r->message->pfcp_session_modification_request : NULL;
    ogs_pfcp_bitrate_t rate;

    if (!req || !req->update_qer[0].presence || !req->update_qer[0].maximum_bitrate.presence || req->update_qer[1].presence)
        return 0;
    ogs_pfcp_parse_bitrate(&rate, (ogs_tlv_octet_t *)&req->update_qer[0].maximum_bitrate);
    return rate.downlink;
}

/* Each MB-UPF gets the same copy of the data, and enforces the MBS Session-AMBR on it */
static void test_session_ambr(void)
{
#define WITH_AMBR(rate) "{\"mbsSessionAmbr\":\"" rate "\",\"mbsMediaComps\":{\"1\":{\"mbsMedCompNum\":1,\"mbsQoSReq\":{" \
        "\"5qi\":9}}}}"
    receive_request("POST", MBS_SESSIONS, "{\"mbsSession\":{\"serviceType\":\"MULTICAST\",\"tmgiAllocReq\":true,"
            "\"mbsServInfo\":" WITH_AMBR("1 Mbps") AREA(TAI("1") "," TAI("2") "," TAI("3")) "}}", NULL);
    CHECK(session_ambr_of(ESTABLISHMENT(7)) == 1000000 && session_ambr_of(ESTABLISHMENT(8)) == 1000000);
    mb_upf_accepts_all();
    take_created();

    CHECK(PATCH("/mbsServInfo", WITH_AMBR("2 Mbps")) == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_pfcp_sent == 2 && updated_mbr(MODIFICATION(7)) == 2000000 && updated_mbr(MODIFICATION(8)) == 2000000);
    mb_upf_accepts_all();

    /* and the one that comes later */
    PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "," TAI("2") "," TAI("3") "," TAI("4") "]}");
    CHECK(session_ambr_of(ESTABLISHMENT(9)) == 2000000);
    mb_upf_accepts_all();
    release_session();
}

/* === What the MB-UPFs report === */

static void inactivity_report(int upf)
{
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));

    message->pfcp_session_report_request.report_type.presence = 1;
    message->pfcp_session_report_request.report_type.u8 = 0x08;     /* UPIR */
    mb_upf_report(smf_mbs_upf_find_by_seid(seid[upf])->pfcp_node, seid[upf], message);
}

static void usage_report(int upf, uint64_t octets)
{
    static uint32_t seqn = 0;
    ogs_pfcp_message_t *message = ogs_calloc(1, sizeof(*message));
    ogs_pfcp_session_report_request_t *req = &message->pfcp_session_report_request;
    ogs_pfcp_volume_measurement_t volume;
    uint8_t buf[sizeof(volume)];

    req->report_type.presence = 1;
    req->report_type.u8 = 0x02;     /* USAR */
    req->usage_report[0].presence = 1;
    req->usage_report[0].urr_id.presence = 1;
    req->usage_report[0].urr_id.u32 = 1;
    req->usage_report[0].ur_seqn.presence = 1;
    req->usage_report[0].ur_seqn.u32 = seqn++;
    req->usage_report[0].usage_report_trigger.presence = 1;
    memset(&volume, 0, sizeof(volume));
    volume.dlvol = 1;
    volume.downlink_volume = octets;
    req->usage_report[0].volume_measurement.presence = 1;
    ogs_pfcp_build_volume_measurement(&req->usage_report[0].volume_measurement, &volume, buf, sizeof(buf));
    mb_upf_report(smf_mbs_upf_find_by_seid(seid[upf])->pfcp_node, seid[upf], message);
    CHECK(mb_upf_report_cause == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
}

static void test_reports(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_pfcp_node_t *node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        node->up_function_features.mbsch = 1;
    request_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    CHECK(ESTABLISHMENT(7) && ESTABLISHMENT(7)->message->pfcp_session_establishment_request.create_urr[0].presence);
    CHECK(ESTABLISHMENT(8) && ESTABLISHMENT(8)->message->pfcp_session_establishment_request.create_urr[0].presence);
    mb_upf_accepts_all();
    take_created();
    mbs_sess = smf_mbs_upf_find_by_seid(seid[7])->mbs_sess;

    /* both get the same copy of the data: it is counted once */
    usage_report(7, 100);
    usage_report(8, 90);
    CHECK(mbs_sess->usage_downlink_volume == 100);
    usage_report(8, 30);
    CHECK(mbs_sess->usage_downlink_volume == 120);
    usage_report(7, 40);
    CHECK(mbs_sess->usage_downlink_volume == 140);

    /* one of them has no data: the other one may have */
    inactivity_report(7);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE);
    CHECK(num_of_pfcp_sent == 1 && MODIFICATION(7));        /* watched on */
    mb_upf_accepts_all();
    inactivity_report(8);
    CHECK(mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE);
    CHECK(num_of_pfcp_sent == 2 && MODIFICATION(7) && MODIFICATION(8));
    mb_upf_accepts_all();
    release_session();
    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        node->up_function_features.mbsch = 0;
}

#define POLICIES "/npcf-mbspolicycontrol/v1/mbs-policies"
#define CHARGING_DATA "/nchf-convergedcharging/v3/chargingdata"
/* The MBS policy, with a rule of the rating group \p group */
#define POLICY_OF(group, port) "{\"mbsPolicyCtxtData\":{\"mbsSessionId\":{\"tmgi\":{\"mbsServiceId\":\"000001\"," PLMN "}}}," \
    "\"mbsPolicies\":{\"mbsPccRules\":{\"a\":{\"mbsPccRuleId\":\"a\",\"mbsDlIpFlowInfo\":[\"permit out 17 from any to " \
    "239.0.0.1 " port "\"],\"refMbsQosDec\":[\"q\"],\"refMbsChgData\":[\"c\"]}},\"mbsQosDecs\":{\"q\":{\"mbsQosId\":\"q\"," \
    "\"5qi\":9,\"arp\":{\"priorityLevel\":3,\"preemptCap\":\"MAY_PREEMPT\",\"preemptVuln\":\"NOT_PREEMPTABLE\"}}}," \
    "\"mbsChargingData\":{\"c\":{\"mbsChgId\":\"c\",\"mbsRatingGrp\":" group "}}}}"
#define POLICY(group) POLICY_OF(group, "5001")

/* A policy that is read while other MB-UPFs take the MBS session is applied when all of them have it */
static void test_policy_while_mb_upfs_are_pending(void)
{
    pfcp_request_t *relocation = NULL, *addition = NULL;
    smf_mbs_sess_t *mbs_sess = NULL;
    sent_request_t *request = NULL;

    CHECK(smf_mbs_policy_control_configure("true", "reject") && smf_mbs_pcf_configure("http://127.0.0.13:7777"));
    request_session("MULTICAST", AREA(TAI("2") "," TAI("3")));
    answer_sent(find_sent("POST", POLICIES), OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.0.13:7777" POLICIES "/42", POLICY("10"));
    mb_upf_accepts_all();
    take_created();
    mbs_sess = smf_mbs_upf_find_by_seid(seid[8])->mbs_sess;
    PATCH("/mbsServInfo/mbsMediaComps/1/mbsQoSReq/5qi", "8");
    request = find_sent("POST", POLICIES "/42/update");
    smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
    ogs_assert(request);
    request->answered = true;
    request->cb(OGS_TIMEUP, NULL, request->data);
    handle_events();
    request = find_sent("GET", POLICIES "/42");
    CHECK(request != NULL);
    ogs_assert(request);

    CHECK(smf_mbs_node_failed(node_of(8)) == 1 && num_of_pfcp_sent == 2);
    relocation = &pfcp_sent[0];
    addition = &pfcp_sent[1];
    answer_sent(request, OGS_SBI_HTTP_STATUS_OK, NULL, POLICY("20"));
    ACCEPTS(relocation);
    CHECK(num_of_pfcp_sent == 2 && !mbs_sess->pcf_pending && !find_sent("GET", POLICIES "/42"));
    ACCEPTS(addition);
    CHECK(mbs_sess->pcf_pending == SMF_MBS_PCF_OP_READ && find_sent("GET", POLICIES "/42"));
    forget_pfcp_sent();

    /* it goes to both */
    answer_sent(find_sent("GET", POLICIES "/42"), OGS_SBI_HTTP_STATUS_OK, NULL, POLICY_OF("20", "5002"));
    CHECK(num_of_pfcp_sent == 2 && MODIFICATION(9) && MODIFICATION(10));
    mb_upf_accepts_all();
    receive_request("DELETE", session_uri, NULL, NULL);
    answer_sent(find_sent("DELETE", POLICIES "/42"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accepts_all();
    CHECK(num_of_sessions() == 0);
    forget_sent();
}

/* The downlink volume of the usage of the rating group \p group in the request to the CHF */
static int volume_of(const cJSON *json, int group)
{
    const cJSON *usage = NULL, *container = NULL;
    int volume = 0;

    cJSON_ArrayForEach(usage, jpath((cJSON *)json, "multipleUnitUsage")) {
        if (cJSON_GetObjectItem(usage, "ratingGroup")->valueint != group)
            continue;
        cJSON_ArrayForEach(container, cJSON_GetObjectItem(usage, "usedUnitContainer"))
            if (cJSON_GetObjectItem(container, "downlinkVolume"))
                volume += cJSON_GetObjectItem(container, "downlinkVolume")->valueint;
    }
    return volume;
}

/* How many times the MB-UPF \p upf is asked for the usage of all its URRs */
static int queries_to(int upf)
{
    int i, num = 0;

    for (i = 0; i < num_of_pfcp_sent; i++) {
        const ogs_pfcp_message_t *message = pfcp_sent[i].message;

        if (upf_of(&pfcp_sent[i]) == upf && message->h.type == OGS_PFCP_SESSION_MODIFICATION_REQUEST_TYPE &&
                message->pfcp_session_modification_request.pfcpsmreq_flags.presence &&
                message->pfcp_session_modification_request.pfcpsmreq_flags.u8 == 0x04)   /* QAURR */
            num++;
    }
    return num;
}

/* The usage of each rating group is counted once too: that of the MB-UPF that reports the most */
static void test_usage_of_the_rating_groups(void)
{
    ogs_pfcp_node_t *node = NULL;
    cJSON *json = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        node->up_function_features.mbsch = 1;
    CHECK(smf_mbs_chf_configure("local", "http://127.0.0.20:7790", "7", "TERMINATE"));

    request_session("MULTICAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    answer_sent(find_sent("POST", POLICIES), OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.0.13:7777" POLICIES "/42", POLICY("10"));
    answer_sent(find_sent("POST", CHARGING_DATA), OGS_SBI_HTTP_STATUS_CREATED, "http://127.0.0.20:7790" CHARGING_DATA "/9",
            "{\"invocationTimeStamp\":\"2026-01-01T10:00:00Z\",\"invocationSequenceNumber\":1,"
            "\"supportedFeatures\":\"400000\"}");
    CHECK(num_of_pfcp_sent == 2);
    mb_upf_accepts_all();
    take_created();
    usage_report(7, 100);
    usage_report(8, 120);

    /* the first MB-UPF of the session does not measure now: the other one is asked */
    node_of(8)->up_function_features.mbsch = 0;
    PATCH("/mbsServInfo/mbsMediaComps/1/mbsQoSReq/5qi", "8");
    answer_sent(find_sent("POST", POLICIES "/42/update"), OGS_SBI_HTTP_STATUS_OK, NULL, POLICY("20"));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(queries_to(7) == 1 && queries_to(8) == 0);
    mb_upf_accepts_all();
    node_of(8)->up_function_features.mbsch = 1;
    usage_report(7, 25);
    usage_report(8, 10);

    receive_request("DELETE", session_uri, NULL, NULL);
    answer_sent(find_sent("DELETE", POLICIES "/42"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accepts_all();
    json = sent_json(find_sent("POST", CHARGING_DATA "/9/release"));
    CHECK(volume_of(json, 10) == 120 && volume_of(json, 20) == 10);
    cJSON_Delete(json);
    answer_sent(find_sent("POST", CHARGING_DATA "/9/release"), OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    mb_upf_accepts_all();
    CHECK(num_of_sessions() == 0);
    forget_sent();
}

/* === Another MBS service area === */

#define AF_NOTIFY "http://127.0.0.66:7777/af/events"
#define SUBSCRIPTION ",\"mbsSessionSubsc\":{\"notifyUri\":\"" AF_NOTIFY "\",\"eventList\":[{\"eventType\":" \
    "\"INGRESS_TUNNEL_ADD_CHANGE\"}]}"

/* The ingress tunnel addresses that the AF is told of, added up as the last octets, 0 when it is told of none */
static int ingress_told(void)
{
    sent_request_t *request = find_sent("POST", AF_NOTIFY);
    cJSON *json = NULL, *item = NULL;
    int sum = 0;

    if (!request)
        return 0;
    json = sent_json(request);
    cJSON_ArrayForEach(item, jpath(json, "eventList.eventReportList.0.ingressTunAddrInfo.ingressTunAddr"))
        sum += atoi(strrchr(jpath(item, "ipv4Addr")->valuestring, '.') + 1);
    cJSON_Delete(json);
    answer_sent(request, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    CHECK(!find_sent("POST", AF_NOTIFY));
    return sum;
}

/* TS 29.571 V19.8.0 clause 5.9.4.6: “the MB-SMF needs to find other MB-UPF(s) to cover the whole MBS service area” */
static void test_area_that_needs_another_mb_upf(void)
{
    create_session("BROADCAST", INGRESS SUBSCRIPTION AREA(TAI("1")));
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    amf_accepts("1", RAN("000001"), 0);
    CHECK(num_of_pfcp_sent == 0 && !request_to_amf("POST", "2", CONTEXTS));

    /* nothing is changed until the MB-UPF has answered */
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "," TAI("2") "," TAI("3") "]}") == 0);
    CHECK(num_of_pfcp_sent == 1 && ESTABLISHMENT(8));
    CHECK(!request_to_amf("POST", "1", CONTEXTS "/11/update") && !request_to_amf("POST", "2", CONTEXTS));
    {
        pfcp_request_t *request = ESTABLISHMENT(8);

        CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "]}") == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
        CHECK(num_of_pfcp_sent == 1 && !find_sent("POST", AF_NOTIFY));
        answer.status = 0;
        ACCEPTS(request);
    }
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(ingress_told() == 7 + 8);
    CHECK(request_to_amf("POST", "1", CONTEXTS "/11/update") != NULL);
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    CHECK(c_teid_of_transfer(request_to_amf("POST", "2", CONTEXTS)) == c_teid[8]);
    amf_accepts("2", RAN("000002"), 0x12);
    CHECK(added_teid(MODIFICATION(8)) == 0x12);
    mb_upf_accepts_all();
    forget_sent();

    /* the first one is not needed any more */
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("2") "," TAI("3") "]}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    CHECK(num_of_pfcp_sent == 1 && DELETION(7) && ingress_told() == 8);
    CHECK(request_to_amf("DELETE", "1", CONTEXTS "/11") != NULL);
    CHECK(request_to_amf("POST", "2", CONTEXTS "/22/update") != NULL);
    CHECK(smf_mbs_upf_find_by_seid(seid[7]) != NULL);
    mb_upf_accepts_all();
    CHECK(smf_mbs_upf_find_by_seid(seid[7]) == NULL && num_of_sessions() == 1);
    PATCH("/mbsFsaIdList", "[\"0000AA\"]");
    CHECK(num_of_pfcp_sent == 0);
    release_session();
}

static void test_area_that_cannot_be_served(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    create_session("MULTICAST", SUBSCRIPTION AREA(TAI("1")));
    mbs_sess = smf_mbs_upf_find_by_seid(seid[7])->mbs_sess;
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "," TAI("5") "]}") == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    CHECK(num_of_pfcp_sent == 0);

    /* one of the two that are needed refuses it: the other one, and the area, are left as they were */
    answer.status = 0;
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "," TAI("2") "," TAI("4") "]}") == 0);
    CHECK(num_of_pfcp_sent == 2 && ESTABLISHMENT(9));
    {
        int other = ESTABLISHMENT(8) ? 8 : 10;

        ACCEPTS(ESTABLISHMENT(9));
        CHECK(answer.status == 0);
        upf_answers(ESTABLISHMENT(other), OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
    }
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR && DELETION(9) && !DELETION(7));
    CHECK(!strstr(mbs_sess->mbs_service_area_json, "000002") && !find_sent("POST", AF_NOTIFY));
    mb_upf_accepts_all();
    CHECK(ogs_list_count(&mbs_sess->upf_list) == 1);

    /* the MBS session is released while the Update waits */
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "," TAI("2") "," TAI("3") "]}") == 0);
    CHECK(num_of_pfcp_sent == 1 && ESTABLISHMENT(8));
    {
        pfcp_request_t *establishment = ESTABLISHMENT(8);

        CHECK(receive_request("DELETE", session_uri, NULL, NULL) == OGS_SBI_HTTP_STATUS_NO_CONTENT && DELETION(7));
        ACCEPTS(DELETION(7));
        CHECK(num_of_sessions() == 1);
        ACCEPTS(establishment);
        CHECK(num_of_sessions() == 1 && DELETION(8));
        ACCEPTS(DELETION(8));
        CHECK(num_of_sessions() == 0);
    }
    forget_pfcp_sent();
    forget_sent();
}

/* The multicast transport over N19mb is that of the first MB-UPF: the SMFs are told when it is another one */
static void test_n19mb_of_another_first_mb_upf(void)
{
    char body[640];
    cJSON *json = NULL;

    create_session("MULTICAST", AREA(TAI("1")));
    ogs_snprintf(body, sizeof(body), "{\"subscription\":{\"nfcInstanceId\":\"smf-2\",\"mbsSessionId\":{\"tmgi\":{"
            "\"mbsServiceId\":\"%s\",\"plmnId\":{\"mcc\":\"999\",\"mnc\":\"70\"}}},\"notifyUri\":\"http://127.0.0.55:7777/smf\","
            "\"eventList\":[{\"eventType\":\"MULT_TRANS_ADD_CHANGE\",\"reportingMode\":\"CONTINUOUS\"}]}}", service_id);
    CHECK(receive_request("POST", MBS_SESSIONS "/contexts/subscriptions", body, NULL) == OGS_SBI_HTTP_STATUS_CREATED);

    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("3") "," TAI("4") "]}") == 0);
    CHECK(ESTABLISHMENT(9) != NULL);
    ACCEPTS(ESTABLISHMENT(9));
    CHECK(answer.status == OGS_SBI_HTTP_STATUS_NO_CONTENT && DELETION(7));
    mb_upf_accepts_all();
    json = sent_json(find_sent("POST", "http://127.0.0.55:7777/smf"));
    CHECK(jstr_is(json, "reportList.0.eventType", "MULT_TRANS_ADD_CHANGE"));
    CHECK(jnum_is(json, "reportList.0.multicastTransAddInfo.cTeid", c_teid[9]));
    cJSON_Delete(json);
    release_session();
}

/* === Restoration === */

/* The MB-UPF is asked to give again the multicast transport that it gave, and does not choose another one */
static bool asks_for_what_it_had(const pfcp_request_t *r)
{
    ogs_pfcp_mbsn4mbreq_flags_t flags;

    if (!r)
        return false;
    flags.value = *(uint8_t *)r->message->pfcp_session_establishment_request.mbs_session_n4mb_control_information
            .mbsn4mbreq_flags.data;
    return flags.restoration_indication && !flags.provide_lower_layer_ssm;
}

/* TS 23.527 V19.5.0 clause 8.2.2: the MBS session is restored at the MB-UPF that restarted, and the other one goes on */
static void test_restart_of_one(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    uint32_t was;

    create_session("BROADCAST", AREA(TAI("1") "," TAI("2") "," TAI("3")));
    mbs_sess = smf_mbs_upf_find_by_seid(seid[8])->mbs_sess;
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    amf_accepts("1", RAN("000001"), 0x11);
    amf_accepts("2", RAN("000002"), 0x12);
    mb_upf_accepts_all();
    was = c_teid[8];

    CHECK(smf_mbs_sess_restore_n4mb(smf_mbs_upf_find_by_seid(seid[8])) == OGS_OK);
    CHECK(num_of_pfcp_sent == 1 && asks_for_what_it_had(ESTABLISHMENT(8)));
    /* the other one is told of its tunnels meanwhile, and no Update is taken */
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("1") "]}") == OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR);
    mb_upf_accepts_all();
    CHECK(smf_mbs_sess_upfs_are_ready(mbs_sess) && was != 0);
    CHECK(!request_to_amf("POST", "1", CONTEXTS "/11/update"));
    release_session();
}

/* TS 23.527 V19.5.0 clause 8.2.3: another MB-UPF takes the TAIs of the one that failed, and only its AMFs are told */
static void test_failure_with_an_alternative(void)
{
    smf_mbs_upf_t *upf = NULL;

    create_session("BROADCAST", AREA(TAI("1") "," TAI("3") "," TAI("4")));
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    amf_accepts("1", RAN("000001"), 0x11);
    amf_accepts("2", RAN("000002"), 0x12);
    mb_upf_accepts_all();
    forget_sent();
    upf = smf_mbs_upf_find_by_seid(seid[9]);
    ogs_assert(upf);

    /* nothing else serves TAC 4 */
    CHECK(smf_mbs_node_failed(node_of(9)) == 0 && num_of_pfcp_sent == 0 && !upf->relocating);
    release_session();

    create_session("BROADCAST", AREA(TAI("1") "," TAI("3")));
    amfs_found("namf-mbs-bc", SEARCH_RESULT(AMF_1 "," AMF_2));
    amf_accepts("1", RAN("000001"), 0x11);
    amf_accepts("2", RAN("000002"), 0x12);
    mb_upf_accepts_all();
    forget_sent();
    {
        int from = smf_mbs_sess_upf_of_node(smf_mbs_upf_find_by_seid(seid[7])->mbs_sess, node_of(8)) ? 8 : 9, to = 17 - from;

        CHECK(smf_mbs_node_failed(node_of(from)) == 1);
        CHECK(num_of_pfcp_sent == 1 && ESTABLISHMENT(to) && !asks_for_what_it_had(ESTABLISHMENT(to)));
        mb_upf_accepts_all();
        CHECK(c_teid_of_transfer(request_to_amf("POST", "2", CONTEXTS "/22/update")) == c_teid[to]);
        CHECK(!request_to_amf("POST", "1", CONTEXTS "/11/update"));
    }
    release_session();
}

/* No MB-UPF serves by itself what the one that failed served */
static void test_failure_that_needs_two(void)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    create_session("MULTICAST", INGRESS SUBSCRIPTION AREA(TAI("2") "," TAI("3")));
    CHECK(seid[8] && smf_mbs_upf_find_by_seid(seid[8]));
    mbs_sess = smf_mbs_upf_find_by_seid(seid[8])->mbs_sess;
    CHECK(distribution_setup(AMF_ID("2"), RAN("000002"), 0x12) == 0);
    mb_upf_accepts_all();
    forget_sent();

    CHECK(smf_mbs_node_failed(node_of(8)) == 1);
    CHECK(num_of_pfcp_sent == 2 && ESTABLISHMENT(9) && ESTABLISHMENT(10) && smf_mbs_sess_upf_of_node(mbs_sess, node_of(9)) &&
            smf_mbs_sess_upf_of_node(mbs_sess, node_of(10)) && !smf_mbs_sess_upf_of_node(mbs_sess, node_of(8)));
    mb_upf_accepts_all();
    CHECK(smf_mbs_sess_upfs_are_ready(mbs_sess) && ogs_list_count(&mbs_sess->upf_list) == 2);
    CHECK(find_sent("POST", AF_NOTIFY) != NULL);
    /* the AMF is told of the one that serves it */
    CHECK(c_teid_of_update(request_to_amf("POST", "2", TRANSFER)) ==
            smf_mbs_sess_upf_of_amf(mbs_sess, AMF_ID("2"))->c_teid);
    forget_sent();

    /* the one that fails serves a part that the others serve too */
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("2") "," TAI("3") "," TAI("4") "]}") ==
            OGS_SBI_HTTP_STATUS_NO_CONTENT);
    mb_upf_accepts_all();
    CHECK(PATCH("/mbsServiceArea", "{\"taiList\":[" TAI("2") "," TAI("3") "]}") == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    mb_upf_accepts_all();
    CHECK(ogs_list_count(&mbs_sess->upf_list) == 2);
    release_session();
}

/* The two refuse: the MBS session cannot be served any more */
static void test_failure_that_is_not_restored(void)
{
    create_session("MULTICAST", AREA(TAI("2") "," TAI("3")));
    CHECK(smf_mbs_node_failed(node_of(8)) == 1 && num_of_pfcp_sent == 2);
    {
        bool nine_first = pfcp_sent[0].node == node_of(9);
        pfcp_request_t *relocation = &pfcp_sent[0], *addition = &pfcp_sent[1];

        CHECK(nine_first || relocation->node == node_of(10));
        ACCEPTS(relocation);
        CHECK(num_of_sessions() == 1);
        upf_answers(addition, OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
        CHECK(DELETION(upf_of(relocation)) && !DELETION(upf_of(addition)));
        ACCEPTS(DELETION(upf_of(relocation)));
    }
    CHECK(num_of_sessions() == 0);
    forget_pfcp_sent();
    forget_sent();
}

/* The MB-UPFs that were added serve all of the area of the one that takes over, before this one has answered: its PFCP session is
 * deleted when it has */
static void test_mb_upf_that_is_not_needed_when_it_answers(void)
{
    enum { ACCEPTED, REFUSED, NO_ANSWER, RELEASED, NUM_OF_ENDS } end;

    for (end = ACCEPTED; end < NUM_OF_ENDS; end++) {
        smf_mbs_sess_t *mbs_sess = NULL;
        pfcp_request_t *request = NULL;

        create_session("MULTICAST", AREA(TAI("6") "," TAI("7") "," TAI("8") "," TAI("9") "," TAI("A") "," TAI("B")));
        mbs_sess = smf_mbs_upf_find_by_seid(seid[10])->mbs_sess;
        CHECK(ogs_list_count(&mbs_sess->upf_list) == 1 && smf_mbs_node_failed(node_of(10)) == 1);
        request = ESTABLISHMENT(7);
        CHECK(num_of_pfcp_sent == 3 && request && mbs_sess->upf->relocating);
        ogs_assert(request);
        ACCEPTS(ESTABLISHMENT(8));
        CHECK(!smf_mbs_sess_upf_of_node(mbs_sess, node_of(7)) && ogs_list_count(&mbs_sess->upf_list) == 3);

        if (end == RELEASED) {
            receive_request("DELETE", session_uri, NULL, NULL);
            mb_upf_accepts_all();
            CHECK(num_of_sessions() == 0);
            forget_sent();
            continue;
        }
        if (end == NO_ANSWER) {
            request->answered = true;
            CHECK(smf_n4mb_handle_session_establishment_failure(smf_mbs_upf_find_by_seid(
                            be64toh(((ogs_pfcp_f_seid_t *)request->message->pfcp_session_establishment_request.cp_f_seid.data)->seid)),
                        NULL));
        } else {
            upf_answers(request, end == ACCEPTED ? OGS_PFCP_CAUSE_REQUEST_ACCEPTED : OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE);
        }
        CHECK((DELETION(7) != NULL) == (end == ACCEPTED));
        CHECK(num_of_sessions() == 1);
        mb_upf_accepts_all();
        CHECK(ogs_list_count(&mbs_sess->upf_list) == 2 && smf_mbs_sess_upfs_are_ready(mbs_sess));
        release_session();
    }
}

/* TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the unavailability of the NF service, and the requester may trigger an immediate re-selection of an alternative NF service based on this information.” */
static void test_no_mb_upf_in_service(void)
{
    int upf;

    /* those that are left do not serve the area */
    node_of(7)->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_will_associate;
    request_session("MULTICAST", AREA(TAI("1")));
    CHECK(is_refused("INSUFFICIENT_RESOURCES"));

    for (upf = 8; upf <= 10; upf++)
        node_of(upf)->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_will_associate;
    request_session("MULTICAST", AREA(TAI("2")));
    CHECK(is_refused("NF_SERVICE_FAILOVER"));
    for (upf = 7; upf <= 10; upf++)
        node_of(upf)->sm.state = (ogs_fsm_handler_t)smf_pfcp_state_associated;
    CHECK(num_of_pfcp_sent == 0 && num_of_sessions() == 0);
    create_session("MULTICAST", AREA(TAI("1")));
    release_session();
}

int main(void)
{
    if (smf_test_setup(test_config) != OGS_OK) {
        fprintf(stderr, "FAIL: cannot set up the SMF context\n");
        return 2;
    }

    test_create_and_release();
    test_refused_create();
    test_broadcast_transport_of_each_amf();
    test_context_that_goes_to_another_amf();
    test_tunnel_of_an_amf_that_failed();
    test_amfs_of_the_same_area();
    test_multicast_transport_of_each_amf();
    test_deactivation_before_the_release();
    test_node_that_the_amf_does_not_reach();
    test_context_update_that_fails();
    test_node_that_two_amfs_write_in_other_letters();
    test_mb_upf_that_does_not_answer();
    test_same_tunnel_that_one_leaves();
    test_mb_upf_that_changes_meanwhile();
    test_mb_upf_that_fails_meanwhile();
    test_updates_of_all();
    test_flow_that_an_mb_upf_does_not_remove();
    test_session_ambr();
    test_reports();
    test_area_that_needs_another_mb_upf();
    test_area_that_cannot_be_served();
    test_n19mb_of_another_first_mb_upf();
    test_restart_of_one();
    test_failure_with_an_alternative();
    test_failure_that_needs_two();
    test_failure_that_is_not_restored();
    test_mb_upf_that_is_not_needed_when_it_answers();
    test_no_mb_upf_in_service();
    test_policy_while_mb_upfs_are_pending();
    test_usage_of_the_rating_groups();

    printf("smf-mbs-upfs: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
