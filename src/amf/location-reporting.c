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

#include "location-reporting.h"
#include "ngap-path.h"

static amf_location_reporting_t *location_reporting(ran_ue_t *ran_ue);
static ran_ue_t *ran_ue_able_to_report(amf_ue_t *amf_ue);
static bool send_control(ran_ue_t *ran_ue, long event_type,
        const amf_aoi_t **aoi, const long *ref_id, int num);
static void start_aoi(ran_ue_t *ran_ue, amf_ue_t *amf_ue, const amf_aoi_t **aoi, int num_of_aoi);
static void stop_aoi(ran_ue_t *ran_ue, const amf_aoi_t **aoi, int num_of_aoi);

void amf_location_reporting_update(amf_ue_t *amf_ue, bool cell, const amf_aoi_t **aoi, int num_of_aoi)
{
    ran_ue_t *ran_ue = NULL;
    amf_location_reporting_t *reporting = NULL;

    ogs_assert(amf_ue);

    ran_ue = ran_ue_able_to_report(amf_ue);
    if (!ran_ue)
        return;
    if (!ran_ue->location_reporting && !cell && num_of_aoi == 0)
        return;
    reporting = location_reporting(ran_ue);
    if (reporting->failed)
        return;

    /* With the serving cell known at any time the areas are not needed. The new report starts before the old one ends. */
    if (cell) {
        num_of_aoi = 0;
        if (!reporting->cell)
            reporting->cell = send_control(ran_ue, NGAP_EventType_change_of_serve_cell, NULL, NULL, 0);
    }
    start_aoi(ran_ue, amf_ue, aoi, num_of_aoi);
    stop_aoi(ran_ue, aoi, num_of_aoi);
    if (!cell && reporting->cell) {
        send_control(ran_ue, NGAP_EventType_stop_change_of_serve_cell, NULL, NULL, 0);
        reporting->cell = false;
    }
}

bool amf_location_reporting_direct(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = NULL;
    amf_location_reporting_t *reporting = NULL;

    ogs_assert(amf_ue);

    ran_ue = ran_ue_able_to_report(amf_ue);
    if (!ran_ue)
        return false;
    reporting = location_reporting(ran_ue);
    if (reporting->failed)
        return false;
    if (!reporting->direct)
        reporting->direct = send_control(ran_ue, NGAP_EventType_direct, NULL, NULL, 0);

    return reporting->direct;
}

amf_aoi_presence_e amf_location_reporting_presence(amf_ue_t *amf_ue, uint32_t aoi_id)
{
    ran_ue_t *ran_ue = NULL;
    int i;

    ogs_assert(amf_ue);

    ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    if (!ran_ue || !ran_ue->location_reporting)
        return AMF_AOI_PRESENCE_NONE;

    for (i = 0; i < AMF_MAX_NUM_OF_AOI; i++) {
        if (ran_ue->location_reporting->aoi[i].aoi_id == aoi_id)
            return ran_ue->location_reporting->aoi[i].presence;
    }

    return AMF_AOI_PRESENCE_NONE;
}

void amf_location_reporting_received(ran_ue_t *ran_ue, NGAP_UEPresenceInAreaOfInterestList_t *list)
{
    amf_location_reporting_t *reporting = NULL;
    int i;

    ogs_assert(ran_ue);

    reporting = ran_ue->location_reporting;
    if (!reporting)
        return;
    reporting->direct = false;

    for (i = 0; list && i < list->list.count; i++) {
        NGAP_UEPresenceInAreaOfInterestItem_t *item =
            (NGAP_UEPresenceInAreaOfInterestItem_t *)list->list.array[i];

        if (!item || item->locationReportingReferenceID < 1 ||
                item->locationReportingReferenceID > AMF_MAX_NUM_OF_AOI ||
                !reporting->aoi[item->locationReportingReferenceID - 1].aoi_id) {
            ogs_warn("Location Report: unknown Location Reporting Reference ID");
            continue;
        }
        reporting->aoi[item->locationReportingReferenceID - 1].presence =
            item->uEPresence == NGAP_UEPresence_in ? AMF_AOI_PRESENCE_IN :
            item->uEPresence == NGAP_UEPresence_out ? AMF_AOI_PRESENCE_OUT : AMF_AOI_PRESENCE_UNKNOWN;
    }
}

void amf_location_reporting_failed(ran_ue_t *ran_ue)
{
    amf_location_reporting_t *reporting = NULL;

    ogs_assert(ran_ue);

    reporting = ran_ue->location_reporting;
    if (!reporting)
        return;

    /* The message does not tell which request failed: none is relied on in this connection of the UE */
    memset(reporting, 0, sizeof(*reporting));
    reporting->failed = true;
}

/* === Requests to the NG-RAN node === */

