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

#include "pdu-chf.h"
#include "mbs-chf.h"
#include "sbi-path.h"
#include "event.h"

/* TS 32.291 V19.7.0 clause 6.1.8 (5MBS_CH): the same feature string as the charging of the MBS session: "5G Multicast
 * Service" and the MBS attributes of the PDU container information are attributes of that feature */
#define SMF_PDU_CHF_SUPP_FEAT_5MBS_CH "400000"

/* The triggers of this module and their Trigger Type (TS 32.255 V19.7.0 table 5.2.1.4-1: all of them are "Immediate
 * report" for the PDU session) */
enum { TRIG_JOIN = 0, TRIG_LEAVE, TRIG_METHOD, TRIG_NUM };

static const OpenAPI_trigger_type_e trigger_type[TRIG_NUM] = {
    [TRIG_JOIN] = OpenAPI_trigger_type_JOIN_MULTICAST,
    [TRIG_LEAVE] = OpenAPI_trigger_type_LEAVE_MULTICAST,
    [TRIG_METHOD] = OpenAPI_trigger_type_MBS_DELIVERY_METHOD_CHANGE,
};

/* The configuration */

static struct {
    bool on;
    bool local;
    char *uri;
    uint32_t rating_group;
    ogs_sbi_client_t *client;
} conf;

static smf_pdu_chf_sender_f sender;
static ogs_time_t (*clock_fn)(void);

static ogs_time_t now(void)
{
    return clock_fn ? clock_fn() : ogs_time_now();
}

void smf_pdu_chf_set_sender(smf_pdu_chf_sender_f s)
{
    sender = s;
}

void smf_pdu_chf_set_clock(ogs_time_t (*clock)(void))
{
    clock_fn = clock;
}

bool smf_pdu_chf_configure(const char *selection, const char *uri, const char *rating_group)
{
    bool local;
    char *end = NULL;
    unsigned long long rg;

    if (!selection)
        return false;
    /* Why: a discovery that finds nothing is not reported to the sender at once, so an order of both cannot be followed. */
    if (!strcmp(selection, "nrf"))
        local = false;
    else if (!strcmp(selection, "local"))
        local = true;
    else
        return false;
    if (local && (!uri || (strncmp(uri, "http://", 7) && strncmp(uri, "https://", 8))))
        return false;
    /* RatingGroup of TS 29.571 is an unsigned 32-bit number */
    if (!rating_group || !*rating_group || *rating_group == '-')
        return false;
    rg = strtoull(rating_group, &end, 10);
    if (*end || rg == 0 || rg > UINT32_MAX)
        return false;

    if (conf.uri) {
        ogs_free(conf.uri);
        conf.uri = NULL;
    }
    /* the client of the previous configuration stays with the SBI context */
    conf.client = NULL;
    conf.on = true;
    conf.local = local;
    conf.uri = local ? ogs_strdup(uri) : NULL;
    conf.rating_group = (uint32_t)rg;
    return true;
}

bool smf_pdu_chf_enabled(void)
{
    return conf.on;
}

/* The state of the charging of a PDU session */

typedef struct join_s {
    ogs_lnode_t lnode;
    char *id;                       /* the MbsSessionId as JSON text */
    smf_pdu_chf_delivery_e method;
    ogs_time_t since;               /* the start of the current counts */
    uint64_t downlink_volume;       /* the octets of the individual delivery since the counts started */
    bool usage_awaited;             /* the UPF is asked to end the individual delivery: the last usage comes with its answer */
    bool leaving;                   /* the UE left, and the leave is reported with that usage */
} join_t;

typedef struct container_s {
    ogs_lnode_t lnode;
    OpenAPI_trigger_type_e trigger;
    ogs_time_t timestamp;
    uint32_t seconds;
    uint32_t seq;
    char *id;
    smf_pdu_chf_delivery_e method;
    bool has_volume;                /* the container is of the individual delivery: its volume is the usage of the PDU session */
    uint64_t downlink_volume;
} container_t;

