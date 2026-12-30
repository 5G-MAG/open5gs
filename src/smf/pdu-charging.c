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

#include "sbi-path.h"
#include "pdu-charging.h"
#include "mbs-assoc.h"
#include "sbi-path.h"
#include "event.h"

/* TS 32.291 V19.7.0 table 6.1.8-1: feature 23 is 5MBS_CH */
#define FEATURE_5MBS_CH 23
#define SUPPORTED_FEATURES "400000"

static struct {
    bool on;
    uint32_t rating_group;
    char *uri;
} conf;

typedef enum trigger_e {
    TRIGGER_JOIN = 0,
    TRIGGER_DELIVERY_METHOD_CHANGE,
    TRIGGER_LEAVE,
    NUM_OF_TRIGGER,
} trigger_e;

/* The chargeable events of TS 32.255 V19.7.0 table 5.2.1.4.1 for multicast, whose default category is immediate: the CHF may
 * change it, and disable them */
static const OpenAPI_trigger_type_e trigger_type[NUM_OF_TRIGGER] = {
    [TRIGGER_JOIN] = OpenAPI_trigger_type_JOIN_MULTICAST,
    [TRIGGER_DELIVERY_METHOD_CHANGE] = OpenAPI_trigger_type_MBS_DELIVERY_METHOD_CHANGE,
    [TRIGGER_LEAVE] = OpenAPI_trigger_type_LEAVE_MULTICAST,
};

typedef struct mbs_id_s {
    ogs_tmgi_t tmgi;
    bool has_ssm;
    ogs_ssm_t ssm;
} mbs_id_t;

/* A multicast MBS session that the PDU session joined, with its current counts */
typedef struct joined_s {
    ogs_lnode_t lnode;

    mbs_id_t id;
    OpenAPI_mbs_delivery_method_e method;       /* NULL: not known yet */
    ogs_time_t since;
    uint64_t volume;
} joined_t;

/* A URR whose last usage is awaited */
typedef struct removed_urr_s {
    ogs_lnode_t lnode;

    joined_t *joined;
    uint32_t urr_id;
    uint32_t xid;
} removed_urr_t;

/* Closed counts: a Used Unit Container */
typedef struct container_s {
    ogs_lnode_t lnode;

    mbs_id_t id;
    OpenAPI_mbs_delivery_method_e method;
    OpenAPI_trigger_type_e trigger;
    OpenAPI_trigger_category_e category;
    ogs_time_t timestamp;
    uint32_t seconds;
    uint64_t volume;
    uint32_t sequence_number;
} container_t;

typedef enum operation_e {
    OPERATION_NONE = 0,
    OPERATION_CREATE,
    OPERATION_UPDATE,
    OPERATION_RELEASE,
} operation_e;

/* The charging session of a PDU session: it outlives the PDU session until the CHF answers its end */
struct smf_pdu_charging_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t id;

    ogs_pool_id_t sess_id;      /* 0 once the PDU session is gone */
    bool off;                   /* the PDU session goes on without charging */
    bool release_wanted;

    char *resource_uri;         /* of the ChargingDataRef; NULL without a charging session at the CHF */
    ogs_sbi_client_t *client;
    operation_e pending;
    int serial;
    ogs_timer_t *timer;

    uint32_t invocation_sequence_number;
    uint32_t local_sequence_number;
    struct {
        bool enabled;
        OpenAPI_trigger_category_e category;
    } trigger[NUM_OF_TRIGGER];
    /* the events of the next Update */
    OpenAPI_trigger_type_e event[NUM_OF_TRIGGER + 1];
    int num_of_event;

    ogs_list_t joined_list;
    ogs_list_t removed_urr_list;
    ogs_list_t container_list;
    ogs_list_t container_in_flight_list;

    /* of the PDU session */
    uint32_t charging_id;
    char *supi, *gpsi, *pei;
    uint8_t psi;
    ogs_s_nssai_t s_nssai;
    OpenAPI_pdu_session_type_e type;
    OpenAPI_ssc_mode_e ssc_mode;
    ogs_plmn_id_t home_plmn_id;
    OpenAPI_rat_type_e rat_type;
    char *dnn, *ipv4_addr, *ipv6_addr;
    ogs_guami_t guami;
    char *amf_nf_id;
    ogs_time_t start_time, stop_time;
};

static OGS_LIST(charging_list);
static ogs_pool_id_t last_id;

static void send_next(smf_pdu_charging_t *charging);

/* === Configuration ==================================================== */

bool smf_pdu_charging_configure(const char *rating_group, const char *uri)
{
    char *end = NULL;
    unsigned long long value = 0;

    if (!rating_group || *rating_group < '0' || *rating_group > '9')
        return false;
    value = strtoull(rating_group, &end, 10);
    if (*end || !value || value > UINT32_MAX)
        return false;
    if (uri) {
        const char *authority = !strncmp(uri, "http://", 7) ? uri + 7 : !strncmp(uri, "https://", 8) ? uri + 8 : NULL;

        /* the client takes no path of its own in the apiRoot */
        if (!authority || !*authority || strchr(authority, '/'))
            return false;
    }

    if (conf.uri)
        ogs_free(conf.uri);
    conf.uri = uri ? ogs_strdup(uri) : NULL;
    conf.rating_group = value;
    conf.on = true;
    return true;
}

