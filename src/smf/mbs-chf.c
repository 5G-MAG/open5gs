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

#include "mbs-chf.h"
#include "mbs-chf-info.h"
#include "mbs-pcc.h"
#include "mbs-charging.h"
#include "mbs-http.h"
#include "pfcp-path.h"
#include "nmbsmf-handler.h"
#include "sbi-path.h"
#include "event.h"

/* TS 32.291 V19.7.0 table 6.1.8-1, feature 23: "5MBS_CH | This feature indicates 5G multicast-broadcast services
 * charging." The SupportedFeatures string has one character for 4 features, the last one for features 1 to 4, so that
 * feature 23 is bit 3 of the sixth character from the end. */
#define SMF_MBS_CHF_SUPP_FEAT_5MBS_CH "400000"

/* TS 32.291 V19.7.0 clause 6.1.6.2.1.1: “Identifies service specific document that applies to the request, e.g. the
 * service specific document ('middle tier' TS) and 3GPP release the service specific document is based upon.”
 * (serviceSpecificationInfo) */
#define SERVICE_SPECIFICATION "TS 32.279 Release 19"

/* The default state of the triggers of the MB-SMF, TS 32.279 V19.0.0 table 5.2.1.2-1 (the column "Converged Charging
 * default category"); the CHF may enable, disable and change the category of those of them that the table allows. */
static const OpenAPI_trigger_category_e default_category[SMF_MBS_CHF_TRIGGER_NUM] = {
    [SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED] = OpenAPI_trigger_category_DEFERRED_REPORT,
    [SMF_MBS_CHF_TRIGGER_NGRAN_RELEASED] = OpenAPI_trigger_category_DEFERRED_REPORT,
    [SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED] = OpenAPI_trigger_category_DEFERRED_REPORT,
    [SMF_MBS_CHF_TRIGGER_UPF_RELEASED] = OpenAPI_trigger_category_DEFERRED_REPORT,
    [SMF_MBS_CHF_TRIGGER_ACTIVITY_ACTIVE] = OpenAPI_trigger_category_IMMEDIATE_REPORT,
    [SMF_MBS_CHF_TRIGGER_ACTIVITY_INACTIVE] = OpenAPI_trigger_category_IMMEDIATE_REPORT,
    [SMF_MBS_CHF_TRIGGER_CONTEXT_UPDATE] = OpenAPI_trigger_category_DEFERRED_REPORT,
};

static const OpenAPI_trigger_type_e trigger_type[SMF_MBS_CHF_TRIGGER_NUM] = {
    [SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED] = OpenAPI_trigger_type_MBS_CONNECTION_ESTABLISHED_WITH_NG_RAN,
    [SMF_MBS_CHF_TRIGGER_NGRAN_RELEASED] = OpenAPI_trigger_type_MBS_CONNECTION_RELEASED_WITH_NG_RAN,
    [SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED] = OpenAPI_trigger_type_MBS_CONNECTION_ESTABLISHED_WITH_UPF,
    [SMF_MBS_CHF_TRIGGER_UPF_RELEASED] = OpenAPI_trigger_type_MBS_CONNECTION_RELEASED_WITH_UPF,
    [SMF_MBS_CHF_TRIGGER_ACTIVITY_ACTIVE] = OpenAPI_trigger_type_MBS_SESSION_ACTIVITY_STATUS_CHANGE_TO_ACTIVE,
    [SMF_MBS_CHF_TRIGGER_ACTIVITY_INACTIVE] = OpenAPI_trigger_type_MBS_SESSION_ACTIVITY_STATUS_CHANGE_TO_INACTIVE,
    [SMF_MBS_CHF_TRIGGER_CONTEXT_UPDATE] = OpenAPI_trigger_type_MBS_SESSION_CONTEXT_UPDATE,
};

/* The configuration */

#define MAX_SELECTION 2
static struct {
    bool on;
    int num_selection;
    smf_mbs_chf_selection_e selection[MAX_SELECTION];
    char *uri;
    uint32_t rating_group;
    smf_mbs_chf_failure_handling_e failure_handling;
    ogs_sbi_client_t *local_client;
    char *mb_upf_id;                /* the NF instance ID of the MB-UPF (smf.mbsCharging.mbUpfId), NULL when not known */
} conf;

/* The NF instance ID of a UPF, by the PFCP address of the UPF (smf.mbsCharging.upfIds) */
typedef struct upf_id_s {
    ogs_lnode_t lnode;
    ogs_sockaddr_t *addr;
    char *id;
} upf_id_t;

static OGS_LIST(upf_id_list);

static smf_mbs_chf_sender_f sender;

static bool parse_selection(const char *text, smf_mbs_chf_selection_e *out, int *num)
{
    char *copy, *token, *save = NULL;
    int n = 0;

    if (!text || !*text)
        return false;
    copy = ogs_strdup(text);
    ogs_assert(copy);
    for (token = strtok_r(copy, ",", &save); token; token = strtok_r(NULL, ",", &save)) {
        smf_mbs_chf_selection_e s;

        if (!strcmp(token, "nrf"))
            s = SMF_MBS_CHF_SELECTION_NRF;
        else if (!strcmp(token, "local"))
            s = SMF_MBS_CHF_SELECTION_LOCAL;
        else
            goto fail;
        if (n >= MAX_SELECTION || (n == 1 && out[0] == s))
            goto fail;
        out[n++] = s;
    }
    if (!n)
        goto fail;
    *num = n;
    ogs_free(copy);
    return true;
fail:
    ogs_free(copy);
    return false;
}

bool smf_mbs_chf_configure(const char *selection, const char *uri, const char *rating_group,
        const char *failure_handling)
{
    smf_mbs_chf_selection_e sel[MAX_SELECTION];
    int num = 0, i;
    bool local = false;
    char *end = NULL;
    unsigned long long rg;
    smf_mbs_chf_failure_handling_e fh;

    if (!parse_selection(selection, sel, &num))
        return false;
    for (i = 0; i < num; i++)
        if (sel[i] == SMF_MBS_CHF_SELECTION_LOCAL)
            local = true;
    if (local && (!uri || !*uri))
        return false;
    /* RatingGroup of TS 29.571 is an unsigned 32-bit number */
    if (!rating_group || !*rating_group || *rating_group == '-')
        return false;
    rg = strtoull(rating_group, &end, 10);
    if (*end || rg == 0 || rg > UINT32_MAX)
        return false;
    if (!failure_handling)
        return false;
    if (!strcmp(failure_handling, "TERMINATE"))
        fh = SMF_MBS_CHF_FAILURE_HANDLING_TERMINATE;
    else if (!strcmp(failure_handling, "CONTINUE"))
        fh = SMF_MBS_CHF_FAILURE_HANDLING_CONTINUE;
    else if (!strcmp(failure_handling, "RETRY_AND_TERMINATE"))
        fh = SMF_MBS_CHF_FAILURE_HANDLING_RETRY_AND_TERMINATE;
    else
        return false;

    if (conf.uri) {
        ogs_free(conf.uri);
        conf.uri = NULL;
    }
    /* the client of the previous configuration stays with the SBI context */
    conf.local_client = NULL;
    conf.on = true;
    conf.num_selection = num;
    for (i = 0; i < num; i++)
        conf.selection[i] = sel[i];
    conf.uri = (local && uri) ? ogs_strdup(uri) : NULL;
    conf.rating_group = (uint32_t)rg;
    conf.failure_handling = fh;
    return true;
}

bool smf_mbs_chf_enabled(uint32_t *rating_group)
{
    if (!conf.on)
        return false;
    if (rating_group)
        *rating_group = conf.rating_group;
    return true;
}

/* The NfInstanceId of TS 29.571 is a UUID: 8-4-4-4-12 hexadecimal digits */
static bool is_nf_instance_id(const char *id)
{
    int i;

    if (!id || strlen(id) != 36)
        return false;
    for (i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != '-')
                return false;
        } else if (!isxdigit((unsigned char)id[i])) {
            return false;
        }
    }
    return true;
}

bool smf_mbs_chf_set_mb_upf_id(const char *id)
{
    if (id && !is_nf_instance_id(id))
        return false;
    if (conf.mb_upf_id) {
        ogs_free(conf.mb_upf_id);
        conf.mb_upf_id = NULL;
    }
    if (id)
        conf.mb_upf_id = ogs_strdup(id);
    return true;
}

void smf_mbs_chf_clear_upf_ids(void)
{
    upf_id_t *entry, *next;

    ogs_list_for_each_safe(&upf_id_list, next, entry) {
        ogs_list_remove(&upf_id_list, entry);
        ogs_freeaddrinfo(entry->addr);
        ogs_free(entry->id);
        ogs_free(entry);
    }
}

