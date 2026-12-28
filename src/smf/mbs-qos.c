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

#include "mbs-config.h"
#include "mbs-qos.h"

#define MAX_5QI 255
#define MAX_PACKET_LOSS_RATE 1000       /* tenths of percent */
#define MAX_ARP_PRIORITY_LEVEL 15

typedef struct arp_s {
    bool present;
    int priority_level;
    bool may_preempt, preemptable;
} arp_t;

static struct {
    arp_t arp[OpenAPI_reserv_priority_PRIO_16 + 1];     /* by ReservPriority; that of its NULL is for the flows without one */
    struct {
        bool present;
        int rate;
    } max_packet_loss_rate[MAX_5QI + 1];                /* by 5QI */
} config;

/* === Configuration ================================================================================================ */

static bool parse_list(ogs_yaml_iter_t *iter, const char *name, bool (*parse_item)(ogs_yaml_iter_t *iter));
static bool parse_arp(ogs_yaml_iter_t *iter);
static bool parse_max_packet_loss_rate(ogs_yaml_iter_t *iter);

bool smf_mbs_qos_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_assert(iter);

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_yaml_iter_t value;

        ogs_assert(key);
        ogs_yaml_iter_recurse(iter, &value);
        if (!strcmp(key, "arp")) {
            if (!parse_list(&value, key, parse_arp))
                return false;
        } else if (!strcmp(key, "maxPacketLossRate")) {
            if (!parse_list(&value, key, parse_max_packet_loss_rate))
                return false;
        } else {
            ogs_error("unknown key `smf.mbsQos.%s`", key);
            return false;
        }
    }
    return true;
}

static bool parse_list(ogs_yaml_iter_t *iter, const char *name, bool (*parse_item)(ogs_yaml_iter_t *iter))
{
    if (ogs_yaml_iter_type(iter) != YAML_SEQUENCE_NODE) {
        ogs_error("`smf.mbsQos.%s` is not a list", name);
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        ogs_yaml_iter_t item;

        ogs_yaml_iter_recurse(iter, &item);
        if (ogs_yaml_iter_type(&item) != YAML_MAPPING_NODE || !parse_item(&item)) {
            ogs_error("`smf.mbsQos.%s` has an entry that is not valid, or is there twice", name);
            return false;
        }
    }
    return true;
}

static bool parse_arp(ogs_yaml_iter_t *iter)
{
    OpenAPI_reserv_priority_e priority = OpenAPI_reserv_priority_NULL;
    arp_t arp;

    memset(&arp, 0, sizeof(arp));
    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter), *value = ogs_yaml_iter_value(iter);
        bool valid = false;

        ogs_assert(key);
        if (!strcmp(key, "mbsSdfResPrio")) {
            priority = OpenAPI_reserv_priority_FromString((char *)value);
            valid = priority != OpenAPI_reserv_priority_NULL;
        } else if (!strcmp(key, "priorityLevel")) {
            valid = smf_mbs_config_number(value, 1, MAX_ARP_PRIORITY_LEVEL, &arp.priority_level);
        } else if (!strcmp(key, "mayPreempt")) {
            valid = smf_mbs_config_bool(value, &arp.may_preempt);
        } else if (!strcmp(key, "preemptable")) {
            valid = smf_mbs_config_bool(value, &arp.preemptable);
        }
        if (!valid) {
            ogs_error("`smf.mbsQos.arp.%s` [%s] is not acceptable", key, value ? value : "");
            return false;
        }
    }
    if (!arp.priority_level || config.arp[priority].present)
        return false;
    arp.present = true;
    config.arp[priority] = arp;
    return true;
}

static bool parse_max_packet_loss_rate(ogs_yaml_iter_t *iter)
{
    int five_qi = 0, rate = -1;

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter), *value = ogs_yaml_iter_value(iter);
        bool valid = false;

        ogs_assert(key);
        if (!strcmp(key, "5qi"))
            valid = smf_mbs_config_number(value, 1, MAX_5QI, &five_qi);
        else if (!strcmp(key, "downlink"))
            valid = smf_mbs_config_number(value, 0, MAX_PACKET_LOSS_RATE, &rate);
        if (!valid) {
            ogs_error("`smf.mbsQos.maxPacketLossRate.%s` [%s] is not acceptable", key, value ? value : "");
            return false;
        }
    }
    if (!five_qi || rate < 0 || config.max_packet_loss_rate[five_qi].present)
        return false;
    config.max_packet_loss_rate[five_qi].present = true;
    config.max_packet_loss_rate[five_qi].rate = rate;
    return true;
}

void smf_mbs_qos_final(void)
{
    memset(&config, 0, sizeof(config));
}

/* === QoS flows ==================================================================================================== */

/*
 * [Implementation-defined] Jaime (UPV): TS 29.513 V19.7.0 table 7.5.2-2 has the PCF derive the ARP from the reservation
 * priority with an algorithm that it leaves to the application. Without PCF, the MB-SMF takes it from this table.
 */
void smf_mbs_qos_flow_take_arp(smf_mbs_qos_flow_t *flow, OpenAPI_reserv_priority_e priority)
{
    const arp_t *arp = NULL;

    ogs_assert(flow);

    if (priority >= OGS_ARRAY_SIZE(config.arp))
        return;
    arp = config.arp[priority].present ? &config.arp[priority] : &config.arp[OpenAPI_reserv_priority_NULL];
    if (!arp->present)
        return;
    flow->arp_present = true;
    flow->arp_priority_level = arp->priority_level;
    flow->arp_may_preempt = arp->may_preempt;
    flow->arp_preemptable = arp->preemptable;
}

/*
 * TS 23.501 V19.9.0 clause 5.7.2.8: “The Maximum Packet Loss Rate (UL, DL) indicates the maximum rate for lost packets of the QoS Flow that can be tolerated in the uplink and downlink direction.”
 * It is optional, and no service information nor policy of an MBS session has it.
 *
 * [Implementation-defined] Jaime (UPV): it is the one that the operator sets for the 5QI, for a GBR QoS flow.
 */
bool smf_mbs_qos_flow_max_packet_loss_rate(const smf_mbs_qos_flow_t *flow, int *rate)
{
    ogs_assert(flow);
    ogs_assert(rate);

    if (flow->max_packet_loss_rate_present) {
        *rate = flow->max_packet_loss_rate;
        return true;
    }
    if (!config.max_packet_loss_rate[flow->five_qi].present)
        return false;
    *rate = config.max_packet_loss_rate[flow->five_qi].rate;
    return true;
}