/* === The charging session ============================================= */

static smf_pdu_charging_t *charging_find(ogs_pool_id_t id)
{
    smf_pdu_charging_t *charging = NULL;

    ogs_list_for_each(&charging_list, charging)
        if (charging->id == id)
            return charging;
    return NULL;
}

static void send_event(smf_pdu_charging_t *charging, int serial, ogs_sbi_response_t *response);

/* The CHF did not answer in time: the event loop does the work, since the timer may be deleted with it */
static void timer_expired(void *data)
{
    smf_pdu_charging_t *charging = data;

    send_event(charging, charging->serial, NULL);
}

static void take_amf(smf_pdu_charging_t *charging, smf_sess_t *sess)
{
    if (charging->amf_nf_id)
        ogs_free(charging->amf_nf_id);
    charging->amf_nf_id = sess->amf_nf_id ? ogs_strdup(sess->amf_nf_id) : NULL;
    charging->guami = sess->guami;
}

static smf_pdu_charging_t *charging_add(smf_sess_t *sess)
{
    smf_ue_t *smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    smf_pdu_charging_t *charging = ogs_calloc(1, sizeof(*charging));
    int i;

    ogs_assert(smf_ue);
    ogs_assert(charging);
    if (!++last_id)
        last_id++;
    charging->id = last_id;
    charging->sess_id = sess->id;
    charging->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_expired, charging);
    ogs_assert(charging->timer);
    for (i = 0; i < NUM_OF_TRIGGER; i++) {
        charging->trigger[i].enabled = true;
        charging->trigger[i].category = OpenAPI_trigger_category_IMMEDIATE_REPORT;
    }

    charging->charging_id = sess->charging.id;
    charging->supi = smf_ue->supi ? ogs_strdup(smf_ue->supi) : NULL;
    charging->gpsi = smf_ue->gpsi ? ogs_strdup(smf_ue->gpsi) : NULL;
    charging->pei = smf_ue->imeisv_len ? ogs_msprintf("imeisv-%s", smf_ue->imeisv_bcd) : NULL;
    charging->psi = sess->psi;
    charging->start_time = sess->charging.start_time;
    charging->s_nssai = sess->s_nssai;
    charging->type = sess->session.session_type;
    charging->ssc_mode = sess->session.ssc_mode;
    charging->home_plmn_id = sess->home_plmn_id;
    charging->rat_type = sess->sbi_rat_type;
    charging->dnn = ogs_strdup(sess->session.name);
    charging->ipv4_addr = sess->ipv4 ? ogs_ipv4_to_string(sess->ipv4->addr[0]) : NULL;
    charging->ipv6_addr = sess->ipv6 ? ogs_ipv6addr_to_string((uint8_t *)sess->ipv6->addr) : NULL;
    take_amf(charging, sess);

    ogs_list_add(&charging_list, charging);
    sess->pdu_charging = charging;
    return charging;
}

static void mbs_id_clear(mbs_id_t *id)
{
    ogs_free(id->tmgi.mbs_service_id);
}

static void mbs_id_copy(mbs_id_t *to, const mbs_id_t *from)
{
    *to = *from;
    to->tmgi.mbs_service_id = ogs_strdup(from->tmgi.mbs_service_id);
    ogs_assert(to->tmgi.mbs_service_id);
}

static void containers_clear(ogs_list_t *list)
{
    container_t *container = NULL, *next = NULL;

    ogs_list_for_each_safe(list, next, container) {
        ogs_list_remove(list, container);
        mbs_id_clear(&container->id);
        ogs_free(container);
    }
}

/* What goes when there is no more charging of the PDU session */
static void counts_clear(smf_pdu_charging_t *charging)
{
    joined_t *joined = NULL, *next_joined = NULL;
    removed_urr_t *urr = NULL, *next_urr = NULL;

    ogs_list_for_each_safe(&charging->removed_urr_list, next_urr, urr) {
        ogs_list_remove(&charging->removed_urr_list, urr);
        ogs_free(urr);
    }
    ogs_list_for_each_safe(&charging->joined_list, next_joined, joined) {
        ogs_list_remove(&charging->joined_list, joined);
        mbs_id_clear(&joined->id);
        ogs_free(joined);
    }
    containers_clear(&charging->container_list);
    containers_clear(&charging->container_in_flight_list);
    charging->num_of_event = 0;
}

static void forget_resource(smf_pdu_charging_t *charging)
{
    if (charging->resource_uri)
        ogs_free(charging->resource_uri);
    charging->resource_uri = NULL;
    if (charging->client)
        ogs_sbi_client_remove(charging->client);
    charging->client = NULL;
}

