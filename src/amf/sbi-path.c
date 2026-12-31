/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#include "sbi-path.h"
#include "nas-path.h"
#include "ngap-path.h"
#include "nnrf-handler.h"
#include "namf-build.h"
#include "namf-handler.h"

/*
 * A target AMF of the Registration with AMF re-allocation registers a default notification subscription for the N1 message
 * notifications of the 5GMM class, with the callback URI of the N1MessageNotify of this AMF, at the NRF.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.2.2.3.5.2.
 */
bool amf_sbi_add_n1_default_notification_subscription(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;
    char *callback_uri = NULL;
    bool rc = false;

    ogs_assert(nf_instance);
    if (!amf_self()->reroute.accept)
        return false;

    if (!server || !nf_instance->id) {
        ogs_error("amf.reroute.accept: no SBI server or no NF instance id, no default notification subscription");
        return false;
    }

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_CALLBACK;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = nf_instance->id;
    header.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_N1_MESSAGE_NOTIFY;
    callback_uri = ogs_sbi_server_uri(server, &header);
    if (callback_uri) {
        rc = ogs_sbi_nf_instance_add_default_notification_subscription(nf_instance,
                OpenAPI_notification_type_N1_MESSAGES, callback_uri, OpenAPI_n1_message_class_5GMM);
        ogs_free(callback_uri);
    }
    return rc;
}

int amf_sbi_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_service_t *service = NULL;

    /* Initialize SELF NF instance */
    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    /* Build NF instance information. It will be transmitted to NRF. */
    ogs_sbi_nf_instance_build_default(nf_instance);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SMF);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_AMF);

    /* Build NF service information. It will be transmitted to NRF. */
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_namf_comm)) {
        service = ogs_sbi_nf_service_build_default(
                    nf_instance, OpenAPI_service_name_namf_comm);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                    service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AMF);
    }

    amf_sbi_add_n1_default_notification_subscription(nf_instance);

    /* Build NF service information. It will be transmitted to NRF.
     * TS 29.518 cl.5.3: Namf_EventExposure, with which an NF service consumer (e.g. the SMF for the UE presence in an
     * Area Of Interest) subscribes to the events of the UEs that the AMF serves. */
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_namf_evts)) {
        service = ogs_sbi_nf_service_build_default(
                    nf_instance, OpenAPI_service_name_namf_evts);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                    service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MB_SMF);
    }

    /* Build NF service information. It will be transmitted to NRF. */
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_namf_mbs_bc)) {
        service = ogs_sbi_nf_service_build_default(
                    nf_instance, OpenAPI_service_name_namf_mbs_bc);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                    service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MB_SMF);
        /* the AMFs of the AMF set keep copies of the contexts for one another (namf-mbs-set.c) */
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_AMF);
    }

    /* Build NF service information. It will be transmitted to NRF.
     * TS 29.518 cl.5.7.1: "This service enables an NF Service Consumer (e.g. MB-SMF) to request the
     * AMF to transfer MBS multicast related N2 message towards NG-RAN(s) serving a multicast MBS
     * session..." -- the multicast counterpart of Namf_MBSBroadcast above, same consumer (MB-SMF). */
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_namf_mbs_comm)) {
        service = ogs_sbi_nf_service_build_default(
                    nf_instance, OpenAPI_service_name_namf_mbs_comm);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                    service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MB_SMF);
    }

    /* Build NF service information. It will be transmitted to NRF.
     * Namf_MT carries EnableGroupReachability (TS 29.518 cl.5.4.2.4.1; the handler in namf-handler.c
     * carries the reading). Its consumer is the MB-SMF, so the AMF has to advertise namf-mt for the
     * MB-SMF's NF discovery to resolve it. */
    if (ogs_sbi_nf_service_is_available(OpenAPI_service_name_namf_mt)) {
        service = ogs_sbi_nf_service_build_default(
                    nf_instance, OpenAPI_service_name_namf_mt);
        ogs_assert(service);
        ogs_sbi_nf_service_add_version(
                    service, OGS_SBI_API_V1, OGS_SBI_API_V1_0_0, NULL);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_SMF);
        ogs_sbi_nf_service_add_allowed_nf_type(service, OpenAPI_nf_type_MB_SMF);
    }

    /* Initialize NRF NF Instance */
    nf_instance = ogs_sbi_self()->nrf_instance;
    if (nf_instance)
        ogs_sbi_nf_fsm_init(nf_instance);

    /* Setup Subscription-Data */
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_SEPP, OpenAPI_service_name_NULL);
    /* the AMFs of the AMF set: the contexts of a broadcast MBS session are copied to them, and taken over when one fails */
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_AMF, OpenAPI_service_name_NULL);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nausf_auth);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nudm_uecm);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nudm_sdm);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_npcf_am_policy_control);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nsmf_pdusession);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_NULL, OpenAPI_service_name_nnssf_nsselection);

    if (ogs_sbi_server_start_all(ogs_sbi_server_handler) != OGS_OK)
        return OGS_ERROR;

    return OGS_OK;
}

void amf_sbi_close(void)
{
    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();
}

bool amf_sbi_send_request(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact)
{
    ogs_assert(nf_instance);
    ogs_assert(xact);
    return ogs_sbi_send_request_to_nf_instance(nf_instance, xact);
}

