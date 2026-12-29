/*
 * Signalling based activation of QoE measurement collection (QMC) in the AMF: see qmc.h.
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

#include "qmc.h"

#include <ctype.h>

/* TS 38.413 V19.4.0 clause 9.3.1.224: "Container for Application Layer Measurement Configuration | O | | OCTET
 * STRING (SIZE(1.. 8000))". */
#define QMC_CONTAINER_MAX 8000

/* "Value is 32" (maxnoofCellIDforQMC), "Value is 8" (maxnoofTAforQMC), "Value is 16" (maxnoofPLMNforQMC and
 * maxnoofSNSSAIforQMC), TS 38.413 V19.4.0 clause 9.3.1.223/224, range bounds. */
#define QMC_MAX_CELLS   32
#define QMC_MAX_TAS     8
#define QMC_MAX_PLMNS   16
#define QMC_MAX_SLICES  16

static bool all_hex(const char *text, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++)
        if (!isxdigit((unsigned char)text[i]))
            return false;
    return true;
}

static uint8_t hex_value(char c)
{
    return (uint8_t)(isdigit((unsigned char)c) ? c - '0' : (tolower((unsigned char)c) - 'a' + 10));
}

static void hex_to_octets(const char *hex, size_t digits, uint8_t *out)
{
    size_t i;

    for (i = 0; i < digits; i += 2)
        out[i / 2] = (uint8_t)((hex_value(hex[i]) << 4) | hex_value(hex[i + 1]));
}

/*
 * "MCC-MNC-" at the start of \p text (TS 29.571 V19.8.0 clause 5.6.2: "String containing MCC (3 digits), MNC (2 or 3
 * digits) ... Each value is separated by the "-" character."): the PLMN into \p plmn_id and the rest of the text
 * into \p rest; false if the text does not start so.
 */
static bool split_plmn(const char *text, ogs_plmn_id_t *plmn_id, const char **rest)
{
    int mnc_len = 0;
    const char *p;
    uint16_t mcc, mnc;

    if (!text || !isdigit((unsigned char)text[0]) || !isdigit((unsigned char)text[1]) ||
            !isdigit((unsigned char)text[2]) || text[3] != '-')
        return false;
    mcc = (uint16_t)((text[0] - '0') * 100 + (text[1] - '0') * 10 + (text[2] - '0'));
    p = text + 4;
    mnc = 0;
    while (isdigit((unsigned char)*p) && mnc_len < 3) {
        mnc = (uint16_t)(mnc * 10 + (*p - '0'));
        mnc_len++;
        p++;
    }
    if ((mnc_len != 2 && mnc_len != 3) || *p != '-')
        return false;
    ogs_plmn_id_build(plmn_id, mcc, mnc, (uint16_t)mnc_len);
    *rest = p + 1;
    return true;
}

/*
 * NON-STANDARD reading: the six octets of the QoE Reference are the PLMN Identity (TS 38.413 V19.4.0 clause 9.3.3.5)
 * of MCC and MNC followed by the three octets of the QMC ID. TS 28.405 V19.4.0 clause 5.2 and TS 38.413 clause 9.3.1.224
 * say "It consists of MCC+MNC+QMC ID" and no clause gives the coding of MCC and MNC in those octets; the NG-RAN Trace ID
 * of the same IE says "Trace Reference defined in TS 32.422 [11] (leftmost 6 octets, with PLMN information encoded as in
 * 9.3.3.5)", and this follows it.
 */
bool amf_qmc_reference_to_octets(const OpenAPI_qmc_config_info_t *job, uint8_t reference[6])
{
    ogs_plmn_id_t plmn_id;
    const char *rest = NULL;

    if (!job || !job->qoe_reference || !split_plmn(job->qoe_reference, &plmn_id, &rest) ||
            strlen(rest) != 6 || !all_hex(rest, 6)) {
        ogs_error("QoE reference [%s] is not MCC-MNC-QMCID (TS 29.571 QoeReference)",
                job && job->qoe_reference ? job->qoe_reference : "(none)");
        return false;
    }
    memcpy(reference, &plmn_id, OGS_PLMN_ID_LEN);
    hex_to_octets(rest, 6, reference + OGS_PLMN_ID_LEN);
    return true;
}

