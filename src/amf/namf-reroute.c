/*
 * Registration with AMF re-allocation: the Initial AMF (the RegistrationContextContainer, the N1MessageNotification, the
 * NSSF decision and the direct reroute) and the target AMF (the callback of the N1MessageNotify).
 * TS 23.502 clause 4.2.2.2.3, TS 29.518 clauses 5.2.2.3.5.2, 6.1.6.2.16 and 6.1.6.2.20.
 */

#include "namf-reroute.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "nnssf-build.h"
#include "nudm-handler.h"
#include "sbi-path.h"
#include "ngap-path.h"

OpenAPI_registration_context_container_t *amf_namf_comm_build_registration_context_container(
        ran_ue_t *ran_ue, OpenAPI_ue_context_t *ue_context)
{
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_global_ran_node_id_t *ran_node_id = NULL;
    OpenAPI_user_location_t *user_location = NULL;
    OpenAPI_nr_location_t *nr_location = NULL;
    amf_gnb_t *gnb = NULL;
    char buf[OGS_ADDRSTRLEN];
    char *ipv4 = NULL, *ipv6 = NULL;

    ogs_assert(ran_ue);

    if (!ue_context)
        return NULL;
    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    if (!gnb)
        return NULL;
    ran_node_id = amf_namf_build_gnb_ran_id(gnb);
    if (!ran_node_id)
        return NULL;

    user_location = ogs_calloc(1, sizeof(*user_location));
    ogs_assert(user_location);
    nr_location = ogs_sbi_build_nr_location(&ran_ue->saved.nr_tai, &ran_ue->saved.nr_cgi);
    ogs_assert(nr_location);
    user_location->nr_location = nr_location;

    /* The N2 address of the NG-RAN node, as the family of its association says */
    if (gnb->sctp.addr) {
        if (gnb->sctp.addr->ogs_sa_family == AF_INET)
            ipv4 = ogs_strdup(OGS_ADDR(gnb->sctp.addr, buf));
        else if (gnb->sctp.addr->ogs_sa_family == AF_INET6)
            ipv6 = ogs_strdup(OGS_ADDR(gnb->sctp.addr, buf));
    }

    container = ogs_calloc(1, sizeof(*container));
    ogs_assert(container);
    container->ue_context = ue_context;
    container->an_type = OpenAPI_access_type_3GPP_ACCESS;
    container->an_n2_ap_id = (int)ran_ue->ran_ue_ngap_id;
    container->ran_node_id = ran_node_id;
    container->initial_amf_name = ogs_strdup(amf_self()->amf_name);
    container->user_location = user_location;
    container->an_n2_ipv4_addr = ipv4;
    container->an_n2_ipv6_addr = ipv6;
    if (ran_ue->amf_ue_ngap_id != INVALID_UE_NGAP_ID) {
        container->is_initial_amf_n2_ap_id = true;
        container->initial_amf_n2_ap_id = (int)ran_ue->amf_ue_ngap_id;
    }

    /* The UE Context Request of the Initial UE Message, as the target AMF is to answer the 5G-AN with it.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.1.6.2.20. */
    if (ran_ue->ue_context_requested) {
        container->is_ue_context_request = true;
        container->ue_context_request = true;
    }

    /* The 5G-AN is an MBSR: mbsrNodeInd is true and iabNodeInd is absent. The Initial AMF does not keep the IAB Node
     * Indication of an IAB node that is not an MBSR, so iabNodeInd is not sent.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.1.6.2.20. */
    if (ran_ue->mobile_iab_node) {
        container->is_mbsr_node_ind = true;
        container->mbsr_node_ind = true;
    }

    return container;
}

