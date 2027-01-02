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
#include <inttypes.h>

#include "namf-handler.h"
#include "mbsr-recur.h"
#include "namf-evts.h"
#include "namf-mbs-set.h"
#include "ngap-path.h"
#include "sbi-path.h"
#include "backup-guami.h"

static amf_context_t self;

int __amf_log_domain;
int __gmm_log_domain;

static OGS_POOL(amf_gnb_pool, amf_gnb_t);
static OGS_POOL(amf_ue_pool, amf_ue_t);
static OGS_POOL(ran_ue_pool, ran_ue_t);
static OGS_POOL(amf_sess_pool, amf_sess_t);

static OGS_POOL(amf_mbs_context_pool, amf_mbs_context_t);
static OGS_POOL(amf_mbs_multicast_gnb_context_pool, amf_mbs_multicast_gnb_context_t);

static OGS_POOL(m_tmsi_pool, amf_m_tmsi_t);

static int context_initialized = 0;

static int num_of_ran_ue = 0;
static int num_of_amf_sess = 0;

static void stats_add_ran_ue(void);
static void stats_remove_ran_ue(void);
static void stats_add_amf_session(void);
static void stats_remove_amf_session(void);
static bool amf_namf_comm_parse_guti(ogs_nas_5gs_guti_t *guti, char *ue_context_id);

/*
 * Keeps a copy of \p transfer (an MBS Session Setup, Modification or Release response or failure transfer IE) with the
 * identity of \p gnb, the NG-RAN node that sent it. The caller owns the item: it adds it to a list, which is emptied
 * with amf_mbs_n2_info_remove_all().
 */
amf_mbs_n2_info_t *amf_mbs_n2_info_create(amf_gnb_t *gnb,
        OpenAPI_ngap_ie_type_e ngap_ie_type, const uint8_t *transfer, size_t transfer_len)
{
    amf_mbs_n2_info_t *n2_info = NULL;

    ogs_assert(gnb);
    ogs_assert(transfer);

    n2_info = ogs_calloc(1, sizeof(*n2_info));
    if (!n2_info) {
        ogs_error("ogs_calloc() failed");
        return NULL;
    }

    n2_info->pkbuf = ogs_pkbuf_alloc(NULL, transfer_len);
    if (!n2_info->pkbuf) {
        ogs_error("ogs_pkbuf_alloc() failed");
        ogs_free(n2_info);
        return NULL;
    }
    ogs_pkbuf_put_data(n2_info->pkbuf, transfer, transfer_len);

    n2_info->ngap_ie_type = ngap_ie_type;
    n2_info->ran_plmn_id = gnb->plmn_id;
    memcpy(n2_info->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(n2_info->ran_gnb_id_buf));
    n2_info->ran_gnb_id_bit_length = gnb->gnb_id_bit_length;

    return n2_info;
}

/* The record of \p gnb, which is sent a request of the session; it is made once */
amf_mbs_gnb_t *amf_mbs_context_involve_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb)
{
    amf_mbs_gnb_t *involved = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(gnb);

    involved = amf_mbs_context_find_involved_gnb(amf_mbs_context, gnb);
    if (involved)
        return involved;

    involved = ogs_calloc(1, sizeof(*involved));
    ogs_assert(involved);
    ogs_list_init(&involved->request_list);
    involved->gnb_id = gnb->id;
    involved->ran_plmn_id = gnb->plmn_id;
    memcpy(involved->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(involved->ran_gnb_id_buf));
    involved->ran_gnb_id_bit_length = gnb->gnb_id_bit_length;
    ogs_list_add(&amf_mbs_context->involved_gnb_list, involved);

    return involved;
}

/* The record of \p gnb in the context, NULL if the gNB has not been sent a request of the session */
amf_mbs_gnb_t *amf_mbs_context_find_involved_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb)
{
    amf_mbs_gnb_t *involved = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(gnb);

    ogs_list_for_each(&amf_mbs_context->involved_gnb_list, involved) {
        if (involved->gnb_id == gnb->id)
            return involved;
    }

    return NULL;
}

/*
 * The earliest amf_mbs_gnb_t.reestablish_at of the context's records, 0 when none is set (amf.mbs.reestablish_after: one
 * timer of the context serves every NG-RAN, and is armed for this time).
 */
ogs_time_t amf_mbs_context_earliest_reestablish(amf_mbs_context_t *amf_mbs_context)
{
    amf_mbs_gnb_t *involved = NULL;
    ogs_time_t earliest = 0;

    ogs_assert(amf_mbs_context);

    ogs_list_for_each(&amf_mbs_context->involved_gnb_list, involved) {
        if (involved->reestablish_at && (!earliest || involved->reestablish_at < earliest))
            earliest = involved->reestablish_at;
    }

    return earliest;
}

void amf_mbs_gnb_add_request(amf_mbs_gnb_t *involved, amf_mbs_request_e type, uint32_t operation)
{
    static uint64_t last_order;
    amf_mbs_gnb_request_t *request = NULL;

    ogs_assert(involved);

    request = ogs_calloc(1, sizeof(*request));
    ogs_assert(request);
    request->type = type;
    request->operation = operation;
    request->order = ++last_order;
    ogs_list_add(&involved->request_list, request);
}

bool amf_mbs_gnb_take_answer(amf_mbs_gnb_t *involved, amf_mbs_request_e type, uint32_t *operation)
{
    amf_mbs_gnb_request_t *request = NULL;

    ogs_assert(involved);
    ogs_assert(operation);

    ogs_list_for_each(&involved->request_list, request) {
        if (request->type != type)
            continue;
        *operation = request->operation;
        ogs_list_remove(&involved->request_list, request);
        ogs_free(request);
        return true;
    }

    return false;
}

bool amf_mbs_gnb_answer_joins(const amf_mbs_gnb_t *involved, amf_mbs_request_e type)
{
    amf_mbs_gnb_request_t *request = NULL;

    ogs_assert(involved);

    ogs_list_for_each(&involved->request_list, request)
        if (request->type == type)
            return request->joins;

    return false;
}

bool amf_mbs_gnb_releases_areas(const amf_mbs_gnb_t *involved)
{
    amf_mbs_gnb_request_t *request = NULL;

    ogs_assert(involved);

    ogs_list_for_each(&involved->request_list, request)
        if (request->operation == AMF_MBS_OPERATION_RELEASE)
            return true;

    return false;
}

void amf_mbs_gnb_forget_requests(amf_mbs_gnb_t *involved)
{
    amf_mbs_gnb_request_t *request = NULL, *next = NULL;

    ogs_assert(involved);

    ogs_list_for_each_safe(&involved->request_list, next, request) {
        ogs_list_remove(&involved->request_list, request);
        ogs_free(request);
    }
}

bool amf_mbs_context_operation_is_complete(amf_mbs_context_t *amf_mbs_context, uint32_t operation)
{
    amf_mbs_gnb_t *involved = NULL;
    amf_mbs_gnb_request_t *request = NULL;

    ogs_assert(amf_mbs_context);

    ogs_list_for_each(&amf_mbs_context->involved_gnb_list, involved)
        ogs_list_for_each(&involved->request_list, request)
            if (request->operation == operation)
                return false;

    return true;
}

bool amf_mbs_context_release_answered(amf_mbs_context_t *amf_mbs_context, amf_mbs_gnb_t *involved, bool *first, bool *last)
{
    ogs_assert(amf_mbs_context);
    ogs_assert(involved);
    ogs_assert(first);
    ogs_assert(last);

    *first = *last = false;
    if (!amf_mbs_context->release_pending || !involved->release_sent)
        return false;

    involved->release_sent = false;
    amf_mbs_context->gnb_response_count++;
    *first = amf_mbs_context->gnb_response_count == 1;
    *last = amf_mbs_context->gnb_response_count >= amf_mbs_context->gnb_request_count;
    return true;
}

/*
 * Whether the gNB of the record \p involved holds the session: it did not fail its Setup, did not ask for the release
 * and was not released for leaving the service area.
 */
bool amf_mbs_gnb_holds_session(const amf_mbs_gnb_t *involved)
{
    ogs_assert(involved);

    return !involved->setup_failed && !involved->release_required && !involved->area_released;
}

/* Whether the record \p involved was made for a gNB with the Global RAN Node ID of \p gnb */
bool amf_mbs_gnb_has_ran_id(const amf_mbs_gnb_t *involved, const amf_gnb_t *gnb)
{
    ogs_assert(involved);
    ogs_assert(gnb);

    return involved->ran_gnb_id_bit_length == gnb->gnb_id_bit_length &&
        memcmp(&involved->ran_plmn_id, &gnb->plmn_id, sizeof(ogs_plmn_id_t)) == 0 &&
        memcmp(involved->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(gnb->gnb_id_buf)) == 0;
}

/*
 * The record of a gNB that was involved in the context, is not connected any more, and has the Global RAN Node ID of
 * \p gnb: the same gNB, connected anew. NULL if there is none.
 */
amf_mbs_gnb_t *amf_mbs_context_find_stale_involved_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb)
{
    amf_mbs_gnb_t *involved = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(gnb);

    ogs_list_for_each(&amf_mbs_context->involved_gnb_list, involved) {
        if (amf_gnb_find_by_id(involved->gnb_id))
            continue;
        if (amf_mbs_gnb_has_ran_id(involved, gnb))
            return involved;
    }

    return NULL;
}

/* Frees the items of \p items and empties it */
void amf_mbs_area_items_free(ogs_list_t *items)
{
    amf_mbs_area_item_t *item = NULL, *next = NULL;

    ogs_assert(items);

    ogs_list_for_each_safe(items, next, item) {
        ogs_list_remove(items, item);
        if (item->area)
            ogs_mbs_service_area_free(item->area);
        ogs_free(item);
    }
}

/*
 * Applies the service area of an update. An update that \p carries_area replaces the state of the context completely:
 * \p new_area (NULL when the request gave no cell or TAI) becomes the service area, and the session is a location
 * dependent one with the Area Session IDs of \p new_items when that list is not empty (the items move to the context,
 * the list is left empty), a location independent one otherwise. TS 29.518 V18.14.0 cl. 5.6.2.3: "updated MBS service area,
 * for a Local broadcast MBS session." and "updated list of Area Session ID and related MBS service area, for a Location
 * dependent broadcast MBS session." An update that carries no area changes none. \p undo takes the earlier values; the
 * caller ends with amf_mbs_context_undo_area() or amf_mbs_context_keep_area(). \p new_area is owned by the context from
 * here.
 */
void amf_mbs_context_apply_area(amf_mbs_context_t *amf_mbs_context, bool carries_area, ogs_mbs_service_area_t *new_area,
        ogs_list_t *new_items, amf_mbs_area_undo_t *undo)
{
    ogs_assert(amf_mbs_context);
    ogs_assert(undo);

    memset(undo, 0, sizeof(*undo));
    ogs_list_init(&undo->old_items);
    undo->applied = true;
    undo->old_location_dependent = amf_mbs_context->location_dependent;
    undo->old_area_session_id = amf_mbs_context->area_session_id;

    if (!carries_area) {
        ogs_assert(!new_area);
        return;
    }

    undo->old_area = amf_mbs_context->mbs_service_area;
    undo->replaced = true;
    amf_mbs_context->mbs_service_area = new_area;

    undo->old_items = amf_mbs_context->area_items;
    undo->items_replaced = true;
    ogs_list_init(&amf_mbs_context->area_items);
    if (new_items && !ogs_list_empty(new_items)) {
        amf_mbs_area_item_t *first = (amf_mbs_area_item_t *)ogs_list_first(new_items);

        amf_mbs_context->area_items = *new_items;
        ogs_list_init(new_items);
        amf_mbs_context->location_dependent = true;
        amf_mbs_context->area_session_id = first->area_session_id;
    } else {
        amf_mbs_context->location_dependent = false;
        amf_mbs_context->area_session_id = 0;
    }
}

/* Puts back what amf_mbs_context_apply_area() replaced, and frees what was applied */
void amf_mbs_context_undo_area(amf_mbs_context_t *amf_mbs_context, amf_mbs_area_undo_t *undo)
{
    ogs_assert(amf_mbs_context);
    ogs_assert(undo);

    if (!undo->applied)
        return;

    if (undo->replaced) {
        ogs_mbs_service_area_free(amf_mbs_context->mbs_service_area);
        amf_mbs_context->mbs_service_area = undo->old_area;
    }
    if (undo->items_replaced) {
        amf_mbs_area_items_free(&amf_mbs_context->area_items);
        amf_mbs_context->area_items = undo->old_items;
    }
    amf_mbs_context->location_dependent = undo->old_location_dependent;
    amf_mbs_context->area_session_id = undo->old_area_session_id;
    memset(undo, 0, sizeof(*undo));
}

/* The update stays: the area it replaced is freed */
void amf_mbs_context_keep_area(amf_mbs_area_undo_t *undo)
{
    ogs_assert(undo);

    if (undo->old_area)
        ogs_mbs_service_area_free(undo->old_area);
    if (undo->items_replaced)
        amf_mbs_area_items_free(&undo->old_items);
    memset(undo, 0, sizeof(*undo));
}

/*
 * Keeps a copy of \p container as the last N2 MBS SM container of the context (TS 23.527 V18.6.0 cl. 8.3.2.2 step 1),
 * replacing the one held. Returns false, and keeps the one held, when the copy cannot be made.
 */
bool amf_mbs_context_store_n2_container(amf_mbs_context_t *amf_mbs_context, const ogs_pkbuf_t *container)
{
    static uint64_t last_order;
    ogs_pkbuf_t *copy = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(container);

    copy = ogs_pkbuf_alloc(NULL, container->len);
    if (!copy) {
        ogs_error("ogs_pkbuf_alloc() failed");
        return false;
    }
    ogs_pkbuf_put_data(copy, container->data, container->len);

    if (amf_mbs_context->n2_mbs_sm_request)
        ogs_pkbuf_free(amf_mbs_context->n2_mbs_sm_request);
    amf_mbs_context->n2_mbs_sm_request = copy;
    amf_mbs_context->n2_mbs_sm_request_order = ++last_order;

    return true;
}

/*
 * Keeps the Associated Session ID of a ContextCreate (\p associated_session_id, an SSM or a string, TS 29.571 V18.12.0
 * cl. 5.9.4.21.1) as the octets of the NGAP Associated Session ID IE, replacing the value held. TS 38.413 V18.8.0 cl.
 * 9.3.1.262: "Coded as the AssociatedSessionId IE defined in TS 29.571 [35]. The gNB does not interpret the content of the
 * Associated Session ID IE." The only coding that TS 29.571 defines for the type is its JSON one, which is what the
 * octets hold (the same for both alternatives, so that equal values of two core networks give equal octets). NULL
 * \p associated_session_id clears the value. Returns false, and keeps the value held, when it cannot be coded.
 */
bool amf_mbs_context_set_associated_session_id(
        amf_mbs_context_t *amf_mbs_context, OpenAPI_associated_session_id_t *associated_session_id)
{
    cJSON *json = NULL;
    char *text = NULL;

    ogs_assert(amf_mbs_context);

    if (associated_session_id) {
        json = OpenAPI_associated_session_id_convertToJSON(associated_session_id);
        if (!json) {
            ogs_error("The Associated Session ID cannot be coded");
            return false;
        }
        text = cJSON_PrintUnformatted(json);
        cJSON_Delete(json);
        if (!text) {
            ogs_error("cJSON_PrintUnformatted() failed");
            return false;
        }
    }

    if (amf_mbs_context->associated_session_id)
        ogs_free(amf_mbs_context->associated_session_id);
    amf_mbs_context->associated_session_id = (uint8_t *)text;
    amf_mbs_context->associated_session_id_len = text ? strlen(text) : 0;

    return true;
}

/* \p n2_info must not be on a list */
void amf_mbs_n2_info_free(amf_mbs_n2_info_t *n2_info)
{
    ogs_assert(n2_info);

    if (n2_info->pkbuf)
        ogs_pkbuf_free(n2_info->pkbuf);
    ogs_free(n2_info);
}

void amf_mbs_n2_info_remove_all(ogs_list_t *n2_info_list)
{
    amf_mbs_n2_info_t *n2_info = NULL, *next = NULL;

    ogs_assert(n2_info_list);

    ogs_list_for_each_safe(n2_info_list, next, n2_info) {
        ogs_list_remove(n2_info_list, n2_info);
        amf_mbs_n2_info_free(n2_info);
    }
}

void amf_mbs_n2_info_split(ogs_list_t *n2_info_list, ogs_list_t *rest, int keep)
{
    amf_mbs_n2_info_t *n2_info = NULL, *next = NULL;
    int n = 0;

    ogs_assert(n2_info_list);
    ogs_assert(rest);

    ogs_list_for_each_safe(n2_info_list, next, n2_info) {
        if (n++ < keep)
            continue;
        ogs_list_remove(n2_info_list, n2_info);
        ogs_list_add(rest, n2_info);
    }
}

static void amf_mbs_context_remove_all(void);
static void amf_mbs_multicast_gnb_context_remove_all(void);
static void amf_mbs_comm_pending_remove_all(void);
static void amf_mbs_comm_transfer_remove_all(void);

void amf_context_init(void)
{
    ogs_assert(context_initialized == 0);

    /* Initialize AMF context */
    memset(&self, 0, sizeof(amf_context_t));

    ogs_log_install_domain(&__ogs_sctp_domain, "sctp", ogs_core()->log.level);
    ogs_log_install_domain(&__ogs_ngap_domain, "ngap", ogs_core()->log.level);
    ogs_log_install_domain(&__ogs_nas_domain, "nas", ogs_core()->log.level);
    ogs_log_install_domain(&__amf_log_domain, "amf", ogs_core()->log.level);
    ogs_log_install_domain(&__gmm_log_domain, "gmm", ogs_core()->log.level);

    ogs_list_init(&self.ngap_list);
    ogs_list_init(&self.ngap_list6);

    /* The MBSR authorization (amf.mbsr): no clause gives a value of these; the AMF tells the MBSR with the UE
     * Configuration Update procedure, allows an MBSR-UE that is not authorized as MBSR to be registered, gives it 5GMM
     * cause #11 (PLMN not allowed) when it does not, and waits 30 seconds for the NG-RAN node before it deregisters
     * the MBSR. */
    self.mbsr.update = AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE;
    self.mbsr.register_not_authorized = true;
    self.mbsr.reject_cause = OGS_5GMM_CAUSE_PLMN_NOT_ALLOWED;
    self.mbsr.deregistration_delay = 30;
    self.mbsr.additional_uli = true;

    /* Allocate TWICE the pool to check if maximum number of gNBs is reached */
    ogs_pool_init(&amf_gnb_pool, ogs_global_conf()->max.peer*2);
    ogs_pool_init(&amf_ue_pool, ogs_global_conf()->max.ue);
    ogs_pool_init(&ran_ue_pool, ogs_global_conf()->max.ue);
    ogs_pool_init(&amf_sess_pool, ogs_app()->pool.sess);
    /* Increase size of TMSI pool (#1827) */
    ogs_pool_init(&m_tmsi_pool, ogs_global_conf()->max.ue*2);
    ogs_pool_random_id_generate(&m_tmsi_pool);

    ogs_pool_init(&amf_mbs_context_pool, ogs_global_conf()->max.mbs.mbs_sessions);
    ogs_list_init(&self.amf_mbs_context_list);

    // There is one of these for each NG-RAN node that a multicast MBS session (and each of its areas) is activated at, so the pool
    // holds the configured maximum number of MBS sessions for each NG-RAN node the AMF serves, not one for all of them: with the
    // 800 groups of the requirement it holds the contexts of 800 sessions at every node.
    // Basis: 3GPP TS 22.261 V19.15.0, clause 6.13.2.
    ogs_pool_init(&amf_mbs_multicast_gnb_context_pool,
            ogs_global_conf()->max.mbs.mbs_sessions * ogs_global_conf()->max.peer);
    ogs_list_init(&self.amf_mbs_multicast_gnb_context_list);
    ogs_list_init(&self.amf_mbs_comm_pending_list);
    ogs_list_init(&self.amf_mbs_comm_transfer_list);

#if 0 /* For debugging : Verify whether there are duplicates of M_TMSI. */
    ogs_pool_assert_if_has_duplicate(&m_tmsi_pool);
#endif

    ogs_list_init(&self.gnb_list);
    ogs_list_init(&self.amf_ue_list);

    self.gnb_addr_hash = ogs_hash_make();
    ogs_assert(self.gnb_addr_hash);
    self.gnb_id_hash = ogs_hash_make();
    ogs_assert(self.gnb_id_hash);
    self.guti_ue_hash = ogs_hash_make();
    ogs_assert(self.guti_ue_hash);
    self.suci_hash = ogs_hash_make();
    ogs_assert(self.suci_hash);
    self.supi_hash = ogs_hash_make();
    ogs_assert(self.supi_hash);

    context_initialized = 1;
}

void amf_context_final(void)
{
    ogs_assert(context_initialized == 1);

    amf_mbs_set_final();
    amf_gnb_remove_all();
    amf_ue_remove_all();
    amf_evts_final();
    amf_mbs_context_remove_all();
    amf_mbs_multicast_gnb_context_remove_all();
    amf_mbs_comm_pending_remove_all();
    amf_mbs_comm_transfer_remove_all();
    amf_namf_mt_paging_retry_remove_all();

    ogs_assert(self.gnb_addr_hash);
    ogs_hash_destroy(self.gnb_addr_hash);
    ogs_assert(self.gnb_id_hash);
    ogs_hash_destroy(self.gnb_id_hash);

    ogs_assert(self.guti_ue_hash);
    ogs_hash_destroy(self.guti_ue_hash);
    ogs_assert(self.suci_hash);
    ogs_hash_destroy(self.suci_hash);
    ogs_assert(self.supi_hash);
    ogs_hash_destroy(self.supi_hash);

    ogs_pool_final(&m_tmsi_pool);
    ogs_pool_final(&amf_sess_pool);
    ogs_pool_final(&amf_ue_pool);
    ogs_pool_final(&ran_ue_pool);
    ogs_pool_final(&amf_gnb_pool);
    ogs_pool_final(&amf_mbs_context_pool);
    ogs_pool_final(&amf_mbs_multicast_gnb_context_pool);

    context_initialized = 0;
}

amf_context_t *amf_self(void)
{
    return &self;
}

static int amf_context_prepare(void)
{
    self.relative_capacity = 0xff;

    self.ngap_port = OGS_NGAP_SCTP_PORT;

    return OGS_OK;
}

