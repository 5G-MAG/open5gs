/*
 * Namf_EventExposure service of the AMF (TS 29.518 V19.8.0 clauses 5.3 and 6.2).
 *
 * What the AMF offers: the Subscribe operation (POST /subscriptions, PATCH /subscriptions/{subscriptionId}), the
 * Unsubscribe operation (DELETE) and the Notify operation, for the events PRESENCE_IN_AOI_REPORT (the presence of a UE in
 * an Area Of Interest, determined as in TS 23.502 Annex D.1) and LOCATION_REPORT (the location of a UE, in the
 * granularity of the location filters). The subscription targets one UE (its SUPI or PEI) or any UE.
 *
 * What it does not do, and what it answers: a subscription of a group of UEs (403 UNSPECIFIED), of a UE known by its GPSI
 * only (403 UE_NOT_SERVED_BY_AMF: the AMF keeps no GPSI), the other event types (left out of the events subscribed, 501
 * UNSUPPORTED_EVENT_TYPE when none is left), the PERIODIC trigger (403 UNSPECIFIED, operator policy), an Area Of
 * Interest that is a LADN or slice area (the event is left out), and the AOI event filters of the AOIEF feature other
 * than the one that adjusts the Area Of Interest to the Registration Area of the UE.
 *
 * The AMF does not ask the NG-RAN to report the location (no Location Reporting Control), so the presence is determined
 * as TS 23.502 annex D.1 gives it for that case, and the AMF does not page a CM-IDLE UE for its location: the location
 * that it reports for such a UE is the last known one, with an age above zero. The subscriptions are not moved to another
 * AMF, and they end with the AMF (no timer: an expired subscription is dropped when the service is next used).
 */

#include "namf-evts.h"

/* The Area Of Interest of an event, decoded for the evaluation of the presence of a UE */
typedef struct evts_ran_node_s {
    ogs_plmn_id_t plmn_id;
    uint64_t gnb_id;
    int bit_length;
} evts_ran_node_t;

typedef struct evts_aoi_s {
    OpenAPI_presence_info_t *info;      /* the area as subscribed: a report names it as it was named */
    ogs_5gs_tai_t *tai;
    int num_tai;
    ogs_nr_cgi_t *cgi;
    int num_cgi;
    evts_ran_node_t *ran_node;
    int num_ran_node;
} evts_aoi_t;

/* What an event has reported of a UE */
typedef struct evts_ue_s {
    ogs_lnode_t lnode;
    char *supi;
    bool reported;                      /* a report has been made for the UE */
    OpenAPI_presence_state_e *state;    /* the last presence reported for each area, or recorded when not reported */
    ogs_5gs_tai_t tai;                  /* the location last reported (Location-Report) */
    ogs_nr_cgi_t cgi;
    int num_reports;
} evts_ue_t;

typedef struct evts_event_s {
    ogs_lnode_t lnode;
    OpenAPI_amf_event_t *event;
    evts_aoi_t *aoi;
    int num_aoi;
    bool done;                          /* no report is to follow */
    bool evaluated;                     /* the first evaluation (at the subscription) has been made */
    bool first_round;                   /* the first evaluation is in progress */
    ogs_list_t ue_list;
} evts_event_t;

typedef struct evts_sub_s {
    ogs_lnode_t lnode;
    char *id;
    OpenAPI_amf_event_subscription_t *subscription;     /* as accepted; its eventList is NULL, the events are below */
    ogs_list_t event_list;
    ogs_sbi_client_t *client;
    ogs_time_t expiry;                  /* 0: none */
    OpenAPI_amf_event_trigger_e trigger;
    int max_reports;                    /* 0: none */
    bool any_ue;
    uint64_t features;
} evts_sub_t;

static OGS_LIST(sub_list);

static void evts_notify(evts_sub_t *sub, OpenAPI_list_t *reports);

/*
 * Local helpers: the URI of the consumer and its client, the identity of the UE
 */

static ogs_sbi_client_t *evts_client_from_uri(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    if (!uri || !*uri)
        return NULL;
    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) == true &&
            scheme != OpenAPI_uri_scheme_NULL && (addr || addr6 || fqdn)) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return client;
}

static amf_ue_t *evts_find_ue_by_pei(const char *pei)
{
    amf_ue_t *amf_ue = NULL;

    ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue)
        if (amf_ue->pei && !strcmp(amf_ue->pei, pei))
            return amf_ue;
    return NULL;
}

/*
 * The Area Of Interest
 */

static bool evts_parse_plmn(ogs_plmn_id_t *plmn_id, OpenAPI_plmn_id_t *in)
{
    if (!in || !in->mcc || !in->mnc)
        return false;
    return ogs_sbi_parse_plmn_id(plmn_id, in);
}

static void evts_aoi_clear(evts_aoi_t *aoi)
{
    OpenAPI_presence_info_free(aoi->info);
    ogs_free(aoi->tai);
    ogs_free(aoi->cgi);
    ogs_free(aoi->ran_node);
    memset(aoi, 0, sizeof(*aoi));
}

/* \p info is the presence info of an area: a TA list, a cell ID list or a NG-RAN node ID list (the E-UTRA lists are not
 * evaluated). False when it names nothing that can be evaluated. */
static bool evts_aoi_from_presence_info(evts_aoi_t *aoi, OpenAPI_presence_info_t *info)
{
    OpenAPI_lnode_t *node = NULL;
    int count;

    memset(aoi, 0, sizeof(*aoi));
    if (!info)
        return false;
    aoi->info = OpenAPI_presence_info_copy(NULL, info);
    if (!aoi->info)
        return false;
    aoi->info->presence_state = OpenAPI_presence_state_NULL;

    if (info->tracking_area_list) {
        count = 0;
        OpenAPI_list_for_each(info->tracking_area_list, node)
            count++;
        aoi->tai = ogs_calloc(count ? count : 1, sizeof(*aoi->tai));
        OpenAPI_list_for_each(info->tracking_area_list, node) {
            OpenAPI_tai_t *tai = node->data;

            if (!tai || !tai->tac || !evts_parse_plmn(&aoi->tai[aoi->num_tai].plmn_id, tai->plmn_id))
                continue;
            aoi->tai[aoi->num_tai].tac = ogs_uint24_from_string_hexadecimal(tai->tac);
            aoi->num_tai++;
        }
    }
    if (info->ncgi_list) {
        count = 0;
        OpenAPI_list_for_each(info->ncgi_list, node)
            count++;
        aoi->cgi = ogs_calloc(count ? count : 1, sizeof(*aoi->cgi));
        OpenAPI_list_for_each(info->ncgi_list, node) {
            OpenAPI_ncgi_t *ncgi = node->data;

            if (!ncgi || !ncgi->nr_cell_id || !evts_parse_plmn(&aoi->cgi[aoi->num_cgi].plmn_id, ncgi->plmn_id))
                continue;
            aoi->cgi[aoi->num_cgi].cell_id = ogs_uint64_from_string_hexadecimal(ncgi->nr_cell_id);
            aoi->num_cgi++;
        }
    }
    if (info->global_ran_node_id_list) {
        count = 0;
        OpenAPI_list_for_each(info->global_ran_node_id_list, node)
            count++;
        aoi->ran_node = ogs_calloc(count ? count : 1, sizeof(*aoi->ran_node));
        OpenAPI_list_for_each(info->global_ran_node_id_list, node) {
            OpenAPI_global_ran_node_id_t *id = node->data;
            evts_ran_node_t *ran = &aoi->ran_node[aoi->num_ran_node];

            if (!id || !id->g_nb_id || !id->g_nb_id->g_nb_value || !evts_parse_plmn(&ran->plmn_id, id->plmn_id))
                continue;
            ran->bit_length = id->g_nb_id->bit_length;
            ran->gnb_id = ogs_uint64_from_string_hexadecimal(id->g_nb_id->g_nb_value);
            aoi->num_ran_node++;
        }
    }

    if (!aoi->num_tai && !aoi->num_cgi && !aoi->num_ran_node) {
        evts_aoi_clear(aoi);
        return false;
    }
    return true;
}