OpenAPI_n1_message_notification_t *amf_namf_comm_build_n1_message_notification(
        ran_ue_t *ran_ue, OpenAPI_ue_context_t *ue_context, const char *n1_content_id)
{
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_n1_message_container_t *n1_container = NULL;
    OpenAPI_ref_to_binary_data_t *content = NULL;

    ogs_assert(n1_content_id);

    container = amf_namf_comm_build_registration_context_container(ran_ue, ue_context);
    if (!container)
        return NULL;

    content = OpenAPI_ref_to_binary_data_create(ogs_strdup(n1_content_id));
    ogs_assert(content);
    n1_container = OpenAPI_n1_message_container_create(OpenAPI_n1_message_class_5GMM, content, NULL, NULL);
    ogs_assert(n1_container);

    /* n1NotifySubscriptionId is absent when the Initial AMF forwards the NAS message to the target AMF.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.1.6.2.16. */
    return OpenAPI_n1_message_notification_create(NULL, n1_container, NULL, container, NULL, NULL,
            false, 0, NULL, NULL, NULL, NULL, 0);
}

/*
 * What the Initial AMF takes from the NSSF into the notification. The target AMF Set and the candidate AMFs are left out.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3 (step 7(A)).
 */
void amf_namf_comm_add_nssf_info(
        OpenAPI_n1_message_notification_t *notification, OpenAPI_authorized_network_slice_info_t *info)
{
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (!notification || !info || !notification->registration_ctxt_container)
        return;
    container = notification->registration_ctxt_container;

    /* The Allowed NSSAI of the access type of the container (3GPP access) */
    OpenAPI_list_for_each(info->allowed_nssai_list, node) {
        OpenAPI_allowed_nssai_t *allowed = node->data;

        if (allowed && allowed->access_type == OpenAPI_access_type_3GPP_ACCESS && !container->allowed_nssai) {
            container->allowed_nssai = OpenAPI_allowed_nssai_copy(NULL, allowed);
            break;
        }
    }

    if (info->configured_nssai && info->configured_nssai->count) {
        container->configured_nssai = OpenAPI_list_create();
        OpenAPI_list_for_each(info->configured_nssai, node)
            OpenAPI_list_add(container->configured_nssai, OpenAPI_configured_snssai_copy(NULL, node->data));
    }
    if (info->rejected_nssai_in_plmn && info->rejected_nssai_in_plmn->count) {
        container->rejected_nssai_in_plmn = OpenAPI_list_create();
        OpenAPI_list_for_each(info->rejected_nssai_in_plmn, node)
            OpenAPI_list_add(container->rejected_nssai_in_plmn, OpenAPI_snssai_copy(NULL, node->data));
    }
    if (info->rejected_nssai_in_ta && info->rejected_nssai_in_ta->count) {
        container->rejected_nssai_in_ta = OpenAPI_list_create();
        OpenAPI_list_for_each(info->rejected_nssai_in_ta, node)
            OpenAPI_list_add(container->rejected_nssai_in_ta, OpenAPI_snssai_copy(NULL, node->data));
    }
}

/***********************************************************************************************************************
 * The Initial AMF
 **********************************************************************************************************************/

/* The content id of the binary part with the Registration Request */
#define REROUTE_N1_CONTENT_ID "n1Msg"

bool amf_reroute_save_registration_request(amf_ue_t *amf_ue, ogs_nas_5gs_registration_request_t *registration_request)
{
    ogs_nas_5gs_message_t message;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(amf_ue);
    ogs_assert(registration_request);

    memset(&message, 0, sizeof(message));
    message.gmm.h.extended_protocol_discriminator = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GMM;
    message.gmm.h.message_type = OGS_NAS_5GS_REGISTRATION_REQUEST;
    message.gsm.h.extended_protocol_discriminator = OGS_NAS_EXTENDED_PROTOCOL_DISCRIMINATOR_5GMM;
    memcpy(&message.gmm.registration_request, registration_request, sizeof(*registration_request));

    pkbuf = ogs_nas_5gs_plain_encode(&message);
    if (!pkbuf) {
        ogs_error("[%s] The Registration Request cannot be kept in clear text", amf_ue->suci ? amf_ue->suci : "unknown");
        return false;
    }

    if (amf_ue->registration_request)
        ogs_pkbuf_free(amf_ue->registration_request);
    amf_ue->registration_request = pkbuf;
    return true;
}