bool smf_mbs_chf_add_upf_id(const char *address, const char *id)
{
    upf_id_t *entry;
    ogs_sockaddr_t *addr = NULL;

    if (!address || !id || !is_nf_instance_id(id))
        return false;
    if (ogs_addaddrinfo(&addr, AF_UNSPEC, address, 0, 0) != OGS_OK || !addr)
        return false;
    entry = ogs_calloc(1, sizeof(*entry));
    ogs_assert(entry);
    entry->addr = addr;
    entry->id = ogs_strdup(id);
    ogs_list_add(&upf_id_list, entry);
    return true;
}

/* The NF instance IDs of the UPFs that have an N19mb DL tunnel of the session (the UPFs of the PDU sessions that joined it and
 * receive it by 5GC individual MBS traffic delivery), each once, as far as the configuration gives one for the PFCP address of
 * the UPF. NULL when there is none. */
static OpenAPI_list_t *build_upf_ids(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *ids = NULL;
    smf_mbs_n19mb_upf_t *upf;

    ogs_list_for_each(&mbs_sess->n19mb_upf_list, upf) {
        upf_id_t *entry;
        ogs_sockaddr_t *addr;

        if (!upf->node)
            continue;
        ogs_list_for_each(&upf_id_list, entry) {
            OpenAPI_lnode_t *seen;
            bool found = false, known = false;

            for (addr = upf->node->addr_list; addr && !found; addr = addr->next)
                found = ogs_sockaddr_is_equal_addr(addr, entry->addr);
            if (!found)
                continue;
            if (ids)
                OpenAPI_list_for_each(ids, seen)
                    if (!strcmp(seen->data, entry->id))
                        known = true;
            if (known)
                continue;
            if (!ids)
                ids = OpenAPI_list_create();
            OpenAPI_list_add(ids, ogs_strdup(entry->id));
        }
    }
    return ids;
}

/* The state of the charging of a session */

typedef struct container_s {
    ogs_lnode_t lnode;
    OpenAPI_trigger_type_e trigger;
    OpenAPI_trigger_category_e category;
    ogs_time_t timestamp;
    uint32_t seconds;
    bool has_volume;
    uint64_t downlink_volume;
    uint32_t seq;
    ogs_time_t first_usage, last_usage; /* 0: nothing was sent */
    OpenAPI_qos_data_t *qos;        /* applied while the usage was counted, NULL when it has no one */
    OpenAPI_list_t *ran_ids;        /* char * of the NG-RAN nodes that established a connection */
} container_t;

typedef struct event_s {
    ogs_lnode_t lnode;
    smf_mbs_chf_trigger_e trigger;
    ogs_time_t timestamp;
    char *ran_id;
} event_t;

struct smf_mbs_chf_s {
    bool active;                    /* a charging session is open at the CHF (or being opened) */
    smf_mbs_chf_op_e pending;       /* the request in flight */
    ogs_timer_t *timer;
    int serial;
    ogs_pool_id_t stream_id;        /* the Create request of the MBS session that waits for the Initial */
    int selection_index;            /* the option of conf.selection in use */

    uint32_t charging_id;
    char *data_ref;                 /* the ChargingDataRef of the Location of the 201 */
    uint32_t invocation_seq;        /* of the last request sent: the first Initial has 1 */
    bool feature_5mbs;              /* "5MBS_CH" negotiated: set by the first answer */
    smf_mbs_chf_failure_handling_e failure_handling;

    ogs_time_t start_time;
    ogs_time_t count_start;         /* the start of the current counts */
    uint64_t count_volume;
    bool count_has_volume;
    ogs_time_t count_first, count_last; /* the first and the last packet of the current counts */
    OpenAPI_qos_data_t *count_qos;  /* at the start of the current counts */
    bool retransmission;            /* the request goes again, to another CHF */
    uint32_t next_local_seq;
    ogs_list_t containers;          /* closed, to be sent with the next request */
    ogs_list_t inflight;            /* in the request in flight */
    ogs_list_t events;              /* waiting for the usage report of a Query URR */
    bool update_wanted;             /* an immediate event waits for the request in flight to be answered */
    bool release_wanted;
    OpenAPI_list_t *update_triggers;/* the trigger type and category (pointer-sized integers) of the events of the next Update */
    bool keep_session;              /* the Termination is for the abort of the CHF: the MBS session goes on */
    OpenAPI_list_t *inflight_triggers;  /* those of the Update in flight */

    struct { bool enabled; OpenAPI_trigger_category_e category; } trig[SMF_MBS_CHF_TRIGGER_NUM];
};

static struct smf_mbs_chf_s *chf_get(smf_mbs_sess_t *mbs_sess, bool create)
{
    int i;

    if (!mbs_sess->chf && create) {
        mbs_sess->chf = ogs_calloc(1, sizeof(*mbs_sess->chf));
        ogs_assert(mbs_sess->chf);
        ogs_list_init(&mbs_sess->chf->containers);
        ogs_list_init(&mbs_sess->chf->inflight);
        ogs_list_init(&mbs_sess->chf->events);
        for (i = 0; i < SMF_MBS_CHF_TRIGGER_NUM; i++) {
            mbs_sess->chf->trig[i].enabled = true;
            mbs_sess->chf->trig[i].category = default_category[i];
        }
        mbs_sess->chf->failure_handling = conf.failure_handling;
    }
    return mbs_sess->chf;
}

static void container_free(container_t *c)
{
    if (c->qos)
        OpenAPI_qos_data_free(c->qos);
    if (c->ran_ids) {
        OpenAPI_lnode_t *node;

        OpenAPI_list_for_each(c->ran_ids, node)
            ogs_free(node->data);
        OpenAPI_list_free(c->ran_ids);
    }
    ogs_free(c);
}

static void containers_free(ogs_list_t *list)
{
    container_t *c, *next;

    ogs_list_for_each_safe(list, next, c) {
        ogs_list_remove(list, c);
        container_free(c);
    }
}

static void events_free(ogs_list_t *list)
{
    event_t *e, *next;

    ogs_list_for_each_safe(list, next, e) {
        ogs_list_remove(list, e);
        if (e->ran_id)
            ogs_free(e->ran_id);
        ogs_free(e);
    }
}

static void timer_cb(void *data)
{
    smf_event_t *e = smf_event_new(SMF_EVT_MBS_CHF_TIMEOUT);

    ogs_assert(e);
    e->mbs_sess_id = (ogs_pool_id_t)((uintptr_t)data & 0xffffffffu);
    e->h.sbi.state = (int)((uintptr_t)data >> 32);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed for the timeout of the CHF");
        ogs_event_free(e);
    }
}

void smf_mbs_chf_sess_clear(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    if (!chf)
        return;
    if (chf->active && chf->data_ref && chf->pending != SMF_MBS_CHF_OP_RELEASE)
        ogs_warn("MBS Session mbsSessionRef[%s]: the charging session [%s] at the CHF is not terminated: the MBS "
                "session is removed without a Charging Data Request [Termination]", mbs_sess->mbs_session_ref,
                chf->data_ref);
    if (chf->timer)
        ogs_timer_delete(chf->timer);
    if (chf->data_ref)
        ogs_free(chf->data_ref);
    containers_free(&chf->containers);
    containers_free(&chf->inflight);
    events_free(&chf->events);
    if (chf->count_qos)
        OpenAPI_qos_data_free(chf->count_qos);
    if (chf->update_triggers)
        OpenAPI_list_free(chf->update_triggers);
    if (chf->inflight_triggers)
        OpenAPI_list_free(chf->inflight_triggers);
    ogs_free(chf);
    mbs_sess->chf = NULL;
}

smf_mbs_chf_op_e smf_mbs_chf_pending(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->chf ? mbs_sess->chf->pending : SMF_MBS_CHF_OP_NONE;
}

bool smf_mbs_chf_active(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->chf && mbs_sess->chf->active;
}

int smf_mbs_chf_containers_waiting(const smf_mbs_sess_t *mbs_sess)
{
    int n = 0;
    container_t *c;

    if (!mbs_sess->chf)
        return 0;
    ogs_list_for_each(&mbs_sess->chf->containers, c)
        n++;
    return n;
}

bool smf_mbs_chf_trigger_enabled(const smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger,
        OpenAPI_trigger_category_e *category)
{
    if (!mbs_sess->chf || trigger >= SMF_MBS_CHF_TRIGGER_NUM)
        return false;
    if (category)
        *category = mbs_sess->chf->trig[trigger].category;
    return mbs_sess->chf->trig[trigger].enabled;
}

/* The request */

static OpenAPI_mbs_session_id_t *build_mbs_session_id(const smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->mbs_session_id.is_tmgi)
        return OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi(mbs_sess->tmgi), NULL,
                mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    if (mbs_sess->mbs_session_id.is_ssm)
        return OpenAPI_mbs_session_id_create(NULL, ogs_sbi_build_ssm(mbs_sess->mbs_session_id.ssm), NULL);
    return NULL;
}