int amf_ue_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_ue_t *amf_ue, void *data),
        amf_ue_t *amf_ue, int state, void *data)
{
    int r;
    int rv;
    ogs_sbi_xact_t *xact = NULL;
    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;

    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    ogs_assert(amf_ue);
    ogs_assert(build);

    if ((target_nf_type == OpenAPI_nf_type_AUSF ||
        target_nf_type == OpenAPI_nf_type_UDM) &&
        ogs_sbi_plmn_id_in_vplmn(&amf_ue->home_plmn_id) == true) {
        int i;

        if (!discovery_option) {
            discovery_option = ogs_sbi_discovery_option_new();
            ogs_assert(discovery_option);
        }

        ogs_sbi_discovery_option_add_target_plmn_list(
                discovery_option, &amf_ue->home_plmn_id);

        ogs_assert(ogs_local_conf()->num_of_serving_plmn_id);
        for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
            ogs_sbi_discovery_option_add_requester_plmn_list(
                    discovery_option, &ogs_local_conf()->serving_plmn_id[i]);
        }
    }

    xact = ogs_sbi_xact_add(
            amf_ue->id, &amf_ue->sbi, service_name, discovery_option,
            (ogs_sbi_build_f)build, amf_ue, data);
    if (!xact) {
        ogs_error("amf_ue_sbi_discover_and_send() failed");
        r = nas_5gs_send_gmm_reject_from_sbi(
                amf_ue, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return OGS_ERROR;
    }

    xact->state = state;

    rv = ogs_sbi_discover_and_send(xact);
    if (rv != OGS_OK) {
        ogs_error("amf_ue_sbi_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);
        r = nas_5gs_send_gmm_reject_from_sbi(
                amf_ue, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return rv;
    }

    return OGS_OK;
}

static void amf_sbi_xact_ctx_free(void *data)
{
    ogs_free(data);
}

int amf_sess_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(amf_sess_t *sess, void *data),
        ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data)
{
    int r;
    int rv;
    ogs_sbi_xact_t *xact = NULL;

    ogs_assert(service_name);
    ogs_assert(sess);
    ogs_assert(build);

/*
 * RAN-UE identifier currently associated with this session.
 *
 * NOTE:
 * This field represents the latest RAN UE NGAP ID known for the session.
 * It may change during procedures such as NG context release and
 * re-establishment.
 *
 * IMPORTANT:
 * - During SBI Client operations (e.g., AMF sending requests to SMF/PCF),
 *   the RAN-UE may change before the asynchronous SBI response arrives.
 *   To avoid using a stale or incorrect RAN-UE, the SBI transaction
 *   (ogs_sbi_xact_t) stores a snapshot in xact->user_data.
 *
 *   When handling SBI Client responses, the AMF MUST use the snapshot
 *   stored in the SBI transaction instead of this session field.
 *
 * - For SBI Server operations (e.g., Namf callbacks where the AMF
 *   receives requests from SMF), there is no transaction-specific
 *   snapshot. In such cases, the current session value (sess->ran_ue_id)
 *   is used.
 *
 * This design helps prevent RAN-UE mismatches observed in Issue #2839,
 * where concurrent UE procedures could result in NAS being sent to the
 * wrong RAN UE.
 */
    if (ran_ue) {
        sess->ran_ue_id = ran_ue->id;
    } else
        sess->ran_ue_id = OGS_INVALID_POOL_ID;

    xact = ogs_sbi_xact_add(
            sess->id, &sess->sbi, service_name, discovery_option,
            (ogs_sbi_build_f)build, sess, data);
    if (!xact) {
        ogs_error("amf_sess_sbi_discover_and_send() failed");
        r = nas_5gs_send_back_gsm_message(
                ran_ue, sess,
                OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return OGS_ERROR;
    }

    /* Bind per-xact AMF context */
    if (ran_ue) {
        amf_sbi_xact_ctx_t *ctx = NULL;

        ctx = ogs_calloc(1, sizeof(*ctx));
        ogs_assert(ctx);

        ctx->ran_ue_id = ran_ue->id;
        xact->user_data = ctx;
        xact->user_data_free = amf_sbi_xact_ctx_free;
    }

    xact->state = state;

    rv = ogs_sbi_discover_and_send(xact);
    if (rv != OGS_OK) {
        ogs_error("amf_sess_sbi_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);
        r = nas_5gs_send_back_gsm_message(
                ran_ue, sess,
                OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);
        return rv;
    }

    return OGS_OK;
}

/*
 * The MB-SMF of the session is looked for by the MBS Session ID of the entry and, when the NG-RAN node sent one, by its Area
 * Session ID, so that the NRF answers with the MB-SMF that serves them and not with any MB-SMF.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.1.2.
 */
ogs_sbi_discovery_option_t *amf_mbs_multicast_gnb_context_discovery_option(
        const amf_mbs_multicast_gnb_context_t *mc_ctx)
{
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;
    OpenAPI_tmgi_t *tmgi = NULL;
    bool ok;

    ogs_assert(mc_ctx);

    tmgi = ogs_sbi_build_tmgi((ogs_tmgi_t *)&mc_ctx->tmgi);
    if (!tmgi)
        return NULL;
    mbs_session_id = OpenAPI_mbs_session_id_create(tmgi, NULL, mc_ctx->nid ? ogs_strdup(mc_ctx->nid) : NULL);
    if (!mbs_session_id) {
        OpenAPI_tmgi_free(tmgi);
        return NULL;
    }

    discovery_option = ogs_sbi_discovery_option_new();
    ogs_assert(discovery_option);
    /* what ogs_sbi_xact_add() sets when it makes the option itself */
    OGS_SBI_FEATURES_SET(discovery_option->requester_features, OGS_SBI_NNRF_DISC_SERVICE_MAP);

    ok = ogs_sbi_discovery_option_set_mbs_session_id(discovery_option, mbs_session_id);
    OpenAPI_mbs_session_id_free(mbs_session_id);
    if (!ok) {
        ogs_sbi_discovery_option_free(discovery_option);
        return NULL;
    }
    if (mc_ctx->has_area_session_id)
        ogs_sbi_discovery_option_set_area_session_id(discovery_option, mc_ctx->area_session_id);

    return discovery_option;
}

int amf_mbs_multicast_gnb_context_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(void *context, void *data),
        amf_mbs_multicast_gnb_context_t *mc_ctx, void *data)
{
    int rv;
    ogs_sbi_xact_t *xact = NULL;

    ogs_assert(service_name);
    ogs_assert(mc_ctx);
    ogs_assert(build);

    xact = ogs_sbi_xact_add(
            mc_ctx->id, &mc_ctx->sbi, service_name, discovery_option,
            (ogs_sbi_build_f)build, mc_ctx, data);
    if (xact)
        rv = ogs_sbi_discover_and_send(xact);
    else
        rv = OGS_ERROR;

    if (rv != OGS_OK) {
        ogs_error("amf_mbs_multicast_gnb_context_sbi_discover_and_send() failed");
        if (xact)
            ogs_sbi_xact_remove(xact);
        amf_mbs_multicast_gnb_context_fail_update(mc_ctx);
        return rv;
    }

    return OGS_OK;
}

static int client_discover_cb(
        int status, ogs_sbi_response_t *response, void *data)
{
    int r, i, rv;
    ogs_sbi_message_t message;

    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_sbi_xact_t *xact = NULL;
    ogs_pool_id_t xact_id = OGS_INVALID_POOL_ID;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;
    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL;
    amf_sess_t *sess = NULL;

    ogs_pool_id_t ran_ue_id = OGS_INVALID_POOL_ID;

    ogs_sbi_discovery_option_t *v_discovery_option = NULL;

    int current_state, next_state = AMF_CREATE_SM_CONTEXT_NO_STATE;

    xact_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(xact_id >= OGS_MIN_POOL_ID && xact_id <= OGS_MAX_POOL_ID);

    xact = ogs_sbi_xact_find_by_id(xact_id);
    if (!xact) {
        ogs_error("SBI transaction has already been removed");
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    if (xact->user_data) {
        amf_sbi_xact_ctx_t *ctx = xact->user_data;

        if (ctx->ran_ue_id != OGS_INVALID_POOL_ID)
            ran_ue_id = ctx->ran_ue_id;
    }

    if (ran_ue_id >= OGS_MIN_POOL_ID && ran_ue_id <= OGS_MAX_POOL_ID)
        ran_ue = ran_ue_find_by_id(ran_ue_id);

    service_name = xact->service_name;
    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);
    requester_nf_type = xact->requester_nf_type;
    ogs_assert(requester_nf_type);
    discovery_option = xact->discovery_option;

    current_state = xact->state;
    ogs_assert(current_state);

    sess = amf_sess_find_by_id(xact->sbi_object_id);
    if (!sess) {
        ogs_error("Session has already been removed");
        ogs_sbi_xact_remove(xact);
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    ogs_assert(sess->sbi.type == OGS_SBI_OBJ_SESS_TYPE);
    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    if (!amf_ue) {
        ogs_error("UE(amf-ue) context has already been removed");
        ogs_sbi_xact_remove(xact);
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }
    if (!ran_ue) {
        ogs_error("[%s] NG context has already been removed", amf_ue->supi);
        ogs_sbi_xact_remove(xact);
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "client_discover_cb() failed [%d]", status);
        ogs_sbi_xact_remove(xact);
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    ogs_assert(response);

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        ogs_error("cannot parse HTTP response");
        r = nas_5gs_send_back_gsm_message(ran_ue, sess,
            OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        goto cleanup;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_error("NF-Discover failed [%d]", message.res_status);
        r = nas_5gs_send_back_gsm_message(ran_ue, sess,
            OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        goto cleanup;
    }

    if (!message.SearchResult) {
        ogs_error("No SearchResult");
        r = nas_5gs_send_back_gsm_message(ran_ue, sess,
            OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        goto cleanup;
    }
    if (!message.SearchResult->validity_period) {
        ogs_error("No SearchResult->validity_period");
        r = nas_5gs_send_back_gsm_message(ran_ue, sess,
            OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        goto cleanup;
    }
    if (!message.SearchResult->nf_instances) {
        ogs_error("No SearchResult->nf_instances");
        r = nas_5gs_send_back_gsm_message(ran_ue, sess,
            OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED, AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        goto cleanup;
    }

    ogs_nnrf_disc_handle_nf_discover_search_result(message.SearchResult);

    nf_instance = ogs_sbi_nf_instance_find_by_discovery_param(
                    target_nf_type, requester_nf_type, discovery_option);
    if (!nf_instance) {
        ogs_error("[%s:%d] (NF discover) No [%s]",
                    amf_ue->supi, sess->psi,
                    OpenAPI_service_name_ToString(service_name));
        r = nas_5gs_send_back_gsm_message(ran_ue, sess,
                OGS_5GMM_CAUSE_PAYLOAD_WAS_NOT_FORWARDED,
                AMF_NAS_BACKOFF_TIME);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        goto cleanup;
    }

    v_discovery_option = ogs_sbi_discovery_option_new();
    ogs_assert(v_discovery_option);

    ogs_sbi_discovery_option_add_snssais(v_discovery_option, &sess->s_nssai);
    ogs_sbi_discovery_option_set_dnn(v_discovery_option, sess->dnn);
    ogs_sbi_discovery_option_set_tai(v_discovery_option, &amf_ue->nr_tai);

    if (current_state == AMF_SMF_SELECTION_IN_VPLMN_IN_NON_ROAMING_OR_LBO) {
        OGS_SBI_SETUP_NF_INSTANCE(
                sess->sbi.service_name_array[service_name], nf_instance);

    } else if (current_state == AMF_SMF_SELECTION_IN_VPLMN_IN_HOME_ROUTED) {
        /* Home-Routed roaming */
        ogs_sbi_nf_instance_t *h_smf_instance = NULL;

        ogs_info("Home-Routed Roaming(VPLMN)");

        OGS_SBI_SETUP_NF_INSTANCE(
                sess->sbi.service_name_array[service_name], nf_instance);

        h_smf_instance = OGS_SBI_GET_NF_INSTANCE(
                sess->sbi.home_nsmf_pdusession);

        if (!h_smf_instance) {
            ogs_sbi_discovery_option_t *h_discovery_option =
                ogs_sbi_discovery_option_new();
            ogs_assert(h_discovery_option);

            ogs_sbi_discovery_option_add_snssais(
                    h_discovery_option, &sess->s_nssai);
            ogs_sbi_discovery_option_set_dnn(
                    h_discovery_option, sess->dnn);
            ogs_sbi_discovery_option_set_tai(
                    h_discovery_option, &amf_ue->nr_tai);

            ogs_sbi_discovery_option_add_target_plmn_list(
                    h_discovery_option, &amf_ue->home_plmn_id);

            ogs_assert(ogs_local_conf()->num_of_serving_plmn_id);
            for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
                ogs_sbi_discovery_option_add_requester_plmn_list(
                        h_discovery_option,
                        &ogs_local_conf()->serving_plmn_id[i]);
            }

            h_smf_instance = ogs_sbi_nf_instance_find_by_discovery_param(
                        target_nf_type, requester_nf_type, h_discovery_option);
            if (h_smf_instance) {
                ogs_info("H-SMF Instance [%s](LIST)", h_smf_instance->id);
                OGS_SBI_SETUP_NF_INSTANCE(
                        sess->sbi.home_nsmf_pdusession, h_smf_instance);
            } else
                ogs_info("No H-SMF Instance");

            ogs_sbi_discovery_option_free(h_discovery_option);
        } else
            ogs_info("H-SMF Instance [%s](SESSION)", h_smf_instance->id);

        if (h_smf_instance) {
            /* Both V-SMF and H-SMF Discovered */
            ogs_info("H-SMF Instance [%s]", h_smf_instance->id);
        } else {
            ogs_info("H-SMF not discovered");
            next_state = AMF_SMF_SELECTION_IN_HPLMN_IN_HOME_ROUTED;
        }
    } else if (current_state == AMF_SMF_SELECTION_IN_HPLMN_IN_HOME_ROUTED) {
        ogs_info("Home-Routed Roaming(HPLMN)");

        OGS_SBI_SETUP_NF_INSTANCE(sess->sbi.home_nsmf_pdusession, nf_instance);
    } else {
        ogs_fatal("Invalid current_state = %d", current_state);
        ogs_assert_if_reached();
    }

    if (next_state == AMF_SMF_SELECTION_IN_HPLMN_IN_HOME_ROUTED) {

        amf_nnssf_nsselection_param_t param;

        memset(&param, 0, sizeof(param));
        param.slice_info_for_pdu_session.presence = true;
        param.slice_info_for_pdu_session.snssai = &sess->s_nssai;
        param.slice_info_for_pdu_session.roaming_indication =
            OpenAPI_roaming_indication_HOME_ROUTED_ROAMING;
        param.slice_info_for_pdu_session.home_snssai = &sess->s_nssai;
        param.home_plmn_id = &amf_ue->home_plmn_id;
        param.tai = &amf_ue->nr_tai;

        /* No H-SMF Instance */
        ogs_info("H-SMF not discovered");
        r = amf_sess_sbi_discover_and_send(
                OpenAPI_service_name_nnssf_nsselection, NULL,
                amf_nnssf_nsselection_build_get, ran_ue, sess,
                AMF_SMF_SELECTION_IN_HPLMN_IN_HOME_ROUTED, &param);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

        ogs_sbi_discovery_option_free(v_discovery_option);

    } else if (next_state == AMF_CREATE_SM_CONTEXT_NO_STATE) {

        r = amf_sess_sbi_discover_and_send(
                service_name, v_discovery_option,
                amf_nsmf_pdusession_build_create_sm_context,
                ran_ue, sess, next_state, NULL);
        ogs_expect(r == OGS_OK);
        ogs_assert(r != OGS_ERROR);

    } else {
        ogs_error("Invalid NEXT state [%d]", next_state);
        ogs_assert_if_reached();
    }

    ogs_sbi_xact_remove(xact);

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    return OGS_OK;

cleanup:
    ogs_sbi_xact_remove(xact);

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);

    return OGS_ERROR;
}

int amf_sess_sbi_discover_by_nsi(
        ran_ue_t *ran_ue, amf_sess_t *sess,
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option, int state)
{
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(sess);
    client = sess->nssf.nrf.client;
    ogs_assert(client);
    ogs_assert(service_name);
    ogs_assert(state);

    ogs_warn("Try to discover by NsiInformation [%s]",
            OpenAPI_service_name_ToString(service_name));

    if (ran_ue) {
        sess->ran_ue_id = ran_ue->id;
    } else
        sess->ran_ue_id = OGS_INVALID_POOL_ID;

    xact = ogs_sbi_xact_add(
            sess->id, &sess->sbi,
            service_name, discovery_option, NULL, NULL, NULL);
    if (!xact) {
        ogs_error("ogs_sbi_xact_add() failed");
        return OGS_ERROR;
    }

    xact->request = amf_nnrf_disc_build_discover(
                sess->nssf.nrf_uri, xact->service_name, xact->discovery_option);
    if (!xact->request) {
        ogs_error("amf_nnrf_disc_build_discover() failed");
        ogs_sbi_xact_remove(xact);
        return OGS_ERROR;
    }

    /* Bind per-xact AMF context */
    if (ran_ue) {
        amf_sbi_xact_ctx_t *ctx = NULL;

        ctx = ogs_calloc(1, sizeof(*ctx));
        ogs_assert(ctx);

        ctx->ran_ue_id = ran_ue->id;
        xact->user_data = ctx;
        xact->user_data_free = amf_sbi_xact_ctx_free;
    }

    xact->state = state;

    return ogs_sbi_client_send_request(
            client, client_discover_cb, xact->request,
            OGS_UINT_TO_POINTER(xact->id)) == true ? OGS_OK : OGS_ERROR;
}

void amf_sbi_send_activating_session(
        ran_ue_t *ran_ue, amf_sess_t *sess, int state)
{
    amf_nsmf_pdusession_sm_context_param_t param;
    int r;

    ogs_assert(sess);

    memset(&param, 0, sizeof(param));
    param.upCnxState = OpenAPI_up_cnx_state_ACTIVATING;

    r = amf_sess_sbi_discover_and_send(
            OpenAPI_service_name_nsmf_pdusession, NULL,
            amf_nsmf_pdusession_build_update_sm_context,
            ran_ue, sess, state, &param);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);
}

void amf_sbi_send_deactivate_session(
        ran_ue_t *ran_ue, amf_sess_t *sess, int state, int group, int cause)
{
    amf_nsmf_pdusession_sm_context_param_t param;
    int r;

    ogs_assert(sess);

    /* the user plane resources of the PDU session over 3GPP access are released with the deactivation */
    sess->ma.up_3gpp = false;

    memset(&param, 0, sizeof(param));
    param.upCnxState = OpenAPI_up_cnx_state_DEACTIVATED;
    param.ngApCause.group = group;
    param.ngApCause.value = cause;
    param.ue_location = true;
    param.ue_timezone = true;

    r = amf_sess_sbi_discover_and_send(
            OpenAPI_service_name_nsmf_pdusession, NULL,
            amf_nsmf_pdusession_build_update_sm_context,
            ran_ue, sess, state, &param);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);
}

void amf_sbi_send_ma_release_3gpp(ran_ue_t *ran_ue, amf_sess_t *sess)
{
    amf_nsmf_pdusession_sm_context_param_t param;
    int r;

    ogs_assert(sess);

    memset(&param, 0, sizeof(param));
    param.ma_release_ind = OpenAPI_ma_release_indication_REL_MAPDU_OVER_3GPP;
    param.ue_location = true;
    param.ue_timezone = true;

    r = amf_sess_sbi_discover_and_send(
            OpenAPI_service_name_nsmf_pdusession, NULL,
            amf_nsmf_pdusession_build_update_sm_context,
            ran_ue, sess, AMF_UPDATE_SM_CONTEXT_MA_RELEASED, &param);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);
}

void amf_sbi_send_ma_release_non_3gpp(ran_ue_t *ran_ue, amf_sess_t *sess)
{
    amf_nsmf_pdusession_sm_context_param_t param;
    int r;

    ogs_assert(sess);

    memset(&param, 0, sizeof(param));
    param.ma_release_ind = OpenAPI_ma_release_indication_REL_MAPDU_OVER_N3GPP;
    param.ue_location = true;
    param.ue_timezone = true;

    r = amf_sess_sbi_discover_and_send(
            OpenAPI_service_name_nsmf_pdusession, NULL,
            amf_nsmf_pdusession_build_update_sm_context,
            ran_ue, sess, AMF_UPDATE_SM_CONTEXT_MA_RELEASED, &param);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);
}

void amf_sbi_send_deactivate_all_sessions(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue, int state, int group, int cause)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (SESSION_CONTEXT_IN_SMF(sess))
            amf_sbi_send_deactivate_session(ran_ue, sess, state, group, cause);
    }
}