/* TS 29.571 V19.8.0 clause 5.6.2 MdtAlignmentInfo, "Pattern: '^[0-9]{3}-[0-9]{2,3}-[A-Fa-f0-9]{6}-[A-Fa-f0-9]{4}$'";
 * into the eight octets of the NG-RAN Trace ID of TS 38.413 V19.4.0 clause 9.3.1.224. */
static bool mdt_alignment_to_octets(const char *text, uint8_t trace_id[8])
{
    ogs_plmn_id_t plmn_id;
    const char *rest = NULL;

    if (!split_plmn(text, &plmn_id, &rest) || strlen(rest) != 11 || rest[6] != '-' ||
            !all_hex(rest, 6) || !all_hex(rest + 7, 4))
        return false;
    memcpy(trace_id, &plmn_id, OGS_PLMN_ID_LEN);
    hex_to_octets(rest, 6, trace_id + OGS_PLMN_ID_LEN);
    hex_to_octets(rest + 7, 4, trace_id + OGS_PLMN_ID_LEN + 3);
    return true;
}

/* TS 29.571 Tac "(^[A-Fa-f0-9]{4}$)|(^[A-Fa-f0-9]{6}$)" into the three octets of TS 38.413 clause 9.3.3.10. */
static bool tac_to_octets(const char *text, uint8_t tac[3])
{
    size_t len = text ? strlen(text) : 0;

    if ((len != 4 && len != 6) || !all_hex(text, len))
        return false;
    memset(tac, 0, 3);
    hex_to_octets(text, len, tac + (3 - len / 2));
    return true;
}

static bool plmn_id_to_octets(const OpenAPI_plmn_id_t *plmn, ogs_plmn_id_t *plmn_id)
{
    size_t mnc_len;
    uint16_t mcc = 0, mnc = 0;
    size_t i;

    if (!plmn || !plmn->mcc || !plmn->mnc || strlen(plmn->mcc) != 3)
        return false;
    mnc_len = strlen(plmn->mnc);
    if (mnc_len != 2 && mnc_len != 3)
        return false;
    for (i = 0; i < 3; i++) {
        if (!isdigit((unsigned char)plmn->mcc[i]))
            return false;
        mcc = (uint16_t)(mcc * 10 + (plmn->mcc[i] - '0'));
    }
    for (i = 0; i < mnc_len; i++) {
        if (!isdigit((unsigned char)plmn->mnc[i]))
            return false;
        mnc = (uint16_t)(mnc * 10 + (plmn->mnc[i] - '0'));
    }
    ogs_plmn_id_build(plmn_id, mcc, mnc, (uint16_t)mnc_len);
    return true;
}

static void set_plmn(NGAP_PLMNIdentity_t *out, const ogs_plmn_id_t *plmn_id)
{
    ogs_asn_buffer_to_OCTET_STRING((void *)plmn_id, OGS_PLMN_ID_LEN, out);
}

/*
 * The area scope: TS 28.405 V19.4.0 clause 5.4 "The area scope parameter in NR is either: ... list of cells ... List of
 * Tracking Area ... List of Tracking Area Identity", and TS 38.413 V19.4.0 clause 9.3.1.224 has one of "Cell based",
 * "TA based", "TAI based", "PLMN area based". A scope with more than one list (TS 29.571 V19.8.0 table 5.6.4.8-1 allows
 * it) cannot be carried: false.
 */
