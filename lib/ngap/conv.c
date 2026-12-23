/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#include <ctype.h>

#include "ogs-ngap.h"
#include "ogs-crypt.h"

void ogs_ngap_uint32_to_GNB_ID(
        uint32_t gnb_id, uint8_t bitsize, NGAP_GNB_ID_t *gNB_ID)
{
    ogs_assert(gNB_ID);

    /* gNB ID : 22bit ~ 32bit */
    ogs_asn_uint32_to_BIT_STRING(gnb_id, bitsize, &gNB_ID->choice.gNB_ID);
    gNB_ID->present = NGAP_GNB_ID_PR_gNB_ID;
}

void ogs_ngap_GNB_ID_to_uint32(NGAP_GNB_ID_t *gNB_ID, uint32_t *gnb_id)
{
    ogs_assert(gnb_id);
    ogs_assert(gNB_ID);

    /* gNB ID : 22bit ~ 32bit */
    ogs_asn_BIT_STRING_to_uint32(&gNB_ID->choice.gNB_ID, gnb_id);
}

void ogs_ngap_uint8_to_AMFRegionID(
        uint8_t region, NGAP_AMFRegionID_t *aMFRegionID)
{
    ogs_assert(aMFRegionID);

    aMFRegionID->size = 1;
    aMFRegionID->buf = CALLOC(aMFRegionID->size, sizeof(uint8_t));

    aMFRegionID->buf[0] = region;
}
void ogs_ngap_uint16_to_AMFSetID(
        uint16_t set, NGAP_AMFSetID_t *aMFSetID)
{
    ogs_assert(aMFSetID);

    aMFSetID->size = 2;
    aMFSetID->buf = CALLOC(aMFSetID->size, sizeof(uint8_t));
    aMFSetID->bits_unused = 6;

    aMFSetID->buf[0] = (set >> 2);
    aMFSetID->buf[1] = ((set & 0x03) << 6);
}
void ogs_ngap_uint8_to_AMFPointer(
        uint8_t pointer, NGAP_AMFPointer_t *aMFPointer)
{
    ogs_assert(aMFPointer);

    aMFPointer->size = 1;
    aMFPointer->buf = CALLOC(aMFPointer->size, sizeof(uint8_t));
    aMFPointer->bits_unused = 2;

    aMFPointer->buf[0] = (pointer << 2);
}

void ogs_ngap_AMFRegionID_to_uint8(
        NGAP_AMFRegionID_t *aMFRegionID, uint8_t *region)
{
    uint8_t *buf = NULL;

    ogs_assert(aMFRegionID);
    ogs_assert(region);

    buf = aMFRegionID->buf;
    ogs_assert(buf);

    *region = buf[0];
}
void ogs_ngap_AMFSetID_to_uint16(
        NGAP_AMFSetID_t *aMFSetID, uint16_t *set)
{
    uint8_t *buf = NULL;

    ogs_assert(aMFSetID);
    ogs_assert(set);

    buf = aMFSetID->buf;
    ogs_assert(buf);

    *set = (buf[0] << 2) + ((buf[1] >> 6) & 0x03);
}
void ogs_ngap_AMFPointer_to_uint8(
        NGAP_AMFPointer_t *aMFPointer, uint8_t *pointer)
{
    uint8_t *buf = NULL;

    ogs_assert(aMFPointer);
    ogs_assert(pointer);

    buf = aMFPointer->buf;
    ogs_assert(buf);

    *pointer = (buf[0] >> 2);
}

void ogs_ngap_nr_cgi_to_ASN(ogs_nr_cgi_t *nr_cgi, NGAP_NR_CGI_t *nR_CGI)
{
    char buf[5];

    ogs_assert(nr_cgi);
    ogs_assert(nR_CGI);

    ogs_asn_buffer_to_OCTET_STRING(
            &nr_cgi->plmn_id, OGS_PLMN_ID_LEN, &nR_CGI->pLMNIdentity);

    /* CellIdentity : 36bit */
    ogs_uint64_to_buffer((nr_cgi->cell_id << 4), 5, buf);
    ogs_asn_buffer_to_BIT_STRING(buf, 5, 4, &nR_CGI->nRCellIdentity);
}

