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
#include "mbs-config.h"
#include "mbs-pcc.h"
#include "mbs-chf.h"
#include "mbs-sbi.h"
#include "mbs-update.h"
#include "mbs-upf-group.h"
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
            ((op == SMF_MBS_PCF_OP_UPDATE || op == SMF_MBS_PCF_OP_REPORT) && pcf_status == OGS_SBI_HTTP_STATUS_OK) ||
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

    if (smf_mbs_sbi_is_inbound_server_error(pcf_status)) {
        answer->status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        answer->cause = SMF_MBS_INBOUND_SERVER_ERROR;
        answer->title = "Bad Gateway";
        return;
    }

    /* no clause maps the other answers (a 404 of the association, a redirect): SYSTEM_FAILURE is for them.
     * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to generic error condition in the NF.” */
    answer->status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
    answer->cause = NMBSMF_MBSSESSION_SYSTEM_FAILURE;
    answer->title = "Internal Server Error";
}

static bool take_policy_id(smf_mbs_sess_t *mbs_sess, const char *location);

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

static char *build_supp_feat(const smf_mbs_sess_t *mbs_sess)
{
    int features = 0;

    if (mbs_sess->location_dependent)
        features |= SMF_MBS_PCF_SUPP_FEAT_AREA_SESS_POLICY;
    /* the MBS charging data of the PCC rules is for the charging of the session at the CHF */
    if (smf_mbs_chf_enabled(NULL))
        features |= SMF_MBS_PCF_SUPP_FEAT_5MBS2;
    return features ? ogs_msprintf("%x", features) : NULL;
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
            build_supp_feat(mbs_sess));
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
static ogs_sbi_request_t *build_update(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_policy_ctxt_data_update_t *update)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(mbs_sess->pcf_policy_id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = mbs_sess->pcf_policy_id;
    message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_UPDATE;

    message.MbsPolicyCtxtDataUpdate = update;

    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_mbs_policy_ctxt_data_update_free(update);

    return request;
}

/* TS 29.537 V19.4.0 clause 5.2.3.1.5: "This MBS Policy Control Request Trigger is pre-configured at the NF service consumer
 * (MB-SMF), i.e. implicitly subscribed by the PCF." */
ogs_sbi_request_t *smf_npcf_mbspolicycontrol_build_update(smf_mbs_sess_t *mbs_sess, void *data)
{
    OpenAPI_list_t *pcrts = OpenAPI_list_create();

    ogs_assert(pcrts);
    OpenAPI_list_add(pcrts, (void *)(intptr_t)OpenAPI_mbs_pcrt_MBS_SESSION_UPDATE);
    return build_update(mbs_sess, OpenAPI_mbs_policy_ctxt_data_update_create(build_mbs_service_info(data), pcrts, NULL));
}

/* TS 29.537 V19.4.0 clause 5.2.4.1: “shall trigger the MBS Policy Association Update procedure defined in clause
 * 5.2.2.3.2 and include within the "mbsErrorReport" attribute of the MbsPolicyCtxtDataUpdate data structure the
 * necessary information on the failure(s) that occurred within one or more MBS Report instance(s)” */
