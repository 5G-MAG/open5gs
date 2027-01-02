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

#include "mbs-pcf.h"
#include "mbs-legs.h"
#include "mbs-pcc.h"
#include "mbs-redirect.h"
#include "mbs-http.h"
#include "n4mb-build.h"
#include "pfcp-path.h"
#include "mbs-chf.h"
#include "nmbsmf-handler.h"
#include "sbi-path.h"
#include "event.h"

/* TS 29.537 V18.x clause 5.2.2.2.2 (Create), 5.2.2.3.2 (Update), 5.2.2.4.2 (Delete) */

void smf_mbs_pcf_classify(smf_mbs_pcf_op_e op, int pcf_status, const char *pcf_cause,
        smf_mbs_pcf_failure_action_e failure_action, smf_mbs_pcf_answer_t *answer)
{
    ogs_assert(answer);
    memset(answer, 0, sizeof(*answer));

    if ((op == SMF_MBS_PCF_OP_CREATE && pcf_status == OGS_SBI_HTTP_STATUS_CREATED) ||
            ((op == SMF_MBS_PCF_OP_UPDATE || op == SMF_MBS_PCF_OP_REPORT || op == SMF_MBS_PCF_OP_GET) &&
                pcf_status == OGS_SBI_HTTP_STATUS_OK) ||
            (op == SMF_MBS_PCF_OP_DELETE && pcf_status == OGS_SBI_HTTP_STATUS_NO_CONTENT)) {
        answer->outcome = SMF_MBS_PCF_OUTCOME_OK;
        return;
    }

    answer->outcome = SMF_MBS_PCF_OUTCOME_REJECT;
    if (!pcf_cause)
        pcf_cause = "";

    if (pcf_status == OGS_SBI_HTTP_STATUS_BAD_REQUEST) {
        /* TS 29.532 V18.6.0 table 6.2.3.2.3.1-3, 400: "INVALID_MBS_SERVICE_INFO, ... e.g. if the PCF rejected the
         * creation or update of an MBS Policy Association with the same error" (and the same for the two others) */
        if (!strcmp(pcf_cause, NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO)) {
            answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            answer->cause = NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO;
            answer->title = "Invalid MBS service information";
            return;
        }
        if (!strcmp(pcf_cause, NMBSMF_MBSSESSION_FILTER_RESTRICTIONS_NOT_RESPECTED)) {
            answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            answer->cause = NMBSMF_MBSSESSION_FILTER_RESTRICTIONS_NOT_RESPECTED;
            answer->title = "Filter restrictions not respected";
            return;
        }
        if (!strcmp(pcf_cause, NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS)) {
            answer->status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
            answer->cause = NMBSMF_MBSSESSION_ERROR_INPUT_PARAMETERS;
            answer->title = "Error input parameters";
            return;
        }
    } else if (pcf_status == OGS_SBI_HTTP_STATUS_FORBIDDEN) {
        if (!strcmp(pcf_cause, NMBSMF_MBSSESSION_MBS_SERVICE_INFO_NOT_AUTHORIZED)) {
            answer->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
            answer->cause = NMBSMF_MBSSESSION_MBS_SERVICE_INFO_NOT_AUTHORIZED;
            answer->title = "MBS service information not authorized";
            return;
        }
        if (!strcmp(pcf_cause, NMBSMF_MBSSESSION_MBS_POLICY_CONTEXT_DENIED)) {
            /* TS 29.537 cl. 5.2.2.2.2: "At the reception of this error code and based on the internally configured
             * failure actions, the NF service consumer may reject or allow" */
            if (failure_action == SMF_MBS_PCF_FAILURE_ACTION_ALLOW) {
                answer->outcome = SMF_MBS_PCF_OUTCOME_ALLOW;
                return;
            }
            answer->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
            answer->cause = NMBSMF_MBSSESSION_MBS_POLICY_CONTEXT_DENIED;
            answer->title = "MBS policy context denied";
            return;
        }
    }

    /* Why: the consumer is told a 502 when the PCF answers with a 5xx or a 429.
     * Basis: 3GPP TS 29.500 V19.7.1, clause 6.4.2.1. */
    if (smf_mbs_http_inbound_server_error(pcf_status, &answer->status, &answer->cause, &answer->title))
        return;

    /* no clause maps the other answers (a 404 of the association, a redirect): TS 29.500 V18.10.0 table
     * 5.2.7.2-1, row SYSTEM_FAILURE, "500 Internal Server Error": "The request is rejected due to generic error
     * condition in the NF." */
    answer->status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
    answer->cause = NMBSMF_MBSSESSION_SYSTEM_FAILURE;
    answer->title = "Internal Server Error";
}

/* The requests */

static OpenAPI_mbs_session_id_t *build_mbs_session_id(const smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->mbs_session_id.is_tmgi)
        return OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(mbs_sess->tmgi), NULL,
                mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    if (mbs_sess->mbs_session_id.is_ssm)
        return OpenAPI_mbs_session_id_create(NULL, ogs_sbi_build_ssm(mbs_sess->mbs_session_id.ssm), NULL);
    return NULL;
}

static OpenAPI_mbs_service_info_t *build_mbs_service_info(const char *json_text)
{
    OpenAPI_mbs_service_info_t *info = NULL;
    cJSON *json;

    if (!json_text)
        return NULL;
    json = cJSON_Parse(json_text);
    if (!json)
        return NULL;
    info = OpenAPI_mbs_service_info_parseFromJSON(json);
    cJSON_Delete(json);
    return info;
}