void ogs_ngap_ASN_to_nr_cgi(NGAP_NR_CGI_t *nR_CGI, ogs_nr_cgi_t *nr_cgi)
{
    ogs_assert(nr_cgi);
    ogs_assert(nR_CGI);

    memcpy(&nr_cgi->plmn_id, nR_CGI->pLMNIdentity.buf, OGS_PLMN_ID_LEN);

    /* CellIdentity : 36bit */
    nr_cgi->cell_id =
        (ogs_buffer_to_uint64(nR_CGI->nRCellIdentity.buf, 5) >> 4);
}

void ogs_ngap_5gs_tai_to_ASN(ogs_5gs_tai_t *tai, NGAP_TAI_t *tAI)
{
    ogs_assert(tai);
    ogs_assert(tAI);

    ogs_asn_buffer_to_OCTET_STRING(
            &tai->plmn_id, OGS_PLMN_ID_LEN, &tAI->pLMNIdentity);
    ogs_asn_uint24_to_OCTET_STRING(tai->tac, &tAI->tAC);
}

void ogs_ngap_ASN_to_5gs_tai(NGAP_TAI_t *tAI, ogs_5gs_tai_t *tai)
{
    ogs_assert(tai);
    ogs_assert(tAI);

    memcpy(&tai->plmn_id, tAI->pLMNIdentity.buf, OGS_PLMN_ID_LEN);
    ogs_asn_OCTET_STRING_to_uint24(&tAI->tAC, &tai->tac);
}

// mbs_service_id is parsed with ogs_ascii_to_hex() (lib/core/ogs-conv.c), the general-purpose
// hex-string-to-bytes helper used elsewhere in this codebase, which handles '0'-'9', 'a'-'f' and 'A'-'F'.
// Masking each ASCII character with 0x0F would not do: that recovers a decimal digit's value only because
// '0'-'9' happen to carry it in their low nibble, while a hex letter yields its ASCII low nibble instead
// ('A' = 0x41 -> 0x1, not 0xA). This deployment's generator, smf_tmgi_gen_random_mbs_service_id()
// (src/smf/context.c), emits six uppercase hex characters via ogs_msprintf("%06X", ...), so letters are
// routine: "C3A505" masked that way becomes "331505", the AMF sends a corrupted TMGI, and correlating the
// gNB's correctly echoed-back response through amf_mbs_context_find_by_tmgi() fails every time.
void ogs_ngap_5gs_tmgi_to_ASN(ogs_tmgi_t *tmgi, NGAP_TMGI_t *tMGI)
{
    ogs_assert(tmgi);
    ogs_assert(tMGI);

    OCTET_STRING_t *octet_string = NULL;

    octet_string = (OCTET_STRING_t *) tMGI;
    octet_string->size = 6;
    octet_string->buf = CALLOC(octet_string->size, sizeof(uint8_t));

    // Encode the MBS Service ID: 6 hex characters -> 3 bytes.
    ogs_ascii_to_hex(tmgi->mbs_service_id, (int)strlen(tmgi->mbs_service_id), octet_string->buf, 3);

        // The PLMN Identity is copied whole, the same memcpy idiom ngap_ASN_to_TAI() above uses.
        // ogs_plmn_id_t is already packed as exactly OGS_PLMN_ID_LEN wire bytes on any host endianness (ED2()
        // declarations, lib/proto/types.h), which is the 3GPP TS 24.008 PLMN-Identity encoding.  Packing the
        // nibble pairs by hand (mcc1<<4|mcc2, mcc3<<4|mnc1, mnc2<<4|mnc3) swaps the two nibbles of every byte
        // against that layout: MCC=001/MNC=01 becomes 00 1f 01 rather than 00 f1 10, which a peer decoding the
        // octets independently rejects -- srsRAN_Project_mbs's plmn_identity::from_bytes() asserts "Invalid
        // PLMN Identity" in tmgi_to_rrc_nr_asn1() (rrc_asn1_converters.cpp) and the gNB process ends.
    memcpy(&octet_string->buf[3], &tmgi->plmn_id, OGS_PLMN_ID_LEN);
}