/*
 * The presence of a UE in an Area Of Interest
 */

typedef struct evts_ue_view_s {
    bool connected;                     /* CM-CONNECTED */
    ogs_5gs_tai_t tai;
    ogs_nr_cgi_t cgi;
    uint8_t gnb_id_length;
    int served_tai_index;               /* the Registration Area of the UE, or -1 */
    bool additional;                    /* the UE is served by an MBSR and its Additional ULI is considered */
    ogs_5gs_tai_t additional_tai;
    ogs_nr_cgi_t additional_cgi;
} evts_ue_view_t;

static void evts_ue_view(amf_ue_t *amf_ue, evts_ue_view_t *view)
{
    memset(view, 0, sizeof(*view));
    view->connected = CM_CONNECTED(amf_ue) ? true : false;
    view->tai = amf_ue->nr_tai;
    view->cgi = amf_ue->nr_cgi;
    view->gnb_id_length = amf_ue->nr_cgi_gnb_id_length;
    view->served_tai_index = amf_find_served_tai(&amf_ue->nr_tai);
    /* The AMF may consider the Additional ULI of an UE served by an MBSR (amf.mbsr.additional_uli, true by default).
     * Basis: 3GPP TS 23.502 V19.10.0, clause D.1. */
    if (amf_self()->mbsr.additional_uli && amf_ue->additional_uli.present) {
        view->additional = true;
        view->additional_tai = amf_ue->additional_uli.tai;
        view->additional_cgi = amf_ue->additional_uli.cgi;
    }
}

static bool evts_tai_equal(const ogs_5gs_tai_t *a, const ogs_5gs_tai_t *b)
{
    return memcmp(&a->plmn_id, &b->plmn_id, OGS_PLMN_ID_LEN) == 0 && a->tac.v == b->tac.v;
}

static bool evts_aoi_has_tai(const evts_aoi_t *aoi, const ogs_5gs_tai_t *tai)
{
    int i;

    for (i = 0; i < aoi->num_tai; i++)
        if (evts_tai_equal(&aoi->tai[i], tai))
            return true;
    return false;
}

/* The UE is inside the service area of the Area Of Interest: its TAI, its cell or its NG-RAN node is one of the area; for
 * an UE served by an MBSR, the TAI or the cell of its Additional ULI is one of the area as well (the NG-RAN node of the
 * Additional ULI is not known) */