typedef struct pdu_chf_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t sess_id;

    bool active;                    /* a charging session is open at the CHF */
    smf_pdu_chf_op_e pending;       /* the request in flight */
    ogs_timer_t *timer;
    int serial;

    char *data_ref;                 /* the ChargingDataRef of the Location of the 201 */
    uint32_t invocation_seq;        /* of the last request sent: the first Initial has 1 */
    bool feature_5mbs;              /* "5MBS_CH" negotiated: set by the first answer */
    uint32_t next_local_seq;

    ogs_list_t joins;               /* join_t */
    ogs_list_t containers;          /* closed, to be sent with the next request */
    ogs_list_t inflight;            /* in the request in flight */
    bool update_wanted;
    OpenAPI_list_t *update_triggers;    /* trigger types (pointer-sized integers) of the next Update */
    OpenAPI_list_t *inflight_triggers;  /* those of the Update in flight */
    bool trig_enabled[TRIG_NUM];
} pdu_chf_t;

static ogs_list_t chf_list;

static pdu_chf_t *chf_find(ogs_pool_id_t sess_id)
{
    pdu_chf_t *chf;

    ogs_list_for_each(&chf_list, chf)
        if (chf->sess_id == sess_id)
            return chf;
    return NULL;
}

static pdu_chf_t *chf_get(const smf_sess_t *sess)
{
    pdu_chf_t *chf = chf_find(sess->id);
    int i;

    if (chf)
        return chf;
    chf = ogs_calloc(1, sizeof(*chf));
    ogs_assert(chf);
    chf->sess_id = sess->id;
    ogs_list_init(&chf->joins);
    ogs_list_init(&chf->containers);
    ogs_list_init(&chf->inflight);
    for (i = 0; i < TRIG_NUM; i++)
        chf->trig_enabled[i] = true;
    ogs_list_add(&chf_list, chf);
    return chf;
}

static void containers_free(ogs_list_t *list)
{
    container_t *c, *next;

    ogs_list_for_each_safe(list, next, c) {
        ogs_list_remove(list, c);
        if (c->id)
            ogs_free(c->id);
        ogs_free(c);
    }
}

static void chf_free(pdu_chf_t *chf)
{
    join_t *join, *next;

    ogs_list_remove(&chf_list, chf);
    if (chf->timer)
        ogs_timer_delete(chf->timer);
    if (chf->data_ref)
        ogs_free(chf->data_ref);
    ogs_list_for_each_safe(&chf->joins, next, join) {
        ogs_list_remove(&chf->joins, join);
        ogs_free(join->id);
        ogs_free(join);
    }
    containers_free(&chf->containers);
    containers_free(&chf->inflight);
    if (chf->update_triggers)
        OpenAPI_list_free(chf->update_triggers);
    if (chf->inflight_triggers)
        OpenAPI_list_free(chf->inflight_triggers);
    ogs_free(chf);
}

bool smf_pdu_chf_active(const smf_sess_t *sess)
{
    pdu_chf_t *chf = chf_find(sess->id);

    return chf && chf->active;
}

smf_pdu_chf_op_e smf_pdu_chf_pending(const smf_sess_t *sess)
{
    pdu_chf_t *chf = chf_find(sess->id);

    return chf ? chf->pending : SMF_PDU_CHF_OP_NONE;
}

/* The MbsSessionId of the MBS session as JSON text; NULL when the session has no identifier of a kind that it has */
static char *mbs_session_id_text(const smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_mbs_session_id_t *id = NULL;
    cJSON *json;
    char *text;

    if (mbs_sess->mbs_session_id.is_tmgi)
        id = OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(mbs_sess->tmgi), NULL,
                mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    else if (mbs_sess->mbs_session_id.is_ssm)
        id = OpenAPI_mbs_session_id_create(NULL, ogs_sbi_build_ssm(mbs_sess->mbs_session_id.ssm), NULL);
    if (!id)
        return NULL;
    json = OpenAPI_mbs_session_id_convertToJSON(id);
    OpenAPI_mbs_session_id_free(id);
    if (!json)
        return NULL;
    text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    return text;
}

static join_t *join_find(pdu_chf_t *chf, const char *id)
{
    join_t *join;

    ogs_list_for_each(&chf->joins, join)
        if (!strcmp(join->id, id))
            return join;
    return NULL;
}