/* TS 29.537 cl. 5.2.2.2.2 step 1: "the identifier of the concerned MBS Session, within the "mbsSessionId"
 * attribute; the MBS Service Information, if available, within the "mbsServInfo" attribute; the list of supported
 * features, if feature negotiation needs to take place, within the "suppFeat" attribute; and the Area Session Policy
 * ID within the "areaSessPolId" attribute, if the "AreaSessPolicy" feature is supported and the request corresponds
 * to an MBS Session that is an instance of a location-dependent MBS service" and "may contain: the DNN of the MBS
 * session, within the "dnn" attribute; and the S-NSSAI of the MBS session, within the "snssai" attribute." */
ogs_sbi_request_t *smf_npcf_mbspolicycontrol_build_create(smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_mbs_policy_ctxt_data_t *ctxt = NULL;
    OpenAPI_mbs_session_id_t *session_id;

    ogs_assert(mbs_sess);

    session_id = build_mbs_session_id(mbs_sess);
    if (!session_id) {
        ogs_error("Npcf_MBSPolicyControl_Create: the MBS session has no MBS session ID");
        return NULL;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;

    ctxt = OpenAPI_mbs_policy_ctxt_data_create(session_id,
            mbs_sess->dnn ? ogs_strdup(mbs_sess->dnn) : NULL,
            smf_mbs_sess_build_snssai(mbs_sess),
            mbs_sess->location_dependent,
            mbs_sess->has_area_session_policy_id ? mbs_sess->area_session_policy_id : mbs_sess->area_session_id,
            build_mbs_service_info(mbs_sess->mbs_serv_info_json),
            mbs_sess->location_dependent ? ogs_strdup(SMF_MBS_PCF_SUPP_FEAT_AREA_SESS_POLICY) : NULL);
    message.MbsPolicyCtxtData = ctxt;

    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_mbs_policy_ctxt_data_free(ctxt);

    return request;
}

/* TS 29.537 cl. 5.2.2.3.2 step 1: "the NF service consumer shall invoke the "Update" resource custom operation by sending
 * an HTTP POST request to the PCF targeting the URI of the corresponding "Individual MBS Policy" resource custom
 * operation, i.e. "{apiRoot}/npcf-mbspolicycontrol/<apiVersion>/mbs-policies/{mbsPolicyId}/update", with the request
 * body including the MbsPolicyCtxtDataUpdate data structure that may contain: the updated MBS Service Information,
 * within the "mbsServInfo" attribute; the MBS Policy Control Request Triggers that are met, within the "mbsPcrts"
 * attribute". */
ogs_sbi_request_t *smf_npcf_mbspolicycontrol_build_update(smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_mbs_policy_ctxt_data_update_t *update = NULL;
    OpenAPI_list_t *pcrts;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->pcf_policy_id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = mbs_sess->pcf_policy_id;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;

    /* The trigger is reported when the PCF armed it, and when it gave no list of triggers.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.2.3.2. */
    pcrts = OpenAPI_list_create();
    if (smf_mbs_pcc_trigger_armed(mbs_sess, OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE))
        OpenAPI_list_add(pcrts, (void *)(intptr_t)OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE);
    update = OpenAPI_mbs_policy_ctxt_data_update_create(build_mbs_service_info(data),
            pcrts->count ? pcrts : NULL, NULL);
    if (!update->mbs_pcrts)
        OpenAPI_list_free(pcrts);
    message.MbsPolicyCtxtDataUpdate = update;

    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_mbs_policy_ctxt_data_update_free(update);

    return request;
}

/* The MbsErrorReport of the failures goes in an Update that carries nothing else, the one in flight of the session.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 5.2.4.1. */
static ogs_sbi_request_t *smf_npcf_mbspolicycontrol_build_report(smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_mbs_policy_ctxt_data_update_t *update = NULL;
    OpenAPI_mbs_error_report_t *report = NULL;
    cJSON *json;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->pcf_policy_id);
    ogs_assert(mbs_sess->pcf_report_sent);

    json = cJSON_Parse(mbs_sess->pcf_report_sent);
    if (json) {
        report = OpenAPI_mbs_error_report_parseFromJSON(json);
        cJSON_Delete(json);
    }
    if (!report) {
        ogs_error("MBS session mbsSessionRef[%s]: the error report is not an MbsErrorReport", mbs_sess->mbs_session_ref);
        return NULL;
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = mbs_sess->pcf_policy_id;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;

    update = OpenAPI_mbs_policy_ctxt_data_update_create(NULL, NULL, report);
    message.MbsPolicyCtxtDataUpdate = update;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_mbs_policy_ctxt_data_update_free(update);

    return request;
}

/* TS 29.537 cl. 5.2.2.4.2 step 1: "the NF service consumer shall send an HTTP DELETE request to the PCF, targeting
 * the URI of the corresponding "Individual MBS Policy" resource." */
ogs_sbi_request_t *smf_npcf_mbspolicycontrol_build_delete(smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->pcf_policy_id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = mbs_sess->pcf_policy_id;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

/* Retrieves the Individual MBS Policy resource: a GET with no query parameter and no body.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.3.3.1. */
ogs_sbi_request_t *smf_npcf_mbspolicycontrol_build_get(smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->pcf_policy_id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = mbs_sess->pcf_policy_id;

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    return request;
}

/* The exchange in flight */

static void pcf_timeout_cb(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_PCF_TIMEOUT);

    ogs_assert(e);
    e->mbs_sess_id = (ogs_pool_id_t)((uintptr_t)data & 0xffffffffu);
    e->h.sbi.state = (int)((uintptr_t)data >> 32);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the timeout of the PCF");
        ogs_event_free(e);
    }
}

static void pcf_exchange_end(smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->pcf_timer)
        ogs_timer_stop(mbs_sess->pcf_timer);
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_NONE;
    mbs_sess->pcf_build = NULL;
}