static ogs_sbi_request_t *build_report(smf_mbs_sess_t *mbs_sess, void *data)
{
    return build_update(mbs_sess,
            OpenAPI_mbs_policy_ctxt_data_update_create(NULL, NULL, smf_mbs_pcc_take_error_report(mbs_sess)));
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

static ogs_sbi_request_t *build_read(smf_mbs_sess_t *mbs_sess, void *data)
{
    ogs_sbi_message_t message;

    ogs_assert(mbs_sess->pcf_policy_id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_npcf_mbspolicycontrol);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_POLICIES;
    message.h.resource.component[1] = mbs_sess->pcf_policy_id;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    return ogs_sbi_build_request(&message);
}

/* The PCF of the configuration */

static char *configured_pcf;

bool smf_mbs_pcf_configure(const char *uri)
{
    if (!smf_mbs_config_is_api_root(uri))
        return false;
    smf_mbs_pcf_final();
    configured_pcf = ogs_strdup(uri);
    ogs_assert(configured_pcf);
    return true;
}

void smf_mbs_pcf_final(void)
{
    if (configured_pcf)
        ogs_free(configured_pcf);
    configured_pcf = NULL;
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
    mbs_sess->pcf_exchange_key = 0;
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
    mbs_sess->pcf_pending = SMF_MBS_PCF_OP_NONE;
    mbs_sess->pcf_read_due = false;
    smf_mbs_pcc_clear(mbs_sess);
}

static uint32_t new_exchange_key(void)
{
    static uint32_t last = 0;

    if (++last == 0)
        last++;
    return last;
}

static smf_mbs_sess_t *find_by_exchange_key(uint32_t key)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&smf_self()->smf_mbs_sess_list, mbs_sess)
        if (mbs_sess->pcf_exchange_key == key)
            return mbs_sess;
    return NULL;
}

/* The answer to a request that did not go through the discovery. The association is at the PCF of the Location of the 201;
 * a 308 Permanent Redirect to a later request names another URI for it. */
static void redirected_answered(uint32_t key, ogs_sbi_message_t *message, const char *location)
{
    smf_mbs_sess_t *mbs_sess = find_by_exchange_key(key);

    if (!mbs_sess)
        return;         /* the exchange has ended */
    if (!message) {
        smf_mbs_pcf_timeout(mbs_sess->id, mbs_sess->pcf_serial);
        return;
    }

    if (mbs_sess->pcf_pending == SMF_MBS_PCF_OP_CREATE) {
        ogs_sbi_client_t *client = message->res_status == OGS_SBI_HTTP_STATUS_CREATED && message->http.location ?
            ogs_sbi_client_from_uri(message->http.location) : NULL;

        if (client)
            mbs_sess->pcf_client = client;
    } else if (location && take_policy_id(mbs_sess, location)) {
        mbs_sess->pcf_client = ogs_sbi_client_from_uri(location);
    }
    smf_mbs_pcf_handle_response(mbs_sess, mbs_sess->pcf_pending, message);
}

/* TS 29.537 V19.4.0 clause 6.1.3.2.3.1: “Permanent Redirection. Another PCF already serves the MBS Session.” */
bool smf_mbs_pcf_redirect(smf_mbs_sess_t *mbs_sess, int xact_state, ogs_sbi_request_t *request,
        const ogs_sbi_response_t *response)
{
    ogs_assert(mbs_sess);
    ogs_assert(request);
    ogs_assert(response);

    if (mbs_sess->pcf_pending != (smf_mbs_pcf_op_e)xact_state) {
        ogs_sbi_request_free(request);
        return false;
    }
    mbs_sess->pcf_exchange_key = new_exchange_key();
    return smf_mbs_sbi_redirect(request, response, redirected_answered, mbs_sess->pcf_exchange_key);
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

    /* TS 29.513 V19.7.0 clause 8.6.1: “In addition, PCF information may also be locally configured in the MB-SMF.” */
    if (configured_pcf && op == SMF_MBS_PCF_OP_CREATE)
        mbs_sess->pcf_client = ogs_sbi_client_from_uri(configured_pcf);

    if (mbs_sess->pcf_client) {
        ogs_sbi_request_t *request = build(mbs_sess, data);

        mbs_sess->pcf_exchange_key = new_exchange_key();
        if (!request || !smf_mbs_sbi_send(mbs_sess->pcf_client, request, true, redirected_answered,
                    mbs_sess->pcf_exchange_key)) {
            pcf_exchange_end(mbs_sess);
            return false;
        }
        return true;
    }

    /* no stream is given to the sender, which would answer it with 504 itself: the caller answers */
    if (smf_sbi_old_discover_and_send(OpenAPI_service_name_npcf_mbspolicycontrol, NULL, build, mbs_sess, NULL,
                (int)op, data) != OGS_OK) {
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
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot discover",
                "MBS Session Create failed, no PCF could be reached for the MBS policy", NULL);
        return false;
    }
    return true;
}