/* The counts of a joined session close: the time since they started goes into a container (TS 32.255 V19.7.0 table
 * 5.2.1.4-2: "Close the counts and start new counts with time stamps") */
static void close_counts(pdu_chf_t *chf, join_t *join, OpenAPI_trigger_type_e trigger, ogs_time_t timestamp)
{
    container_t *c = ogs_calloc(1, sizeof(*c));

    ogs_assert(c);
    c->trigger = trigger;
    c->timestamp = timestamp;
    c->seconds = timestamp > join->since ? (uint32_t)ogs_time_sec(timestamp - join->since) : 0;
    c->seq = chf->next_local_seq++;
    c->id = ogs_strdup(join->id);
    c->method = join->method;
    /* Why: the amount of multicast data that reached the UE by its PDU session is the usage of the individual delivery, which the
     * SMF includes in the charging information.
     * Basis: 3GPP TS 32.255 V19.7.0, clause 5.1.3. */
    c->has_volume = join->method == SMF_PDU_CHF_DELIVERY_INDIVIDUAL;
    c->downlink_volume = join->downlink_volume;
    join->downlink_volume = 0;
    ogs_list_add(&chf->containers, c);
    join->since = timestamp;
}

static void want_update(pdu_chf_t *chf, int trigger)
{
    if (!chf->trig_enabled[trigger])
        return;
    if (!chf->update_triggers)
        chf->update_triggers = OpenAPI_list_create();
    OpenAPI_list_add(chf->update_triggers, (void *)((uintptr_t)trigger_type[trigger]));
    chf->update_wanted = true;
}

/* The request */

static OpenAPI_nf_identification_t *build_nf_consumer(void)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    OpenAPI_plmn_id_t *plmn = NULL;

    ogs_assert(self);
    if (self->num_of_plmn_id > 0)
        plmn = ogs_sbi_build_plmn_id(&self->plmn_id[0]);
    return OpenAPI_nf_identification_create(ogs_strdup(self->id), NULL, NULL, plmn, OpenAPI_node_functionality_SMF, NULL);
}

static cJSON *delivery_json(smf_pdu_chf_delivery_e method)
{
    return cJSON_CreateString(method == SMF_PDU_CHF_DELIVERY_INDIVIDUAL ? "INDIVIDUAL" : "SHARED");
}

/* Why: the usage of a joined multicast MBS session is the time, with the MBS session and the delivery method that the time
 * was in. Basis: 3GPP TS 32.255 V19.7.0, clause 5.1.3. */
static cJSON *build_usage(pdu_chf_t *chf, bool with_mbs)
{
    cJSON *usage, *containers;
    container_t *c;

    if (ogs_list_empty(&chf->inflight))
        return NULL;
    usage = cJSON_CreateObject();
    cJSON_AddNumberToObject(usage, "ratingGroup", conf.rating_group);
    containers = cJSON_AddArrayToObject(usage, "usedUnitContainer");
    ogs_list_for_each(&chf->inflight, c) {
        cJSON *item = cJSON_CreateObject(), *triggers = cJSON_AddArrayToObject(item, "triggers");
        OpenAPI_trigger_t *trigger = OpenAPI_trigger_create(c->trigger, OpenAPI_trigger_category_IMMEDIATE_REPORT,
                false, 0, false, 0, false, 0, false, 0, false, 0, NULL);
        char *timestamp = ogs_sbi_gmtime_string(c->timestamp);

        cJSON_AddItemToArray(triggers, OpenAPI_trigger_convertToJSON(trigger));
        OpenAPI_trigger_free(trigger);
        cJSON_AddStringToObject(item, "triggerTimestamp", timestamp);
        ogs_free(timestamp);
        cJSON_AddNumberToObject(item, "time", c->seconds);
        if (c->has_volume)
            cJSON_AddNumberToObject(item, "downlinkVolume", (double)c->downlink_volume);
        cJSON_AddNumberToObject(item, "localSequenceNumber", c->seq);
        if (with_mbs) {
            cJSON *info = cJSON_AddObjectToObject(item, "pDUContainerInformation");
            cJSON *id = cJSON_Parse(c->id);

            if (id)
                cJSON_AddItemToObject(info, "mBSSessionID", id);
            cJSON_AddItemToObject(info, "mBSDeliveryMethod", delivery_json(c->method));
        }
        cJSON_AddItemToArray(containers, item);
    }
    return usage;
}