void smf_mbs_pcf_sess_clear(smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->pcf_timer) {
        ogs_timer_delete(mbs_sess->pcf_timer);
        mbs_sess->pcf_timer = NULL;
    }
    if (mbs_sess->pcf_policy_id) {
        ogs_free(mbs_sess->pcf_policy_id);
        mbs_sess->pcf_policy_id = NULL;
    }
    if (mbs_sess->pcf_patch_json) {
        ogs_free(mbs_sess->pcf_patch_json);
        mbs_sess->pcf_patch_json = NULL;
    }
    if (mbs_sess->pcf_report_json) {
        ogs_free(mbs_sess->pcf_report_json);
        mbs_sess->pcf_report_json = NULL;
    }
    if (mbs_sess->pcf_report_sent) {
        ogs_free(mbs_sess->pcf_report_sent);
        mbs_sess->pcf_report_sent = NULL;
    }
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_NONE;
}

/* How a PCF is reached: discovered at the NRF, or the PCF whose apiRoot is locally configured (smf.mbsPolicyControl.selection, nrf
 * when absent). A discovery that finds no PCF is not told to the sender at once, so there is no order of the two to fall back on.
 * Basis: 3GPP TS 29.513 V19.7.0, clause 8.6.1. */
static struct {
    bool local;
    char *uri;
    ogs_sbi_client_t *client;
} pcf_conf;

bool smf_mbs_pcf_configure_local(const char *selection, const char *uri)
{
    bool local;

    if (!selection)
        return false;
    if (!strcmp(selection, "nrf"))
        local = false;
    else if (!strcmp(selection, "local"))
        local = true;
    else
        return false;
    /* the apiRoot is an HTTP or HTTPS URI */
    if (local && (!uri || (strncmp(uri, "http://", 7) && strncmp(uri, "https://", 8))))
        return false;

    if (pcf_conf.uri)
        ogs_free(pcf_conf.uri);
    pcf_conf.uri = local ? ogs_strdup(uri) : NULL;
    /* the client of an earlier configuration stays with the SBI context */
    pcf_conf.client = NULL;
    pcf_conf.local = local;
    return true;
}

/* The requests of the exchange go through the discovery of a PCF at the NRF. The SBI client has its own time limit
 * (time.message.sbi.client_wait_duration), but a request that cannot be delivered is dropped without an event: the
 * session keeps its own timer of the same length, so that the consumer is always answered. */
static bool pcf_send(smf_mbs_sess_t *mbs_sess, smf_mbs_pcf_op_e op, ogs_sbi_stream_t *stream,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), void *data)
{
    ogs_time_t wait = ogs_local_conf()->time.message.sbi.client_wait_duration;

    ogs_assert(mbs_sess);
    ogs_assert(!mbs_sess->pcf_pending);

    if (!mbs_sess->pcf_timer) {
        mbs_sess->pcf_timer = ogs_timer_add(ogs_app()->timer_mgr, pcf_timeout_cb, NULL);
        ogs_assert(mbs_sess->pcf_timer);
    }
    mbs_sess->pcf_serial++;
    ogs_timer_start(mbs_sess->pcf_timer, wait);
    /* the timer's data names the session and the exchange, never a pointer */
    mbs_sess->pcf_timer->data = (void *)(((uintptr_t)mbs_sess->pcf_serial << 32) | mbs_sess->id);

    mbs_sess->pcf_pending = op;
    mbs_sess->pcf_stream_id = stream ? ogs_sbi_id_from_stream(stream) : 0;
    mbs_sess->pcf_build = build;
    mbs_sess->pcf_build_has_data = data != NULL;
    mbs_sess->pcf_redirects = 0;

    /* no stream is given to the sender, which would answer it with 504 itself: the caller answers */
    if ((pcf_conf.local ?
                smf_sbi_send_to_local_nf(mbs_sess, OpenAPI_service_name_npcf_mbspolicycontrol, pcf_conf.uri,
                    &pcf_conf.client, build, (int)op, data) :
                smf_sbi_old_discover_and_send(OpenAPI_service_name_npcf_mbspolicycontrol, NULL, build, mbs_sess, NULL,
                    (int)op, data)) != OGS_OK) {
        ogs_error("MBS session mbsSessionRef[%s]: the request to the PCF could not be sent", mbs_sess->mbs_session_ref);
        pcf_exchange_end(mbs_sess);
        return false;
    }
    return true;
}