static void amf_sbi_release_ran_ue_on_gnb_remove(
        amf_ue_t *amf_ue, ran_ue_t *ran_ue)
{
    ogs_assert(amf_ue);
    ogs_assert(ran_ue);

    amf_ue_deassociate_ran_ue(amf_ue, ran_ue);
    ran_ue_remove(ran_ue);

    /*
     * If the UE has already been registered, keep the AMF UE context
     * and let the mobile reachable timer handle implicit deregistration.
     *
     * If the UE is still in registration procedure, there is no valid
     * registered NAS context to keep. Since no SMF transaction is created
     * in this path, remove the AMF UE context immediately.
     */
    if (OGS_FSM_CHECK(&amf_ue->sm, gmm_state_registered)) {
        ogs_timer_start(amf_ue->mobile_reachable.timer,
                ogs_time_from_sec(amf_self()->time.t3512.value + 240));
    } else {
        amf_ue_remove(amf_ue);
    }
}

void amf_sbi_send_deactivate_all_ue_in_gnb(amf_gnb_t *gnb, int state)
{
    amf_ue_t *amf_ue = NULL;
    ran_ue_t *ran_ue = NULL, *ran_ue_next;

    ogs_list_for_each_safe(&gnb->ran_ue_list, ran_ue_next, ran_ue) {
        int old_xact_count = 0, new_xact_count = 0;

        amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);

        if (amf_ue) {
            old_xact_count = amf_sess_xact_count(amf_ue);

            amf_sbi_send_deactivate_all_sessions(
                ran_ue, amf_ue, state, NGAP_Cause_PR_radioNetwork,
                NGAP_CauseRadioNetwork_failure_in_radio_interface_procedure);

            new_xact_count = amf_sess_xact_count(amf_ue);

            if (old_xact_count == new_xact_count)
                amf_sbi_release_ran_ue_on_gnb_remove(amf_ue, ran_ue);
        } else {
            ogs_warn("amf_sbi_send_deactivate_all_ue_in_gnb()");
            ogs_warn("    RAN_UE_NGAP_ID[%lld] AMF_UE_NGAP_ID[%lld] State[%d]",
                (long long)ran_ue->ran_ue_ngap_id,
                (long long)ran_ue->amf_ue_ngap_id,
                state);

            if (state == AMF_REMOVE_S1_CONTEXT_BY_LO_CONNREFUSED ||
                state == AMF_REMOVE_S1_CONTEXT_BY_RESET_ALL) {
                ran_ue_remove(ran_ue);
            } else {
                /* At this point, it does not support other action */
                ogs_fatal("Invalid state [%d]", state);
                ogs_assert_if_reached();
            }
        }
    }
}