static bool evts_in_service_area(const evts_aoi_t *aoi, const evts_ue_view_t *view)
{
    int i;

    if (evts_aoi_has_tai(aoi, &view->tai))
        return true;
    if (view->additional) {
        if (evts_aoi_has_tai(aoi, &view->additional_tai))
            return true;
        for (i = 0; i < aoi->num_cgi; i++)
            if (memcmp(&aoi->cgi[i].plmn_id, &view->additional_cgi.plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                    aoi->cgi[i].cell_id == view->additional_cgi.cell_id)
                return true;
    }
    for (i = 0; i < aoi->num_cgi; i++)
        if (memcmp(&aoi->cgi[i].plmn_id, &view->cgi.plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                aoi->cgi[i].cell_id == view->cgi.cell_id)
            return true;
    for (i = 0; i < aoi->num_ran_node; i++) {
        const evts_ran_node_t *ran = &aoi->ran_node[i];

        if (ran->bit_length == view->gnb_id_length && view->gnb_id_length >= 22 && view->gnb_id_length <= 32 &&
                memcmp(&ran->plmn_id, &view->cgi.plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                ran->gnb_id == (view->cgi.cell_id >> (36 - view->gnb_id_length)))
            return true;
    }
    return false;
}

/* How many TAIs the Registration Area of the UE has, and how many of them are in the Area Of Interest */
static void evts_ra_count(int index, const evts_aoi_t *aoi, int *total, int *inside)
{
    int j, k;
    ogs_5gs_tai0_list_t *list0;
    ogs_5gs_tai1_list_t *list1;
    ogs_5gs_tai2_list_t *list2;

    *total = *inside = 0;
    if (index < 0)
        return;
    list0 = &amf_self()->served_tai[index].list0;
    list1 = &amf_self()->served_tai[index].list1;
    list2 = &amf_self()->served_tai[index].list2;

    for (j = 0; j < OGS_MAX_NUM_OF_TAI && list0->tai[j].num; j++)
        for (k = 0; k < list0->tai[j].num && k < OGS_MAX_NUM_OF_TAI; k++) {
            ogs_5gs_tai_t tai;

            tai.plmn_id = list0->tai[j].plmn_id;
            tai.tac = list0->tai[j].tac[k];
            (*total)++;
            if (evts_aoi_has_tai(aoi, &tai))
                (*inside)++;
        }
    for (j = 0; j < OGS_MAX_NUM_OF_TAI && list1->tai[j].num; j++)
        for (k = 0; k < list1->tai[j].num; k++) {
            ogs_5gs_tai_t tai;

            tai.plmn_id = list1->tai[j].plmn_id;
            tai.tac.v = list1->tai[j].tac.v + k;
            (*total)++;
            if (evts_aoi_has_tai(aoi, &tai))
                (*inside)++;
        }
    for (j = 0; j < list2->num && j < OGS_MAX_NUM_OF_TAI; j++) {
        (*total)++;
        if (evts_aoi_has_tai(aoi, &list2->tai[j]))
            (*inside)++;
    }
}

/*
 * Whether the UE is IN, OUT of or in an UNKNOWN relation to the Area Of Interest, as the AMF determines it when it has not
 * requested the NG-RAN to report the location (the AMF does not send a LOCATION REPORTING CONTROL).
 * Basis: 3GPP TS 23.502 V19.10.0, annex D.1.
 */
static OpenAPI_presence_state_e evts_presence(
        const evts_aoi_t *aoi, const evts_ue_view_t *view, bool adjust_aoi_on_ra)
{
    bool inside = evts_in_service_area(aoi, view);
    int total, in_ra;
    /* the Registration Area can be compared with the Area Of Interest only when this has TAIs */
    bool ra_known;

    evts_ra_count(view->served_tai_index, aoi, &total, &in_ra);
    ra_known = aoi->num_tai > 0 && total > 0;

    if (inside && view->connected)
        return OpenAPI_presence_state_IN_AREA;
    if (adjust_aoi_on_ra && ra_known && in_ra > 0)
        return OpenAPI_presence_state_IN_AREA;
    if (ra_known && in_ra == total)
        return OpenAPI_presence_state_IN_AREA;

    if (view->connected && !inside && !adjust_aoi_on_ra)
        return OpenAPI_presence_state_OUT_OF_AREA;
    if (ra_known && in_ra == 0)
        return OpenAPI_presence_state_OUT_OF_AREA;

    return OpenAPI_presence_state_UNKNOWN;
}

/*
 * The events and their subscriptions
 */

static void evts_ue_free(evts_event_t *ev, evts_ue_t *ue)
{
    (void)ev;
    ogs_free(ue->supi);
    ogs_free(ue->state);
    ogs_free(ue);
}

static evts_ue_t *evts_ue_find(evts_event_t *ev, const char *supi)
{
    evts_ue_t *ue = NULL;

    ogs_list_for_each(&ev->ue_list, ue)
        if (!strcmp(ue->supi, supi))
            return ue;
    return NULL;
}

static evts_ue_t *evts_ue_add(evts_event_t *ev, const char *supi)
{
    evts_ue_t *ue = ogs_calloc(1, sizeof(*ue));

    ogs_assert(ue);
    ue->supi = ogs_strdup(supi);
    ogs_assert(ue->supi);
    if (ev->num_aoi) {
        ue->state = ogs_calloc(ev->num_aoi, sizeof(*ue->state));
        ogs_assert(ue->state);
    }
    ogs_list_add(&ev->ue_list, ue);
    return ue;
}

static void evts_event_free(evts_event_t *ev)
{
    evts_ue_t *ue = NULL, *next = NULL;
    int i;

    ogs_list_for_each_safe(&ev->ue_list, next, ue) {
        ogs_list_remove(&ev->ue_list, ue);
        evts_ue_free(ev, ue);
    }
    for (i = 0; i < ev->num_aoi; i++)
        evts_aoi_clear(&ev->aoi[i]);
    ogs_free(ev->aoi);
    OpenAPI_amf_event_free(ev->event);
    ogs_free(ev);
}

static void evts_sub_free(evts_sub_t *sub)
{
    evts_event_t *ev = NULL, *next = NULL;

    ogs_list_for_each_safe(&sub->event_list, next, ev) {
        ogs_list_remove(&sub->event_list, ev);
        evts_event_free(ev);
    }
    OpenAPI_amf_event_subscription_free(sub->subscription);
    ogs_free(sub->id);
    ogs_free(sub);
}

static void evts_sub_remove(evts_sub_t *sub)
{
    ogs_list_remove(&sub_list, sub);
    evts_sub_free(sub);
}

static evts_sub_t *evts_sub_find(const char *id)
{
    evts_sub_t *sub = NULL;

    if (!id)
        return NULL;
    ogs_list_for_each(&sub_list, sub)
        if (!strcmp(sub->id, id))
            return sub;
    return NULL;
}

static bool evts_sub_expired(const evts_sub_t *sub)
{
    return sub->expiry && ogs_time_now() >= sub->expiry;
}

/* The subscriptions that have expired go: no report is made for them */
static void evts_purge(void)
{
    evts_sub_t *sub = NULL, *next = NULL;

    ogs_list_for_each_safe(&sub_list, next, sub)
        if (evts_sub_expired(sub))
            evts_sub_remove(sub);
}

static bool evts_sub_alive(const evts_sub_t *sub)
{
    evts_sub_t *iter = NULL;

    ogs_list_for_each(&sub_list, iter)
        if (iter == sub)
            return true;
    return false;
}

static bool evts_sub_finished(const evts_sub_t *sub)
{
    evts_event_t *ev = NULL;

    ogs_list_for_each(&sub->event_list, ev)
        if (!ev->done)
            return false;
    return true;
}

/* An event of a request: its decoded areas, or false when the AMF cannot subscribe it */
static evts_event_t *evts_event_new(OpenAPI_amf_event_t *request_event)
{
    evts_event_t *ev;
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_map_t *map = NULL;
    int count = 0;

    if (!request_event)
        return NULL;
    if (request_event->type != OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT &&
            request_event->type != OpenAPI_amf_event_type_LOCATION_REPORT)
        return NULL;

    ev = ogs_calloc(1, sizeof(*ev));
    ogs_assert(ev);
    ogs_list_init(&ev->ue_list);
    ev->event = OpenAPI_amf_event_copy(NULL, request_event);
    if (!ev->event) {
        ogs_free(ev);
        return NULL;
    }

    if (ev->event->type == OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT) {
        /* The areas are the AmfEventArea of the areaList, or the PresenceInfo of the presenceInfoList, whichever the
         * event has (MPRA) */
        if (ev->event->presence_info_list) {
            OpenAPI_list_for_each(ev->event->presence_info_list, node)
                count++;
        } else if (ev->event->area_list) {
            OpenAPI_list_for_each(ev->event->area_list, node)
                count++;
        }
        if (count == 0) {
            evts_event_free(ev);
            return NULL;
        }
        ev->aoi = ogs_calloc(count, sizeof(*ev->aoi));
        ogs_assert(ev->aoi);
        if (ev->event->presence_info_list) {
            OpenAPI_list_for_each(ev->event->presence_info_list, node) {
                map = node->data;
                if (!map || !evts_aoi_from_presence_info(&ev->aoi[ev->num_aoi], map->value)) {
                    evts_event_free(ev);
                    return NULL;
                }
                /* the key of the map is the praId */
                if (!ev->aoi[ev->num_aoi].info->pra_id && map->key)
                    ev->aoi[ev->num_aoi].info->pra_id = ogs_strdup(map->key);
                ev->num_aoi++;
            }
        } else {
            OpenAPI_list_for_each(ev->event->area_list, node) {
                OpenAPI_amf_event_area_t *area = node->data;

                /* an area that is not a list of TAIs or cells (a LADN, a slice area) is not evaluated */
                if (!area || !area->presence_info ||
                        !evts_aoi_from_presence_info(&ev->aoi[ev->num_aoi], area->presence_info)) {
                    evts_event_free(ev);
                    return NULL;
                }
                ev->num_aoi++;
            }
        }
    }
    return ev;
}

/*
 * The reports
 */

static OpenAPI_amf_event_report_t *evts_report_new(
        evts_sub_t *sub, evts_event_t *ev, const char *supi, bool active, int remain)
{
    OpenAPI_amf_event_report_t *report = ogs_calloc(1, sizeof(*report));
    char *time_stamp = ogs_sbi_gmtime_string(ogs_time_now());

    ogs_assert(report);
    report->type = ev->event->type;
    report->state = ogs_calloc(1, sizeof(*report->state));
    ogs_assert(report->state);
    report->state->active = active;
    if (remain >= 0) {
        report->state->is_remain_reports = true;
        report->state->remain_reports = remain;
    }
    report->time_stamp = time_stamp;
    if (supi)
        report->supi = ogs_strdup(supi);
    if (ev->event->is_ref_id) {
        report->is_ref_id = true;
        report->ref_id = ev->event->ref_id;
    }
    (void)sub;
    return report;
}

/* The Presence-In-AOI-Report of the UE \p supi: the areas with the presence they are in; \p amf_ue may be NULL for the
 * report of an Any UE subscription for which no UE is IN the Area Of Interest */
static OpenAPI_amf_event_report_t *evts_presence_report(evts_sub_t *sub, evts_event_t *ev, const char *supi,
        const OpenAPI_presence_state_e *state, bool any_ue_none, bool active, int remain)
{
    OpenAPI_amf_event_report_t *report = evts_report_new(sub, ev, supi, active, remain);
    int i;

    report->area_list = OpenAPI_list_create();
    for (i = 0; i < ev->num_aoi; i++) {
        OpenAPI_presence_info_t *info = OpenAPI_presence_info_copy(NULL, ev->aoi[i].info);
        OpenAPI_amf_event_area_t *area = ogs_calloc(1, sizeof(*area));

        ogs_assert(info && area);
        info->presence_state = any_ue_none ? OpenAPI_presence_state_IN_AREA : state[i];
        area->presence_info = info;
        OpenAPI_list_add(report->area_list, area);
    }
    if (any_ue_none) {
        report->is_any_ue = true;
        report->any_ue = true;
    }
    return report;
}

/* The location of the UE as the report gives it, with the granularity of the location filters of the event */
static OpenAPI_user_location_t *evts_location(amf_ue_t *amf_ue, const evts_ue_view_t *view)
{
    OpenAPI_user_location_t *location = ogs_calloc(1, sizeof(*location));
    ogs_5gs_tai_t tai = view->tai;
    ogs_nr_cgi_t cgi = view->cgi;

    ogs_assert(location);
    location->nr_location = ogs_sbi_build_nr_location(&tai, &cgi);
    ogs_assert(location->nr_location);
    if (amf_ue->ue_location_timestamp) {
        location->nr_location->ue_location_timestamp = ogs_sbi_gmtime_string(amf_ue->ue_location_timestamp);
        /* the age is 0 when the UE is connected (the location is current), else the minutes since it was received */
        location->nr_location->is_age_of_location_information = true;
        location->nr_location->age_of_location_information = view->connected ? 0 :
            (int)((ogs_time_now() - amf_ue->ue_location_timestamp) / ogs_time_from_sec(60));
        if (!view->connected && location->nr_location->age_of_location_information == 0)
            location->nr_location->age_of_location_information = 1;
    }
    return location;
}

static OpenAPI_amf_event_report_t *evts_location_report(evts_sub_t *sub, evts_event_t *ev, amf_ue_t *amf_ue,
        const evts_ue_view_t *view, bool active, int remain)
{
    OpenAPI_amf_event_report_t *report = evts_report_new(sub, ev, amf_ue->supi, active, remain);

    report->location = evts_location(amf_ue, view);
    return report;
}

/* Whether the location filters of a Location-Report event make a move from the location last reported a change */
static bool evts_location_changed(const OpenAPI_amf_event_t *event, const evts_ue_t *ue, const evts_ue_view_t *view)
{
    OpenAPI_lnode_t *node = NULL;
    bool tai_filter = false, cell_filter = false;

    if (event->location_filter_list) {
        OpenAPI_list_for_each(event->location_filter_list, node) {
            OpenAPI_location_filter_e filter = (OpenAPI_location_filter_e)(intptr_t)node->data;

            if (filter == OpenAPI_location_filter_TAI)
                tai_filter = true;
            else if (filter == OpenAPI_location_filter_CELL_ID)
                cell_filter = true;
        }
    }
    /* no filter, or no filter that names a location of the NG-RAN: any change of the location */
    if (!tai_filter && !cell_filter)
        tai_filter = cell_filter = true;

    if (tai_filter && !evts_tai_equal(&ue->tai, &view->tai))
        return true;
    if (cell_filter && (memcmp(&ue->cgi.plmn_id, &view->cgi.plmn_id, OGS_PLMN_ID_LEN) != 0 ||
                ue->cgi.cell_id != view->cgi.cell_id))
        return true;
    return false;
}

/*
 * The evaluation of an event for a UE: the reports to make now, if any, are added to \p reports.
 *
 * The maximum number of reports is applied to each UE (an Any UE subscription is treated as a group of UEs). A ONE_TIME
 * event reports once (an Any UE one in the first notification, for all the UEs that it reports).
 * Basis: 3GPP TS 29.518 V19.8.0, clauses 6.2.6.2.3 and 6.2.6.2.6.
 */

static int evts_max_reports(const evts_sub_t *sub, const evts_event_t *ev)
{
    int max = 0;

    if (sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME)
        return 1;
    if (sub->max_reports > 0)
        max = sub->max_reports;
    if (ev->event->is_max_reports && ev->event->max_reports > 0 && (!max || ev->event->max_reports < max))
        max = ev->event->max_reports;
    return max;
}

static bool evts_ue_exhausted(const evts_sub_t *sub, const evts_event_t *ev, const evts_ue_t *ue)
{
    int max = evts_max_reports(sub, ev);

    return max > 0 && ue->num_reports >= max;
}

static int evts_remain(const evts_sub_t *sub, const evts_event_t *ev, const evts_ue_t *ue)
{
    int max = evts_max_reports(sub, ev);

    return max > 0 ? max - ue->num_reports : -1;
}

/* Whether the event keeps generating reports after the one that is made */
static bool evts_event_active(const evts_sub_t *sub, const evts_event_t *ev)
{
    return sub->trigger != OpenAPI_amf_event_trigger_ONE_TIME && !ev->done;
}

/* A report of the UE is made: an event for one UE ends with its last report; an Any UE ONE_TIME event ends with its first
 * notification (set by the caller when the first round is over) */
static void evts_after_report(evts_sub_t *sub, evts_event_t *ev, evts_ue_t *ue)
{
    ue->num_reports++;
    if (sub->any_ue) {
        if (sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME && !ev->first_round)
            ev->done = true;
        return;
    }
    if (evts_ue_exhausted(sub, ev, ue))
        ev->done = true;
}

static evts_ue_t *evts_ue_find_or_add(evts_event_t *ev, const char *supi)
{
    evts_ue_t *ue = evts_ue_find(ev, supi);

    return ue ? ue : evts_ue_add(ev, supi);
}

/*
 * The Presence-In-AOI-Report event for the UE.
 *
 * The first report of a UE is its current presence (an Any UE event reports only the UEs that are IN the Area Of Interest),
 * the later ones are the changes of its presence. A presence that the AMF cannot determine (it is UNKNOWN for every
 * area) is not reported for a UE until it can be.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.1.2.
 */
static void evts_presence_evaluate(evts_sub_t *sub, evts_event_t *ev, amf_ue_t *amf_ue, OpenAPI_list_t *reports)
{
    evts_ue_view_t view;
    evts_ue_t *ue;
    OpenAPI_presence_state_e *now;
    bool changed = false, any_in = false, determinable = false;
    int i;

    if (ev->done || !amf_ue->supi || !ev->num_aoi)
        return;
    ue = evts_ue_find_or_add(ev, amf_ue->supi);
    if (evts_ue_exhausted(sub, ev, ue))
        return;

    evts_ue_view(amf_ue, &view);
    now = ogs_calloc(ev->num_aoi, sizeof(*now));
    ogs_assert(now);
    for (i = 0; i < ev->num_aoi; i++) {
        now[i] = evts_presence(&ev->aoi[i], &view, ev->event->is_adjust_ao_ion_ra && ev->event->adjust_ao_ion_ra);
        if (now[i] == OpenAPI_presence_state_IN_AREA)
            any_in = true;
        if (now[i] != OpenAPI_presence_state_UNKNOWN)
            determinable = true;
        if (ue->state[i] != now[i])
            changed = true;
    }

    if (ue->reported ? !changed : !(sub->any_ue ? any_in : determinable)) {
        /* nothing to report: what the AMF knows of the presence is kept to tell a change later */
        if (!ue->reported)
            memcpy(ue->state, now, ev->num_aoi * sizeof(*now));
        ogs_free(now);
        return;
    }

    memcpy(ue->state, now, ev->num_aoi * sizeof(*now));
    ue->reported = true;
    evts_after_report(sub, ev, ue);
    OpenAPI_list_add(reports, evts_presence_report(sub, ev, amf_ue->supi, now, false, evts_event_active(sub, ev),
                evts_remain(sub, ev, ue)));
    ogs_free(now);
}

/*
 * The Location-Report event for the UE: its location when the event is subscribed (the last known one with the
 * immediateFlag, else the current one) and its new location when the AMF becomes aware of a change, with the granularity
 * of the location filters. An Any UE event that is not immediate takes the location of the UEs the AMF already serves as the
 * starting point, and reports from then on the UEs that change it. \p baseline_only is set for that first round.
 * Basis: 3GPP TS 29.518 V19.8.0, clauses 5.3.1.2 and 5.3.2.2.2.
 */
static void evts_location_evaluate(
        evts_sub_t *sub, evts_event_t *ev, amf_ue_t *amf_ue, bool baseline_only, OpenAPI_list_t *reports)
{
    evts_ue_view_t view;
    evts_ue_t *ue;

    if (ev->done || !amf_ue->supi)
        return;
    ue = evts_ue_find_or_add(ev, amf_ue->supi);
    if (evts_ue_exhausted(sub, ev, ue))
        return;

    evts_ue_view(amf_ue, &view);
    if (ue->reported && !evts_location_changed(ev->event, ue, &view))
        return;

    ue->tai = view.tai;
    ue->cgi = view.cgi;
    ue->reported = true;
    if (baseline_only)
        return;
    evts_after_report(sub, ev, ue);
    OpenAPI_list_add(reports, evts_location_report(sub, ev, amf_ue, &view, evts_event_active(sub, ev),
                evts_remain(sub, ev, ue)));
}

static void evts_evaluate(
        evts_sub_t *sub, evts_event_t *ev, amf_ue_t *amf_ue, bool baseline_only, OpenAPI_list_t *reports)
{
    if (ev->event->type == OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT)
        evts_presence_evaluate(sub, ev, amf_ue, reports);
    else
        evts_location_evaluate(sub, ev, amf_ue, baseline_only, reports);
}

/*
 * An Any UE Presence-In-AOI-Report for which no UE is IN the Area Of Interest is a report that has the AnyUe indication,
 * no UE ID, and the subscribed Area Of Interest with the presence IN.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.1.2.
 */
static void evts_presence_any_ue_none(evts_sub_t *sub, evts_event_t *ev, OpenAPI_list_t *reports)
{
    OpenAPI_list_add(reports, evts_presence_report(sub, ev, NULL, NULL, true, evts_event_active(sub, ev), -1));
}

static void evts_report_list_free(OpenAPI_list_t *reports)
{
    OpenAPI_lnode_t *node = NULL;

    if (!reports)
        return;
    OpenAPI_list_for_each(reports, node)
        OpenAPI_amf_event_report_free(node->data);
    OpenAPI_list_free(reports);
}

/*
 * The first evaluation of an event, when it is subscribed (or added to a subscription), for the UEs that the subscription
 * targets. The reports go to \p immediate for an event with the immediateFlag (they are in the response), else to
 * \p later (they are notified after the response).
 */
static void evts_first_evaluation(evts_sub_t *sub, evts_event_t *ev, OpenAPI_list_t *immediate, OpenAPI_list_t *later)
{
    bool immediate_flag = ev->event->is_immediate_flag && ev->event->immediate_flag;
    OpenAPI_list_t *into = immediate_flag ? immediate : later;
    size_t before = into->count;
    amf_ue_t *amf_ue = NULL;

    ev->evaluated = true;

    if (sub->any_ue) {
        ev->first_round = true;
        ogs_list_for_each(&amf_self()->amf_ue_list, amf_ue)
            evts_evaluate(sub, ev, amf_ue,
                    ev->event->type == OpenAPI_amf_event_type_LOCATION_REPORT && !immediate_flag, into);
        ev->first_round = false;
        if (ev->event->type == OpenAPI_amf_event_type_PRESENCE_IN_AOI_REPORT && into->count == before)
            evts_presence_any_ue_none(sub, ev, into);
        if (sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME && into->count > before)
            ev->done = true;
    } else {
        amf_ue_t *target = sub->subscription->supi ? amf_ue_find_by_supi(sub->subscription->supi) :
            (sub->subscription->pei ? evts_find_ue_by_pei(sub->subscription->pei) : NULL);

        if (target)
            evts_evaluate(sub, ev, target, false, into);
    }
}

/*
 * The notification
 */

static int evts_notify_cb(int status, ogs_sbi_response_t *response, void *data)
{
    char *id = data;
    evts_sub_t *sub;

    if (status != OGS_OK) {
        if (status != OGS_DONE)
            ogs_warn("Namf_EventExposure Notify: the consumer could not be reached [%d]", status);
        goto done;
    }
    ogs_assert(response);

    /* nothing of the answer of the consumer is parsed but its status and its application error */
    if (response->status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        /* the consumer does not know the subscription: it is no longer valid
         * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.4.1. */
        sub = evts_sub_find(id);
        if (sub)
            evts_sub_remove(sub);
    } else if (response->status == OGS_SBI_HTTP_STATUS_BAD_REQUEST && response->http.content &&
            strstr(response->http.content, "RESOURCE_CONTEXT_NOT_FOUND")) {
        sub = evts_sub_find(id);
        if (sub)
            evts_sub_remove(sub);
    } else if (response->status != OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        ogs_warn("Namf_EventExposure Notify answered [%d]", response->status);
    }
    ogs_sbi_response_free(response);

done:
    ogs_free(id);
    return status == OGS_OK ? OGS_OK : OGS_ERROR;
}

/*
 * Sends the notification for the \p reports: a POST to the notification URI of the subscription, with the notification
 * correlation ID of the consumer.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.4.1.
 */
static void evts_notify(evts_sub_t *sub, OpenAPI_list_t *reports)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    OpenAPI_amf_event_notification_t notification;
    char *id;

    if (!reports || !reports->count || !sub->client)
        return;

    memset(&notification, 0, sizeof(notification));
    notification.notify_correlation_id = sub->subscription->notify_correlation_id;
    notification.report_list = reports;

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = sub->subscription->event_notify_uri;
    message.AmfEventNotification = &notification;
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);

    request = ogs_sbi_build_request(&message);
    if (!request) {
        ogs_error("Namf_EventExposure Notify: ogs_sbi_build_request() failed");
        return;
    }
    id = ogs_strdup(sub->id);
    ogs_assert(id);
    if (ogs_sbi_send_request_to_client(sub->client, evts_notify_cb, request, id) != true)
        ogs_free(id);
    ogs_sbi_request_free(request);
}

/*
 * The UEs and their location
 */

static bool evts_sub_targets(const evts_sub_t *sub, const amf_ue_t *amf_ue)
{
    if (sub->any_ue)
        return true;
    if (sub->subscription->supi && amf_ue->supi && !strcmp(sub->subscription->supi, amf_ue->supi))
        return true;
    if (sub->subscription->pei && amf_ue->pei && !strcmp(sub->subscription->pei, amf_ue->pei))
        return true;
    return false;
}

void amf_evts_ue_location_changed(amf_ue_t *amf_ue)
{
    evts_sub_t *sub = NULL, *next = NULL;

    ogs_assert(amf_ue);
    if (ogs_list_empty(&sub_list))
        return;

    ogs_list_for_each_safe(&sub_list, next, sub) {
        evts_event_t *ev = NULL;
        OpenAPI_list_t *reports;

        if (evts_sub_expired(sub)) {
            evts_sub_remove(sub);
            continue;
        }
        if (!evts_sub_targets(sub, amf_ue))
            continue;

        reports = OpenAPI_list_create();
        ogs_list_for_each(&sub->event_list, ev)
            evts_evaluate(sub, ev, amf_ue, false, reports);
        evts_notify(sub, reports);
        evts_report_list_free(reports);
        /* the answer of the consumer may have ended the subscription */
        if (evts_sub_alive(sub) && evts_sub_finished(sub))
            evts_sub_remove(sub);
    }
}

void amf_evts_ue_removed(amf_ue_t *amf_ue)
{
    evts_sub_t *sub = NULL;
    evts_event_t *ev = NULL;

    ogs_assert(amf_ue);
    if (!amf_ue->supi)
        return;
    ogs_list_for_each(&sub_list, sub)
        ogs_list_for_each(&sub->event_list, ev) {
            evts_ue_t *ue = evts_ue_find(ev, amf_ue->supi);

            if (ue) {
                ogs_list_remove(&ev->ue_list, ue);
                evts_ue_free(ev, ue);
            }
        }
}

int amf_evts_num_of_subscriptions(void)
{
    evts_purge();
    return ogs_list_count(&sub_list);
}

void amf_evts_final(void)
{
    evts_sub_t *sub = NULL, *next = NULL;

    ogs_list_for_each_safe(&sub_list, next, sub)
        evts_sub_remove(sub);
}

/*
 * The service operations
 */

static void evts_send_problem(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, int status, const char *title,
        const char *detail, const char *cause)
{
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg, title, detail, cause));
}