// Inverse of ogs_ngap_5gs_tmgi_to_ASN(), used to correlate an incoming NGAP BROADCAST SESSION SETUP
// RESPONSE's mandatory MBS-SessionID IE back to the AMF's pending amf_mbs_context_t (see
// ngap_handle_broadcast_session_setup_response()).  ogs_hex_to_ascii() (lib/core/ogs-conv.c) produces
// lowercase hex, uppercased here to match this deployment's generator, which uses "%06X":
// amf_mbs_context_find_by_tmgi() compares with a case-sensitive strcmp(), so the decoded string must match
// the stored case, not merely be hex-equivalent.
void ogs_ngap_ASN_to_5gs_tmgi(NGAP_TMGI_t *tMGI, ogs_tmgi_t *tmgi)
{
    OCTET_STRING_t *octet_string = NULL;
    char mbs_service_id[7];
    int i;

    ogs_assert(tMGI);
    ogs_assert(tmgi);

    octet_string = (OCTET_STRING_t *) tMGI;
    ogs_assert(octet_string->size == 6);
    ogs_assert(octet_string->buf);

        // Decode the MBS Service ID: 3 bytes -> 6 hex characters, uppercased (see the note on this function).
    ogs_hex_to_ascii(octet_string->buf, 3, mbs_service_id, sizeof(mbs_service_id));
    for (i = 0; mbs_service_id[i]; i++)
        mbs_service_id[i] = (char)toupper((unsigned char)mbs_service_id[i]);
    tmgi->mbs_service_id = ogs_strdup(mbs_service_id);

        // Decode PLMN ID: exact inverse of the encoding above, the same memcpy idiom ngap_ASN_to_TAI() uses.
    memcpy(&tmgi->plmn_id, &octet_string->buf[3], OGS_PLMN_ID_LEN);

    // TMGI IE (TS 38.413 9.3.1.213) carries no expiration time; that is a separate, optional SBI-level
    // field with no NGAP representation.
    tmgi->expiration_time = NULL;
}

/*
 * The MBS Session ID IE: the TMGI and, for an MBS session in an SNPN, the NID, a BIT STRING of 44 bits. \p nid is the Nid of
 * TS 29.571, 11 hexadecimal digits of either case, or NULL for none; the first digit is the first four bits of the bit string, and
 * the last four bits of the sixth octet are unused. A string that is not 11 hexadecimal digits sets no NID.
 * Basis: 3GPP TS 38.413 V19.4.0, clauses 9.3.1.206 and 9.3.3.42; 3GPP TS 29.571 V19.8.0, clause 5.4.2.
 */
void ogs_ngap_mbs_session_id_to_ASN(ogs_tmgi_t *tmgi, const char *nid, NGAP_MBS_SessionID_t *id)
{
    int i;

    ogs_assert(tmgi);
    ogs_assert(id);

    ogs_ngap_5gs_tmgi_to_ASN(tmgi, &id->tMGI);

    if (!nid)
        return;
    if (strlen(nid) != OGS_MAX_NID_LEN) {
        ogs_error("The NID [%s] is not %d hexadecimal digits, left out", nid, OGS_MAX_NID_LEN);
        return;
    }
    for (i = 0; i < OGS_MAX_NID_LEN; i++) {
        if (!isxdigit((unsigned char)nid[i])) {
            ogs_error("The NID [%s] is not %d hexadecimal digits, left out", nid, OGS_MAX_NID_LEN);
            return;
        }
    }

    id->nID = CALLOC(1, sizeof(*id->nID));
    id->nID->size = 6;
    id->nID->buf = CALLOC(id->nID->size, sizeof(uint8_t));
    id->nID->bits_unused = 4;
    for (i = 0; i < OGS_MAX_NID_LEN; i++) {
        char digit[2] = { nid[i], '\0' };
        unsigned value = (unsigned)strtoul(digit, NULL, 16);

        id->nID->buf[i / 2] |= (i % 2) ? value : value << 4;
    }
}