/* What an asynchronous step of the reroute carries from step to step */
typedef struct reroute_s {
    ogs_pool_id_t amf_ue_id;
    ogs_sbi_discovery_option_t *discovery_option;       /* what the target AMF is found by */
    OpenAPI_n1_message_notification_t *notification;
    ogs_pkbuf_t *n1_message;                            /* the Registration Request in clear text */
} reroute_t;

static void reroute_free(reroute_t *reroute)
{
    if (!reroute)
        return;
    if (reroute->discovery_option)
        ogs_sbi_discovery_option_free(reroute->discovery_option);
    if (reroute->notification)
        OpenAPI_n1_message_notification_free(reroute->notification);
    if (reroute->n1_message)
        ogs_pkbuf_free(reroute->n1_message);
    ogs_free(reroute);
}

/* The Registration goes on in this AMF, as it did without the reroute */
static void reroute_failed(reroute_t *reroute)
{
    amf_ue_t *amf_ue = amf_ue_find_by_id(reroute->amf_ue_id);

    if (amf_ue)
        amf_nudm_sdm_am_data_continue(amf_ue, amf_ue->registration_state);
    reroute_free(reroute);
}

/*
 * The target AMF Set as the NSSF gives it: PLMN ID (three decimal digits MCC, two or three decimal digits MNC), AMF Region
 * Id (two hexadecimal digits) and AMF Set Id (three hexadecimal digits, ten bits).
 * Basis: 3GPP TS 29.531 V19.7.0, clause 6.1.6.2.2.
 */
static bool parse_target_amf_set(const char *text, ogs_plmn_id_t *plmn_id, uint8_t *region, uint16_t *set)
{
    char *copy = NULL, *save = NULL, *mcc, *mnc, *reg, *set_text;
    bool ok = false;
    size_t i;

    copy = ogs_strdup(text);
    ogs_assert(copy);
    mcc = strtok_r(copy, "-", &save);
    mnc = strtok_r(NULL, "-", &save);
    reg = strtok_r(NULL, "-", &save);
    set_text = strtok_r(NULL, "-", &save);
    if (!mcc || !mnc || !reg || !set_text || strtok_r(NULL, "-", &save))
        goto end;
    if (strlen(mcc) != 3 || (strlen(mnc) != 2 && strlen(mnc) != 3) || strlen(reg) != 2 || strlen(set_text) != 3)
        goto end;
    for (i = 0; i < 3; i++)
        if (!isdigit((unsigned char)mcc[i]))
            goto end;
    for (i = 0; i < strlen(mnc); i++)
        if (!isdigit((unsigned char)mnc[i]))
            goto end;
    for (i = 0; i < 2; i++)
        if (!isxdigit((unsigned char)reg[i]))
            goto end;
    for (i = 0; i < 3; i++)
        if (!isxdigit((unsigned char)set_text[i]))
            goto end;
    *set = (uint16_t)strtoul(set_text, NULL, 16);
    if (*set > 0x3ff)
        goto end;
    *region = (uint8_t)strtoul(reg, NULL, 16);
    ogs_plmn_id_build(plmn_id, (uint16_t)atoi(mcc), (uint16_t)atoi(mnc), (uint8_t)strlen(mnc));
    ok = true;
end:
    ogs_free(copy);
    return ok;
}

static bool this_amf_is_in_set(const ogs_plmn_id_t *plmn_id, uint8_t region, uint16_t set)
{
    int i;

    for (i = 0; i < amf_self()->num_of_served_guami; i++) {
        ogs_guami_t *guami = &amf_self()->served_guami[i];

        if (memcmp(&guami->plmn_id, plmn_id, sizeof(*plmn_id)) == 0 && ogs_amf_region_id(&guami->amf_id) == region &&
                ogs_amf_set_id(&guami->amf_id) == set)
            return true;
    }
    return false;
}

static bool this_amf_is_candidate(OpenAPI_list_t *candidate_amf_list)
{
    OpenAPI_lnode_t *node = NULL;
    const char *own = NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);

    OpenAPI_list_for_each(candidate_amf_list, node)
        if (node->data && own && strcmp(node->data, own) == 0)
            return true;
    return false;
}

/*
 * The NSSF names an AMF Set or candidate AMFs, and this AMF is not one of them.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3.
 */