/* The stream of the exchange, if it is still there; ends the exchange */
static ogs_sbi_stream_t *pcf_take_stream(smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_stream_t *stream = NULL;

    if (mbs_sess->pcf_stream_id >= OGS_MIN_POOL_ID && mbs_sess->pcf_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(mbs_sess->pcf_stream_id);
    mbs_sess->pcf_stream_id = 0;
    pcf_exchange_end(mbs_sess);
    return stream;
}

void smf_mbs_pcf_send_error(ogs_sbi_stream_t *stream, const smf_mbs_pcf_answer_t *answer, const char *detail,
        cJSON *acc_mbs_serv_info)
{
    OpenAPI_problem_details_t problem;
    ogs_sbi_response_t *response;
    cJSON *json, *member;

    ogs_assert(stream);
    ogs_assert(answer);

    if (!acc_mbs_serv_info) {
        ogs_sbi_server_send_error(stream, answer->status, NULL, answer->title, detail, answer->cause);
        return;
    }

    /* TS 29.532 V18.6.0 ExtProblemDetails: the ProblemDetails with "accMbsServiceInfo", the AcceptableMbsServInfo
     * the PCF gave */
    memset(&problem, 0, sizeof(problem));
    problem.is_status = true;
    problem.status = answer->status;
    problem.title = (char *)answer->title;
    problem.detail = (char *)detail;
    problem.cause = (char *)answer->cause;
    json = OpenAPI_problem_details_convertToJSON(&problem);
    ogs_assert(json);
    member = cJSON_Duplicate(acc_mbs_serv_info, 1);
    ogs_assert(member);
    cJSON_AddItemToObject(json, "accMbsServiceInfo", member);

    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = answer->status;
    response->http.content = cJSON_PrintUnformatted(json);
    ogs_assert(response->http.content);
    response->http.content_length = strlen(response->http.content);
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    cJSON_Delete(json);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

static const char *problem_cause(ogs_sbi_message_t *recvmsg)
{
    return recvmsg->ProblemDetails ? recvmsg->ProblemDetails->cause : NULL;
}

bool smf_mbs_pcf_create_send(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_assert(mbs_sess);
    ogs_assert(stream);

    if (!pcf_send(mbs_sess, SMF_MBS_PCF_OP_CREATE, stream, smf_npcf_mbspolicycontrol_build_create, NULL)) {
        /* A PCF that cannot be reached is a target NF that is not reachable, the response names that cause.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot discover",
                "MBS Session Create failed, no PCF could be reached for the MBS policy", "TARGET_NF_NOT_REACHABLE");
        return false;
    }
    return true;
}

/* The Individual MBS Policy resource of the 201: the mbsPolicyId is the last component of its Location (TS 29.537
 * cl. 5.2.2.2.2: "a Location header field containing the URI of the created "Individual MBS Policy" resource") */
static bool take_policy_id(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    ogs_sbi_message_t location_message;
    ogs_sbi_header_t header;
    bool ok = false;

    if (!recvmsg->http.location)
        return false;

    memset(&header, 0, sizeof(header));
    header.uri = recvmsg->http.location;
    if (ogs_sbi_parse_header(&location_message, &header) != OGS_OK)
        return false;

    if (location_message.h.resource.component[1]) {
        if (mbs_sess->pcf_policy_id)
            ogs_free(mbs_sess->pcf_policy_id);
        mbs_sess->pcf_policy_id = ogs_strdup(location_message.h.resource.component[1]);
        ogs_assert(mbs_sess->pcf_policy_id);
        ok = true;
    }
    ogs_sbi_header_free(&header);
    return ok;
}

static bool decision_install(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg, bool replace_flows,
        smf_mbs_pcc_result_t *result);

bool smf_mbs_pcf_qos_reference_unresolved(const smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_mbs_service_info_t *info;
    OpenAPI_lnode_t *node;
    bool unresolved = false;

    if (smf_mbs_pcc_active(mbs_sess))
        return false;
    info = build_mbs_service_info(mbs_sess->mbs_serv_info_json);
    if (!info)
        return false;
    if (info->mbs_media_comps) {
        OpenAPI_list_for_each(info->mbs_media_comps, node) {
            OpenAPI_map_t *pair = node->data;
            OpenAPI_mbs_media_comp_rm_t *comp = pair ? pair->value : NULL;

            if (comp && comp->qos_ref && !comp->mbs_qo_s_req && !comp->mbs_media_info)
                unresolved = true;
        }
    }
    OpenAPI_mbs_service_info_free(info);
    return unresolved;
}

static void create_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcf_failure_action_e action = SMF_MBS_PCF_FAILURE_ACTION_NONE;
    smf_mbs_pcf_answer_t answer;
    ogs_sbi_stream_t *stream = pcf_take_stream(mbs_sess);

    smf_mbs_policy_control_enabled(&action);
    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_CREATE, recvmsg->res_status, problem_cause(recvmsg), action, &answer);

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_OK && !take_policy_id(mbs_sess, recvmsg)) {
        /* without the URI the association cannot be updated or deleted later */
        ogs_error("MBS session mbsSessionRef[%s]: the 201 of the PCF has no Location with an mbsPolicyId",
                mbs_sess->mbs_session_ref);
        answer.outcome = SMF_MBS_PCF_OUTCOME_REJECT;
        answer.status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        answer.cause = NMBSMF_MBSSESSION_SYSTEM_FAILURE;
        answer.title = "Internal Server Error";
    }

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_ALLOW)
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF denied the MBS policy context (MBS_POLICY_CONTEXT_DENIED); "
                "smf.mbsPolicyControl.failureAction is allow, the session is created without an MBS Policy Association",
                mbs_sess->mbs_session_ref);

    /* Why: a QoS reference that no PCF resolves is invalid, so the session is not created without an MBS Policy Association.
     * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.7.3. */
    if (answer.outcome == SMF_MBS_PCF_OUTCOME_ALLOW && smf_mbs_pcf_qos_reference_unresolved(mbs_sess)) {
        ogs_error("MBS session mbsSessionRef[%s]: a QoS reference of the MBS service information cannot be resolved without "
                "an MBS Policy Association", mbs_sess->mbs_session_ref);
        answer.outcome = SMF_MBS_PCF_OUTCOME_REJECT;
        answer.status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        answer.cause = NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO;
        answer.title = "Invalid MBS service information";
        if (stream) {
            smf_mbs_pcf_send_error(stream, &answer,
                    "MBS Session Create failed, a [qosRef] cannot be resolved without an MBS Policy Association", NULL);
            smf_mbs_sess_release(mbs_sess);
            return;
        }
    }

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_REJECT) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF answered %d [%s]", mbs_sess->mbs_session_ref,
                recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        if (stream)
            smf_mbs_pcf_send_error(stream, &answer, "MBS Session Create failed, the PCF refused the MBS policy",
                    recvmsg->AcceptableMbsServInfo);
        smf_mbs_sess_release(mbs_sess);
        return;
    }

    if (!stream) {
        /* the consumer is gone: nothing is waiting for the session */
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Create request is no longer there",
                mbs_sess->mbs_session_ref);
        smf_nmbsmf_mbs_session_close(mbs_sess);
        return;
    }

    /* The MBS Policy Decision of the 201 (TS 29.537 clause 5.2.2.2.2) is installed before the creation goes on: the MBS QoS
     * flows are those of its binding, and the MB-UPF is told of them when the PFCP session is established. */
    {
        smf_mbs_pcc_result_t result;

        decision_install(mbs_sess, recvmsg, true, &result);
        smf_mbs_pcc_result_clear(&result);
    }

    smf_nmbsmf_mbs_session_create_continue(mbs_sess, stream);
}