void amf_sbi_send_release_session(
        ran_ue_t *ran_ue, amf_sess_t *sess, int state, void *data)
{
    int r;

    ogs_assert(sess);

    r = amf_sess_sbi_discover_and_send(
            OpenAPI_service_name_nsmf_pdusession, NULL,
            amf_nsmf_pdusession_build_release_sm_context,
            ran_ue, sess, state, data);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    /* Prevent to invoke SMF for this session */
    CLEAR_SESSION_CONTEXT(sess);
}

void amf_sbi_send_release_all_sessions(
        ran_ue_t *ran_ue, amf_ue_t *amf_ue, int state, void *data)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (SESSION_CONTEXT_IN_SMF(sess))
            amf_sbi_send_release_session(ran_ue, sess, state, data);
    }
}

static int client_notify_cb(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv;
    ogs_sbi_message_t message;

    if (status != OGS_OK) {
        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "client_notify_cb() failed [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        ogs_error("cannot parse HTTP response");
        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_error("N1-N2-Message Transfer Failure Notification failed [%d]",
                message.res_status);

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

bool amf_sbi_send_n1_n2_failure_notify(
        amf_sess_t *sess, OpenAPI_n1_n2_message_transfer_cause_e cause)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(cause);
    ogs_assert(sess);
    client = sess->paging.client;
    ogs_assert(client);

    request = amf_nsmf_callback_build_n1_n2_failure_notify(sess, cause);
    if (!request) {
        ogs_error("amf_nsmf_callback_build_n1_n2_failure_notify() failed");
        return false;
    }

    rc = ogs_sbi_send_request_to_client(
            client, client_notify_cb, request, NULL);
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

/*
 * B-2: Namf_MBSBroadcast_ContextStatusNotify (TS 29.518 V18.14.0 cl.5.6.2.5). Sends to
 * mbs_context->notify_client -- see its own comment (context.h) for how that client is set up (the same
 * caller-supplied-URI idiom as sess->paging.client above), and amf_namf_build_mbs_broadcast_context_status_notify()
 * (namf-build.c) for what the request carries. Reuses client_notify_cb: cl.5.6.2.5 2a says the NF Service
 * Consumer returns "204 No Content" on success in the common case (no Broadcast Session Transport Request
 * Transfer IE in the notification, which this fork never sends), the same response client_notify_cb
 * already expects for N1N2MessageTransferFailureNotify.
 */
static bool send_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *ngran_gnb, OpenAPI_ngran_failure_indication_e indication)
{
    bool rc = true;
    int i;

    ogs_assert(mbs_context);

    if (!mbs_context->notify_client) {
        ogs_warn("MBS Broadcast ContextStatusNotify: no notify_client for this session, not sent");
        return false;
    }

    /* a notification is for one Area Session ID: a context that has several is notified for each of them, with the same
     * content, as the response of a NG-RAN node does not say which area it is for
     * Basis: 3GPP TS 29.518 V19.8.0, clause 5.6.2.5. */
    for (i = 0; i < amf_namf_mbs_notify_area_count(mbs_context); i++) {
        ogs_sbi_request_t *request = amf_namf_build_mbs_broadcast_context_status_notify_area(
                mbs_context, n2_info_list, operation_status, released_ind, ngran_gnb, indication, NULL, i);

        if (!request) {
            ogs_error("amf_namf_build_mbs_broadcast_context_status_notify_area() failed");
            rc = false;
            continue;
        }

        if (!ogs_sbi_send_request_to_client(mbs_context->notify_client, client_notify_cb, request, NULL)) {
            ogs_error("MBS Broadcast ContextStatusNotify: the request was not sent");
            rc = false;
        }

        ogs_sbi_request_free(request);
    }

    return rc;
}

bool amf_sbi_send_mbs_broadcast_context_status_notify(
        amf_mbs_context_t *mbs_context, ogs_list_t *n2_info_list, OpenAPI_operation_status_e operation_status,
        bool released_ind, const amf_gnb_t *required_release_gnb)
{
    return send_mbs_broadcast_context_status_notify(mbs_context, n2_info_list, operation_status, released_ind,
            required_release_gnb, OpenAPI_ngran_failure_indication_NG_RAN_REQUIRED_RELEASE);
}

bool amf_sbi_send_mbs_broadcast_ngran_event(
        amf_mbs_context_t *mbs_context, const amf_gnb_t *ngran_gnb, OpenAPI_ngran_failure_indication_e indication)
{
    ogs_list_t n2_info_list;

    ogs_list_init(&n2_info_list);
    return send_mbs_broadcast_context_status_notify(
            mbs_context, &n2_info_list, OpenAPI_operation_status_NULL, false, ngran_gnb, indication);
}

/* The answer to a Namf_MBSCommunication_Notify: TS 29.518 V19.8.0 table 6.6.5.2.3.1-3 gives "204 No Content" */
static int client_mbs_comm_notify_cb(int status, ogs_sbi_response_t *response, void *data)
{
    int rv;
    ogs_sbi_message_t message;

    if (status != OGS_OK) {
        ogs_log_message(status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "Namf_MBSCommunication Notify: the consumer could not be reached [%d]", status);
        return OGS_ERROR;
    }

    ogs_assert(response);

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        ogs_error("cannot parse HTTP response");
        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
        ogs_error("Namf_MBSCommunication Notify failed [%d]", message.res_status);

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
    return OGS_OK;
}

bool amf_sbi_send_mbs_comm_notify(const char *notify_uri, ogs_sbi_request_t *request)
{
    bool rc = false;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    ogs_assert(notify_uri);
    ogs_assert(request);

    /* the notification URI is the consumer's own, not a discovered NF: the client is made from it (as for the notifyUri of a
     * Broadcast context, amf_namf_set_mbs_context_notify_client()) */
    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)notify_uri) == false ||
            scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("Namf_MBSCommunication Notify: invalid notifyUri [%s]", notify_uri);
    } else {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            ogs_error("Namf_MBSCommunication Notify: ogs_sbi_client_add() failed for [%s]", notify_uri);
        else
            rc = ogs_sbi_send_request_to_client(client, client_mbs_comm_notify_cb, request, NULL);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    ogs_sbi_request_free(request);

    return rc;
}