/* The parts of the request that the generated model of the Charging Data Request does not have: the subscriber, the PDU
 * session charging information with the PDU session information and the 5G Multicast Service, and the used units with the
 * PDU container information. Why: the PDU session information has the identifier of the PDU session and its DNN, and the
 * 5G Multicast Service the MBS sessions that the PDU session has joined. Basis: 3GPP TS 32.291 V19.7.0, clause 6.1.6.2.2. */
static bool add_pdu_session_parts(ogs_sbi_request_t *request, smf_sess_t *sess, pdu_chf_t *chf, bool with_mbs)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    cJSON *root = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    cJSON *pdu, *info, *usage;
    join_t *join;
    char *content;

    if (!root || !smf_ue || !sess->session.name) {
        if (root)
            cJSON_Delete(root);
        ogs_error("The PDU session has no DNN or no UE: no Charging Data Request for it");
        return false;
    }
    if (smf_ue->supi)
        cJSON_AddStringToObject(root, "subscriberIdentifier", smf_ue->supi);
    pdu = cJSON_AddObjectToObject(root, "pDUSessionChargingInformation");
    cJSON_AddNumberToObject(pdu, "chargingId", sess->charging.id);
    info = cJSON_AddObjectToObject(pdu, "pduSessionInformation");
    cJSON_AddNumberToObject(info, "pduSessionID", sess->psi);
    cJSON_AddStringToObject(info, "dnnId", sess->session.name);
    if (with_mbs && !ogs_list_empty(&chf->joins)) {
        cJSON *service = cJSON_AddObjectToObject(info, "5GMulticastService");
        cJSON *ids = cJSON_AddArrayToObject(service, "mBSSessionIdList");

        ogs_list_for_each(&chf->joins, join) {
            cJSON *id = cJSON_Parse(join->id);

            if (id)
                cJSON_AddItemToArray(ids, id);
        }
    }
    usage = build_usage(chf, with_mbs);
    if (usage) {
        cJSON *list = cJSON_AddArrayToObject(root, "multipleUnitUsage");

        cJSON_AddItemToArray(list, usage);
    }
    content = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!content)
        return false;
    ogs_free(request->http.content);
    request->http.content = content;
    request->http.content_length = strlen(content);
    return true;
}