static void charging_remove(smf_pdu_charging_t *charging)
{
    counts_clear(charging);
    forget_resource(charging);
    ogs_timer_delete(charging->timer);
    if (charging->supi)
        ogs_free(charging->supi);
    if (charging->gpsi)
        ogs_free(charging->gpsi);
    if (charging->pei)
        ogs_free(charging->pei);
    if (charging->dnn)
        ogs_free(charging->dnn);
    if (charging->ipv4_addr)
        ogs_free(charging->ipv4_addr);
    if (charging->ipv6_addr)
        ogs_free(charging->ipv6_addr);
    if (charging->amf_nf_id)
        ogs_free(charging->amf_nf_id);
    ogs_list_remove(&charging_list, charging);
    ogs_free(charging);
}

/* No charging session at the CHF, now or any more */
static void charging_ends(smf_pdu_charging_t *charging)
{
    if (!charging->sess_id) {
        charging_remove(charging);
        return;
    }
    charging->off = true;
    counts_clear(charging);
    forget_resource(charging);
}

void smf_pdu_charging_final(void)
{
    smf_pdu_charging_t *charging = NULL, *next = NULL;

    ogs_list_for_each_safe(&charging_list, next, charging) {
        if (charging->resource_uri)
            ogs_warn("[%s:%d] The charging session at the CHF is not terminated", charging->supi, charging->psi);
        charging_remove(charging);
    }
    if (conf.uri)
        ogs_free(conf.uri);
    memset(&conf, 0, sizeof(conf));
}

/* === The counts ======================================================= */

static joined_t *joined_find(smf_pdu_charging_t *charging, const ogs_tmgi_t *tmgi)
{
    joined_t *joined = NULL;

    ogs_list_for_each(&charging->joined_list, joined)
        if (!ogs_strcasecmp(joined->id.tmgi.mbs_service_id, tmgi->mbs_service_id) &&
                !memcmp(&joined->id.tmgi.plmn_id, &tmgi->plmn_id, sizeof(tmgi->plmn_id)))
            return joined;
    return NULL;
}

static bool usage_is_awaited(smf_pdu_charging_t *charging, joined_t *joined)
{
    removed_urr_t *urr = NULL;

    ogs_list_for_each(&charging->removed_urr_list, urr)
        if (urr->joined == joined)
            return true;
    return false;
}

/* The next Update tells of the event */
static void report_event(smf_pdu_charging_t *charging, OpenAPI_trigger_type_e type)
{
    int i;

    for (i = 0; i < charging->num_of_event; i++)
        if (charging->event[i] == type)
            return;
    ogs_assert(charging->num_of_event < OGS_ARRAY_SIZE(charging->event));
    charging->event[charging->num_of_event++] = type;
}

/* The event of TS 32.255 V19.7.0 table 5.2.1.4.2 when its trigger is enabled: at once, or with the next Charging Data Request */
static void event_of(smf_pdu_charging_t *charging, trigger_e trigger)
{
    if (charging->trigger[trigger].enabled && charging->trigger[trigger].category == OpenAPI_trigger_category_IMMEDIATE_REPORT)
        report_event(charging, trigger_type[trigger]);
}

static void close_counts(smf_pdu_charging_t *charging, joined_t *joined,
        OpenAPI_trigger_type_e trigger, OpenAPI_trigger_category_e category)
{
    container_t *container = ogs_calloc(1, sizeof(*container));
    ogs_time_t now = ogs_time_now();

    ogs_assert(container);
    mbs_id_copy(&container->id, &joined->id);
    container->method = joined->method;
    container->trigger = trigger;
    container->category = category;
    container->timestamp = now;
    container->seconds = now > joined->since ? ogs_time_sec(now - joined->since) : 0;
    container->volume = joined->volume;
    container->sequence_number = ++charging->local_sequence_number;
    ogs_list_add(&charging->container_list, container);

    joined->since = now;
    joined->volume = 0;
}

static bool has_rules(smf_mbs_assoc_t *assoc)
{
    smf_mbs_assoc_flow_t *flow = NULL;

    ogs_list_for_each(&assoc->flow_list, flow)
        if (flow->pdr)
            return true;
    return false;
}

static OpenAPI_mbs_delivery_method_e method_of(smf_sess_t *sess, smf_mbs_assoc_t *assoc)
{
    if (has_rules(assoc))
        return OpenAPI_mbs_delivery_method_INDIVIDUAL;
    return sess->ran_mbs_support == SMF_RAN_MBS_SUPPORTED || sess->ran_mbs_support == SMF_RAN_MBS_SUPPORTED_IN_RRC_INACTIVE ?
        OpenAPI_mbs_delivery_method_SHARED : OpenAPI_mbs_delivery_method_NULL;
}