static amf_location_reporting_t *location_reporting(ran_ue_t *ran_ue)
{
    if (!ran_ue->location_reporting) {
        ran_ue->location_reporting = ogs_calloc(1, sizeof(*ran_ue->location_reporting));
        ogs_assert(ran_ue->location_reporting);
    }

    return ran_ue->location_reporting;
}

/* The node has the UE context once it answered the INITIAL CONTEXT SETUP REQUEST, and until its release is ordered */
static ran_ue_t *ran_ue_able_to_report(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    if (!ran_ue || !ran_ue->initial_context_setup_response_received ||
            ran_ue->ue_ctx_rel_action != NGAP_UE_CTX_REL_INVALID_ACTION)
        return NULL;

    return ran_ue;
}

static bool aoi_is_listed(uint32_t aoi_id, const amf_aoi_t **aoi, int num_of_aoi)
{
    int i;

    for (i = 0; i < num_of_aoi; i++) {
        if (aoi[i]->id == aoi_id)
            return true;
    }

    return false;
}

static void start_aoi(ran_ue_t *ran_ue, amf_ue_t *amf_ue, const amf_aoi_t **aoi, int num_of_aoi)
{
    amf_location_reporting_t *reporting = ran_ue->location_reporting;
    const amf_aoi_t *new_aoi[AMF_MAX_NUM_OF_AOI];
    long ref_id[AMF_MAX_NUM_OF_AOI];
    int i, j, num = 0;

    for (i = 0; i < num_of_aoi; i++) {
        for (j = 0; j < AMF_MAX_NUM_OF_AOI && reporting->aoi[j].aoi_id != aoi[i]->id; j++)
            ;
        if (j < AMF_MAX_NUM_OF_AOI)
            continue;

        /* A reference ID is not given again at once: a report of the area that had it may be on its way */
        for (j = 0; j < AMF_MAX_NUM_OF_AOI && reporting->aoi[(reporting->last + j) % AMF_MAX_NUM_OF_AOI].aoi_id; j++)
            ;
        if (j == AMF_MAX_NUM_OF_AOI) {
            ogs_warn("[%s] More than %d areas of interest: the rest are not reported by the NG-RAN node",
                    amf_ue->supi, AMF_MAX_NUM_OF_AOI);
            break;
        }
        j = (reporting->last + j) % AMF_MAX_NUM_OF_AOI;
        reporting->aoi[j].aoi_id = aoi[i]->id;
        reporting->aoi[j].presence = AMF_AOI_PRESENCE_NONE;
        reporting->last = j + 1;
        new_aoi[num] = aoi[i];
        ref_id[num++] = j + 1;
    }

    if (num)
        send_control(ran_ue, NGAP_EventType_ue_presence_in_area_of_interest, new_aoi, ref_id, num);
}

static void stop_aoi(ran_ue_t *ran_ue, const amf_aoi_t **aoi, int num_of_aoi)
{
    amf_location_reporting_t *reporting = ran_ue->location_reporting;
    long ref_id[AMF_MAX_NUM_OF_AOI];
    int i, num = 0;

    for (i = 0; i < AMF_MAX_NUM_OF_AOI; i++) {
        if (reporting->aoi[i].aoi_id && !aoi_is_listed(reporting->aoi[i].aoi_id, aoi, num_of_aoi)) {
            reporting->aoi[i].aoi_id = 0;
            ref_id[num++] = i + 1;
        }
    }

    if (num)
        send_control(ran_ue, NGAP_EventType_stop_ue_presence_in_area_of_interest, NULL, ref_id, num);
}

/* === LOCATION REPORTING CONTROL === */

static NGAP_AreaOfInterestItem_t *build_aoi(amf_ue_t *amf_ue, const amf_aoi_t *aoi, long ref_id);
static void add_cancelled_ref_id(NGAP_LocationReportingRequestType_t *type, const long *ref_id, int num);