ogs_sbi_request_t *smf_pdu_chf_build(smf_sess_t *sess, void *data)
{
    smf_pdu_chf_op_e op = (smf_pdu_chf_op_e)(uintptr_t)data;
    pdu_chf_t *chf = chf_find(sess->id);
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    OpenAPI_charging_data_request_t *req;
    OpenAPI_list_t *triggers = NULL;
    bool with_mbs;

    ogs_assert(chf);
    ogs_assert(op == SMF_PDU_CHF_OP_CREATE || op == SMF_PDU_CHF_OP_UPDATE || op == SMF_PDU_CHF_OP_RELEASE);
    ogs_assert(op == SMF_PDU_CHF_OP_CREATE || chf->data_ref);

    /* TS 29.500 V19.7.1 clause 6.6.2: "Such attributes or enumerated values shall only be sent and such procedures shall
     * only be applied if the corresponding feature is supported." and "NOTE 2: The sender can send such information
     * before the supported features for a resource have been determined." */
    with_mbs = op == SMF_PDU_CHF_OP_CREATE || chf->feature_5mbs;

    if (op == SMF_PDU_CHF_OP_UPDATE && chf->inflight_triggers) {
        OpenAPI_lnode_t *node;

        triggers = OpenAPI_list_create();
        OpenAPI_list_for_each(chf->inflight_triggers, node)
            OpenAPI_list_add(triggers, OpenAPI_trigger_create((OpenAPI_trigger_type_e)((uintptr_t)node->data),
                        OpenAPI_trigger_category_IMMEDIATE_REPORT, false, 0, false, 0, false, 0, false, 0, false, 0,
                        NULL));
    } else if (op == SMF_PDU_CHF_OP_RELEASE) {
        triggers = OpenAPI_list_create();
        OpenAPI_list_add(triggers, OpenAPI_trigger_create(OpenAPI_trigger_type__FINAL,
                    OpenAPI_trigger_category_IMMEDIATE_REPORT, false, 0, false, 0, false, 0, false, 0, false, 0, NULL));
    }

    req = OpenAPI_charging_data_request_create(NULL, NULL, true, (int)sess->charging.id, build_nf_consumer(),
            ogs_sbi_gmtime_string(now()), (int)chf->invocation_seq, false, 0, NULL,
            op == SMF_PDU_CHF_OP_CREATE ? ogs_strdup(SMF_PDU_CHF_SUPP_FEAT_5MBS_CH) : NULL, NULL, NULL, triggers, NULL, NULL);
    ogs_assert(req);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nchf_convergedcharging);
    message.h.api.version = (char *)OGS_SBI_API_V3;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_CHARGING_DATA;
    if (op != SMF_PDU_CHF_OP_CREATE) {
        message.h.resource.component[1] = chf->data_ref;
        message.h.resource.component[2] = (char *)(op == SMF_PDU_CHF_OP_UPDATE ?
                OGS_SBI_RESOURCE_NAME_UPDATE : OGS_SBI_RESOURCE_NAME_RELEASE);
    }
    message.ChargingDataRequest = req;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);
    OpenAPI_charging_data_request_free(req);
    if (request && !add_pdu_session_parts(request, sess, chf, with_mbs)) {
        ogs_sbi_request_free(request);
        return NULL;
    }
    return request;
}

/* The exchange in flight */

static void timer_cb(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_PDU_CHF_TIMEOUT);

    ogs_assert(e);
    e->sess_id = (ogs_pool_id_t)((uintptr_t)data & 0xffffffffu);
    e->h.sbi.state = (int)((uintptr_t)data >> 32);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the timeout of the CHF");
        ogs_event_free(e);
    }
}

static void exchange_end(pdu_chf_t *chf)
{
    if (chf->timer)
        ogs_timer_stop(chf->timer);
    chf->pending = SMF_PDU_CHF_OP_NONE;
}

static bool default_sender(smf_sess_t *sess, smf_pdu_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), void *data)
{
    int state = SMF_PDU_CHF_XACT_FLAG | (int)op;

    if (conf.local)
        return smf_sbi_send_to_local_chf_of_sess(sess, conf.uri, &conf.client, build, state, data) == OGS_OK;
    return smf_sbi_discover_and_send(OpenAPI_service_name_nchf_convergedcharging, NULL, build, sess, NULL, state,
            data) == OGS_OK;
}

/* Sends one request: the containers that are closed go into it, and go back to the waiting ones when it cannot be sent */
static bool chf_send(smf_sess_t *sess, pdu_chf_t *chf, smf_pdu_chf_op_e op)
{
    ogs_time_t wait = ogs_local_conf()->time.message.sbi.client_wait_duration;
    container_t *c, *next;

    ogs_list_for_each_safe(&chf->containers, next, c) {
        ogs_list_remove(&chf->containers, c);
        ogs_list_add(&chf->inflight, c);
    }
    chf->invocation_seq++;
    if (op == SMF_PDU_CHF_OP_UPDATE) {
        if (chf->inflight_triggers)
            OpenAPI_list_free(chf->inflight_triggers);
        chf->inflight_triggers = chf->update_triggers;
        chf->update_triggers = NULL;
    }
    /* the Termination is not waited for: the state goes with the PDU session */
    if (op != SMF_PDU_CHF_OP_RELEASE) {
        if (!chf->timer) {
            chf->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_cb, NULL);
            ogs_assert(chf->timer);
        }
        chf->serial++;
        ogs_timer_start(chf->timer, wait);
        chf->timer->data = (void *)(((uintptr_t)chf->serial << 32) | sess->id);
        chf->pending = op;
    }

    if (!(sender ? sender : default_sender)(sess, op, smf_pdu_chf_build, (void *)(uintptr_t)op)) {
        ogs_error("PDU session [%d]: the request to the CHF could not be sent", sess->psi);
        exchange_end(chf);
        chf->invocation_seq--;
        ogs_list_for_each_safe(&chf->inflight, next, c) {
            ogs_list_remove(&chf->inflight, c);
            ogs_list_add(&chf->containers, c);
        }
        return false;
    }
    return true;
}

