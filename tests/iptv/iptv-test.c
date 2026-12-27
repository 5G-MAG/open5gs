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

/*
 * IPTV from end to end: an AF configures the channels at the NEF, for a UE and for a group; the UE asks for them with IGMP and MLD in its PDU
 * session, and the UPF gives it only those that it may watch. The multicast comes from ogstun, as from the data network.
 */
#include "test-common.h"

#include <poll.h>
#include <net/if.h>
#include <curl/curl.h>

#define UDM "http://127.0.0.12:7777"
#define UDR "http://127.0.0.20:7777"
#define NEF "http://127.0.0.22:7777"    /* its northbound server */
#define CONFIGURATIONS NEF "/3gpp-iptvconfiguration/v1/tv-company/configurations"
#define TMGIS NEF "/3gpp-mbs-tmgi/v1"
#define MB_SMF "http://127.0.0.4:7777"
#define SUBSCRIPTIONS UDR "/nudr-dr/v1/application-data/subs-to-notify"
#define GROUP "band@example.org"

#define PORT 5004

/* === HTTP client === */

static size_t collect(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    ogs_pkbuf_t *body = userdata;
    size_t n = size * nmemb;

    if (ogs_pkbuf_tailroom(body) < (int)n)
        return 0;
    ogs_pkbuf_put_data(body, ptr, n);
    return n;
}

/* The status, 0 if there is no answer; the body of the answer, if it is asked for, is to be deleted */
static long http_as(const char *authorization, const char *method, const char *url, const char *type, const char *body, cJSON **answer)
{
    CURL *curl = curl_easy_init();
    struct curl_slist *headers = NULL;
    ogs_pkbuf_t *content = ogs_pkbuf_alloc(NULL, OGS_HUGE_LEN);
    char header[100];
    long status = 0;

    ogs_assert(curl && content);
    if (body) {
        ogs_snprintf(header, sizeof(header), "Content-Type: %s", type);
        headers = curl_slist_append(headers, header);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body);
    }
    headers = curl_slist_append(headers, "Accept: application/json");
    if (authorization)
        headers = curl_slist_append(headers, authorization);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
    curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_2_PRIOR_KNOWLEDGE);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, collect);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, content);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
    if (curl_easy_perform(curl) == CURLE_OK)
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    if (answer)
        *answer = cJSON_ParseWithLength((char *)content->data, content->len);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    ogs_pkbuf_free(content);
    return status;
}

static long http(const char *method, const char *url, const char *type, const char *body, cJSON **answer)
{
    char *authorization = test_oauth2_header(url);
    long status = http_as(authorization, method, url, type, body, answer);

    if (authorization)
        ogs_free(authorization);
    return status;
}

/* The AF creates a configuration; its URI, to be freed */
static char *configure(abts_case *tc, const char *who, const char *controls)
{
    char *body = ogs_msprintf("{%s,\"afAppId\":\"tv\",\"multiAccCtrls\":{%s},\"suppFeat\":\"0\"}", who, controls), *uri = NULL;
    cJSON *answer = NULL, *self;

    ABTS_INT_EQUAL(tc, 201, http("POST", CONFIGURATIONS, "application/json", body, &answer));
    self = cJSON_GetObjectItem(answer, "self");
    ABTS_TRUE(tc, cJSON_IsString(self));
    uri = ogs_strdup(cJSON_IsString(self) ? self->valuestring : CONFIGURATIONS);
    cJSON_Delete(answer);
    ogs_free(body);
    return uri;
}

static void change(abts_case *tc, const char *uri, const char *controls)
{
    char *body = ogs_msprintf("{\"multiAccCtrls\":{%s}}", controls);

    ABTS_INT_EQUAL(tc, 200, http("PATCH", uri, "application/merge-patch+json", body, NULL));
    ogs_free(body);
    ogs_msleep(300);
}

/* === Multicast === */

static struct {
    ogs_socknode_t *gtpu;
    test_bearer_t *qos_flow;
} n3;

