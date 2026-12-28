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

/* The paging of the UEs of a multicast MBS session that is activated, TS 23.247 V19.3.0 clause 7.2.5.2 step 5 */

#include "group-paging.h"
#include "ngap-path.h"

/* The idle UEs of the group in one Registration Area, and the TAIs of that area to page them in */
typedef struct idle_ues_s {
    ogs_lnode_t     lnode;

    int             index;          /* that of served_tai; -1: none */
    ogs_5gs_tai_t   *tai;
    int             num_of_tai;
    amf_ue_t        **ue;
    int             num_of_ue, max_num_of_ue;
} idle_ues_t;

static void idle_ues_find(const amf_mbs_group_paging_t *paging, ogs_list_t *list);
static void idle_ues_free(ogs_list_t *list);
static bool area_has_tai(const ogs_mbs_service_area_t *area, const ogs_5gs_tai_t *tai);
static bool gnb_supports_mbs(const amf_gnb_t *gnb);
static int page_group(amf_gnb_t *gnb, const amf_mbs_group_paging_t *paging, const ogs_list_t *list);
static int page_each_ue(amf_gnb_t *gnb, const amf_mbs_group_paging_t *paging, const ogs_list_t *list);

static bool list_has(const uint8_t *list, int num, int value);

/*
 * TS 23.247 V19.3.0 clause 6.12: "The AMF may take the received ARP and 5QI into consideration in paging differentiation."
 * [Implementation-defined] Jaime (UPV): by them the operator sets how many times the group is paged and how long the AMF
 * waits each time. MULTICAST GROUP PAGING has no priority: that of the ARP is in the PAGING of the nodes without MBS.
 */
void amf_group_paging_set_strategy(amf_mbs_group_paging_t *paging, int arp, int five_qi)
{
    int i;

    ogs_assert(paging);

    paging->max_retry_count = amf_timer_cfg(AMF_TIMER_MBS_GROUP_PAGING)->max_count;
    paging->interval = amf_timer_cfg(AMF_TIMER_MBS_GROUP_PAGING)->duration;
    if (arp >= 1 && arp <= AMF_MAX_ARP_PRIORITY_LEVEL)
        paging->priority = amf_self()->mbs_paging_priority[arp];

    for (i = 0; i < amf_self()->num_of_mbs_paging_strategy; i++) {
        const struct amf_mbs_paging_strategy_s *strategy = &amf_self()->mbs_paging_strategy[i];

        if (!list_has(strategy->arp, strategy->num_of_arp, arp) ||
            !list_has(strategy->five_qi, strategy->num_of_5qi, five_qi))
            continue;
        paging->max_retry_count = strategy->attempts - 1;
        paging->interval = strategy->interval;
        return;
    }
}

/* An empty list has any value */
static bool list_has(const uint8_t *list, int num, int value)
{
    int i;

    for (i = 0; i < num; i++)
        if (list[i] == value)
            return true;
    return num == 0;
}

bool amf_group_paging_send(const amf_mbs_group_paging_t *paging)
{
    ogs_list_t list;
    amf_gnb_t *gnb = NULL;
    int sent = 0;
    bool somebody;

    ogs_assert(paging);

    idle_ues_find(paging, &list);
    somebody = !ogs_list_empty(&list);
    if (somebody)
        ogs_list_for_each(&amf_self()->gnb_list, gnb)
            sent += gnb_supports_mbs(gnb) ? page_group(gnb, paging, &list) : page_each_ue(gnb, paging, &list);
    idle_ues_free(&list);

    if (somebody && !sent)
        ogs_warn("Multicast Group Paging: no gNB in the paging area");
    return !somebody || sent;
}

/* "the AMF figures out the paging area covering all the registration areas of those UE(s), which need to be paged. The
 * paging area needs to be further restricted to be within the MBS service area if received in step 3." */
static void idle_ues_find(const amf_mbs_group_paging_t *paging, ogs_list_t *list)
{
    amf_ue_t *amf_ue = NULL;
    idle_ues_t *ues = NULL;
    int index, i, num;

    ogs_list_init(list);
    while ((amf_ue = amf_mbs_group_paging_next_idle_ue(paging, amf_ue))) {
        index = amf_find_served_tai(&amf_ue->nr_tai);
        ogs_list_for_each(list, ues)
            if (index >= 0 && ues->index == index)
                break;
        if (!ues) {
            ues = ogs_calloc(1, sizeof(*ues));
            ogs_assert(ues);
            ues->index = index;
            ues->tai = ogs_calloc(AMF_MAX_NUM_OF_RA_TAI, sizeof(*ues->tai));
            ogs_assert(ues->tai);
            num = amf_registration_area_tai(amf_ue, ues->tai, AMF_MAX_NUM_OF_RA_TAI);
            for (i = 0; i < num; i++)
                if (area_has_tai(paging->area, &ues->tai[i]))
                    ues->tai[ues->num_of_tai++] = ues->tai[i];
            ogs_list_add(list, ues);
        }
        if (ues->num_of_ue == ues->max_num_of_ue) {
            ues->max_num_of_ue = ues->max_num_of_ue ? 2 * ues->max_num_of_ue : 16;
            ues->ue = ogs_realloc(ues->ue, ues->max_num_of_ue * sizeof(*ues->ue));
            ogs_assert(ues->ue);
        }
        ues->ue[ues->num_of_ue++] = amf_ue;
    }
}