/* TS 32.279 V19.0.0 table 6.1.1.2-1, "NF Consumer Identification | M" with "NF Functionality | M": the MB-SMF; TS 32.291
 * V19.7.0 clause 6.1.6.2.1.4: "At least one of the nFName or nFIPv4Address or nFIPv6Address shall be present." The
 * NF Name is the NF instance ID of this MB-SMF (that of the SMF process when no MB-SMF instance is registered). */
static OpenAPI_nf_identification_t *build_nf_consumer(void)
{
    ogs_sbi_nf_instance_t *self = smf_sbi_mbs_nf_instance();
    OpenAPI_plmn_id_t *plmn = NULL;

    if (!self)
        self = ogs_sbi_self()->nf_instance;
    ogs_assert(self);
    if (self->num_of_plmn_id > 0)
        plmn = ogs_sbi_build_plmn_id(&self->plmn_id[0]);
    return OpenAPI_nf_identification_create(ogs_strdup(self->id), NULL, NULL, plmn,
            OpenAPI_node_functionality_MB_SMF, NULL);
}

static OpenAPI_mbs_service_type_e service_type_of(const smf_mbs_sess_t *mbs_sess)
{
    if (mbs_sess->service_type && !ogs_strcasecmp(mbs_sess->service_type, "MULTICAST"))
        return OpenAPI_mbs_service_type_MULTICAST;
    return OpenAPI_mbs_service_type_BROADCAST;
}

/* Whether \p ran_id is among the NG-RAN IDs of \p seen */
static bool ran_id_seen(OpenAPI_list_t *seen, const char *ran_id)
{
    OpenAPI_lnode_t *node;

    OpenAPI_list_for_each(seen, node)
        if (!strcmp(node->data, ran_id))
            return true;
    return false;
}

/* The NG-RAN nodes that have a connection with the MBS session, once each, as GlobalRanNodeId objects: those of the N3mb
 * DL tunnels and those of the shared delivery. NULL when there is none. */
static OpenAPI_list_t *build_ran_node_ids(smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *nodes = OpenAPI_list_create(), *seen = OpenAPI_list_create();
    smf_mbs_dl_tunnel_t *tunnel;
    smf_mbs_shared_node_t *shared;
    OpenAPI_lnode_t *node;

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->ran_id && !ran_id_seen(seen, tunnel->ran_id))
            OpenAPI_list_add(seen, tunnel->ran_id);
    ogs_list_for_each(&mbs_sess->shared_node_list, shared)
        if (shared->ran_id && !ran_id_seen(seen, shared->ran_id))
            OpenAPI_list_add(seen, shared->ran_id);
    OpenAPI_list_for_each(seen, node) {
        cJSON *json = cJSON_Parse(node->data);
        OpenAPI_global_ran_node_id_t *ran = json ? OpenAPI_global_ran_node_id_parseFromJSON(json) : NULL;

        if (json)
            cJSON_Delete(json);
        if (ran)
            OpenAPI_list_add(nodes, ran);
        else
            ogs_error("the NG-RAN ID [%s] is not a GlobalRanNodeId: it is not reported", (char *)node->data);
    }
    OpenAPI_list_free(seen);
    if (!nodes->count) {
        OpenAPI_list_free(nodes);
        return NULL;
    }
    return nodes;
}

/* The AMF that serves the MBS session: the first one of the broadcast context, or of the shared delivery of a multicast
 * session, that is known by its NF instance ID. NULL when there is none. */
static OpenAPI_serving_network_function_id_t *build_serving_nf(smf_mbs_sess_t *mbs_sess)
{
    const char *id = NULL;
    smf_mbs_amf_t *amf;
    OpenAPI_plmn_id_t *plmn = NULL;

    ogs_list_for_each(&mbs_sess->amf_list, amf) {
        if (amf->nf_instance_id) {
            id = amf->nf_instance_id;
            if (amf->amf_set.known && amf->amf_set.has_plmn)
                plmn = ogs_sbi_build_plmn_id(&amf->amf_set.plmn_id);
            break;
        }
    }
    if (!id)
        smf_mbs_sess_shared_amf_instances(mbs_sess, &id, 1);
    if (!id)
        return NULL;
    /* the AMF Identifier (the AMF Region ID, the AMF Set ID and the AMF Pointer) is not given: the pointer is not known */
    return OpenAPI_serving_network_function_id_create(
            OpenAPI_nf_identification_create(ogs_strdup(id), NULL, NULL, plmn, OpenAPI_node_functionality_AMF, NULL),
            NULL);
}

/* TS 32.279 V19.0.0 table 6.2.2-1 gives the MBS Session Charging Information to all of Initial, Update and
 * Termination, with MBS Session Start Time in the Initial only ("I---") and MBS Session Stop Time in the Termination only
 * ("--T-"), MBS Session Activity Status in the Update and the Termination ("-UT-") and Serving Network Function ID in all
 * of them ("IUT-"). */
static OpenAPI_mbs_session_charging_information_t *build_mbs_info(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op,
        ogs_time_t now)
{
    OpenAPI_mbs_session_id_t *id = build_mbs_session_id(mbs_sess);
    OpenAPI_service_area_t *service_area = NULL;
    OpenAPI_mbs_service_area_t *area = NULL;
    OpenAPI_list_t *upf_ids = NULL, *ran_ids;
    OpenAPI_mbs_session_activity_status_e status = OpenAPI_mbs_session_activity_status_NULL;
    char *start = NULL, *stop = NULL;

    if (!id)
        return NULL;
    if (op == SMF_MBS_CHF_OP_CREATE)
        start = ogs_sbi_gmtime_string(mbs_sess->chf->start_time);
    if (op == SMF_MBS_CHF_OP_RELEASE)
        stop = ogs_sbi_gmtime_string(now);
    /* Why: the activity status is that of a multicast MBS session, in the Update and the Termination only.
     * Basis: 3GPP TS 32.279 V19.0.0, clause 6.2.1.2. */
    if (op != SMF_MBS_CHF_OP_CREATE && service_type_of(mbs_sess) == OpenAPI_mbs_service_type_MULTICAST)
        status = mbs_sess->activity_status;
    /* The charging information names the area over which the MBS session data is distributed, as the AF gave it.
     * Basis: 3GPP TS 32.279 V19.0.0, clause 5.1.3. */
    if (mbs_sess->mbs_service_area)
        area = ogs_sbi_build_mbs_service_area(mbs_sess->mbs_service_area);
    /* Why: the service area lists the UPFs and the NG-RAN nodes that have established tunnels with the MB-UPF, not the MB-UPF itself;
     * a broadcast MBS session has tunnels with NG-RAN nodes only (the N3mb DL tunnels), so it lists no UPF.
     * Basis: 3GPP TS 32.279 V19.0.0, clause 5.1.3. */
    upf_ids = build_upf_ids(mbs_sess);
    ran_ids = build_ran_node_ids(mbs_sess);
    if (area || upf_ids || ran_ids)
        service_area = OpenAPI_service_area_create(false, area, upf_ids, ran_ids);
    return OpenAPI_mbs_session_charging_information_create(id, service_type_of(mbs_sess), service_area, start, stop,
            status, build_serving_nf(mbs_sess));
}

static OpenAPI_used_unit_container_t *build_container(const container_t *c, bool with_mbs,
        OpenAPI_metering_method_e method)
{
    /* the counts that the method meters: the duration, the volume, or both; an event has neither */
    bool metered_time = method == OpenAPI_metering_method_DURATION || method == OpenAPI_metering_method_DURATION_VOLUME;
    bool metered_volume = method == OpenAPI_metering_method_VOLUME || method == OpenAPI_metering_method_DURATION_VOLUME;

    OpenAPI_list_t *triggers = OpenAPI_list_create();
    OpenAPI_mbs_container_information_t *info = NULL;
    OpenAPI_established_connection_info_t *est = NULL;

    OpenAPI_list_add(triggers, OpenAPI_trigger_create(c->trigger, c->category, false, 0, false, 0, false, 0, false, 0,
            false, 0, NULL));

    if (with_mbs) {
        if (c->ran_ids && c->ran_ids->count) {
            OpenAPI_list_t *nodes = OpenAPI_list_create();
            OpenAPI_lnode_t *node;

            OpenAPI_list_for_each(c->ran_ids, node) {
                cJSON *json = cJSON_Parse(node->data);
                OpenAPI_global_ran_node_id_t *ran = json ? OpenAPI_global_ran_node_id_parseFromJSON(json) : NULL;

                if (json)
                    cJSON_Delete(json);
                if (ran)
                    OpenAPI_list_add(nodes, ran);
                else
                    ogs_error("the NG-RAN ID [%s] is not a GlobalRanNodeId: it is not reported", (char *)node->data);
            }
            if (nodes->count)
                est = OpenAPI_established_connection_info_create(NULL, nodes);
            else
                OpenAPI_list_free(nodes);
        }
        if (est || c->qos || c->first_usage)
            info = OpenAPI_mbs_container_information_create(
                    c->first_usage ? ogs_sbi_gmtime_string(c->first_usage) : NULL,
                    c->first_usage ? ogs_sbi_gmtime_string(c->last_usage) : NULL, false,
                    c->qos ? OpenAPI_qos_data_copy(NULL, c->qos) : NULL, est);
    }

    return OpenAPI_used_unit_container_create(OpenAPI_quota_management_indicator_NULL, triggers,
            ogs_sbi_gmtime_string(c->timestamp), metered_time, metered_time ? (int)c->seconds : 0,
            metered_volume && c->has_volume, metered_volume ? (long)c->downlink_volume : 0, (int)c->seq, NULL, info);
}