static void send_ip(const uint8_t *packet, size_t len)
{
    ogs_gtp2_header_desc_t desc;
    ogs_pkbuf_t *pkbuf = ogs_pkbuf_alloc(NULL, len + OGS_GTPV1U_5GC_HEADER_LEN);

    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_GTPV1U_5GC_HEADER_LEN);
    ogs_pkbuf_put_data(pkbuf, packet, len);
    memset(&desc, 0, sizeof(desc));
    desc.type = OGS_GTPU_MSGTYPE_GPDU;
    desc.teid = n3.qos_flow->sess->upf_n3_teid;
    desc.pdu_type = OGS_GTP2_EXTENSION_HEADER_PDU_TYPE_UL_PDU_SESSION_INFORMATION;
    desc.qos_flow_identifier = n3.qos_flow->qfi;
    ogs_assert(test_gtpu_send(n3.gtpu, n3.qos_flow, &desc, pkbuf) == OGS_OK);
}

static uint16_t checksum(const uint8_t *data, size_t len, uint32_t sum)
{
    size_t i;

    for (i = 0; i + 1 < len; i += 2)
        sum += data[i] << 8 | data[i + 1];
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return ~sum;
}

static void put_checksum(uint8_t *p, uint16_t value)
{
    p[0] = value >> 8;
    p[1] = value;
}

#define TO_IN 3         /* CHANGE_TO_INCLUDE_MODE: with no sources, the UE leaves the group */
#define TO_EX 4         /* CHANGE_TO_EXCLUDE_MODE: with no sources, the UE joins the group */
#define ALLOW 5         /* ALLOW_NEW_SOURCES */

/* A report of IGMPv3 with one record, and with a source if it is not NULL */
static void igmp(int type, const char *group, const char *source)
{
    uint8_t p[24 + 8 + 12] = { 0x46, 0xc0, 0, 0, 0, 0, 0, 0, 1, IPPROTO_IGMP };
    size_t len = source ? sizeof(p) : sizeof(p) - 4;

    p[3] = len;
    memcpy(p + 12, &n3.qos_flow->sess->ue_ip.addr, 4);
    ogs_assert(inet_pton(AF_INET, "224.0.0.22", p + 16) == 1);
    p[20] = 0x94;
    p[21] = 4;
    p[24] = 0x22;
    p[31] = 1;
    p[32] = type;
    p[35] = source ? 1 : 0;
    ogs_assert(inet_pton(AF_INET, group, p + 36) == 1);
    if (source)
        ogs_assert(inet_pton(AF_INET, source, p + 40) == 1);
    put_checksum(p + 26, checksum(p + 24, len - 24, 0));
    put_checksum(p + 10, checksum(p, 24, 0));
    send_ip(p, len);
}

/* A report of MLDv2 with one record without sources */
static void mld(int type, const char *group)
{
    uint8_t p[40 + 8 + 8 + 20] = { 0x60, 0, 0, 0, 0, 36, 0, 1 };

    ogs_assert(inet_pton(AF_INET6, "fe80::2", p + 8) == 1);
    ogs_assert(inet_pton(AF_INET6, "ff02::16", p + 24) == 1);
    p[40] = IPPROTO_ICMPV6;
    p[42] = 5;          /* Router Alert, and PadN */
    p[43] = 2;
    p[46] = 1;
    p[48] = 143;
    p[55] = 1;
    p[56] = type;
    ogs_assert(inet_pton(AF_INET6, group, p + 60) == 1);
    put_checksum(p + 50, checksum(p + 8, 32, (uint16_t)~checksum(p + 48, 28, 28 + IPPROTO_ICMPV6)));
    send_ip(p, sizeof(p));
}