static void idle_ues_free(ogs_list_t *list)
{
    idle_ues_t *ues = NULL, *next = NULL;

    ogs_list_for_each_safe(list, next, ues) {
        ogs_list_remove(list, ues);
        ogs_free(ues->tai);
        ogs_free(ues->ue);
        ogs_free(ues);
    }
}

/* Whether the tracking area has part of the MBS service area. All do for a session without one, and for one that only has
 * NR NTN Intended Service Areas, which the AMF does not look into (TS 29.571 V19.8.0 clause 5.9.4.4). */
static bool area_has_tai(const ogs_mbs_service_area_t *area, const ogs_5gs_tai_t *tai)
{
    ogs_tai_t *area_tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;

#define IS_TAI(__tAI) \
    ((__tAI)->tac && ogs_uint24_from_string_hexadecimal((__tAI)->tac).v == tai->tac.v && \
     memcmp(&(__tAI)->plmn_id, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0)

    if (!area || (!area->tai_list && !area->ncgi_tai_list))
        return true;
    if (area->tai_list)
        ogs_list_for_each(area->tai_list, area_tai)
            if (IS_TAI(area_tai))
                return true;
    if (area->ncgi_tai_list)
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai)
            if (IS_TAI(&ncgi_tai->tai))
                return true;
#undef IS_TAI

    return false;
}

/* "If the AMF knows that the NG-RAN node(s) do not support MBS based on configuration" */
static bool gnb_supports_mbs(const amf_gnb_t *gnb)
{
    int i;

    for (i = 0; i < amf_self()->num_of_gnb_without_mbs; i++)
        if (amf_self()->gnb_without_mbs[i] == gnb->gnb_id)
            return false;

    return true;
}

/* "The AMF sends a Multicast Group paging request message to the NG-RAN node(s) belonging to this Multicast Paging Area
 * with the involved UE list and TMGI as the identifier to be paged if the related NG-RAN node(s) support MBS." Each
 * paging area of the message has the UEs of one Registration Area. The number of messages sent. */
static int page_group(amf_gnb_t *gnb, const amf_mbs_group_paging_t *paging, const ogs_list_t *list)
{
    /* the bounds of TS 38.413 V19.4.0 clauses 9.2.4.2 and 9.3.1.216 */
    ngap_group_paging_area_t area[NGAP_maxnoofPagingAreas];
    idle_ues_t *ues = NULL;
    int i, num_of_area = 0, sent = 0;

    ogs_list_for_each(list, ues) {
        for (i = 0; i < ues->num_of_tai; i += NGAP_maxnoofTAIforPaging) {
            area[num_of_area].tai = &ues->tai[i];
            area[num_of_area].num_of_tai = ogs_min(ues->num_of_tai - i, NGAP_maxnoofTAIforPaging);
            if (!amf_gnb_supports_tai(gnb, area[num_of_area].tai, area[num_of_area].num_of_tai))
                continue;
            area[num_of_area].ue = ues->ue;
            area[num_of_area].num_of_ue = ues->num_of_ue;
            if (++num_of_area == NGAP_maxnoofPagingAreas) {
                sent += ngap_send_multicast_group_paging(gnb, paging, area, num_of_area) == OGS_OK;
                num_of_area = 0;
            }
        }
    }
    if (num_of_area)
        sent += ngap_send_multicast_group_paging(gnb, paging, area, num_of_area) == OGS_OK;

    return sent;
}

/* TS 23.247 V19.3.0 clause 7.2.5.2: "the AMF sends Paging message(s) to the NG-RAN node(s) per UE as described in step
 * 4b". The number of UEs paged. */
static int page_each_ue(amf_gnb_t *gnb, const amf_mbs_group_paging_t *paging, const ogs_list_t *list)
{
    idle_ues_t *ues = NULL;
    int i, sent = 0;

    ogs_list_for_each(list, ues)
        for (i = 0; i < ues->num_of_ue; i++)
            sent += ngap_send_paging_to_gnb(gnb, ues->ue[i], ues->tai, ues->num_of_tai, paging->priority) == OGS_OK;

    return sent;
}