/* The Individual MBS Policy resource of the 201: the mbsPolicyId of its Location (TS 29.537
 * cl. 5.2.2.2.2: "a Location header field containing the URI of the created "Individual MBS Policy" resource") */
static bool take_policy_id(smf_mbs_sess_t *mbs_sess, const char *location)
{
    ogs_sbi_message_t location_message;
    ogs_sbi_header_t header;
    bool ok = false;

    if (!location)
        return false;

    memset(&header, 0, sizeof(header));
    header.uri = (char *)location;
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

/* Whether the MB-SMF knows the QoS of the whole session: the PCF gave its rules, or it can derive it */
static bool qos_is_known(smf_mbs_sess_t *mbs_sess, const char **detail)
{
    OpenAPI_mbs_service_info_t *info = NULL;
    bool known;

    if (smf_mbs_pcc_has_rules(mbs_sess))
        return true;
    info = build_mbs_service_info(mbs_sess->mbs_serv_info_json);
    known = smf_nmbsmf_mbs_service_info_has_local_qos(info, detail);
    if (info)
        OpenAPI_mbs_service_info_free(info);
    return known;
}

static void create_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcf_failure_action_e action = SMF_MBS_PCF_FAILURE_ACTION_NONE;
    smf_mbs_pcf_answer_t answer;
    ogs_sbi_stream_t *stream = pcf_take_stream(mbs_sess);
    const char *detail = NULL;

    smf_mbs_policy_control_enabled(&action);
    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_CREATE, recvmsg->res_status, problem_cause(recvmsg), action, &answer);

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_OK && !take_policy_id(mbs_sess, recvmsg->http.location)) {
        /* without the URI the association cannot be updated or deleted later */
        ogs_error("MBS session mbsSessionRef[%s]: the 201 of the PCF has no Location with an mbsPolicyId",
                mbs_sess->mbs_session_ref);
        answer.outcome = SMF_MBS_PCF_OUTCOME_REJECT;
        answer.status = OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
        answer.cause = NMBSMF_MBSSESSION_SYSTEM_FAILURE;
        answer.title = "Internal Server Error";
    }

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_OK && recvmsg->MbsPolicyData && recvmsg->MbsPolicyData->mbs_policies) {
        smf_mbs_pcc_take(mbs_sess, recvmsg->MbsPolicyData->mbs_policies);
        smf_mbs_pcc_confirm(mbs_sess, true);
        /* [Implementation-defined] Jaime (UPV): no clause says what becomes of a session none of whose PCC rules can be
         * installed. It is not created: a QoS the PCF did not authorize is not used instead. */
        if (!smf_mbs_pcc_set_first_flows(mbs_sess)) {
            ogs_error("MBS session mbsSessionRef[%s]: no MBS PCC rule of the PCF can be installed",
                    mbs_sess->mbs_session_ref);
            if (stream)
                ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL,
                        "Internal Server Error",
                        "MBS Session Create failed, no MBS PCC rule of the PCF can be installed",
                        NMBSMF_MBSSESSION_SYSTEM_FAILURE);
            smf_nmbsmf_mbs_session_close(mbs_sess);
            return;
        }
    }

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_ALLOW)
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF denied the MBS policy context (MBS_POLICY_CONTEXT_DENIED); "
                "smf.mbsPolicyControl.failureAction is allow, the session is created without an MBS Policy Association",
                mbs_sess->mbs_session_ref);

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_REJECT) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF answered %d [%s]", mbs_sess->mbs_session_ref,
                recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        if (stream)
            smf_mbs_pcf_send_error(stream, &answer, "MBS Session Create failed, the PCF refused the MBS policy",
                    recvmsg->AcceptableMbsServInfo);
        smf_mbs_sess_release(mbs_sess);
        return;
    }

    if (!qos_is_known(mbs_sess, &detail)) {
        /* [Implementation-defined] Jaime (UPV): the PCF gave no MBS PCC rule, or denied the association and the failure
         * action is to allow. The answer is that of an MB-SMF without policy control. */
        ogs_error("MBS session mbsSessionRef[%s]: no MBS PCC rule of the PCF, and %s", mbs_sess->mbs_session_ref, detail);
        if (stream)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL, "Invalid MBS service information",
                    detail, NMBSMF_MBSSESSION_INVALID_MBS_SERVICE_INFO);
        smf_nmbsmf_mbs_session_close(mbs_sess);
        return;
    }

    if (!stream) {
        /* the consumer is gone: nothing is waiting for the session */
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Create request is no longer there",
                mbs_sess->mbs_session_ref);
        smf_nmbsmf_mbs_session_close(mbs_sess);
        return;
    }

    smf_nmbsmf_mbs_session_create_continue(mbs_sess, stream);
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
    bool service_info = false;

    ogs_assert(mbs_sess);
    ogs_assert(stream);

    OpenAPI_list_for_each(patch_items, node) {
        OpenAPI_patch_item_t *item = node->data;

        if (is_modified_path(item->path, "/mbsServInfo"))
            service_info = true;
    }
    if (mbs_sess->pcf_pending == SMF_MBS_PCF_OP_READ) {
        pcf_exchange_end(mbs_sess);
        mbs_sess->pcf_read_due = true;
    }
    mbs_sess->pcf_reports = 0;
    if (mbs_sess->pcf_patch_json)
        ogs_free(mbs_sess->pcf_patch_json);
    mbs_sess->pcf_patch_json = smf_mbs_patch_items_to_json(patch_items);

    if (!pcf_send(mbs_sess, SMF_MBS_PCF_OP_UPDATE, stream, smf_npcf_mbspolicycontrol_build_update,
                service_info ? (void *)serv_info_json : NULL)) {
        ogs_free(mbs_sess->pcf_patch_json);
        mbs_sess->pcf_patch_json = NULL;
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot discover",
                "Requested MBS Session Update failed, no PCF could be reached for the MBS policy", NULL);
        return false;
    }
    return true;
}