/* The data network sends a packet to the group */
static void send_multicast(const char *group)
{
    ogs_sockaddr_t to;
    struct ip_mreqn from = { .imr_ifindex = if_nametoindex("ogstun") };
    int family = strchr(group, ':') ? AF_INET6 : AF_INET, index = if_nametoindex("ogstun");
    int fd = socket(family, SOCK_DGRAM, 0);

    ogs_assert(fd >= 0);
    memset(&to, 0, sizeof(to));
    to.ogs_sa_family = family;
    to.ogs_sin_port = htobe16(PORT);
    if (family == AF_INET) {
        ogs_assert(inet_pton(family, group, &to.sin.sin_addr) == 1);
        ogs_assert(inet_pton(family, "10.45.0.1", &from.imr_address) == 1);
        ogs_assert(setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &from, sizeof(from)) == 0);
    } else {
        ogs_assert(inet_pton(family, group, &to.sin6.sin6_addr) == 1);
        ogs_assert(setsockopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &index, sizeof(index)) == 0);
    }
    ogs_assert(sendto(fd, group, strlen(group), 0, &to.sa, ogs_sockaddr_len(&to)) == (ssize_t)strlen(group));
    close(fd);
}

static int num_of_query;

/* How many times the group sent by send_multicast() arrives at the gNB */
static int receive(const char *group)
{
    struct pollfd fd = { .fd = n3.gtpu->sock->fd, .events = POLLIN };
    int num = 0;

    num_of_query = 0;
    while (poll(&fd, 1, 300) > 0) {
        ogs_pkbuf_t *pkbuf = test_gtpu_read(n3.gtpu);
        int len = ogs_gtpu_parse_header(NULL, pkbuf), text = strlen(group);
        const uint8_t *ip = pkbuf->data + (len > 0 ? len : 0);

        if (len > 0 && (int)pkbuf->len > len + text && !memcmp(pkbuf->data + pkbuf->len - text, group, text))
            num++;
        if (len > 0 && ((ip[0] >> 4 == 4 && ip[9] == IPPROTO_IGMP) || (ip[0] >> 4 == 6 && ip[6] == 0 && ip[40] == IPPROTO_ICMPV6)))
            num_of_query++;
        ogs_pkbuf_free(pkbuf);
    }
    return num;
}

static int delivered(const char *group)
{
    send_multicast(group);
    return receive(group);
}

/* === The UE === */

static void send_nas(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue, ogs_pkbuf_t *gmmbuf)
{
    ogs_pkbuf_t *sendbuf;

    ABTS_PTR_NOTNULL(tc, gmmbuf);
    sendbuf = testngap_build_uplink_nas_transport(test_ue, gmmbuf);
    ABTS_PTR_NOTNULL(tc, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, testgnb_ngap_send(ngap, sendbuf));
}

static void send_ngap(abts_case *tc, ogs_socknode_t *ngap, ogs_pkbuf_t *sendbuf)
{
    ABTS_PTR_NOTNULL(tc, sendbuf);
    ABTS_INT_EQUAL(tc, OGS_OK, testgnb_ngap_send(ngap, sendbuf));
}

static void receive_ngap(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    ogs_pkbuf_t *recvbuf = testgnb_ngap_read(ngap);

    ABTS_PTR_NOTNULL(tc, recvbuf);
    testngap_recv(test_ue, recvbuf);
}

static test_ue_t *ue_add(void)
{
    ogs_nas_5gs_mobile_identity_suci_t suci;
    test_ue_t *test_ue;

    memset(&suci, 0, sizeof(suci));
    suci.h.supi_format = OGS_NAS_5GS_SUPI_FORMAT_IMSI;
    suci.h.type = OGS_NAS_5GS_MOBILE_IDENTITY_SUCI;
    suci.routing_indicator2 = suci.routing_indicator3 = suci.routing_indicator4 = 0xf;
    suci.protection_scheme_id = OGS_PROTECTION_SCHEME_NULL;
    test_ue = test_ue_add_by_suci(&suci, "0000203190");
    ogs_assert(test_ue);
    test_ue->nr_cgi.cell_id = 0x40001;
    test_ue->nas.registration.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    test_ue->nas.registration.follow_on_request = 1;
    test_ue->nas.registration.value = OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL;
    test_ue->k_string = "465b5ce8b199b49faa5f0a2ee238a6bc";
    test_ue->opc_string = "e8ed289deba952e4283b54e88e6183ca";
    return test_ue;
}