/*
 * Inverse of the NID of ogs_ngap_mbs_session_id_to_ASN(): the Nid of the MBS Session ID IE as 11 hexadecimal digits in upper
 * case (to be freed by the caller), NULL when the IE carries none or a bit string of another length than 44 bits.
 * Basis: 3GPP TS 38.413 V19.4.0, clauses 9.3.1.206 and 9.3.3.42.
 */
char *ogs_ngap_ASN_to_mbs_session_nid(const NGAP_MBS_SessionID_t *id)
{
    char nid[OGS_MAX_NID_LEN + 1];
    int i;

    ogs_assert(id);

    if (!id->nID)
        return NULL;
    if (!id->nID->buf || id->nID->size != 6 || id->nID->bits_unused != 4) {
        ogs_error("The NID of the MBS Session ID is not 44 bits");
        return NULL;
    }

    for (i = 0; i < OGS_MAX_NID_LEN; i++) {
        unsigned byte = id->nID->buf[i / 2];

        snprintf(&nid[i], 2, "%X", (i % 2) ? (byte & 0xf) : (byte >> 4));
    }
    nid[OGS_MAX_NID_LEN] = '\0';

    return ogs_strdup(nid);
}

/*
 * The number of NR CGIs in \p service_area's NCGI-TAI list (the wire's MBS-ServiceAreaCellList is a flat NR-CGI list).
 */
static int mbs_service_area_num_cells(const ogs_mbs_service_area_t *service_area)
{
    ogs_ncgi_tai_t *ncgi_tai = NULL;
    int count = 0;

    if (!service_area || !service_area->ncgi_tai_list)
        return 0;

    ogs_list_for_each(service_area->ncgi_tai_list, ncgi_tai)
        count += ogs_list_count(&ncgi_tai->cell_list);

    return count;
}

/*
 * Adds the TAI list and the cell list of \p service_area to \p info. TS 38.413 V19.4.0 cl. 9.3.1.209 makes both lists
 * optional ("MBS Service Area Cell List ... 0..<maxnoofCellsforMBS>", "MBS Service Area TAI List ...
 * 0..<maxnoofTAIforMBS>"): a list that the service area does not have is left out.
 */