/* The Update that waited for the PCF, as the list of patch items it was made of; NULL when there is none */
static OpenAPI_list_t *take_patch_items(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *items = NULL;

    if (!mbs_sess->pcf_patch_json)
        return NULL;
    items = smf_mbs_patch_items_from_json(mbs_sess->pcf_patch_json);
    ogs_free(mbs_sess->pcf_patch_json);
    mbs_sess->pcf_patch_json = NULL;
    return items;
}

/* An MB-UPF that has not answered to the establishment of its N4mb session cannot be told of other QoS flows: the policy is read
 * when it has, and applied then */
static bool must_wait_for_upfs(smf_mbs_sess_t *mbs_sess)
{
    if (!smf_mbs_sess_upfs_are_pending(mbs_sess))
        return false;
    mbs_sess->pcf_read_due = true;
    return true;
}

/* The decision of the PCF, without an Update of the consumer */
static void decision_apply(smf_mbs_sess_t *mbs_sess, const OpenAPI_mbs_policy_decision_t *decision)
{
    if (must_wait_for_upfs(mbs_sess))
        return;
    smf_mbs_pcc_take(mbs_sess, decision);
    smf_mbs_pcc_confirm(mbs_sess, smf_nmbsmf_mbs_session_policy_apply(mbs_sess));
}