static void joined_add(smf_pdu_charging_t *charging, smf_mbs_assoc_t *assoc)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find_by_id(assoc->mbs_sess_id);
    joined_t *joined = ogs_calloc(1, sizeof(*joined));

    ogs_assert(joined);
    joined->id.tmgi = assoc->tmgi;
    joined->id.tmgi.mbs_service_id = ogs_strdup(assoc->tmgi.mbs_service_id);
    ogs_assert(joined->id.tmgi.mbs_service_id);
    if (mbs_sess && mbs_sess->ssm) {
        joined->id.has_ssm = true;
        joined->id.ssm = *mbs_sess->ssm;
    }
    joined->since = ogs_time_now();
    ogs_list_add(&charging->joined_list, joined);
    event_of(charging, TRIGGER_JOIN);
}

static void method_is(smf_pdu_charging_t *charging, joined_t *joined, OpenAPI_mbs_delivery_method_e method)
{
    if (method == OpenAPI_mbs_delivery_method_NULL || method == joined->method)
        return;
    if (joined->method != OpenAPI_mbs_delivery_method_NULL) {
        if (usage_is_awaited(charging, joined))
            return;
        if (charging->trigger[TRIGGER_DELIVERY_METHOD_CHANGE].enabled) {
            close_counts(charging, joined, trigger_type[TRIGGER_DELIVERY_METHOD_CHANGE],
                    charging->trigger[TRIGGER_DELIVERY_METHOD_CHANGE].category);
            event_of(charging, TRIGGER_DELIVERY_METHOD_CHANGE);
        }
    }
    joined->method = method;
}

void smf_pdu_charging_update(smf_sess_t *sess)
{
    smf_pdu_charging_t *charging = NULL;
    smf_mbs_assoc_t *assoc = NULL;
    joined_t *joined = NULL, *next = NULL;

    ogs_assert(sess);

    if (!conf.on || (sess->pdu_charging && (sess->pdu_charging->off || sess->pdu_charging->release_wanted)))
        return;
    if (sess->pdu_charging)
        take_amf(sess->pdu_charging, sess);
    ogs_list_for_each(&sess->mbs_assoc_list, assoc) {
        if (assoc->leaving)
            continue;
        charging = sess->pdu_charging ? sess->pdu_charging : charging_add(sess);
        if (!joined_find(charging, &assoc->tmgi))
            joined_add(charging, assoc);
        method_is(charging, joined_find(charging, &assoc->tmgi), method_of(sess, assoc));
    }
    charging = sess->pdu_charging;
    if (!charging)
        return;

    ogs_list_for_each_safe(&charging->joined_list, next, joined) {
        bool still = false;

        /* one that the UE leaves counts until its rules go */
        ogs_list_for_each(&sess->mbs_assoc_list, assoc)
            if ((!assoc->leaving || has_rules(assoc)) && joined_find(charging, &assoc->tmgi) == joined)
                still = true;
        if (still || usage_is_awaited(charging, joined))
            continue;
        close_counts(charging, joined, trigger_type[TRIGGER_LEAVE], charging->trigger[TRIGGER_LEAVE].category);
        event_of(charging, TRIGGER_LEAVE);
        ogs_list_remove(&charging->joined_list, joined);
        mbs_id_clear(&joined->id);
        ogs_free(joined);
    }
    send_next(charging);
}

/* The last counts go with the end of the charging session */
static void end_charging(smf_pdu_charging_t *charging)
{
    joined_t *joined = NULL;

    if (!charging->release_wanted)
        ogs_list_for_each(&charging->joined_list, joined)
            close_counts(charging, joined, OpenAPI_trigger_type__FINAL, OpenAPI_trigger_category_IMMEDIATE_REPORT);
    charging->release_wanted = true;
    send_next(charging);
}

void smf_pdu_charging_release(smf_sess_t *sess)
{
    smf_pdu_charging_t *charging = NULL;

    ogs_assert(sess);

    charging = sess->pdu_charging;
    if (!charging)
        return;
    sess->pdu_charging = NULL;
    charging->sess_id = 0;
    charging->stop_time = ogs_time_now();
    if (charging->off)
        charging_remove(charging);
    else
        end_charging(charging);
}

void smf_pdu_charging_urr_removed(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint32_t urr_id, uint32_t xid)
{
    joined_t *joined = sess->pdu_charging ? joined_find(sess->pdu_charging, tmgi) : NULL;
    removed_urr_t *urr = NULL;

    if (!joined)
        return;
    urr = ogs_calloc(1, sizeof(*urr));
    ogs_assert(urr);
    urr->joined = joined;
    urr->urr_id = urr_id;
    urr->xid = xid;
    ogs_list_add(&sess->pdu_charging->removed_urr_list, urr);
}

void smf_pdu_charging_n4_answered(smf_sess_t *sess, uint32_t xid)
{
    removed_urr_t *urr = NULL, *next = NULL;

    if (!sess->pdu_charging)
        return;
    ogs_list_for_each_safe(&sess->pdu_charging->removed_urr_list, next, urr)
        if (urr->xid == xid) {
            ogs_list_remove(&sess->pdu_charging->removed_urr_list, urr);
            ogs_free(urr);
        }
}