static void send_next(smf_sess_t *sess, pdu_chf_t *chf)
{
    if (!chf->active || chf->pending || !chf->update_wanted)
        return;
    chf->update_wanted = false;
    if (!chf_send(sess, chf, SMF_PDU_CHF_OP_UPDATE) && chf->inflight_triggers) {
        OpenAPI_list_free(chf->inflight_triggers);
        chf->inflight_triggers = NULL;
    }
}

/* The events of the PDU session */

void smf_pdu_chf_joined(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    pdu_chf_t *chf;
    join_t *join;
    char *id;

    if (!conf.on)
        return;
    id = mbs_session_id_text(mbs_sess);
    if (!id) {
        ogs_warn("PDU session [%d]: the MBS session has no identifier to charge by", sess->psi);
        return;
    }
    chf = chf_get(sess);
    if (join_find(chf, id)) {
        ogs_free(id);
        return;
    }
    join = ogs_calloc(1, sizeof(*join));
    ogs_assert(join);
    join->id = id;
    join->method = SMF_PDU_CHF_DELIVERY_SHARED;
    join->since = now();
    ogs_list_add(&chf->joins, join);

    if (!chf->active && !chf->pending) {
        /* Assumption: this SMF has no other charging of the PDU session, so the charging session opens with the first join
         * (TS 32.255 V19.7.0 clause 5.2.2.24.2 assumes "the ongoing charging session between SMF and CHF"); the join is in
         * the Initial. */
        if (!chf_send(sess, chf, SMF_PDU_CHF_OP_CREATE))
            ogs_warn("PDU session [%d]: the charging session at the CHF is not opened", sess->psi);
        return;
    }
    want_update(chf, TRIG_JOIN);
    send_next(sess, chf);
}

/* The UE left: the counts of the session close with the leave trigger and the join goes */
static void finish_leave(smf_sess_t *sess, pdu_chf_t *chf, join_t *join)
{
    if (chf->active || chf->pending) {
        close_counts(chf, join, trigger_type[TRIG_LEAVE], now());
        want_update(chf, TRIG_LEAVE);
    }
    ogs_list_remove(&chf->joins, join);
    ogs_free(join->id);
    ogs_free(join);
    send_next(sess, chf);
}

void smf_pdu_chf_left(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    pdu_chf_t *chf = chf_find(sess->id);
    join_t *join;
    char *id;

    if (!conf.on || !chf)
        return;
    id = mbs_session_id_text(mbs_sess);
    join = id ? join_find(chf, id) : NULL;
    if (id)
        ogs_free(id);
    if (!join)
        return;
    /* the usage of the individual delivery that the UPF has counted since its last report comes with its answer to the end of the
     * delivery: the leave is reported then, with that usage in its container */
    if (join->usage_awaited) {
        join->leaving = true;
        return;
    }
    finish_leave(sess, chf, join);
}

void smf_pdu_chf_usage_awaited(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    pdu_chf_t *chf = chf_find(sess->id);
    join_t *join;
    char *id;

    if (!conf.on || !chf)
        return;
    id = mbs_session_id_text(mbs_sess);
    join = id ? join_find(chf, id) : NULL;
    if (id)
        ogs_free(id);
    if (join && join->method == SMF_PDU_CHF_DELIVERY_INDIVIDUAL)
        join->usage_awaited = true;
}

void smf_pdu_chf_usage(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, uint64_t downlink_octets)
{
    pdu_chf_t *chf = chf_find(sess->id);
    join_t *join;
    char *id;

    if (!conf.on || !chf)
        return;
    id = mbs_session_id_text(mbs_sess);
    join = id ? join_find(chf, id) : NULL;
    if (id)
        ogs_free(id);
    if (join)
        join->downlink_volume += downlink_octets;
}