static int amf_context_validation(void)
{
    ogs_nas_gprs_timer_t gprs_timer;

    if (ogs_list_first(&self.ngap_list) == NULL &&
        ogs_list_first(&self.ngap_list6) == NULL) {
        ogs_error("No amf.ngap.address in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.num_of_served_guami == 0) {
        ogs_error("No amf.guami in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.num_of_served_tai == 0) {
        ogs_error("No amf.tai in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.num_of_plmn_support == 0) {
        ogs_error("No amf.plmn_support in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.plmn_support[0].num_of_s_nssai == 0) {
        ogs_error("No amf.plmn_support.s_nssai in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.served_tai[0].list0.tai[0].num == 0 &&
        self.served_tai[0].list1.tai[0].num == 0 &&
        self.served_tai[0].list2.num == 0) {
        ogs_error("No amf.tai.plmn_id|tac in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.amf_name == NULL) {
        ogs_error("No amf.amf_name in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.num_of_integrity_order == 0) {
        ogs_error("No amf.security.integrity_order in '%s'",
                ogs_app()->file);
        return OGS_ERROR;
    }

    if (self.num_of_ciphering_order == 0) {
        ogs_error("No amf.security.ciphering_order in '%s'",
                ogs_app()->file);
        return OGS_ERROR;
    }
    if (ogs_nas_gprs_timer_from_sec(&gprs_timer, self.time.t3502.value) !=
        OGS_OK) {
        ogs_error("Not support GPRS Timer 2 [%d]", (int)self.time.t3502.value);
        return OGS_ERROR;
    }
    if (!self.time.t3512.value) {
        ogs_error("No amf.time.t3512.value in '%s'",
                ogs_app()->file);
        return OGS_ERROR;
    }
    if (ogs_nas_gprs_timer_3_from_sec(&gprs_timer, self.time.t3512.value) !=
        OGS_OK) {
        ogs_error("Not support GPRS Timer 3 [%d]", (int)self.time.t3512.value);
        return OGS_ERROR;
    }

    return OGS_OK;
}

/* The numbers of the list (or the one number) that the key of \p parent holds, each at most \p limit; OGS_ERROR for another value */
static int amf_parse_mbs_numbers(ogs_yaml_iter_t *parent, const char *key, unsigned long min, unsigned long limit,
        uint32_t *values, int max, int *num)
{
    ogs_yaml_iter_t array;

    ogs_yaml_iter_recurse(parent, &array);
    do {
        const char *v = NULL;
        char *end = NULL;
        unsigned long n = 0;

        if (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(&array))
                break;
        }
        v = ogs_yaml_iter_value(&array);
        if (v && *v && *v != '-')
            n = strtoul(v, &end, 0);
        if (!v || !*v || *v == '-' || *end || n < min || n > limit) {
            ogs_error("Invalid amf.mbs.paging_strategy %s `%s` in '%s': %lu to %lu", key, v ? v : "", ogs_app()->file, min, limit);
            return OGS_ERROR;
        }
        if (*num >= max) {
            ogs_error("amf.mbs.paging_strategy %s in '%s' has more than %d entries", key, ogs_app()->file, max);
            return OGS_ERROR;
        }
        values[(*num)++] = (uint32_t)n;
    } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

/* amf.mbsr.area_code: a list of Area Codes, each with its `code` and the `tai` list of the TAIs it is interpreted into (a
 * `plmn_id` with `mcc` and `mnc`, and the `tac` or a list of them) */
static int mbsr_parse_area_codes(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t list_iter;

    ogs_yaml_iter_recurse(parent, &list_iter);
    while (ogs_yaml_iter_next(&list_iter)) {
        ogs_yaml_iter_t area_iter;
        int n = self.mbsr.num_of_area_code, i;
        const char *code = NULL;

        if (n >= AMF_MAX_NUM_OF_MBSR_AREA_CODE) {
            ogs_error("Too many amf.mbsr.area_code in '%s': at most %d", ogs_app()->file, AMF_MAX_NUM_OF_MBSR_AREA_CODE);
            return OGS_ERROR;
        }
        memset(&self.mbsr.area_code[n], 0, sizeof(self.mbsr.area_code[n]));

        ogs_yaml_iter_recurse(&list_iter, &area_iter);
        while (ogs_yaml_iter_next(&area_iter)) {
            const char *key = ogs_yaml_iter_key(&area_iter);
            ogs_assert(key);
            if (!strcmp(key, "code")) {
                code = ogs_yaml_iter_value(&area_iter);
            } else if (!strcmp(key, "tai")) {
                ogs_yaml_iter_t tai_list;

                ogs_yaml_iter_recurse(&area_iter, &tai_list);
                while (ogs_yaml_iter_next(&tai_list)) {
                    ogs_yaml_iter_t tai_iter;
                    const char *mcc = NULL, *mnc = NULL;
                    unsigned long tacs[AMF_MAX_NUM_OF_MBSR_AREA_TAI];
                    int num_of_tac = 0;

                    ogs_yaml_iter_recurse(&tai_list, &tai_iter);
                    while (ogs_yaml_iter_next(&tai_iter)) {
                        const char *tai_key = ogs_yaml_iter_key(&tai_iter);
                        ogs_assert(tai_key);
                        if (!strcmp(tai_key, "plmn_id")) {
                            ogs_yaml_iter_t plmn_iter;

                            ogs_yaml_iter_recurse(&tai_iter, &plmn_iter);
                            while (ogs_yaml_iter_next(&plmn_iter)) {
                                const char *plmn_key = ogs_yaml_iter_key(&plmn_iter);
                                ogs_assert(plmn_key);
                                if (!strcmp(plmn_key, "mcc"))
                                    mcc = ogs_yaml_iter_value(&plmn_iter);
                                else if (!strcmp(plmn_key, "mnc"))
                                    mnc = ogs_yaml_iter_value(&plmn_iter);
                            }
                        } else if (!strcmp(tai_key, "tac")) {
                            ogs_yaml_iter_t tac_iter;

                            ogs_yaml_iter_recurse(&tai_iter, &tac_iter);
                            do {
                                const char *v;
                                char *end = NULL;

                                if (ogs_yaml_iter_type(&tac_iter) == YAML_SEQUENCE_NODE &&
                                        !ogs_yaml_iter_next(&tac_iter))
                                    break;
                                v = ogs_yaml_iter_value(&tac_iter);
                                if (!v || !*v || num_of_tac >= AMF_MAX_NUM_OF_MBSR_AREA_TAI) {
                                    ogs_error("Invalid amf.mbsr.area_code tac in '%s'", ogs_app()->file);
                                    return OGS_ERROR;
                                }
                                tacs[num_of_tac] = strtoul(v, &end, 10);
                                if (*end || tacs[num_of_tac] > 0xffffff) {
                                    ogs_error("Invalid amf.mbsr.area_code tac `%s` in '%s': a number up to 16777215", v,
                                            ogs_app()->file);
                                    return OGS_ERROR;
                                }
                                num_of_tac++;
                            } while (ogs_yaml_iter_type(&tac_iter) == YAML_SEQUENCE_NODE);
                        }
                    }
                    if (!mcc || !mnc || !num_of_tac) {
                        ogs_error("amf.mbsr.area_code `tai` of '%s' needs `plmn_id` (`mcc`, `mnc`) and `tac`",
                                ogs_app()->file);
                        return OGS_ERROR;
                    }
                    for (i = 0; i < num_of_tac; i++) {
                        ogs_5gs_tai_t *tai;

                        if (self.mbsr.area_code[n].num_of_tai >= AMF_MAX_NUM_OF_MBSR_AREA_TAI) {
                            ogs_error("Too many TAIs in an amf.mbsr.area_code in '%s': at most %d", ogs_app()->file,
                                    AMF_MAX_NUM_OF_MBSR_AREA_TAI);
                            return OGS_ERROR;
                        }
                        tai = &self.mbsr.area_code[n].tai[self.mbsr.area_code[n].num_of_tai++];
                        ogs_plmn_id_build(&tai->plmn_id, atoi(mcc), atoi(mnc), (uint8_t)strlen(mnc));
                        tai->tac.v = (uint32_t)tacs[i];
                    }
                }
            } else
                ogs_warn("unknown key `%s`", key);
        }

        if (!code || !*code || strlen(code) > AMF_MAX_LEN_OF_MBSR_AREA_CODE || !self.mbsr.area_code[n].num_of_tai) {
            ogs_error("amf.mbsr.area_code of '%s' needs a `code` of at most %d characters and a `tai` list",
                    ogs_app()->file, AMF_MAX_LEN_OF_MBSR_AREA_CODE);
            return OGS_ERROR;
        }
        for (i = 0; i < n; i++) {
            if (!strcmp(self.mbsr.area_code[i].code, code)) {
                ogs_error("amf.mbsr.area_code `%s` of '%s' is given twice", code, ogs_app()->file);
                return OGS_ERROR;
            }
        }
        snprintf(self.mbsr.area_code[n].code, sizeof(self.mbsr.area_code[n].code), "%s", code);
        self.mbsr.num_of_area_code++;
    }
    return OGS_OK;
}

int amf_context_parse_config(void)
{
    int rv;
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
    int idx = 0;

    document = ogs_app()->document;
    ogs_assert(document);

    rv = amf_context_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if ((!strcmp(root_key, "amf")) &&
            (idx++ == ogs_app()->config_section_id)) {
            ogs_yaml_iter_t amf_iter;
            ogs_yaml_iter_recurse(&root_iter, &amf_iter);
            while (ogs_yaml_iter_next(&amf_iter)) {
                const char *amf_key = ogs_yaml_iter_key(&amf_iter);
                ogs_assert(amf_key);
                if (!strcmp(amf_key, "relative_capacity")) {
                    const char *v = ogs_yaml_iter_value(&amf_iter);
                    if (v) self.relative_capacity = atoi(v);
                } else if (!strcmp(amf_key, "mbs")) {
                    ogs_yaml_iter_t mbs_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &mbs_iter);
                    while (ogs_yaml_iter_next(&mbs_iter)) {
                        const char *mbs_key = ogs_yaml_iter_key(&mbs_iter);
                        ogs_assert(mbs_key);
                        if (!strcmp(mbs_key, "report_required_release"))
                            self.mbs_report_required_release = ogs_yaml_iter_bool(&mbs_iter);
                        else if (!strcmp(mbs_key, "report_ng_ran_failure"))
                            self.mbs_report_ng_ran_failure = ogs_yaml_iter_bool(&mbs_iter);
                        else if (!strcmp(mbs_key, "n2_failure_list_in_response"))
                            self.mbs_n2_failure_list_in_response = ogs_yaml_iter_bool(&mbs_iter);
                        else if (!strcmp(mbs_key, "gnb_ids_without_mbs")) {
                            ogs_yaml_iter_t id_array;

                            ogs_yaml_iter_recurse(&mbs_iter, &id_array);
                            do {
                                const char *v = NULL;
                                char *end = NULL;
                                unsigned long id;

                                if (ogs_yaml_iter_type(&id_array) == YAML_SEQUENCE_NODE) {
                                    if (!ogs_yaml_iter_next(&id_array))
                                        break;
                                }
                                v = ogs_yaml_iter_value(&id_array);
                                id = (v && *v && *v != '-') ? strtoul(v, &end, 0) : 0;
                                if (!v || !*v || *v == '-' || *end || id > UINT32_MAX) {
                                    ogs_error("Invalid amf.mbs.gnb_ids_without_mbs entry `%s` in '%s': a gNB ID",
                                            v ? v : "", ogs_app()->file);
                                    return OGS_ERROR;
                                }
                                if (self.mbs_num_of_gnb_without_mbs >= AMF_MAX_NUM_OF_GNB_WITHOUT_MBS) {
                                    ogs_error("amf.mbs.gnb_ids_without_mbs in '%s' has more than %d entries",
                                            ogs_app()->file, AMF_MAX_NUM_OF_GNB_WITHOUT_MBS);
                                    return OGS_ERROR;
                                }
                                self.mbs_gnb_id_without_mbs[self.mbs_num_of_gnb_without_mbs++] = (uint32_t)id;
                            } while (ogs_yaml_iter_type(&id_array) == YAML_SEQUENCE_NODE);
                        } else if (!strcmp(mbs_key, "paging_strategy")) {
                            ogs_yaml_iter_t strategy_array;

                            ogs_yaml_iter_recurse(&mbs_iter, &strategy_array);
                            do {
                                ogs_yaml_iter_t strategy_iter;
                                struct amf_mbs_paging_strategy_s *strategy = NULL;
                                uint32_t numbers[AMF_MAX_NUM_OF_MBS_PAGING_MATCH];
                                int num, i;

                                OGS_YAML_ARRAY_NEXT(&strategy_array, &strategy_iter);
                                if (self.mbs_num_of_paging_strategy >= AMF_MAX_NUM_OF_MBS_PAGING_STRATEGY) {
                                    ogs_error("amf.mbs.paging_strategy in '%s' has more than %d entries",
                                            ogs_app()->file, AMF_MAX_NUM_OF_MBS_PAGING_STRATEGY);
                                    return OGS_ERROR;
                                }
                                strategy = &self.mbs_paging_strategy[self.mbs_num_of_paging_strategy++];
                                memset(strategy, 0, sizeof(*strategy));

                                while (ogs_yaml_iter_next(&strategy_iter)) {
                                    const char *strategy_key = ogs_yaml_iter_key(&strategy_iter);
                                    const char *v = NULL;
                                    char *end = NULL;
                                    unsigned long n;

                                    ogs_assert(strategy_key);
                                    num = 0;
                                    if (!strcmp(strategy_key, "five_qi")) {
                                        if (amf_parse_mbs_numbers(&strategy_iter, strategy_key, 0, 255, numbers,
                                                    AMF_MAX_NUM_OF_MBS_PAGING_MATCH, &num) != OGS_OK)
                                            return OGS_ERROR;
                                        for (i = 0; i < num; i++)
                                            strategy->five_qi[i] = numbers[i];
                                        strategy->num_of_five_qi = num;
                                    } else if (!strcmp(strategy_key, "arp_priority_level")) {
                                        if (amf_parse_mbs_numbers(&strategy_iter, strategy_key, 1, 15, numbers,
                                                    AMF_MAX_NUM_OF_MBS_PAGING_MATCH, &num) != OGS_OK)
                                            return OGS_ERROR;
                                        for (i = 0; i < num; i++)
                                            strategy->arp_priority_level[i] = numbers[i];
                                        strategy->num_of_arp_priority_level = num;
                                    } else if (!strcmp(strategy_key, "retransmissions") ||
                                            !strcmp(strategy_key, "interval") || !strcmp(strategy_key, "paging_priority")) {
                                        unsigned long min = !strcmp(strategy_key, "paging_priority") ? 1 : 0;
                                        unsigned long limit = !strcmp(strategy_key, "paging_priority") ? 8 :
                                                !strcmp(strategy_key, "interval") ? 3600 : 16;

                                        v = ogs_yaml_iter_value(&strategy_iter);
                                        n = (v && *v && *v != '-') ? strtoul(v, &end, 0) : 0;
                                        if (!v || !*v || *v == '-' || *end || n < min || n > limit) {
                                            ogs_error("Invalid amf.mbs.paging_strategy %s `%s` in '%s': %lu to %lu",
                                                    strategy_key, v ? v : "", ogs_app()->file, min, limit);
                                            return OGS_ERROR;
                                        }
                                        if (!strcmp(strategy_key, "retransmissions"))
                                            strategy->retransmissions = (uint32_t)n;
                                        else if (!strcmp(strategy_key, "interval"))
                                            strategy->interval = (uint32_t)n;
                                        else
                                            strategy->paging_priority = (uint8_t)n;
                                    } else
                                        ogs_warn("unknown key `%s`", strategy_key);
                                }
                                if (strategy->retransmissions && !strategy->interval) {
                                    ogs_error("amf.mbs.paging_strategy in '%s': retransmissions need an interval", ogs_app()->file);
                                    return OGS_ERROR;
                                }
                            } while (ogs_yaml_iter_type(&strategy_array) == YAML_SEQUENCE_NODE);
                        } else if (!strcmp(mbs_key, "restoration")) {
                            const char *v = ogs_yaml_iter_value(&mbs_iter);

                            if (v && !strcmp(v, "amf"))
                                self.mbs_restoration = AMF_MBS_RESTORATION_BY_AMF;
                            else if (v && !strcmp(v, "mb-smf"))
                                self.mbs_restoration = AMF_MBS_RESTORATION_BY_MBSMF;
                            else {
                                ogs_error("Invalid amf.mbs.restoration `%s` in '%s': `amf` or `mb-smf`",
                                        v ? v : "", ogs_app()->file);
                                return OGS_ERROR;
                            }
                        } else if (!strcmp(mbs_key, "reestablish_after")) {
                            const char *v = ogs_yaml_iter_value(&mbs_iter);
                            char *end = NULL;
                            unsigned long seconds = (v && *v && *v != '-') ? strtoul(v, &end, 10) : 0;

                            if (!v || !*v || *v == '-' || *end || seconds > UINT32_MAX) {
                                ogs_error("Invalid amf.mbs.reestablish_after `%s` in '%s': a number of seconds",
                                        v ? v : "", ogs_app()->file);
                                return OGS_ERROR;
                            }
                            self.mbs_reestablish = true;
                            self.mbs_reestablish_after = (uint32_t)seconds;
                        } else
                            ogs_warn("unknown key `%s`", mbs_key);
                    }
                } else if (!strcmp(amf_key, "reroute")) {
                    ogs_yaml_iter_t reroute_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &reroute_iter);
                    while (ogs_yaml_iter_next(&reroute_iter)) {
                        const char *reroute_key = ogs_yaml_iter_key(&reroute_iter);
                        ogs_assert(reroute_key);
                        if (!strcmp(reroute_key, "accept"))
                            self.reroute.accept = ogs_yaml_iter_bool(&reroute_iter);
                        else if (!strcmp(reroute_key, "nssf"))
                            self.reroute.nssf = ogs_yaml_iter_bool(&reroute_iter);
                        else
                            ogs_warn("unknown key `%s`", reroute_key);
                    }
                } else if (!strcmp(amf_key, "mbsr")) {
                    ogs_yaml_iter_t mbsr_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &mbsr_iter);
                    while (ogs_yaml_iter_next(&mbsr_iter)) {
                        const char *mbsr_key = ogs_yaml_iter_key(&mbsr_iter);
                        /* area_code is a list, the other keys have a value */
                        const char *v = ogs_yaml_iter_has_value(&mbsr_iter) ? ogs_yaml_iter_value(&mbsr_iter) : NULL;
                        ogs_assert(mbsr_key);
                        if (!strcmp(mbsr_key, "supported")) {
                            self.mbsr.supported = ogs_yaml_iter_bool(&mbsr_iter);
                        } else if (!strcmp(mbsr_key, "update")) {
                            if (v && !strcmp(v, "configuration_update"))
                                self.mbsr.update = AMF_MBSR_UPDATE_BY_CONFIGURATION_UPDATE;
                            else if (v && !strcmp(v, "deregistration"))
                                self.mbsr.update = AMF_MBSR_UPDATE_BY_DEREGISTRATION;
                            else {
                                ogs_error("Invalid amf.mbsr.update `%s` in '%s': `configuration_update` or "
                                        "`deregistration`", v ? v : "", ogs_app()->file);
                                return OGS_ERROR;
                            }
                        } else if (!strcmp(mbsr_key, "register_not_authorized")) {
                            self.mbsr.register_not_authorized = ogs_yaml_iter_bool(&mbsr_iter);
                        } else if (!strcmp(mbsr_key, "reject_cause")) {
                            if (v) self.mbsr.reject_cause = atoi(v);
                        } else if (!strcmp(mbsr_key, "deregistration_delay")) {
                            char *end = NULL;
                            unsigned long seconds = (v && *v && *v != '-') ? strtoul(v, &end, 10) : 0;

                            if (!v || !*v || *v == '-' || *end || seconds > 86400) {
                                ogs_error("Invalid amf.mbsr.deregistration_delay `%s` in '%s': a number of seconds, "
                                        "at most 86400", v ? v : "", ogs_app()->file);
                                return OGS_ERROR;
                            }
                            self.mbsr.deregistration_delay = (int)seconds;
                        } else if (!strcmp(mbsr_key, "area_code")) {
                            if (mbsr_parse_area_codes(&mbsr_iter) != OGS_OK)
                                return OGS_ERROR;
                        } else if (!strcmp(mbsr_key, "additional_uli")) {
                            self.mbsr.additional_uli = ogs_yaml_iter_bool(&mbsr_iter);
                        } else if (!strcmp(mbsr_key, "oam_dnn")) {
                            if (!v || !*v || strlen(v) > OGS_MAX_DNN_LEN) {
                                ogs_error("Invalid amf.mbsr.oam_dnn `%s` in '%s': a DNN of at most %d characters",
                                        v ? v : "", ogs_app()->file, OGS_MAX_DNN_LEN);
                                return OGS_ERROR;
                            }
                            ogs_cpystrn(self.mbsr.oam_dnn, v, sizeof(self.mbsr.oam_dnn));
                        } else
                            ogs_warn("unknown key `%s`", mbsr_key);
                    }
                } else if (!strcmp(amf_key, "ngap")) {
                    ogs_yaml_iter_t ngap_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &ngap_iter);
                    while (ogs_yaml_iter_next(&ngap_iter)) {
                        const char *ngap_key = ogs_yaml_iter_key(&ngap_iter);
                        ogs_assert(ngap_key);
                        if (!strcmp(ngap_key, "server")) {
                            ogs_yaml_iter_t server_iter, server_array;
                            ogs_yaml_iter_recurse(&ngap_iter, &server_array);
                            do {
                                int family = AF_UNSPEC;
                                int i, num = 0;
                                const char *hostname[OGS_MAX_NUM_OF_HOSTNAME];
                                uint16_t port = self.ngap_port;
                                const char *dev = NULL;
                                ogs_sockaddr_t *addr = NULL;

                                ogs_sockopt_t option;
                                bool is_option = false;

                                if (ogs_yaml_iter_type(&server_array) ==
                                        YAML_MAPPING_NODE) {
                                    memcpy(&server_iter, &server_array,
                                            sizeof(ogs_yaml_iter_t));
                                } else if (ogs_yaml_iter_type(&server_array) ==
                                    YAML_SEQUENCE_NODE) {
                                    if (!ogs_yaml_iter_next(&server_array))
                                        break;
                                    ogs_yaml_iter_recurse(
                                            &server_array, &server_iter);
                                } else if (ogs_yaml_iter_type(&server_array) ==
                                    YAML_SCALAR_NODE) {
                                    break;
                                } else
                                    ogs_assert_if_reached();

                                while (ogs_yaml_iter_next(&server_iter)) {
                                    const char *server_key =
                                        ogs_yaml_iter_key(&server_iter);
                                    ogs_assert(server_key);
                                    if (!strcmp(server_key, "family")) {
                                        const char *v =
                                            ogs_yaml_iter_value(&server_iter);
                                        if (v) family = atoi(v);
                                        if (family != AF_UNSPEC &&
                                            family != AF_INET &&
                                            family != AF_INET6) {
                                            ogs_warn("Ignore family(%d) : "
                                                "AF_UNSPEC(%d), "
                                                "AF_INET(%d), AF_INET6(%d) ",
                                                family,
                                                AF_UNSPEC, AF_INET, AF_INET6);
                                            family = AF_UNSPEC;
                                        }
                                    } else if (!strcmp(server_key, "address")) {
                                        ogs_yaml_iter_t hostname_iter;
                                        ogs_yaml_iter_recurse(
                                                &server_iter, &hostname_iter);
                                        ogs_assert(ogs_yaml_iter_type(
                                                    &hostname_iter) !=
                                                YAML_MAPPING_NODE);

                                        do {
                                            if (ogs_yaml_iter_type(
                                                        &hostname_iter) ==
                                                    YAML_SEQUENCE_NODE) {
                                                if (!ogs_yaml_iter_next(
                                                            &hostname_iter))
                                                    break;
                                            }

                                            ogs_assert(num <
                                                    OGS_MAX_NUM_OF_HOSTNAME);
                                            hostname[num++] =
                                                ogs_yaml_iter_value(
                                                        &hostname_iter);
                                        } while (
                                            ogs_yaml_iter_type(
                                                &hostname_iter) ==
                                            YAML_SEQUENCE_NODE);
                                    } else if (!strcmp(server_key, "port")) {
                                        const char *v =
                                            ogs_yaml_iter_value(&server_iter);
                                        if (v) port = atoi(v);
                                    } else if (!strcmp(server_key, "dev")) {
                                        dev = ogs_yaml_iter_value(&server_iter);
                                    } else if (!strcmp(server_key, "option")) {
                                        rv = ogs_app_parse_sockopt_config(
                                                &server_iter, &option);
                                        if (rv != OGS_OK) {
                                            ogs_error("ogs_app_parse_socket_"
                                                    "config() failed");
                                            return rv;
                                        }
                                        is_option = true;
                                    } else
                                        ogs_warn("unknown key `%s`",
                                                server_key);
                                }

                                addr = NULL;
                                for (i = 0; i < num; i++) {
                                    rv = ogs_addaddrinfo(&addr,
                                            family, hostname[i], port, 0);
                                    ogs_assert(rv == OGS_OK);
                                }

                                if (addr) {
                                    if (ogs_global_conf()->parameter.
                                            no_ipv4 == 0)
                                        ogs_socknode_add(
                                            &self.ngap_list, AF_INET, addr,
                                            is_option ? &option : NULL);
                                    if (ogs_global_conf()->parameter.
                                            no_ipv6 == 0)
                                        ogs_socknode_add(
                                            &self.ngap_list6, AF_INET6, addr,
                                            is_option ? &option : NULL);
                                    ogs_freeaddrinfo(addr);
                                }

                                if (dev) {
                                    rv = ogs_socknode_probe(
                                            ogs_global_conf()->parameter.
                                            no_ipv4 ?
                                                NULL : &self.ngap_list,
                                            ogs_global_conf()->parameter.
                                            no_ipv6 ?
                                                NULL : &self.ngap_list6,
                                            dev, port,
                                            is_option ? &option : NULL);
                                    ogs_assert(rv == OGS_OK);
                                }

                            } while (ogs_yaml_iter_type(&server_array) ==
                                    YAML_SEQUENCE_NODE);
                        } else
                            ogs_warn("unknown key `%s`", ngap_key);
                    }
                } else if (!strcmp(amf_key, "backup_guami")) {
                    rv = amf_backup_guami_parse_config(&amf_iter);
                    if (rv != OGS_OK) return rv;
                } else if (!strcmp(amf_key, "guami")) {
                    ogs_yaml_iter_t guami_array, guami_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &guami_array);
                    do {
                        const char *mcc = NULL, *mnc = NULL;
                        const char *region = NULL, *set = NULL;
                        const char *pointer = NULL;

                        if (ogs_yaml_iter_type(&guami_array) ==
                                YAML_MAPPING_NODE) {
                            memcpy(&guami_iter, &guami_array,
                                    sizeof(ogs_yaml_iter_t));
                        } else if (ogs_yaml_iter_type(&guami_array) ==
                            YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&guami_array))
                                break;
                            ogs_yaml_iter_recurse(&guami_array,
                                    &guami_iter);
                        } else if (ogs_yaml_iter_type(&guami_array) ==
                            YAML_SCALAR_NODE) {
                            break;
                        } else
                            ogs_assert_if_reached();

                        ogs_assert(self.num_of_served_guami <
                                OGS_MAX_NUM_OF_SERVED_GUAMI);

                        while (ogs_yaml_iter_next(&guami_iter)) {
                            const char *guami_key =
                                ogs_yaml_iter_key(&guami_iter);
                            ogs_assert(guami_key);
                            if (!strcmp(guami_key, "plmn_id")) {
                                ogs_yaml_iter_t plmn_id_iter;

                                ogs_yaml_iter_recurse(&guami_iter,
                                        &plmn_id_iter);
                                while (ogs_yaml_iter_next(&plmn_id_iter)) {
                                    const char *plmn_id_key =
                                        ogs_yaml_iter_key(&plmn_id_iter);
                                    ogs_assert(plmn_id_key);
                                    if (!strcmp(plmn_id_key, "mcc")) {
                                        mcc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    } else if (!strcmp(plmn_id_key, "mnc")) {
                                        mnc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    }
                                }

                                if (mcc && mnc) {
                                    ogs_plmn_id_build(
                                        &self.served_guami[
                                            self.num_of_served_guami].
                                                plmn_id,
                                        atoi(mcc), atoi(mnc), strlen(mnc));
                                }
                            } else if (!strcmp(guami_key, "amf_id")) {
                                ogs_yaml_iter_t amf_id_iter;

                                ogs_yaml_iter_recurse(&guami_iter,
                                        &amf_id_iter);
                                while (ogs_yaml_iter_next(&amf_id_iter)) {
                                    const char *amf_id_key =
                                        ogs_yaml_iter_key(&amf_id_iter);
                                    ogs_assert(amf_id_key);
                                    if (!strcmp(amf_id_key, "region")) {
                                        region = ogs_yaml_iter_value(
                                                &amf_id_iter);
                                    } else if (!strcmp(amf_id_key, "set")) {
                                        set = ogs_yaml_iter_value(
                                                &amf_id_iter);
                                    } else if (!strcmp(amf_id_key, "pointer")) {
                                        pointer = ogs_yaml_iter_value(
                                                &amf_id_iter);
                                    }
                                }

                                if (region && set) {
                                    ogs_amf_id_build(
                                        &self.served_guami[
                                            self.num_of_served_guami].
                                                amf_id,
                                        atoi(region), atoi(set),
                                        pointer ? atoi(pointer) : 0);
                                }
                            } else
                                ogs_warn("unknown key `%s`", guami_key);
                        }

                        if (mnc && mcc && region && set) {
                            self.num_of_served_guami++;
                        } else {
                            ogs_warn("Ignore guami : "
                                    "mcc(%s), mnc(%s), region(%s), set(%s)",
                                    mcc, mnc, region, set);
                        }
                    } while (ogs_yaml_iter_type(&guami_array) ==
                            YAML_SEQUENCE_NODE);
                } else if (!strcmp(amf_key, "tai")) {
                    int num_of_list0 = 0;
                    int num_of_list1 = 0;
                    ogs_5gs_tai0_list_t *list0 = NULL;
                    ogs_5gs_tai1_list_t *list1 = NULL;
                    ogs_5gs_tai2_list_t *list2 = NULL;

                    ogs_assert(self.num_of_served_tai <
                            OGS_MAX_NUM_OF_SUPPORTED_TA);
                    list0 = &self.served_tai[self.num_of_served_tai].list0;
                    list1 = &self.served_tai[self.num_of_served_tai].list1;
                    list2 = &self.served_tai[self.num_of_served_tai].list2;

                    ogs_yaml_iter_t tai_array, tai_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &tai_array);
                    do {
                        const char *mcc = NULL, *mnc = NULL;
                        int num_of_tac = 0;
                        ogs_uint24_t start[OGS_MAX_NUM_OF_TAI];
                        ogs_uint24_t end[OGS_MAX_NUM_OF_TAI];

                        if (ogs_yaml_iter_type(&tai_array) ==
                                YAML_MAPPING_NODE) {
                            memcpy(&tai_iter, &tai_array,
                                    sizeof(ogs_yaml_iter_t));
                        } else if (ogs_yaml_iter_type(&tai_array) ==
                            YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&tai_array))
                                break;
                            ogs_yaml_iter_recurse(&tai_array,
                                    &tai_iter);
                        } else if (ogs_yaml_iter_type(&tai_array) ==
                                YAML_SCALAR_NODE) {
                            break;
                        } else
                            ogs_assert_if_reached();

                        while (ogs_yaml_iter_next(&tai_iter)) {
                            const char *tai_key = ogs_yaml_iter_key(&tai_iter);
                            ogs_assert(tai_key);
                            if (!strcmp(tai_key, "plmn_id")) {
                                ogs_yaml_iter_t plmn_id_iter;

                                ogs_yaml_iter_recurse(&tai_iter, &plmn_id_iter);
                                while (ogs_yaml_iter_next(&plmn_id_iter)) {
                                    const char *plmn_id_key =
                                        ogs_yaml_iter_key(&plmn_id_iter);
                                    ogs_assert(plmn_id_key);
                                    if (!strcmp(plmn_id_key, "mcc")) {
                                        mcc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    } else if (!strcmp(plmn_id_key, "mnc")) {
                                        mnc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    }
                                }
                            } else if (!strcmp(tai_key, "tac")) {
                                ogs_yaml_iter_t tac_iter;
                                ogs_yaml_iter_recurse(&tai_iter, &tac_iter);
                                ogs_assert(ogs_yaml_iter_type(&tac_iter) !=
                                            YAML_MAPPING_NODE);
                                do {
                                    char *v = NULL;
                                    char *low = NULL, *high = NULL;

                                    if (ogs_yaml_iter_type(&tac_iter) ==
                                            YAML_SEQUENCE_NODE) {
                                        if (!ogs_yaml_iter_next(&tac_iter))
                                            break;
                                    }

                                    v = (char *)ogs_yaml_iter_value(
                                                &tac_iter);
                                    if (v) {
                                        low = strsep(&v, "-");
                                        if (low && strlen(low) == 0)
                                            low = NULL;

                                        high = v;
                                        if (high && strlen(high) == 0)
                                            high = NULL;

                                        if (low) {
                                            ogs_assert(num_of_tac <
                                                OGS_MAX_NUM_OF_TAI);
                                            start[num_of_tac].v = atoi(low);
                                            if (high) {
                                                end[num_of_tac].v = atoi(high);
                                                if (end[num_of_tac].v <
                                                    start[num_of_tac].v)
                                                    ogs_error(
                                                        "Invalid TAI range: "
                                                        "LOW:%s,HIGH:%s",
                                                            low, high);
                                                else if (
                                                    (end[num_of_tac].v-
                                                    start[num_of_tac].v+1) >
                                                        OGS_MAX_NUM_OF_TAI)
                                                    ogs_error(
                                                        "Overflow TAI range: "
                                                        "LOW:%s,HIGH:%s",
                                                            low, high);
                                                else
                                                    num_of_tac++;
                                            } else {
                                                end[num_of_tac].v =
                                                    start[num_of_tac].v;
                                                num_of_tac++;
                                            }
                                        }
                                    }
                                } while (
                                    ogs_yaml_iter_type(&tac_iter) ==
                                        YAML_SEQUENCE_NODE);
                            } else
                                ogs_warn("unknown key `%s`", tai_key);
                        }

                        if (mcc && mnc && num_of_tac) {
                            if (num_of_tac == 1 && start[0].v == end[0].v) {
                                ogs_assert(list2->num < OGS_MAX_NUM_OF_TAI);

                                list2->type = OGS_TAI2_TYPE;

                                ogs_plmn_id_build(
                                    &list2->tai[list2->num].plmn_id,
                                    atoi(mcc), atoi(mnc), strlen(mnc));
                                list2->tai[list2->num].tac.v = start[0].v;

                                list2->num++;

                            } else {
                                int tac, count = 0;
                                for (tac = 0; tac < num_of_tac; tac++) {
                                    ogs_assert(end[tac].v >= start[tac].v);
                                    if (start[tac].v == end[tac].v) {
                                        ogs_assert(num_of_list0 <
                                                OGS_MAX_NUM_OF_TAI);

                                        list0->tai[num_of_list0].type =
                                            OGS_TAI0_TYPE;

                                        ogs_plmn_id_build(
                                            &list0->tai[num_of_list0].plmn_id,
                                            atoi(mcc), atoi(mnc), strlen(mnc));
                                        list0->tai[num_of_list0].
                                            tac[count].v = start[tac].v;

                                        list0->tai[num_of_list0].num =
                                            ++count;

                                    } else if (start[tac].v < end[tac].v) {
                                        ogs_assert(num_of_list1 <
                                                OGS_MAX_NUM_OF_TAI);

                                        list1->tai[num_of_list1].type =
                                            OGS_TAI1_TYPE;

                                        ogs_plmn_id_build(
                                            &list1->tai[num_of_list1].plmn_id,
                                            atoi(mcc), atoi(mnc), strlen(mnc));
                                        list1->tai[num_of_list1].tac.v =
                                            start[tac].v;

                                        list1->tai[num_of_list1].num =
                                            end[tac].v-start[tac].v+1;

                                        num_of_list1++;
                                    }
                                }

                                if (count)
                                    num_of_list0++;
                            }
                        } else {
                            ogs_warn("Ignore tai : mcc(%p), mnc(%p), "
                                    "num_of_tac(%d)", mcc, mnc, num_of_tac);
                        }
                    } while (ogs_yaml_iter_type(&tai_array) ==
                            YAML_SEQUENCE_NODE);

                    if (list2->num || num_of_list1 || num_of_list0) {
                        self.num_of_served_tai++;
                    }
                } else if (!strcmp(amf_key, "plmn_support")) {
                    ogs_yaml_iter_t plmn_support_array, plmn_support_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &plmn_support_array);
                    do {
                        const char *mnc = NULL, *mcc = NULL;

                        if (ogs_yaml_iter_type(&plmn_support_array) ==
                                YAML_MAPPING_NODE) {
                            memcpy(&plmn_support_iter, &plmn_support_array,
                                    sizeof(ogs_yaml_iter_t));
                        } else if (ogs_yaml_iter_type(&plmn_support_array) ==
                            YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&plmn_support_array))
                                break;
                            ogs_yaml_iter_recurse(&plmn_support_array,
                                    &plmn_support_iter);
                        } else if (ogs_yaml_iter_type(&plmn_support_array) ==
                            YAML_SCALAR_NODE) {
                            break;
                        } else
                            ogs_assert_if_reached();

                        ogs_assert(self.num_of_plmn_support <
                                OGS_MAX_NUM_OF_PLMN);

                        while (ogs_yaml_iter_next(&plmn_support_iter)) {
                            const char *plmn_support_key =
                                ogs_yaml_iter_key(&plmn_support_iter);
                            ogs_assert(plmn_support_key);
                            if (!strcmp(plmn_support_key, "plmn_id")) {
                                ogs_yaml_iter_t plmn_id_iter;

                                ogs_yaml_iter_recurse(&plmn_support_iter,
                                        &plmn_id_iter);
                                while (ogs_yaml_iter_next(&plmn_id_iter)) {
                                    const char *plmn_id_key =
                                        ogs_yaml_iter_key(&plmn_id_iter);
                                    ogs_assert(plmn_id_key);
                                    if (!strcmp(plmn_id_key, "mcc")) {
                                        mcc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    } else if (!strcmp(plmn_id_key, "mnc")) {
                                        mnc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    }
                                }

                                if (mcc && mnc) {
                                    ogs_plmn_id_build(
                                        &self.plmn_support[
                                            self.num_of_plmn_support].
                                                plmn_id,
                                        atoi(mcc), atoi(mnc), strlen(mnc));
                                }
                            } else if (!strcmp(plmn_support_key, "s_nssai")) {
                                ogs_yaml_iter_t s_nssai_array, s_nssai_iter;
                                ogs_yaml_iter_recurse(&plmn_support_iter,
                                        &s_nssai_array);
                                do {
                                    ogs_s_nssai_t *s_nssai = NULL;
                                    const char *sst = NULL, *sd = NULL;

                                    if (ogs_yaml_iter_type(&s_nssai_array) ==
                                            YAML_MAPPING_NODE) {
                                        memcpy(&s_nssai_iter, &s_nssai_array,
                                                sizeof(ogs_yaml_iter_t));
                                    } else if (ogs_yaml_iter_type(
                                                &s_nssai_array) ==
                                                YAML_SEQUENCE_NODE) {
                                        if (!ogs_yaml_iter_next(&s_nssai_array))
                                            break;
                                        ogs_yaml_iter_recurse(&s_nssai_array,
                                                &s_nssai_iter);
                                    } else if (ogs_yaml_iter_type(
                                                &s_nssai_array) ==
                                                YAML_SCALAR_NODE) {
                                        break;
                                    } else
                                        ogs_assert_if_reached();

                                    ogs_assert(
                                        self.plmn_support[
                                            self.num_of_plmn_support].
                                                num_of_s_nssai <
                                            OGS_MAX_NUM_OF_SLICE_SUPPORT);
                                    s_nssai = &self.plmn_support[
                                            self.num_of_plmn_support].s_nssai[
                                                self.plmn_support[
                                                    self.num_of_plmn_support].
                                                        num_of_s_nssai];
                                    ogs_assert(s_nssai);

                                    while (ogs_yaml_iter_next(&s_nssai_iter)) {
                                        const char *s_nssai_key =
                                            ogs_yaml_iter_key(&s_nssai_iter);
                                        ogs_assert(s_nssai_key);
                                        if (!strcmp(s_nssai_key, "sst")) {
                                            sst = ogs_yaml_iter_value(
                                                    &s_nssai_iter);
                                        } else if (!strcmp(
                                                    s_nssai_key, "sd")) {
                                            sd = ogs_yaml_iter_value(
                                                    &s_nssai_iter);
                                        }
                                    }

                                    if (sst) {
                                        s_nssai->sst = atoi(sst);
                                        if (sd)
                                            s_nssai->sd =
                                                ogs_uint24_from_string_hexadecimal(
                                                        (char*)sd);
                                        else
                                            s_nssai->sd.v =
                                                OGS_S_NSSAI_NO_SD_VALUE;

                                        self.plmn_support[
                                            self.num_of_plmn_support].
                                                num_of_s_nssai++;
                                    }

                                } while (ogs_yaml_iter_type(&s_nssai_array) ==
                                        YAML_SEQUENCE_NODE);
                            } else
                                ogs_warn("unknown key `%s`", plmn_support_key);
                        }

                        if (self.plmn_support[
                                self.num_of_plmn_support].num_of_s_nssai &&
                                mcc && mnc) {
                            self.num_of_plmn_support++;
                        } else {
                            ogs_warn("Ignore plmn : "
                                    "s_nssai(%d) mcc(%s), mnc(%s)",
                                self.plmn_support[
                                    self.num_of_plmn_support].num_of_s_nssai,
                                    mcc, mnc);
                            self.plmn_support[
                                self.num_of_plmn_support].num_of_s_nssai = 0;
                        }
                    } while (ogs_yaml_iter_type(&plmn_support_array) ==
                            YAML_SEQUENCE_NODE);
                } else if (!strcmp(amf_key, "access_control")) {
                    ogs_yaml_iter_t access_control_array, access_control_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &access_control_array);
                    do {

                        if (ogs_yaml_iter_type(&access_control_array) ==
                                YAML_MAPPING_NODE) {
                            memcpy(&access_control_iter, &access_control_array,
                                    sizeof(ogs_yaml_iter_t));
                        } else if (ogs_yaml_iter_type(&access_control_array) ==
                            YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&access_control_array))
                                break;
                            ogs_yaml_iter_recurse(&access_control_array,
                                    &access_control_iter);
                        } else if (ogs_yaml_iter_type(&access_control_array) ==
                            YAML_SCALAR_NODE) {
                            break;
                        } else
                            ogs_assert_if_reached();

                        ogs_assert(self.num_of_access_control <
                                OGS_MAX_NUM_OF_PLMN);

                        while (ogs_yaml_iter_next(&access_control_iter)) {
                            const char *mnc = NULL, *mcc = NULL;
                            int reject_cause = 0;
                            const char *access_control_key =
                                ogs_yaml_iter_key(&access_control_iter);
                            ogs_assert(access_control_key);
                            if (!strcmp(access_control_key,
                                        "default_reject_cause")) {
                                const char *v = ogs_yaml_iter_value(
                                        &access_control_iter);
                                if (v) self.default_reject_cause = atoi(v);
                            } else if (!strcmp(access_control_key, "plmn_id")) {
                                ogs_yaml_iter_t plmn_id_iter;

                                ogs_yaml_iter_recurse(&access_control_iter,
                                        &plmn_id_iter);
                                while (ogs_yaml_iter_next(&plmn_id_iter)) {
                                    const char *plmn_id_key =
                                        ogs_yaml_iter_key(&plmn_id_iter);
                                    ogs_assert(plmn_id_key);
                                    if (!strcmp(plmn_id_key, "reject_cause")) {
                                        const char *v = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                        if (v) reject_cause = atoi(v);
                                    } else if (!strcmp(plmn_id_key, "mcc")) {
                                        mcc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    } else if (!strcmp(plmn_id_key, "mnc")) {
                                        mnc = ogs_yaml_iter_value(
                                                &plmn_id_iter);
                                    }
                                }

                                if (mcc && mnc) {
                                    ogs_plmn_id_build(
                                        &self.access_control[
                                            self.num_of_access_control].
                                                plmn_id,
                                        atoi(mcc), atoi(mnc), strlen(mnc));
                                    if (reject_cause)
                                        self.access_control[
                                            self.num_of_access_control].
                                                reject_cause = reject_cause;
                                    self.num_of_access_control++;
                                }
                            } else
                                ogs_warn("unknown key `%s`",
                                        access_control_key);
                        }

                    } while (ogs_yaml_iter_type(&access_control_array) ==
                            YAML_SEQUENCE_NODE);
                } else if (!strcmp(amf_key, "security")) {
                    ogs_yaml_iter_t security_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &security_iter);
                    while (ogs_yaml_iter_next(&security_iter)) {
                        const char *security_key =
                            ogs_yaml_iter_key(&security_iter);
                        ogs_assert(security_key);
                        if (!strcmp(security_key, "integrity_order")) {
                            ogs_yaml_iter_t integrity_order_iter;
                            ogs_yaml_iter_recurse(&security_iter,
                                    &integrity_order_iter);
                            ogs_assert(ogs_yaml_iter_type(
                                        &integrity_order_iter) !=
                                YAML_MAPPING_NODE);

                            do {
                                const char *v = NULL;

                                if (ogs_yaml_iter_type(&integrity_order_iter) ==
                                        YAML_SEQUENCE_NODE) {
                                    if (!ogs_yaml_iter_next(
                                                &integrity_order_iter))
                                        break;
                                }

                                v = ogs_yaml_iter_value(&integrity_order_iter);
                                if (v) {
                                    int integrity_index =
                                        self.num_of_integrity_order;
                                    if (strcmp(v, "NIA0") == 0) {
                                        self.integrity_order[integrity_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_NIA0;
                                        self.num_of_integrity_order++;
                                    } else if (strcmp(v, "NIA1") == 0) {
                                        self.integrity_order[integrity_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_128_NIA1;
                                        self.num_of_integrity_order++;
                                    } else if (strcmp(v, "NIA2") == 0) {
                                        self.integrity_order[integrity_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_128_NIA2;
                                        self.num_of_integrity_order++;
                                    } else if (strcmp(v, "NIA3") == 0) {
                                        self.integrity_order[integrity_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_128_NIA3;
                                        self.num_of_integrity_order++;
                                    }
                                }
                            } while (
                                ogs_yaml_iter_type(&integrity_order_iter) ==
                                    YAML_SEQUENCE_NODE);
                        } else if (!strcmp(security_key, "ciphering_order")) {
                            ogs_yaml_iter_t ciphering_order_iter;
                            ogs_yaml_iter_recurse(&security_iter,
                                    &ciphering_order_iter);
                            ogs_assert(ogs_yaml_iter_type(
                                &ciphering_order_iter) != YAML_MAPPING_NODE);

                            do {
                                const char *v = NULL;

                                if (ogs_yaml_iter_type(&ciphering_order_iter) ==
                                        YAML_SEQUENCE_NODE) {
                                    if (!ogs_yaml_iter_next(
                                                &ciphering_order_iter))
                                        break;
                                }

                                v = ogs_yaml_iter_value(&ciphering_order_iter);
                                if (v) {
                                    int ciphering_index =
                                        self.num_of_ciphering_order;
                                    if (strcmp(v, "NEA0") == 0) {
                                        self.ciphering_order[ciphering_index] =
                                            OGS_NAS_SECURITY_ALGORITHMS_NEA0;
                                        self.num_of_ciphering_order++;
                                    } else if (strcmp(v, "NEA1") == 0) {
                                        self.ciphering_order[ciphering_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_128_NEA1;
                                        self.num_of_ciphering_order++;
                                    } else if (strcmp(v, "NEA2") == 0) {
                                        self.ciphering_order[ciphering_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_128_NEA2;
                                        self.num_of_ciphering_order++;
                                    } else if (strcmp(v, "NEA3") == 0) {
                                        self.ciphering_order[ciphering_index] =
                                        OGS_NAS_SECURITY_ALGORITHMS_128_NEA3;
                                        self.num_of_ciphering_order++;
                                    }
                                }
                            } while (
                                ogs_yaml_iter_type(&ciphering_order_iter) ==
                                    YAML_SEQUENCE_NODE);
                        } else
                            ogs_warn("unknown key `%s`", security_key);
                    }
                } else if (!strcmp(amf_key, "network_name")) {
                    ogs_yaml_iter_t network_name_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &network_name_iter);

                    while (ogs_yaml_iter_next(&network_name_iter)) {
                        const char *network_name_key =
                        ogs_yaml_iter_key(&network_name_iter);
                        ogs_assert(network_name_key);
                        if (!strcmp(network_name_key, "full")) {
                            ogs_nas_network_name_t *network_full_name =
                                &self.full_name;
                            const char *c_network_name =
                                ogs_yaml_iter_value(&network_name_iter);
                            uint8_t size = strlen(c_network_name);
                            uint8_t i;
                            for (i = 0; i < size &&
                                 (((i * 2) + 1) <
                                  (OGS_NAS_MAX_NETWORK_NAME_LEN - 1));
                                 i++) {
                                /* Workaround to convert the ASCII to USC-2 */
                                network_full_name->name[i * 2] = 0;
                                network_full_name->name[i * 2 + 1] =
                                    c_network_name[i];
                            }
                            network_full_name->length = size*2+1;
                            network_full_name->coding_scheme = 1;
                            network_full_name->ext = 1;
                        } else if (!strcmp(network_name_key, "short")) {
                            ogs_nas_network_name_t *network_short_name =
                                &self.short_name;
                            const char *c_network_name =
                                ogs_yaml_iter_value(&network_name_iter);
                            uint8_t size = strlen(c_network_name);
                            uint8_t i;
                            for (i = 0; i < size &&
                                 (((i * 2) + 1) <
                                  (OGS_NAS_MAX_NETWORK_NAME_LEN - 1));
                                 i++) {
                                /* Workaround to convert the ASCII to USC-2 */
                                network_short_name->name[i * 2] = 0;
                                network_short_name->name[i * 2 + 1] =
                                    c_network_name[i];
                            }
                            network_short_name->length = size*2+1;
                            network_short_name->coding_scheme = 1;
                            network_short_name->ext = 1;
                        } else
                            ogs_warn("unknown key `%s`", network_name_key);
                    }
                } else if (!strcmp(amf_key, "amf_name")) {
                    self.amf_name = ogs_yaml_iter_value(&amf_iter);

                } else if (!strcmp(amf_key, "time")) {
                    ogs_yaml_iter_t time_iter;
                    ogs_yaml_iter_recurse(&amf_iter, &time_iter);
                    while (ogs_yaml_iter_next(&time_iter)) {
                        const char *time_key = ogs_yaml_iter_key(&time_iter);
                        ogs_assert(time_key);
                        if (!strcmp(time_key, "t3502")) {
                            ogs_yaml_iter_t t3502_iter;
                            ogs_yaml_iter_recurse(&time_iter, &t3502_iter);

                            while (ogs_yaml_iter_next(&t3502_iter)) {
                                const char *t3502_key =
                                    ogs_yaml_iter_key(&t3502_iter);
                                ogs_assert(t3502_key);

                                if (!strcmp(t3502_key, "value")) {
                                    const char *v = ogs_yaml_iter_value(&t3502_iter);
                                    if (v)
                                        self.time.t3502.value = atoll(v);
                                } else
                                    ogs_warn("unknown key `%s`", t3502_key);
                            }
                        } else if (!strcmp(time_key, "t3512")) {
                            ogs_yaml_iter_t t3512_iter;
                            ogs_yaml_iter_recurse(&time_iter, &t3512_iter);

                            while (ogs_yaml_iter_next(&t3512_iter)) {
                                const char *t3512_key =
                                    ogs_yaml_iter_key(&t3512_iter);
                                ogs_assert(t3512_key);

                                if (!strcmp(t3512_key, "value")) {
                                    const char *v = ogs_yaml_iter_value(&t3512_iter);
                                    if (v)
                                        self.time.t3512.value = atoll(v);
                                } else
                                    ogs_warn("unknown key `%s`", t3512_key);
                            }
                        } else if (!strcmp(time_key, "t3412")) {
                            /* handle config in mme */
                        } else if (!strcmp(time_key, "nf_instance")) {
                            /* handle config in app library */
                        } else if (!strcmp(time_key, "subscription")) {
                            /* handle config in app library */
                        } else if (!strcmp(time_key, "message")) {
                            /* handle config in app library */
                        } else if (!strcmp(time_key, "handover")) {
                            /* handle config in app library */
                        } else
                            ogs_warn("unknown key `%s`", time_key);
                    }
                } else if (!strcmp(amf_key, "default")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "sbi")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "nrf")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "scp")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "service_name")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "discovery")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "oauth2")) {
                    /* handle config in sbi library */
                } else if (!strcmp(amf_key, "metrics")) {
                    /* handle config in metrics library */
                } else
                    ogs_warn("unknown key `%s`", amf_key);
            }
        }
    }

    rv = amf_context_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