static void update_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    smf_mbs_pcf_failure_action_e action = SMF_MBS_PCF_FAILURE_ACTION_NONE;
    smf_mbs_pcf_answer_t answer;
    ogs_sbi_stream_t *stream = pcf_take_stream(mbs_sess);
    OpenAPI_list_t *items = take_patch_items(mbs_sess);
    bool has_policies, applied;

    smf_mbs_policy_control_enabled(&action);
    smf_mbs_pcf_classify(SMF_MBS_PCF_OP_UPDATE, recvmsg->res_status, problem_cause(recvmsg), action, &answer);

    if (answer.outcome == SMF_MBS_PCF_OUTCOME_REJECT) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the update of the MBS policy",
                mbs_sess->mbs_session_ref, recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        if (stream)
            smf_mbs_pcf_send_error(stream, &answer, "Requested MBS Session Update failed, the PCF refused the MBS policy",
                    recvmsg->AcceptableMbsServInfo);
        smf_mbs_patch_items_free(items);
        smf_mbs_pcf_report_failures(mbs_sess);
        return;
    }
    if (answer.outcome == SMF_MBS_PCF_OUTCOME_ALLOW)
        ogs_warn("MBS session mbsSessionRef[%s]: the PCF denied the update of the MBS policy context "
                "(MBS_POLICY_CONTEXT_DENIED); smf.mbsPolicyControl.failureAction is allow, the update is applied",
                mbs_sess->mbs_session_ref);

    has_policies = answer.outcome == SMF_MBS_PCF_OUTCOME_OK && recvmsg->MbsPolicyData &&
        recvmsg->MbsPolicyData->mbs_policies;

    if (!stream) {
        /* the PCF has the decision for installed: it is applied without the update */
        if (has_policies && !mbs_sess->release_triggered)
            decision_apply(mbs_sess, recvmsg->MbsPolicyData->mbs_policies);
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Update request is no longer there",
                mbs_sess->mbs_session_ref);
        smf_mbs_patch_items_free(items);
        smf_mbs_pcf_report_failures(mbs_sess);
        return;
    }
    if (mbs_sess->release_triggered) {
        /* TS 29.532 V18.6.0 table 6.2.3.3.3.1-3, 404: "UNKNOWN_MBS_SESSION, if the indicated MBS session is not found in
         * the MB-SMF." */
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "Not Found",
                "Requested MBS Session Update failed, the MBS session is being released",
                NMBSMF_MBSESSION_UNKNOWN_MBS_SESSION);
        smf_mbs_patch_items_free(items);
        return;
    }
    if (!items) {
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                "Requested MBS Session Update failed, the update is no longer known", NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        return;
    }

    if (has_policies)
        smf_mbs_pcc_take(mbs_sess, recvmsg->MbsPolicyData->mbs_policies);
    applied = smf_nmbsmf_mbs_session_patch_apply(mbs_sess, stream, NULL, items, true);
    if (has_policies && mbs_sess->upf_patch_json)
        mbs_sess->upf_patch_has_policies = true;
    else if (has_policies)
        smf_mbs_pcc_confirm(mbs_sess, applied);
    smf_mbs_patch_items_free(items);
    smf_mbs_pcf_report_failures(mbs_sess);
}

/* The report of failures */

/* [Implementation-defined] Jaime (UPV): the PCF may answer a report with rules that fail again. No more than this number of
 * reports follow one another without an Update of the consumer. */
#define MAX_REPORTS_IN_A_ROW 3

static void read_policy(smf_mbs_sess_t *mbs_sess);

void smf_mbs_pcf_report_failures(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->pcf_policy_id || mbs_sess->pcf_pending || mbs_sess->release_triggered || mbs_sess->pcf_closing ||
            mbs_sess->upf_patch_json)
        return;
    if (mbs_sess->pcf_read_due && !smf_mbs_sess_upfs_are_pending(mbs_sess)) {
        read_policy(mbs_sess);
        return;
    }
    if (!smf_mbs_pcc_has_failures(mbs_sess))
        return;
    if (mbs_sess->pcf_reports >= MAX_REPORTS_IN_A_ROW) {
        ogs_warn("MBS session mbsSessionRef[%s]: the MBS policy decision of the PCF keeps failing, it is not reported again",
                mbs_sess->mbs_session_ref);
        return;
    }
    mbs_sess->pcf_reports++;
    pcf_send(mbs_sess, SMF_MBS_PCF_OP_REPORT, NULL, build_report, NULL);
}