void smf_pdu_chf_usage_settled(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess)
{
    pdu_chf_t *chf = chf_find(sess->id);
    join_t *join;
    char *id;

    if (!conf.on || !chf)
        return;
    id = mbs_session_id_text(mbs_sess);
    join = id ? join_find(chf, id) : NULL;
    if (id)
        ogs_free(id);
    if (!join)
        return;
    join->usage_awaited = false;
    if (join->leaving)
        finish_leave(sess, chf, join);
}

void smf_pdu_chf_delivery_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, smf_pdu_chf_delivery_e method)
{
    pdu_chf_t *chf = chf_find(sess->id);
    join_t *join;
    char *id;

    if (!conf.on || !chf)
        return;
    id = mbs_session_id_text(mbs_sess);
    join = id ? join_find(chf, id) : NULL;
    if (id)
        ogs_free(id);
    if (!join || join->method == method || join->leaving)
        return;
    if (chf->active || chf->pending) {
        close_counts(chf, join, trigger_type[TRIG_METHOD], now());
        want_update(chf, TRIG_METHOD);
    }
    join->method = method;
    join->since = now();
    send_next(sess, chf);
}

/*
 * Why: the SMF tells the part that charges the PDU session when the delivery method of a joined multicast MBS session changes (the move
 * between an NG-RAN node with and without MBS), so that the time of each method is counted apart.
 * Basis: 3GPP TS 32.255 V19.7.0, clause 5.2.2.24.3.
 */
void smf_pdu_chf_delivery_observer(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool individual)
{
    smf_pdu_chf_delivery_changed(sess, mbs_sess, individual ? SMF_PDU_CHF_DELIVERY_INDIVIDUAL : SMF_PDU_CHF_DELIVERY_SHARED);
}

void smf_pdu_chf_sess_release(smf_sess_t *sess)
{
    pdu_chf_t *chf = chf_find(sess->id);
    join_t *join;

    if (!chf)
        return;
    if (chf->active && chf->data_ref) {
        ogs_list_for_each(&chf->joins, join)
            close_counts(chf, join, OpenAPI_trigger_type__FINAL, now());
        if (!chf_send(sess, chf, SMF_PDU_CHF_OP_RELEASE))
            ogs_warn("PDU session [%d]: the charging session [%s] at the CHF is not terminated", sess->psi,
                    chf->data_ref);
    }
    chf_free(chf);
}

/* The answers */

static const char *problem_cause(ogs_sbi_message_t *recvmsg)
{
    return recvmsg->ProblemDetails ? recvmsg->ProblemDetails->cause : NULL;
}

static bool take_data_ref(pdu_chf_t *chf, ogs_sbi_message_t *recvmsg)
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
        if (chf->data_ref)
            ogs_free(chf->data_ref);
        chf->data_ref = ogs_strdup(location_message.h.resource.component[1]);
        ogs_assert(chf->data_ref);
        ok = true;
    }
    ogs_sbi_header_free(&header);
    return ok;
}

static bool feature_5mbs_of(const char *supported_features)
{
    size_t len;
    char c;
    int v;

    if (!supported_features)
        return false;
    len = strlen(supported_features);
    /* the sixth character from the end holds features 21 to 24; "400000" is feature 23 */
    if (len < 6)
        return false;
    c = supported_features[len - 6];
    v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : 0;
    return (v & 0x4) != 0;
}

/* TS 32.290 V19.5.0 clause 5.4.5: "When the NF consumer receives a Triggers element it shall enable all triggers present
 * in the Triggers element and disable all other triggers at the same level." */
static void apply_triggers(pdu_chf_t *chf, OpenAPI_list_t *triggers)
{
    OpenAPI_lnode_t *node;
    bool present[TRIG_NUM] = { false };
    int i;

    if (!triggers)
        return;
    OpenAPI_list_for_each(triggers, node) {
        OpenAPI_trigger_t *t = node->data;

        for (i = 0; t && i < TRIG_NUM; i++)
            if (t->trigger_type == trigger_type[i])
                present[i] = true;
    }
    for (i = 0; i < TRIG_NUM; i++)
        chf->trig_enabled[i] = present[i];
}