int amf_sbi_parse_context_status_notify_response(ogs_sbi_message_t *message, ogs_sbi_response_t *response)
{
    char *uri = NULL;
    int rv;

    ogs_assert(message);
    ogs_assert(response);

    // The response carries the URI that was requested, the consumer's own: the resource is set from the request that
    // was made. The response is put back as it was.
    uri = response->h.uri;
    response->h.uri = (char *)"/" OGS_SBI_SERVICE_NAME_NAMF_MBS_BC "/" OGS_SBI_API_V1
        "/" OGS_SBI_RESOURCE_NAME_MBS_CONTEXT_STATUS_NOTIFY;
    rv = ogs_sbi_parse_response(message, response);
    response->h.uri = uri;

    return rv;
}

/* What the answer of the MB-SMF to a Broadcast Session Transport Request needs: the NG-RAN node that asked and the
 * session, which may be gone by then. */
typedef struct transport_request_s {
    ogs_pool_id_t gnb_id;
    ogs_tmgi_t tmgi;
    char *nid;
} transport_request_t;

static void transport_request_free(transport_request_t *request)
{
    if (request->tmgi.mbs_service_id)
        ogs_free(request->tmgi.mbs_service_id);
    if (request->nid)
        ogs_free(request->nid);
    ogs_free(request);
}