/* A 400 that names the attribute in error, in its detail */
static void evts_invalid(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *recvmsg, const char *title,
        const char *detail, const char *cause, const char *param, const char *reason)
{
    char *text = ogs_msprintf("%s [%s]", detail ? detail : "", param ? param : "");

    (void)reason;
    ogs_assert(text);
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg, title, text, cause));
    ogs_free(text);
}

static char *evts_features_string(uint64_t features)
{
    return ogs_msprintf("%llx", (unsigned long long)features);
}

/* The AmfEventSubscription of the response: the stored one, with the events that are kept */
static OpenAPI_amf_event_subscription_t *evts_subscription_view(evts_sub_t *sub)
{
    OpenAPI_amf_event_subscription_t *view;
    OpenAPI_list_t *list = OpenAPI_list_create();
    evts_event_t *ev = NULL;

    ogs_list_for_each(&sub->event_list, ev)
        OpenAPI_list_add(list, ev->event);
    sub->subscription->event_list = list;
    view = OpenAPI_amf_event_subscription_copy(NULL, sub->subscription);
    sub->subscription->event_list = NULL;
    OpenAPI_list_free(list);
    return view;
}

static char *evts_subscription_uri(ogs_sbi_stream_t *stream, const char *id)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t header;

    ogs_assert(server);
    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OGS_SBI_SERVICE_NAME_NAMF_EVTS;
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS;
    header.resource.component[1] = (char *)id;
    return ogs_sbi_server_uri(server, &header);
}