int amf_context_nf_info(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;

    int served_i, next_new_i, info_i;
    bool next_found;
    served_i = 0;
    next_new_i = 0;
    next_found = false;
    do {
        nf_instance = ogs_sbi_self()->nf_instance;
        ogs_assert(nf_instance);

        nf_info = ogs_sbi_nf_info_add(
                &nf_instance->nf_info_list, OpenAPI_nf_type_AMF);
        ogs_assert(nf_info);

        if (next_new_i == 0)
            amf_backup_guami_to_amf_info(&nf_info->amf);

        nf_info->amf.amf_set_id =
                ogs_amf_set_id(&self.served_guami[next_new_i].amf_id);
        nf_info->amf.amf_region_id =
                ogs_amf_region_id(&self.served_guami[next_new_i].amf_id);

        next_found = false;
        info_i = 0;
        for (served_i = next_new_i; served_i <
                self.num_of_served_guami; served_i++) {
            if ((ogs_amf_set_id(&self.served_guami[served_i].amf_id) ==
                    nf_info->amf.amf_set_id) &&
                (ogs_amf_region_id(&self.served_guami[served_i].amf_id) ==
                    nf_info->amf.amf_region_id)) {
                nf_info->amf.guami[info_i] = self.served_guami[served_i];
                nf_info->amf.num_of_guami++;
                info_i++;
            } else {
                if (!next_found) {
                    int handled_i;
                    for (handled_i = 0; handled_i < served_i; handled_i++) {
                        if ((ogs_amf_set_id(
                                &self.served_guami[handled_i].amf_id) ==
                             ogs_amf_set_id(
                                &self.served_guami[served_i].amf_id)) &&
                            (ogs_amf_region_id(
                                &self.served_guami[handled_i].amf_id) ==
                             ogs_amf_region_id(
                                &self.served_guami[served_i].amf_id))) {
                            break;
                        }
                        next_found = true;
                        next_new_i = served_i;
                    }
                }
            }
        }


        int i, j, k;
        for (i = 0; i < self.num_of_served_tai; i++) {
            ogs_5gs_tai0_list_t *list0 = &self.served_tai[i].list0;
            ogs_5gs_tai1_list_t *list1 = &self.served_tai[i].list1;
            ogs_5gs_tai2_list_t *list2 = &self.served_tai[i].list2;

            for (j = 0; list0->tai[j].num; j++) {
                for (k = 0; k < list0->tai[j].num; k++) {
                    for (served_i = 0; served_i < info_i; served_i++) {
                        if (nf_info->amf.num_of_nr_tai >= OGS_MAX_NUM_OF_TAI) {
                            ogs_warn("Maximum number of TAI reached");
                            break;
                        }

                        if (ogs_plmn_id_hexdump(&list0->tai[j].plmn_id) ==
                            ogs_plmn_id_hexdump(&nf_info->amf.guami[served_i].plmn_id)) {
                            ogs_5gs_tai_t *tai =
                                &nf_info->amf.nr_tai[
                                    nf_info->amf.num_of_nr_tai];

                            tai->plmn_id = list0->tai[j].plmn_id;
                            tai->tac = list0->tai[j].tac[k];

                            nf_info->amf.num_of_nr_tai++;
                        }
                    }
                }
            }


            for (j = 0; list1->tai[j].num; j++) {
                for (served_i = 0; served_i < info_i; served_i++) {
                    if (nf_info->amf.num_of_nr_tai_range >= OGS_MAX_NUM_OF_TAI) {
                        ogs_warn("Maximum number of TAI range reached");
                        break;
                    }

                    if (ogs_plmn_id_hexdump(&list1->tai[j].plmn_id) ==
                        ogs_plmn_id_hexdump(&nf_info->amf.guami[served_i].plmn_id)) {
                        nf_info->amf.nr_tai_range[
                            nf_info->amf.num_of_nr_tai_range].plmn_id =
                                list1->tai[j].plmn_id;
                        nf_info->amf.nr_tai_range[
                            nf_info->amf.num_of_nr_tai_range].start[0].v =
                                list1->tai[j].tac.v;
                        nf_info->amf.nr_tai_range[
                            nf_info->amf.num_of_nr_tai_range].end[0].v =
                                list1->tai[j].tac.v + list1->tai[j].num - 1;
                        /* Supported is only 1 TAC range per TAI */
                        nf_info->amf.nr_tai_range[
                            nf_info->amf.num_of_nr_tai_range].num_of_tac_range = 1;

                        nf_info->amf.num_of_nr_tai_range++;
                    }
                }
            }

            if (list2->num) {
                for (j = 0; j < list2->num; j++) {
                    for (served_i = 0; served_i < info_i; served_i++) {
                        if (nf_info->amf.num_of_nr_tai >= OGS_MAX_NUM_OF_TAI) {
                            ogs_warn("Maximum number of TAI reached");
                            break;
                        }

                        if (ogs_plmn_id_hexdump(&list2->tai[j].plmn_id) ==
                            ogs_plmn_id_hexdump(&nf_info->amf.guami[served_i].plmn_id)) {
                            ogs_5gs_tai_t *tai =
                                &nf_info->amf.nr_tai[
                                    nf_info->amf.num_of_nr_tai];

                            tai->plmn_id = list2->tai[j].plmn_id;
                            tai->tac = list2->tai[j].tac;

                            nf_info->amf.num_of_nr_tai++;
                        }
                    }
                }
            }
        }
    } while (next_found);

    return OGS_OK;
}