static void register_ue(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    ogs_pkbuf_t *gmmbuf, *nasbuf;

    test_ue->registration_request_param.guti = 1;
    gmmbuf = testgmm_build_registration_request(test_ue, NULL, false, false);
    test_ue->registration_request_param.gmm_capability = 1;
    test_ue->registration_request_param.s1_ue_network_capability = 1;
    test_ue->registration_request_param.requested_nssai = 1;
    test_ue->registration_request_param.last_visited_registered_tai = 1;
    test_ue->registration_request_param.ue_usage_setting = 1;
    nasbuf = testgmm_build_registration_request(test_ue, NULL, false, false);
    send_ngap(tc, ngap, testngap_build_initial_ue_message(test_ue, gmmbuf, NGAP_RRCEstablishmentCause_mo_Signalling, false, true));
    receive_ngap(tc, ngap, test_ue);
    send_nas(tc, ngap, test_ue, testgmm_build_identity_response(test_ue));
    receive_ngap(tc, ngap, test_ue);
    send_nas(tc, ngap, test_ue, testgmm_build_authentication_response(test_ue));
    receive_ngap(tc, ngap, test_ue);
    send_nas(tc, ngap, test_ue, testgmm_build_security_mode_complete(test_ue, nasbuf));
    receive_ngap(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_InitialContextSetup, test_ue->ngap_procedure_code);
    send_ngap(tc, ngap, testngap_build_ue_radio_capability_info_indication(test_ue));
    send_ngap(tc, ngap, testngap_build_initial_context_setup_response(test_ue, false));
    send_nas(tc, ngap, test_ue, testgmm_build_registration_complete(test_ue));
    receive_ngap(tc, ngap, test_ue);
}

static test_sess_t *establish(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    test_sess_t *sess = test_sess_add_by_dnn_and_psi(test_ue, "internet", 5);

    ogs_assert(sess);
    sess->ul_nas_transport_param.request_type = OGS_NAS_5GS_REQUEST_TYPE_INITIAL;
    sess->ul_nas_transport_param.dnn = 1;
    sess->pdu_session_establishment_param.ssc_mode = 1;
    sess->pdu_session_establishment_param.epco = 1;
    send_nas(tc, ngap, test_ue, testgmm_build_ul_nas_transport(sess, OGS_NAS_PAYLOAD_CONTAINER_N1_SM_INFORMATION,
                testgsm_build_pdu_session_establishment_request(sess)));
    receive_ngap(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_PDUSessionResourceSetup, test_ue->ngap_procedure_code);
    send_ngap(tc, ngap, testngap_sess_build_pdu_session_resource_setup_response(sess));
    ogs_msleep(300);
    return sess;
}

static void deregister(abts_case *tc, ogs_socknode_t *ngap, test_ue_t *test_ue)
{
    send_nas(tc, ngap, test_ue, testgmm_build_de_registration_request(test_ue, 1, true, true));
    receive_ngap(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, NGAP_ProcedureCode_id_UEContextRelease, test_ue->ngap_procedure_code);
    send_ngap(tc, ngap, testngap_build_ue_context_release_complete(test_ue));
    ogs_msleep(300);
}

static int num_of_subscriptions(void)
{
    cJSON *list = NULL;
    long status = http("GET", SUBSCRIPTIONS, NULL, NULL, &list);
    int num = status == 200 ? cJSON_GetArraySize(list) : -1;

    cJSON_Delete(list);
    return num;
}

/* === The test === */

#define CONTROL(key, family, group, status) "\"" key "\":{\"multicast" family "Addr\":\"" group "\",\"accStatus\":\"" status "\"}"