/* The Used Unit Containers go into the Multiple Unit Usage of the rating group (TS 32.279 table 6.1.1.2-1: "Multiple Unit
 * Usage | OC", "Rating Group | M", "Used Unit Container | OC") */
static OpenAPI_list_t *build_usage(struct smf_mbs_chf_s *chf, const smf_mbs_sess_t *mbs_sess, bool with_mbs)
{
    OpenAPI_list_t *usage, *list;
    OpenAPI_metering_method_e method = smf_mbs_charging_metering_method(mbs_sess);
    container_t *c;
    uint32_t rating_group = 0;

    if (ogs_list_empty(&chf->inflight))
        return NULL;
    /* Why: the rating group of the MBS charging data of the decision counts the usage, else the configured one.
     * Basis: 3GPP TS 29.537 V19.4.0, clause 6.1.6.2.13. */
    if (!smf_mbs_pcc_charging(mbs_sess, &rating_group, NULL) || !rating_group)
        rating_group = conf.rating_group;
    list = OpenAPI_list_create();
    ogs_list_for_each(&chf->inflight, c)
        OpenAPI_list_add(list, build_container(c, with_mbs, method));
    usage = OpenAPI_list_create();
    /* Why: the usage is that of the MB-UPF of the session, which is named when its NF instance ID is known.
     * Basis: 3GPP TS 32.279 V19.0.0, clause 6.1.1.2. */
    OpenAPI_list_add(usage, OpenAPI_multiple_unit_usage_create((int)rating_group, NULL, list,
                conf.mb_upf_id ? ogs_strdup(conf.mb_upf_id) : NULL));
    return usage;
}

/* TS 32.291 V19.7.0 clause 6.1.6.2.1.1, notifyUri: "Identifies the recipient of Notifications sent by the CHF. In case of
 * session based charging it shall be present in create request message, and may be present in update." The URI is this
 * MB-SMF's own (TS 32.291 V19.7.0 clause 6.1.5.2.2), and ends with the reference of the MBS session. NULL when this process has no
 * SBI server. */
static char *build_notify_uri(const smf_mbs_sess_t *mbs_sess)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;

    if (!server || !mbs_sess->mbs_session_ref)
        return NULL;
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nchf_convergedcharging);
    header.api.version = (char *)OGS_SBI_API_V3;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_MBS_CHARGING_NOTIFY;
    header.resource.component[1] = mbs_sess->mbs_session_ref;
    return ogs_sbi_server_uri(server, &header);
}

ogs_sbi_request_t *smf_nchf_convergedcharging_build(smf_mbs_sess_t *mbs_sess, void *data)
{
    smf_mbs_chf_op_e op = (smf_mbs_chf_op_e)(uintptr_t)data;
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    OpenAPI_charging_data_request_t *req;
    OpenAPI_list_t *triggers = NULL;
    ogs_time_t now = ogs_time_now();
    bool with_mbs;
    char *data_ref_copy = NULL;

    ogs_assert(chf);
    ogs_assert(op == SMF_MBS_CHF_OP_CREATE || op == SMF_MBS_CHF_OP_UPDATE || op == SMF_MBS_CHF_OP_RELEASE);
    ogs_assert(op == SMF_MBS_CHF_OP_CREATE || chf->data_ref);

    /* TS 29.500 V19.7.1 clause 6.6.2: "Such attributes or enumerated values shall only be sent and such procedures shall
     * only be applied if the corresponding feature is supported." and "NOTE 2: The sender can send such information
     * before the supported features for a resource have been determined." */
    with_mbs = op == SMF_MBS_CHF_OP_CREATE || chf->feature_5mbs;

    if (op == SMF_MBS_CHF_OP_UPDATE && chf->inflight_triggers) {
        OpenAPI_lnode_t *node;

        triggers = OpenAPI_list_create();
        OpenAPI_list_for_each(chf->inflight_triggers, node) {
            uintptr_t v = (uintptr_t)node->data;

            OpenAPI_list_add(triggers, OpenAPI_trigger_create((OpenAPI_trigger_type_e)(v & 0xffff),
                        (OpenAPI_trigger_category_e)(v >> 16), false, 0, false, 0, false, 0, false, 0, false, 0, NULL));
        }
    } else if (op == SMF_MBS_CHF_OP_RELEASE) {
        triggers = OpenAPI_list_create();
        OpenAPI_list_add(triggers, OpenAPI_trigger_create(OpenAPI_trigger_type__FINAL,
                    OpenAPI_trigger_category_IMMEDIATE_REPORT, false, 0, false, 0, false, 0, false, 0, false, 0, NULL));
    }

    req = OpenAPI_charging_data_request_create(NULL, smf_mbs_chf_tenant_identifier(mbs_sess), true, (int)chf->charging_id,
            build_nf_consumer(), ogs_sbi_gmtime_string(now), (int)chf->invocation_seq, chf->retransmission, chf->retransmission,
            op == SMF_MBS_CHF_OP_CREATE ? build_notify_uri(mbs_sess) : NULL,
            op == SMF_MBS_CHF_OP_CREATE ? ogs_strdup(SMF_MBS_CHF_SUPP_FEAT_5MBS_CH) : NULL, ogs_strdup(SERVICE_SPECIFICATION),
            build_usage(chf, mbs_sess, with_mbs), triggers, NULL, with_mbs ? build_mbs_info(mbs_sess, op, now) : NULL);
    ogs_assert(req);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nchf_convergedcharging);
    message.h.api.version = (char *)OGS_SBI_API_V3;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_CHARGING_DATA;
    if (op != SMF_MBS_CHF_OP_CREATE) {
        data_ref_copy = chf->data_ref;
        message.h.resource.component[1] = data_ref_copy;
        message.h.resource.component[2] = (char *)(op == SMF_MBS_CHF_OP_UPDATE ?
                OGS_SBI_RESOURCE_NAME_UPDATE : OGS_SBI_RESOURCE_NAME_RELEASE);
    }
    message.ChargingDataRequest = req;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    OpenAPI_charging_data_request_free(req);
    return request;
}

/* The exchange in flight */

static void exchange_end(struct smf_mbs_chf_s *chf)
{
    if (chf->timer)
        ogs_timer_stop(chf->timer);
    chf->pending = SMF_MBS_CHF_OP_NONE;
    chf->retransmission = false;
}

static bool default_sender(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), void *data)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    smf_mbs_chf_selection_e sel = conf.selection[chf->selection_index];

    if (sel == SMF_MBS_CHF_SELECTION_NRF)
        return smf_sbi_old_discover_and_send(OpenAPI_service_name_nchf_convergedcharging, NULL, build, mbs_sess,
                NULL, (int)op, data) == OGS_OK;
    return smf_sbi_send_to_local_chf(mbs_sess, conf.uri, &conf.local_client, build, (int)op, data) == OGS_OK;
}

void smf_mbs_chf_set_sender(smf_mbs_chf_sender_f s)
{
    sender = s;
}