amf_gnb_t *amf_gnb_add(ogs_sock_t *sock, ogs_sockaddr_t *addr)
{
    amf_gnb_t *gnb = NULL;
    amf_event_t e;

    ogs_assert(sock);
    ogs_assert(addr);

    ogs_pool_id_calloc(&amf_gnb_pool, &gnb);
    if (!gnb) {
        ogs_error("ogs_pool_id_calloc() failed");
        return NULL;
    }

    /* Defaut RAT-Type */
    gnb->rat_type = OpenAPI_rat_type_NR;

    gnb->sctp.sock = sock;
    gnb->sctp.addr = addr;
    gnb->sctp.type = amf_gnb_sock_type(gnb->sctp.sock);

    if (gnb->sctp.type == SOCK_STREAM) {
        gnb->sctp.poll.read = ogs_pollset_add(ogs_app()->pollset,
            OGS_POLLIN, sock->fd, ngap_recv_upcall, sock);
        ogs_assert(gnb->sctp.poll.read);
    }

    gnb->max_num_of_ostreams = 0;
    gnb->ostream_id = 0;

    ogs_list_init(&gnb->ran_ue_list);

    ogs_hash_set(self.gnb_addr_hash,
            gnb->sctp.addr, sizeof(ogs_sockaddr_t), gnb);

    memset(&e, 0, sizeof(e));
    e.gnb_id = gnb->id;
    ogs_fsm_init(&gnb->sm, ngap_state_initial, ngap_state_final, &e);

    ogs_list_add(&self.gnb_list, gnb);
    amf_metrics_inst_global_inc(AMF_METR_GLOB_GAUGE_GNB);

    ogs_info("[Added] Number of gNBs is now %d",
            ogs_list_count(&self.gnb_list));

    return gnb;
}

/* The entry may be of another association by now: that of the same gNB connected anew, or of a gNB with the same ID */
static void gnb_id_hash_remove(amf_gnb_t *gnb)
{
    if (gnb->gnb_id_presence == true && amf_gnb_find_by_gnb_id(gnb->gnb_id) == gnb)
        ogs_hash_set(self.gnb_id_hash, &gnb->gnb_id, sizeof(gnb->gnb_id), NULL);
}

void amf_gnb_remove(amf_gnb_t *gnb)
{
    amf_event_t e;

    ogs_assert(gnb);
    ogs_assert(gnb->sctp.sock);

    ogs_list_remove(&self.gnb_list, gnb);

    memset(&e, 0, sizeof(e));
    e.gnb_id = gnb->id;
    ogs_fsm_fini(&gnb->sm, &e);

    ogs_hash_set(self.gnb_addr_hash,
            gnb->sctp.addr, sizeof(ogs_sockaddr_t), NULL);
    gnb_id_hash_remove(gnb);

    ogs_sctp_flush_and_destroy(&gnb->sctp);

    ogs_pool_id_free(&amf_gnb_pool, gnb);
    amf_metrics_inst_global_dec(AMF_METR_GLOB_GAUGE_GNB);
    ogs_info("[Removed] Number of gNBs is now %d",
            ogs_list_count(&self.gnb_list));
}

void amf_gnb_remove_all(void)
{
    amf_gnb_t *gnb = NULL, *next_gnb = NULL;

    ogs_list_for_each_safe(&self.gnb_list, next_gnb, gnb)
        amf_gnb_remove(gnb);
}

amf_gnb_t *amf_gnb_find_by_addr(ogs_sockaddr_t *addr)
{
    ogs_assert(addr);
    return (amf_gnb_t *)ogs_hash_get(self.gnb_addr_hash,
            addr, sizeof(ogs_sockaddr_t));

    return NULL;
}

amf_gnb_t *amf_gnb_find_by_gnb_id(uint32_t gnb_id)
{
    return (amf_gnb_t *)ogs_hash_get(self.gnb_id_hash, &gnb_id, sizeof(gnb_id));
}

int amf_gnb_set_gnb_id(amf_gnb_t *gnb, uint32_t gnb_id, uint8_t gnb_id_length)
{
    ogs_assert(gnb);

    if (gnb_id_length < 22 || gnb_id_length > 32) {
        ogs_error("Invalid gNB-ID length[%d]", gnb_id_length);
        return OGS_ERROR;
    }

    gnb_id_hash_remove(gnb);

    gnb->gnb_id = gnb_id;
    gnb->gnb_id_length = gnb_id_length;
    /* The entry of another gNB with this ID goes first: a new value in it would keep the key, which is of that gNB */
    ogs_hash_set(self.gnb_id_hash, &gnb->gnb_id, sizeof(gnb->gnb_id), NULL);
    ogs_hash_set(self.gnb_id_hash, &gnb->gnb_id, sizeof(gnb->gnb_id), gnb);

    gnb->gnb_id_presence = true;

    return OGS_OK;
}

int amf_gnb_sock_type(ogs_sock_t *sock)
{
    ogs_socknode_t *snode = NULL;

    ogs_assert(sock);

    ogs_list_for_each(&amf_self()->ngap_list, snode)
        if (snode->sock == sock) return SOCK_SEQPACKET;

    ogs_list_for_each(&amf_self()->ngap_list6, snode)
        if (snode->sock == sock) return SOCK_SEQPACKET;

    return SOCK_STREAM;
}

amf_gnb_t *amf_gnb_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&amf_gnb_pool, id);
}

/** ran_ue_context handling function */
ran_ue_t *ran_ue_add(amf_gnb_t *gnb, uint64_t ran_ue_ngap_id)
{
    ran_ue_t *ran_ue = NULL;

    ogs_assert(gnb);

    if ((gnb->max_num_of_ostreams - 1) < 1) {
        ogs_error("gnb->max_num_of_ostreams too small (%d)",
                gnb->max_num_of_ostreams);
        return NULL;
    }

    ogs_pool_id_calloc(&ran_ue_pool, &ran_ue);
    if (ran_ue == NULL) {
        ogs_error("Could not allocate ran_ue context from pool");
        return NULL;
    }

    ran_ue->t_ng_holding = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_ng_holding_timer_expire,
            OGS_UINT_TO_POINTER(ran_ue->id));
    if (!ran_ue->t_ng_holding) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&ran_ue_pool, ran_ue);
        return NULL;
    }

    ran_ue->index = ogs_pool_index(&ran_ue_pool, ran_ue);
    ogs_assert(ran_ue->index > 0 && ran_ue->index <= ogs_global_conf()->max.ue);

    ran_ue->ran_ue_ngap_id = ran_ue_ngap_id;
    ran_ue->amf_ue_ngap_id = ran_ue->index;

    /*
     * SCTP output stream identification
     * Default ogs_global_conf()->parameter.sctp_streams : 30
     *   0 : Non UE signalling
     *   1-29 : UE specific association
     */
    ogs_assert((gnb->max_num_of_ostreams-1) >= 1); /* NEXT_ID(MAX >= MIN) */
    ran_ue->gnb_ostream_id =
        OGS_NEXT_ID(gnb->ostream_id, 1, gnb->max_num_of_ostreams-1);

    ran_ue->gnb_id = gnb->id;

    ogs_list_add(&gnb->ran_ue_list, ran_ue);

    stats_add_ran_ue();

    return ran_ue;
}

void ran_ue_remove(ran_ue_t *ran_ue)
{
    amf_gnb_t *gnb = NULL;

    ogs_assert(ran_ue);

    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);

    if (gnb) ogs_list_remove(&gnb->ran_ue_list, ran_ue);

    ogs_assert(ran_ue->t_ng_holding);
    ogs_timer_delete(ran_ue->t_ng_holding);

    if (ran_ue->initial_amf_name)
        ogs_free(ran_ue->initial_amf_name);

    ogs_pool_id_free(&ran_ue_pool, ran_ue);

    stats_remove_ran_ue();
}

void ran_ue_switch_to_gnb(ran_ue_t *ran_ue, amf_gnb_t *new_gnb)
{
    amf_gnb_t *gnb = NULL;

    ogs_assert(ran_ue);
    ogs_assert(new_gnb);

    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    ogs_assert(gnb);

    /* Remove from the old gnb */
    ogs_list_remove(&gnb->ran_ue_list, ran_ue);

    /* Add to the new gnb */
    ogs_list_add(&new_gnb->ran_ue_list, ran_ue);

    /* Switch to gnb */
    ran_ue->gnb_id = new_gnb->id;
}

ran_ue_t *ran_ue_find_by_ran_ue_ngap_id(
        amf_gnb_t *gnb, uint64_t ran_ue_ngap_id)
{
    ran_ue_t *ran_ue = NULL;

    ogs_list_for_each(&gnb->ran_ue_list, ran_ue) {
        if (ran_ue_ngap_id == ran_ue->ran_ue_ngap_id)
            break;
    }

    return ran_ue;
}

ran_ue_t *ran_ue_find(uint32_t index)
{
    return ogs_pool_find(&ran_ue_pool, index);
}

ran_ue_t *ran_ue_find_by_amf_ue_ngap_id(uint64_t amf_ue_ngap_id)
{
    return ran_ue_find(amf_ue_ngap_id);
}

ran_ue_t *ran_ue_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&ran_ue_pool, id);
}

void amf_ue_new_guti(amf_ue_t *amf_ue)
{
    if (amf_ue->next.m_tmsi) {
        ogs_warn("GUTI has already been allocated");
        return;
    }

    /*
     * TS24.501
     * 5.3.3 Temporary identities
     *
     * The AMF shall assign a new 5G-GUTI for a particular UE:
     *
     * a) during a successful initial registration procedure;
     * b) during a successful registration procedure
     *    for mobility registration update; and
     * c) after a successful service request procedure invoked
     *    as a response to a paging request from the network and
     *    before the release of the N1 NAS signalling connection
     *    as specified in subclause 5.4.4.1.
     *
     * The AMF should assign a new 5G-GUTI for a particular UE
     * during a successful registration procedure
     * for periodic registration update.
     *
     * The AMF may assign a new 5G-GUTI at any time for a particular UE
     * by performing the generic UE configuration update procedure.
     */

    memset(&amf_ue->next.guti, 0, sizeof(ogs_nas_5gs_guti_t));

    ogs_assert(amf_ue->guami);
    ogs_nas_from_plmn_id(
            &amf_ue->next.guti.nas_plmn_id, &amf_ue->guami->plmn_id);
    memcpy(&amf_ue->next.guti.amf_id,
            &amf_ue->guami->amf_id, sizeof(ogs_amf_id_t));

    amf_ue->next.m_tmsi = amf_m_tmsi_alloc();
    ogs_assert(amf_ue->next.m_tmsi);
    amf_ue->next.guti.m_tmsi = *(amf_ue->next.m_tmsi);
}

void amf_ue_confirm_guti(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue->next.m_tmsi);

    if (amf_ue->current.m_tmsi) {
        /* AMF has a VALID GUTI
         * As such, we need to remove previous GUTI in hash table */
        ogs_hash_set(self.guti_ue_hash,
                &amf_ue->current.guti, sizeof(ogs_nas_5gs_guti_t), NULL);
        ogs_assert(amf_m_tmsi_free(amf_ue->current.m_tmsi) == OGS_OK);
    }

    /*
     * TS24.501
     * 5.3.3 Temporary identities
     *
     * The AMF shall assign a new 5G-GUTI for a particular UE:
     *
     * a) during a successful initial registration procedure;
     * b) during a successful registration procedure
     *    for mobility registration update; and
     * c) after a successful service request procedure invoked
     *    as a response to a paging request from the network and
     *    before the release of the N1 NAS signalling connection
     *    as specified in subclause 5.4.4.1.
     *
     * The AMF should assign a new 5G-GUTI for a particular UE
     * during a successful registration procedure
     * for periodic registration update.
     *
     * The AMF may assign a new 5G-GUTI at any time for a particular UE
     * by performing the generic UE configuration update procedure.
     */

    /* Copying from Next to Current Guti */
    amf_ue->current.m_tmsi = amf_ue->next.m_tmsi;
    memcpy(&amf_ue->current.guti,
            &amf_ue->next.guti, sizeof(ogs_nas_5gs_guti_t));

    /* Hashing Current GUTI */
    ogs_hash_set(self.guti_ue_hash,
            &amf_ue->current.guti, sizeof(ogs_nas_5gs_guti_t), amf_ue);

    /* Clear Next GUTI */
    amf_ue->next.m_tmsi = NULL;
}

amf_ue_t *amf_ue_add(ran_ue_t *ran_ue)
{
    amf_gnb_t *gnb = NULL;
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ran_ue);

    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    if (!gnb) {
        ogs_error("[%d] gNB has already been removed", ran_ue->gnb_id);
        return NULL;
    }

    ogs_pool_id_calloc(&amf_ue_pool, &amf_ue);
    if (amf_ue == NULL) {
        ogs_error("Could not allocate amf_ue context from pool");
        return NULL;
    }

    /* Add All Timers */
    amf_ue->t3513.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_t3513_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->t3513.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->t3513.pkbuf = NULL;
    amf_ue->t3522.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_t3522_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->t3522.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->t3522.pkbuf = NULL;
    amf_ue->t3550.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_t3550_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->t3550.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->t3550.pkbuf = NULL;
    amf_ue->t3555.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_t3555_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->t3555.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->t3555.pkbuf = NULL;
    amf_ue->t3560.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_t3560_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->t3560.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->t3560.pkbuf = NULL;
    amf_ue->t3570.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_t3570_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->t3570.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->t3570.pkbuf = NULL;
    amf_ue->mobile_reachable.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_mobile_reachable_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->mobile_reachable.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->mobile_reachable.pkbuf = NULL;
    amf_ue->implicit_deregistration.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_implicit_deregistration_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->implicit_deregistration.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->implicit_deregistration.pkbuf = NULL;
    amf_ue->mbsr_deregistration.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_mbsr_deregistration_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->mbsr_deregistration.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->mbsr_deregistration.pkbuf = NULL;
    amf_ue->cag_validity.timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_cag_validity_expire,
            OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->cag_validity.timer) {
        ogs_error("ogs_timer_add() failed");
        ogs_pool_id_free(&amf_ue_pool, amf_ue);
        return NULL;
    }
    amf_ue->cag_validity.pkbuf = NULL;

    /* SBI Type */
    amf_ue->sbi.type = OGS_SBI_OBJ_UE_TYPE;

    /* SBI Features */
    OGS_SBI_FEATURES_SET(amf_ue->am_policy_control_features,
            OGS_SBI_NPCF_AM_POLICY_CONTROL_UE_AMBR_AUTHORIZATION);

    amf_ue->rat_restrictions = OpenAPI_list_create();
    amf_ue->to_release_session_list = OpenAPI_list_create();

    ogs_list_init(&amf_ue->sess_list);
    ogs_list_init(&amf_ue->mbs_reachability_list);

    /* Initialization */
    amf_ue->gnb_ostream_id = ran_ue->gnb_ostream_id;
    memcpy(&amf_ue->nr_tai, &ran_ue->saved.nr_tai, sizeof(ogs_5gs_tai_t));
    memcpy(&amf_ue->nr_cgi, &ran_ue->saved.nr_cgi, sizeof(ogs_nr_cgi_t));
    amf_ue->nr_cgi_gnb_id_length = ran_ue->saved.nr_cgi_gnb_id_length;
    amf_ue->additional_uli = ran_ue->saved.additional_uli;

    amf_ue->guami = &amf_self()->served_guami[0];
    amf_ue->nas.access_type = OGS_ACCESS_TYPE_3GPP;
    amf_ue->nas.amf.ksi = OGS_NAS_KSI_NO_KEY_IS_AVAILABLE;
    amf_ue->abba_len = 2;

    amf_ue_fsm_init(amf_ue);

    ogs_list_add(&self.amf_ue_list, amf_ue);

    ogs_info("[Added] Number of AMF-UEs is now %d",
            ogs_list_count(&self.amf_ue_list));

    return amf_ue;
}

void amf_ue_remove(amf_ue_t *amf_ue)
{
    int i;

    ogs_assert(amf_ue);

    amf_evts_ue_removed(amf_ue);

    ogs_list_remove(&self.amf_ue_list, amf_ue);

    amf_ue_fsm_fini(amf_ue);

    /* Clear Paging Info */
    AMF_UE_CLEAR_PAGING_INFO(amf_ue);

    /* Clear N2 Transfer */
    AMF_UE_CLEAR_N2_TRANSFER(amf_ue, pdu_session_resource_setup_request);

    /* Clear 5GSM Message */
    AMF_UE_CLEAR_5GSM_MESSAGE(amf_ue);

    OpenAPI_list_free(amf_ue->rat_restrictions);
    OpenAPI_list_free(amf_ue->to_release_session_list);
    if (amf_ue->qmc_config_info)
        OpenAPI_qmc_config_info_free(amf_ue->qmc_config_info);
    if (amf_ue->cag_data)
        OpenAPI_cag_data_free(amf_ue->cag_data);
    if (amf_ue->cag.ack_provisioning_time)
        ogs_free(amf_ue->cag.ack_provisioning_time);

    /* Remove all session context */
    amf_sess_remove_all(amf_ue);

    amf_ue_remove_all_mbs_reachability(amf_ue);

    if (amf_ue->current.m_tmsi) {
        ogs_hash_unset_if_owner(self.guti_ue_hash,
                &amf_ue->current.guti, sizeof(ogs_nas_5gs_guti_t), amf_ue);
        ogs_assert(amf_m_tmsi_free(amf_ue->current.m_tmsi) == OGS_OK);
    }
    if (amf_ue->next.m_tmsi) {
        ogs_assert(amf_m_tmsi_free(amf_ue->next.m_tmsi) == OGS_OK);
    }
    if (amf_ue->suci) {
        ogs_hash_unset_if_owner(self.suci_hash,
                amf_ue->suci, strlen(amf_ue->suci), amf_ue);
        ogs_free(amf_ue->suci);
    }
    if (amf_ue->supi) {
        ogs_hash_unset_if_owner(self.supi_hash,
                amf_ue->supi, strlen(amf_ue->supi), amf_ue);
        ogs_free(amf_ue->supi);
    }

    if (amf_ue->pei)
        ogs_free(amf_ue->pei);

    for (i = 0; i < amf_ue->num_of_msisdn; i++) {
        ogs_assert(amf_ue->msisdn[i]);
        ogs_free(amf_ue->msisdn[i]);
    }

    /* Clear SubscribedInfo */
    amf_clear_subscribed_info(amf_ue);

    PCF_AM_POLICY_CLEAR(amf_ue);
    if (amf_ue->policy_association.client)
        ogs_sbi_client_remove(amf_ue->policy_association.client);

    UDM_SDM_CLEAR(amf_ue);
    if (amf_ue->data_change_subscription.client)
        ogs_sbi_client_remove(amf_ue->data_change_subscription.client);

    CLEAR_5G_AKA_CONFIRMATION(amf_ue);
    if (amf_ue->confirmation_for_5g_aka.client)
        ogs_sbi_client_remove(amf_ue->confirmation_for_5g_aka.client);

    /* Free UeRadioCapability */
    OGS_ASN_CLEAR_DATA(&amf_ue->ueRadioCapability);

    /* Clear Transparent Container */
    OGS_ASN_CLEAR_DATA(&amf_ue->handover.container);
    OGS_ASN_CLEAR_DATA(&amf_ue->handover.dummy_transfer);
    if (amf_ue->handover.relocation.n2_notify_uri)
        ogs_free(amf_ue->handover.relocation.n2_notify_uri);
    if (amf_ue->registration_request)
        ogs_pkbuf_free(amf_ue->registration_request);

    if (amf_ue->mbsr.operation_allowed)
        OpenAPI_mbsr_operation_allowed_free(amf_ue->mbsr.operation_allowed);

    /* Delete All Timers */
    CLEAR_AMF_UE_ALL_TIMERS(amf_ue);
    ogs_timer_delete(amf_ue->t3513.timer);
    ogs_timer_delete(amf_ue->t3522.timer);
    ogs_timer_delete(amf_ue->t3550.timer);
    ogs_timer_delete(amf_ue->t3555.timer);
    ogs_timer_delete(amf_ue->t3560.timer);
    ogs_timer_delete(amf_ue->t3570.timer);
    ogs_timer_delete(amf_ue->mobile_reachable.timer);
    ogs_timer_delete(amf_ue->implicit_deregistration.timer);
    ogs_timer_delete(amf_ue->mbsr_deregistration.timer);
    ogs_timer_delete(amf_ue->cag_validity.timer);

    /* Free SBI object memory */
    if (ogs_list_count(&amf_ue->sbi.xact_list))
        ogs_error("UE transaction [%d]",
                ogs_list_count(&amf_ue->sbi.xact_list));
    ogs_sbi_object_free(&amf_ue->sbi);

    amf_ue->ran_ue_id = OGS_INVALID_POOL_ID;

    ogs_pool_id_free(&amf_ue_pool, amf_ue);

    ogs_info("[Removed] Number of AMF-UEs is now %d",
            ogs_list_count(&self.amf_ue_list));
}

void amf_ue_remove_all(void)
{
    amf_ue_t *amf_ue = NULL, *next = NULL;;

    ogs_list_for_each_safe(&self.amf_ue_list, next, amf_ue) {
        ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

        if (ran_ue) ran_ue_remove(ran_ue);

        amf_ue_remove(amf_ue);
    }
}

void amf_ue_fsm_init(amf_ue_t *amf_ue)
{
    amf_event_t e;

    ogs_assert(amf_ue);

    memset(&e, 0, sizeof(e));
    e.amf_ue_id = amf_ue->id;
    ogs_fsm_init(&amf_ue->sm, gmm_state_initial, gmm_state_final, &e);
}

void amf_ue_fsm_fini(amf_ue_t *amf_ue)
{
    amf_event_t e;

    ogs_assert(amf_ue);

    memset(&e, 0, sizeof(e));
    e.amf_ue_id = amf_ue->id;
    ogs_fsm_fini(&amf_ue->sm, &e);
}

amf_ue_t *amf_ue_find_by_guti(ogs_nas_5gs_guti_t *guti)
{
    ogs_assert(guti);

    return (amf_ue_t *)ogs_hash_get(
            self.guti_ue_hash, guti, sizeof(ogs_nas_5gs_guti_t));
}

amf_ue_t *amf_ue_find_by_suci(char *suci)
{
    ogs_assert(suci);
    return (amf_ue_t *)ogs_hash_get(self.suci_hash, suci, strlen(suci));
}

amf_ue_t *amf_ue_find_by_supi(char *supi)
{
    ogs_assert(supi);
    return (amf_ue_t *)ogs_hash_get(self.supi_hash, supi, strlen(supi));
}