/* \p aoi and \p ref_id for the presence in areas; only \p ref_id to stop it */
static bool send_control(ran_ue_t *ran_ue, long event_type,
        const amf_aoi_t **aoi, const long *ref_id, int num)
{
    amf_ue_t *amf_ue = amf_ue_find_by_id(ran_ue->amf_ue_id);
    NGAP_NGAP_PDU_t pdu;
    NGAP_LocationReportingControl_t *control = NULL;
    NGAP_LocationReportingControlIEs_t *ie = NULL;
    NGAP_LocationReportingRequestType_t *type = NULL;
    ogs_pkbuf_t *pkbuf = NULL;
    int i;

    if (!amf_ue)
        return false;

    memset(&pdu, 0, sizeof(pdu));
    pdu.present = NGAP_NGAP_PDU_PR_initiatingMessage;
    pdu.choice.initiatingMessage = CALLOC(1, sizeof(NGAP_InitiatingMessage_t));
    ogs_assert(pdu.choice.initiatingMessage);
    pdu.choice.initiatingMessage->procedureCode = NGAP_ProcedureCode_id_LocationReportingControl;
    pdu.choice.initiatingMessage->criticality = NGAP_Criticality_ignore;
    pdu.choice.initiatingMessage->value.present = NGAP_InitiatingMessage__value_PR_LocationReportingControl;

    control = CALLOC(1, sizeof(*control));
    ogs_assert(control);
    pdu.choice.initiatingMessage->value.choice.LocationReportingControl = control;
    control->protocolIEs = ogs_asn_calloc_protocol_ies(&asn_DEF_NGAP_LocationReportingControl);
    ogs_assert(control->protocolIEs);

    ie = CALLOC(1, sizeof(*ie));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(control->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_AMF_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_LocationReportingControlIEs__value_PR_AMF_UE_NGAP_ID;
    ie->value.choice.AMF_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_AMF_UE_NGAP_ID_t));
    ogs_assert(ie->value.choice.AMF_UE_NGAP_ID);
    asn_uint642INTEGER(ie->value.choice.AMF_UE_NGAP_ID, ran_ue->amf_ue_ngap_id);

    ie = CALLOC(1, sizeof(*ie));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(control->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_RAN_UE_NGAP_ID;
    ie->criticality = NGAP_Criticality_reject;
    ie->value.present = NGAP_LocationReportingControlIEs__value_PR_RAN_UE_NGAP_ID;
    ie->value.choice.RAN_UE_NGAP_ID = CALLOC(1, sizeof(NGAP_RAN_UE_NGAP_ID_t));
    ogs_assert(ie->value.choice.RAN_UE_NGAP_ID);
    *ie->value.choice.RAN_UE_NGAP_ID = ran_ue->ran_ue_ngap_id;

    ie = CALLOC(1, sizeof(*ie));
    ogs_assert(ie);
    ASN_SEQUENCE_ADD(control->protocolIEs, ie);
    ie->id = NGAP_ProtocolIE_ID_id_LocationReportingRequestType;
    ie->criticality = NGAP_Criticality_ignore;
    ie->value.present = NGAP_LocationReportingControlIEs__value_PR_LocationReportingRequestType;
    type = CALLOC(1, sizeof(*type));
    ogs_assert(type);
    ie->value.choice.LocationReportingRequestType = type;
    type->eventType = event_type;
    type->reportArea = NGAP_ReportArea_cell;

    if (aoi) {
        type->areaOfInterestList = CALLOC(1, sizeof(*type->areaOfInterestList));
        ogs_assert(type->areaOfInterestList);
        for (i = 0; i < num; i++)
            ASN_SEQUENCE_ADD(&type->areaOfInterestList->list, build_aoi(amf_ue, aoi[i], ref_id[i]));
    } else if (num) {
        type->locationReportingReferenceIDToBeCancelled =
            CALLOC(1, sizeof(*type->locationReportingReferenceIDToBeCancelled));
        ogs_assert(type->locationReportingReferenceIDToBeCancelled);
        *type->locationReportingReferenceIDToBeCancelled = ref_id[0];
        if (num > 1)
            add_cancelled_ref_id(type, ref_id + 1, num - 1);
    }

    pkbuf = ogs_ngap_encode(&pdu);
    if (!pkbuf) {
        ogs_error("ogs_ngap_encode() failed [LocationReportingControl]");
        return false;
    }

    return ngap_send_to_ran_ue(ran_ue, pkbuf) == OGS_OK;
}