static bool chf_send(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    ogs_time_t wait = ogs_local_conf()->time.message.sbi.client_wait_duration;
    container_t *c, *next;

    ogs_assert(chf);
    ogs_assert(!chf->pending);

    /* the containers closed so far go into this request: back to the waiting ones if it fails */
    ogs_list_for_each_safe(&chf->containers, next, c) {
        ogs_list_remove(&chf->containers, c);
        ogs_list_add(&chf->inflight, c);
    }
    chf->invocation_seq++;
    if (op == SMF_MBS_CHF_OP_UPDATE) {
        if (chf->inflight_triggers)
            OpenAPI_list_free(chf->inflight_triggers);
        chf->inflight_triggers = chf->update_triggers;
        chf->update_triggers = NULL;
    }

    if (!chf->timer) {
        chf->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_cb, NULL);
        ogs_assert(chf->timer);
    }
    chf->serial++;
    ogs_timer_start(chf->timer, wait);
    chf->timer->data = (void *)(((uintptr_t)chf->serial << 32) | mbs_sess->id);
    chf->pending = op;

    if (!(sender ? sender : default_sender)(mbs_sess, op, smf_nchf_convergedcharging_build,
                (void *)(uintptr_t)op)) {
        ogs_error("MBS session mbsSessionRef[%s]: the request to the CHF could not be sent", mbs_sess->mbs_session_ref);
        exchange_end(chf);
        chf->invocation_seq--;
        /* the closed counts stay for the next request */
        ogs_list_for_each_safe(&chf->inflight, next, c) {
            ogs_list_remove(&chf->inflight, c);
            ogs_list_add(&chf->containers, c);
        }
        return false;
    }
    return true;
}

/* The answers */

smf_mbs_chf_outcome_e smf_mbs_chf_classify(smf_mbs_chf_op_e op, int status, const char *cause)
{
    if ((op == SMF_MBS_CHF_OP_CREATE && status == OGS_SBI_HTTP_STATUS_CREATED) ||
            (op == SMF_MBS_CHF_OP_UPDATE && status == OGS_SBI_HTTP_STATUS_OK) ||
            (op == SMF_MBS_CHF_OP_RELEASE && status == OGS_SBI_HTTP_STATUS_NO_CONTENT))
        return SMF_MBS_CHF_OUTCOME_OK;
    if (!cause)
        cause = "";
    /* TS 32.291 V19.7.0 table 6.1.7.3-1: "CHARGING_NOT_APPLICABLE | 403 Forbidden | The HTTP request is rejected by the CHF
     * since it has been determined that the service can be allowed to the end user without any charging or CDR creation." */
    if (status == OGS_SBI_HTTP_STATUS_FORBIDDEN && !strcmp(cause, "CHARGING_NOT_APPLICABLE"))
        return SMF_MBS_CHF_OUTCOME_NOT_APPLICABLE;
    /* "END_USER REQUEST_DENIED | 403 Forbidden | The HTTP request denied by the CHF due to restrictions or limitations
     * related to the end-user.", "QUOTA_LIMIT_REACHED | 403 Forbidden | The HTTP request denied by the CHF because the end
     * user's account could not cover the requested service." and "END_USER_REQUEST_REJECTED | 403 Forbidden | The HTTP
     * request rejected by the CHF due to end-user restrictions or limitations." */
    if (status == OGS_SBI_HTTP_STATUS_FORBIDDEN &&
            (!strcmp(cause, "END_USER_REQUEST_DENIED") || !strcmp(cause, "END_USER REQUEST_DENIED") ||
             !strcmp(cause, "QUOTA_LIMIT_REACHED") || !strcmp(cause, "END_USER_REQUEST_REJECTED")))
        return SMF_MBS_CHF_OUTCOME_DENIED;
    return SMF_MBS_CHF_OUTCOME_FAILED;
}

static ogs_sbi_stream_t *take_stream(struct smf_mbs_chf_s *chf)
{
    ogs_sbi_stream_t *stream = NULL;

    if (chf->stream_id >= OGS_MIN_POOL_ID && chf->stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(chf->stream_id);
    chf->stream_id = 0;
    return stream;
}

/* The Create of the MBS session goes on with the N4mb Session Establishment: steps 14 to 22 of TS 23.247 V19.3.0 clause
 * 7.1.1.2, after the charging of step 13ch of TS 32.279 V19.0.0 clause 5.2.2.2.2 */
static void default_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    if (!stream) {
        ogs_error("MBS session mbsSessionRef[%s]: the MBS Session Create request is no longer there",
                mbs_sess->mbs_session_ref);
        smf_nmbsmf_mbs_session_close(mbs_sess);
        return;
    }
    smf_nmbsmf_mbs_session_charged_continue(mbs_sess, stream);
}

static smf_mbs_chf_continue_f continue_fn = default_continue;

void smf_mbs_chf_set_continue(smf_mbs_chf_continue_f fn)
{
    continue_fn = fn ? fn : default_continue;
}

static void create_continue(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream)
{
    continue_fn(mbs_sess, stream);
}

/* The Initial did not give charging: the failure handling of the configuration (or of an earlier answer of the CHF)
 * decides, TS 32.290 V19.5.0 clause 5.5.1.1: "NF consumer (CTF) uses application level failure handling (Terminate,
 * Continue, Retry_and_terminate)." TS 32.291 V19.7.0 clause 6.1.6.3.11: Continue, "the service SHOULD be granted"; Terminate
 * and Retry_and_terminate "the service should not be granted when the charging data request can't be delivered" (the
 * alternative CHF that Retry_and_terminate tries first is not selected by this MB-SMF: it needs the failover of the CHF). */
static void create_failed(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, int status, const char *cause,
        const char *detail)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    if (chf->failure_handling == SMF_MBS_CHF_FAILURE_HANDLING_CONTINUE) {
        ogs_warn("MBS session mbsSessionRef[%s]: no charging session could be opened at the CHF (%s); failure handling "
                "CONTINUE: the MBS session starts without charging", mbs_sess->mbs_session_ref, detail);
        chf->active = false;
        create_continue(mbs_sess, stream);
        return;
    }
    ogs_error("MBS session mbsSessionRef[%s]: no charging session could be opened at the CHF (%s): the MBS session is "
            "not started", mbs_sess->mbs_session_ref, detail);
    if (stream)
        /* TS 29.500 V19.7.1 table 5.2.7.2-1: "TARGET_NF_NOT_REACHABLE | 504 Gateway Timeout | The request is not served as
         * the target NF is not reachable." for a CHF that gave no answer, "SYSTEM_FAILURE | 500 Internal Server Error | The
         * request is rejected due to generic error condition in the NF." for an answer that refuses (no clause of TS 32.279
         * or TS 29.532 names an error of the Nmbsmf_MBSSession Create for a charging failure) */
        ogs_sbi_server_send_error(stream, status, NULL, status == OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT ?
                "Cannot reach the CHF" : status == SMF_MBS_HTTP_STATUS_BAD_GATEWAY ? "Bad Gateway" : "Internal Server Error",
                "MBS Session Create failed, the charging of the MBS session was not accepted", cause);
    smf_nmbsmf_mbs_session_close(mbs_sess);
}

static void apply_failure_handling(struct smf_mbs_chf_s *chf, OpenAPI_invocation_result_t *result)
{
    if (!result || result->failure_handling == OpenAPI_failure_handling_NULL)
        return;
    /* TS 32.291 V19.7.0 clause 6.1.6.2.1.6, failureHandling: "The provided value shall always override any already existing
     * value in NF consumer." */
    switch (result->failure_handling) {
    case OpenAPI_failure_handling_TERMINATE:
        chf->failure_handling = SMF_MBS_CHF_FAILURE_HANDLING_TERMINATE;
        break;
    case OpenAPI_failure_handling__CONTINUE:
        chf->failure_handling = SMF_MBS_CHF_FAILURE_HANDLING_CONTINUE;
        break;
    case OpenAPI_failure_handling_RETRY_AND_TERMINATE:
        chf->failure_handling = SMF_MBS_CHF_FAILURE_HANDLING_RETRY_AND_TERMINATE;
        break;
    default:
        return;
    }
}

static int trigger_index(OpenAPI_trigger_type_e type)
{
    int i;

    for (i = 0; i < SMF_MBS_CHF_TRIGGER_NUM; i++)
        if (trigger_type[i] == type)
            return i;
    return -1;
}

/* TS 32.290 V19.5.0 clause 5.4.5: "When the NF consumer receives a Triggers element it shall enable all triggers present
 * in the Triggers element and disable all other triggers at the same level. The presence of the Triggers element without
 * any trigger type in a response message allows CHF to disable all the triggers at the NF Consumer for service session or
 * rating group." and "CHF may change the category of one or more triggers by using the Triggers element containing
 * category information in the response message." The triggers of TS 32.279 table 5.2.1.2-1 that the CHF may not disable
 * (start and end of the MBS session) are not among the ones kept here. */
static void apply_triggers(struct smf_mbs_chf_s *chf, OpenAPI_list_t *triggers)
{
    OpenAPI_lnode_t *node;
    bool present[SMF_MBS_CHF_TRIGGER_NUM] = { false };
    int i;

    if (!triggers)
        return;
    OpenAPI_list_for_each(triggers, node) {
        OpenAPI_trigger_t *t = node->data;
        int idx;

        if (!t)
            continue;
        idx = trigger_index(t->trigger_type);
        if (idx < 0)
            continue;       /* a trigger of the quota management or of a limit: not supported by this MB-SMF */
        present[idx] = true;
        chf->trig[idx].category = t->trigger_category == OpenAPI_trigger_category_NULL ? default_category[idx] :
            t->trigger_category;
    }
    for (i = 0; i < SMF_MBS_CHF_TRIGGER_NUM; i++) {
        chf->trig[i].enabled = present[i];
        if (!present[i])
            chf->trig[i].category = default_category[i];
    }
}