int amf_namf_evts_handle_subscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_amf_create_event_subscription_t *request = NULL;
    OpenAPI_amf_event_subscription_t *in = NULL;
    OpenAPI_amf_created_event_subscription_t created;
    OpenAPI_list_t *immediate = NULL, *later = NULL;
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_amf_event_mode_t *options = NULL;
    evts_sub_t *sub = NULL;
    evts_event_t *ev = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];
    uint64_t requested = 0, low = 0, high = 0;
    int targets = 0;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    evts_purge();

    request = recvmsg->AmfCreateEventSubscription;
    if (!request || !request->subscription) {
        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No AmfCreateEventSubscription",
                "The request carries no subscription", "MANDATORY_IE_MISSING");
        return OGS_ERROR;
    }
    in = request->subscription;

    /* The target is one UE (by its SUPI, GPSI or PEI), a group of UEs, or any UE, and only one of them.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.2.6.2.2. */
    if (in->supi || in->gpsi || in->pei)
        targets++;
    if (in->group_id)
        targets++;
    if (in->is_any_ue && in->any_ue)
        targets++;
    if (targets != 1) {
        evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                "Invalid subscription target",
                "One and only one of a single UE, a group of UEs and any UE shall be the target", "MANDATORY_IE_INCORRECT",
                "/subscription", NULL);
        return OGS_ERROR;
    }
    if (in->group_id) {
        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "Group subscription not supported",
                "The AMF keeps no group membership of the UEs", "UNSPECIFIED");
        return OGS_ERROR;
    }
    if (!evts_client_from_uri(in->event_notify_uri)) {
        evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Invalid eventNotifyUri",
                in->event_notify_uri, "MANDATORY_IE_INCORRECT", "/subscription/eventNotifyUri", NULL);
        return OGS_ERROR;
    }

    /* A UE that the AMF does not know is refused with 403 UE_NOT_SERVED_BY_AMF (a UE known by its GPSI only is not known).
     * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.2.2. */
    if (!(in->is_any_ue && in->any_ue)) {
        amf_ue_t *target = in->supi ? amf_ue_find_by_supi(in->supi) : (in->pei ? evts_find_ue_by_pei(in->pei) : NULL);

        if (!target) {
            evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "UE not served by the AMF",
                    in->supi ? in->supi : (in->pei ? in->pei : in->gpsi), "UE_NOT_SERVED_BY_AMF");
            return OGS_ERROR;
        }
    }

    options = in->options;
    if (options && options->trigger == OpenAPI_amf_event_trigger_PERIODIC) {
        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "Periodic reports not supported",
                "The AMF does not offer periodic reports by operator policy", "UNSPECIFIED");
        return OGS_ERROR;
    }

    sub = ogs_calloc(1, sizeof(*sub));
    ogs_assert(sub);
    ogs_list_init(&sub->event_list);
    sub->any_ue = in->is_any_ue && in->any_ue;
    /* No options is a ONE_TIME trigger.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.2.6.2.2. */
    sub->trigger = options && options->trigger == OpenAPI_amf_event_trigger_CONTINUOUS ?
        OpenAPI_amf_event_trigger_CONTINUOUS : OpenAPI_amf_event_trigger_ONE_TIME;
    if (options && options->is_max_reports && options->max_reports > 0)
        sub->max_reports = options->max_reports;
    if (options && options->expiry) {
        if (ogs_sbi_time_from_string(&sub->expiry, options->expiry) == false || sub->expiry <= ogs_time_now()) {
            evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Invalid expiry",
                    options->expiry, "MANDATORY_IE_INCORRECT", "/subscription/options/expiry", NULL);
            ogs_free(sub);
            return OGS_ERROR;
        }
    }

    /* The events that the AMF can subscribe are kept, and those that it cannot are left out of the response.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 5.3.2.2.2. */
    if (in->event_list)
        OpenAPI_list_for_each(in->event_list, node) {
            evts_event_t *kept = evts_event_new(node->data);

            if (kept)
                ogs_list_add(&sub->event_list, kept);
        }
    if (ogs_list_empty(&sub->event_list)) {
        ogs_free(sub);
        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Unsupported event type",
                "None of the requested events is supported by the AMF", "UNSUPPORTED_EVENT_TYPE");
        return OGS_ERROR;
    }

    /* what the AMF keeps of the request: everything but the events, which are kept above (the copy needs a list, an empty
     * one) */
    {
        OpenAPI_list_t *events = in->event_list;

        in->event_list = OpenAPI_list_create();
        sub->subscription = OpenAPI_amf_event_subscription_copy(NULL, in);
        OpenAPI_list_free(in->event_list);
        in->event_list = events;
    }
    ogs_assert(sub->subscription);
    OpenAPI_list_free(sub->subscription->event_list);
    sub->subscription->event_list = NULL;
    sub->client = evts_client_from_uri(sub->subscription->event_notify_uri);
    ogs_assert(sub->client);

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    sub->id = ogs_strdup(id);
    ogs_assert(sub->id);

    if (request->supported_features) {
        ogs_sbi_features_from_string(request->supported_features, &low, &high);
        requested = low;
    }
    sub->features = requested & (AMF_EVTS_FEATURE_ES3XX | AMF_EVTS_FEATURE_MPRA);

    ogs_list_add(&sub_list, sub);

    immediate = OpenAPI_list_create();
    later = OpenAPI_list_create();
    ogs_list_for_each(&sub->event_list, ev)
        evts_first_evaluation(sub, ev, immediate, later);

    memset(&created, 0, sizeof(created));
    created.subscription = evts_subscription_view(sub);
    created.subscription_id = evts_subscription_uri(stream, sub->id);
    if (immediate->count)
        created.report_list = immediate;
    if (sub->features)
        created.supported_features = evts_features_string(sub->features);
    /* A ONE_TIME subscription whose report is in the response expires at once.
     * Basis: 3GPP TS 29.518 V19.8.0, clause 6.2.6.2.6. */
    if (immediate->count && sub->trigger == OpenAPI_amf_event_trigger_ONE_TIME) {
        if (!created.subscription->options) {
            created.subscription->options = ogs_calloc(1, sizeof(*created.subscription->options));
            ogs_assert(created.subscription->options);
            created.subscription->options->trigger = OpenAPI_amf_event_trigger_ONE_TIME;
        }
        ogs_free(created.subscription->options->expiry);
        created.subscription->options->expiry = ogs_sbi_gmtime_string(ogs_time_now());
    }

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = created.subscription_id;
    sendmsg.AmfCreatedEventSubscription = &created;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_CREATED);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_amf_event_subscription_free(created.subscription);
    ogs_free(created.subscription_id);
    ogs_free(created.supported_features);
    evts_report_list_free(immediate);

    /* the reports of the events without the immediateFlag follow the response as notifications */
    evts_notify(sub, later);
    evts_report_list_free(later);

    if (evts_sub_alive(sub) && evts_sub_finished(sub))
        evts_sub_remove(sub);
    return OGS_OK;
}