/* The MBS Policy Decision of an answer of the PCF */

static OpenAPI_mbs_policy_decision_t *answer_decision(ogs_sbi_message_t *recvmsg)
{
    return recvmsg->MbsPolicyData ? recvmsg->MbsPolicyData->mbs_policies : NULL;
}

void smf_mbs_pcf_report_queue(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_error_report_t *report)
{
    cJSON *json, *old = NULL;

    ogs_assert(mbs_sess);
    if (!report)
        return;
    json = OpenAPI_mbs_error_report_convertToJSON(report);
    OpenAPI_mbs_error_report_free(report);
    if (!json) {
        ogs_error("MBS session mbsSessionRef[%s]: the error report could not be encoded", mbs_sess->mbs_session_ref);
        return;
    }
    if (mbs_sess->pcf_report_json)
        old = cJSON_Parse(mbs_sess->pcf_report_json);
    if (old) {
        /* the reports that wait go together */
        cJSON *have = cJSON_GetObjectItemCaseSensitive(old, "mbsReports");
        cJSON *more = cJSON_GetObjectItemCaseSensitive(json, "mbsReports");
        cJSON *item;

        if (cJSON_IsArray(have) && cJSON_IsArray(more))
            while ((item = cJSON_DetachItemFromArray(more, 0)) != NULL)
                cJSON_AddItemToArray(have, item);
        cJSON_Delete(json);
        json = old;
    }
    if (mbs_sess->pcf_report_json)
        ogs_free(mbs_sess->pcf_report_json);
    mbs_sess->pcf_report_json = cJSON_PrintUnformatted(json);
    ogs_assert(mbs_sess->pcf_report_json);
    cJSON_Delete(json);
}

void smf_mbs_pcf_report_flush(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->pcf_report_json || !mbs_sess->pcf_policy_id || mbs_sess->pcf_pending ||
            mbs_sess->release_triggered)
        return;
    if (mbs_sess->pcf_report_sent)
        ogs_free(mbs_sess->pcf_report_sent);
    mbs_sess->pcf_report_sent = mbs_sess->pcf_report_json;
    mbs_sess->pcf_report_json = NULL;
    if (!pcf_send(mbs_sess, SMF_MBS_PCF_OP_REPORT, NULL, smf_npcf_mbspolicycontrol_build_report, NULL)) {
        ogs_warn("MBS session mbsSessionRef[%s]: the error report could not be sent to the PCF", mbs_sess->mbs_session_ref);
        ogs_free(mbs_sess->pcf_report_sent);
        mbs_sess->pcf_report_sent = NULL;
    }
}

/* The change of the flows that the decision brought, told to the MB-UPF and the NG-RAN as an Update does it. */
static void flow_change_send(smf_mbs_sess_t *mbs_sess, const smf_mbs_flow_change_t *change)
{
    if (change->num_added || change->num_removed || change->num_updated) {
        smf_n4mb_modification_t mod;

        memset(&mod, 0, sizeof(mod));
        mod.flows = change;
        if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK)
            ogs_error("MBS session mbsSessionRef[%s]: the MB-UPF could not be told of the change of the QoS flows of the "
                    "MBS policy", mbs_sess->mbs_session_ref);
    }
}

static void decision_flows_applied(smf_mbs_sess_t *mbs_sess, const smf_mbs_pcc_result_t *result)
{
    /* a change that did not fit one message goes in two, the flows that go first; the second is sent without waiting for the answer to
     * the first (assumption: the two messages reach the MB-UPF in the order they were sent) */
    if (result->has_flow_change_first)
        flow_change_send(mbs_sess, &result->flow_change_first);
    flow_change_send(mbs_sess, &result->flow_change);
    if (ogs_strcasecmp(mbs_sess->service_type, "BROADCAST") == 0 && result->flows_changed)
        smf_sbi_send_mbs_broadcast_context_update_all(mbs_sess, false, true);
}

/* Installs the MBS Policy Decision that an answer of the PCF carries, and queues the report of what failed. Returns
 * whether the decision was installed. */
static bool decision_install(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg, bool replace_flows,
        smf_mbs_pcc_result_t *result)
{
    OpenAPI_mbs_policy_decision_t *decision = answer_decision(recvmsg);
    bool installed;

    memset(result, 0, sizeof(*result));
    if (!decision)
        return false;
    installed = smf_mbs_pcc_install(mbs_sess, decision, result, replace_flows);
    smf_mbs_pcf_report_queue(mbs_sess, smf_mbs_pcc_build_error_report(result));
    return installed;
}

/* The Update */

static bool is_modified_path(const char *path, const char *name)
{
    size_t len = strlen(name);

    return path && !strncmp(path, name, len) && (path[len] == '\0' || path[len] == '/');
}