void ogs_ngap_mbs_service_area_information_to_ASN(
        const ogs_mbs_service_area_t *service_area, NGAP_MBS_ServiceAreaInformation_t *info)
{
    ogs_assert(info);

    if (service_area && service_area->tai_list && ogs_list_count(service_area->tai_list) > 0) {
        NGAP_MBS_ServiceAreaTAIList_t *tai_list = CALLOC(1, sizeof(NGAP_MBS_ServiceAreaTAIList_t));
        ogs_tai_t *tai_entry = NULL;

        ogs_assert(tai_list);
        info->mBS_ServiceAreaTAIList = tai_list;

        ogs_list_for_each(service_area->tai_list, tai_entry) {
            ogs_5gs_tai_t tai;
            NGAP_TAI_t *tAI = CALLOC(1, sizeof(NGAP_TAI_t));
            ogs_assert(tAI);
            ASN_SEQUENCE_ADD(tai_list, tAI);

            tai.plmn_id = tai_entry->plmn_id;
            tai.tac = ogs_uint24_from_string_hexadecimal(tai_entry->tac ? tai_entry->tac : (char *)"0");

            ogs_ngap_5gs_tai_to_ASN(&tai, tAI);
        }
    }

    if (mbs_service_area_num_cells(service_area) > 0) {
        NGAP_MBS_ServiceAreaCellList_t *cell_list = CALLOC(1, sizeof(NGAP_MBS_ServiceAreaCellList_t));
        ogs_ncgi_tai_t *ncgi_tai = NULL;

        ogs_assert(cell_list);
        info->mBS_ServiceAreaCellList = cell_list;

        ogs_list_for_each(service_area->ncgi_tai_list, ncgi_tai) {
            ogs_ncgi_t *ncgi_entry = NULL;

            ogs_list_for_each(&ncgi_tai->cell_list, ncgi_entry) {
                ogs_nr_cgi_t nr_cgi;
                NGAP_NR_CGI_t *nR_CGI = CALLOC(1, sizeof(NGAP_NR_CGI_t));
                ogs_assert(nR_CGI);
                ASN_SEQUENCE_ADD(cell_list, nR_CGI);

                nr_cgi.plmn_id = ncgi_entry->plmn_id;
                // NrCellId (TS 29.571): 9 hex chars, 36 bits -- same encoding ogs_nr_cgi_t.cell_id
                // already expects.
                nr_cgi.cell_id = ncgi_entry->nr_cell_id ?
                    ogs_uint64_from_string_hexadecimal((char *)ncgi_entry->nr_cell_id) : 0;

                ogs_ngap_nr_cgi_to_ASN(&nr_cgi, nR_CGI);
            }
        }
    }

    /* The NR NTN Intended Service Areas: TS 38.413 V19.4.0 clause 9.3.1.209, "MBS Intended Service Area List | O |
     * 0..<maxnoofIntendedAreasforMBS> | | | YES | ignore", each "Intended Service Area Coordinates | M | OCTET STRING |
     * Includes the areaCoordinates contained in the IntendedServiceAreaInfo IE as defined in TS 38.331" (clause 9.3.1.273);
     * the Intended Service Area of the SBI is those octets in base64 (TS 29.571 V19.8.0 clause 5.9.4.4). */
    if (ogs_mbs_service_area_intended_count(service_area) > 0) {
        NGAP_ProtocolExtensionContainer_14713P201_t *ext = NULL;
        NGAP_MBS_ServiceAreaInformation_ExtIEs_t *extIe = NULL;
        NGAP_MBS_IntendedServiceAreaList_t *isa_list = NULL;
        ogs_intended_service_area_t *isa = NULL;

        ext = CALLOC(1, sizeof(*ext));
        ogs_assert(ext);
        extIe = CALLOC(1, sizeof(*extIe));
        ogs_assert(extIe);
        ASN_SEQUENCE_ADD(&ext->list, extIe);
        extIe->id = NGAP_ProtocolIE_ID_id_MBS_IntendedServiceAreaList;
        extIe->criticality = NGAP_Criticality_ignore;
        extIe->extensionValue.present =
            NGAP_MBS_ServiceAreaInformation_ExtIEs__extensionValue_PR_MBS_IntendedServiceAreaList;
        isa_list = CALLOC(1, sizeof(*isa_list));
        ogs_assert(isa_list);
        extIe->extensionValue.choice.MBS_IntendedServiceAreaList = isa_list;

        ogs_list_for_each(service_area->intended_area_list, isa) {
            NGAP_IntendedServiceAreaCoordinates_t *coordinates = NULL;
            uint8_t octets[OGS_MAX_SDU_LEN];
            int len;

            len = ogs_base64_decode_to_buffer(octets, sizeof(octets), isa->bytes);
            if (len <= 0) {
                ogs_error("MBS Intended Service Area: not base64 octets, left out [%.40s]", isa->bytes);
                continue;
            }
            coordinates = CALLOC(1, sizeof(*coordinates));
            ogs_assert(coordinates);
            ogs_asn_buffer_to_OCTET_STRING(octets, len, coordinates);
            ASN_SEQUENCE_ADD(&isa_list->list, coordinates);
        }

        if (isa_list->list.count > 0) {
            info->iE_Extensions = (struct NGAP_ProtocolExtensionContainer *)ext;
        } else {
            /* nothing to carry: no empty list (the IE is 1..N) */
            ASN_STRUCT_FREE(asn_DEF_NGAP_ProtocolExtensionContainer_14713P201, ext);
        }
    }
}
