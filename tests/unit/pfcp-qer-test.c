/*
 * Copyright (C) 2026 5G-MAG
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

#include "ogs-pfcp.h"
#include "core/abts.h"

/*
 * QER Indications of TS 29.244 V19.6.0 figure 8.2.216-1: bit 3 EML4S, bit 4 PDUSM, bit 5 DBSMI, bit 6 TNBMI (octet 5 values 0x04,
 * 0x08, 0x10, 0x20), carried in Create QER and Update QER.
 */

static ogs_pfcp_sess_t sess;
static bool initialized = false;

static void qer_indications_setup(void)
{
    if (!initialized) {
        ogs_app()->pool.sess = 4;
        ogs_app()->pool.nf = 4;
        ogs_pfcp_context_init();
        initialized = true;
    }
    memset(&sess, 0, sizeof(sess));
    ogs_pfcp_pool_init(&sess);
}

static void qer_indications_teardown(void)
{
    ogs_pfcp_sess_clear(&sess);
    ogs_pfcp_pool_final(&sess);
    ogs_pfcp_context_final();
    initialized = false;
}

static void pfcp_qer_burst_create(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t *qer = NULL, *out = NULL;
    ogs_pfcp_tlv_create_qer_t tlv;
    uint8_t cause = 0, offending = 0;

    qer_indications_setup();
    qer = ogs_pfcp_qer_add(&sess);
    ABTS_PTR_NOTNULL(tc, qer);

    /* Data Burst Size alone: bit 5 */
    qer->data_burst_size_marking = true;
    memset(&tlv, 0, sizeof(tlv));
    ogs_pfcp_build_create_qer(&tlv, 0, qer);
    ABTS_INT_EQUAL(tc, 1, tlv.qer_indications.presence);
    ABTS_INT_EQUAL(tc, 0x10, ((uint8_t *)tlv.qer_indications.data)[0]);
    out = ogs_pfcp_handle_create_qer(&sess, &tlv, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_TRUE(tc, out->data_burst_size_marking);
    ABTS_TRUE(tc, !out->time_to_next_burst_marking);

    /* Time to Next Burst alone: bit 6 */
    qer->data_burst_size_marking = false;
    qer->time_to_next_burst_marking = true;
    memset(&tlv, 0, sizeof(tlv));
    ogs_pfcp_build_create_qer(&tlv, 0, qer);
    ABTS_INT_EQUAL(tc, 0x20, ((uint8_t *)tlv.qer_indications.data)[0]);
    out = ogs_pfcp_handle_create_qer(&sess, &tlv, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_TRUE(tc, !out->data_burst_size_marking);
    ABTS_TRUE(tc, out->time_to_next_burst_marking);

    /* with the other indications: EML4S 0x04, PDUSM 0x08 */
    qer->data_burst_size_marking = true;
    qer->ecn_marking_l4s = true;
    qer->pdu_set_marking = true;
    memset(&tlv, 0, sizeof(tlv));
    ogs_pfcp_build_create_qer(&tlv, 0, qer);
    ABTS_INT_EQUAL(tc, 0x3c, ((uint8_t *)tlv.qer_indications.data)[0]);
    out = ogs_pfcp_handle_create_qer(&sess, &tlv, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_TRUE(tc, out->ecn_marking_l4s && out->pdu_set_marking && out->data_burst_size_marking && out->time_to_next_burst_marking);

    /* none asked: no QER Indications IE, and a Create QER that has none clears the flags */
    qer->data_burst_size_marking = qer->time_to_next_burst_marking = qer->ecn_marking_l4s = qer->pdu_set_marking = false;
    memset(&tlv, 0, sizeof(tlv));
    ogs_pfcp_build_create_qer(&tlv, 0, qer);
    ABTS_INT_EQUAL(tc, 0, tlv.qer_indications.presence);
    out = ogs_pfcp_handle_create_qer(&sess, &tlv, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_TRUE(tc, !out->data_burst_size_marking && !out->time_to_next_burst_marking);

    qer_indications_teardown();
}

static void pfcp_qer_burst_update(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t *qer = NULL, *out = NULL;
    ogs_pfcp_tlv_update_qer_t tlv;
    uint8_t cause = 0, offending = 0;

    qer_indications_setup();
    qer = ogs_pfcp_qer_add(&sess);
    ABTS_PTR_NOTNULL(tc, qer);

    qer->data_burst_size_marking = true;
    qer->time_to_next_burst_marking = true;
    memset(&tlv, 0, sizeof(tlv));
    ogs_pfcp_build_update_qer(&tlv, 0, qer, OGS_PFCP_MODIFY_QOS_MODIFY);
    ABTS_INT_EQUAL(tc, 0x30, ((uint8_t *)tlv.qer_indications.data)[0]);
    qer->data_burst_size_marking = qer->time_to_next_burst_marking = false;
    out = ogs_pfcp_handle_update_qer(&sess, &tlv, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_TRUE(tc, out->data_burst_size_marking && out->time_to_next_burst_marking);

    /* the Update QER that stops one of them: bits are on or off each time */
    qer->data_burst_size_marking = false;
    qer->time_to_next_burst_marking = true;
    memset(&tlv, 0, sizeof(tlv));
    ogs_pfcp_build_update_qer(&tlv, 0, qer, OGS_PFCP_MODIFY_QOS_MODIFY);
    ABTS_INT_EQUAL(tc, 0x20, ((uint8_t *)tlv.qer_indications.data)[0]);
    qer->data_burst_size_marking = true;
    out = ogs_pfcp_handle_update_qer(&sess, &tlv, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_TRUE(tc, !out->data_burst_size_marking && out->time_to_next_burst_marking);

    qer_indications_teardown();
}

/*
 * A Create PDR whose SDF Filter has a Flow Description that cannot be compiled is refused with "Mandatory IE incorrect"
 * and the SDF Filter as the offending IE (TS 29.244 V19.6.0 clause 7.6.8), on N4 as on N4mb.
 */
static void pfcp_pdr_invalid_flow_description(abts_case *tc, void *data)
{
    static const char description[] = "garbage";
    uint8_t octets[4 + sizeof(description)];
    ogs_pfcp_tlv_create_pdr_t create;
    ogs_pfcp_pdr_t *out = NULL;
    uint8_t cause = 0;
    uint16_t offending = 0;

    qer_indications_setup();
    memset(octets, 0, sizeof(octets));
    octets[0] = 0x01;       /* FD */
    octets[3] = (uint8_t)strlen(description);
    memcpy(octets + 4, description, strlen(description));

    memset(&create, 0, sizeof(create));
    create.presence = 1;
    create.pdr_id.presence = 1;
    create.pdr_id.u16 = 1;
    create.far_id.presence = 1;
    create.far_id.u32 = 1;
    create.pdi.presence = 1;
    create.pdi.source_interface.presence = 1;
    create.pdi.source_interface.u8 = OGS_PFCP_INTERFACE_CORE;
    create.pdi.sdf_filter[0].presence = 1;
    create.pdi.sdf_filter[0].data = octets;
    create.pdi.sdf_filter[0].len = (uint16_t)(4 + strlen(description));
    out = ogs_pfcp_handle_create_pdr(&sess, &create, NULL, &cause, &offending);
    ABTS_PTR_EQUAL(tc, NULL, out);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_MANDATORY_IE_INCORRECT, cause);
    ABTS_INT_EQUAL(tc, OGS_PFCP_SDF_FILTER_TYPE, offending);

    qer_indications_teardown();
}

/*
 * A Create FAR whose MBS Multicast Parameters have an empty Outer Header Creation is refused with "Invalid length" (TS 29.244
 * V19.6.0 clause 7.6.7). The handler of a PFCP session that is not of an MBS session gets it unchecked.
 */
static void pfcp_far_empty_mbs_outer_header_creation(abts_case *tc, void *data)
{
    ogs_pfcp_tlv_create_far_t create;
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_far_t *far = NULL;
    uint8_t cause = 0;
    uint16_t offending = 0;

    qer_indications_setup();
    pdr = ogs_pfcp_pdr_add(&sess);
    ABTS_PTR_NOTNULL(tc, pdr);
    far = ogs_pfcp_far_add(&sess);
    ABTS_PTR_NOTNULL(tc, far);
    ogs_pfcp_pdr_associate_far(pdr, far);

    memset(&create, 0, sizeof(create));
    create.presence = 1;
    create.far_id.presence = 1;
    create.far_id.u32 = far->id;
    create.apply_action.presence = 1;
    create.apply_action.u16 = OGS_PFCP_APPLY_ACTION_FSSM;
    create.mbs_multicast_parameters.presence = 1;
    create.mbs_multicast_parameters.destination_interface.presence = 1;
    create.mbs_multicast_parameters.destination_interface.u8 = OGS_PFCP_INTERFACE_ACCESS;
    create.mbs_multicast_parameters.outer_header_creation.presence = 1;
    ABTS_PTR_EQUAL(tc, NULL, ogs_pfcp_handle_create_far(&sess, &create, &cause, &offending));
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_INVALID_LENGTH, cause);
    ABTS_INT_EQUAL(tc, OGS_PFCP_OUTER_HEADER_CREATION_TYPE, offending);

    qer_indications_teardown();
}

/*
 * QoS flow identifier of an Update QER (TS 29.244 V19.6.0 table 7.5.4.5-1: "This IE shall be present if it needs to be
 * modified."): present, it is the new QFI of the QER; absent, the QFI stays.
 */
static void pfcp_qer_update_qfi(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t *qer = NULL, *out = NULL;
    ogs_pfcp_tlv_update_qer_t update;
    uint8_t cause = 0, offending = 0;

    qer_indications_setup();
    qer = ogs_pfcp_qer_add(&sess);
    ABTS_PTR_NOTNULL(tc, qer);
    qer->qfi = 1;

    memset(&update, 0, sizeof(update));
    update.presence = 1;
    update.qer_id.presence = 1;
    update.qer_id.u32 = qer->id;
    update.qos_flow_identifier.presence = 1;
    update.qos_flow_identifier.u8 = 9;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_INT_EQUAL(tc, 9, qer->qfi);

    update.qos_flow_identifier.presence = 0;
    update.gate_status.presence = 1;
    update.gate_status.u8 = 0;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_INT_EQUAL(tc, 9, qer->qfi);

    qer_indications_teardown();
}

/* The QER that gets its QFI with an Update QER is the one whose QFI goes in the packets of the PDR */
static void pfcp_qer_update_qfi_of_a_pdr(abts_case *tc, void *data)
{
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pfcp_qer_t *common = NULL, *own = NULL;
    ogs_pfcp_tlv_update_qer_t update;
    uint8_t cause = 0;
    uint16_t offending = 0;

    qer_indications_setup();
    pdr = ogs_pfcp_pdr_add(&sess);
    common = ogs_pfcp_qer_add(&sess);
    own = ogs_pfcp_qer_add(&sess);
    ABTS_TRUE(tc, ogs_pfcp_pdr_add_qer(pdr, common) && ogs_pfcp_pdr_add_qer(pdr, own));
    ABTS_PTR_EQUAL(tc, common, pdr->qer);

    memset(&update, 0, sizeof(update));
    update.presence = 1;
    update.qer_id.presence = 1;
    update.qer_id.u32 = own->id;
    update.qos_flow_identifier.presence = 1;
    update.qos_flow_identifier.u8 = 5;
    ABTS_PTR_EQUAL(tc, own, ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending));
    ABTS_PTR_EQUAL(tc, own, pdr->qer);
    ABTS_INT_EQUAL(tc, 1, pdr->num_of_other_qer);
    ABTS_PTR_EQUAL(tc, common, pdr->other_qer[0]);

    qer_indications_teardown();
}

/* TS 29.244 V19.6.0 table 7.5.4.2-1: “When present, this IE shall contain the list of all the QER IDs to be associated to the PDR.”
 * The Precedence puts the PDR in its place among the others. */
static void pfcp_update_pdr_qers_and_precedence(abts_case *tc, void *data)
{
    ogs_pfcp_pdr_t *first = NULL, *second = NULL;
    ogs_pfcp_qer_t *old = NULL, *kept = NULL;
    ogs_pfcp_tlv_update_pdr_t update;
    uint8_t cause = 0;
    uint16_t offending = 0;

    qer_indications_setup();
    first = ogs_pfcp_pdr_add(&sess);
    second = ogs_pfcp_pdr_add(&sess);
    ogs_pfcp_pdr_reorder_by_precedence(first, 100);
    ogs_pfcp_pdr_reorder_by_precedence(second, 200);
    old = ogs_pfcp_qer_add(&sess);
    kept = ogs_pfcp_qer_add(&sess);
    kept->qfi = 5;
    ABTS_TRUE(tc, ogs_pfcp_pdr_add_qer(second, old));

    /* neither of them, neither changes */
    memset(&update, 0, sizeof(update));
    update.presence = 1;
    update.pdr_id.presence = 1;
    update.pdr_id.u16 = second->id;
    ABTS_PTR_EQUAL(tc, second, ogs_pfcp_handle_update_pdr(&sess, &update, &cause, &offending));
    ABTS_PTR_EQUAL(tc, old, second->qer);
    ABTS_PTR_EQUAL(tc, first, ogs_list_first(&sess.pdr_list));

    /* one that is there, and one whose Create QER is in the same request */
    update.precedence.presence = 1;
    update.precedence.u32 = 50;
    update.qer_id[0].presence = update.qer_id[1].presence = 1;
    update.qer_id[0].u32 = 77;
    update.qer_id[1].u32 = kept->id;
    ABTS_PTR_EQUAL(tc, second, ogs_pfcp_handle_update_pdr(&sess, &update, &cause, &offending));
    ABTS_PTR_EQUAL(tc, kept, second->qer);
    ABTS_INT_EQUAL(tc, 1, second->num_of_other_qer);
    ABTS_TRUE(tc, second->num_of_other_qer == 1 && second->other_qer[0] == ogs_pfcp_qer_find(&sess, 77));
    ABTS_INT_EQUAL(tc, 50, second->precedence);
    ABTS_PTR_EQUAL(tc, second, ogs_list_first(&sess.pdr_list));

    qer_indications_teardown();
}

/*
 * IQFISN, bit 1 of the QER Indications (TS 29.244 V19.6.0 clause 8.2.216), comes in the Create QER only; an Update QER,
 * which has no such indication (table 7.5.4.5-1), leaves it as it was.
 */
static void pfcp_qer_mbs_qfi_sn_kept(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t *qer = NULL, *out = NULL;
    ogs_pfcp_tlv_create_qer_t create;
    ogs_pfcp_tlv_update_qer_t update;
    uint8_t cause = 0, offending = 0;
    uint8_t iqfisn = 0x01;

    qer_indications_setup();
    qer = ogs_pfcp_qer_add(&sess);
    ABTS_PTR_NOTNULL(tc, qer);

    memset(&create, 0, sizeof(create));
    ogs_pfcp_build_create_qer(&create, 0, qer);
    create.qer_indications.presence = 1;
    create.qer_indications.data = &iqfisn;
    create.qer_indications.len = 1;
    out = ogs_pfcp_handle_create_qer(&sess, &create, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_TRUE(tc, out->insert_mbs_qfi_sn);

    /* only the QER ID and the Gate Status */
    memset(&update, 0, sizeof(update));
    update.presence = 1;
    update.qer_id.presence = 1;
    update.qer_id.u32 = qer->id;
    update.gate_status.presence = 1;
    update.gate_status.u8 = 0;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_TRUE(tc, out->insert_mbs_qfi_sn);

    /* with QER Indications whose bit 1 is 0 */
    memset(&update, 0, sizeof(update));
    ogs_pfcp_build_update_qer(&update, 0, qer, OGS_PFCP_MODIFY_QOS_MODIFY);
    ABTS_INT_EQUAL(tc, 1, update.qer_indications.presence);
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_TRUE(tc, out->insert_mbs_qfi_sn);

    qer_indications_teardown();
}

/*
 * Maximum bit rate of a QER (TS 29.244 V19.6.0 clause 7.5.2.5, Maximum Bitrate; clause 8.2.115, Averaging Window) in the Create QER and
 * Update QER the UPF receives.
 */
static void pfcp_qer_rate_parse(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t *qer = NULL, *out = NULL;
    ogs_pfcp_tlv_create_qer_t create;
    ogs_pfcp_tlv_update_qer_t update;
    uint8_t cause = 0, offending = 0;

    qer_indications_setup();
    qer = ogs_pfcp_qer_add(&sess);
    ABTS_PTR_NOTNULL(tc, qer);

    qer->mbr.uplink = 1000000;
    qer->mbr.downlink = 3000000;
    memset(&create, 0, sizeof(create));
    ogs_pfcp_build_create_qer(&create, 0, qer);
    qer->mbr.uplink = qer->mbr.downlink = 0;
    out = ogs_pfcp_handle_create_qer(&sess, &create, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_INT_EQUAL(tc, 1000000, (int)out->mbr.uplink);
    ABTS_INT_EQUAL(tc, 3000000, (int)out->mbr.downlink);
    ABTS_INT_EQUAL(tc, 0, (int)out->averaging_window);

    /* Averaging Window in milliseconds */
    create.averaging_window.presence = 1;
    create.averaging_window.u32 = 500;
    out = ogs_pfcp_handle_create_qer(&sess, &create, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_INT_EQUAL(tc, 500, (int)out->averaging_window);

    /* an Update QER changes the rate and the window, and keeps what it does not carry */
    qer->mbr.uplink = 2000000;
    qer->mbr.downlink = 5000000;
    memset(&update, 0, sizeof(update));
    ogs_pfcp_build_update_qer(&update, 0, qer, OGS_PFCP_MODIFY_QOS_MODIFY);
    qer->mbr.uplink = qer->mbr.downlink = 0;
    update.averaging_window.presence = 1;
    update.averaging_window.u32 = 200;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_INT_EQUAL(tc, 2000000, (int)out->mbr.uplink);
    ABTS_INT_EQUAL(tc, 5000000, (int)out->mbr.downlink);
    ABTS_INT_EQUAL(tc, 200, (int)out->averaging_window);

    qer_indications_teardown();
}

/*
 * MBR and GBR are Extendable (TS 29.244 V19.6.0 table 8.1.2-1): the octets after the 10 fixed ones are ignored. In an
 * Update QER a null length removes them (clause 5.6.3); fewer than 10 octets are refused.
 */
static void pfcp_qer_bitrate_length(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t *qer = NULL, *out = NULL;
    ogs_pfcp_tlv_create_qer_t create;
    ogs_pfcp_tlv_update_qer_t update;
    uint8_t cause = 0;
    uint16_t offending = 0;
    /* 1000 kbps uplink, 2000 kbps downlink and two more octets */
    uint8_t rate[12] = { 0, 0, 0, 0x03, 0xe8, 0, 0, 0, 0x07, 0xd0, 0xff, 0xff };

    qer_indications_setup();
    qer = ogs_pfcp_qer_add(&sess);
    ABTS_PTR_NOTNULL(tc, qer);

    memset(&create, 0, sizeof(create));
    ogs_pfcp_build_create_qer(&create, 0, qer);
    create.maximum_bitrate.presence = 1;
    create.maximum_bitrate.data = rate;
    create.maximum_bitrate.len = sizeof(rate);
    create.guaranteed_bitrate = create.maximum_bitrate;
    out = ogs_pfcp_handle_create_qer(&sess, &create, &cause, &offending);
    ABTS_PTR_NOTNULL(tc, out);
    ABTS_INT_EQUAL(tc, 1000000, (int)out->mbr.uplink);
    ABTS_INT_EQUAL(tc, 2000000, (int)out->mbr.downlink);
    ABTS_INT_EQUAL(tc, 2000000, (int)out->gbr.downlink);

    /* null length: the MBR goes, the GBR stays */
    memset(&update, 0, sizeof(update));
    update.presence = 1;
    update.qer_id.presence = 1;
    update.qer_id.u32 = qer->id;
    update.maximum_bitrate.presence = 1;
    update.maximum_bitrate.len = 0;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_INT_EQUAL(tc, 0, (int)qer->mbr.uplink);
    ABTS_INT_EQUAL(tc, 0, (int)qer->mbr.downlink);
    ABTS_INT_EQUAL(tc, 2000000, (int)qer->gbr.downlink);

    /* and then the GBR */
    update.maximum_bitrate.presence = 0;
    update.guaranteed_bitrate.presence = 1;
    update.guaranteed_bitrate.len = 0;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_INT_EQUAL(tc, 0, (int)qer->gbr.downlink);

    /* 12 octets */
    update.guaranteed_bitrate.presence = 0;
    update.maximum_bitrate.presence = 1;
    update.maximum_bitrate.data = rate;
    update.maximum_bitrate.len = sizeof(rate);
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, qer, out);
    ABTS_INT_EQUAL(tc, 2000000, (int)qer->mbr.downlink);

    /* 8 octets */
    update.maximum_bitrate.len = 8;
    out = ogs_pfcp_handle_update_qer(&sess, &update, &cause, &offending);
    ABTS_PTR_EQUAL(tc, NULL, out);
    ABTS_INT_EQUAL(tc, OGS_PFCP_CAUSE_INVALID_LENGTH, cause);
    ABTS_INT_EQUAL(tc, OGS_PFCP_MBR_TYPE, offending);

    qer_indications_teardown();
}

static void pfcp_qer_rate_allow(abts_case *tc, void *data)
{
    ogs_pfcp_qer_t qer;
    ogs_time_t now = 1000000; /* microseconds */
    int i, allowed;
    uint64_t bytes;

    /* no maximum bit rate: everything passes */
    memset(&qer, 0, sizeof(qer));
    for (i = 0; i < 1000; i++)
        ABTS_TRUE(tc, ogs_pfcp_qer_rate_allow(&qer, true, 1500, now, 2000));

    /* 1 Mbit/s downlink, window 1000 ms: a burst of 125000 bytes, then nothing until time passes; uplink has no maximum */
    memset(&qer, 0, sizeof(qer));
    qer.mbr.downlink = 1000000;
    allowed = 0;
    for (i = 0; i < 200; i++)
        if (ogs_pfcp_qer_rate_allow(&qer, true, 1250, now, 1000)) allowed++;
    ABTS_INT_EQUAL(tc, 100, allowed);
    ABTS_TRUE(tc, ogs_pfcp_qer_rate_allow(&qer, false, 1500, now, 1000));

    /* 100 ms later 12500 bytes were added: ten packets */
    now += 100000;
    allowed = 0;
    for (i = 0; i < 20; i++)
        if (ogs_pfcp_qer_rate_allow(&qer, true, 1250, now, 1000)) allowed++;
    ABTS_INT_EQUAL(tc, 10, allowed);

    /* the Averaging Window of the QER wins over the default: 100 ms gives a burst of 12500 bytes */
    memset(&qer, 0, sizeof(qer));
    qer.mbr.downlink = 1000000;
    qer.averaging_window = 100;
    allowed = 0;
    for (i = 0; i < 200; i++)
        if (ogs_pfcp_qer_rate_allow(&qer, true, 1250, now, 2000)) allowed++;
    ABTS_INT_EQUAL(tc, 10, allowed);

    /* at exactly the rate every packet passes: 1250 bytes every 10 ms for 10 s at 1 Mbit/s */
    memset(&qer, 0, sizeof(qer));
    qer.mbr.downlink = 1000000;
    allowed = 0;
    for (i = 0; i < 1000; i++) {
        now += 10000;
        if (ogs_pfcp_qer_rate_allow(&qer, true, 1250, now, 200)) allowed++;
    }
    ABTS_INT_EQUAL(tc, 1000, allowed);

    /* at twice the rate for 10 s no more than the rate and the first burst pass: 1250000 plus 25000 bytes (window 200 ms) */
    memset(&qer, 0, sizeof(qer));
    qer.mbr.downlink = 1000000;
    bytes = 0;
    for (i = 0; i < 2000; i++) {
        now += 5000;
        if (ogs_pfcp_qer_rate_allow(&qer, true, 1250, now, 200)) bytes += 1250;
    }
    ABTS_TRUE(tc, bytes <= 1275000);
    ABTS_TRUE(tc, bytes >= 1240000);
}

/* A packet that a QER of the PDR drops does not count in the others, and it goes in the direction whose gates are open */
static void pfcp_pdr_qers(abts_case *tc, void *data)
{
    ogs_pfcp_pdr_t *pdr[2];
    ogs_pfcp_qer_t *own[2], *common;
    ogs_time_t now = 1000000;
    int i;

    qer_indications_setup();
    common = ogs_pfcp_qer_add(&sess);
    common->mbr.downlink = 1000000;             /* 100 packets of 1250 octets in 1000 ms */
    for (i = 0; i < 2; i++) {
        pdr[i] = ogs_pfcp_pdr_add(&sess);
        own[i] = ogs_pfcp_qer_add(&sess);
        ABTS_TRUE(tc, ogs_pfcp_pdr_add_qer(pdr[i], common));
        ABTS_TRUE(tc, ogs_pfcp_pdr_add_qer(pdr[i], own[i]));
        ABTS_TRUE(tc, ogs_pfcp_pdr_add_qer(pdr[i], own[i]));
        ABTS_INT_EQUAL(tc, 1, pdr[i]->num_of_other_qer);
        ABTS_PTR_EQUAL(tc, common, pdr[i]->qer);
        own[i]->qfi = i + 1;
        ogs_pfcp_qer_mark_pdrs(own[i]);
        ABTS_PTR_EQUAL(tc, own[i], pdr[i]->qer);        /* the one with the QFI */
        ABTS_PTR_EQUAL(tc, common, pdr[i]->other_qer[0]);
    }
    own[0]->mbr.downlink = 100000;              /* 10 packets */
    for (i = 0; i < 50; i++)
        ABTS_INT_EQUAL(tc, i < 10, ogs_pfcp_pdr_qers_allow(pdr[0], true, 1250, now, 1000));
    for (i = 0; i < 100; i++)
        ABTS_INT_EQUAL(tc, i < 90, ogs_pfcp_pdr_qers_allow(pdr[1], true, 1250, now, 1000));

    common->mbr.downlink = 0;
    common->gate_status.downlink = OGS_PFCP_GATE_CLOSE;
    ABTS_TRUE(tc, !ogs_pfcp_pdr_qers_allow(pdr[1], true, 1250, now, 1000));
    ABTS_TRUE(tc, ogs_pfcp_pdr_qers_allow(pdr[1], false, 1250, now, 1000));

    ogs_pfcp_qer_remove(own[1]);
    ABTS_PTR_EQUAL(tc, common, pdr[1]->qer);
    ABTS_INT_EQUAL(tc, 0, pdr[1]->num_of_other_qer);
    ogs_pfcp_qer_remove(common);
    ABTS_PTR_EQUAL(tc, NULL, pdr[1]->qer);
    ABTS_PTR_EQUAL(tc, own[0], pdr[0]->qer);
    ABTS_INT_EQUAL(tc, 0, pdr[0]->num_of_other_qer);
    qer_indications_teardown();
}

abts_suite *test_pfcp_qer(abts_suite *suite)
{
    suite = ADD_SUITE(suite)

    abts_run_test(suite, pfcp_qer_burst_create, NULL);
    abts_run_test(suite, pfcp_qer_burst_update, NULL);
    abts_run_test(suite, pfcp_qer_update_qfi, NULL);
    abts_run_test(suite, pfcp_qer_update_qfi_of_a_pdr, NULL);
    abts_run_test(suite, pfcp_update_pdr_qers_and_precedence, NULL);
    abts_run_test(suite, pfcp_pdr_invalid_flow_description, NULL);
    abts_run_test(suite, pfcp_far_empty_mbs_outer_header_creation, NULL);
    abts_run_test(suite, pfcp_qer_mbs_qfi_sn_kept, NULL);
    abts_run_test(suite, pfcp_qer_rate_parse, NULL);
    abts_run_test(suite, pfcp_qer_bitrate_length, NULL);
    abts_run_test(suite, pfcp_qer_rate_allow, NULL);
    abts_run_test(suite, pfcp_pdr_qers, NULL);

    return suite;
}