bool smf_mbs_pcf_update_wanted(smf_mbs_sess_t *mbs_sess, OpenAPI_list_t *patch_items)
{
    OpenAPI_lnode_t *node;
    bool contact = false, no_contact = false, service_info = false;

    ogs_assert(mbs_sess);

    if (!smf_mbs_policy_control_enabled(NULL) || !mbs_sess->pcf_policy_id)
        return false;

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (!item || !item->path)
            continue;
        if (is_modified_path(item->path, "/contactPcfInd")) {
            if (item->op == OpenAPI_patch_operation_add || item->op == OpenAPI_patch_operation_replace) {
                if (item->value && item->value->json && cJSON_IsTrue(item->value->json))
                    contact = true;
                else if (item->value && item->value->json && cJSON_IsFalse(item->value->json))
                    no_contact = true;
            }
        } else if (is_modified_path(item->path, "/mbsServInfo")) {
            service_info = true;
        }
    }

    return contact || (service_info && !no_contact);
}

bool smf_mbs_pcf_update_send(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, OpenAPI_list_t *patch_items,
        const char *serv_info_json)
{
    OpenAPI_lnode_t *node;
    cJSON *array = cJSON_CreateArray();
    bool service_info = false;

    ogs_assert(mbs_sess);
    ogs_assert(stream);
    ogs_assert(array);

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;
        cJSON *json = OpenAPI_patch_item_convertToJSON(item);

        ogs_assert(json);
        cJSON_AddItemToArray(array, json);
        if (is_modified_path(item->path, "/mbsServInfo"))
            service_info = true;
    }
    if (mbs_sess->pcf_patch_json)
        ogs_free(mbs_sess->pcf_patch_json);
    mbs_sess->pcf_patch_json = cJSON_PrintUnformatted(array);
    ogs_assert(mbs_sess->pcf_patch_json);
    cJSON_Delete(array);

    if (!pcf_send(mbs_sess, SMF_MBS_PCF_OP_UPDATE, stream, smf_npcf_mbspolicycontrol_build_update,
                service_info ? (void *)serv_info_json : NULL)) {
        ogs_free(mbs_sess->pcf_patch_json);
        mbs_sess->pcf_patch_json = NULL;
        /* A PCF that cannot be reached is a target NF that is not reachable, the response names that cause.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot discover",
                "Requested MBS Session Update failed, no PCF could be reached for the MBS policy",
                "TARGET_NF_NOT_REACHABLE");
        return false;
    }
    return true;
}

/* The Update that waited for the PCF, as the list of patch items it was made of; NULL when there is none */
static OpenAPI_list_t *take_patch_items(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *items = NULL;
    cJSON *array, *entry;

    if (!mbs_sess->pcf_patch_json)
        return NULL;
    array = cJSON_Parse(mbs_sess->pcf_patch_json);
    ogs_free(mbs_sess->pcf_patch_json);
    mbs_sess->pcf_patch_json = NULL;
    if (!array)
        return NULL;

    items = OpenAPI_list_create();
    cJSON_ArrayForEach(entry, array) {
        OpenAPI_patch_item_t *item = OpenAPI_patch_item_parseFromJSON(entry);

        if (item)
            OpenAPI_list_add(items, item);
    }
    cJSON_Delete(array);
    return items;
}

static void free_patch_items(OpenAPI_list_t *items)
{
    OpenAPI_lnode_t *node;

    if (!items)
        return;
    OpenAPI_list_for_each(items, node)
        OpenAPI_patch_item_free(node->data);
    OpenAPI_list_free(items);
}

static void update_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcf_failure_action_e action = SMF_MBS_PCF_FAILURE_ACTION_NONE;
    smf_mbs_pcf_answer_t answer;
    ogs_sbi_stream_t *stream = pcf_take_stream(mbs_sess);
    OpenAPI_list_t *items = take_patch_items(mbs_sess);

    smf_mbs_policy_control_enabled(&action);
    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_UPDATE, recvmsg->res_status, problem_cause(recvmsg), action, &answer);

    /* an Update that does not go on (the PCF refused it, its consumer is gone) has no use for the MB-UPFs that its MBS service area asked for; a
     * session that is being released deletes them with the others */
    if (mbs_sess->legs_added && !mbs_sess->release_triggered &&
            (answer.outcome == SMF_MBS_PCF_OUTCOME_REJECT || !stream || !items))
        smf_mbs_sess_legs_reselect(mbs_sess);

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_REJECT) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the update of the MBS policy",
                mbs_sess->mbs_session_ref, recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        if (stream)
            smf_mbs_pcf_send_error(stream, &answer, "Requested MBS Session Update failed, the PCF refused the MBS policy",
                    recvmsg->AcceptableMbsServInfo);
        free_patch_items(items);
        return;
    }
    if (answer.outcome == SMF_MBS_PCF_OUTCOME_ALLOW)
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF denied the update of the MBS policy context "
                "(MBS_POLICY_CONTEXT_DENIED); smf.mbsPolicyControl.failureAction is allow, the update is applied",
                mbs_sess->mbs_session_ref);

    if (!stream) {
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Update request is no longer there",
                mbs_sess->mbs_session_ref);
        free_patch_items(items);
        return;
    }
    if (mbs_sess->release_triggered) {
        /* TS 29.532 V18.6.0 table 6.2.3.3.3.1-3, 404: "UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in
         * the MB-SMF." */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found",
                "Requested MBS Session Update failed, the MBS session is being released",
                NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
        free_patch_items(items);
        return;
    }
    if (!items) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                "Requested MBS Session Update failed, the update is no longer known", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return;
    }

    /* The changes of the MBS Policy Decision of the 200 (TS 29.537 clause 5.2.2.3.2) go into the rules first: the Update
     * of the session derives its MBS QoS flows from them. */
    {
        smf_mbs_pcc_result_t result;
        bool installed = decision_install(mbs_sess, recvmsg, false, &result);

        smf_mbs_pcc_result_clear(&result);
        if (!smf_nmbsmf_mbs_session_patch_apply(mbs_sess, stream, NULL, items, true) && installed) {
            /* the Update of the consumer was refused: the flows follow the rules all the same */
            if (smf_mbs_pcc_resync_flows(mbs_sess, &result))
                decision_flows_applied(mbs_sess, &result);
            smf_mbs_pcc_result_clear(&result);
        }
    }
    free_patch_items(items);
    smf_mbs_pcf_report_flush(mbs_sess);
}