static bool target_is_other_amf(OpenAPI_authorized_network_slice_info_t *info)
{
    ogs_plmn_id_t plmn_id;
    uint8_t region = 0;
    uint16_t set = 0;

    if (info->target_amf_set) {
        if (!parse_target_amf_set(info->target_amf_set, &plmn_id, &region, &set)) {
            ogs_error("Invalid targetAmfSet [%s]", info->target_amf_set);
            return false;
        }
        return !this_amf_is_in_set(&plmn_id, region, set);
    }
    if (info->candidate_amf_list && info->candidate_amf_list->count)
        return !this_amf_is_candidate(info->candidate_amf_list);
    return false;
}

/* The query of the NRF for the target AMF: the AMF Set, or the first candidate AMF that is not this one */
static ogs_sbi_discovery_option_t *build_target_option(OpenAPI_authorized_network_slice_info_t *info)
{
    ogs_sbi_discovery_option_t *option = ogs_sbi_discovery_option_new();
    ogs_plmn_id_t plmn_id;
    uint8_t region = 0;
    uint16_t set = 0;
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(option);
    if (info->target_amf_set) {
        if (!parse_target_amf_set(info->target_amf_set, &plmn_id, &region, &set)) {
            ogs_sbi_discovery_option_free(option);
            return NULL;
        }
        ogs_sbi_discovery_option_set_amf_region_id(option, region);
        ogs_sbi_discovery_option_set_amf_set_id(option, set);
        return option;
    }

    OpenAPI_list_for_each(info->candidate_amf_list, node) {
        const char *own = NF_INSTANCE_ID(ogs_sbi_self()->nf_instance);

        if (!node->data || (own && strcmp(node->data, own) == 0))
            continue;
        ogs_sbi_discovery_option_set_target_nf_instance_id(option, node->data);
        return option;
    }
    ogs_sbi_discovery_option_free(option);
    return NULL;
}

/*
 * The N1 notification URI of the target AMF that this AMF stores: the callback URI of its default notification subscription for
 * the notification type N1_MESSAGES and the N1 message class 5GMM, of an AMF that the query matches.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.2.2.3.5.2.
 */
static const char *find_target_uri(reroute_t *reroute)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        const char *uri = NULL;

        if (nf_instance == ogs_sbi_self()->nf_instance)
            continue;
        if (ogs_sbi_discovery_param_is_matched(nf_instance, OpenAPI_nf_type_AMF, OpenAPI_nf_type_AMF,
                    reroute->discovery_option) == false)
            continue;
        uri = ogs_sbi_nf_instance_default_notification_uri(nf_instance, OpenAPI_notification_type_N1_MESSAGES,
                OpenAPI_n1_message_class_5GMM);
        if (uri)
            return uri;
    }
    return NULL;
}

/* The UE is served by the target AMF from now on: the 5G-AN is told by that AMF, so nothing is released over N2 here */
static void reroute_done(reroute_t *reroute)
{
    amf_ue_t *amf_ue = amf_ue_find_by_id(reroute->amf_ue_id);
    ran_ue_t *ran_ue = NULL;

    if (amf_ue) {
        ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
        if (ran_ue)
            ran_ue_remove(ran_ue);
        amf_ue_remove(amf_ue);
    }
    reroute_free(reroute);
}

static int n1_message_notify_cb(int status, ogs_sbi_response_t *response, void *data)
{
    reroute_t *reroute = data;
    bool accepted = false;

    ogs_assert(reroute);
    if (status != OGS_OK) {
        if (status != OGS_DONE)
            ogs_warn("Namf_Communication N1MessageNotify: the target AMF could not be reached [%d]", status);
        reroute_failed(reroute);
        return OGS_ERROR;
    }
    ogs_assert(response);
    accepted = (response->status == OGS_SBI_HTTP_STATUS_NO_CONTENT);
    if (!accepted)
        ogs_warn("Namf_Communication N1MessageNotify: the target AMF answered [%d]", response->status);
    ogs_sbi_response_free(response);

    if (accepted)
        reroute_done(reroute);
    else
        reroute_failed(reroute);
    return accepted ? OGS_OK : OGS_ERROR;
}