static bool feature_5mbs_of(const char *supported_features)
{
    size_t len;

    if (!supported_features)
        return false;
    len = strlen(supported_features);
    /* the sixth character from the end holds features 21 to 24; "400000" is feature 23 */
    if (len < 6)
        return false;
    {
        char c = supported_features[len - 6];
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 :
            (c >= 'A' && c <= 'F') ? c - 'A' + 10 : 0;

        return (v & 0x4) != 0;
    }
}

static bool take_data_ref(struct smf_mbs_chf_s *chf, ogs_sbi_message_t *recvmsg)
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

static const char *problem_cause(ogs_sbi_message_t *recvmsg)
{
    return recvmsg->ProblemDetails ? recvmsg->ProblemDetails->cause : NULL;
}

static void chargeable_event(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger, const char *ran_id,
        bool query_follows);
static void send_next(smf_mbs_sess_t *mbs_sess);
static bool termination_send(smf_mbs_sess_t *mbs_sess);

static void create_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    ogs_sbi_stream_t *stream = take_stream(chf);
    smf_mbs_chf_outcome_e outcome = smf_mbs_chf_classify(SMF_MBS_CHF_OP_CREATE, recvmsg->res_status,
            problem_cause(recvmsg));
    OpenAPI_charging_data_response_t *rsp = recvmsg->ChargingDataResponse;

    exchange_end(chf);

    if (outcome == SMF_MBS_CHF_OUTCOME_OK) {
        /* TS 32.290 V19.5.0 clause 5.5.3: “Any Invocation Result Code value different than success takes precedence over
         * the set of "Multiple Unit Information" Result Codes.” */
        if (rsp && rsp->invocation_result && rsp->invocation_result->error) {
            ogs_error("MBS session mbsSessionRef[%s]: the CHF answered the Initial with an Invocation Result [%s]",
                    mbs_sess->mbs_session_ref, rsp->invocation_result->error->cause ?
                    rsp->invocation_result->error->cause : "");
            apply_failure_handling(chf, rsp->invocation_result);
            create_failed(mbs_sess, stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE",
                    "Invocation Result of the answer");
            return;
        }
        if (!take_data_ref(chf, recvmsg)) {
            /* without the URI the charging session cannot be updated or terminated */
            create_failed(mbs_sess, stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE",
                    "the 201 has no Location with a ChargingDataRef");
            return;
        }
        chf->active = true;
        chf->feature_5mbs = rsp && feature_5mbs_of(rsp->supported_features);
        if (!chf->feature_5mbs)
            ogs_warn("MBS session mbsSessionRef[%s]: the CHF does not support 5MBS_CH: the MBS attributes are not sent "
                    "after the Initial", mbs_sess->mbs_session_ref);
        if (rsp) {
            apply_failure_handling(chf, rsp->invocation_result);
            apply_triggers(chf, rsp->triggers);
        }
        ogs_info("MBS session mbsSessionRef[%s]: charging session [%s] opened at the CHF, charging identifier [%u]",
                mbs_sess->mbs_session_ref, chf->data_ref, chf->charging_id);
        create_continue(mbs_sess, stream);
        return;
    }

    if (outcome == SMF_MBS_CHF_OUTCOME_NOT_APPLICABLE) {
        ogs_info("MBS session mbsSessionRef[%s]: the CHF answered CHARGING_NOT_APPLICABLE: the MBS session starts without "
                "charging", mbs_sess->mbs_session_ref);
        chf->active = false;
        create_continue(mbs_sess, stream);
        return;
    }

    if (outcome == SMF_MBS_CHF_OUTCOME_DENIED) {
        ogs_error("MBS session mbsSessionRef[%s]: the CHF did not authorize the start of the MBS session (%d [%s])",
                mbs_sess->mbs_session_ref, recvmsg->res_status, problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        if (stream)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, NULL, "Internal Server Error",
                    "MBS Session Create failed, the CHF did not authorize the start of the MBS session",
                    NMBSMF_MBSSESSION_SYSTEM_FAILURE);
        smf_nmbsmf_mbs_session_close(mbs_sess);
        return;
    }

    {
        int status = 0;
        const char *cause = NULL, *title = NULL;

        /* Why: the CHF answered the Initial with a 5xx or a 429, so the Create is rejected with a 502 and INBOUND_SERVER_ERROR.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 6.4.2.1. */
        if (smf_mbs_http_inbound_server_error(recvmsg->res_status, &status, &cause, &title)) {
            create_failed(mbs_sess, stream, status, cause, "error answer of the server side");
            return;
        }
    }
    create_failed(mbs_sess, stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", "error answer");
}

static void update_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    smf_mbs_chf_outcome_e outcome = smf_mbs_chf_classify(SMF_MBS_CHF_OP_UPDATE, recvmsg->res_status,
            problem_cause(recvmsg));
    OpenAPI_charging_data_response_t *rsp = recvmsg->ChargingDataResponse;
    container_t *c, *next;

    exchange_end(chf);

    if (outcome == SMF_MBS_CHF_OUTCOME_OK && !(rsp && rsp->invocation_result && rsp->invocation_result->error)) {
        containers_free(&chf->inflight);
        if (chf->inflight_triggers) {
            OpenAPI_list_free(chf->inflight_triggers);
            chf->inflight_triggers = NULL;
        }
        if (rsp) {
            apply_failure_handling(chf, rsp->invocation_result);
            apply_triggers(chf, rsp->triggers);
        }
    } else {
        /* TS 32.290 V19.5.0 clause 5.5.3: "shall perform the error handling applicable to the response code and may send a
         * Charging Data Request [Termination] to the CHF." No clause of TS 32.279 names that error handling for an MBS
         * session: the counts are kept for the next request, and the charging session goes on. */
        ogs_error("MBS session mbsSessionRef[%s]: the CHF did not accept the Charging Data Request [Update] (%d [%s]): "
                "the closed counts are kept for the next request", mbs_sess->mbs_session_ref, recvmsg->res_status,
                problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
        ogs_list_for_each_safe(&chf->inflight, next, c) {
            ogs_list_remove(&chf->inflight, c);
            ogs_list_add(&chf->containers, c);
        }
        if (chf->inflight_triggers) {
            OpenAPI_list_free(chf->inflight_triggers);
            chf->inflight_triggers = NULL;
        }
        chf->update_wanted = false;
    }
    send_next(mbs_sess);
}

/* The charging session is over: the MBS session is released with it, unless the CHF aborted the charging (TS 32.290 V19.5.0
 * clause 5.4.4) while the MBS session goes on */
static void release_done(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    chf->active = false;
    if (chf->keep_session) {
        chf->keep_session = false;
        containers_free(&chf->containers);
        return;
    }
    smf_mbs_sess_release(mbs_sess);
}

static void release_answered(smf_mbs_sess_t *mbs_sess, ogs_sbi_message_t *recvmsg)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    exchange_end(chf);
    if (smf_mbs_chf_classify(SMF_MBS_CHF_OP_RELEASE, recvmsg->res_status, problem_cause(recvmsg)) !=
            SMF_MBS_CHF_OUTCOME_OK)
        ogs_error("MBS session mbsSessionRef[%s]: the CHF did not accept the Charging Data Request [Termination] (%d "
                "[%s])", mbs_sess->mbs_session_ref, recvmsg->res_status,
                problem_cause(recvmsg) ? problem_cause(recvmsg) : "");
    else
        ogs_info("MBS session mbsSessionRef[%s]: charging session [%s] terminated at the CHF",
                mbs_sess->mbs_session_ref, chf->data_ref);
    release_done(mbs_sess);
}

void smf_mbs_chf_handle_response(smf_mbs_sess_t *mbs_sess, int xact_state, ogs_sbi_message_t *recvmsg)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    ogs_assert(mbs_sess);
    ogs_assert(recvmsg);
    if (!chf || chf->pending != (smf_mbs_chf_op_e)xact_state) {
        ogs_warn("MBS session mbsSessionRef[%s]: an answer of the CHF to a request that is no longer awaited",
                mbs_sess->mbs_session_ref);
        return;
    }
    switch (chf->pending) {
    case SMF_MBS_CHF_OP_CREATE:
        create_answered(mbs_sess, recvmsg);
        break;
    case SMF_MBS_CHF_OP_UPDATE:
        update_answered(mbs_sess, recvmsg);
        break;
    case SMF_MBS_CHF_OP_RELEASE:
        release_answered(mbs_sess, recvmsg);
        break;
    default:
        ogs_assert_if_reached();
    }
}