/*
 * TS 29.518 V18.14.0 clause 5.6.2.5 step 2a: "the MB-SMF shall return a "200 OK" with the ContextStatusNotification
 * Response containing one or more N2 MBS Session Management containers encapsulating a Broadcast Session Transport
 * Response Transfer IE or a Broadcast Session Transport Failure Transfer IE." Each becomes the answer to the NG-RAN
 * node that asked (TS 38.413 V18.8.0 clause 8.17.5); anything else, and a failure to reach the MB-SMF, is a BROADCAST
 * SESSION TRANSPORT FAILURE (clause 8.17.5.3).
 */
static int client_transport_cb(int status, ogs_sbi_response_t *response, void *data)
{
    transport_request_t *request = data;
    amf_gnb_t *gnb = NULL;
    ogs_sbi_message_t message;
    ogs_pkbuf_t *answers[OGS_SBI_MAX_NUM_OF_N2_MBS_SM_INFO];
    int i, count = 0;

    ogs_assert(request);

    gnb = amf_gnb_find_by_id(request->gnb_id);

    memset(&message, 0, sizeof(message));
    if (status == OGS_OK && response) {
        if (amf_sbi_parse_context_status_notify_response(&message, response) != OGS_OK)
            ogs_error("BROADCAST SESSION TRANSPORT: cannot parse the HTTP response of the MB-SMF");
        else if (message.res_status == OGS_SBI_HTTP_STATUS_OK && gnb)
            count = amf_namf_mbs_transport_answers(gnb, &request->tmgi, request->nid, &message, answers,
                    OGS_ARRAY_SIZE(answers));
        else if (message.res_status != OGS_SBI_HTTP_STATUS_OK)
            ogs_error("BROADCAST SESSION TRANSPORT: the MB-SMF answered [%d], not 200", message.res_status);
    } else if (status != OGS_DONE) {
        ogs_warn("BROADCAST SESSION TRANSPORT: the MB-SMF could not be reached [%d]", status);
    }

    if (!gnb) {
        ogs_warn("BROADCAST SESSION TRANSPORT: the NG-RAN node is gone");
    } else if (count > 0) {
        for (i = 0; i < count; i++)
            ngap_send_to_gnb(gnb, answers[i], NGAP_NON_UE_SIGNALLING);
    } else if (status != OGS_DONE) {
        amf_namf_send_transport_failure(gnb, &request->tmgi, request->nid, NGAP_Cause_PR_transport,
                NGAP_CauseTransport_transport_resource_unavailable);
    }

    ogs_sbi_message_free(&message);
    if (response)
        ogs_sbi_response_free(response);
    transport_request_free(request);
    return status == OGS_OK ? OGS_OK : OGS_ERROR;
}