/* The POST of the N1MessageNotification (JSON) and the Registration Request (binary) to the N1 notification URI of the target AMF */
static int send_n1_message_notify(reroute_t *reroute, const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    bool rc;

    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) == true &&
            scheme != OpenAPI_uri_scheme_NULL && (addr || addr6 || fqdn)) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    if (!client) {
        ogs_error("Invalid N1 notification URI [%s]", uri);
        return OGS_ERROR;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)uri;
    message.N1MessageNotification = reroute->notification;
    message.part[0].content_id = (char *)REROUTE_N1_CONTENT_ID;
    message.part[0].content_type = (char *)OGS_SBI_CONTENT_5GNAS_TYPE;
    message.part[0].pkbuf = reroute->n1_message;
    message.num_of_part = 1;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    if (!request) {
        ogs_error("Namf_Communication N1MessageNotify: ogs_sbi_build_request() failed");
        return OGS_ERROR;
    }
    rc = ogs_sbi_send_request_to_client(client, n1_message_notify_cb, request, reroute);
    ogs_sbi_request_free(request);
    return rc == true ? OGS_OK : OGS_ERROR;
}

/* The answer of the NRF to the discovery of the target AMF: the AMF is stored, and the notification goes to it */
static int target_discover_cb(int status, ogs_sbi_response_t *response, void *data)
{
    reroute_t *reroute = data;
    ogs_sbi_message_t message;
    const char *uri = NULL;
    int rv;

    ogs_assert(reroute);
    if (status != OGS_OK) {
        if (status != OGS_DONE)
            ogs_warn("Nnrf_NFDiscovery of the target AMF failed [%d]", status);
        reroute_failed(reroute);
        return OGS_ERROR;
    }
    ogs_assert(response);

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK || message.res_status != OGS_SBI_HTTP_STATUS_OK || !message.SearchResult ||
            !message.SearchResult->validity_period || !message.SearchResult->nf_instances) {
        ogs_error("Nnrf_NFDiscovery of the target AMF: no usable SearchResult [%d]", rv == OGS_OK ? message.res_status : 0);
        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        reroute_failed(reroute);
        return OGS_ERROR;
    }

    ogs_nnrf_disc_handle_nf_discover_search_result(message.SearchResult);
    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    uri = find_target_uri(reroute);
    if (!uri || send_n1_message_notify(reroute, uri) != OGS_OK) {
        ogs_warn("No target AMF with an N1 notification URI, the Registration goes on in this AMF");
        reroute_failed(reroute);
        return OGS_ERROR;
    }
    return OGS_OK;
}

/*
 * The Initial AMF forwards the Registration Request directly: the target AMF is found among the AMFs that this one stores, and
 * otherwise at the NRF, and the notification is sent to the N1 notification URI of its default notification subscription.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.2.2.3.5.2.
 */