void smf_mbs_chf_timeout(ogs_pool_id_t mbs_sess_id, int serial)
{
    smf_mbs_sess_t *mbs_sess;
    struct smf_mbs_chf_s *chf;
    smf_mbs_chf_op_e op;
    container_t *c, *next;

    mbs_sess = smf_mbs_sess_find_by_id(mbs_sess_id);
    if (!mbs_sess || !(chf = mbs_sess->chf) || chf->serial != serial || !chf->pending)
        return;
    op = chf->pending;
    ogs_error("MBS session mbsSessionRef[%s]: the CHF gave no answer in time", mbs_sess->mbs_session_ref);
    exchange_end(chf);

    if (op == SMF_MBS_CHF_OP_CREATE) {
        ogs_sbi_stream_t *stream = take_stream(chf);

        /* the next option of the CHF selection (TS 32.279 V19.0.0 clause 5.1.5), if there is one */
        if (chf->selection_index + 1 < conf.num_selection) {
            chf->selection_index++;
            chf->invocation_seq--;
            chf->stream_id = stream ? ogs_sbi_id_from_stream(stream) : 0;
            /* TS 32.290 V19.5.0 clause 5.5.2: "In case a NF consumer (CTF) does not receive a Charging Data Response, it may
             * retransmit the Charging Data Request message." */
            chf->retransmission = true;
            if (chf_send(mbs_sess, SMF_MBS_CHF_OP_CREATE))
                return;
            take_stream(chf);
        }
        create_failed(mbs_sess, stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, "TARGET_NF_NOT_REACHABLE", "no answer");
        return;
    }

    /* the counts of the request stay for the next one */
    ogs_list_for_each_safe(&chf->inflight, next, c) {
        ogs_list_remove(&chf->inflight, c);
        ogs_list_add(&chf->containers, c);
    }
    if (op == SMF_MBS_CHF_OP_UPDATE) {
        if (chf->inflight_triggers) {
            OpenAPI_list_free(chf->inflight_triggers);
            chf->inflight_triggers = NULL;
        }
        chf->update_wanted = false;
        send_next(mbs_sess);
        return;
    }
    /* the Termination: nothing is left to wait for */
    release_done(mbs_sess);
}

/* The QoS and the packet times of new counts */
static void counts_start(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    chf->count_first = chf->count_last = 0;
    if (chf->count_qos)
        OpenAPI_qos_data_free(chf->count_qos);
    chf->count_qos = smf_mbs_chf_qos(mbs_sess);
}

/* Those of the counts that close go into their container */
static void take_usage_info(struct smf_mbs_chf_s *chf, container_t *c)
{
    c->first_usage = chf->count_first;
    c->last_usage = chf->count_last;
    c->qos = chf->count_qos;
    chf->count_qos = NULL;
}

/* The start of the charging */

bool smf_mbs_chf_create_send(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, bool *go_on)
{
    struct smf_mbs_chf_s *chf;
    static uint32_t next_charging_id;

    ogs_assert(mbs_sess);
    ogs_assert(go_on);
    *go_on = true;

    if (!conf.on)
        return false;
    chf = chf_get(mbs_sess, true);
    if (chf->charging_id)
        return false;       /* the charging of the session has begun */

    /* TS 32.279 V19.0.0 clause 5.1.4: "The Charging Identifier shall be unique within the MB-SMF (that means that the
     * charging identifier is unique within the MB-SMF set if MB-SMF set is used) which assigned it and is then used in all
     * subsequent messages for that MBS session." A counter of this MB-SMF process: it does not survive a restart, and an
     * MB-SMF set is not supported. */
    if (!++next_charging_id)
        next_charging_id = 1;
    chf->charging_id = next_charging_id;
    chf->start_time = ogs_time_now();
    chf->count_start = chf->start_time;
    counts_start(mbs_sess);
    chf->next_local_seq = 1;
    chf->selection_index = 0;
    chf->stream_id = stream ? ogs_sbi_id_from_stream(stream) : 0;

    while (!chf_send(mbs_sess, SMF_MBS_CHF_OP_CREATE)) {
        if (chf->selection_index + 1 < conf.num_selection) {
            chf->selection_index++;
            continue;
        }
        chf->stream_id = 0;
        if (chf->failure_handling == SMF_MBS_CHF_FAILURE_HANDLING_CONTINUE) {
            ogs_warn("MBS session mbsSessionRef[%s]: no CHF could be reached; failure handling CONTINUE: the MBS session "
                    "starts without charging", mbs_sess->mbs_session_ref);
            return false;
        }
        if (stream)
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "Cannot reach the CHF",
                    "MBS Session Create failed, no CHF could be reached for the charging of the MBS session",
                    "TARGET_NF_NOT_REACHABLE");
        *go_on = false;
        return false;
    }
    return true;
}

/* The counts */

static void close_counts(smf_mbs_sess_t *mbs_sess, OpenAPI_trigger_type_e trigger, OpenAPI_trigger_category_e category,
        ogs_time_t timestamp, const char *ran_id)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    container_t *c = ogs_calloc(1, sizeof(*c));

    ogs_assert(c);
    c->trigger = trigger;
    c->category = category;
    c->timestamp = timestamp;
    c->seconds = timestamp > chf->count_start ? (uint32_t)ogs_time_sec(timestamp - chf->count_start) : 0;
    c->has_volume = chf->count_has_volume;
    c->downlink_volume = chf->count_volume;
    c->seq = chf->next_local_seq++;
    if (ran_id) {
        c->ran_ids = OpenAPI_list_create();
        OpenAPI_list_add(c->ran_ids, ogs_strdup(ran_id));
    }
    take_usage_info(chf, c);
    ogs_list_add(&chf->containers, c);

    chf->count_start = timestamp;
    chf->count_volume = 0;
    chf->count_has_volume = false;
    counts_start(mbs_sess);
}

void smf_mbs_chf_take_volume(smf_mbs_sess_t *mbs_sess, uint64_t downlink_volume)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    if (!chf || !chf->active)
        return;
    chf->count_volume += downlink_volume;
    chf->count_has_volume = true;
}

void smf_mbs_chf_take_packet_times(smf_mbs_sess_t *mbs_sess, ogs_time_t first, ogs_time_t last)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    if (!chf || !chf->active)
        return;
    if (!chf->count_first || first < chf->count_first)
        chf->count_first = first;
    if (last > chf->count_last)
        chf->count_last = last;
}

/* The Update goes out as soon as no request is in flight, with the triggers of the events that asked for it */
static void want_update(struct smf_mbs_chf_s *chf, OpenAPI_trigger_type_e type, OpenAPI_trigger_category_e category)
{
    if (!chf->update_triggers)
        chf->update_triggers = OpenAPI_list_create();
    OpenAPI_list_add(chf->update_triggers, (void *)((uintptr_t)type | ((uintptr_t)category << 16)));
    chf->update_wanted = true;
}

/* TS 32.279 V19.0.0 table 5.2.1.2-2 (the action of the MB-SMF for the chargeable events): "If the corresponding trigger is
 * enabled | Close the counts and start new counts with time stamps"; the category of the trigger (table 5.2.1.2-1) says
 * whether the counts go to the CHF at once ("immediate report") or with the next Charging Data Request ("deferred
 * report", clause 5.2.1.2: "The stored counts will be sent to the CHF in next a Charging Data Request."). */
static void close_event(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger, ogs_time_t timestamp,
        const char *ran_id)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    close_counts(mbs_sess, trigger_type[trigger], chf->trig[trigger].category, timestamp, ran_id);
    if (chf->trig[trigger].category == OpenAPI_trigger_category_IMMEDIATE_REPORT)
        want_update(chf, trigger_type[trigger], chf->trig[trigger].category);
}

static void send_next(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    if (!chf || !chf->active || chf->pending)
        return;
    if (chf->release_wanted) {
        chf->release_wanted = false;
        if (!termination_send(mbs_sess))
            release_done(mbs_sess);
        return;
    }
    if (chf->update_wanted) {
        chf->update_wanted = false;
        if (!chf_send(mbs_sess, SMF_MBS_CHF_OP_UPDATE) && chf->inflight_triggers) {
            OpenAPI_list_free(chf->inflight_triggers);
            chf->inflight_triggers = NULL;
        }
    }
}

void smf_mbs_chf_connection_event(smf_mbs_sess_t *mbs_sess, bool established, const char *ran_id, bool query_follows)
{
    chargeable_event(mbs_sess, established ? SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED : SMF_MBS_CHF_TRIGGER_NGRAN_RELEASED,
            established ? ran_id : NULL, query_follows);
}