void smf_pdu_charging_take_volume(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint32_t urr_id, uint32_t xid, uint64_t octets)
{
    removed_urr_t *urr = NULL;
    joined_t *joined = NULL;

    if (!sess->pdu_charging)
        return;
    if (tmgi) {
        joined = joined_find(sess->pdu_charging, tmgi);
        if (joined)
            joined->volume += octets;
        return;
    }
    ogs_list_for_each(&sess->pdu_charging->removed_urr_list, urr)
        if ((!xid || urr->xid == xid) && urr->urr_id == urr_id)
            urr->joined->volume += octets;
}

/* === The requests ===================================================== */

static OpenAPI_mbs_session_id_t *build_mbs_session_id(const mbs_id_t *id)
{
    return OpenAPI_mbs_session_id_create(ogs_sbi_build_tmgi((ogs_tmgi_t *)&id->tmgi),
            id->has_ssm ? ogs_sbi_build_ssm((ogs_ssm_t *)&id->ssm) : NULL, NULL);
}

static OpenAPI_trigger_t *build_trigger(OpenAPI_trigger_type_e type, OpenAPI_trigger_category_e category)
{
    return OpenAPI_trigger_create(type, category, false, 0, false, 0, false, 0, false, 0, false, 0, NULL);
}

static OpenAPI_nf_identification_t *build_nf_identification(
        const char *name, const ogs_plmn_id_t *plmn_id, OpenAPI_node_functionality_e functionality)
{
    return OpenAPI_nf_identification_create(ogs_strdup(name), NULL, NULL,
            plmn_id ? ogs_sbi_build_plmn_id((ogs_plmn_id_t *)plmn_id) : NULL, functionality, NULL);
}

static OpenAPI_pdu_session_information_t *build_pdu_session_information(smf_pdu_charging_t *charging)
{
    OpenAPI_serving_network_function_id_t *amf = NULL;
    OpenAPI_model_5_g_multicast_service_t *multicast = NULL;
    OpenAPI_pdu_address_t *address = NULL;
    OpenAPI_snssai_t *s_nssai = NULL;
    joined_t *joined = NULL;

    s_nssai = OpenAPI_snssai_create(charging->s_nssai.sst, ogs_s_nssai_sd_to_string(charging->s_nssai.sd));
    ogs_assert(s_nssai);
    if (charging->amf_nf_id)
        amf = OpenAPI_serving_network_function_id_create(
                build_nf_identification(charging->amf_nf_id, &charging->guami.plmn_id, OpenAPI_node_functionality_AMF),
                ogs_amf_id_to_string(&charging->guami.amf_id));
    if (charging->ipv4_addr || charging->ipv6_addr)
        address = OpenAPI_pdu_address_create(charging->ipv4_addr ? ogs_strdup(charging->ipv4_addr) : NULL,
                charging->ipv6_addr ? ogs_strdup(charging->ipv6_addr) : NULL, false, 0);
    if (!ogs_list_empty(&charging->joined_list)) {
        OpenAPI_list_t *list = OpenAPI_list_create();

        ogs_assert(list);
        ogs_list_for_each(&charging->joined_list, joined)
            OpenAPI_list_add(list, build_mbs_session_id(&joined->id));
        multicast = OpenAPI_model_5_g_multicast_service_create(list);
    }
    return OpenAPI_pdu_session_information_create(OpenAPI_network_slicing_info_create(s_nssai), charging->psi,
            charging->type, charging->ssc_mode, ogs_sbi_build_plmn_id(&charging->home_plmn_id), amf, charging->rat_type,
            ogs_strdup(charging->dnn), ogs_sbi_gmtime_string(charging->start_time),
            charging->stop_time ? ogs_sbi_gmtime_string(charging->stop_time) : NULL, address, multicast);
}

static OpenAPI_list_t *build_usage(smf_pdu_charging_t *charging)
{
    OpenAPI_list_t *usage = NULL, *list = NULL;
    container_t *container = NULL;

    if (ogs_list_empty(&charging->container_in_flight_list))
        return NULL;
    list = OpenAPI_list_create();
    ogs_assert(list);
    ogs_list_for_each(&charging->container_in_flight_list, container) {
        OpenAPI_list_t *triggers = OpenAPI_list_create();

        ogs_assert(triggers);
        OpenAPI_list_add(triggers, build_trigger(container->trigger, container->category));
        /* TS 32.255 V19.7.0 clause 5.1.3: “The amount of multicast data transferred to UE via per-UE PDU sessions using 5GC individual MBS traffic delivery method.” The volume of 5GC Shared MBS traffic delivery is not of a UE. */
        OpenAPI_list_add(list, OpenAPI_used_unit_container_create(OpenAPI_quota_management_indicator_NULL, triggers,
                    ogs_sbi_gmtime_string(container->timestamp), true, container->seconds,
                    container->method == OpenAPI_mbs_delivery_method_INDIVIDUAL || container->volume, container->volume,
                    container->sequence_number,
                    OpenAPI_pdu_container_information_create(false, build_mbs_session_id(&container->id), container->method),
                    NULL));
    }
    usage = OpenAPI_list_create();
    ogs_assert(usage);
    OpenAPI_list_add(usage, OpenAPI_multiple_unit_usage_create(conf.rating_group, NULL, list, NULL));
    return usage;
}