static int start_direct_reroute(amf_ue_t *amf_ue, OpenAPI_authorized_network_slice_info_t *info)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    OpenAPI_ue_context_t *ue_context = NULL;
    reroute_t *reroute = NULL;
    const char *uri = NULL;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_client_t *nrf_client = NULL, *scp_client = NULL;

    if (!ran_ue || !amf_ue->registration_request)
        return OGS_ERROR;

    reroute = ogs_calloc(1, sizeof(*reroute));
    ogs_assert(reroute);
    reroute->amf_ue_id = amf_ue->id;

    reroute->discovery_option = build_target_option(info);
    if (!reroute->discovery_option) {
        reroute_free(reroute);
        return OGS_ERROR;
    }

    ue_context = amf_namf_comm_build_ue_context(amf_ue);
    if (!ue_context) {
        reroute_free(reroute);
        return OGS_ERROR;
    }
    reroute->notification = amf_namf_comm_build_n1_message_notification(ran_ue, ue_context, REROUTE_N1_CONTENT_ID);
    if (!reroute->notification) {
        OpenAPI_ue_context_free(ue_context);
        reroute_free(reroute);
        return OGS_ERROR;
    }
    amf_namf_comm_add_nssf_info(reroute->notification, info);
    reroute->n1_message = ogs_pkbuf_copy(amf_ue->registration_request);
    ogs_assert(reroute->n1_message);

    uri = find_target_uri(reroute);
    if (uri) {
        if (send_n1_message_notify(reroute, uri) != OGS_OK) {
            reroute_free(reroute);
            return OGS_ERROR;
        }
        return OGS_OK;
    }

    /* The target AMF is not stored: the NRF is asked for the AMF Set (or the candidate AMF).
     * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3 (step 6a). */
    nrf_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);
    scp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    if (!nrf_client && !scp_client) {
        ogs_error("The target AMF is not known and there is no NRF to ask");
        reroute_free(reroute);
        return OGS_ERROR;
    }
    request = ogs_nnrf_disc_build_discover(OpenAPI_nf_type_AMF, OpenAPI_nf_type_AMF, reroute->discovery_option);
    if (!request) {
        reroute_free(reroute);
        return OGS_ERROR;
    }
    if (ogs_sbi_send_request_to_nrf(OpenAPI_service_name_nnrf_disc, reroute->discovery_option, target_discover_cb,
                request, reroute) != true) {
        ogs_sbi_request_free(request);
        reroute_free(reroute);
        return OGS_ERROR;
    }
    ogs_sbi_request_free(request);
    return OGS_OK;
}

bool amf_reroute_consult_nssf(amf_ue_t *amf_ue, int state)
{
    ogs_sbi_xact_t *xact = NULL;

    ogs_assert(amf_ue);

    /* Only the Registration Request of a UE that is not registered here (initial registration) is rerouted */
    if (!amf_self()->reroute.nssf || !amf_ue->registration_request ||
            amf_ue->nas.message_type != OGS_NAS_5GS_REGISTRATION_REQUEST ||
            amf_ue->nas.registration.value != OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL ||
            !amf_ue->requested_nssai.num_of_s_nssai)
        return false;

    /* Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3 (step 4a). */
    if (!amf_ue_requested_slice_not_served(amf_ue))
        return false;

    xact = ogs_sbi_xact_add(amf_ue->id, &amf_ue->sbi, OpenAPI_service_name_nnssf_nsselection, NULL,
            (ogs_sbi_build_f)amf_nnssf_nsselection_build_get_registration, amf_ue, NULL);
    if (!xact) {
        ogs_error("[%s] ogs_sbi_xact_add() failed, the Registration goes on in this AMF", amf_ue->supi);
        return false;
    }
    xact->state = AMF_NSSF_SELECTION_FOR_REGISTRATION;
    amf_ue->registration_state = state;

    if (ogs_sbi_discover_and_send(xact) != OGS_OK) {
        ogs_error("[%s] The NSSF cannot be asked, the Registration goes on in this AMF", amf_ue->supi);
        ogs_sbi_xact_remove(xact);
        return false;
    }
    return true;
}

void amf_reroute_handle_nssf_answer(amf_ue_t *amf_ue, ogs_sbi_message_t *recvmsg)
{
    ogs_assert(amf_ue);
    ogs_assert(recvmsg);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK || !recvmsg->AuthorizedNetworkSliceInfo) {
        ogs_warn("[%s] Nnssf_NSSelection_Get answered [%d], the Registration goes on in this AMF", amf_ue->supi,
                recvmsg->res_status);
    } else if (target_is_other_amf(recvmsg->AuthorizedNetworkSliceInfo)) {
        if (start_direct_reroute(amf_ue, recvmsg->AuthorizedNetworkSliceInfo) == OGS_OK)
            return;
        ogs_warn("[%s] The Registration Request cannot be forwarded, it goes on in this AMF", amf_ue->supi);
    }

    amf_nudm_sdm_am_data_continue(amf_ue, amf_ue->registration_state);
}

/***********************************************************************************************************************
 * The target AMF
 **********************************************************************************************************************/

static amf_gnb_t *find_gnb_by_ran_node_id(OpenAPI_global_ran_node_id_t *ran_node_id)
{
    amf_gnb_t *gnb = NULL;

    ogs_list_for_each(&amf_self()->gnb_list, gnb)
        if (amf_namf_ran_id_is_gnb(gnb, ran_node_id))
            return gnb;
    return NULL;
}