void smf_mbs_chf_session_event(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger)
{
    smf_n4mb_modification_t mod;
    bool query_follows = false;

    if (!mbs_sess->chf || !mbs_sess->chf->active || !mbs_sess->chf->trig[trigger].enabled)
        return;

    /* a PFCP session just established has no usage yet */
    if (trigger != SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED && mbs_sess->upf_n4mb_seid &&
            smf_mbs_sess_has_charging_urr(mbs_sess)) {
        memset(&mod, 0, sizeof(mod));
        mod.query_all_urrs = true;
        query_follows = smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) == OGS_OK;
    }
    chargeable_event(mbs_sess, trigger, NULL, query_follows);
}

static void chargeable_event(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger, const char *ran_id,
        bool query_follows)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;

    if (!chf || !chf->active || !chf->trig[trigger].enabled)
        return;

    if (query_follows) {
        event_t *ev = ogs_calloc(1, sizeof(*ev));

        ogs_assert(ev);
        ev->trigger = trigger;
        ev->timestamp = ogs_time_now();
        ev->ran_id = ran_id ? ogs_strdup(ran_id) : NULL;
        ogs_list_add(&chf->events, ev);
        return;
    }
    close_event(mbs_sess, trigger, ogs_time_now(), ran_id);
    send_next(mbs_sess);
}

void smf_mbs_chf_activity_changed(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    smf_mbs_chf_trigger_e trigger;

    if (!chf || !chf->active || service_type_of(mbs_sess) != OpenAPI_mbs_service_type_MULTICAST)
        return;
    if (mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_ACTIVE)
        trigger = SMF_MBS_CHF_TRIGGER_ACTIVITY_ACTIVE;
    else if (mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE)
        trigger = SMF_MBS_CHF_TRIGGER_ACTIVITY_INACTIVE;
    else
        return;
    /* with a URR at the MB-UPF its usage is queried before the MB-UPF is told of the change */
    smf_mbs_chf_session_event(mbs_sess, trigger);
}

void smf_mbs_chf_reports_taken(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    event_t *ev, *next;

    if (!chf || !chf->active)
        return;
    ogs_list_for_each_safe(&chf->events, next, ev) {
        ogs_list_remove(&chf->events, ev);
        close_event(mbs_sess, ev->trigger, ev->timestamp, ev->ran_id);
        if (ev->ran_id)
            ogs_free(ev->ran_id);
        ogs_free(ev);
    }
    send_next(mbs_sess);
}

/* The end of the charging */

bool smf_mbs_chf_release_send(smf_mbs_sess_t *mbs_sess)
{
    /* the release of the MBS session: it goes also when the CHF has aborted the charging */
    if (mbs_sess->chf)
        mbs_sess->chf->keep_session = false;
    return termination_send(mbs_sess);
}

static bool termination_send(smf_mbs_sess_t *mbs_sess)
{
    struct smf_mbs_chf_s *chf = mbs_sess->chf;
    event_t *ev, *next;

    if (!chf || !chf->active || !chf->data_ref)
        return false;
    if (chf->pending == SMF_MBS_CHF_OP_CREATE)
        return false;       /* the charging session is not open yet: there is nothing to terminate */
    if (chf->pending) {
        /* the request in flight is answered first: the Termination follows (one request at a time, TS 32.290 V19.5.0 clause
         * 5.5.3: the next request "should only be sent after receiving the response for the previous request") */
        chf->release_wanted = true;
        return true;
    }

    /* the events that wait for a usage report that will not come now close with the counts they have */
    ogs_list_for_each_safe(&chf->events, next, ev) {
        ogs_list_remove(&chf->events, ev);
        close_counts(mbs_sess, trigger_type[ev->trigger], chf->trig[ev->trigger].category, ev->timestamp, ev->ran_id);
        if (ev->ran_id)
            ogs_free(ev->ran_id);
        ogs_free(ev);
    }
    /* "End of MBS session | Charging Data Request [Termination] Close the counts with time stamps" (TS 32.279 table
     * 5.2.1.2-2): the last counts close with the trigger FINAL, which TS 32.291 V19.7.0 clause 6.1.6.3.6 gives for "a normal service
     * termination" on session level */
    {
        container_t *c = ogs_calloc(1, sizeof(*c));
        ogs_time_t now = ogs_time_now();

        ogs_assert(c);
        c->trigger = OpenAPI_trigger_type__FINAL;
        c->category = OpenAPI_trigger_category_IMMEDIATE_REPORT;
        c->timestamp = now;
        c->seconds = now > chf->count_start ? (uint32_t)ogs_time_sec(now - chf->count_start) : 0;
        c->has_volume = chf->count_has_volume;
        c->downlink_volume = chf->count_volume;
        c->seq = chf->next_local_seq++;
        take_usage_info(chf, c);
        ogs_list_add(&chf->containers, c);
        chf->count_start = now;
        chf->count_volume = 0;
        chf->count_has_volume = false;
    }
    if (!chf_send(mbs_sess, SMF_MBS_CHF_OP_RELEASE)) {
        ogs_error("MBS session mbsSessionRef[%s]: Charging Data Request [Termination] could not be sent",
                mbs_sess->mbs_session_ref);
        return false;
    }
    return true;
}

void smf_mbs_chf_release_session(smf_mbs_sess_t *mbs_sess)
{
    if (!smf_mbs_chf_release_send(mbs_sess))
        smf_mbs_sess_release(mbs_sess);
}

/* The notifications of the CHF (TS 32.290 V19.5.0 clauses 5.3.2.4, 5.4.1 and 5.4.4; TS 32.291 V19.7.0 clause 6.1.5.2) */

static void notify_send_status(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *detail)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response;

    if (status != OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        ogs_sbi_server_send_error(stream, status, message, status == OGS_SBI_HTTP_STATUS_NOT_FOUND ? "Not Found" :
                "Bad Request", detail, NULL);
        return;
    }
    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, status);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

void smf_mbs_chf_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    struct smf_mbs_chf_s *chf;
    OpenAPI_charging_notify_request_t *notify;

    ogs_assert(stream);
    ogs_assert(message);

    if (message->h.resource.component[1])
        mbs_sess = smf_mbs_sess_find_by_mbs_session_ref(message->h.resource.component[1]);
    notify = message->ChargingNotifyRequest;
    if (!notify) {
        notify_send_status(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message, "no ChargingNotifyRequest");
        return;
    }
    chf = mbs_sess ? mbs_sess->chf : NULL;
    if (!chf || !chf->active) {
        notify_send_status(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message, "no charging session of this MBS session");
        return;
    }

    /* TS 32.291 V19.7.0 clause 5.2.2.5, step 2a: the answer is "204 No Content" */
    notify_send_status(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, message, NULL);

    if (notify->notification_type == OpenAPI_charging_notification_type_ABORT_CHARGING) {
        /* TS 32.290 V19.5.0 clause 5.4.4: "On reception of an abort notification, the NF consumer shall terminate the associated
         * charging session by sending a Nchf_ConvergedCharging_Release." The MBS session goes on. */
        ogs_warn("MBS session mbsSessionRef[%s]: the CHF aborts the charging session [%s]: Charging Data Request "
                "[Termination]", mbs_sess->mbs_session_ref, chf->data_ref);
        if (chf->pending == SMF_MBS_CHF_OP_RELEASE || chf->release_wanted)
            return;     /* the Termination is already under way */
        chf->keep_session = true;
        if (!termination_send(mbs_sess))
            release_done(mbs_sess);
        return;
    }
    if (notify->notification_type == OpenAPI_charging_notification_type_REAUTHORIZATION) {
        /* TS 32.290 V19.5.0 clause 5.4.1: "The NF Service Consumer may receive a Charging Notify Request while waiting for a Charging
         * Data Response from the CHF. In this case the NF Service Consumer shall not send a new Charging Data Request." and
         * "...while not waiting for any Charging Data Response from the CHF. In this case the NF Service Consumer shall send
         * a new Charging Data Request." Without quota management it reports the usage of the counts, with the trigger
         * "FORCED_REAUTHORISATION" of TS 32.291 V19.7.0 clause 6.1.6.3.6 ("a Server initiated re-authorization procedure, i.e.
         * receipt of notify service operation"). */
        if (chf->pending) {
            ogs_info("MBS session mbsSessionRef[%s]: a re-authorization notification of the CHF while a request is in "
                    "flight: no new request", mbs_sess->mbs_session_ref);
            return;
        }
        close_counts(mbs_sess, OpenAPI_trigger_type_FORCED_REAUTHORISATION, OpenAPI_trigger_category_IMMEDIATE_REPORT,
                ogs_time_now(), NULL);
        want_update(chf, OpenAPI_trigger_type_FORCED_REAUTHORISATION, OpenAPI_trigger_category_IMMEDIATE_REPORT);
        send_next(mbs_sess);
    }
}