static void test1_func(abts_case *tc, void *data)
{
    ogs_socknode_t *ngap;
    test_ue_t *test_ue = ue_add();
    test_sess_t *sess;
    char *for_group, *for_ue;

    ngap = testngap_client(1, AF_INET);
    ABTS_PTR_NOTNULL(tc, ngap);
    n3.gtpu = test_gtpu_server(1, AF_INET);
    ABTS_PTR_NOTNULL(tc, n3.gtpu);
    send_ngap(tc, ngap, testngap_build_ng_setup_request(0x4000, 22));
    receive_ngap(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_insert_ue(test_ue, test_db_new_simple(test_ue)));

    /* The UE is in the group, that the UDM gives an Internal Group ID */
    ABTS_INT_EQUAL(tc, 201, http("PUT", UDM "/nudm-pp/v1/mbs-group-membership/extgroupid-" GROUP, "application/json",
                "{\"multicastGroupMemb\":[\"msisdn-" TEST_MSISDN "\"]}", NULL));
    for_group = configure(tc, "\"exterGroupId\":\"" GROUP "\"", CONTROL("a", "V4", "239.1.1.1", "FULLY_ALLOWED") ","
            CONTROL("b", "V4", "239.1.1.2", "NO_ALLOWED") "," CONTROL("c", "V6", "ff1e::1", "FULLY_ALLOWED"));
    for_ue = configure(tc, "\"gpsi\":\"msisdn-" TEST_MSISDN "\"", CONTROL("a", "V4", "239.1.1.3", "PREVIEW_ALLOWED"));

    register_ue(tc, ngap, test_ue);
    sess = establish(tc, ngap, test_ue);
    n3.qos_flow = test_qos_flow_find_by_qfi(sess, 1);
    ogs_assert(n3.qos_flow);
    ABTS_INT_EQUAL(tc, 1, num_of_subscriptions());

    /* Only what the UE asks for and may watch */
    ABTS_INT_EQUAL(tc, 0, delivered("239.1.1.1"));
    igmp(TO_EX, "239.1.1.1", NULL);
    igmp(TO_EX, "239.1.1.2", NULL);
    igmp(TO_EX, "239.1.1.9", NULL);
    mld(TO_EX, "ff1e::1");
    ogs_msleep(100);
    ABTS_INT_EQUAL(tc, 1, delivered("239.1.1.1"));
    ABTS_INT_EQUAL(tc, 0, delivered("239.1.1.2"));
    ABTS_INT_EQUAL(tc, 0, delivered("239.1.1.9"));
    ABTS_INT_EQUAL(tc, 1, delivered("ff1e::1"));

    /* The other traffic is as always */
    ABTS_INT_EQUAL(tc, OGS_OK, test_gtpu_send_ping(n3.gtpu, n3.qos_flow, TEST_PING_IPV4));
    ogs_pkbuf_free(testgnb_gtpu_read(n3.gtpu));

    /* The AF changes the rights during the PDU session; the UPF asks the UE again what it wants */
    change(tc, for_group, CONTROL("a", "V4", "239.1.1.1", "NO_ALLOWED") "," CONTROL("b", "V4", "239.1.1.2", "FULLY_ALLOWED"));
    ABTS_INT_EQUAL(tc, 0, delivered("239.1.1.1"));
    ABTS_TRUE(tc, num_of_query > 0);
    igmp(TO_EX, "239.1.1.2", NULL);
    ogs_msleep(100);
    ABTS_INT_EQUAL(tc, 1, delivered("239.1.1.2"));

    /* The preview of 2 seconds ends */
    igmp(TO_EX, "239.1.1.3", NULL);
    ogs_msleep(100);
    ABTS_INT_EQUAL(tc, 1, delivered("239.1.1.3"));
    ogs_msleep(2000);
    ABTS_INT_EQUAL(tc, 0, delivered("239.1.1.3"));
    ABTS_INT_EQUAL(tc, 1, delivered("239.1.1.2"));

    /* A channel with its source */
    change(tc, for_ue, "\"d\":{\"srcIpv4Addr\":\"10.45.0.1\",\"multicastV4Addr\":\"232.1.1.1\",\"accStatus\":\"FULLY_ALLOWED\"}");
    igmp(ALLOW, "232.1.1.1", "10.45.0.2");
    ogs_msleep(100);
    ABTS_INT_EQUAL(tc, 0, delivered("232.1.1.1"));
    igmp(ALLOW, "232.1.1.1", "10.45.0.1");
    ogs_msleep(100);
    ABTS_INT_EQUAL(tc, 1, delivered("232.1.1.1"));

    /* The UE leaves the group, and it does not answer the queries */
    igmp(TO_IN, "239.1.1.2", NULL);
    ogs_msleep(2500);
    ABTS_INT_EQUAL(tc, 0, delivered("239.1.1.2"));
    ABTS_INT_EQUAL(tc, 1, delivered("ff1e::1"));

    /* Nothing remains for the UE after the PDU session */
    deregister(tc, ngap, test_ue);
    ABTS_INT_EQUAL(tc, 0, delivered("ff1e::1"));
    ABTS_INT_EQUAL(tc, 0, num_of_subscriptions());

    ABTS_INT_EQUAL(tc, 204, http("DELETE", for_group, NULL, NULL, NULL));
    ABTS_INT_EQUAL(tc, 204, http("DELETE", for_ue, NULL, NULL, NULL));
    ABTS_INT_EQUAL(tc, 204, http("DELETE", UDM "/nudm-pp/v1/mbs-group-membership/extgroupid-" GROUP, NULL, NULL, NULL));
    ogs_free(for_group);
    ogs_free(for_ue);
    ABTS_INT_EQUAL(tc, OGS_OK, test_db_remove_ue(test_ue));
    testgnb_gtpu_close(n3.gtpu);
    testgnb_ngap_close(ngap);
    test_ue_remove(test_ue);
}