static NGAP_AreaOfInterestItem_t *build_aoi(amf_ue_t *amf_ue, const amf_aoi_t *aoi, long ref_id)
{
    ogs_5gs_tai_t ra[AMF_MAX_NUM_OF_RA_TAI];
    int num_of_ra = amf_registration_area_tai(amf_ue, ra, AMF_MAX_NUM_OF_RA_TAI);
    NGAP_AreaOfInterestItem_t *item = CALLOC(1, sizeof(*item));
    NGAP_AreaOfInterest_t *area = CALLOC(1, sizeof(*area));
    int i, j;

    ogs_assert(item);
    ogs_assert(area);
    item->areaOfInterest = area;
    item->locationReportingReferenceID = ref_id;

    /* The UE registers when it leaves its Registration Area: only the TAIs of the area that are in it are needed */
    for (i = 0; i < aoi->num_of_tai; i++) {
        NGAP_AreaOfInterestTAIItem_t *tai = NULL;

        for (j = 0; j < num_of_ra && memcmp(&ra[j], &aoi->tai[i], sizeof(ra[j])) != 0; j++)
            ;
        if (j == num_of_ra)
            continue;
        if (!area->areaOfInterestTAIList) {
            area->areaOfInterestTAIList = CALLOC(1, sizeof(*area->areaOfInterestTAIList));
            ogs_assert(area->areaOfInterestTAIList);
        }
        tai = CALLOC(1, sizeof(*tai));
        ogs_assert(tai);
        tai->tAI = CALLOC(1, sizeof(*tai->tAI));
        ogs_assert(tai->tAI);
        ogs_ngap_5gs_tai_to_ASN((ogs_5gs_tai_t *)&aoi->tai[i], tai->tAI);
        ASN_SEQUENCE_ADD(&area->areaOfInterestTAIList->list, tai);
    }

    for (i = 0; i < aoi->num_of_nr_cgi; i++) {
        NGAP_AreaOfInterestCellItem_t *cell = CALLOC(1, sizeof(*cell));

        if (!area->areaOfInterestCellList) {
            area->areaOfInterestCellList = CALLOC(1, sizeof(*area->areaOfInterestCellList));
            ogs_assert(area->areaOfInterestCellList);
        }
        ogs_assert(cell);
        cell->nGRAN_CGI = CALLOC(1, sizeof(*cell->nGRAN_CGI));
        ogs_assert(cell->nGRAN_CGI);
        cell->nGRAN_CGI->present = NGAP_NGRAN_CGI_PR_nR_CGI;
        cell->nGRAN_CGI->choice.nR_CGI = CALLOC(1, sizeof(NGAP_NR_CGI_t));
        ogs_assert(cell->nGRAN_CGI->choice.nR_CGI);
        ogs_ngap_nr_cgi_to_ASN((ogs_nr_cgi_t *)&aoi->nr_cgi[i], cell->nGRAN_CGI->choice.nR_CGI);
        ASN_SEQUENCE_ADD(&area->areaOfInterestCellList->list, cell);
    }

    for (i = 0; i < aoi->num_of_gnb; i++) {
        NGAP_AreaOfInterestRANNodeItem_t *node = CALLOC(1, sizeof(*node));
        NGAP_GlobalGNB_ID_t *gnb = CALLOC(1, sizeof(*gnb));

        if (!area->areaOfInterestRANNodeList) {
            area->areaOfInterestRANNodeList = CALLOC(1, sizeof(*area->areaOfInterestRANNodeList));
            ogs_assert(area->areaOfInterestRANNodeList);
        }
        ogs_assert(node);
        ogs_assert(gnb);
        node->globalRANNodeID = CALLOC(1, sizeof(*node->globalRANNodeID));
        ogs_assert(node->globalRANNodeID);
        node->globalRANNodeID->present = NGAP_GlobalRANNodeID_PR_globalGNB_ID;
        node->globalRANNodeID->choice.globalGNB_ID = gnb;
        ogs_asn_buffer_to_OCTET_STRING(
                &aoi->gnb[i].plmn_id, OGS_PLMN_ID_LEN, &gnb->pLMNIdentity);
        gnb->gNB_ID = CALLOC(1, sizeof(*gnb->gNB_ID));
        ogs_assert(gnb->gNB_ID);
        ogs_ngap_uint32_to_GNB_ID(aoi->gnb[i].gnb_id, aoi->gnb[i].bit_length, gnb->gNB_ID);
        ASN_SEQUENCE_ADD(&area->areaOfInterestRANNodeList->list, node);
    }

    return item;
}

static void add_cancelled_ref_id(NGAP_LocationReportingRequestType_t *type, const long *ref_id, int num)
{
    NGAP_ProtocolExtensionContainer_14713P189_t *container = CALLOC(1, sizeof(*container));
    NGAP_LocationReportingRequestType_ExtIEs_t *ext = CALLOC(1, sizeof(*ext));
    NGAP_AdditionalCancelledlocationReportingReferenceIDList_t *list = CALLOC(1, sizeof(*list));
    int i;

    ogs_assert(container);
    ogs_assert(ext);
    ogs_assert(list);

    type->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)container;
    ASN_SEQUENCE_ADD(&container->list, ext);
    ext->id = NGAP_ProtocolIE_ID_id_AdditionalCancelledlocationReportingReferenceIDList;
    ext->criticality = NGAP_Criticality_reject;
    ext->extensionValue.present =
        NGAP_LocationReportingRequestType_ExtIEs__extensionValue_PR_AdditionalCancelledlocationReportingReferenceIDList;
    ext->extensionValue.choice.AdditionalCancelledlocationReportingReferenceIDList = list;

    for (i = 0; i < num; i++) {
        NGAP_AdditionalCancelledlocationReportingReferenceIDItem_t *item = CALLOC(1, sizeof(*item));

        ogs_assert(item);
        item->locationReportingReferenceIDToBeCancelled = ref_id[i];
        ASN_SEQUENCE_ADD(&list->list, item);
    }
}