static bool build_area_scope(const OpenAPI_qmc_area_scope_t *scope, const ogs_plmn_id_t *serving_plmn_id,
        NGAP_AreaScopeOfQMC_t **out)
{
    int lists = 0;
    OpenAPI_lnode_t *node;
    NGAP_AreaScopeOfQMC_t *area = NULL;

    *out = NULL;
    if (!scope)
        return true;

    lists = (scope->nr_cell_id_list != NULL) + (scope->tac_list != NULL) + (scope->tai_list != NULL) +
        (scope->plmn_list != NULL);
    if (lists == 0)
        return true;    /* "If the parameter is not present the QMC shall be done throughout the PLMN" */
    if (lists > 1) {
        ogs_error("QMC area scope has %d lists, one of cells, TACs, TAIs, PLMNs can be carried", lists);
        return false;
    }

    area = CALLOC(1, sizeof(*area));
    ogs_assert(area);

    if (scope->nr_cell_id_list) {
        NGAP_CellBasedQMC_t *cell_based;

        if (scope->nr_cell_id_list->count < 1 || scope->nr_cell_id_list->count > QMC_MAX_CELLS) {
            ogs_error("QMC area scope: %d cells, 1 to %d can be carried", (int)scope->nr_cell_id_list->count, QMC_MAX_CELLS);
            goto fail;
        }
        cell_based = CALLOC(1, sizeof(*cell_based));
        ogs_assert(cell_based);
        area->present = NGAP_AreaScopeOfQMC_PR_cellBased;
        area->choice.cellBased = cell_based;
        cell_based->cellIdListforQMC = CALLOC(1, sizeof(*cell_based->cellIdListforQMC));
        ogs_assert(cell_based->cellIdListforQMC);

        OpenAPI_list_for_each(scope->nr_cell_id_list, node) {
            const char *id = node->data;
            NGAP_NGRAN_CGI_t *cgi;
            NGAP_NR_CGI_t *nr_cgi;
            uint8_t buf[5];

            /* TS 29.571 NrCellId "^[A-Fa-f0-9]{9}$": 36 bits, the NRCellIdentity of NGAP is BIT STRING (SIZE(36)) */
            if (!id || strlen(id) != 9 || !all_hex(id, 9)) {
                ogs_error("QMC area scope: NR cell identity [%s] is not 9 hexadecimal digits", id ? id : "(none)");
                goto fail;
            }
            cgi = CALLOC(1, sizeof(*cgi));
            ogs_assert(cgi);
            ASN_SEQUENCE_ADD(&cell_based->cellIdListforQMC->list, cgi);
            nr_cgi = CALLOC(1, sizeof(*nr_cgi));
            ogs_assert(nr_cgi);
            cgi->present = NGAP_NGRAN_CGI_PR_nR_CGI;
            cgi->choice.nR_CGI = nr_cgi;
            set_plmn(&nr_cgi->pLMNIdentity, serving_plmn_id);
            /* nine digits are 36 bits: ten digits with the last one zero, as 5 octets with 4 unused bits */
            {
                char padded[11];
                ogs_snprintf(padded, sizeof(padded), "%s0", id);
                hex_to_octets(padded, 10, buf);
            }
            ogs_asn_buffer_to_BIT_STRING(buf, 5, 4, &nr_cgi->nRCellIdentity);
        }
    } else if (scope->tac_list) {
        NGAP_TABasedQMC_t *ta_based;

        if (scope->tac_list->count < 1 || scope->tac_list->count > QMC_MAX_TAS) {
            ogs_error("QMC area scope: %d TACs, 1 to %d can be carried", (int)scope->tac_list->count, QMC_MAX_TAS);
            goto fail;
        }
        ta_based = CALLOC(1, sizeof(*ta_based));
        ogs_assert(ta_based);
        area->present = NGAP_AreaScopeOfQMC_PR_tABased;
        area->choice.tABased = ta_based;
        ta_based->tAListforQMC = CALLOC(1, sizeof(*ta_based->tAListforQMC));
        ogs_assert(ta_based->tAListforQMC);

        OpenAPI_list_for_each(scope->tac_list, node) {
            uint8_t tac[3];
            NGAP_TAC_t *item;

            if (!tac_to_octets(node->data, tac)) {
                ogs_error("QMC area scope: TAC [%s] is not 4 or 6 hexadecimal digits",
                        node->data ? (char *)node->data : "(none)");
                goto fail;
            }
            item = CALLOC(1, sizeof(*item));
            ogs_assert(item);
            ASN_SEQUENCE_ADD(&ta_based->tAListforQMC->list, item);
            ogs_asn_buffer_to_OCTET_STRING(tac, 3, item);
        }
    } else if (scope->tai_list) {
        NGAP_TAIBasedQMC_t *tai_based;

        if (scope->tai_list->count < 1 || scope->tai_list->count > QMC_MAX_TAS) {
            ogs_error("QMC area scope: %d TAIs, 1 to %d can be carried", (int)scope->tai_list->count, QMC_MAX_TAS);
            goto fail;
        }
        tai_based = CALLOC(1, sizeof(*tai_based));
        ogs_assert(tai_based);
        area->present = NGAP_AreaScopeOfQMC_PR_tAIBased;
        area->choice.tAIBased = tai_based;
        tai_based->tAIListforQMC = CALLOC(1, sizeof(*tai_based->tAIListforQMC));
        ogs_assert(tai_based->tAIListforQMC);

        OpenAPI_list_for_each(scope->tai_list, node) {
            const OpenAPI_tai_t *tai = node->data;
            ogs_plmn_id_t plmn_id;
            uint8_t tac[3];
            NGAP_TAI_t *item;

            if (!tai || !plmn_id_to_octets(tai->plmn_id, &plmn_id) || !tac_to_octets(tai->tac, tac)) {
                ogs_error("QMC area scope: a TAI is not a PLMN and a TAC");
                goto fail;
            }
            item = CALLOC(1, sizeof(*item));
            ogs_assert(item);
            ASN_SEQUENCE_ADD(&tai_based->tAIListforQMC->list, item);
            set_plmn(&item->pLMNIdentity, &plmn_id);
            ogs_asn_buffer_to_OCTET_STRING(tac, 3, &item->tAC);
        }
    } else {
        NGAP_PLMNAreaBasedQMC_t *plmn_based;

        if (scope->plmn_list->count < 1 || scope->plmn_list->count > QMC_MAX_PLMNS) {
            ogs_error("QMC area scope: %d PLMNs, 1 to %d can be carried", (int)scope->plmn_list->count, QMC_MAX_PLMNS);
            goto fail;
        }
        plmn_based = CALLOC(1, sizeof(*plmn_based));
        ogs_assert(plmn_based);
        area->present = NGAP_AreaScopeOfQMC_PR_pLMNAreaBased;
        area->choice.pLMNAreaBased = plmn_based;
        plmn_based->plmnListforQMC = CALLOC(1, sizeof(*plmn_based->plmnListforQMC));
        ogs_assert(plmn_based->plmnListforQMC);

        OpenAPI_list_for_each(scope->plmn_list, node) {
            ogs_plmn_id_t plmn_id;
            NGAP_PLMNIdentity_t *item;

            if (!plmn_id_to_octets(node->data, &plmn_id)) {
                ogs_error("QMC area scope: a PLMN is not an MCC and an MNC");
                goto fail;
            }
            item = CALLOC(1, sizeof(*item));
            ogs_assert(item);
            ASN_SEQUENCE_ADD(&plmn_based->plmnListforQMC->list, item);
            set_plmn(item, &plmn_id);
        }
    }

    *out = area;
    return true;

fail:
    ASN_STRUCT_FREE(asn_DEF_NGAP_AreaScopeOfQMC, area);
    return false;
}