/* An MBS service of the NEF, that asks the MB-SMF: the AF needs no token of the NRF, and the NEF has its own */
static void test2_func(abts_case *tc, void *data)
{
    cJSON *answer = NULL, *tmgis = NULL;
    char *text = NULL, *body = NULL;

    ABTS_INT_EQUAL(tc, 200, http("POST", TMGIS "/allocate", "application/json", "{\"afId\":\"tv-company\",\"tmgiParams\":{\"tmgiNumber\":2}}", &answer));
    tmgis = cJSON_GetObjectItem(cJSON_GetObjectItem(answer, "tmgiInfo"), "tmgiList");
    ABTS_INT_EQUAL(tc, 2, cJSON_GetArraySize(tmgis));
    text = cJSON_PrintUnformatted(tmgis);
    body = ogs_msprintf("{\"afId\":\"tv-company\",\"tmgis\":%s}", text ? text : "[]");
    ABTS_INT_EQUAL(tc, 204, http("POST", TMGIS "/deallocate", "application/json", body, NULL));
    ogs_free(body);
    cJSON_free(text);
    cJSON_Delete(answer);
}

/* TS 33.501 V19.7.0 clause 13.4.1.1.2: without a token, or with that of another service, no NF gives its services */
static void test3_func(abts_case *tc, void *data)
{
    static const struct {
        const char *url;
        const char *other;
    } cases[] = {
        { SUBSCRIPTIONS, UDR "/nudr-group-id-map/v1/nf-group-ids" },
        { UDM "/nudm-pp/v1/mbs-group-membership/extgroupid-" GROUP, UDM "/nudm-sdm/v2/shared-data" },
        { MB_SMF "/nmbsmf-tmgi/v1/tmgi", MB_SMF "/nmbsmf-mbssession/v1/mbs-sessions" },
        { "http://127.0.0.5:7777/namf-oam/v1/plmns", "http://127.0.0.5:7777/namf-comm/v1/ue-contexts" },
    };
    int i;

    if (!test_oauth2_is_enabled())
        return;
    for (i = 0; i < OGS_ARRAY_SIZE(cases); i++) {
        char *other = test_oauth2_header(cases[i].other);

        ABTS_INT_EQUAL(tc, 401, http_as(NULL, "GET", cases[i].url, NULL, NULL, NULL));
        ABTS_INT_EQUAL(tc, 403, http_as(other, "GET", cases[i].url, NULL, NULL, NULL));
        ogs_free(other);
    }
    ABTS_INT_EQUAL(tc, 200, http("GET", cases[OGS_ARRAY_SIZE(cases) - 1].url, NULL, NULL, NULL));
}

abts_suite *test_iptv(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, test1_func, NULL);
    abts_run_test(suite, test2_func, NULL);
    abts_run_test(suite, test3_func, NULL);

    return suite;
}