/* The notifications of the CHF come to this SMF, for this charging session */
static char *build_notify_uri(smf_pdu_charging_t *charging)
{
    ogs_sbi_server_t *server = ogs_sbi_server_first();
    ogs_sbi_header_t header;
    char *id = NULL, *uri = NULL;

    if (!server)
        return NULL;
    id = ogs_msprintf("%d", charging->id);
    ogs_assert(id);
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nchf_convergedcharging);
    header.api.version = (char *)OGS_SBI_API_V3;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PDU_SESSION_CHARGING_NOTIFY;
    header.resource.component[1] = id;
    uri = ogs_sbi_server_uri(server, &header);
    ogs_free(id);
    return uri;
}

static OpenAPI_list_t *build_triggers(smf_pdu_charging_t *charging)
{
    OpenAPI_list_t *triggers = NULL;
    int i;

    if (charging->pending == OPERATION_CREATE)
        return NULL;
    triggers = OpenAPI_list_create();
    ogs_assert(triggers);
    if (charging->pending == OPERATION_RELEASE)
        OpenAPI_list_add(triggers, build_trigger(OpenAPI_trigger_type__FINAL, OpenAPI_trigger_category_IMMEDIATE_REPORT));
    else
        for (i = 0; i < charging->num_of_event; i++)
            OpenAPI_list_add(triggers, build_trigger(charging->event[i], OpenAPI_trigger_category_IMMEDIATE_REPORT));
    return triggers;
}

/* The Charging Data Request of the pending operation */
static ogs_sbi_request_t *build_request(smf_pdu_charging_t *charging)
{
    ogs_sbi_nf_instance_t *self = ogs_sbi_self()->nf_instance;
    bool create = charging->pending == OPERATION_CREATE;
    OpenAPI_user_information_t *user = NULL;
    OpenAPI_charging_data_request_t *data = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(self);

    if (charging->gpsi || charging->pei)
        user = OpenAPI_user_information_create(charging->gpsi ? ogs_strdup(charging->gpsi) : NULL,
                charging->pei ? ogs_strdup(charging->pei) : NULL);
    data = OpenAPI_charging_data_request_create(charging->supi ? ogs_strdup(charging->supi) : NULL, NULL,
            true, charging->charging_id,
            build_nf_identification(self->id, self->num_of_plmn_id ? &self->plmn_id[0] : NULL, OpenAPI_node_functionality_SMF),
            ogs_sbi_gmtime_string(ogs_time_now()), charging->invocation_sequence_number, false, 0,
            create ? build_notify_uri(charging) : NULL, create ? ogs_strdup(SUPPORTED_FEATURES) : NULL, NULL,
            build_usage(charging), build_triggers(charging),
            OpenAPI_pdu_session_charging_information_create(true, charging->charging_id, user,
                build_pdu_session_information(charging)),
            NULL);
    ogs_assert(data);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    if (create) {
        message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nchf_convergedcharging);
        message.h.api.version = (char *)OGS_SBI_API_V3;
        message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_CHARGING_DATA;
    } else {
        message.h.uri = ogs_msprintf("%s/%s", charging->resource_uri, charging->pending == OPERATION_UPDATE ?
                OGS_SBI_RESOURCE_NAME_UPDATE : OGS_SBI_RESOURCE_NAME_RELEASE);
        ogs_assert(message.h.uri);
    }
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    message.ChargingDataRequest = data;
    request = ogs_sbi_build_request(&message);
    ogs_expect(request);

    if (message.h.uri)
        ogs_free(message.h.uri);
    OpenAPI_charging_data_request_free(data);
    return request;
}

static ogs_sbi_request_t *build_create(smf_sess_t *sess, void *data)
{
    return build_request(data);
}

static void send_event(smf_pdu_charging_t *charging, int serial, ogs_sbi_response_t *response)
{
    smf_event_t *e = smf_event_new(SMF_EVT_PDU_CHARGING);

    ogs_assert(e);
    e->h.sbi.data = OGS_UINT_TO_POINTER(charging->id);
    e->h.sbi.state = serial;
    e->h.sbi.response = response;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed");
        if (response)
            ogs_sbi_response_free(response);
        ogs_event_free(e);
    }
}

/* \p data has the charging session and the serial number of the request */
static int client_cb(int status, ogs_sbi_response_t *response, void *data)
{
    uintptr_t value = (uintptr_t)data;
    smf_pdu_charging_t *charging = charging_find((ogs_pool_id_t)(value & 0xffffffff));
    int serial = (int)(value >> 32);

    if (!charging) {
        if (response)
            ogs_sbi_response_free(response);
        return OGS_ERROR;
    }
    send_event(charging, serial, status == OGS_OK ? response : NULL);
    return OGS_OK;
}