amf_ue_t *amf_ue_find_by_message(ogs_nas_5gs_message_t *message)
{
    amf_ue_t *amf_ue = NULL;
    ogs_nas_5gs_registration_request_t *registration_request = NULL;
    ogs_nas_5gs_deregistration_request_from_ue_t *deregistration_request = NULL;
    ogs_nas_5gs_service_request_t *service_request = NULL;
    ogs_nas_5gs_mobile_identity_t *mobile_identity = NULL;
    ogs_nas_5gs_mobile_identity_header_t *mobile_identity_header = NULL;
    ogs_nas_5gs_mobile_identity_suci_t *mobile_identity_suci = NULL;
    ogs_nas_5gs_mobile_identity_guti_t *mobile_identity_guti = NULL;
    ogs_nas_5gs_mobile_identity_s_tmsi_t *mobile_identity_s_tmsi = NULL;
    ogs_nas_5gs_guti_t nas_guti;

    char *suci = NULL;

    ogs_assert(message);
    memset(&nas_guti, 0, sizeof(ogs_nas_5gs_guti_t));

    switch (message->gmm.h.message_type) {
    case OGS_NAS_5GS_REGISTRATION_REQUEST:
        registration_request = &message->gmm.registration_request;
        ogs_assert(registration_request);
        mobile_identity = &registration_request->mobile_identity;
        ogs_assert(mobile_identity);

        if (!mobile_identity->length || !mobile_identity->buffer) {
            ogs_error("No Mobilie Identity [%d]", mobile_identity->length);
            return NULL;
        }

        mobile_identity_header =
                (ogs_nas_5gs_mobile_identity_header_t *)mobile_identity->buffer;

        switch (mobile_identity_header->type) {
        case OGS_NAS_5GS_MOBILE_IDENTITY_SUCI:
            if (mobile_identity->length <
                    (OGS_NAS_5GS_MOBILE_IDENTITY_SUCI_MIN_SIZE + 1)) {
                ogs_error("Too short SUCI Mobile Identity [%d:%d]",
                        mobile_identity->length,
                        OGS_NAS_5GS_MOBILE_IDENTITY_SUCI_MIN_SIZE + 1);
                return NULL;
            }

            mobile_identity_suci =
                (ogs_nas_5gs_mobile_identity_suci_t *)mobile_identity->buffer;
            ogs_assert(mobile_identity_suci);

            if (mobile_identity_suci->h.supi_format !=
                    OGS_NAS_5GS_SUPI_FORMAT_IMSI) {
                ogs_error("Not implemented SUPI format [%d]",
                    mobile_identity_suci->h.supi_format);
                return NULL;
            }
            if (mobile_identity_suci->protection_scheme_id !=
                    OGS_PROTECTION_SCHEME_NULL &&
                mobile_identity_suci->protection_scheme_id !=
                    OGS_PROTECTION_SCHEME_PROFILE_A &&
                mobile_identity_suci->protection_scheme_id !=
                    OGS_PROTECTION_SCHEME_PROFILE_B) {
                ogs_error("Invalid ProtectionSchemeID(%d) in SUCI",
                    mobile_identity_suci->protection_scheme_id);
                return NULL;
            }

            suci = ogs_nas_5gs_suci_from_mobile_identity(mobile_identity);
            if (!suci) {
                ogs_error("Cannot get the SUCI from Mobilie Identity");
                ogs_log_hexdump(OGS_LOG_ERROR,
                        mobile_identity->buffer, mobile_identity->length);
                return NULL;
            }

            amf_ue = amf_ue_find_by_suci(suci);
            if (amf_ue) {
                ogs_info("[%s] known UE by SUCI", suci);
            } else {
                ogs_info("[%s] Unknown UE by SUCI", suci);
            }
            ogs_free(suci);
            break;
        case OGS_NAS_5GS_MOBILE_IDENTITY_GUTI:
            if (mobile_identity->length <
                    sizeof(ogs_nas_5gs_mobile_identity_guti_t)) {
                ogs_error("Too short 5G-GUTI Mobile Identity [%d:%d]",
                        mobile_identity->length,
                        (int)sizeof(ogs_nas_5gs_mobile_identity_guti_t));
                return NULL;
            }

            mobile_identity_guti =
                (ogs_nas_5gs_mobile_identity_guti_t *)mobile_identity->buffer;
            ogs_assert(mobile_identity_guti);

            ogs_nas_5gs_mobile_identity_guti_to_nas_guti(
                mobile_identity_guti, &nas_guti);

            amf_ue = amf_ue_find_by_guti(&nas_guti);
            if (amf_ue) {
                ogs_info("[%s] Known UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    amf_ue->suci ? amf_ue->suci : "Unknown",
                    ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
            } else {
                ogs_info("Unknown UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
            }
            break;
        default:
            ogs_error("Unknown Mobile Identity type [%d]",
                    mobile_identity_header->type);
        }
        break;
    case OGS_NAS_5GS_SERVICE_REQUEST:
        service_request = &message->gmm.service_request;
        ogs_assert(service_request);
        mobile_identity = &service_request->s_tmsi;
        ogs_assert(mobile_identity);

        if (!mobile_identity->length || !mobile_identity->buffer) {
            ogs_error("No Mobilie Identity [%d]", mobile_identity->length);
            return NULL;
        }

        mobile_identity_header =
                (ogs_nas_5gs_mobile_identity_header_t *)mobile_identity->buffer;

        switch (mobile_identity_header->type) {
        case OGS_NAS_5GS_MOBILE_IDENTITY_S_TMSI:
            if (mobile_identity->length <
                    sizeof(ogs_nas_5gs_mobile_identity_s_tmsi_t)) {
                ogs_error("Too short 5G-S-TMSI Mobile Identity [%d:%d]",
                        mobile_identity->length,
                        (int)sizeof(ogs_nas_5gs_mobile_identity_s_tmsi_t));
                return NULL;
            }

            mobile_identity_s_tmsi =
                (ogs_nas_5gs_mobile_identity_s_tmsi_t *)mobile_identity->buffer;
            ogs_assert(mobile_identity_s_tmsi);

            /* Use the first configured plmn_id and mme group id */
            ogs_nas_from_plmn_id(&nas_guti.nas_plmn_id,
                    &amf_self()->served_guami[0].plmn_id);
            nas_guti.amf_id.region = amf_self()->served_guami[0].amf_id.region;

            /* Getting from S_TMSI */
            nas_guti.amf_id.set1 = mobile_identity_s_tmsi->set1;
            nas_guti.amf_id.set2 = mobile_identity_s_tmsi->set2;
            nas_guti.amf_id.pointer = mobile_identity_s_tmsi->pointer;

            nas_guti.m_tmsi = be32toh(mobile_identity_s_tmsi->m_tmsi);

            amf_ue = amf_ue_find_by_guti(&nas_guti);
            if (amf_ue) {
                ogs_info("[%s] Known UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    amf_ue->suci ? amf_ue->suci : "Unknown",
                    ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
            } else {
                ogs_info("Unknown UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
            }
            break;
        default:
            ogs_error("Unknown Mobile Identity type [%d]",
                    mobile_identity_header->type);
        }
        break;
    case OGS_NAS_5GS_DEREGISTRATION_REQUEST_FROM_UE:
        deregistration_request = &message->gmm.deregistration_request_from_ue;
        ogs_assert(deregistration_request);
        mobile_identity = &deregistration_request->mobile_identity;
        ogs_assert(mobile_identity);

        if (!mobile_identity->length || !mobile_identity->buffer) {
            ogs_error("No Mobilie Identity [%d]", mobile_identity->length);
            return NULL;
        }

        mobile_identity_header =
                (ogs_nas_5gs_mobile_identity_header_t *)mobile_identity->buffer;

        switch (mobile_identity_header->type) {
        case OGS_NAS_5GS_MOBILE_IDENTITY_GUTI:
            if (mobile_identity->length <
                    sizeof(ogs_nas_5gs_mobile_identity_guti_t)) {
                ogs_error("Too short 5G-GUTI Mobile Identity [%d:%d]",
                        mobile_identity->length,
                        (int)sizeof(ogs_nas_5gs_mobile_identity_guti_t));
                return NULL;
            }

            mobile_identity_guti =
                (ogs_nas_5gs_mobile_identity_guti_t *)mobile_identity->buffer;
            ogs_assert(mobile_identity_guti);

            ogs_nas_5gs_mobile_identity_guti_to_nas_guti(
                mobile_identity_guti, &nas_guti);

            amf_ue = amf_ue_find_by_guti(&nas_guti);
            if (amf_ue) {
                ogs_info("[%s] Known UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    amf_ue->suci ? amf_ue->suci : "Unknown",
                    ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
            } else {
                ogs_info("Unknown UE by 5G-S_TMSI[AMF_ID:0x%x,M_TMSI:0x%x]",
                    ogs_amf_id_hexdump(&nas_guti.amf_id), nas_guti.m_tmsi);
            }
            break;
        default:
            ogs_error("Unknown Mobile Identity type [%d]",
                    mobile_identity_header->type);
        }
        break;
    default:
        break;
    }

    return amf_ue;
}

static bool amf_namf_comm_parse_guti(ogs_nas_5gs_guti_t *guti, char *ue_context_id)
{
#define MIN_LENGTH_OF_MNC 2
#define MAX_LENGTH_OF_MNC 3
#define LENGTH_OF_MCC 3
#define LENGTH_OF_AMF_ID 6
#define LENGTH_OF_TMSI 8

    char amf_id_string[LENGTH_OF_AMF_ID + 1];
    char tmsi_string[LENGTH_OF_TMSI + 1];
    char mcc_string[LENGTH_OF_MCC + 1];
    char mnc_string[MAX_LENGTH_OF_MNC + 1];
    OpenAPI_plmn_id_t Plmn_id;
    ogs_plmn_id_t plmn_id;

    /* TS29.518 6.1.3.2.2 Guti pattern (27 or 28 characters):
    "5g-guti-[0-9]{5,6}[0-9a-fA-F]{14}" */

    short index = 8; /* start parsing guti after "5g-guti-" */

    ogs_cpystrn(mcc_string, &ue_context_id[index], LENGTH_OF_MCC+1);
    index += LENGTH_OF_MCC;

    if (strlen(ue_context_id) == OGS_MAX_5G_GUTI_LEN - 1) {
        /* mnc is 2 characters long */
        ogs_cpystrn(mnc_string, &ue_context_id[index], MIN_LENGTH_OF_MNC+1);
        index += MIN_LENGTH_OF_MNC;
    } else if (strlen(ue_context_id) == OGS_MAX_5G_GUTI_LEN) {
        /* mnc is 3 characters long */
        ogs_cpystrn(mnc_string, &ue_context_id[index], MAX_LENGTH_OF_MNC+1);
        index += MAX_LENGTH_OF_MNC;
    } else {
        ogs_error("Invalid Ue context id");
        return false;
    }

    ogs_cpystrn(amf_id_string, &ue_context_id[index], LENGTH_OF_AMF_ID+1);
    index += LENGTH_OF_AMF_ID;

    ogs_cpystrn(tmsi_string, &ue_context_id[index], LENGTH_OF_TMSI+1);

    memset(&Plmn_id, 0, sizeof(Plmn_id));
    Plmn_id.mcc = mcc_string;
    Plmn_id.mnc = mnc_string;

    memset(&plmn_id, 0, sizeof(plmn_id));
    ogs_sbi_parse_plmn_id(&plmn_id, &Plmn_id);
    ogs_nas_from_plmn_id(&guti->nas_plmn_id, &plmn_id);
    ogs_amf_id_from_string(&guti->amf_id, amf_id_string);

    guti->m_tmsi = (u_int32_t)strtol(tmsi_string, NULL, 16);
    return true;
}

amf_ue_t *amf_ue_find_by_ue_context_id(char *ue_context_id)
{
    amf_ue_t *amf_ue = NULL;

    ogs_assert(ue_context_id);

    if (strncmp(ue_context_id, OGS_ID_SUPI_TYPE_IMSI,
            strlen(OGS_ID_SUPI_TYPE_IMSI)) == 0) {

        amf_ue = amf_ue_find_by_supi(ue_context_id);
        if (!amf_ue) {
            ogs_info("[%s] Unknown UE by SUPI", ue_context_id);
            return NULL;
        }

    } else if (strncmp(ue_context_id, OGS_ID_5G_GUTI_TYPE,
            strlen(OGS_ID_5G_GUTI_TYPE)) == 0) {

        ogs_nas_5gs_guti_t guti;
        memset(&guti, 0, sizeof(guti));

        if (amf_namf_comm_parse_guti(&guti, ue_context_id) == false) {
            ogs_error("amf_namf_comm_parse_guti() failed");
            return NULL;
        }

        amf_ue = amf_ue_find_by_guti(&guti);
        if (!amf_ue) {
            ogs_info("[%s] Unknown UE by GUTI", ue_context_id);
            return NULL;
        }

    } else {
        ogs_error("Unsupported UE context ID type");
        return NULL;
    }

    return amf_ue;
}

/*
 * Release an OLD amf_ue that collides with a freshly registering amf_ue on
 * one of the UE indexes, moving any session context to the NEW amf_ue.
 *
 * Reached from two complementary detection points:
 *
 *   - amf_ue_set_suci(): the UE re-attached re-using the SAME SUCI, so the
 *     old context is found via suci_hash (delete-path collision).
 *
 *   - amf_ue_set_supi(): the UE re-attached with a FRESH SUCI (USIM-toggle,
 *     post-deregistration timer, flight-mode, push-driven re-registration,
 *     PoC radio attach loop), so amf_ue_set_suci() could NOT detect it
 *     (suci_hash miss). The old context is only discovered later, once
 *     AKA-Auth reveals the SUPI and supi_hash still points at the stale
 *     slot. Without this the slot leaks until the mobile-reachable timer
 *     expires (create-path collision).
 *
 * Unifying the two paths here makes them behave identically, mirroring the
 * SMF-side unification of the IMSI/SUPI indexes (commit eeeef3d1b).
 */
static void amf_ue_release_old_context(
        amf_ue_t *amf_ue, amf_ue_t *old_amf_ue, const char *display)
{
    amf_sess_t *old_sess = NULL;

    ogs_assert(amf_ue);
    ogs_assert(old_amf_ue);
    ogs_assert(amf_ue != old_amf_ue);
    ogs_assert(display);

    ogs_warn("[%s] OLD UE Context Release", display);
    if (CM_CONNECTED(old_amf_ue)) {
        ran_ue_t *ran_ue = ran_ue_find_by_id(old_amf_ue->ran_ue_id);
        ran_ue_t *ran_ue_holding = NULL;

        /*
         * Keep the old NG context until the new registration is
         * authenticated. CLEAR_NG_CONTEXT(amf_ue) will then send
         * UEContextReleaseCommand to the old NG-RAN context.
         *
         * Do not use HOLDING_NG_CONTEXT(old_amf_ue) here: that macro
         * stores the holding id in old_amf_ue, but this function
         * removes old_amf_ue below after moving the session context
         * to the new amf_ue.
         */
        ogs_warn("[%s] Holding old NG context", display);
        if (ran_ue) {
            int r;

            ran_ue_holding =
                ran_ue_find_by_id(amf_ue->ran_ue_holding_id);
            if (ran_ue_holding) {
                ogs_error("[%s] Holding NG context already exists",
                        display);
                ogs_error("[%s]    RAN_UE_NGAP_ID[%lld] "
                        "AMF_UE_NGAP_ID[%lld]",
                        display,
                        (long long)ran_ue_holding->ran_ue_ngap_id,
                        (long long)ran_ue_holding->amf_ue_ngap_id);
                r = ngap_send_ran_ue_context_release_command(
                        ran_ue_holding,
                        NGAP_Cause_PR_nas,
                        NGAP_CauseNas_normal_release,
                        NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE, 0);
                ogs_expect(r == OGS_OK);
            } else if (amf_ue->ran_ue_holding_id !=
                    OGS_INVALID_POOL_ID) {
                ogs_error("[%s] Holding NG context has already "
                        "been removed", display);
            }
            amf_ue->ran_ue_holding_id = OGS_INVALID_POOL_ID;

            ran_ue->amf_ue_id = OGS_INVALID_POOL_ID;

            ogs_warn("[%s]    RAN_UE_NGAP_ID[%lld] "
                    "AMF_UE_NGAP_ID[%lld]",
                    old_amf_ue->suci,
                    (long long)ran_ue->ran_ue_ngap_id,
                    (long long)ran_ue->amf_ue_ngap_id);

            ran_ue->ue_ctx_rel_action =
                NGAP_UE_CTX_REL_NG_CONTEXT_REMOVE;
            ogs_timer_start(ran_ue->t_ng_holding,
                    amf_timer_cfg(AMF_TIMER_NG_HOLDING)->duration);

            amf_ue->ran_ue_holding_id = old_amf_ue->ran_ue_id;
            old_amf_ue->ran_ue_id = OGS_INVALID_POOL_ID;
        } else {
            ogs_error("[%s] RAN-NG Context has already been removed",
                        old_amf_ue->suci);
        }
    }

    /*
     * We should delete the AMF-Session Context in the AMF-UE Context.
     * Otherwise, all unnecessary SESSIONs remain in SMF/UPF.
     *
     * In order to do this, AMF-Session Context should be moved from OLD
     * AMF-UE Context to NEW AMF-UE Context. The stale sessions are then
     * released towards the SMF through the NEW context's registration flow
     * (AMF_RELEASE_SM_CONTEXT_REGISTRATION_ACCEPT), each release-completion
     * draining one session via AMF_SESS_CLEAR().
     *
     * Note that we should NOT send Session-Release to the SMF at this
     * point, and we must NOT amf_ue_remove() old_amf_ue synchronously
     * after a release dispatch: another SBI Transaction can cause fatal
     * errors, and a synchronous removal would free the sessions (and their
     * in-flight sess->sbi.xact_list entries) out from under the SBI layer.
     * Moving the session list keeps every session object alive and owned
     * by exactly one amf_ue at all times.
     */

    ogs_assert(ogs_list_empty(&amf_ue->sess_list));

    /* Phase-1 : Change AMF-UE Context in Session Context */
    ogs_list_for_each(&old_amf_ue->sess_list, old_sess)
        old_sess->amf_ue_id = amf_ue->id;

    /* Phase-2 : Move Session Context from OLD to NEW AMF-UE Context */
    memcpy(&amf_ue->sess_list,
            &old_amf_ue->sess_list, sizeof(amf_ue->sess_list));

    /* Phase-3 : Clear Session Context in OLD AMF-UE Context */
    memset(&old_amf_ue->sess_list, 0, sizeof(old_amf_ue->sess_list));

    amf_ue_remove(old_amf_ue);
}

void amf_ue_set_suci(amf_ue_t *amf_ue,
        ogs_nas_5gs_mobile_identity_t *mobile_identity)
{
    amf_ue_t *old_amf_ue = NULL;
    char *suci = NULL;

    ogs_assert(amf_ue);
    ogs_assert(mobile_identity);
    ogs_assert(mobile_identity->buffer);
    ogs_assert(mobile_identity->length >=
            (OGS_NAS_5GS_MOBILE_IDENTITY_SUCI_MIN_SIZE + 1));

    suci = ogs_nas_5gs_suci_from_mobile_identity(mobile_identity);
    ogs_assert(suci);

    /* Check if OLD amf_ue_t is existed */
    old_amf_ue = amf_ue_find_by_suci(suci);
    if (old_amf_ue) {
        /* Check if OLD amf_ue_t is different with NEW amf_ue_t */
        if (ogs_pool_index(&amf_ue_pool, amf_ue) !=
            ogs_pool_index(&amf_ue_pool, old_amf_ue)) {
            /* Same-SUCI re-attach: tear the old context down. */
            amf_ue_release_old_context(amf_ue, old_amf_ue, suci);
        }
    }

    if (amf_ue->suci) {
        ogs_hash_unset_if_owner(self.suci_hash,
                amf_ue->suci, strlen(amf_ue->suci), amf_ue);
        ogs_free(amf_ue->suci);
    }
    amf_ue->suci = suci;
    ogs_hash_set(self.suci_hash, amf_ue->suci, strlen(amf_ue->suci), amf_ue);
}

void amf_ue_set_supi(amf_ue_t *amf_ue, char *supi)
{
    ogs_assert(supi);

    if (amf_ue->supi) {
        /* Re-assignment: only clear our OWN supi_hash entry if it still
         * points at us (see ogs_hash_unset_if_owner). */
        ogs_hash_unset_if_owner(self.supi_hash,
                amf_ue->supi, strlen(amf_ue->supi), amf_ue);
        ogs_free(amf_ue->supi);
    } else {
        /*
         * First SUPI assignment for this amf_ue.
         *
         * Fresh-SUCI re-attach orphan cleanup (create path): if another
         * amf_ue already holds this SUPI, it is an orphan from a previous
         * attach cycle that amf_ue_set_suci() could NOT detect, because the
         * UE re-attached with a fresh SUCI (suci_hash miss). The delete-path
         * guard keeps the live entry findable but does not reclaim the stale
         * slot - without this the pool grows by one slot on every fresh-SUCI
         * re-registration, until the mobile-reachable timer expires. Tear it
         * down through the same unified path the same-SUCI re-attach uses.
         */
        amf_ue_t *old_amf_ue = amf_ue_find_by_supi(supi);
        if (old_amf_ue && old_amf_ue != amf_ue)
            amf_ue_release_old_context(amf_ue, old_amf_ue, supi);
    }
    amf_ue->supi = ogs_strdup(supi);
    ogs_assert(amf_ue->supi);
    ogs_hash_set(self.supi_hash, amf_ue->supi, strlen(amf_ue->supi), amf_ue);
}

OpenAPI_rat_type_e amf_ue_rat_type(amf_ue_t *amf_ue)
{
    amf_gnb_t *gnb = NULL;
    ran_ue_t *ran_ue = NULL;

    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    if (!ran_ue) {
        ogs_error("[%s] RAN-NG Context has already been removed", amf_ue->suci);
        return OpenAPI_rat_type_NULL;
    }

    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    if (!gnb) {
        ogs_error("[%d] gNB has already been removed", ran_ue->gnb_id);
        return OpenAPI_rat_type_NULL;
    }

    return gnb->rat_type;
}

void amf_ue_add_mbs_reachability(
        amf_ue_t *amf_ue, ogs_tmgi_t *tmgi, char *notify_uri)
{
    amf_mbs_reachability_t *reachability = NULL;

    bool uri_rc;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

    ogs_assert(amf_ue);
    ogs_assert(tmgi);
    ogs_assert(notify_uri);

    /* Already recorded for this session: a repeated activation must not queue a second notification
     * for the same UE. Compared on the wire encoding, which is the whole PLMN, plus the service id. */
    ogs_list_for_each(&amf_ue->mbs_reachability_list, reachability) {
        if (memcmp(&reachability->tmgi.plmn_id, &tmgi->plmn_id,
                    OGS_PLMN_ID_LEN) == 0 &&
            reachability->tmgi.mbs_service_id && tmgi->mbs_service_id &&
            strcasecmp(reachability->tmgi.mbs_service_id,
                    tmgi->mbs_service_id) == 0)
            return;
    }

    reachability = ogs_calloc(1, sizeof(*reachability));
    ogs_assert(reachability);

    reachability->tmgi.plmn_id = tmgi->plmn_id;
    if (tmgi->mbs_service_id)
        reachability->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    reachability->notify_uri = ogs_strdup(notify_uri);

    /* The consumer named this URI, so it is not an NF this AMF can reach through NRF discovery; the
     * client is resolved from the URI itself, as the Namf_MBSBroadcast notifyUri is. */
    uri_rc = ogs_sbi_getaddr_from_uri(
            &scheme, &fqdn, &fqdn_port, &addr, &addr6, notify_uri);
    if (uri_rc == false || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("EnableGroupReachability: invalid reachabilityNotifyUri [%s]",
                notify_uri);
    } else {
        reachability->client =
            ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!reachability->client)
            reachability->client =
                ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!reachability->client)
            ogs_error("EnableGroupReachability: ogs_sbi_client_add() failed "
                    "for reachabilityNotifyUri");
    }
    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    ogs_list_add(&amf_ue->mbs_reachability_list, reachability);
}

void amf_ue_remove_all_mbs_reachability(amf_ue_t *amf_ue)
{
    amf_mbs_reachability_t *reachability = NULL, *next = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each_safe(&amf_ue->mbs_reachability_list, next, reachability) {
        ogs_list_remove(&amf_ue->mbs_reachability_list, reachability);
        if (reachability->tmgi.mbs_service_id)
            ogs_free(reachability->tmgi.mbs_service_id);
        if (reachability->notify_uri)
            ogs_free(reachability->notify_uri);
        ogs_free(reachability);
    }
}

void amf_ue_associate_ran_ue(amf_ue_t *amf_ue, ran_ue_t *ran_ue)
{
    ogs_assert(amf_ue);
    ogs_assert(ran_ue);

    amf_ue->ran_ue_id = ran_ue->id;
    ran_ue->amf_ue_id = amf_ue->id;
}

void amf_ue_set_mbsr_operation_allowed(
        amf_ue_t *amf_ue, OpenAPI_mbsr_operation_allowed_t *mbsr_operation_allowed)
{
    ogs_assert(amf_ue);

    amf_ue->mbsr.allowed = false;
    amf_ue->mbsr.restricted = false;
    if (amf_ue->mbsr.operation_allowed) {
        OpenAPI_mbsr_operation_allowed_free(amf_ue->mbsr.operation_allowed);
        amf_ue->mbsr.operation_allowed = NULL;
    }
    if (!mbsr_operation_allowed)
        return;

    /* the data are kept as they came, for the UE context transfer to give them to the new AMF */
    amf_ue->mbsr.operation_allowed = OpenAPI_mbsr_operation_allowed_copy(NULL, mbsr_operation_allowed);

    /* The subscriber is allowed when mbsrOperationAllowedInd is true, restricted by the location or time information when
     * there is one. Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.103. */
    if (mbsr_operation_allowed->is_mbsr_operation_allowed_ind &&
            mbsr_operation_allowed->mbsr_operation_allowed_ind) {
        amf_ue->mbsr.allowed = true;
        amf_ue->mbsr.restricted = mbsr_operation_allowed->mbsr_location_info ||
                mbsr_operation_allowed->mbsr_time_info;
    }
}

/* Whether the TA (plmn_id, tac) is one of the TAIs of mbsrLocation */
static bool mbsr_tai_listed(OpenAPI_list_t *list, const ogs_plmn_id_t *plmn_id, uint32_t tac)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node) {
        OpenAPI_tai_t *tai = node->data;
        ogs_plmn_id_t listed;

        /* a TAI of an SNPN (with a NID) is another TA */
        if (!tai || !tai->tac || tai->nid || !tai->plmn_id || !ogs_sbi_parse_plmn_id(&listed, tai->plmn_id))
            continue;
        if (memcmp(&listed, plmn_id, OGS_PLMN_ID_LEN) == 0 && ogs_uint24_from_string_hexadecimal(tai->tac).v == tac)
            return true;
    }
    return false;
}

bool amf_mbsr_area_code_has_tai(const char *code, const ogs_plmn_id_t *plmn_id, uint32_t tac)
{
    int i, j;

    for (i = 0; i < self.mbsr.num_of_area_code; i++) {
        if (strcmp(self.mbsr.area_code[i].code, code))
            continue;
        for (j = 0; j < self.mbsr.area_code[i].num_of_tai; j++)
            if (memcmp(&self.mbsr.area_code[i].tai[j].plmn_id, plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                    self.mbsr.area_code[i].tai[j].tac.v == tac)
                return true;
    }
    return false;
}

/* Whether the TA (plmn_id, tac) is one of the TAIs of the location information, given directly or through its Area Codes */
static bool mbsr_location_has_tai(
        OpenAPI_mbsr_location_info_t *info, const ogs_plmn_id_t *plmn_id, uint32_t tac)
{
    OpenAPI_lnode_t *node = NULL;

    if (mbsr_tai_listed(info->mbsr_location, plmn_id, tac))
        return true;
    OpenAPI_list_for_each(info->mbsr_location_areas, node) {
        if (node->data && amf_mbsr_area_code_has_tai(node->data, plmn_id, tac))
            return true;
    }
    return false;
}

/* Whether every TA of the registration area that the UE is given at its current TA is one of the TAIs of the location
 * information */
static bool mbsr_registration_area_listed(amf_ue_t *amf_ue, OpenAPI_mbsr_location_info_t *info)
{
    int i, j, k;
    ogs_5gs_tai0_list_t *list0;
    ogs_5gs_tai1_list_t *list1;
    ogs_5gs_tai2_list_t *list2;

    i = amf_find_served_tai(&amf_ue->nr_tai);
    if (i < 0)
        return false;
    list0 = &self.served_tai[i].list0;
    list1 = &self.served_tai[i].list1;
    list2 = &self.served_tai[i].list2;

    for (j = 0; j < OGS_MAX_NUM_OF_TAI && list0->tai[j].num; j++)
        for (k = 0; k < list0->tai[j].num && k < OGS_MAX_NUM_OF_TAI; k++)
            if (!mbsr_location_has_tai(info, &list0->tai[j].plmn_id, list0->tai[j].tac[k].v))
                return false;
    for (j = 0; j < OGS_MAX_NUM_OF_TAI && list1->tai[j].num; j++)
        for (k = 0; k < list1->tai[j].num; k++)
            if (!mbsr_location_has_tai(info, &list1->tai[j].plmn_id, list1->tai[j].tac.v + k))
                return false;
    for (j = 0; j < list2->num && j < OGS_MAX_NUM_OF_TAI; j++)
        if (!mbsr_location_has_tai(info, &list2->tai[j].plmn_id, list2->tai[j].tac.v))
            return false;
    return true;
}

/* Whether now is within the time window; a window without its start or its end is open at that end */
static bool mbsr_time_window_holds(OpenAPI_valid_time_period_t *period, ogs_time_t now)
{
    ogs_time_t time;

    if (!period || (!period->start_time && !period->end_time))
        return false;
    if (period->start_time && (!ogs_sbi_time_from_string(&time, period->start_time) || now < time))
        return false;
    if (period->end_time && (!ogs_sbi_time_from_string(&time, period->end_time) || now > time))
        return false;
    return true;
}

/* Whether the location and the time information of mbsrOperationAllowed hold now: a TAI of the location information
 * (listed or through an Area Code) shall be every TA of the registration area, and a time window or a recurring time period
 * shall contain now. */
static bool mbsr_restriction_holds(amf_ue_t *amf_ue)
{
    OpenAPI_mbsr_operation_allowed_t *allowed = amf_ue->mbsr.operation_allowed;
    OpenAPI_lnode_t *node = NULL;
    bool in_period = false;
    ogs_time_t now;

    if (!allowed)
        return false;
    if (allowed->mbsr_location_info) {
        if ((!allowed->mbsr_location_info->mbsr_location && !allowed->mbsr_location_info->mbsr_location_areas) ||
                !mbsr_registration_area_listed(amf_ue, allowed->mbsr_location_info))
            return false;
    }
    if (allowed->mbsr_time_info) {
        now = ogs_time_now();
        OpenAPI_list_for_each(allowed->mbsr_time_info->mbsr_time_window, node) {
            if (mbsr_time_window_holds(node->data, now))
                in_period = true;
        }
        OpenAPI_list_for_each(allowed->mbsr_time_info->mbsr_recur_time, node) {
            if (amf_mbsr_recur_time_holds(node->data, now))
                in_period = true;
        }
        if (!in_period)
            return false;
    }
    return true;
}

/* What the subscription and the local policy give, whether or not the deregistration of the MBSR waits for the NG-RAN node */
static int mbsr_policy_authorization(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);

    if (!amf_ue->mbsr.node)
        return AMF_MBSR_NO_INFORMATION;

    /* The operation is restricted to the location and the time provided, so it is authorized only where and when they hold.
     * Basis: 3GPP TS 23.502 V19.10.0, clause 5.2.3.3.1. */
    if (amf_ue->mbsr.allowed && (!amf_ue->mbsr.restricted || mbsr_restriction_holds(amf_ue)))
        return AMF_MBSR_AUTHORIZED;
    return AMF_MBSR_NOT_AUTHORIZED;
}

int amf_ue_mbsr_authorization(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);

    /* The MBSR whose Network-initiated Deregistration waits for the NG-RAN node is told to it as not authorized.
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.4. */
    if (amf_ue->mbsr.node && amf_ue->mbsr.deregistering)
        return AMF_MBSR_NOT_AUTHORIZED;

    return mbsr_policy_authorization(amf_ue);
}