struct NGAP_QMCConfigInfo *amf_qmc_build_config_info(
        const OpenAPI_qmc_config_info_t *job,
        const ogs_plmn_id_t *serving_plmn_id, const char *supi)
{
    NGAP_QMCConfigInfo_t *info = NULL;
    NGAP_UEAppLayerMeasInfoItem_t *item = NULL;
    NGAP_UEAppLayerMeasConfigInfo_t *config = NULL;
    uint8_t reference[6];
    OpenAPI_lnode_t *node;
    ogs_ip_t ip;
    const char *why = NULL;

    ogs_assert(serving_plmn_id);

    if (!job)
        return NULL;

    /* the mandatory IEs of TS 38.413 V19.4.0 clause 9.3.1.224 */
    if (!amf_qmc_reference_to_octets(job, reference)) {
        why = "the QoE reference";
        goto reject;
    }
    if (job->service_type == OpenAPI_qoe_service_type_NULL) {
        why = "no serviceType (\"Service Type | M\")";
        goto reject;
    }
    if (!job->qoe_collection_entity_address) {
        why = "no qoeCollectionEntityAddress (\"Measurement Collection Entity IP Address | M\")";
        goto reject;
    }
    memset(&ip, 0, sizeof(ip));
    if (job->qoe_collection_entity_address->ipv4_addr && job->qoe_collection_entity_address->ipv6_addr) {
        why = "both ipv4Addr and ipv6Addr (the Transport Layer Address of 160 bits is not built, TS 38.414 not read)";
        goto reject;
    }
    if (job->qoe_collection_entity_address->ipv4_addr) {
        if (ogs_ipv4_from_string(&ip.addr, job->qoe_collection_entity_address->ipv4_addr) != OGS_OK) {
            why = "an ipv4Addr that is not an address";
            goto reject;
        }
        ip.ipv4 = 1;
    } else if (job->qoe_collection_entity_address->ipv6_addr) {
        if (ogs_ipv6addr_from_string(ip.addr6, job->qoe_collection_entity_address->ipv6_addr) != OGS_OK) {
            why = "an ipv6Addr that is not an address";
            goto reject;
        }
        ip.ipv6 = 1;
    } else {
        why = "an address that is neither ipv4Addr nor ipv6Addr (an ipv6Prefix is not an address)";
        goto reject;
    }

    info = CALLOC(1, sizeof(*info));
    ogs_assert(info);
    info->uEAppLayerMeasInfoList = CALLOC(1, sizeof(*info->uEAppLayerMeasInfoList));
    ogs_assert(info->uEAppLayerMeasInfoList);
    item = CALLOC(1, sizeof(*item));
    ogs_assert(item);
    ASN_SEQUENCE_ADD(&info->uEAppLayerMeasInfoList->list, item);
    config = CALLOC(1, sizeof(*config));
    ogs_assert(config);
    item->uEAppLayerMeasConfigInfo = config;

    ogs_asn_buffer_to_OCTET_STRING(reference, sizeof(reference), &config->qoEReference);

    /* TS 29.571 V19.8.0 table 5.6.3.21-1: "DASH", "MTSI", "VR"; TS 38.413 clause 9.3.1.224: "ENUMERATED (QMC for DASH
     * streaming, QMC for MTSI, QMC for VR, ...)" */
    switch (job->service_type) {
    case OpenAPI_qoe_service_type_DASH: config->serviceType = NGAP_ServiceType_streaming; break;
    case OpenAPI_qoe_service_type_MTSI: config->serviceType = NGAP_ServiceType_mTSI; break;
    default:                            config->serviceType = NGAP_ServiceType_vR; break;
    }

    if (ogs_asn_ip_to_BIT_STRING(&ip, &config->measCollEntityIPAddress) != OGS_OK) {
        why = "the address of the collection entity";
        goto reject;
    }

    if (!build_area_scope(job->area_scope, serving_plmn_id, &config->areaScopeOfQMC)) {
        why = "the area scope";
        goto reject;
    }

    if (job->container_for_app_layer_meas_config) {
        int size = ogs_base64_decoded_size(job->container_for_app_layer_meas_config);
        uint8_t *octets = NULL;
        int len = 0;

        if (size > 0) {
            octets = ogs_malloc(size);
            ogs_assert(octets);
            len = ogs_base64_decode_to_buffer(octets, size, job->container_for_app_layer_meas_config);
        }
        if (len < 1 || len > QMC_CONTAINER_MAX) {
            if (octets)
                ogs_free(octets);
            why = "a containerForAppLayerMeasConfig that is not 1 to 8000 octets of base64";
            goto reject;
        }
        config->containerForAppLayerMeasConfig = CALLOC(1, sizeof(*config->containerForAppLayerMeasConfig));
        ogs_assert(config->containerForAppLayerMeasConfig);
        ogs_asn_buffer_to_OCTET_STRING(octets, len, config->containerForAppLayerMeasConfig);
        ogs_free(octets);
    }

    if (job->slice_scope && job->slice_scope->count > 0) {
        if (job->slice_scope->count > QMC_MAX_SLICES) {
            why = "a sliceScope of more than 16 S-NSSAIs";
            goto reject;
        }
        config->sliceSupportListQMC = CALLOC(1, sizeof(*config->sliceSupportListQMC));
        ogs_assert(config->sliceSupportListQMC);
        OpenAPI_list_for_each(job->slice_scope, node) {
            const OpenAPI_snssai_t *snssai = node->data;
            NGAP_SliceSupportQMC_Item_t *slice;
            NGAP_S_NSSAI_t *s_nssai;

            if (!snssai || snssai->sst < 0 || snssai->sst > 255 || (snssai->sd && !all_hex(snssai->sd, strlen(snssai->sd))) ||
                    (snssai->sd && strlen(snssai->sd) != 6)) {
                why = "a sliceScope entry that is not an S-NSSAI";
                goto reject;
            }
            slice = CALLOC(1, sizeof(*slice));
            ogs_assert(slice);
            ASN_SEQUENCE_ADD(&config->sliceSupportListQMC->list, slice);
            s_nssai = CALLOC(1, sizeof(*s_nssai));
            ogs_assert(s_nssai);
            slice->s_NSSAI = s_nssai;
            ogs_asn_uint8_to_OCTET_STRING((uint8_t)snssai->sst, &s_nssai->sST);
            if (snssai->sd) {
                s_nssai->sD = CALLOC(1, sizeof(NGAP_SD_t));
                ogs_assert(s_nssai->sD);
                ogs_asn_uint24_to_OCTET_STRING(ogs_s_nssai_sd_from_string(snssai->sd), s_nssai->sD);
            }
        }
    }

    if (job->mdt_alignment_info) {
        uint8_t trace_id[8];

        if (!mdt_alignment_to_octets(job->mdt_alignment_info, trace_id)) {
            why = "an mdtAlignmentInfo that is not MCC-MNC-TraceId-RecordingSessionReference";
            goto reject;
        }
        config->mDT_AlignmentInfo = CALLOC(1, sizeof(*config->mDT_AlignmentInfo));
        ogs_assert(config->mDT_AlignmentInfo);
        config->mDT_AlignmentInfo->present = NGAP_MDT_AlignmentInfo_PR_s_basedMDT;
        ogs_asn_buffer_to_OCTET_STRING(trace_id, sizeof(trace_id), &config->mDT_AlignmentInfo->choice.s_basedMDT);
    }

    if (job->available_ran_visible_qoe_metrics && job->available_ran_visible_qoe_metrics->count > 0) {
        config->availableRANVisibleQoEMetrics = CALLOC(1, sizeof(*config->availableRANVisibleQoEMetrics));
        ogs_assert(config->availableRANVisibleQoEMetrics);
        OpenAPI_list_for_each(job->available_ran_visible_qoe_metrics, node) {
            OpenAPI_available_ran_visible_qoe_metric_e metric =
                (OpenAPI_available_ran_visible_qoe_metric_e)(intptr_t)node->data;
            long **target;

            if (metric == OpenAPI_available_ran_visible_qoe_metric_APPLICATION_LAYER_BUFFER_LEVEL_LIST)
                target = &config->availableRANVisibleQoEMetrics->applicationLayerBufferLevelList;
            else if (metric == OpenAPI_available_ran_visible_qoe_metric_PLAYOUT_DELAY_FOR_MEDIA_STARTUP)
                target = &config->availableRANVisibleQoEMetrics->playoutDelayForMediaStartup;
            else {
                why = "an availableRanVisibleQoeMetrics entry that is not a metric";
                goto reject;
            }
            if (!*target) {
                *target = CALLOC(1, sizeof(long));
                ogs_assert(*target);
                **target = 0;   /* "true" */
            }
        }
    }

    /* TS 38.413 V19.4.0 clause 9.3.1.224: "Communication Service Type | O | | ENUMERATED (MBS broadcast, MBS multicast,
     * ..., unicast) | This IE indicates the type of communication service for which the QoE measurement collection
     * should be performed." and TS 29.571 table 5.6.4.7-1: "mbsCommunicationServiceType ... (i.e. "MULTICAST",
     * "BROADCAST")". The IE of the NGAP ASN.1 held is MBSCommServiceType (broadcast, multicast), which is the same
     * identifier (399) and values. */
    if (job->mbs_communication_service_type != OpenAPI_mbs_service_type_NULL) {
        NGAP_ProtocolExtensionContainer_14713P438_t *ext;
        NGAP_UEAppLayerMeasConfigInfo_ExtIEs_t *ext_ie;
        NGAP_MBSCommServiceType_t *type;

        ext = CALLOC(1, sizeof(*ext));
        ogs_assert(ext);
        ext_ie = CALLOC(1, sizeof(*ext_ie));
        ogs_assert(ext_ie);
        ASN_SEQUENCE_ADD(&ext->list, ext_ie);
        ext_ie->id = NGAP_ProtocolIE_ID_id_MBSCommServiceType;
        ext_ie->criticality = NGAP_Criticality_ignore;
        ext_ie->extensionValue.present =
            NGAP_UEAppLayerMeasConfigInfo_ExtIEs__extensionValue_PR_MBSCommServiceType;
        type = CALLOC(1, sizeof(*type));
        ogs_assert(type);
        *type = job->mbs_communication_service_type == OpenAPI_mbs_service_type_BROADCAST ?
            NGAP_MBSCommServiceType_broadcast : NGAP_MBSCommServiceType_multicast;
        ext_ie->extensionValue.choice.MBSCommServiceType = type;
        config->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)ext;
    }

    return info;