/* The index of "/eventList/N" ("-" is the end: -1), or false when the path is not of an event of the list */
static bool evts_event_path(const char *path, bool *append, int *index)
{
    static const char prefix[] = "/eventList/";
    int n;

    *append = false;
    *index = 0;
    if (strncmp(path, prefix, strlen(prefix)) != 0)
        return false;
    path += strlen(prefix);
    if (!strcmp(path, "-")) {
        *append = true;
        return true;
    }
    /* a long that is cut to an int would make 4294967295 the end of the list (-1) and 4294967296 the first event */
    n = ogs_sbi_json_array_index(path, INT_MAX);
    if (n < 0) {
        /* digits that are too many for an int are an index that the list does not have */
        if (*path >= '1' && *path <= '9' && !path[strspn(path, "0123456789")]) {
            *index = INT_MAX;
            return true;
        }
        return false;
    }
    *index = n;
    return true;
}

int amf_namf_evts_handle_modify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    OpenAPI_amf_updated_event_subscription_t updated;
    OpenAPI_list_t *immediate = NULL, *later = NULL;
    OpenAPI_lnode_t *node = NULL;
    evts_sub_t *sub = NULL;
    evts_event_t *ev = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    int count = 0;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    evts_purge();

    sub = evts_sub_find(recvmsg->h.resource.component[1]);
    if (!sub) {
        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Subscription not found",
                recvmsg->h.resource.component[1], "SUBSCRIPTION_NOT_FOUND");
        return OGS_ERROR;
    }
    if (!recvmsg->PatchItemList || !recvmsg->PatchItemList->count) {
        evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "No patch items",
                "The request carries no modification", "MANDATORY_IE_MISSING", "/", NULL);
        return OGS_ERROR;
    }

    ogs_list_for_each(&sub->event_list, ev)
        count++;

    /* The items are checked before any is applied: a request that fails changes nothing */
    {
        int simulated = count, i = 0;

        OpenAPI_list_for_each(recvmsg->PatchItemList, node) {
            OpenAPI_patch_item_t *item = node->data;
            bool append;
            int index;

            if (!item || !item->path) {
                evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Invalid patch item",
                        "A patch item has no path", "MANDATORY_IE_MISSING", "/", NULL);
                return OGS_ERROR;
            }
            if (!strcmp(item->path, "/options/expiry")) {
                if (item->op != OpenAPI_patch_operation_replace || !item->value || !item->value->json ||
                        !cJSON_IsString(item->value->json)) {
                    evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                            "Invalid patch item", "The expiry is replaced with a date and time", "MANDATORY_IE_INCORRECT",
                            "/options/expiry", NULL);
                    return OGS_ERROR;
                }
            } else if (evts_event_path(item->path, &append, &index)) {
                if (item->op == OpenAPI_patch_operation_add || item->op == OpenAPI_patch_operation_replace) {
                    evts_event_t *probe;

                    if (!item->value || !item->value->json) {
                        evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                                "Invalid patch item", "No value", "MANDATORY_IE_MISSING", item->path, NULL);
                        return OGS_ERROR;
                    }
                    {
                        OpenAPI_amf_event_t *parsed = OpenAPI_amf_event_parseFromJSON(item->value->json);

                        probe = parsed ? evts_event_new(parsed) : NULL;
                        OpenAPI_amf_event_free(parsed);
                    }
                    if (!probe) {
                        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Unsupported event type",
                                "The event is not supported by the AMF", "UNSUPPORTED_EVENT_TYPE");
                        return OGS_ERROR;
                    }
                    evts_event_free(probe);
                    if (item->op == OpenAPI_patch_operation_add) {
                        if (!append && index > simulated) {
                            evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                                    "Invalid patch item", "No such index", "MANDATORY_IE_INCORRECT", item->path, NULL);
                            return OGS_ERROR;
                        }
                        simulated++;
                    } else if (append || index >= simulated) {
                        evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                                "Invalid patch item", "No such index", "MANDATORY_IE_INCORRECT", item->path, NULL);
                        return OGS_ERROR;
                    }
                } else if (item->op == OpenAPI_patch_operation__remove) {
                    if (append || index >= simulated) {
                        evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                                "Invalid patch item", "No such index", "MANDATORY_IE_INCORRECT", item->path, NULL);
                        return OGS_ERROR;
                    }
                    simulated--;
                } else {
                    evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                            "Invalid patch item", "Not an add, replace or remove", "MANDATORY_IE_INCORRECT",
                            item->path, NULL);
                    return OGS_ERROR;
                }
            } else {
                evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "Modification not supported",
                        item->path, "UNSPECIFIED");
                return OGS_ERROR;
            }
            i++;
        }
        if (simulated < 1) {
            evts_invalid(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg, "Invalid patch",
                    "A subscription keeps at least one event", "MANDATORY_IE_INCORRECT", "/eventList", NULL);
            return OGS_ERROR;
        }
        (void)i;
    }

    OpenAPI_list_for_each(recvmsg->PatchItemList, node) {
        OpenAPI_patch_item_t *item = node->data;
        bool append;
        int index;

        if (!strcmp(item->path, "/options/expiry")) {
            ogs_time_t when;

            if (ogs_sbi_time_from_string(&when, item->value->json->valuestring) == true) {
                sub->expiry = when;
                if (!sub->subscription->options) {
                    sub->subscription->options = ogs_calloc(1, sizeof(*sub->subscription->options));
                    sub->subscription->options->trigger = sub->trigger;
                }
                ogs_free(sub->subscription->options->expiry);
                sub->subscription->options->expiry = ogs_strdup(item->value->json->valuestring);
            }
            continue;
        }

        evts_event_path(item->path, &append, &index);
        if (item->op == OpenAPI_patch_operation__remove || item->op == OpenAPI_patch_operation_replace) {
            evts_event_t *old = NULL;
            int i = 0;

            ogs_list_for_each(&sub->event_list, ev) {
                if (i++ == index) {
                    old = ev;
                    break;
                }
            }
            ogs_assert(old);
            if (item->op == OpenAPI_patch_operation__remove) {
                ogs_list_remove(&sub->event_list, old);
                evts_event_free(old);
            } else {
                OpenAPI_amf_event_t *parsed = OpenAPI_amf_event_parseFromJSON(item->value->json);
                evts_event_t *replacement = evts_event_new(parsed);

                OpenAPI_amf_event_free(parsed);
                ogs_assert(replacement);
                /* the event that replaces another is a new one: it is evaluated as such below */
                ogs_list_insert_prev(&sub->event_list, old, replacement);
                ogs_list_remove(&sub->event_list, old);
                evts_event_free(old);
            }
        } else {
            OpenAPI_amf_event_t *parsed = OpenAPI_amf_event_parseFromJSON(item->value->json);
            evts_event_t *added_event = evts_event_new(parsed);
            evts_event_t *before = NULL;
            int i = 0;

            OpenAPI_amf_event_free(parsed);
            ogs_assert(added_event);
            if (!append)
                ogs_list_for_each(&sub->event_list, ev)
                    if (i++ == index) {
                        before = ev;
                        break;
                    }
            if (before)
                ogs_list_insert_prev(&sub->event_list, before, added_event);
            else
                ogs_list_add(&sub->event_list, added_event);
        }
    }

    /* The events that the request added or replaced are evaluated as new ones: the reports of those with the
     * immediateFlag are in the response, the others follow it as notifications */
    immediate = OpenAPI_list_create();
    later = OpenAPI_list_create();
    ogs_list_for_each(&sub->event_list, ev)
        if (!ev->evaluated)
            evts_first_evaluation(sub, ev, immediate, later);

    memset(&updated, 0, sizeof(updated));
    updated.subscription = evts_subscription_view(sub);
    if (immediate->count)
        updated.report_list = immediate;
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.AmfUpdatedEventSubscription = &updated;
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_OK);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));

    OpenAPI_amf_event_subscription_free(updated.subscription);
    evts_report_list_free(immediate);
    evts_notify(sub, later);
    evts_report_list_free(later);
    if (evts_sub_alive(sub) && evts_sub_finished(sub))
        evts_sub_remove(sub);
    return OGS_OK;
}

int amf_namf_evts_handle_unsubscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    evts_sub_t *sub = NULL;
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);

    evts_purge();

    sub = evts_sub_find(recvmsg->h.resource.component[1]);
    if (!sub) {
        evts_send_problem(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Subscription not found",
                recvmsg->h.resource.component[1], "SUBSCRIPTION_NOT_FOUND");
        return OGS_ERROR;
    }
    evts_sub_remove(sub);

    memset(&sendmsg, 0, sizeof(sendmsg));
    response = ogs_sbi_build_response(&sendmsg, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    ogs_assert(response);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    return OGS_OK;
}