bool amf_ue_mbsr_registration_refused(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);

    /* The Registration of an MBSR-UE that the PLMN does not allow is rejected, instead of accepted with the MBSR
     * authorization indication (not authorized).
     * Basis: 3GPP TS 23.501 V19.9.0, clause 5.35A.4. */
    return mbsr_policy_authorization(amf_ue) == AMF_MBSR_NOT_AUTHORIZED &&
            !amf_self()->mbsr.register_not_authorized;
}

void amf_ue_deassociate_ran_ue(amf_ue_t *amf_ue, ran_ue_t *ran_ue)
{
    ogs_assert(amf_ue);
    ogs_assert(ran_ue);

    if (amf_ue->ran_ue_id == ran_ue->id)
        amf_ue->ran_ue_id = OGS_INVALID_POOL_ID;
    else
        ogs_error("Cannot deassociate amf_ue->ran_ue_id[%d] != ran_ue->id[%d]",
                amf_ue->ran_ue_id, ran_ue->id);

    /* The UE is CM-IDLE: its presence in an Area Of Interest may be determined differently */
    amf_evts_ue_location_changed(amf_ue);
}

void source_ue_associate_target_ue(
        ran_ue_t *source_ue, ran_ue_t *target_ue)
{
    ogs_assert(source_ue);
    ogs_assert(target_ue);

    target_ue->amf_ue_id = source_ue->amf_ue_id;
    target_ue->source_ue_id = source_ue->id;
    source_ue->target_ue_id = target_ue->id;
}

void source_ue_deassociate_target_ue(ran_ue_t *ran_ue)
{
    ran_ue_t *source_ue = NULL;
    ran_ue_t *target_ue = NULL;
    ogs_assert(ran_ue);

    if (ran_ue->target_ue_id >= OGS_MIN_POOL_ID &&
        ran_ue->target_ue_id <= OGS_MAX_POOL_ID) {
        source_ue = ran_ue;
        target_ue = ran_ue_find_by_id(ran_ue->target_ue_id);

        ogs_assert(source_ue->target_ue_id >= OGS_MIN_POOL_ID &&
                source_ue->target_ue_id <= OGS_MAX_POOL_ID);
        source_ue->target_ue_id = OGS_INVALID_POOL_ID;

        if (target_ue) {
            ogs_assert(target_ue->source_ue_id >= OGS_MIN_POOL_ID &&
                    target_ue->source_ue_id <= OGS_MAX_POOL_ID);
            target_ue->source_ue_id = OGS_INVALID_POOL_ID;
        } else
            ogs_error("Target-UE-ID [%d] has already been removed "
                    "(RAN_UE_S1AP_ID[%lld] AMF_UE_S1AP_ID[%lld])",
                    source_ue->target_ue_id,
                    (long long)source_ue->ran_ue_ngap_id,
                    (long long)source_ue->amf_ue_ngap_id);

    } else if (ran_ue->source_ue_id >= OGS_MIN_POOL_ID &&
                ran_ue->source_ue_id <= OGS_MAX_POOL_ID) {
        target_ue = ran_ue;
        source_ue = ran_ue_find_by_id(ran_ue->source_ue_id);

        if (source_ue) {
            ogs_assert(source_ue->target_ue_id >= OGS_MIN_POOL_ID &&
                    source_ue->target_ue_id <= OGS_MAX_POOL_ID);
            source_ue->target_ue_id = OGS_INVALID_POOL_ID;
        } else
            ogs_error("Source-UE-ID [%d] has already been removed "
                    "(RAN_UE_S1AP_ID[%lld] AMF_UE_S1AP_ID[%lld])",
                    target_ue->source_ue_id,
                    (long long)target_ue->ran_ue_ngap_id,
                    (long long)target_ue->amf_ue_ngap_id);

        ogs_assert(target_ue->source_ue_id >= OGS_MIN_POOL_ID &&
                target_ue->source_ue_id <= OGS_MAX_POOL_ID);
        target_ue->source_ue_id = OGS_INVALID_POOL_ID;
    }
}

amf_sess_t *amf_sess_add(amf_ue_t *amf_ue, uint8_t psi)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);
    ogs_assert(psi != OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);

    ogs_pool_id_calloc(&amf_sess_pool, &sess);
    ogs_assert(sess);

    sess->sbi.type = OGS_SBI_OBJ_SESS_TYPE;

    sess->amf_ue_id = amf_ue->id;
    sess->psi = psi;

    sess->s_nssai.sst = 0;
    sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    sess->mapped_hplmn_presence = false;
    sess->mapped_hplmn.sst = 0;
    sess->mapped_hplmn.sd.v = OGS_S_NSSAI_NO_SD_VALUE;

    ogs_list_add(&amf_ue->sess_list, sess);

    stats_add_amf_session();

    return sess;
}

void amf_sess_remove(amf_sess_t *sess)
{
    amf_ue_t *amf_ue = NULL;

    ogs_assert(sess);

    amf_ue = amf_ue_find_by_id(sess->amf_ue_id);
    if (amf_ue)
        ogs_list_remove(&amf_ue->sess_list, sess);
    else
        ogs_error("UE(amf-ue) context has already been removed");

    /* Free SBI object memory */
    if (ogs_list_count(&sess->sbi.xact_list))
        ogs_error("Session transaction [%d]",
                ogs_list_count(&sess->sbi.xact_list));
    ogs_sbi_object_free(&sess->sbi);

    CLEAR_SESSION_CONTEXT(sess);

    if (sess->sm_context.client)
        ogs_sbi_client_remove(sess->sm_context.client);

    if (sess->payload_container)
        ogs_pkbuf_free(sess->payload_container);
    if (sess->dnn)
        ogs_free(sess->dnn);

    if (sess->pdu_session_establishment_accept)
        ogs_pkbuf_free(sess->pdu_session_establishment_accept);

    AMF_SESS_CLEAR_N2_TRANSFER(sess, pdu_session_resource_setup_request);
    AMF_SESS_CLEAR_N2_TRANSFER(sess, pdu_session_resource_modification_command);
    AMF_SESS_CLEAR_N2_TRANSFER(sess, path_switch_request_ack);
    AMF_SESS_CLEAR_N2_TRANSFER(sess, handover_request);
    AMF_SESS_CLEAR_N2_TRANSFER(sess, handover_command);

    if (sess->paging.client)
        ogs_sbi_client_remove(sess->paging.client);

    if (sess->nssf.nsi_id)
        ogs_free(sess->nssf.nsi_id);
    if (sess->nssf.nrf_uri)
        ogs_free(sess->nssf.nrf_uri);
    if (sess->nssf.nrf.client)
        ogs_sbi_client_remove(sess->nssf.nrf.client);
    if (sess->nssf.hnrf_uri)
        ogs_free(sess->nssf.hnrf_uri);

    ogs_pool_id_free(&amf_sess_pool, sess);

    stats_remove_amf_session();
}

void amf_sess_remove_all(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL, *next_sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each_safe(&amf_ue->sess_list, next_sess, sess)
        amf_sess_remove(sess);
}

amf_sess_t *amf_sess_find_by_psi(amf_ue_t *amf_ue, uint8_t psi)
{
    amf_sess_t *sess = NULL;

    ogs_list_for_each(&amf_ue->sess_list, sess)
        if (psi == sess->psi) return sess;

    return NULL;
}

amf_ue_t *amf_ue_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&amf_ue_pool, id);
}

amf_sess_t *amf_sess_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&amf_sess_pool, id);
}

int amf_sess_xact_count(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;
    int xact_count = 0;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess)
        xact_count += ogs_list_count(&sess->sbi.xact_list);

    return xact_count;
}

int amf_sess_xact_state_count(amf_ue_t *amf_ue, int state)
{
    amf_sess_t *sess = NULL;
    ogs_sbi_xact_t *xact = NULL;
    int xact_count = 0;

    ogs_assert(amf_ue);
    ogs_assert(state);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        ogs_list_for_each(&sess->sbi.xact_list, xact)
            if (xact->state == state) xact_count++;
    }

    return xact_count;
}

bool amf_pdu_res_setup_req_transfer_needed(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess)
        if (sess->transfer.pdu_session_resource_setup_request)
            return true;

    return false;
}

bool amf_handover_request_transfer_needed(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess)
        if (sess->transfer.handover_request)
            return true;

    return false;
}

bool amf_ue_mbsr_dummy_pdu_session(amf_ue_t *amf_ue, int count, NGAP_PDUSessionID_t psi)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    /* A mobile IAB-MT that has no PDU session hands over with a dummy PDU session, which no SMF knows.
     * Basis: 3GPP TS 38.413 V19.4.0, clause 8.4.1.2. */
    if (!amf_ue->mbsr.node || count != 1 || psi != OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED)
        return false;

    ogs_list_for_each(&amf_ue->sess_list, sess)
        if (SESSION_CONTEXT_IN_SMF(sess))
            return false;

    return true;
}

bool amf_paging_ongoing(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        if (sess->paging.ongoing == true)
            return true;
    }

    return false;
}

bool amf_downlink_signalling_pending(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    ogs_list_for_each(&amf_ue->sess_list, sess)
        if (sess->gsm_message.type)
            return true;

    return false;
}

int amf_find_served_tai(ogs_5gs_tai_t *nr_tai)
{
    int i = 0, j = 0, k = 0;

    ogs_assert(nr_tai);

    for (i = 0; i < self.num_of_served_tai; i++) {
        ogs_5gs_tai0_list_t *list0 = &self.served_tai[i].list0;
        ogs_5gs_tai1_list_t *list1 = &self.served_tai[i].list1;
        ogs_5gs_tai2_list_t *list2 = &self.served_tai[i].list2;

        for (j = 0; list0->tai[j].num; j++) {
            ogs_assert(list0->tai[j].type == OGS_TAI0_TYPE);
            ogs_assert(list0->tai[j].num <= OGS_MAX_NUM_OF_TAI);

            for (k = 0; k < list0->tai[j].num; k++) {
                if (memcmp(&list0->tai[j].plmn_id,
                            &nr_tai->plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                    list0->tai[j].tac[k].v == nr_tai->tac.v) {
                    return i;
                }
            }
        }

        for (j = 0; list1->tai[j].num; j++) {
            ogs_assert(list1->tai[j].type == OGS_TAI1_TYPE);
            ogs_assert(list1->tai[j].num <= OGS_MAX_NUM_OF_TAI);

            if (memcmp(&list1->tai[j].plmn_id,
                    &nr_tai->plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                list1->tai[j].tac.v <= nr_tai->tac.v &&
                nr_tai->tac.v < (list1->tai[j].tac.v+list1->tai[j].num))
                return i;
        }

        if (list2->num) {
            ogs_assert(list2->type == OGS_TAI2_TYPE);
            ogs_assert(list2->num <= OGS_MAX_NUM_OF_TAI);

            for (j = 0; j < list2->num; j++) {
                if (memcmp(&list2->tai[j].plmn_id,
                            &nr_tai->plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                    list2->tai[j].tac.v == nr_tai->tac.v) {
                    return i;
                }
            }
        }
    }

    return -1;
}

const amf_mbs_paging_strategy_t *amf_mbs_paging_strategy_find(bool has_five_qi, int five_qi, bool has_arp,
        int arp_priority_level)
{
    int i, j;

    for (i = 0; i < self.mbs_num_of_paging_strategy; i++) {
        const amf_mbs_paging_strategy_t *strategy = &self.mbs_paging_strategy[i];
        bool five_qi_matches = strategy->num_of_five_qi == 0;
        bool arp_matches = strategy->num_of_arp_priority_level == 0;

        for (j = 0; j < strategy->num_of_five_qi && has_five_qi && !five_qi_matches; j++)
            five_qi_matches = strategy->five_qi[j] == five_qi;
        for (j = 0; j < strategy->num_of_arp_priority_level && has_arp && !arp_matches; j++)
            arp_matches = strategy->arp_priority_level[j] == arp_priority_level;
        if (five_qi_matches && arp_matches)
            return strategy;
    }
    return NULL;
}

bool amf_gnb_without_mbs(const amf_gnb_t *gnb)
{
    int i;

    ogs_assert(gnb);

    for (i = 0; i < self.mbs_num_of_gnb_without_mbs; i++)
        if (self.mbs_gnb_id_without_mbs[i] == gnb->gnb_id)
            return true;
    return false;
}

int amf_registration_area_tais(const ogs_5gs_tai_t *nr_tai, ogs_5gs_tai_t *out, int max)
{
    ogs_5gs_tai_t tai;
    int index, j, k, n = 0;
    ogs_5gs_tai0_list_t *list0;
    ogs_5gs_tai1_list_t *list1;
    ogs_5gs_tai2_list_t *list2;

    ogs_assert(nr_tai);
    ogs_assert(out);

    tai = *nr_tai;
    index = amf_find_served_tai(&tai);
    if (index < 0)
        return -1;

    list0 = &self.served_tai[index].list0;
    list1 = &self.served_tai[index].list1;
    list2 = &self.served_tai[index].list2;

#define AMF_RA_ADD(plmn, tac_value) do { \
        if (n < max) { \
            memset(&out[n], 0, sizeof(out[n])); \
            out[n].plmn_id = (plmn); \
            out[n].tac.v = (tac_value); \
            n++; \
        } \
    } while (0)

    for (j = 0; list0->tai[j].num; j++)
        for (k = 0; k < list0->tai[j].num; k++)
            AMF_RA_ADD(list0->tai[j].plmn_id, list0->tai[j].tac[k].v);
    for (j = 0; list1->tai[j].num; j++)
        for (k = 0; k < list1->tai[j].num; k++)
            AMF_RA_ADD(list1->tai[j].plmn_id, list1->tai[j].tac.v + k);
    for (j = 0; j < list2->num; j++)
        AMF_RA_ADD(list2->tai[j].plmn_id, list2->tai[j].tac.v);

#undef AMF_RA_ADD

    return n;
}

bool amf_gnb_supports_tai(const amf_gnb_t *gnb, const ogs_5gs_tai_t *tai, int num_of_tai)
{
    int i, j, k;

    ogs_assert(gnb);

    for (i = 0; i < gnb->num_of_supported_ta_list; i++)
        for (j = 0; j < gnb->supported_ta_list[i].num_of_bplmn_list; j++)
            for (k = 0; k < num_of_tai; k++)
                if (gnb->supported_ta_list[i].tac.v == tai[k].tac.v &&
                        memcmp(&gnb->supported_ta_list[i].bplmn_list[j].plmn_id,
                            &tai[k].plmn_id, OGS_PLMN_ID_LEN) == 0)
                    return true;

    return false;
}

ogs_s_nssai_t *amf_find_s_nssai(
        ogs_plmn_id_t *served_plmn_id, ogs_s_nssai_t *s_nssai)
{
    int i, j;

    ogs_assert(served_plmn_id);
    ogs_assert(s_nssai);

    for (i = 0; i < amf_self()->num_of_plmn_support; i++) {
        if (memcmp(&amf_self()->plmn_support[i].plmn_id,
                    served_plmn_id, OGS_PLMN_ID_LEN) != 0)
            continue;

        for (j = 0; j < amf_self()->plmn_support[i].num_of_s_nssai; j++) {
            /* Compare S-NSSAI */
            if (amf_self()->plmn_support[i].s_nssai[j].sst == s_nssai->sst &&
                amf_self()->plmn_support[i].s_nssai[j].sd.v == s_nssai->sd.v) {
                return &amf_self()->plmn_support[i].s_nssai[j];
            }
        }
    }

    return NULL;
}

#if 0 /* DEPRECATED */
int amf_m_tmsi_pool_generate(void)
{
    int j;
    int index = 0;

    ogs_trace("M-TMSI Pool try to generate...");
    while (index < ogs_global_conf()->max.ue*2) {
        amf_m_tmsi_t *m_tmsi = NULL;
        int conflict = 0;

        m_tmsi = &m_tmsi_pool.array[index];
        ogs_assert(m_tmsi);
        *m_tmsi = ogs_random32();

        /* for mapped-GUTI */
        *m_tmsi |= 0xc0000000;
        *m_tmsi &= 0xff00ffff;

        for (j = 0; j < index; j++) {
            if (*m_tmsi == m_tmsi_pool.array[j]) {
                conflict = 1;
                ogs_trace("[M-TMSI CONFLICT]  %d:0x%x == %d:0x%x",
                        index, *m_tmsi, j, m_tmsi_pool.array[j]);
                break;
            }
        }
        if (conflict == 1) {
            continue;
        }

        index++;
    }
    m_tmsi_pool.size = index;
    ogs_trace("M-TMSI Pool generate...done");

    return OGS_OK;
}
#endif

amf_m_tmsi_t *amf_m_tmsi_alloc(void)
{
    amf_m_tmsi_t *m_tmsi = NULL;

    ogs_pool_alloc(&m_tmsi_pool, &m_tmsi);
    ogs_assert(m_tmsi);

    /* TS23.003
     * 2.8.2.1.2 Mapping in the UE
     *
     * E-UTRAN <M-TMSI> maps as follows:
     * - 6 bits of the E-UTRAN <M-TMSI> starting at bit 29 and down to bit 24
     * are mapped into bit 29 and down to bit 24 of the GERAN/UTRAN <P-TMSI>;
     * - 16 bits of the E-UTRAN <M-TMSI> starting at bit 15 and down to bit 0
     * are mapped into bit 15 and down to bit 0 of the GERAN/UTRAN <P-TMSI>;
     * - and the remaining 8 bits of the E-UTRAN <M-TMSI> are
     * mapped into the 8 Most Significant Bits of the <P-TMSI signature> field.
     *
     * The UE shall fill the remaining 2 octets of the <P-TMSI signature>
     * according to clauses 9.1.1, 9.4.1, 10.2.1, or 10.5.1
     * of 3GPP TS.33.401 [89] , as appropriate, for RAU/Attach procedures
     */

    ogs_assert(*m_tmsi <= 0x003fffff);

    *m_tmsi = ((*m_tmsi & 0xffff) | ((*m_tmsi & 0x003f0000) << 8));
    *m_tmsi |= 0xc0000000;

    return m_tmsi;
}

int amf_m_tmsi_free(amf_m_tmsi_t *m_tmsi)
{
    ogs_assert(m_tmsi);

    /* Restore M-TMSI by Issue #2307 */
    *m_tmsi &= 0x3fffffff;
    *m_tmsi = ((*m_tmsi & 0xffff) | ((*m_tmsi & 0x3f000000) >> 8));
    ogs_pool_free(&m_tmsi_pool, m_tmsi);

    return OGS_OK;
}

uint8_t amf_selected_int_algorithm(amf_ue_t *amf_ue)
{
    int i;

    ogs_assert(amf_ue);

    for (i = 0; i < amf_self()->num_of_integrity_order; i++) {
        if (amf_ue->ue_security_capability.nr_ia &
                (0x80 >> amf_self()->integrity_order[i])) {
            return amf_self()->integrity_order[i];
        }
    }

    return 0;
}

uint8_t amf_selected_enc_algorithm(amf_ue_t *amf_ue)
{
    int i;

    ogs_assert(amf_ue);

    for (i = 0; i < amf_self()->num_of_ciphering_order; i++) {
        if (amf_ue->ue_security_capability.nr_ea &
                (0x80 >> amf_self()->ciphering_order[i])) {
            return amf_self()->ciphering_order[i];
        }
    }

    return 0;
}

/*
 * Save the sensitive (partial) context fields
 * from the UE context into the memento
 */
void amf_ue_save_memento(amf_ue_t *amf_ue, amf_ue_memento_t *memento)
{
    ogs_assert(amf_ue);
    ogs_assert(memento);

    memcpy(&memento->ue_security_capability, &amf_ue->ue_security_capability,
           sizeof(memento->ue_security_capability));
    memcpy(&memento->ue_network_capability, &amf_ue->ue_network_capability,
           sizeof(memento->ue_network_capability));
    memcpy(memento->rand, amf_ue->rand, OGS_RAND_LEN);
    memcpy(memento->autn, amf_ue->autn, OGS_AUTN_LEN);
    memcpy(memento->xres_star, amf_ue->xres_star, OGS_MAX_RES_LEN);
    memcpy(memento->abba, amf_ue->abba, OGS_NAS_MAX_ABBA_LEN);
    memento->abba_len = amf_ue->abba_len;
    memcpy(memento->hxres_star, amf_ue->hxres_star, OGS_MAX_RES_LEN);
    memcpy(memento->kamf, amf_ue->kamf, OGS_SHA256_DIGEST_SIZE);
    memcpy(memento->knas_int, amf_ue->knas_int, OGS_SHA256_DIGEST_SIZE/2);
    memcpy(memento->knas_enc, amf_ue->knas_enc, OGS_SHA256_DIGEST_SIZE/2);
    memento->dl_count = amf_ue->dl_count;
    memento->ul_count = amf_ue->ul_count.i32;
    memcpy(memento->kgnb, amf_ue->kgnb, OGS_SHA256_DIGEST_SIZE);
    memcpy(memento->nh, amf_ue->nh, OGS_SHA256_DIGEST_SIZE);
    memento->selected_enc_algorithm = amf_ue->selected_enc_algorithm;
    memento->selected_int_algorithm = amf_ue->selected_int_algorithm;
}

/* Restore the sensitive context fields into the UE context */
void amf_ue_restore_memento(amf_ue_t *amf_ue, const amf_ue_memento_t *memento)
{
    ogs_assert(amf_ue);
    ogs_assert(memento);

    memcpy(&amf_ue->ue_security_capability, &memento->ue_security_capability,
           sizeof(amf_ue->ue_security_capability));
    memcpy(&amf_ue->ue_network_capability, &memento->ue_network_capability,
           sizeof(amf_ue->ue_network_capability));
    memcpy(amf_ue->rand, memento->rand, OGS_RAND_LEN);
    memcpy(amf_ue->autn, memento->autn, OGS_AUTN_LEN);
    memcpy(amf_ue->xres_star, memento->xres_star, OGS_MAX_RES_LEN);
    memcpy(amf_ue->abba, memento->abba, OGS_NAS_MAX_ABBA_LEN);
    amf_ue->abba_len = memento->abba_len;
    memcpy(amf_ue->hxres_star, memento->hxres_star, OGS_MAX_RES_LEN);
    memcpy(amf_ue->kamf, memento->kamf, OGS_SHA256_DIGEST_SIZE);
    memcpy(amf_ue->knas_int, memento->knas_int, OGS_SHA256_DIGEST_SIZE/2);
    memcpy(amf_ue->knas_enc, memento->knas_enc, OGS_SHA256_DIGEST_SIZE/2);
    amf_ue->dl_count = memento->dl_count;
    amf_ue->ul_count.i32 = memento->ul_count;
    memcpy(amf_ue->kgnb, memento->kgnb, OGS_SHA256_DIGEST_SIZE);
    memcpy(amf_ue->nh, memento->nh, OGS_SHA256_DIGEST_SIZE);
    amf_ue->selected_enc_algorithm = memento->selected_enc_algorithm;
    amf_ue->selected_int_algorithm = memento->selected_int_algorithm;
}

void amf_clear_subscribed_info(amf_ue_t *amf_ue)
{
    int i, j;

    ogs_assert(amf_ue);

    ogs_assert(amf_ue->num_of_slice <= OGS_MAX_NUM_OF_SLICE);
    for (i = 0; i < amf_ue->num_of_slice; i++) {
        ogs_assert(amf_ue->slice[i].num_of_session <= OGS_MAX_NUM_OF_SESS);
        for (j = 0; j < amf_ue->slice[i].num_of_session; j++) {
            ogs_assert(amf_ue->slice[i].session[j].name);
            ogs_free(amf_ue->slice[i].session[j].name);
        }
        amf_ue->slice[i].num_of_session = 0;
    }
    amf_ue->num_of_slice = 0;
}

static void stats_add_ran_ue(void)
{
    amf_metrics_inst_global_inc(AMF_METR_GLOB_GAUGE_RAN_UE);
    num_of_ran_ue = num_of_ran_ue + 1;
    ogs_info("[Added] Number of gNB-UEs is now %d", num_of_ran_ue);
}

static void stats_remove_ran_ue(void)
{
    amf_metrics_inst_global_dec(AMF_METR_GLOB_GAUGE_RAN_UE);
    num_of_ran_ue = num_of_ran_ue - 1;
    ogs_info("[Removed] Number of gNB-UEs is now %d", num_of_ran_ue);
}

int amf_instance_get_load(void)
{
    return (((ogs_pool_size(&ran_ue_pool) -
            ogs_pool_avail(&ran_ue_pool)) * 100) /
            ogs_pool_size(&ran_ue_pool));
}

static void stats_add_amf_session(void)
{
    amf_metrics_inst_global_inc(AMF_METR_GLOB_GAUGE_AMF_SESS);
    num_of_amf_sess = num_of_amf_sess + 1;
    ogs_info("[Added] Number of AMF-Sessions is now %d", num_of_amf_sess);
}

static void stats_remove_amf_session(void)
{
    amf_metrics_inst_global_dec(AMF_METR_GLOB_GAUGE_AMF_SESS);
    num_of_amf_sess = num_of_amf_sess - 1;
    ogs_info("[Removed] Number of AMF-Sessions is now %d", num_of_amf_sess);
}

/*
 * Issues #2482
 *
 * Changed to that registration can be accepted only
 * when the UE slice is available in the RAN slice.
 *
 * TS23.502
 * 4.2.2 Registration Management procedures
 * 4.2.2.2 Registration procedures
 * 4.2.2.2.2 General Registration
 *
 * 21. ...
 * If the Requested NSSAI does not include S-NSSAIs which map to S-NSSAIs
 * of the HPLMN subject to Network Slice-Specific Authentication and
 * Authorization and the AMF determines that no S-NSSAI can be provided
 * in the Allowed NSSAI for the UE in the current UE's Tracking Area and
 * if no default S-NSSAI(s) not yet involved in the current UE Registration
 * procedure could be further considered, the AMF shall reject the UE
 * Registration and shall include in the rejection message the list
 * of Rejected S-NSSAIs, each of them with the appropriate rejection
 * cause value.
 */
static bool gnb_ta_is_supported(
        amf_gnb_t *gnb,
        ogs_plmn_id_t *plmn_id, ogs_uint24_t tac, ogs_s_nssai_t *s_nssai)
{
    int i, j, k;

    ogs_assert(gnb);
    ogs_assert(plmn_id);

    for (i = 0; i < gnb->num_of_supported_ta_list; i++) {
        if (gnb->supported_ta_list[i].tac.v != tac.v)
            continue;

        for (j = 0; j < gnb->supported_ta_list[i].num_of_bplmn_list; j++) {
            if (memcmp(&gnb->supported_ta_list[i].bplmn_list[j].plmn_id,
                        plmn_id, sizeof(*plmn_id)) != 0)
                continue;

            for (k = 0;
                    k < gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai;
                    k++) {
                if (gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sst ==
                        s_nssai->sst &&
                    gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k].sd.v ==
                        s_nssai->sd.v)
                    return true;
            }
        }
    }

    return false;
}


/*
 * True when the AMF cannot serve one of the S-NSSAIs of the Requested NSSAI that the subscription permits (the S-NSSAI is not
 * supported at the tracking area of the UE). This is the need for slice selection of the initial AMF.
 * Basis: 3GPP TS 23.502 V19.10.0, clause 4.2.2.2.3.
 */
bool amf_ue_requested_slice_not_served(amf_ue_t *amf_ue)
{
    int i;
    amf_gnb_t *gnb = NULL;
    ran_ue_t *ran_ue = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    if (!ran_ue)
        return false;
    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    if (!gnb)
        return false;

    for (i = 0; i < amf_ue->requested_nssai.num_of_s_nssai; i++) {
        ogs_slice_data_t *slice = ogs_slice_find_by_s_nssai(
                amf_ue->slice, amf_ue->num_of_slice, (ogs_s_nssai_t *)&amf_ue->requested_nssai.s_nssai[i]);

        if (slice && gnb_ta_is_supported(gnb, &amf_ue->nr_tai.plmn_id, amf_ue->nr_tai.tac, &slice->s_nssai) == false)
            return true;
    }
    return false;
}

bool amf_update_allowed_nssai(amf_ue_t *amf_ue)
{
    int i, j, k;
    amf_gnb_t *gnb = NULL;
    ran_ue_t *ran_ue = NULL;

    ogs_assert(amf_ue);
    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    if (!ran_ue) {
        ogs_error("[%s] RAN-NG Context has already been removed",
                    amf_ue->supi);
        return false;
    }

    gnb = amf_gnb_find_by_id(ran_ue->gnb_id);
    if (!gnb) {
        ogs_error("[%d] gNB has already been removed", ran_ue->gnb_id);
        return false;
    }

    /*
     * TS23.501
     *
     * 5.15.4 UE NSSAI configuration and NSSAI storage aspects
     * 5.15.4.1 General
     * 5.15.4.1.1 UE Network Slice configuration
     *
     * S-NSSAIs that the UE provides in the Requested NSSAI which are neither
     * in the Allowed NSSAI nor provided as a rejected S-NSSAI, shall, by the
     * UE, not be regarded as rejected, i.e. the UE may request to register
     * these S-NSSAIs again next time the UE sends a Requested NSSAI
     *
     * 5.15.5 Detailed Operation Overview
     *
     * 5.15.5.2 Selection of a Serving AMF supporting the Network Slices
     * 5.15.5.2.1 Registration to a set of Network Slices
     *
     * AMF checks whether it can serve all the S-NSSAI(s) from
     * the Requested NSSAI present in the Subscribed S-NSSAIs
     * (potentially using configuration for mapping S-NSSAI values
     * between HPLMN and Serving PLMN), or all the S-NSSAI(s) marked
     * as default in the Subscribed S-NSSAIs in the case that
     * no Requested NSSAI was provided or none of the S-NSSAIs
     * in the Requested NSSAI are permitted,
     * i.e. do not match any of the Subscribed S-NSSAIs or not available
     * at the current UE's Tracking Area (see clause 5.15.3).
     *
     *
     * TS24.501
     *
     * 4.6.2 Mobility management aspects
     * 4.6.2.1 General
     *
     * The UE in NB-N1 mode does not include the requested NSSAI during
     * the registration procedure if the 5GS registration type IE indicates
     * "mobility registration updating", procedure is not initiated
     * to change the slice(s) that the UE is currently registered to,
     * and the UE is still in the current registration area. The AMF does not
     * include the allowed NSSAI during a registration procedure with the 5GS
     * registration type IE indicating "mobility registration updating" except
     * if the allowed NSSAI has changed for the UE. The UE considers
     * the last received allowed NSSAI as valid until the UE receives
     * a new allowed NSSAI.
     *
     * 5.5.1.2.4 Initial registration accepted by the network
     *
     * The AMF shall include the allowed NSSAI for the current PLMN
     * and shall include the mapped S-NSSAI(s) for the allowed NSSAI
     * contained in the requested NSSAI from the UE if available,
     * in the REGISTRATION ACCEPT message if the UE included
     * the requested NSSAI in the REGISTRATION REQUEST message
     * and the AMF allows one or more S-NSSAIs in the requested NSSAI.
     *
     * 8.2.7.5 Allowed NSSAI
     *
     * This IE shall be included:
     * a) if:
     *   1) one or more S-NSSAIs in the requested NSSAI of
     *      the REGISTRATION REQUEST message are allowed by the AMF
     *      for a network not supporting NSSAA;
     *   2) one or more S-NSSAIs in the requested NSSAI of
     *      the REGISTRATION REQUEST message are not subject
     *      to network slice-specific authentication and authorization
     *      and are allowed by the AMF; or
     *   3) the network slice-specific authentication and authorization
     *      has been successfully performed for one or more S-NSSAIs in
     *      the requested NSSAI of the REGISTRATION REQUEST message; or
     * b) if:
     *   1) the requested NSSAI was not included in the REGISTRATION
     *      REQUEST message or none of the requested NSSAI are allowed;
     *   2) the network not supporting NSSAA has one or more subscribed
     *      S-NSSAIs marked as default that are available; or
     *   3) the network has one or more subscribed S-NSSAIs marked
     *      as default which are not subject to network slice-specific
     *      authentication and authorization that are available.
     */

    amf_ue->allowed_nssai.num_of_s_nssai = 0;
    amf_ue->rejected_nssai.num_of_s_nssai = 0;

    if (amf_ue->requested_nssai.num_of_s_nssai) {

        if (amf_ue->num_of_slice == 0) {
            ogs_error("[%s] No Slice in Subscription DB", amf_ue->supi);
            return false;
        }

        for (i = 0; i < amf_ue->requested_nssai.num_of_s_nssai; i++) {
            ogs_slice_data_t *slice = NULL;
            ogs_nas_s_nssai_ie_t *requested =
                    &amf_ue->requested_nssai.s_nssai[i];
            ogs_nas_s_nssai_ie_t *allowed =
                    &amf_ue->allowed_nssai.
                        s_nssai[amf_ue->allowed_nssai.num_of_s_nssai];
            ogs_nas_rejected_s_nssai_t *rejected =
                    &amf_ue->rejected_nssai.
                        s_nssai[amf_ue->rejected_nssai.num_of_s_nssai];
            bool ta_supported = false;

            slice = ogs_slice_find_by_s_nssai(
                    amf_ue->slice, amf_ue->num_of_slice,
                    (ogs_s_nssai_t *)requested);
            if (slice)
                ta_supported = gnb_ta_is_supported(gnb,
                        &amf_ue->nr_tai.plmn_id, amf_ue->nr_tai.tac,
                        &slice->s_nssai);

            if (ta_supported == true) {

                allowed->sst = requested->sst;
                allowed->sd.v = requested->sd.v;
                allowed->mapped_hplmn_sst_presence =
                        requested->mapped_hplmn_sst_presence;
                allowed->mapped_hplmn_sst = requested->mapped_hplmn_sst;
                allowed->mapped_hplmn_sd.v = requested->mapped_hplmn_sd.v;

                amf_ue->allowed_nssai.num_of_s_nssai++;

            } else {
                rejected->sst = requested->sst;
                rejected->sd.v = requested->sd.v;

                if (rejected->sd.v != OGS_S_NSSAI_NO_SD_VALUE)
                    rejected->length_of_rejected_s_nssai = 4;
                else
                    rejected->length_of_rejected_s_nssai = 1;

                rejected->cause_value =
                    OGS_NAS_REJECTED_S_NSSAI_NOT_AVIALABLE_IN_PLMN;

                amf_ue->rejected_nssai.num_of_s_nssai++;
            }
        }
    }

    if (!amf_ue->allowed_nssai.num_of_s_nssai) {
        for (i = 0; i < amf_ue->num_of_slice; i++) {
            ogs_slice_data_t *slice = &amf_ue->slice[i];
            ogs_nas_s_nssai_ie_t *allowed =
                &amf_ue->allowed_nssai.
                    s_nssai[amf_ue->allowed_nssai.num_of_s_nssai];

            if (slice->default_indicator == true &&
                gnb_ta_is_supported(gnb,
                    &amf_ue->nr_tai.plmn_id, amf_ue->nr_tai.tac,
                    &slice->s_nssai) == true) {

                allowed->sst = slice->s_nssai.sst;
                allowed->sd.v = slice->s_nssai.sd.v;
                allowed->mapped_hplmn_sst_presence = false;
                allowed->mapped_hplmn_sst = 0;
                allowed->mapped_hplmn_sd.v = OGS_S_NSSAI_NO_SD_VALUE;

                amf_ue->allowed_nssai.num_of_s_nssai++;

            }
        }
    }

    if (!amf_ue->allowed_nssai.num_of_s_nssai) {
        ogs_error("No Allowed-NSSAI");
        ogs_error("    Number of Subscribed S-NSSAI [%d]",
                amf_ue->num_of_slice);
        for (i = 0; i < amf_ue->num_of_slice; i++) {
            ogs_slice_data_t *slice = &amf_ue->slice[i];
            if (slice->default_indicator == true) {
                ogs_error(
                    "        Default S_NSSAI[SST:%d SD:0x%x]",
                    slice->s_nssai.sst, slice->s_nssai.sd.v);
            } else {
                ogs_error(
                    "        S_NSSAI[SST:%d SD:0x%x]",
                    slice->s_nssai.sst, slice->s_nssai.sd.v);
            }
        }
        ogs_error("    Number of Requested NSSAI [%d]",
                amf_ue->requested_nssai.num_of_s_nssai);
        for (i = 0; i < amf_ue->requested_nssai.
                num_of_s_nssai; i++) {
            ogs_error("        PLMN_ID[MCC:%d MNC:%d]",
                    ogs_plmn_id_mcc(&amf_ue->nr_tai.plmn_id),
                    ogs_plmn_id_mnc(&amf_ue->nr_tai.plmn_id));
            ogs_error("        S_NSSAI[SST:%d SD:0x%x]",
                    amf_ue->requested_nssai.s_nssai[i].sst,
                    amf_ue->requested_nssai.s_nssai[i].sd.v);
        }

        ogs_error("    (gNB) Number of TA List [%d]", gnb->num_of_supported_ta_list);
        for (i = 0; i < gnb->num_of_supported_ta_list; i++) {
            ogs_error("        TAC:%d", gnb->supported_ta_list[i].tac.v);
            ogs_error("        Number of BPLMN List [%d]",
                    gnb->supported_ta_list[i].num_of_bplmn_list);
            for (j = 0; j < gnb->supported_ta_list[i].num_of_bplmn_list; j++) {
                ogs_plmn_id_t *plmn_id =
                    &gnb->supported_ta_list[i].bplmn_list[j].plmn_id;
                ogs_error("        PLMN_ID[MCC:%d MNC:%d]",
                        ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc(plmn_id));
                ogs_error("        Number of S_NSSAI [%d]",
                        gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai);
                for (k = 0; k <
                        gnb->supported_ta_list[i].bplmn_list[j].num_of_s_nssai;
                        k++) {
                    ogs_s_nssai_t *s_nssai =
                        &gnb->supported_ta_list[i].bplmn_list[j].s_nssai[k];
                    ogs_error("        S_NSSAI[SST:%d SD:0x%x]",
                            s_nssai->sst, s_nssai->sd.v);
                }
            }
        }

        return false;
    }

    return true;
}

bool amf_ue_is_rat_restricted(amf_ue_t *amf_ue)
{
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_rat_type_e rat;

    ogs_assert(amf_ue);

    rat = amf_ue_rat_type(amf_ue);

    OpenAPI_list_for_each(amf_ue->rat_restrictions, node) {
        if (node->data == (void *)rat) {
            return true;
        }
    }
    return false;
}

void amf_ue_save_to_release_session_list(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    OpenAPI_list_clear(amf_ue->to_release_session_list);

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        bool supported_s_nssai = false;
        int i;
        for (i = 0; i < amf_self()->num_of_plmn_support; i++) {
            int j;
            for (j = 0; j < amf_self()->plmn_support[i].num_of_s_nssai; j++) {
                if (memcmp(&sess->s_nssai,
                        &amf_self()->plmn_support[i].s_nssai[j],
                        sizeof(ogs_s_nssai_t)) == 0) {
                    supported_s_nssai = true;
                    break;
                }
            }
            if (supported_s_nssai)
                break;
        }
        if (!supported_s_nssai) {
            double *psi = ogs_calloc(1, sizeof(*psi));
            ogs_assert(psi);
            *psi = (double)sess->psi;
            OpenAPI_list_add(amf_ue->to_release_session_list, psi);
        }
    }
}