static void containers_back(pdu_chf_t *chf)
{
    container_t *c, *next;

    ogs_list_for_each_safe(&chf->inflight, next, c) {
        ogs_list_remove(&chf->inflight, c);
        ogs_list_add(&chf->containers, c);
    }
}

void smf_pdu_chf_handle_response(smf_sess_t *sess, int state, ogs_sbi_message_t *recvmsg)
{
    pdu_chf_t *chf = chf_find(sess->id);
    smf_pdu_chf_op_e op = (smf_pdu_chf_op_e)(state & ~SMF_PDU_CHF_XACT_FLAG);
    smf_mbs_chf_outcome_e outcome;
    OpenAPI_charging_data_response_t *rsp = recvmsg->ChargingDataResponse;

    if (!chf || op != chf->pending)
        return;
    exchange_end(chf);
    /* the status that makes an answer good is that of the same operation of the MBS session charging */
    outcome = smf_mbs_chf_classify((smf_mbs_chf_op_e)op, recvmsg->res_status, problem_cause(recvmsg));
    if (outcome == SMF_MBS_CHF_OUTCOME_OK && rsp && rsp->invocation_result && rsp->invocation_result->error)
        outcome = SMF_MBS_CHF_OUTCOME_FAILED;

    if (op == SMF_PDU_CHF_OP_CREATE) {
        if (outcome == SMF_MBS_CHF_OUTCOME_OK && take_data_ref(chf, recvmsg)) {
            chf->active = true;
            chf->feature_5mbs = rsp && feature_5mbs_of(rsp->supported_features);
            if (rsp)
                apply_triggers(chf, rsp->triggers);
            containers_free(&chf->inflight);
            send_next(sess, chf);
            return;
        }
        /* Assumption: no clause says what the SMF does with a join when the CHF refuses or fails the charging of a
         * multicast service, which "may" be charged: the join stands, the PDU session has no charging session, and the next
         * join tries again. */
        ogs_error("PDU session [%d]: the CHF did not accept the Charging Data Request [Initial] (%d [%s])", sess->psi,
                recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        containers_back(chf);
        chf->update_wanted = false;
        if (chf->update_triggers) {
            OpenAPI_list_free(chf->update_triggers);
            chf->update_triggers = NULL;
        }
        return;
    }
    if (op == SMF_PDU_CHF_OP_UPDATE) {
        if (outcome == SMF_MBS_CHF_OUTCOME_OK) {
            containers_free(&chf->inflight);
            if (rsp)
                apply_triggers(chf, rsp->triggers);
        } else {
            /* the closed counts are kept for the next request */
            ogs_error("PDU session [%d]: the CHF did not accept the Charging Data Request [Update] (%d [%s])", sess->psi,
                    recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
            containers_back(chf);
            chf->update_wanted = false;
        }
        if (chf->inflight_triggers) {
            OpenAPI_list_free(chf->inflight_triggers);
            chf->inflight_triggers = NULL;
        }
        send_next(sess, chf);
    }
}

void smf_pdu_chf_timeout(ogs_pool_id_t sess_id, int serial)
{
    smf_sess_t *sess = smf_sess_find_by_id(sess_id);
    pdu_chf_t *chf = chf_find(sess_id);
    smf_pdu_chf_op_e op;

    if (!sess || !chf || chf->serial != serial || !chf->pending)
        return;
    op = chf->pending;
    ogs_error("PDU session [%d]: the CHF gave no answer in time", sess->psi);
    exchange_end(chf);
    containers_back(chf);
    if (chf->inflight_triggers) {
        OpenAPI_list_free(chf->inflight_triggers);
        chf->inflight_triggers = NULL;
    }
    chf->update_wanted = false;
    if (op == SMF_PDU_CHF_OP_CREATE && chf->update_triggers) {
        OpenAPI_list_free(chf->update_triggers);
        chf->update_triggers = NULL;
    }
}