bool amf_sbi_send_mbs_broadcast_transport_request(
        amf_mbs_context_t *mbs_context, amf_gnb_t *gnb, const uint8_t *transfer, size_t transfer_len)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;
    transport_request_t *data = NULL;
    amf_mbs_n2_info_t *n2_info = NULL;
    ogs_list_t n2_info_list;

    ogs_assert(mbs_context);
    ogs_assert(gnb);
    ogs_assert(transfer);

    if (!mbs_context->notify_client) {
        ogs_warn("MBS Broadcast ContextStatusNotify: no notify_client for this session, not sent");
        return false;
    }

    n2_info = amf_mbs_n2_info_create(gnb, OpenAPI_ngap_ie_type_BC_TRA_REQ, transfer, transfer_len);
    if (!n2_info)
        return false;
    ogs_list_init(&n2_info_list);
    ogs_list_add(&n2_info_list, n2_info);

    request = amf_namf_build_mbs_broadcast_context_status_notify(
            mbs_context, &n2_info_list, OpenAPI_operation_status_NULL, false, NULL);
    amf_mbs_n2_info_remove_all(&n2_info_list);
    if (!request) {
        ogs_error("amf_namf_build_mbs_broadcast_context_status_notify() failed");
        return false;
    }

    data = ogs_calloc(1, sizeof(*data));
    ogs_assert(data);
    data->gnb_id = gnb->id;
    data->tmgi.plmn_id = mbs_context->tmgi.plmn_id;
    data->tmgi.mbs_service_id = ogs_strdup(mbs_context->tmgi.mbs_service_id);
    ogs_assert(data->tmgi.mbs_service_id);
    if (mbs_context->nid) {
        data->nid = ogs_strdup(mbs_context->nid);
        ogs_assert(data->nid);
    }

    rc = ogs_sbi_send_request_to_client(mbs_context->notify_client, client_transport_cb, request, data);
    ogs_expect(rc == true);
    if (!rc)
        transport_request_free(data);

    ogs_sbi_request_free(request);

    return rc;
}