static ogs_sbi_client_t *client_of(char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, uri))
        return NULL;
    if (scheme != OpenAPI_uri_scheme_NULL) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return client;
}

static bool send_to(smf_pdu_charging_t *charging, ogs_sbi_client_t *client)
{
    ogs_sbi_request_t *request = build_request(charging);
    uintptr_t data = ((uintptr_t)(uint32_t)charging->serial << 32) | (uint32_t)charging->id;
    bool sent = false;

    if (!request)
        return false;
    sent = ogs_sbi_send_request_to_client(client, client_cb, request, (void *)data);
    ogs_sbi_request_free(request);
    return sent;
}

static bool send_create(smf_pdu_charging_t *charging)
{
    smf_sess_t *sess = smf_sess_find_by_id(charging->sess_id);
    ogs_sbi_client_t *client = NULL;

    if (conf.uri) {
        client = client_of(conf.uri);
        return client && send_to(charging, client);
    }
    return sess && smf_sbi_discover_and_send(OpenAPI_service_name_nchf_convergedcharging, NULL, build_create, sess, NULL,
            SMF_NCHF_STATE_PDU_SESSION, charging) == OGS_OK;
}

static void containers_move(ogs_list_t *to, ogs_list_t *from)
{
    container_t *container = NULL, *next = NULL;

    ogs_list_for_each_safe(from, next, container) {
        ogs_list_remove(from, container);
        ogs_list_add(to, container);
    }
}

/* One request at a time: TS 32.290 has the next one wait for the answer to the previous one */
static void send_next(smf_pdu_charging_t *charging)
{
    bool sent = false;

    if (charging->pending)
        return;
    if (!charging->resource_uri) {
        if (charging->release_wanted || !charging->sess_id) {
            charging_ends(charging);
            return;
        }
        charging->pending = OPERATION_CREATE;
    } else if (charging->release_wanted) {
        charging->pending = OPERATION_RELEASE;
    } else if (charging->num_of_event) {
        charging->pending = OPERATION_UPDATE;
    } else {
        return;
    }

    charging->serial++;
    charging->invocation_sequence_number++;
    if (charging->pending != OPERATION_CREATE)
        containers_move(&charging->container_in_flight_list, &charging->container_list);
    ogs_timer_start(charging->timer, ogs_local_conf()->time.message.sbi.client_wait_duration);
    sent = charging->pending == OPERATION_CREATE ? send_create(charging) : send_to(charging, charging->client);
    if (charging->pending == OPERATION_UPDATE)
        charging->num_of_event = 0;
    if (!sent) {
        ogs_error("[%s:%d] The request to the CHF could not be sent", charging->supi, charging->psi);
        send_event(charging, charging->serial, NULL);
    }
}

/* === The answers ====================================================== */

/* TS 32.290 V19.5.0 clause 5.4.5: “When the NF consumer receives a Triggers element it shall enable all triggers present in the Triggers element and disable all other triggers at the same level.” */
static void take_triggers(smf_pdu_charging_t *charging, OpenAPI_list_t *triggers)
{
    OpenAPI_lnode_t *node = NULL;
    int i;

    if (!triggers)
        return;
    for (i = 0; i < NUM_OF_TRIGGER; i++)
        charging->trigger[i].enabled = false;
    OpenAPI_list_for_each(triggers, node) {
        OpenAPI_trigger_t *trigger = node->data;

        for (i = 0; trigger && i < NUM_OF_TRIGGER; i++)
            if (trigger->trigger_type == trigger_type[i]) {
                charging->trigger[i].enabled = true;
                charging->trigger[i].category = trigger->trigger_category == OpenAPI_trigger_category_DEFERRED_REPORT ?
                    OpenAPI_trigger_category_DEFERRED_REPORT : OpenAPI_trigger_category_IMMEDIATE_REPORT;
            }
    }
}

static bool is_success(ogs_sbi_message_t *message, int status)
{
    return message && message->res_status == status &&
        !(message->ChargingDataResponse && message->ChargingDataResponse->invocation_result &&
                message->ChargingDataResponse->invocation_result->error);
}

static void create_answered(smf_pdu_charging_t *charging, ogs_sbi_message_t *message)
{
    OpenAPI_charging_data_response_t *response = message ? message->ChargingDataResponse : NULL;
    ogs_sbi_client_t *client = NULL;

    if (!is_success(message, OGS_SBI_HTTP_STATUS_CREATED) || !message->http.location ||
            !(client = client_of(message->http.location))) {
        ogs_warn("[%s:%d] No charging session at the CHF [%d]: the PDU session goes on without charging",
                charging->supi, charging->psi, message ? message->res_status : 0);
        charging_ends(charging);
        return;
    }
    charging->resource_uri = ogs_strdup(message->http.location);
    ogs_assert(charging->resource_uri);
    OGS_SBI_SETUP_CLIENT(charging, client);
    if (response)
        take_triggers(charging, response->triggers);

    /* TS 29.500 V19.6.0 clause 6.6.2: “Such attributes or enumerated values shall only be sent and such procedures shall only be applied if the corresponding feature is supported.” There is nothing else to report. */
    if (!response || !response->supported_features ||
            !(ogs_uint64_from_string_hexadecimal(response->supported_features) & (1ULL << (FEATURE_5MBS_CH - 1)))) {
        ogs_warn("[%s:%d] The CHF does not support 5MBS_CH: its charging session is ended", charging->supi, charging->psi);
        counts_clear(charging);
        charging->release_wanted = true;
    }
    send_next(charging);
}