/* The answer to an error report (TS 29.537 clause 5.2.4.1): the PCF "may decide on the necessary updates to be applied to
 * the MBS Policy Decision", which an answer with a decision carries. */
static void report_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcc_result_t result;

    pcf_take_stream(mbs_sess);
    if (mbs_sess->pcf_report_sent) {
        ogs_free(mbs_sess->pcf_report_sent);
        mbs_sess->pcf_report_sent = NULL;
    }
    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the error report", mbs_sess->mbs_session_ref,
                recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        return;
    }
    if (mbs_sess->release_triggered)
        return;
    if (decision_install(mbs_sess, recvmsg, true, &result))
        decision_flows_applied(mbs_sess, &result);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_pcf_report_flush(mbs_sess);
}

/* The Delete */

bool smf_mbs_pcf_delete_send(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->pcf_policy_id);

    /* the release goes on without the PCF when it cannot be asked: the consumer is not kept waiting for it */
    return pcf_send(mbs_sess, SMF_MBS_PCF_OP_DELETE, stream, smf_npcf_mbspolicycontrol_build_delete, NULL);
}

bool smf_mbs_pcf_close(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->pcf_closing)
        return true;
    if (mbs_sess->pcf_pending) {
        /* a request of the consumer waits for an answer of the PCF that has no session to go to any more */
        ogs_sbi_stream_t *stream = pcf_take_stream(mbs_sess);

        if (stream)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                    "The MBS session ended while the PCF was asked", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
    }
    if (!mbs_sess->pcf_policy_id)
        return false;

    mbs_sess->pcf_closing = true;
    return smf_mbs_pcf_delete_send(mbs_sess, NULL);
}

/* The MBS Policy Association is gone, or left to the PCF: what made it be deleted goes on */
static void deleted_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    ogs_free(mbs_sess->pcf_policy_id);
    mbs_sess->pcf_policy_id = NULL;
    if (mbs_sess->pcf_closing)
        smf_mbs_chf_release_session(mbs_sess);
    else
        smf_nmbsmf_mbs_session_release_continue(mbs_sess, stream);
}

static void delete_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcf_answer_t answer;
    ogs_sbi_stream_t *stream = pcf_take_stream(mbs_sess);

    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_DELETE, recvmsg->res_status, problem_cause(recvmsg),
            SMF_MBS_PCF_FAILURE_ACTION_NONE, &answer);
    if (answer.outcome != SMF_MBS_PCF_OUTCOME_OK)
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the deletion of the MBS Policy Association; "
                "the MBS session is released", mbs_sess->mbs_session_ref, recvmsg->res_status,
                problem_cause(recvmsg) ? problem_cause(recvmsg) : "");

    deleted_continue(mbs_sess, stream);
}

/* The PCF that does not handle the MBS session answers 307 or 308 and gives the other PCF in the Location: the request is sent again, the
 * same one, to that PCF, at most SMF_MBS_REDIRECT_MAX_HOPS times for one request (no clause gives a limit). A request that has data of its
 * own (the service information of an Update) is not repeated: the data is not kept. Returns whether the request was sent again; the
 * exchange then goes on. */
static bool pcf_redirected(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    bool permanent = false;
    char *target = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_request_t *request = NULL;
    bool sent;

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT && recvmsg->res_status != OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT)
        return false;
    if (!mbs_sess->pcf_build || mbs_sess->pcf_build_has_data)
        return false;
    if (mbs_sess->pcf_redirects >= SMF_MBS_REDIRECT_MAX_HOPS) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF redirected the request more than [%d] times, not followed",
                mbs_sess->mbs_session_ref, SMF_MBS_REDIRECT_MAX_HOPS);
        return false;
    }

    /* Why: the PCF that serves the MBS session is another one, and the MB-SMF repeats the request towards it.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.1.1.3. */
    target = ogs_sbi_redirect_target("", recvmsg->res_status, recvmsg->http.location, NULL, 0, &permanent);
    if (!target) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF redirected the request [%d] without a usable Location",
                mbs_sess->mbs_session_ref, recvmsg->res_status);
        return false;
    }
    client = ogs_sbi_client_find_or_add_by_uri(target);
    xact = client ? ogs_sbi_xact_add(mbs_sess->id, &mbs_sess->sbi, OpenAPI_service_name_npcf_mbspolicycontrol, NULL,
            (ogs_sbi_build_f)mbs_sess->pcf_build, mbs_sess, NULL) : NULL;
    if (!xact) {
        ogs_error("MBS session mbsSessionRef[%s]: the request cannot be sent to the PCF [%s]", mbs_sess->mbs_session_ref, target);
        ogs_free(target);
        return false;
    }
    xact->state = mbs_sess->pcf_pending;
    request = mbs_sess->pcf_build(mbs_sess, NULL);
    if (!request) {
        ogs_sbi_xact_remove(xact);
        ogs_free(target);
        return false;
    }
    mbs_sess->pcf_redirects++;
    /* the client keeps its own copy of the request */
    sent = ogs_sbi_send_request_to_client(client, ogs_sbi_client_handler, request, OGS_UINT_TO_POINTER(xact->id));
    ogs_sbi_request_free(request);
    if (!sent) {
        ogs_error("MBS session mbsSessionRef[%s]: the request cannot be sent to the PCF [%s]", mbs_sess->mbs_session_ref, target);
        ogs_sbi_xact_remove(xact);
        ogs_free(target);
        return false;
    }
    ogs_info("MBS session mbsSessionRef[%s]: the PCF redirected the request; sent to [%s]", mbs_sess->mbs_session_ref, target);
    ogs_free(target);
    return true;
}