bool amf_ue_have_session_release_pending(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (amf_sess_have_session_release_pending(sess) == true)
            return true;
    }

    return false;
}

bool amf_sess_have_session_release_pending(amf_sess_t *sess)
{
    ogs_sbi_xact_t *xact = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->sbi.xact_list, xact) {
        if (xact->state == AMF_UPDATE_SM_CONTEXT_N1_RELEASED)
            return true;
        if (xact->state == AMF_UPDATE_SM_CONTEXT_N2_RELEASED)
            return true;
    }

    if (sess->n1_released == true)
        return true;
    if (sess->n2_released == true)
        return true;
    if (sess->resource_status == OpenAPI_resource_status_RELEASED)
        return true;

    return false;
}

/*
 * Sends UEReachabilityInfoNotify for every multicast MBS session this UE was being paged for, then
 * clears them, since once reported the UE is no longer pending for that session.
 *
 * TS 23.247 V18.8.0 cl.7.2.5.2 step 6: "Based on the received UE reachability Notification Address in
 * step 3, the AMF identifies and notifies the related SMF of the UE(s), which are reachable now and
 * the Location Information, by using the Namf_MT_UEReachabilityInfoNotify message."
 *
 * Called when the Service Request or the registration of the UE is accepted (nas-path.c).
 */
void amf_sbi_send_ue_reachability_info_notify(amf_ue_t *amf_ue)
{
    amf_mbs_reachability_t *reachability = NULL, *next = NULL;

    ogs_assert(amf_ue);

    if (!amf_ue->supi) {
        ogs_error("UEReachabilityInfoNotify: UE has no SUPI, not sent");
        amf_ue_remove_all_mbs_reachability(amf_ue);
        return;
    }

    ogs_list_for_each_safe(&amf_ue->mbs_reachability_list, next, reachability) {
        ogs_sbi_request_t *request = NULL;

        if (!reachability->client) {
            ogs_error("UEReachabilityInfoNotify: no client for [%s], not sent",
                    reachability->notify_uri);
            continue;
        }

        request = amf_namf_mt_build_ue_reachability_info_notify(
                reachability, amf_ue->supi);
        if (!request) {
            ogs_error("amf_namf_mt_build_ue_reachability_info_notify() failed");
            continue;
        }

        ogs_expect(true == ogs_sbi_send_request_to_client(
                    reachability->client, client_notify_cb, request, NULL));

        ogs_sbi_request_free(request);
    }

    amf_ue_remove_all_mbs_reachability(amf_ue);
}