static amf_mbs_context_t *amf_mbs_context_add(void)
{
    amf_mbs_context_t *amf_mbs_context = NULL;

    ogs_pool_alloc(&amf_mbs_context_pool, &amf_mbs_context);
    if (!amf_mbs_context) {
        ogs_error("Maximum number of MBS Contexts[%" PRIu64 "] reached",
                    (unsigned long)ogs_global_conf()->max.mbs.mbs_sessions);
        return NULL;
    }
    memset(amf_mbs_context, 0, sizeof *amf_mbs_context);

    amf_mbs_context->index = ogs_pool_index(&amf_mbs_context_pool, amf_mbs_context);
    ogs_assert(amf_mbs_context->index > 0 && amf_mbs_context->index <= ogs_global_conf()->max.mbs.mbs_sessions);

    // Set mbsContextRef. A copy of the context in another AMF of the AMF set keeps this reference, and the MB-SMF addresses
    // the AMF that took over with it: the reference is made of the start of the NF instance ID of this AMF too, so that it
    // is not the reference of a context of another AMF of the set.
    // Basis: 3GPP TS 23.527 V19.5.0, clause 8.3.2.4.
    if (ogs_sbi_self()->nf_instance && ogs_sbi_self()->nf_instance->id)
        amf_mbs_context->mbs_context_ref = ogs_msprintf("%.8s-%d", ogs_sbi_self()->nf_instance->id, amf_mbs_context->index);
    else
        amf_mbs_context->mbs_context_ref = ogs_msprintf("%d", amf_mbs_context->index);
    ogs_assert(amf_mbs_context->mbs_context_ref);

    ogs_list_add(&self.amf_mbs_context_list, amf_mbs_context);

    ogs_info("[Added] Number of MBS Contexts in AMF is now %d",
            ogs_list_count(&self.amf_mbs_context_list));

    return amf_mbs_context;
}

// Non-static, and paired with amf_mbs_context_find_by_ref() below, so a ContextDelete handler can locate an
// amf_mbs_context_t from the mbsContextRef path segment the DELETE request addresses, and remove it.
void amf_mbs_context_remove(amf_mbs_context_t *amf_mbs_context)
{
    int i;

    ogs_assert(amf_mbs_context);

    /* the AMFs of the AMF set that hold a copy of the context forget it */
    amf_mbs_set_context_ended(amf_mbs_context);

    ogs_list_remove(&self.amf_mbs_context_list, amf_mbs_context);

        // Free the owned copies made in amf_mbs_context_create() (see the note on the copies there).
    if (amf_mbs_context->tmgi.mbs_service_id)
        ogs_free(amf_mbs_context->tmgi.mbs_service_id);
    if (amf_mbs_context->tmgi.expiration_time)
        ogs_free(amf_mbs_context->tmgi.expiration_time);
    if (amf_mbs_context->nid)
        ogs_free(amf_mbs_context->nid);
        // mbs_context_ref is ogs_msprintf()'d in amf_mbs_context_add(), so it is owned here and freed on
        // removal.
    if (amf_mbs_context->mbs_context_ref)
        ogs_free(amf_mbs_context->mbs_context_ref);
    if (amf_mbs_context->mbs_service_area)
        ogs_mbs_service_area_free(amf_mbs_context->mbs_service_area);
    amf_mbs_area_items_free(&amf_mbs_context->area_items);
    amf_mbs_n2_info_remove_all(&amf_mbs_context->pending_n2_info_list);
    if (amf_mbs_context->n2_mbs_sm_request)
        ogs_pkbuf_free(amf_mbs_context->n2_mbs_sm_request);
    if (amf_mbs_context->associated_session_id)
        ogs_free(amf_mbs_context->associated_session_id);
    {
        amf_mbs_gnb_t *involved = NULL, *next = NULL;

        ogs_list_for_each_safe(&amf_mbs_context->involved_gnb_list, next, involved) {
            ogs_list_remove(&amf_mbs_context->involved_gnb_list, involved);
            amf_mbs_gnb_forget_requests(involved);
            ogs_free(involved);
        }
    }
    if (amf_mbs_context->notify_uri)
        ogs_free(amf_mbs_context->notify_uri);
    if (amf_mbs_context->owner_instance_id)
        ogs_free(amf_mbs_context->owner_instance_id);
    for (i = 0; i < amf_mbs_context->num_holders; i++)
        ogs_free(amf_mbs_context->holder_instance_id[i]);
    if (amf_mbs_context->t_response)
        ogs_timer_delete(amf_mbs_context->t_response);
    if (amf_mbs_context->t_reestablish)
        ogs_timer_delete(amf_mbs_context->t_reestablish);

    ogs_pool_free(&amf_mbs_context_pool, amf_mbs_context);

    ogs_info("[Removed] Number of MBS Contexts in AMF is now %d",
            ogs_list_count(&self.amf_mbs_context_list));
}

static void amf_mbs_context_remove_all(void)
{
    amf_mbs_context_t *amf_mbs_context = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.amf_mbs_context_list, next, amf_mbs_context)
        amf_mbs_context_remove(amf_mbs_context);
}

amf_mbs_context_t *amf_mbs_context_create(ogs_tmgi_t *tmgi)
{
    amf_mbs_context_t *amf_mbs_context = NULL;

    ogs_assert(tmgi);

    if ((amf_mbs_context = amf_mbs_context_add()) == NULL) {
        ogs_error("amf_mbs_context_create() failed");
        return NULL;
    }

        // mbs_service_id and expiration_time are char* (ogs_tmgi_t, lib/proto/types.h) and are copied by value
        // here, not by pointer. The `tmgi` argument is a short-lived caller-owned struct whose string fields
        // point into the incoming ContextCreateReqData: ogs_sbi_parse_tmgi() assigns
        // "tmgi->mbs_service_id = Tmgi->mbs_service_id;", a raw pointer. Once
        // amf_namf_handle_mbs_broadcast_context_create() returns and that request data is freed, a pointer copy
        // would leave amf_mbs_context->tmgi.mbs_service_id dangling, and the NGAP
        // BroadcastSessionReleaseRequest built from it later would carry a TMGI the gNB cannot match
        // ("Dropping ... Cause: NGAP MBS Session context does not exist").
    amf_mbs_context->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    amf_mbs_context->tmgi.plmn_id = tmgi->plmn_id;
    if (tmgi->expiration_time)
        amf_mbs_context->tmgi.expiration_time = ogs_strdup(tmgi->expiration_time);

    amf_mbs_context->stream_id = OGS_INVALID_POOL_ID;

    amf_mbs_context->t_response = ogs_timer_add(ogs_app()->timer_mgr,
            amf_timer_mbs_response_expire, OGS_UINT_TO_POINTER(amf_mbs_context->index));
    if (!amf_mbs_context->t_response) {
        ogs_error("ogs_timer_add() failed");
        amf_mbs_context_remove(amf_mbs_context);
        return NULL;
    }

    amf_mbs_context->t_reestablish = ogs_timer_add(ogs_app()->timer_mgr,
            amf_timer_mbs_reestablish_expire, OGS_UINT_TO_POINTER(amf_mbs_context->index));
    if (!amf_mbs_context->t_reestablish) {
        ogs_error("ogs_timer_add() failed");
        amf_mbs_context_remove(amf_mbs_context);
        return NULL;
    }

    return amf_mbs_context;
}

/* Whether two TMGIs name one MBS session: the MBS Service ID is six hexadecimal digits of either case (TS 29.571 Tmgi.mbsServiceId
 * pattern '^[A-Fa-f0-9]{6}$'), so "00001a" and "00001A" are the same one. */
static bool amf_mbs_tmgi_same(const ogs_tmgi_t *a, const ogs_tmgi_t *b)
{
    return a->mbs_service_id && b->mbs_service_id &&
        strcasecmp(a->mbs_service_id, b->mbs_service_id) == 0 &&
        memcmp(&a->plmn_id, &b->plmn_id, sizeof(a->plmn_id)) == 0;
}

/*
 * Whether two MBS Session IDs are one: the same TMGI and the same NID, or both without one (the NID is 11 hexadecimal digits of
 * either case, TS 29.571 Nid pattern '^[A-Fa-f0-9]{11}$'). The TMGI of an SNPN and the TMGI alone are two MBS sessions.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.1.
 */
bool amf_mbs_session_id_same(const ogs_tmgi_t *tmgi_a, const char *nid_a, const ogs_tmgi_t *tmgi_b, const char *nid_b)
{
    if (!amf_mbs_tmgi_same(tmgi_a, tmgi_b))
        return false;
    if (!nid_a || !nid_b)
        return !nid_a && !nid_b;
    return strcasecmp(nid_a, nid_b) == 0;
}

/* Sets the NID of the context (NULL for none); false when it could not be copied */
bool amf_mbs_context_set_nid(amf_mbs_context_t *amf_mbs_context, const char *nid)
{
    char *copy = NULL;

    ogs_assert(amf_mbs_context);

    if (nid) {
        copy = ogs_strdup(nid);
        if (!copy)
            return false;
    }
    if (amf_mbs_context->nid)
        ogs_free(amf_mbs_context->nid);
    amf_mbs_context->nid = copy;

    return true;
}

/* Whether the context serves the Area Session ID: it is one of the Area Session IDs of its service areas */
static bool amf_mbs_context_serves_area_session(const amf_mbs_context_t *amf_mbs_context, uint16_t area_session_id)
{
    amf_mbs_area_item_t *item = NULL;

    ogs_list_for_each(&amf_mbs_context->area_items, item) {
        if (item->area_session_id == area_session_id)
            return true;
    }

    return false;
}

/*
 * The context that a ContextCreate request of the MBS session \p tmgi and \p nid (NULL for none) with the
 * \p num_area_session_ids Area Session IDs \p area_session_ids is for: the one that already holds the session, so that a
 * retried or duplicate ContextCreate does not allocate a second one (it would consume another slot of the fixed-size pool and
 * orphan the earlier context: the consumer tracks only the last mbsContextRef it received, so it could never reach the earlier
 * one through ContextRelease). NULL when there is none.
 *
 * The context of an MBS session with Location dependent Broadcast service is the one of an Area Session ID: a request for
 * an Area Session ID that no context of the MBS session serves is the request for another context, and the contexts of the
 * others are not its business. A request without Area Session IDs (a location independent service), and a context that
 * serves none, are for the one context of the MBS session. The MBS session is the TMGI and the NID: the TMGI of an SNPN and
 * the TMGI alone are two MBS sessions.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.6.2.2; 3GPP TS 29.571 V19.8.0, clause 5.9.4.1.
 */
amf_mbs_context_t *amf_mbs_context_find_by_session(
        const ogs_tmgi_t *tmgi, const char *nid, const uint16_t *area_session_ids, int num_area_session_ids)
{
    amf_mbs_context_t *amf_mbs_context = NULL;
    int i;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    ogs_list_for_each(&self.amf_mbs_context_list, amf_mbs_context) {
        /* a copy of the context of another AMF of the AMF set is no context of the requests that this AMF is given */
        if (amf_mbs_context->standby ||
                !amf_mbs_session_id_same(&amf_mbs_context->tmgi, amf_mbs_context->nid, tmgi, nid))
            continue;
        if (!amf_mbs_context->location_dependent || num_area_session_ids == 0)
            return amf_mbs_context;
        for (i = 0; i < num_area_session_ids; i++) {
            if (amf_mbs_context_serves_area_session(amf_mbs_context, area_session_ids[i]))
                return amf_mbs_context;
        }
    }

    return NULL;
}

/*
 * Whether another context of the MBS session of \p amf_mbs_context serves one of the Area Session IDs of \p items (the
 * amf_mbs_area_item_t of an update): giving the context those IDs would make two contexts of one Area Session ID. The MBS
 * session is the TMGI and the NID, as for amf_mbs_context_find_by_session().
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.6.2.2.
 */