/* The Get (TS 29.537 clause 6.1.3.3.3.1) */

/* Whether the MB-SMF retrieves the policy after an exchange that timed out: no clause says when an MB-SMF retrieves it, so
 * it is the operator's choice, off by default. Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.3.3.1. */
static bool retrieve_after_timeout;

bool smf_mbs_pcf_configure_retrieve(const char *value)
{
    if (!value) {
        retrieve_after_timeout = false;
        return true;
    }
    if (!strcmp(value, "true")) {
        retrieve_after_timeout = true;
        return true;
    }
    if (!strcmp(value, "false")) {
        retrieve_after_timeout = false;
        return true;
    }
    return false;
}

bool smf_mbs_pcf_retrieve_send(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->pcf_policy_id || mbs_sess->pcf_pending || mbs_sess->release_triggered)
        return false;
    return pcf_send(mbs_sess, SMF_MBS_PCF_OP_GET, NULL, smf_npcf_mbspolicycontrol_build_get, NULL);
}

/* The answer to the Get: the policy decision that the PCF holds replaces the one in force, as for an error report.
 * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.3.3.3.1. */
static void get_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcc_result_t result;

    pcf_take_stream(mbs_sess);
    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the retrieval of the MBS Policy",
                mbs_sess->mbs_session_ref, recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        return;
    }
    if (mbs_sess->release_triggered)
        return;
    if (decision_install(mbs_sess, recvmsg, true, &result))
        decision_flows_applied(mbs_sess, &result);
    smf_mbs_pcc_result_clear(&result);
    smf_mbs_pcf_report_flush(mbs_sess);
}

void smf_mbs_pcf_handle_response(smf_mbs_sess_t *mbs_sess, int xact_state, ogs_sbi_message_t *recvmsg)
{
    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);

    if (mbs_sess->pcf_pending != (smf_mbs_pcf_op_e)xact_state) {
        ogs_warn("MBS session mbsSessionRef[%s]: an answer of the PCF to a request that is no longer waited for",
                mbs_sess->mbs_session_ref);
        return;
    }
    if (pcf_redirected(mbs_sess, recvmsg))
        return;

    switch (mbs_sess->pcf_pending) {
    case SMF_MBS_PCF_OP_CREATE:
        create_answered(mbs_sess, recvmsg);
        break;
    case SMF_MBS_PCF_OP_UPDATE:
        update_answered(mbs_sess, recvmsg);
        break;
    case SMF_MBS_PCF_OP_DELETE:
        delete_answered(mbs_sess, recvmsg);
        break;
    case SMF_MBS_PCF_OP_REPORT:
        report_answered(mbs_sess, recvmsg);
        break;
    case SMF_MBS_PCF_OP_GET:
        get_answered(mbs_sess, recvmsg);
        break;
    default:
        ogs_error("MBS session mbsSessionRef[%s]: unknown exchange with the PCF", mbs_sess->mbs_session_ref);
        pcf_exchange_end(mbs_sess);
        break;
    }
}

void smf_mbs_pcf_timeout(ogs_pool_id_t mbs_sess_id, int serial)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    smf_mbs_pcf_op_e op;
    ogs_sbi_stream_t *stream;

    if (!mbs_sess || !mbs_sess->pcf_pending || mbs_sess->pcf_serial != serial)
        return;

    op = mbs_sess->pcf_pending;
    ogs_error("MBS session mbsSessionRef[%s]: no answer of the PCF in time", mbs_sess->mbs_session_ref);
    stream = pcf_take_stream(mbs_sess);

    switch (op) {
    case SMF_MBS_PCF_OP_CREATE:
        if (stream) {
            /* A PCF that cannot be reached is a target NF that is not reachable, the response names that cause.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot receive SBI message",
                    "MBS Session Create failed, the PCF did not answer", "TARGET_NF_NOT_REACHABLE");
        }
        smf_mbs_sess_release(mbs_sess);
        break;
    case SMF_MBS_PCF_OP_UPDATE:
        if (mbs_sess->pcf_patch_json) {
            ogs_free(mbs_sess->pcf_patch_json);
            mbs_sess->pcf_patch_json = NULL;
        }
        if (stream) {
            /* A PCF that cannot be reached is a target NF that is not reachable, the response names that cause.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2. */
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot receive SBI message",
                    "Requested MBS Session Update failed, the PCF did not answer", "TARGET_NF_NOT_REACHABLE");
        }
        if (retrieve_after_timeout)
            smf_mbs_pcf_retrieve_send(mbs_sess);
        break;
    case SMF_MBS_PCF_OP_REPORT:
        /* the report is not sent again: the PCF learns of the state with the next Update */
        if (mbs_sess->pcf_report_sent) {
            ogs_free(mbs_sess->pcf_report_sent);
            mbs_sess->pcf_report_sent = NULL;
        }
        if (retrieve_after_timeout)
            smf_mbs_pcf_retrieve_send(mbs_sess);
        break;
    case SMF_MBS_PCF_OP_GET:
        /* not repeated: the policy is retrieved again with the next exchange that times out */
        break;
    case SMF_MBS_PCF_OP_DELETE:
        deleted_continue(mbs_sess, stream);
        break;
    default:
        break;
    }
}