void smf_mbs_pcf_report_abandon(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (mbs_sess->pcf_pending == SMF_MBS_PCF_OP_REPORT || mbs_sess->pcf_pending == SMF_MBS_PCF_OP_READ)
        pcf_exchange_end(mbs_sess);
}

static void report_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    pcf_exchange_end(mbs_sess);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the report of failures",
                mbs_sess->mbs_session_ref, recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        return;
    }
    /* TS 29.537 V19.4.0 clause 5.2.4.1: "the PCF may decide on the necessary updates to be applied to the MBS Policy
     * Decision, if any" */
    if (recvmsg->MbsPolicyData && recvmsg->MbsPolicyData->mbs_policies)
        decision_apply(mbs_sess, recvmsg->MbsPolicyData->mbs_policies);
    smf_mbs_pcf_report_failures(mbs_sess);
}

/* The read of the policy */

/*
 * [Implementation-defined] Jaime (UPV): TS 29.537 V19.4.0 clause 6.1.3.3.3.1 defines the GET of an Individual MBS Policy
 * and no clause says when to use it. An Update or a report without answer may have changed the policy at the PCF: it is
 * read once, and what is different is applied. An Update of the consumer meanwhile goes first. A Create without answer
 * cannot be read, because the URI of the policy comes in the Location of its answer.
 */
static void read_policy(smf_mbs_sess_t *mbs_sess)
{
    mbs_sess->pcf_read_due = false;
    if (mbs_sess->pcf_policy_id && !mbs_sess->release_triggered && !mbs_sess->pcf_closing)
        pcf_send(mbs_sess, SMF_MBS_PCF_OP_READ, NULL, build_read, NULL);
}

static void read_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    pcf_exchange_end(mbs_sess);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK || !recvmsg->MbsPolicyData) {
        ogs_error("MBS session mbsSessionRef[%s]: the PCF answered %d [%s] to the read of the MBS policy",
                mbs_sess->mbs_session_ref, recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        return;
    }
    if (must_wait_for_upfs(mbs_sess))
        return;
    if (recvmsg->MbsPolicyData->mbs_policies && smf_mbs_pcc_take_whole(mbs_sess, recvmsg->MbsPolicyData->mbs_policies)) {
        ogs_info("MBS session mbsSessionRef[%s]: the MBS policy of the PCF is another one", mbs_sess->mbs_session_ref);
        smf_mbs_pcc_confirm(mbs_sess, smf_nmbsmf_mbs_session_policy_apply(mbs_sess));
    }
    smf_mbs_pcf_report_failures(mbs_sess);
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

void smf_mbs_pcf_handle_response(smf_mbs_sess_t *mbs_sess, int xact_state, ogs_sbi_message_t *recvmsg)
{
    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);

    if (mbs_sess->pcf_pending != (smf_mbs_pcf_op_e)xact_state) {
        ogs_warn("MBS session mbsSessionRef[%s]: an answer of the PCF to a request that is no longer waited for",
                mbs_sess->mbs_session_ref);
        return;
    }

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
    case SMF_MBS_PCF_OP_READ:
        read_answered(mbs_sess, recvmsg);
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
        if (stream)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot receive SBI message",
                    "MBS Session Create failed, the PCF did not answer", NULL);
        smf_mbs_sess_release(mbs_sess);
        break;
    case SMF_MBS_PCF_OP_UPDATE:
        if (mbs_sess->pcf_patch_json) {
            ogs_free(mbs_sess->pcf_patch_json);
            mbs_sess->pcf_patch_json = NULL;
        }
        if (stream)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot receive SBI message",
                    "Requested MBS Session Update failed, the PCF did not answer", NULL);
        read_policy(mbs_sess);
        break;
    case SMF_MBS_PCF_OP_REPORT:
        read_policy(mbs_sess);
        break;
    case SMF_MBS_PCF_OP_DELETE:
        deleted_continue(mbs_sess, stream);
        break;
    default:
        break;
    }
}