bool amf_mbs_context_area_sessions_taken(const amf_mbs_context_t *amf_mbs_context, ogs_list_t *items)
{
    amf_mbs_context_t *other = NULL;
    amf_mbs_area_item_t *item = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(items);

    ogs_list_for_each(&self.amf_mbs_context_list, other) {
        if (other == amf_mbs_context || other->standby ||
                !amf_mbs_session_id_same(&other->tmgi, other->nid, &amf_mbs_context->tmgi, amf_mbs_context->nid))
            continue;
        ogs_list_for_each(items, item) {
            if (amf_mbs_context_serves_area_session(other, item->area_session_id))
                return true;
        }
    }

    return false;
}

/*
 * The context that a message of the NG-RAN node \p gnb about the MBS session \p tmgi and \p nid (NULL for none) is for. The
 * messages of the NG-RAN node name the MBS session and not the Area Session ID, so when the session has several contexts (one
 * for each Area Session ID of a location dependent service) the context is the one of the node: the one it owes an answer for
 * (a Setup, Modification or Release Request sent to it that it has not answered), and then the one it is involved in; of
 * equals, the one created first, as the node answers in the order it was asked. NULL when the session has no context.
 * Basis: 3GPP TS 29.518 V19.8.0, clause 5.6.2.2; 3GPP TS 38.413 V19.4.0, clause 9.3.1.206.
 */
amf_mbs_context_t *amf_mbs_context_find_for_gnb(const ogs_tmgi_t *tmgi, const char *nid, amf_gnb_t *gnb)
{
    amf_mbs_context_t *amf_mbs_context = NULL, *best = NULL;
    int best_rank = -1;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);
    ogs_assert(gnb);

    ogs_list_for_each(&self.amf_mbs_context_list, amf_mbs_context) {
        amf_mbs_gnb_t *involved = NULL;
        int rank = 0;

        if (amf_mbs_context->standby ||
                !amf_mbs_session_id_same(&amf_mbs_context->tmgi, amf_mbs_context->nid, tmgi, nid))
            continue;

        involved = amf_mbs_context_find_involved_gnb(amf_mbs_context, gnb);
        if (involved) {
            rank = 1;
            if (!ogs_list_empty(&involved->request_list) || involved->release_sent || involved->area_release_pending ||
                    (involved->release_required && !involved->released))
                rank = 2;
        }
        if (rank > best_rank) {
            best = amf_mbs_context;
            best_rank = rank;
        }
    }

    return best;
}

/* Whether the gNB of \p involved goes on holding the session for a context: no release of it is under way and it holds it */
static bool amf_mbs_context_goes_on_in_gnb(amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb)
{
    amf_mbs_gnb_t *involved = amf_mbs_context_find_involved_gnb(amf_mbs_context, gnb);

    return involved && !involved->release_sent && amf_mbs_gnb_holds_session(involved);
}

/*
 * Whether \p gnb has the MBS session of \p amf_mbs_context for the Area Session IDs of another context too: only the contexts
 * of a location dependent service share a session (TS 29.518 V19.8.0 clause 5.6.2.2: "There shall be only one broadcast MBS
 * session context per MBS session, or per MBS session and Area Session ID for an MBS session with Location dependent Broadcast
 * service."). The NG-RAN node has one broadcast MBS session for the MBS Session ID, so what it is asked for one context is a
 * modification of the session that it has.
 */
bool amf_mbs_context_shares_gnb(const amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb)
{
    amf_mbs_context_t *other = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(gnb);

    if (!amf_mbs_context->location_dependent)
        return false;

    ogs_list_for_each(&self.amf_mbs_context_list, other) {
        if (other == amf_mbs_context || other->standby || !other->location_dependent ||
                !amf_mbs_session_id_same(&other->tmgi, other->nid, &amf_mbs_context->tmgi, amf_mbs_context->nid))
            continue;
        if (amf_mbs_context_goes_on_in_gnb(other, gnb))
            return true;
    }

    return false;
}

/*
 * The Area Session IDs with their MBS service areas that \p gnb has for the other contexts of the MBS session of
 * \p amf_mbs_context, after those of the context itself when \p own: the MBS Service Area IE of a Modification Request
 * replaces the service area of the session in the NG-RAN node, so it names the areas of every context the node serves.
 * The areas of \p items stay with their contexts: amf_mbs_context_areas_in_gnb_free() empties it.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 8.17.2.2 and 9.3.1.208.
 */
void amf_mbs_context_areas_in_gnb(
        const amf_mbs_context_t *amf_mbs_context, amf_gnb_t *gnb, bool own, ogs_list_t *items)
{
    amf_mbs_context_t *other = NULL;
    amf_mbs_area_item_t *item = NULL, *copy = NULL;

    ogs_assert(amf_mbs_context);
    ogs_assert(gnb);
    ogs_assert(items);

    ogs_list_init(items);
    if (own) {
        ogs_list_for_each(&amf_mbs_context->area_items, item) {
            copy = ogs_memdup(item, sizeof(*item));
            ogs_assert(copy);
            ogs_list_add(items, copy);
        }
    }
    ogs_list_for_each(&self.amf_mbs_context_list, other) {
        if (other == amf_mbs_context || other->standby || !other->location_dependent ||
                !amf_mbs_session_id_same(&other->tmgi, other->nid, &amf_mbs_context->tmgi, amf_mbs_context->nid) ||
                !amf_mbs_context_goes_on_in_gnb(other, gnb))
            continue;
        ogs_list_for_each(&other->area_items, item) {
            copy = ogs_memdup(item, sizeof(*item));
            ogs_assert(copy);
            ogs_list_add(items, copy);
        }
    }
}

void amf_mbs_context_areas_in_gnb_free(ogs_list_t *items)
{
    amf_mbs_area_item_t *item = NULL, *next = NULL;

    ogs_assert(items);

    ogs_list_for_each_safe(items, next, item) {
        ogs_list_remove(items, item);
        ogs_free(item);
    }
}

/*
 * The context that the answer of the NG-RAN node \p gnb to a Broadcast Session Setup or Modification Request (\p type) about
 * the MBS session \p tmgi and \p nid (NULL for none) is for. The answer names the MBS session and no Area Session ID, so
 * with several contexts for the session it is the one of the oldest request of \p type that the node has not answered, whatever
 * the order in which the contexts were created: the node answers in the order it was asked. When the node owes no such
 * answer, the context that amf_mbs_context_find_for_gnb() gives.
 * Basis: 3GPP TS 38.413 V19.4.0, clause 9.2.16.5 and 9.3.1.206; 3GPP TS 29.518 V19.8.0, clause 5.6.2.2.
 */
amf_mbs_context_t *amf_mbs_context_find_awaiting(
        const ogs_tmgi_t *tmgi, const char *nid, amf_gnb_t *gnb, amf_mbs_request_e type)
{
    amf_mbs_context_t *amf_mbs_context = NULL, *found = NULL;
    uint64_t order = UINT64_MAX;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);
    ogs_assert(gnb);

    ogs_list_for_each(&self.amf_mbs_context_list, amf_mbs_context) {
        amf_mbs_gnb_t *involved = NULL;
        amf_mbs_gnb_request_t *request = NULL;

        if (amf_mbs_context->standby ||
                !amf_mbs_session_id_same(&amf_mbs_context->tmgi, amf_mbs_context->nid, tmgi, nid))
            continue;
        involved = amf_mbs_context_find_involved_gnb(amf_mbs_context, gnb);
        if (!involved)
            continue;
        ogs_list_for_each(&involved->request_list, request) {
            if (request->type == type && request->order < order) {
                order = request->order;
                found = amf_mbs_context;
            }
        }
    }

    return found ? found : amf_mbs_context_find_for_gnb(tmgi, nid, gnb);
}

// Locates the context a DELETE addresses by its mbsContextRef
// (/namf-mbs-bc/v1/mbs-contexts/{mbsContextRef}, TS 29.518 cl.5.6.2.4), so it can be released.
amf_mbs_context_t *amf_mbs_context_find_by_ref(const char *mbs_context_ref)
{
    amf_mbs_context_t *amf_mbs_context = NULL;

    ogs_assert(mbs_context_ref);

    ogs_list_for_each(&self.amf_mbs_context_list, amf_mbs_context) {
        if (amf_mbs_context->mbs_context_ref &&
                strcmp(amf_mbs_context->mbs_context_ref, mbs_context_ref) == 0)
            return amf_mbs_context;
    }

    return NULL;
}

amf_mbs_context_t *amf_mbs_context_find_by_index(uint32_t index)
{
    amf_mbs_context_t *amf_mbs_context = NULL;

    ogs_list_for_each(&self.amf_mbs_context_list, amf_mbs_context) {
        if (amf_mbs_context->index == index)
            return amf_mbs_context;
    }

    return NULL;
}

// Finds the first context of a TMGI, whatever its NID. A TMGI may have several contexts, one for each Area Session ID of a location
// dependent service and one for each NID; see amf_mbs_context_find_by_session() for the one a ContextCreate is for, and
// amf_mbs_context_find_for_gnb() for the one a message of an NG-RAN node is for.
amf_mbs_context_t *amf_mbs_context_find_by_tmgi(const ogs_tmgi_t *tmgi)
{
    amf_mbs_context_t *amf_mbs_context = NULL;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    ogs_list_for_each(&self.amf_mbs_context_list, amf_mbs_context) {
        if (!amf_mbs_context->standby && amf_mbs_tmgi_same(&amf_mbs_context->tmgi, tmgi))
            return amf_mbs_context;
    }

    return NULL;
}

/*
 * TS 23.247 V18.8.0 cl.7.2.1.4's own shared-delivery tracking, per (multicast MBS session, NG-RAN node)
 * pair (context.h's own comment on amf_mbs_multicast_gnb_context_t explains why this is not a reuse of
 * amf_mbs_context_t above). area_session_id disambiguates location-dependent sessions, which track
 * shared delivery separately per area (cl.7.2.1.4 note 2 and step 1's own "For location dependent
 * services..." sentence); has_area_session_id false means a non-location-dependent session, matched only
 * against other non-location-dependent entries for the same TMGI.
 */
/* Whether two NIDs (NULL for none) are the same: both absent, or the same hexadecimal digits in either case.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.1. */
bool amf_mbs_nid_same(const char *a, const char *b)
{
    if (!a || !b)
        return !a && !b;
    return strcasecmp(a, b) == 0;
}

static bool __multicast_gnb_context_is_session(
        const amf_mbs_multicast_gnb_context_t *ctx,
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id)
{
    if (!ctx->tmgi.mbs_service_id) return false;
    /* TS 29.571 V19.8.0 table 5.9.4.2-1: the characters of the MBS Service ID are "0" to "9", "a" to "f" or "A" to "F": the NGAP
     * message gives the number and the AMF writes its digits in upper case, an SBI request may have them in either */
    if (strcasecmp(ctx->tmgi.mbs_service_id, tmgi->mbs_service_id) != 0) return false;
    if (memcmp(&ctx->tmgi.plmn_id, &tmgi->plmn_id, sizeof(tmgi->plmn_id)) != 0) return false;
    /* the NID is part of the identity of an MBS session in an SNPN: the same TMGI of another SNPN is another session */
    if (!amf_mbs_nid_same(ctx->nid, nid)) return false;
    if (ctx->has_area_session_id != has_area_session_id) return false;
    if (has_area_session_id && ctx->area_session_id != area_session_id) return false;
    return true;
}

static bool __multicast_gnb_context_matches(
        const amf_mbs_multicast_gnb_context_t *ctx,
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, const amf_gnb_t *gnb)
{
    if (!__multicast_gnb_context_is_session(ctx, tmgi, nid, has_area_session_id, area_session_id)) return false;
    /* the node by its Global RAN Node ID, as for the records of a Broadcast context (amf_mbs_gnb_has_ran_id()) */
    if (ctx->ran_gnb_id_bit_length != gnb->gnb_id_bit_length) return false;
    if (memcmp(&ctx->ran_plmn_id, &gnb->plmn_id, sizeof(ogs_plmn_id_t)) != 0) return false;
    if (memcmp(ctx->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(gnb->gnb_id_buf)) != 0) return false;
    return true;
}

amf_mbs_multicast_gnb_context_t *amf_mbs_multicast_gnb_context_find(
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, const amf_gnb_t *gnb)
{
    amf_mbs_multicast_gnb_context_t *ctx = NULL;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);
    ogs_assert(gnb);

    ogs_list_for_each(&self.amf_mbs_multicast_gnb_context_list, ctx) {
        if (__multicast_gnb_context_matches(ctx, tmgi, nid, has_area_session_id, area_session_id, gnb))
            return ctx;
    }

    return NULL;
}

amf_mbs_multicast_gnb_context_t *amf_mbs_multicast_gnb_context_create(
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, const amf_gnb_t *gnb)
{
    amf_mbs_multicast_gnb_context_t *ctx = NULL;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);
    ogs_assert(gnb);

    // Same dedup reasoning as amf_mbs_context_create()'s own TMGI check above: a retried Distribution
    // Setup Request for the same (session, gNB, area) must not leak a second pool slot. The node that connects
    // anew sets the session up again over its new association.
    ctx = amf_mbs_multicast_gnb_context_find(tmgi, nid, has_area_session_id, area_session_id, gnb);
    if (ctx && ctx->leaving) {
        ogs_error("MBS Multicast gNB Context[%s]: the node is still leaving the shared delivery",
                tmgi->mbs_service_id);
        return NULL;
    }
    if (ctx) {
        ctx->gnb_id = gnb->id;
        return ctx;
    }

    // ogs_pool_id_calloc(), not ogs_pool_alloc()+memset() -- see context.h's own comment on this
    // struct's `id` field for why (it must survive an async SBI round trip).
    ogs_pool_id_calloc(&amf_mbs_multicast_gnb_context_pool, &ctx);
    if (!ctx) {
        ogs_error("Maximum number of MBS Multicast gNB Contexts[%lu] reached",
                (unsigned long)(ogs_global_conf()->max.mbs.mbs_sessions * ogs_global_conf()->max.peer));
        return NULL;
    }

    ctx->sbi.type = OGS_SBI_OBJ_MBS_MULTICAST_GNB_TYPE;
    ctx->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ctx->tmgi.plmn_id = tmgi->plmn_id;
    ctx->nid = nid ? ogs_strdup(nid) : NULL;
    ctx->has_area_session_id = has_area_session_id;
    ctx->area_session_id = area_session_id;
    ctx->gnb_id = gnb->id;
    ctx->ran_plmn_id = gnb->plmn_id;
    memcpy(ctx->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(ctx->ran_gnb_id_buf));
    ctx->ran_gnb_id_bit_length = gnb->gnb_id_bit_length;

    ogs_list_add(&self.amf_mbs_multicast_gnb_context_list, ctx);

    ogs_info("[Added] Number of MBS Multicast gNB Contexts in AMF is now %d",
            ogs_list_count(&self.amf_mbs_multicast_gnb_context_list));

    return ctx;
}

bool amf_mbs_multicast_gnb_context_release(
        const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id, const amf_gnb_t *gnb)
{
    amf_mbs_multicast_gnb_context_t *ctx = NULL;

    ogs_assert(tmgi);
    ogs_assert(gnb);

    if (!tmgi->mbs_service_id)
        return false;
    ctx = amf_mbs_multicast_gnb_context_find(tmgi, nid, has_area_session_id, area_session_id, gnb);
    if (!ctx)
        return false;

    amf_mbs_multicast_gnb_context_remove(ctx);
    return true;
}

/* TS 23.247 V19.3.0 clause 7.2.2.4: "If it is the last RAN node controlled by the AMF serving the multicast MBS session
 * identified by the MBS Session ID or both the MBS Session ID and Area Session ID (if exists), the leave indication is
 * included." A node still leaving has already told the MB-SMF. */
bool amf_mbs_multicast_gnb_context_is_last(const amf_mbs_multicast_gnb_context_t *ctx)
{
    amf_mbs_multicast_gnb_context_t *other = NULL;

    ogs_assert(ctx);
    ogs_assert(ctx->tmgi.mbs_service_id);

    ogs_list_for_each(&self.amf_mbs_multicast_gnb_context_list, other) {
        if (other == ctx || other->leaving)
            continue;
        if (__multicast_gnb_context_is_session(
                    other, &ctx->tmgi, ctx->nid, ctx->has_area_session_id, ctx->area_session_id))
            return false;
    }
    return true;
}

/*
 * The setup of the shared delivery of a Multicast session cannot go on (no Nmbsmf_MBSSession producer, no answer):
 * the gNB that asked is told with a DISTRIBUTION SETUP FAILURE, TS 38.413 clause 8.18.1.3 ("the AMF shall respond with
 * the DISTRIBUTION SETUP FAILURE message to the NG-RAN node with an appropriate cause value."), and the record goes.
 * A release has no failure message (TS 38.413 V19.4.0 clause 8.18.2.3: "Not applicable."): it is answered all the same.
 */
void amf_mbs_multicast_gnb_context_fail_update(amf_mbs_multicast_gnb_context_t *ctx)
{
    amf_gnb_t *gnb = NULL;

    ogs_assert(ctx);

    if (ctx->leaving) {
        amf_mbs_multicast_gnb_context_end_release(ctx);
        return;
    }

    gnb = amf_gnb_find_by_id(ctx->gnb_id);
    if (gnb)
        ngap_send_distribution_setup_failure(
                gnb, &ctx->tmgi, ctx->nid, NGAP_Cause_PR_misc, NGAP_CauseMisc_unspecified);
    else
        ogs_warn("MBS Multicast gNB Context: gNB already gone, no Distribution Setup Failure sent");

    amf_mbs_multicast_gnb_context_remove(ctx);
}

/* The AMF removes the information of the RAN node and answers it (steps 6 and 7 of TS 23.247 V19.3.0 clause 7.2.2.4) */
void amf_mbs_multicast_gnb_context_end_release(amf_mbs_multicast_gnb_context_t *ctx)
{
    amf_gnb_t *gnb = NULL;

    ogs_assert(ctx);

    gnb = amf_gnb_find_by_id(ctx->gnb_id);
    if (gnb)
        ngap_send_distribution_release_response(gnb, &ctx->tmgi, ctx->nid, ctx->has_area_session_id, ctx->area_session_id);
    else
        ogs_warn("MBS Multicast gNB Context[%s]: gNB already gone, no Distribution Release Response sent",
                ctx->tmgi.mbs_service_id);

    amf_mbs_multicast_gnb_context_remove(ctx);
}

amf_mbs_multicast_gnb_context_t *amf_mbs_multicast_gnb_context_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&amf_mbs_multicast_gnb_context_pool, id);
}

void amf_mbs_multicast_gnb_context_remove(amf_mbs_multicast_gnb_context_t *ctx)
{
    ogs_assert(ctx);

    ogs_list_remove(&self.amf_mbs_multicast_gnb_context_list, ctx);

    if (ctx->tmgi.mbs_service_id)
        ogs_free(ctx->tmgi.mbs_service_id);
    if (ctx->tmgi.expiration_time)
        ogs_free(ctx->tmgi.expiration_time);
    if (ctx->nid)
        ogs_free(ctx->nid);
    if (ctx->n2_transfer)
        ogs_pkbuf_free(ctx->n2_transfer);

    // Same pattern as amf_sess_remove()'s own "Free SBI object memory" step.
    if (ogs_list_count(&ctx->sbi.xact_list))
        ogs_error("MBS Multicast gNB Context transaction [%d]",
                ogs_list_count(&ctx->sbi.xact_list));
    ogs_sbi_object_free(&ctx->sbi);

    ogs_pool_id_free(&amf_mbs_multicast_gnb_context_pool, ctx);

    ogs_info("[Removed] Number of MBS Multicast gNB Contexts in AMF is now %d",
            ogs_list_count(&self.amf_mbs_multicast_gnb_context_list));
}

static void amf_mbs_multicast_gnb_context_remove_all(void)
{
    amf_mbs_multicast_gnb_context_t *ctx = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.amf_mbs_multicast_gnb_context_list, next, ctx)
        amf_mbs_multicast_gnb_context_remove(ctx);
}

static bool pending_is_node(const amf_mbs_comm_pending_t *pending, const amf_gnb_t *gnb)
{
    return pending->ran_gnb_id_bit_length == gnb->gnb_id_bit_length &&
        memcmp(&pending->ran_plmn_id, &gnb->plmn_id, sizeof(ogs_plmn_id_t)) == 0 &&
        memcmp(pending->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(gnb->gnb_id_buf)) == 0;
}

static bool pending_is_session(const amf_mbs_comm_pending_t *pending, const ogs_tmgi_t *tmgi, const char *nid)
{
    return pending->tmgi.mbs_service_id && tmgi->mbs_service_id &&
        strcasecmp(pending->tmgi.mbs_service_id, tmgi->mbs_service_id) == 0 &&
        memcmp(&pending->tmgi.plmn_id, &tmgi->plmn_id, sizeof(tmgi->plmn_id)) == 0 &&
        amf_mbs_nid_same(pending->nid, nid);
}

void amf_mbs_comm_pending_remove(amf_mbs_comm_pending_t *pending)
{
    ogs_assert(pending);

    ogs_list_remove(&self.amf_mbs_comm_pending_list, pending);
    if (pending->tmgi.mbs_service_id)
        ogs_free(pending->tmgi.mbs_service_id);
    if (pending->tmgi.expiration_time)
        ogs_free(pending->tmgi.expiration_time);
    if (pending->nid)
        ogs_free(pending->nid);
    if (pending->notify_uri)
        ogs_free(pending->notify_uri);
    if (pending->notify_correlation_id)
        ogs_free(pending->notify_correlation_id);
    ogs_free(pending);
}

static void amf_mbs_comm_pending_remove_all(void)
{
    amf_mbs_comm_pending_t *pending = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.amf_mbs_comm_pending_list, next, pending)
        amf_mbs_comm_pending_remove(pending);
}

void amf_mbs_comm_pending_set(const ogs_tmgi_t *tmgi, const char *nid, bool has_area_session_id, uint16_t area_session_id,
        const amf_gnb_t *gnb, const char *notify_uri, const char *notify_correlation_id)
{
    amf_mbs_comm_pending_t *pending = NULL, *next = NULL;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);
    ogs_assert(gnb);
    ogs_assert(notify_uri);

    ogs_list_for_each_safe(&self.amf_mbs_comm_pending_list, next, pending)
        if (pending_is_session(pending, tmgi, nid) && pending_is_node(pending, gnb) &&
                pending->has_area_session_id == has_area_session_id &&
                (!has_area_session_id || pending->area_session_id == area_session_id))
            amf_mbs_comm_pending_remove(pending);

    pending = ogs_calloc(1, sizeof(*pending));
    ogs_assert(pending);
    pending->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    pending->tmgi.plmn_id = tmgi->plmn_id;
    pending->nid = nid ? ogs_strdup(nid) : NULL;
    pending->has_area_session_id = has_area_session_id;
    pending->area_session_id = area_session_id;
    pending->ran_plmn_id = gnb->plmn_id;
    memcpy(pending->ran_gnb_id_buf, gnb->gnb_id_buf, sizeof(pending->ran_gnb_id_buf));
    pending->ran_gnb_id_bit_length = gnb->gnb_id_bit_length;
    pending->notify_uri = ogs_strdup(notify_uri);
    pending->notify_correlation_id = notify_correlation_id ? ogs_strdup(notify_correlation_id) : NULL;
    ogs_assert(pending->tmgi.mbs_service_id && pending->notify_uri);
    ogs_list_add(&self.amf_mbs_comm_pending_list, pending);
}

amf_mbs_comm_pending_t *amf_mbs_comm_pending_find(const ogs_tmgi_t *tmgi, const char *nid, const amf_gnb_t *gnb)
{
    amf_mbs_comm_pending_t *pending = NULL, *found = NULL;

    ogs_assert(tmgi);
    ogs_assert(gnb);

    /* the list is in the order of the requests: the last one that matches is the latest */
    ogs_list_for_each(&self.amf_mbs_comm_pending_list, pending)
        if (pending_is_session(pending, tmgi, nid) && pending_is_node(pending, gnb))
            found = pending;

    return found;
}

amf_mbs_comm_transfer_t *amf_mbs_comm_transfer_add(ogs_pool_id_t stream_id, const ogs_tmgi_t *tmgi, const char *nid,
        bool has_area_session_id, uint16_t area_session_id, OpenAPI_mbs_ngap_ie_type_e ngap_ie_type)
{
    static uint32_t last_id;
    amf_mbs_comm_transfer_t *transfer = NULL;

    ogs_assert(tmgi);
    ogs_assert(tmgi->mbs_service_id);

    transfer = ogs_calloc(1, sizeof(*transfer));
    ogs_assert(transfer);
    transfer->id = ++last_id;
    transfer->timer = ogs_timer_add(
            ogs_app()->timer_mgr, amf_timer_mbs_transfer_expire, OGS_UINT_TO_POINTER(transfer->id));
    ogs_assert(transfer->timer);
    transfer->stream_id = stream_id;
    transfer->has_area_session_id = has_area_session_id;
    transfer->area_session_id = area_session_id;
    transfer->tmgi.mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    ogs_assert(transfer->tmgi.mbs_service_id);
    transfer->tmgi.plmn_id = tmgi->plmn_id;
    transfer->nid = nid ? ogs_strdup(nid) : NULL;
    transfer->ngap_ie_type = ngap_ie_type;
    transfer->max_num_of_awaited = ogs_list_count(&self.gnb_list);
    if (transfer->max_num_of_awaited) {
        transfer->awaited = ogs_calloc(transfer->max_num_of_awaited, sizeof(*transfer->awaited));
        ogs_assert(transfer->awaited);
    }
    ogs_list_add(&self.amf_mbs_comm_transfer_list, transfer);
    return transfer;
}

amf_mbs_comm_transfer_t *amf_mbs_comm_transfer_find_by_id(uint32_t id)
{
    amf_mbs_comm_transfer_t *transfer = NULL;

    ogs_list_for_each(&self.amf_mbs_comm_transfer_list, transfer)
        if (transfer->id == id)
            return transfer;
    return NULL;
}

void amf_mbs_comm_transfer_remove(amf_mbs_comm_transfer_t *transfer)
{
    ogs_assert(transfer);

    ogs_list_remove(&self.amf_mbs_comm_transfer_list, transfer);
    ogs_timer_delete(transfer->timer);
    ogs_free(transfer->tmgi.mbs_service_id);
    if (transfer->nid)
        ogs_free(transfer->nid);
    if (transfer->awaited)
        ogs_free(transfer->awaited);
    if (transfer->failures) {
        OpenAPI_lnode_t *node = NULL;

        OpenAPI_list_for_each(transfer->failures, node)
            OpenAPI_ran_failure_free(node->data);
        OpenAPI_list_free(transfer->failures);
    }
    ogs_free(transfer);
}

static void amf_mbs_comm_transfer_remove_all(void)
{
    amf_mbs_comm_transfer_t *transfer = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.amf_mbs_comm_transfer_list, next, transfer)
        amf_mbs_comm_transfer_remove(transfer);
}