reject:
    ogs_error("[%s] QMC job [%s] is not given to the NG-RAN node: %s", supi ? supi : "",
            job->qoe_reference ? job->qoe_reference : "", why);
    if (info)
        ASN_STRUCT_FREE(asn_DEF_NGAP_QMCConfigInfo, info);
    return NULL;
}

/* The job of the UE becomes \p new_job (NULL: none). The job it had is to be deactivated if it was one that the AMF could give. */
static void replace_job(OpenAPI_qmc_config_info_t **job, OpenAPI_qmc_config_info_t *new_job, amf_qmc_change_t *out)
{
    if (*job) {
        uint8_t reference[6];

        if (amf_qmc_reference_to_octets(*job, reference)) {
            out->deactivate = true;
            memcpy(out->old_reference, reference, sizeof(reference));
        }
        OpenAPI_qmc_config_info_free(*job);
    }
    *job = new_job;
    out->configure = new_job != NULL;
}

int amf_qmc_apply_change(OpenAPI_qmc_config_info_t **job, const OpenAPI_change_item_t *change,
        amf_qmc_change_t *out, const char *supi)
{
    const char *path;
    bool whole_data;
    cJSON *json = NULL;
    OpenAPI_qmc_config_info_t *new_job = NULL;

    ogs_assert(job);
    ogs_assert(change);
    ogs_assert(out);

    path = change->path;
    if (!path)
        return OGS_OK;
    whole_data = path[0] == '\0';
    if (!whole_data && strcmp(path, "/qmcConfigInfo") != 0) {
        if (strncmp(path, "/qmcConfigInfo/", strlen("/qmcConfigInfo/")) == 0)
            ogs_warn("[%s] QMC job: a change below /qmcConfigInfo is not applied (path %s), the job is replaced as a "
                    "whole", supi ? supi : "", path);
        return OGS_OK;
    }

    switch (change->op) {
    case OpenAPI_change_type_ADD:
    case OpenAPI_change_type_REPLACE:
        if (!change->new_value || !change->new_value->json) {
            ogs_error("[%s] QMC job: no new_value in the change of %s", supi ? supi : "", path);
            return OGS_ERROR;
        }
        json = change->new_value->json;
        if (whole_data) {
            /* the complete replacement of the data: the job is the one in it, none if it has none */
            if (!cJSON_IsObject(json))
                return OGS_OK;
            json = cJSON_GetObjectItemCaseSensitive(json, "qmcConfigInfo");
        }
        if (json && !cJSON_IsNull(json)) {
            new_job = OpenAPI_qmc_config_info_parseFromJSON(json);
            if (!new_job) {
                ogs_error("[%s] QMC job: the new value of %s is not a QmcConfigInfo", supi ? supi : "", path);
                return OGS_ERROR;
            }
            if (*job) {
                /* the same job again is no change */
                cJSON *old_json = OpenAPI_qmc_config_info_convertToJSON(*job);
                cJSON *new_json = OpenAPI_qmc_config_info_convertToJSON(new_job);
                bool same = old_json && new_json && ogs_sbi_json_is_equal(old_json, new_json);

                if (old_json)
                    cJSON_Delete(old_json);
                if (new_json)
                    cJSON_Delete(new_json);
                if (same) {
                    OpenAPI_qmc_config_info_free(new_job);
                    return OGS_OK;
                }
            }
        } else if (!*job) {
            return OGS_OK;
        }
        replace_job(job, new_job, out);
        return OGS_OK;

    case OpenAPI_change_type__REMOVE:
        if (*job)
            replace_job(job, NULL, out);
        return OGS_OK;

    default:
        return OGS_OK;
    }
}