#define N1_NOTIFY_REFUSE(__status, __detail) do { \
        ogs_error("Namf_Communication N1MessageNotify refused: %s", __detail); \
        ogs_assert(true == ogs_sbi_server_send_error(stream, __status, recvmsg, "N1MessageNotify refused", __detail, \
                    NULL)); \
        return; \
    } while (0)

/*
 * The target AMF takes the Registration Request of the notification as the Initial UE Message of the UE at the NG-RAN node that
 * the notification names, and tells that node the AMF name of the Initial AMF with the first message.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3 (step 8).
 */
void amf_namf_callback_handle_n1_message_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_n1_message_notification_t *notification = NULL;
    OpenAPI_registration_context_container_t *container = NULL;
    OpenAPI_n1_message_container_t *n1_container = NULL;
    ogs_pkbuf_t *n1_message = NULL;
    amf_gnb_t *gnb = NULL;
    ran_ue_t *ran_ue = NULL;
    ogs_5gs_tai_t tai;
    ogs_nr_cgi_t nr_cgi;
    NGAP_NAS_PDU_t nas_pdu;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_POST) != 0)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Only POST is implemented");

    if (!amf_self()->reroute.accept)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "This AMF does not accept a Registration with AMF re-allocation");

    notification = recvmsg->N1MessageNotification;
    if (!notification || !notification->n1_message_container || !notification->n1_message_container->n1_message_content ||
            !notification->n1_message_container->n1_message_content->content_id)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No N1MessageNotification with an N1 message");
    n1_container = notification->n1_message_container;

    if (n1_container->n1_message_class != OpenAPI_n1_message_class_5GMM)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "The N1 message class is not 5GMM");

    container = notification->registration_ctxt_container;
    if (!container || !container->ran_node_id || !container->user_location || !container->user_location->nr_location ||
            !container->initial_amf_name)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "No usable registrationCtxtContainer");

    n1_message = ogs_sbi_find_part_by_content_id(recvmsg, n1_container->n1_message_content->content_id);
    if (!n1_message)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The N1 message part is missing");

    gnb = find_gnb_by_ran_node_id(container->ran_node_id);
    if (!gnb)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "The NG-RAN node is not connected to this AMF");

    if (!ogs_sbi_parse_nr_location(&tai, &nr_cgi, container->user_location->nr_location))
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The user location is not an NR location");

    if (ran_ue_find_by_ran_ue_ngap_id(gnb, (uint64_t)container->an_n2_ap_id))
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "The RAN UE NGAP ID is in use");

    ran_ue = ran_ue_add(gnb, (uint64_t)container->an_n2_ap_id);
    if (!ran_ue)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "No RAN UE context can be added");

    /* What the Initial UE Message of the NG-RAN node would have given */
    memcpy(&ran_ue->saved.nr_tai, &tai, sizeof(tai));
    memcpy(&ran_ue->saved.nr_cgi, &nr_cgi, sizeof(nr_cgi));
    ran_ue->saved.nr_cgi_gnb_id_length = gnb->gnb_id_bit_length;
    if (container->is_ue_context_request && container->ue_context_request)
        ran_ue->ue_context_requested = true;
    if (container->is_mbsr_node_ind && container->mbsr_node_ind)
        ran_ue->mobile_iab_node = true;
    ran_ue->initial_amf_name = ogs_strdup(container->initial_amf_name);
    ogs_assert(ran_ue->initial_amf_name);

    memset(&nas_pdu, 0, sizeof(nas_pdu));
    nas_pdu.buf = n1_message->data;
    nas_pdu.size = n1_message->len;
    if (ngap_send_to_nas(ran_ue, NGAP_ProcedureCode_id_InitialUEMessage, &nas_pdu) != OGS_OK)
        N1_NOTIFY_REFUSE(OGS_SBI_HTTP_STATUS_FORBIDDEN, "The Registration Request cannot be processed");

    ogs_assert(true == ogs_sbi_send_http_status_no_content(stream));
}