static void update_answered(smf_pdu_charging_t *charging, ogs_sbi_message_t *message)
{
    if (message && message->res_status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        ogs_warn("[%s:%d] The CHF has no charging session any more", charging->supi, charging->psi);
        charging_ends(charging);
        return;
    }
    if (is_success(message, OGS_SBI_HTTP_STATUS_OK)) {
        containers_clear(&charging->container_in_flight_list);
        if (message->ChargingDataResponse)
            take_triggers(charging, message->ChargingDataResponse->triggers);
    } else {
        ogs_error("[%s:%d] The CHF did not take an Update [%d]: its counts go with the next request",
                charging->supi, charging->psi, message ? message->res_status : 0);
        /* they are older than those that were closed meanwhile */
        containers_move(&charging->container_in_flight_list, &charging->container_list);
        containers_move(&charging->container_list, &charging->container_in_flight_list);
    }
    send_next(charging);
}

static void answered(smf_pdu_charging_t *charging, ogs_sbi_message_t *message)
{
    operation_e operation = charging->pending;

    charging->pending = OPERATION_NONE;
    ogs_timer_stop(charging->timer);
    switch (operation) {
    case OPERATION_CREATE:
        create_answered(charging, message);
        break;
    case OPERATION_UPDATE:
        update_answered(charging, message);
        break;
    default:
        if (!message || message->res_status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
            ogs_error("[%s:%d] The CHF did not take the end of the charging session [%d]",
                    charging->supi, charging->psi, message ? message->res_status : 0);
        charging_ends(charging);
        break;
    }
}

void smf_pdu_charging_answered(ogs_pool_id_t id, int serial, ogs_sbi_response_t *response)
{
    smf_pdu_charging_t *charging = charging_find(id);
    ogs_sbi_message_t message;
    bool parsed = false;

    if (!charging || !charging->pending || charging->serial != serial) {
        if (response)
            ogs_warn("An answer of the CHF that is no longer awaited [%d]", response->status);
        return;
    }
    if (response) {
        parsed = ogs_sbi_parse_response(&message, response) == OGS_OK;
        if (!parsed)
            ogs_error("The answer of the CHF cannot be parsed");
    }
    answered(charging, parsed ? &message : NULL);
    if (response)
        ogs_sbi_message_free(&message);
}

void smf_pdu_charging_create_answered(smf_sess_t *sess, ogs_sbi_message_t *message)
{
    if (sess->pdu_charging && sess->pdu_charging->pending == OPERATION_CREATE)
        answered(sess->pdu_charging, message);
}

/* === The notifications ================================================ */

void smf_pdu_charging_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    smf_pdu_charging_t *charging = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    joined_t *joined = NULL;
    OpenAPI_charging_notification_type_e type = OpenAPI_charging_notification_type_NULL;

    ogs_assert(stream);
    ogs_assert(message);

    if (!message->ChargingNotifyRequest) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, message,
                    "No ChargingNotifyRequest", NULL, NULL));
        return;
    }
    if (message->h.resource.component[1])
        charging = charging_find(atoi(message->h.resource.component[1]));
    if (!charging || charging->off || !charging->resource_uri) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, message,
                    "No charging session", message->h.resource.component[1], NULL));
        return;
    }
    type = message->ChargingNotifyRequest->notification_type;

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    if (type == OpenAPI_charging_notification_type_ABORT_CHARGING) {
        /* TS 32.290 V19.5.0 clause 5.4.4: “On reception of an abort notification, the NF consumer shall terminate the associated charging session by sending a Nchf_ConvergedCharging_Release.” */
        ogs_warn("[%s:%d] The CHF aborts the charging session", charging->supi, charging->psi);
        end_charging(charging);
    } else if (type == OpenAPI_charging_notification_type_REAUTHORIZATION) {
        /* TS 32.290 V19.5.0 clause 5.4.1: “In this case the NF Service Consumer shall not send a new Charging Data Request.” */
        if (charging->pending)
            return;
        ogs_list_for_each(&charging->joined_list, joined)
            close_counts(charging, joined, OpenAPI_trigger_type_FORCED_REAUTHORISATION,
                    OpenAPI_trigger_category_IMMEDIATE_REPORT);
        report_event(charging, OpenAPI_trigger_type_FORCED_REAUTHORISATION);
        send_next(charging);
    }
}
