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

#include <ctype.h>
#include "sbi-path.h"
#include "npcf-handler.h"
#include "bdt.h"
#include "iptv.h"
#include "mbs-policy.h"
#include "mbs-qos.h"

static pcf_context_t self;

int __pcf_log_domain;

static OGS_POOL(pcf_ue_am_pool, pcf_ue_am_t);
static OGS_POOL(pcf_ue_sm_pool, pcf_ue_sm_t);
static OGS_POOL(pcf_sess_pool, pcf_sess_t);
static OGS_POOL(pcf_app_pool, pcf_app_t);

static int context_initialized = 0;

static void pcf_qos_profile_clear(void);
static void clear_ipv4addr(pcf_sess_t *sess);
static void clear_ipv6prefix(pcf_sess_t *sess);
static void naf_client_release(ogs_sbi_client_t *client);
static void naf_client_reap(void);
static void naf_client_reap_all(void);

/*
 * The IPv6 prefixes are kept by length and masked address: the key is the length byte and the bytes of the prefix, so that
 * the longest prefix that contains an address is found by looking up its masks from the longest to the shortest.
 */
static int ipv6prefix_key_len(uint8_t len)
{
    return 1 + ((len + 7) >> 3);
}

static void ipv6prefix_mask(uint8_t *addr6, uint8_t len)
{
    int i;

    for (i = 0; i < OGS_IPV6_LEN; i++) {
        int bits = len - 8 * i;

        if (bits >= 8)
            continue;
        addr6[i] = bits <= 0 ? 0 : (addr6[i] & (uint8_t)(0xff << (8 - bits)));
    }
}


void pcf_context_init(void)
{
    ogs_assert(context_initialized == 0);

    /* Initialize PCF context */
    memset(&self, 0, sizeof(pcf_context_t));

    ogs_log_install_domain(&__ogs_dbi_domain, "dbi", ogs_core()->log.level);
    ogs_log_install_domain(&__pcf_log_domain, "pcf", ogs_core()->log.level);

    ogs_pool_init(&pcf_ue_am_pool, ogs_global_conf()->max.ue);
    ogs_pool_init(&pcf_ue_sm_pool, ogs_global_conf()->max.ue);
    ogs_pool_init(&pcf_sess_pool, ogs_app()->pool.sess);
    ogs_pool_init(&pcf_app_pool, ogs_app()->pool.sess);

    ogs_list_init(&self.pcf_ue_am_list);
    ogs_list_init(&self.pcf_ue_sm_list);

    self.supi_am_hash = ogs_hash_make();
    ogs_assert(self.supi_am_hash);
    self.supi_sm_hash = ogs_hash_make();
    ogs_assert(self.supi_sm_hash);
    self.ipv4addr_hash = ogs_hash_make();
    ogs_assert(self.ipv4addr_hash);
    self.ipv6prefix_hash = ogs_hash_make();
    ogs_assert(self.ipv6prefix_hash);

    context_initialized = 1;
}

void pcf_context_final(void)
{
    ogs_assert(context_initialized == 1);

    pcf_iptv_final();
    pcf_ue_am_remove_all();
    pcf_ue_sm_remove_all();

    pcf_qos_profile_clear();
    pcf_bdt_final();
    pcf_mbs_policy_final();
    pcf_mbs_config_final();

    ogs_assert(self.supi_am_hash);
    ogs_hash_destroy(self.supi_am_hash);
    ogs_assert(self.supi_sm_hash);
    ogs_hash_destroy(self.supi_sm_hash);
    ogs_assert(self.ipv4addr_hash);
    ogs_hash_destroy(self.ipv4addr_hash);
    ogs_assert(self.ipv6prefix_hash);
    ogs_hash_destroy(self.ipv6prefix_hash);

    naf_client_reap_all();

    ogs_pool_final(&pcf_app_pool);
    ogs_pool_final(&pcf_sess_pool);
    ogs_pool_final(&pcf_ue_am_pool);
    ogs_pool_final(&pcf_ue_sm_pool);

    context_initialized = 0;
}

pcf_context_t *pcf_self(void)
{
    return &self;
}

static void pcf_qos_profile_clear(void)
{
    int i;

    for (i = 0; i < self.num_of_qos_profile; i++) {
        ogs_free(self.qos_profile[i].reference);
        if (self.qos_profile[i].dynamic_rule.id)
            ogs_free(self.qos_profile[i].dynamic_rule.id);
    }

    memset(self.qos_profile, 0, sizeof(self.qos_profile));
    self.num_of_qos_profile = 0;
}

static int pcf_context_prepare(void)
{
    pcf_qos_profile_clear();
    return OGS_OK;
}

static int pcf_context_validation(void)
{
    return pcf_iptv_check_config() && pcf_mbs_check_config() ? OGS_OK : OGS_ERROR;
}

static int slice_conf_prepare(void)
{
    return OGS_OK;
}

static int slice_conf_validation(void)
{
    return OGS_OK;
}

static int parse_slice_conf(
        ogs_yaml_iter_t *parent, ogs_app_policy_conf_t *policy_conf)
{
    int rv;
    ogs_yaml_iter_t slice_array, slice_iter;

    ogs_assert(parent);
    ogs_assert(policy_conf);

    rv = slice_conf_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_recurse(parent, &slice_array);
    do {
        ogs_app_slice_conf_t *slice_conf = NULL;
        ogs_s_nssai_t s_nssai;
        bool sst_presence = false;
        bool default_indicator = false;

        s_nssai.sst = 0;
        s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;

        OGS_YAML_ARRAY_NEXT(&slice_array, &slice_iter);
        while (ogs_yaml_iter_next(&slice_iter)) {
            const char *slice_key = ogs_yaml_iter_key(&slice_iter);
            ogs_assert(slice_key);
            if (!strcmp(slice_key, OGS_SST_STRING)) {
                const char *v = ogs_yaml_iter_value(&slice_iter);
                if (v) {
                    sst_presence = true;
                    s_nssai.sst = atoi(v);
                }
            } else if (!strcmp(slice_key, OGS_SD_STRING)) {
                const char *v = ogs_yaml_iter_value(&slice_iter);
                if (v) s_nssai.sd = ogs_s_nssai_sd_from_string(v);
            } else if (!strcmp(slice_key, OGS_DEFAULT_INDICATOR_STRING)) {
                default_indicator = ogs_yaml_iter_bool(&slice_iter);
            }
        }

        if (sst_presence) {
            slice_conf = ogs_app_slice_conf_add(policy_conf, &s_nssai);
            if (!slice_conf) {
                ogs_error("ogs_app_slice_conf_add() failed [SST:%d,SD:0x%x]",
                        s_nssai.sst, s_nssai.sd.v);
                return OGS_ERROR;
            }
            slice_conf->data.default_indicator = default_indicator;
        } else {
            ogs_error("No SST");
            return OGS_ERROR;
        }

        OGS_YAML_ARRAY_RECURSE(&slice_array, &slice_iter);
        while (ogs_yaml_iter_next(&slice_iter)) {
            const char *slice_key = ogs_yaml_iter_key(&slice_iter);
            ogs_assert(slice_key);
            if (!strcmp(slice_key, OGS_SESSION_STRING)) {
                rv = ogs_app_parse_session_conf(&slice_iter, slice_conf);
                if (rv != OGS_OK) {
                    ogs_error("parse_session_conf() failed");
                    return rv;
                }
            }
        }

    } while (ogs_yaml_iter_type(&slice_array) == YAML_SEQUENCE_NODE);

    rv = slice_conf_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

static int policy_conf_prepare(void)
{
    return OGS_OK;
}

static int policy_conf_validation(void)
{
    int rv;

    rv = ogs_app_check_policy_conf();
    if (rv != OGS_OK) {
        ogs_error("ogs_app_check_policy_conf() failed");
        return OGS_ERROR;
    }

    return OGS_OK;
}

ogs_pcc_rule_t *pcf_qos_profile_dynamic_pcc_rule(const char *reference)
{
    int i;

    if (!reference) return NULL;
    for (i = 0; i < self.num_of_qos_profile; i++) {
        if (self.qos_profile[i].dynamic && !strcmp(self.qos_profile[i].reference, reference))
            return &self.qos_profile[i].dynamic_rule;
    }
    return NULL;
}

ogs_pcc_rule_t *pcf_qos_profile_dynamic_pcc_rule_by_index(uint8_t qos_index)
{
    int i;

    for (i = 0; i < self.num_of_qos_profile; i++) {
        if (self.qos_profile[i].dynamic && self.qos_profile[i].qos_index == qos_index)
            return &self.qos_profile[i].dynamic_rule;
    }
    return NULL;
}

pcf_qos_profile_t *pcf_qos_profile_find(const char *reference)
{
    int i;

    if (!reference)
        return NULL;
    for (i = 0; i < self.num_of_qos_profile; i++) {
        if (!strcmp(self.qos_profile[i].reference, reference))
            return &self.qos_profile[i];
    }
    return NULL;
}

static bool pcf_qos_profile_reference_exists(const char *reference)
{
    int i;

    ogs_assert(reference);

    for (i = 0; i < self.num_of_qos_profile; i++) {
        if (!strcmp(self.qos_profile[i].reference, reference))
            return true;
    }

    return false;
}

static int parse_policy_conf(ogs_yaml_iter_t *parent)
{
    int rv;
    ogs_yaml_iter_t policy_array, policy_iter;

    ogs_assert(parent);

    rv = policy_conf_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_recurse(parent, &policy_array);
    do {
        const char *mnc = NULL, *mcc = NULL;
        ogs_app_policy_conf_t *policy_conf = NULL;
        ogs_supi_range_t supi_range;

        memset(&supi_range, 0, sizeof(ogs_supi_range_t));

        OGS_YAML_ARRAY_NEXT(&policy_array, &policy_iter);
        while (ogs_yaml_iter_next(&policy_iter)) {
            const char *policy_key = ogs_yaml_iter_key(&policy_iter);
            ogs_assert(policy_key);
            if (!strcmp(policy_key, "plmn_id")) {
                ogs_yaml_iter_t plmn_id_iter;

                ogs_yaml_iter_recurse(&policy_iter, &plmn_id_iter);
                while (ogs_yaml_iter_next(&plmn_id_iter)) {
                    const char *id_key = ogs_yaml_iter_key(&plmn_id_iter);
                    ogs_assert(id_key);
                    if (!strcmp(id_key, "mcc")) {
                        mcc = ogs_yaml_iter_value(&plmn_id_iter);
                    } else if (!strcmp(id_key, "mnc")) {
                        mnc = ogs_yaml_iter_value(&plmn_id_iter);
                    }
                }
            } else if (!strcmp(policy_key, "supi_range")) {
                rv = ogs_app_parse_supi_range_conf(&policy_iter, &supi_range);
                if (rv != OGS_OK) {
                    ogs_error("ogs_app_parse_supi_range_conf() failed");
                    return rv;
                }
            }
        }

        if (supi_range.num || (mcc && mnc)) {
            ogs_plmn_id_t plmn_id;
            if (mcc && mnc)
                ogs_plmn_id_build(&plmn_id, atoi(mcc), atoi(mnc), strlen(mnc));
            policy_conf = ogs_app_policy_conf_add(
                    supi_range.num ? &supi_range : NULL,
                    (mcc && mnc) ? &plmn_id : NULL);
            if (!policy_conf) {
                ogs_error("ogs_app_policy_conf_add() failed "
                        "[supi_range.num:%d] [MCC:%s, MNC:%s]",
                        supi_range.num, mcc, mnc);
                return OGS_ERROR;
            }
        } else {
            ogs_error("No SUPI Range[%d] OR PLMN-ID [MCC:%s, MNC:%s]",
                    supi_range.num, mcc, mnc);
            return OGS_ERROR;
        }

        OGS_YAML_ARRAY_RECURSE(&policy_array, &policy_iter);
        while (ogs_yaml_iter_next(&policy_iter)) {
            const char *policy_key = ogs_yaml_iter_key(&policy_iter);
            ogs_assert(policy_key);
            if (!strcmp(policy_key, OGS_SLICE_STRING)) {
                rv = parse_slice_conf(&policy_iter, policy_conf);
                if (rv != OGS_OK) {
                    ogs_error("parse_slice_conf() failed");
                    return rv;
                }
            }
        }

    } while (ogs_yaml_iter_type(&policy_array) == YAML_SEQUENCE_NODE);

    rv = policy_conf_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

static int parse_qos_profiles_conf(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t profile_array, profile_iter;

    ogs_assert(parent);

    ogs_yaml_iter_recurse(parent, &profile_array);
    do {
        const char *reference = NULL;
        const char *qos_index_string = NULL;
        char *end = NULL;
        long qos_index = 0;
        bool has_arp = false, has_precedence = false;
        long arp_priority = 0, arp_capability = 0, arp_vulnerability = 0, precedence = 0;
        bool has_pdb = false;
        long pdb = 0;
        const char *per = NULL;
        uint64_t gbr_dl = 0, gbr_ul = 0, mbr_dl = 0;

        OGS_YAML_ARRAY_NEXT(&profile_array, &profile_iter);
        while (ogs_yaml_iter_next(&profile_iter)) {
            const char *profile_key = ogs_yaml_iter_key(&profile_iter);
            ogs_assert(profile_key);

            if (!strcmp(profile_key, "reference")) {
                reference = ogs_yaml_iter_value(&profile_iter);
            } else if (!strcmp(profile_key, "qos_index")) {
                qos_index_string = ogs_yaml_iter_value(&profile_iter);
            } else if (!strcmp(profile_key, "precedence")) {
                precedence = strtol(ogs_yaml_iter_value(&profile_iter), NULL, 10);
                has_precedence = precedence > 0;
            } else if (!strcmp(profile_key, "packet_delay_budget")) {
                pdb = strtol(ogs_yaml_iter_value(&profile_iter), NULL, 10);
                has_pdb = pdb > 0;
            } else if (!strcmp(profile_key, "packet_error_rate")) {
                per = ogs_yaml_iter_value(&profile_iter);
            } else if (!strcmp(profile_key, "gbr_downlink")) {
                gbr_dl = strtoull(ogs_yaml_iter_value(&profile_iter), NULL, 10);
            } else if (!strcmp(profile_key, "mbr_downlink")) {
                mbr_dl = strtoull(ogs_yaml_iter_value(&profile_iter), NULL, 10);
            } else if (!strcmp(profile_key, "gbr_uplink")) {
                gbr_ul = strtoull(ogs_yaml_iter_value(&profile_iter), NULL, 10);
            } else if (!strcmp(profile_key, "arp")) {
                ogs_yaml_iter_t arp_iter;

                ogs_yaml_iter_recurse(&profile_iter, &arp_iter);
                while (ogs_yaml_iter_next(&arp_iter)) {
                    const char *arp_key = ogs_yaml_iter_key(&arp_iter);
                    const char *arp_value = ogs_yaml_iter_value(&arp_iter);

                    ogs_assert(arp_key);
                    if (!arp_value) continue;
                    if (!strcmp(arp_key, "priority_level")) {
                        arp_priority = strtol(arp_value, NULL, 10);
                        has_arp = true;
                    } else if (!strcmp(arp_key, "pre_emption_capability")) {
                        arp_capability = strtol(arp_value, NULL, 10);
                    } else if (!strcmp(arp_key, "pre_emption_vulnerability")) {
                        arp_vulnerability = strtol(arp_value, NULL, 10);
                    } else {
                        ogs_warn("unknown qos_profiles arp key `%s`", arp_key);
                    }
                }
            } else {
                ogs_warn("unknown qos_profiles key `%s`", profile_key);
            }
        }

        if (!reference || !reference[0]) {
            ogs_warn("Ignore qos_profiles entry without reference");
            goto next;
        }

        if (!qos_index_string || !qos_index_string[0]) {
            ogs_warn("Ignore qos_profiles[%s] without qos_index", reference);
            goto next;
        }

        qos_index = strtol(qos_index_string, &end, 10);
        if (*end || qos_index <= 0 || qos_index > UINT8_MAX) {
            ogs_warn("Ignore qos_profiles[%s] invalid qos_index [%s]",
                    reference, qos_index_string);
            goto next;
        }

        if (pcf_qos_profile_reference_exists(reference)) {
            ogs_warn("Ignore duplicate qos_profiles reference [%s]", reference);
            goto next;
        }

        if (self.num_of_qos_profile >= OGS_PCF_MAX_NUM_OF_QOS_PROFILE) {
            ogs_warn("Ignore qos_profiles[%s] beyond max [%d]",
                    reference, OGS_PCF_MAX_NUM_OF_QOS_PROFILE);
            goto next;
        }

        self.qos_profile[self.num_of_qos_profile].reference =
            ogs_strdup(reference);
        ogs_assert(self.qos_profile[self.num_of_qos_profile].reference);
        self.qos_profile[self.num_of_qos_profile].qos_index =
            (uint8_t)qos_index;
        self.qos_profile[self.num_of_qos_profile].alt.pdb_presence = has_pdb;
        self.qos_profile[self.num_of_qos_profile].alt.pdb = (uint32_t)pdb;
        /* the form of PacketErrRate of TS 29.571: one digit, "E-", one digit */
        if (per && strlen(per) == 4 && isdigit((unsigned char)per[0]) && per[1] == 'E' && per[2] == '-' && isdigit((unsigned char)per[3]))
            ogs_cpystrn(self.qos_profile[self.num_of_qos_profile].alt.per, per, OGS_QOS_ERROR_RATE_LEN);
        else if (per)
            ogs_warn("Ignore qos_profiles[%s] packet_error_rate [%s]: the form is one digit, E-, one digit", reference, per);
        self.qos_profile[self.num_of_qos_profile].alt.gbr.downlink = gbr_dl;
        self.qos_profile[self.num_of_qos_profile].alt.gbr.uplink = gbr_ul;
        self.qos_profile[self.num_of_qos_profile].mbr_downlink = mbr_dl;
        if (has_arp && has_precedence &&
                arp_priority >= 1 && arp_priority <= 15 &&
                (arp_capability == OGS_5GC_PRE_EMPTION_DISABLED || arp_capability == OGS_5GC_PRE_EMPTION_ENABLED) &&
                (arp_vulnerability == OGS_5GC_PRE_EMPTION_DISABLED || arp_vulnerability == OGS_5GC_PRE_EMPTION_ENABLED)) {
            ogs_pcc_rule_t *rule = &self.qos_profile[self.num_of_qos_profile].dynamic_rule;

            self.qos_profile[self.num_of_qos_profile].dynamic = true;
            rule->id = ogs_msprintf("dynamic-%s", reference);
            ogs_assert(rule->id);
            rule->qos.index = (uint8_t)qos_index;
            rule->qos.arp.priority_level = (uint8_t)arp_priority;
            rule->qos.arp.pre_emption_capability = (uint8_t)arp_capability;
            rule->qos.arp.pre_emption_vulnerability = (uint8_t)arp_vulnerability;
            rule->flow_status = 2; /* enabled (OGS_DIAM_RX_FLOW_STATUS_ENABLED) */
            rule->precedence = (uint32_t)precedence;
        } else if (has_arp || has_precedence) {
            ogs_warn("qos_profiles[%s]: arp (priority_level 1 to 15, pre_emption_capability and "
                    "pre_emption_vulnerability 1 or 2) and precedence have to be given together, no "
                    "dynamic PCC rule", reference);
        }
        self.num_of_qos_profile++;

next:
        ;
    } while (ogs_yaml_iter_type(&profile_array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

int pcf_context_parse_config(void)
{
    int rv;
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
    int idx = 0;

    document = ogs_app()->document;
    ogs_assert(document);

    rv = pcf_context_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if ((!strcmp(root_key, "pcf")) &&
            (idx++ == ogs_app()->config_section_id)) {
            ogs_yaml_iter_t pcf_iter;
            ogs_yaml_iter_recurse(&root_iter, &pcf_iter);
            while (ogs_yaml_iter_next(&pcf_iter)) {
                const char *pcf_key = ogs_yaml_iter_key(&pcf_iter);
                ogs_assert(pcf_key);
                if (!strcmp(pcf_key, "default")) {
                    /* handle config in sbi library */
                } else if (!strcmp(pcf_key, "sbi")) {
                    /* handle config in sbi library */
                } else if (!strcmp(pcf_key, "nrf")) {
                    /* handle config in sbi library */
                } else if (!strcmp(pcf_key, "scp")) {
                    /* handle config in sbi library */
                } else if (!strcmp(pcf_key, "service_name")) {
                    /* handle config in sbi library */
                } else if (!strcmp(pcf_key, "discovery")) {
                    /* handle config in sbi library */
                } else if (!strcmp(pcf_key, "metrics")) {
                    /* handle config in metrics library */
                } else if (!strcmp(pcf_key, "qos_profiles")) {
                    rv = parse_qos_profiles_conf(&pcf_iter);
                    if (rv != OGS_OK) {
                        ogs_error("parse_qos_profiles_conf() failed");
                        return rv;
                    }
                } else if (!strcmp(pcf_key, "mbs")) {
                    rv = pcf_mbs_parse_config(&pcf_iter);
                    if (rv != OGS_OK) {
                        ogs_error("pcf_mbs_parse_config() failed");
                        return rv;
                    }
                } else if (!strcmp(pcf_key, "iptv")) {
                    rv = pcf_iptv_parse_config(&pcf_iter);
                    if (rv != OGS_OK) {
                        ogs_error("pcf_iptv_parse_config() failed");
                        return rv;
                    }
                } else if (!strcmp(pcf_key, "bdt")) {
                    rv = pcf_bdt_parse_config(&pcf_iter);
                    if (rv != OGS_OK) {
                        ogs_error("pcf_bdt_parse_config() failed");
                        return rv;
                    }
                } else if (!strcmp(pcf_key, OGS_POLICY_STRING)) {
                    rv = parse_policy_conf(&pcf_iter);
                    if (rv != OGS_OK) {
                        ogs_error("parse_policy_conf() failed");
                        return rv;
                    }
                } else
                    ogs_warn("unknown key `%s`", pcf_key);
            }
        }
    }

    rv = pcf_context_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

pcf_ue_am_t *pcf_ue_am_add(char *supi)
{
    pcf_event_t e;
    pcf_ue_am_t *pcf_ue_am = NULL;

    ogs_assert(supi);

    ogs_pool_id_calloc(&pcf_ue_am_pool, &pcf_ue_am);
    ogs_assert(pcf_ue_am);

    /* SBI Type */
    pcf_ue_am->sbi.type = OGS_SBI_OBJ_UE_TYPE;

    /* SBI Features */
    OGS_SBI_FEATURES_SET(pcf_ue_am->am_policy_control_features,
            OGS_SBI_NPCF_AM_POLICY_CONTROL_UE_AMBR_AUTHORIZATION);

    pcf_ue_am->association_id = ogs_msprintf("%d",
            (int)ogs_pool_index(&pcf_ue_am_pool, pcf_ue_am));
    ogs_assert(pcf_ue_am->association_id);

    pcf_ue_am->supi = ogs_strdup(supi);
    ogs_assert(pcf_ue_am->supi);
    ogs_hash_set(self.supi_am_hash, pcf_ue_am->supi, strlen(pcf_ue_am->supi), pcf_ue_am);

    memset(&e, 0, sizeof(e));
    e.pcf_ue_am_id = pcf_ue_am->id;
    ogs_fsm_init(&pcf_ue_am->sm, pcf_am_state_initial, pcf_am_state_final, &e);

    ogs_list_add(&self.pcf_ue_am_list, pcf_ue_am);

    return pcf_ue_am;
}

void pcf_ue_am_remove(pcf_ue_am_t *pcf_ue_am)
{
    pcf_event_t e;

    ogs_assert(pcf_ue_am);

    ogs_list_remove(&self.pcf_ue_am_list, pcf_ue_am);

    memset(&e, 0, sizeof(e));
    e.pcf_ue_am_id = pcf_ue_am->id;
    ogs_fsm_fini(&pcf_ue_am->sm, &e);

    /* Free SBI object memory */
    if (ogs_list_count(&pcf_ue_am->sbi.xact_list))
        ogs_error("UE transaction [%d]",
                ogs_list_count(&pcf_ue_am->sbi.xact_list));
    ogs_sbi_object_free(&pcf_ue_am->sbi);

    OpenAPI_policy_association_request_free(pcf_ue_am->policy_association_request);
    if (pcf_ue_am->subscribed_ue_ambr)
        OpenAPI_ambr_free(pcf_ue_am->subscribed_ue_ambr);

    ogs_assert(pcf_ue_am->association_id);
    ogs_free(pcf_ue_am->association_id);

    ogs_assert(pcf_ue_am->supi);
    ogs_hash_unset_if_owner(self.supi_am_hash,
            pcf_ue_am->supi, strlen(pcf_ue_am->supi), pcf_ue_am);
    ogs_free(pcf_ue_am->supi);

    if (pcf_ue_am->notification_uri)
        ogs_free(pcf_ue_am->notification_uri);
    if (pcf_ue_am->namf.client)
        ogs_sbi_client_remove(pcf_ue_am->namf.client);

    if (pcf_ue_am->gpsi)
        ogs_free(pcf_ue_am->gpsi);
    if (pcf_ue_am->pei)
        ogs_free(pcf_ue_am->pei);

    ogs_pool_id_free(&pcf_ue_am_pool, pcf_ue_am);
}

void pcf_ue_am_remove_all(void)
{
    pcf_ue_am_t *pcf_ue_am = NULL, *next = NULL;;

    ogs_list_for_each_safe(&self.pcf_ue_am_list, next, pcf_ue_am)
        pcf_ue_am_remove(pcf_ue_am);
}

pcf_ue_am_t *pcf_ue_am_find_by_supi(char *supi)
{
    ogs_assert(supi);
    return (pcf_ue_am_t *)ogs_hash_get(self.supi_am_hash, supi, strlen(supi));
}

pcf_ue_am_t *pcf_ue_am_find_by_association_id(char *association_id)
{
    ogs_assert(association_id);
    return ogs_pool_find(&pcf_ue_am_pool, atoll(association_id));
}

pcf_ue_sm_t *pcf_ue_sm_add(char *supi)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL;

    ogs_assert(supi);

    ogs_pool_id_calloc(&pcf_ue_sm_pool, &pcf_ue_sm);
    ogs_assert(pcf_ue_sm);

    pcf_ue_sm->supi = ogs_strdup(supi);
    ogs_assert(pcf_ue_sm->supi);
    ogs_hash_set(self.supi_sm_hash, pcf_ue_sm->supi, strlen(pcf_ue_sm->supi), pcf_ue_sm);

    ogs_list_add(&self.pcf_ue_sm_list, pcf_ue_sm);

    return pcf_ue_sm;
}

void pcf_ue_sm_remove(pcf_ue_sm_t *pcf_ue_sm)
{
    ogs_assert(pcf_ue_sm);

    ogs_list_remove(&self.pcf_ue_sm_list, pcf_ue_sm);

    pcf_sess_remove_all(pcf_ue_sm);

    ogs_assert(pcf_ue_sm->supi);
    ogs_hash_unset_if_owner(self.supi_sm_hash,
            pcf_ue_sm->supi, strlen(pcf_ue_sm->supi), pcf_ue_sm);
    ogs_free(pcf_ue_sm->supi);

    if (pcf_ue_sm->gpsi)
        ogs_free(pcf_ue_sm->gpsi);

    ogs_pool_id_free(&pcf_ue_sm_pool, pcf_ue_sm);
}

void pcf_ue_sm_remove_all(void)
{
    pcf_ue_sm_t *pcf_ue_sm = NULL, *next = NULL;;

    ogs_list_for_each_safe(&self.pcf_ue_sm_list, next, pcf_ue_sm)
        pcf_ue_sm_remove(pcf_ue_sm);
}

pcf_ue_sm_t *pcf_ue_sm_find_by_supi(char *supi)
{
    ogs_assert(supi);
    return (pcf_ue_sm_t *)ogs_hash_get(self.supi_sm_hash, supi, strlen(supi));
}

pcf_ue_sm_t *pcf_ue_sm_find_by_association_id(char *association_id)
{
    ogs_assert(association_id);
    return ogs_pool_find(&pcf_ue_sm_pool, atoll(association_id));
}

pcf_sess_t *pcf_sess_add(pcf_ue_sm_t *pcf_ue_sm, uint8_t psi)
{
    pcf_event_t e;
    pcf_sess_t *sess = NULL;

    ogs_assert(pcf_ue_sm);
    ogs_assert(psi != OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);

    ogs_pool_id_calloc(&pcf_sess_pool, &sess);
    ogs_assert(sess);

    ogs_list_init(&sess->app_list);

    /* SBI Type */
    sess->sbi.type = OGS_SBI_OBJ_SESS_TYPE;

    /* SBI Features */
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_DN_AUTHORIZATION);
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_UMC);
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_SPONSORED_CONNECTIVITY);
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_QOS_MONITORING);
    if (pcf_iptv_is_enabled())
        OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
                OGS_SBI_NPCF_SMPOLICYCONTROL_WWC);
    /* the alternative QoS parameter sets of the AF (TS 29.514 V19.8.0 clause 4.2.2.32, TS 29.512 V19.7.0 clause 4.2.6.2.1) */
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_AUTHORIZATION_WITH_REQUIRED_QOS);
    /* PDU Set QoS parameters of the AF (TS 29.514 V19.8.0 clause 4.2.2.39, TS 29.512 V19.7.0 clause 4.2.6.6.2) */
    OGS_SBI_FEATURES_HI_SET(sess->smpolicycontrol_features_hi,
            OGS_SBI_NPCF_SMPOLICYCONTROL_PDU_SET_HANDLING);
    /* the (S)RTP multiplexed media identification and the dynamically changing traffic characteristics of the AF (TS 29.514 V19.8.0 clauses 4.2.2.47 and 4.2.2.48) */
    OGS_SBI_FEATURES_HI_SET(sess->smpolicycontrol_features_hi,
            OGS_SBI_NPCF_SMPOLICYCONTROL_MPX_MEDIA);
    OGS_SBI_FEATURES_HI_SET(sess->smpolicycontrol_features_hi,
            OGS_SBI_NPCF_SMPOLICYCONTROL_TRAFFIC_CHAR_CHANGE);

    OGS_SBI_FEATURES_SET(sess->management_features,
            OGS_SBI_NBSF_MANAGEMENT_BINDING_UPDATE);

    /* SponsoredConnectivity: the sponsor and the usage thresholds of the AF go to the SMF and the usage comes back (TS 29.514 V19.8.0 clauses 4.2.2.5 to 4.2.5.6) */
    OGS_SBI_FEATURES_SET(sess->policyauthorization_features,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_SPONSORED_CONNECTIVITY);
    OGS_SBI_FEATURES_SET(sess->policyauthorization_features,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_QOS_MONITORING);
    OGS_SBI_FEATURES_SET(sess->policyauthorization_features,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_IMS_SBI);
    OGS_SBI_FEATURES_SET(sess->policyauthorization_features,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_L4S);
    OGS_SBI_FEATURES_SET(sess->policyauthorization_features,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_AUTHORIZATION_WITH_REQUIRED_QOS);
    OGS_SBI_FEATURES_SET(sess->policyauthorization_features,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_PDU_SET_HANDLING);
    OGS_SBI_FEATURES_HI_SET(sess->policyauthorization_features_hi,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_MPX_MEDIA);
    OGS_SBI_FEATURES_HI_SET(sess->policyauthorization_features_hi,
            OGS_SBI_NPCF_POLICYAUTHORIZATION_TRAFFIC_CHAR_CHANGE);

    sess->sm_policy_id = ogs_msprintf("%d",
            (int)ogs_pool_index(&pcf_sess_pool, sess));
    ogs_assert(sess->sm_policy_id);

    sess->pcf_ue_sm_id = pcf_ue_sm->id;
    sess->psi = psi;

    sess->s_nssai.sst = 0;
    sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;

    memset(&e, 0, sizeof(e));
    e.sess_id = sess->id;
    ogs_fsm_init(&sess->sm, pcf_sm_state_initial, pcf_sm_state_final, &e);

    ogs_list_add(&pcf_ue_sm->sess_list, sess);

    return sess;
}

void pcf_sess_remove(pcf_sess_t *sess)
{
    pcf_event_t e;
    pcf_ue_sm_t *pcf_ue_sm = NULL;

    ogs_assert(sess);
    pcf_ue_sm = pcf_ue_sm_find_by_id(sess->pcf_ue_sm_id);
    ogs_assert(pcf_ue_sm);

    pcf_iptv_stop(sess);

    ogs_list_remove(&pcf_ue_sm->sess_list, sess);

    memset(&e, 0, sizeof(e));
    e.sess_id = sess->id;
    ogs_fsm_fini(&sess->sm, &e);

    /* Free SBI object memory */
    if (ogs_list_count(&sess->sbi.xact_list))
        ogs_error("Session transaction [%d]",
                ogs_list_count(&sess->sbi.xact_list));
    ogs_sbi_object_free(&sess->sbi);

    pcf_app_remove_all(sess);

    ogs_assert(sess->sm_policy_id);
    ogs_free(sess->sm_policy_id);

    PCF_BINDING_CLEAR(sess);
    if (sess->binding.client)
        ogs_sbi_client_remove(sess->binding.client);

    if (sess->dnn)
        ogs_free(sess->dnn);
    if (sess->full_dnn)
        ogs_free(sess->full_dnn);

    if (sess->notification_uri)
        ogs_free(sess->notification_uri);
    if (sess->nsmf.client)
        ogs_sbi_client_remove(sess->nsmf.client);

    clear_ipv4addr(sess);
    clear_ipv6prefix(sess);

    OpenAPI_clear_and_free_string_list(sess->ipv4_frame_route_list);
    OpenAPI_clear_and_free_string_list(sess->ipv6_frame_route_list);
    OpenAPI_clear_and_free_string_list(sess->internal_group_ids);

    if (sess->subscribed_sess_ambr)
        OpenAPI_ambr_free(sess->subscribed_sess_ambr);
    if (sess->subscribed_default_qos)
        OpenAPI_subscribed_default_qos_free(sess->subscribed_default_qos);

    ogs_pool_id_free(&pcf_sess_pool, sess);
}

void pcf_sess_remove_all(pcf_ue_sm_t *pcf_ue_sm)
{
    pcf_sess_t *sess = NULL, *next_sess = NULL;

    ogs_assert(pcf_ue_sm);

    ogs_list_for_each_safe(&pcf_ue_sm->sess_list, next_sess, sess)
        pcf_sess_remove(sess);
}

static void clear_ipv4addr(pcf_sess_t *sess)
{
    ogs_assert(sess);

    if (sess->ipv4addr_string) {
        ogs_hash_set(self.ipv4addr_hash,
                &sess->ipv4addr, sizeof(sess->ipv4addr), NULL);
        ogs_free(sess->ipv4addr_string);
    }
}

static void clear_ipv6prefix(pcf_sess_t *sess)
{
    ogs_assert(sess);

    if (sess->ipv6prefix_string) {
        ogs_hash_set(self.ipv6prefix_hash,
                &sess->ipv6prefix, ipv6prefix_key_len(sess->ipv6prefix.len), NULL);
        ogs_free(sess->ipv6prefix_string);
    }
}

bool pcf_sess_set_ipv4addr(pcf_sess_t *sess, char *ipv4addr_string)
{
    int rv;

    ogs_assert(sess);
    ogs_assert(ipv4addr_string);

    clear_ipv4addr(sess);

    rv = ogs_ipv4_from_string(&sess->ipv4addr, ipv4addr_string);
    if (rv != OGS_OK) {
        ogs_error("ogs_ipv4_from_string() failed");
        return false;
    }

    sess->ipv4addr_string = ogs_strdup(ipv4addr_string);
    if (!sess->ipv4addr_string) {
        ogs_error("ogs_strdup() failed");
        return false;
    }

    ogs_hash_set(self.ipv4addr_hash,
            &sess->ipv4addr, sizeof(sess->ipv4addr), sess);

    return true;
}

bool pcf_sess_set_ipv6prefix(pcf_sess_t *sess, char *ipv6prefix_string)
{
    int rv;

    ogs_assert(sess);
    ogs_assert(ipv6prefix_string);

    clear_ipv6prefix(sess);

    rv = ogs_ipv6prefix_from_string(
            sess->ipv6prefix.addr6, &sess->ipv6prefix.len, ipv6prefix_string);
    if (rv != OGS_OK) {
        ogs_error("ogs_ipv6prefix_from_string() failed");
        return false;
    }

    /* TS 29.512 V19.7.0 table 5.6.2.3-1: ipv6AddressPrefix is the prefix of the UE, of any length */
    if (sess->ipv6prefix.len < 1 || sess->ipv6prefix.len > OGS_IPV6_128_PREFIX_LEN) {
        ogs_error("Unsupported IPv6 prefix length [%d] in [%s]",
                sess->ipv6prefix.len, ipv6prefix_string);
        return false;
    }
    ipv6prefix_mask(sess->ipv6prefix.addr6, sess->ipv6prefix.len);

    sess->ipv6prefix_string = ogs_strdup(ipv6prefix_string);
    if (!sess->ipv6prefix_string) {
        ogs_error("ogs_strdup() failed");
        return false;
    }

    ogs_hash_set(self.ipv6prefix_hash,
            &sess->ipv6prefix, ipv6prefix_key_len(sess->ipv6prefix.len), sess);

    return true;
}

pcf_sess_t *pcf_sess_find(uint32_t index)
{
    return ogs_pool_find(&pcf_sess_pool, index);
}

pcf_sess_t *pcf_sess_find_by_sm_policy_id(char *sm_policy_id)
{
    ogs_assert(sm_policy_id);
    return pcf_sess_find(atoll(sm_policy_id));
}

pcf_sess_t *pcf_sess_find_by_psi(pcf_ue_sm_t *pcf_ue_sm, uint8_t psi)
{
    pcf_sess_t *sess = NULL;

    ogs_assert(pcf_ue_sm);

    ogs_list_for_each(&pcf_ue_sm->sess_list, sess)
        if (psi == sess->psi) return sess;

    return NULL;
}

pcf_sess_t *pcf_sess_find_by_ipv4addr(char *ipv4addr_string)
{
    uint32_t ipv4addr;
    int rv;

    ogs_assert(ipv4addr_string);

    rv = ogs_ipv4_from_string(&ipv4addr, ipv4addr_string);
    if (rv != OGS_OK) {
        ogs_error("ogs_ipv4_from_string() failed");
        return NULL;
    }

    return ogs_hash_get(self.ipv4addr_hash, &ipv4addr, sizeof(ipv4addr));
}

int pcf_sessions_number_by_snssai_and_dnn(
        pcf_ue_sm_t *pcf_ue_sm, ogs_s_nssai_t *s_nssai, char *dnn)
{
    int number_of_sessions = 0;
    pcf_sess_t *sess = NULL;

    ogs_assert(s_nssai);
    ogs_assert(dnn);

    ogs_list_for_each(&pcf_ue_sm->sess_list, sess)
        if (sess->s_nssai.sst == s_nssai->sst &&
            sess->dnn && ogs_strcasecmp(sess->dnn, dnn) == 0)
            number_of_sessions++;

    return number_of_sessions;
}

/* the session whose prefix is the longest one that contains the address (or the prefix) */
static pcf_sess_t *find_by_ipv6_longest_prefix(
        const uint8_t *addr6, uint8_t max_len)
{
    struct {
        uint8_t len;
        uint8_t addr6[OGS_IPV6_LEN];
    } key;
    pcf_sess_t *sess = NULL;
    int len;

    for (len = max_len; len >= 1; len--) {
        memset(&key, 0, sizeof(key));
        key.len = len;
        memcpy(key.addr6, addr6, OGS_IPV6_LEN);
        ipv6prefix_mask(key.addr6, len);

        sess = ogs_hash_get(self.ipv6prefix_hash, &key, ipv6prefix_key_len(len));
        if (sess)
            return sess;
    }
    return NULL;
}

pcf_sess_t *pcf_sess_find_by_ipv6addr(char *ipv6addr_string)
{
    int rv;
    ogs_sockaddr_t tmp;

    ogs_assert(ipv6addr_string);

    rv = ogs_inet_pton(AF_INET6, ipv6addr_string, &tmp);
    if (rv != OGS_OK) {
        ogs_error("ogs_inet_pton() failed");
        return NULL;
    }

    return find_by_ipv6_longest_prefix(
            tmp.sin6.sin6_addr.s6_addr, OGS_IPV6_128_PREFIX_LEN);
}

pcf_sess_t *pcf_sess_find_by_ipv6prefix(char *ipv6prefix_string)
{
    int rv;
    uint8_t addr6[OGS_IPV6_LEN];
    uint8_t len = 0;

    ogs_assert(ipv6prefix_string);

    rv = ogs_ipv6prefix_from_string(addr6, &len, ipv6prefix_string);
    if (rv != OGS_OK) {
        ogs_error("ogs_ipv6prefix_from_string() failed");
        return NULL;
    }
    if (len < 1 || len > OGS_IPV6_128_PREFIX_LEN) {
        ogs_error("Unsupported IPv6 prefix length [%d] in [%s]",
                len, ipv6prefix_string);
        return NULL;
    }

    return find_by_ipv6_longest_prefix(addr6, len);
}

pcf_ue_am_t *pcf_ue_am_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&pcf_ue_am_pool, id);
}

pcf_ue_sm_t *pcf_ue_sm_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&pcf_ue_sm_pool, id);
}

pcf_sess_t *pcf_sess_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&pcf_sess_pool, id);
}

/*
 * The AF client of an application session is the session's own (the notification URI carries an ephemeral port), so the last
 * session frees it. A client with a request in flight (the termination notice that precedes the removal of the SM policy) is
 * freed once idle: it must not be freed under its own request.
 */
typedef struct naf_client_s {
    ogs_lnode_t lnode;
    ogs_sbi_client_t *client;
} naf_client_t;

static OGS_LIST(naf_client_list);

static void naf_client_reap(void)
{
    naf_client_t *n = NULL, *next = NULL;

    ogs_list_for_each_safe(&naf_client_list, next, n) {
        if (!ogs_list_empty(&n->client->connection_list))
            continue;
        ogs_list_remove(&naf_client_list, n);
        ogs_sbi_client_remove(n->client);
        ogs_free(n);
    }
}

static void naf_client_reap_all(void)
{
    naf_client_t *n = NULL, *next = NULL;

    ogs_list_for_each_safe(&naf_client_list, next, n) {
        ogs_list_remove(&naf_client_list, n);
        ogs_sbi_client_remove(n->client);
        ogs_free(n);
    }
}

static void naf_client_release(ogs_sbi_client_t *client)
{
    naf_client_t *n = NULL;

    ogs_assert(client);

    if (OGS_OBJECT_IS_REF(client) || ogs_list_empty(&client->connection_list)) {
        ogs_sbi_client_remove(client);
        return;
    }

    n = ogs_calloc(1, sizeof(*n));
    ogs_assert(n);
    n->client = client;
    ogs_list_add(&naf_client_list, n);
}

pcf_app_t *pcf_app_add(pcf_sess_t *sess)
{
    pcf_app_t *app = NULL;

    ogs_assert(sess);

    naf_client_reap();

    ogs_pool_alloc(&pcf_app_pool, &app);
    ogs_assert(app);
    memset(app, 0, sizeof *app);

    app->app_session_id = ogs_msprintf("%d",
            (int)ogs_pool_index(&pcf_app_pool, app));
    ogs_assert(app->app_session_id);

    app->sess = sess;

    ogs_list_add(&sess->app_list, app);

    return app;
}

int pcf_app_remove(pcf_app_t *app)
{
    int i;

    ogs_assert(app);

    /* no session: the SM policy was deleted while the notification of this application session was on its way */
    if (app->sess)
        ogs_list_remove(&app->sess->app_list, app);

    for (i = 0; i < app->num_of_pcc_rule; i++) {
        OGS_PCC_RULE_FREE(&app->pcc_rule[i]);
    }

    if (app->context)
        cJSON_Delete(app->context);
    {
        int i;

        for (i = 0; i < app->num_of_outcome; i++)
            if (app->outcome[i].rule_id) ogs_free(app->outcome[i].rule_id);
        app->num_of_outcome = 0;
    }
    if (app->qm_id) ogs_free(app->qm_id);
    if (app->um_id) ogs_free(app->um_id);
    if (app->chg_id) ogs_free(app->chg_id);
    if (app->um_sig) ogs_free(app->um_sig);
    if (app->delete_content) ogs_free(app->delete_content);
    if (app->ev_notif_uri)
        ogs_free(app->ev_notif_uri);
    if (app->ev_client)
        naf_client_release(app->ev_client);
    if (app->notif_uri)
        ogs_free(app->notif_uri);
    if (app->naf.client)
        naf_client_release(app->naf.client);

    naf_client_reap();

    ogs_assert(app->app_session_id);
    ogs_free(app->app_session_id);

    ogs_pool_free(&pcf_app_pool, app);

    return OGS_OK;
}

void pcf_app_remove_all(pcf_sess_t *sess)
{
    pcf_app_t *app = NULL, *next_app = NULL;

    ogs_assert(sess);
    ogs_list_for_each_safe(&sess->app_list, next_app, app) {
        /* the callback of the notification to the SMF still holds the application session and frees it */
        if (app->delete_notify_pending) {
            ogs_list_remove(&sess->app_list, app);
            app->sess = NULL;
            continue;
        }
        /* a deletion that waits for the usage of the SMF is answered when the SMF is gone: without usage */
        if (app->delete_pending)
            pcf_npcf_policyauthorization_delete_complete(app, NULL);
        else
            pcf_app_remove(app);
    }
}

pcf_app_t *pcf_app_find(uint32_t index)
{
    return ogs_pool_find(&pcf_app_pool, index);
}

pcf_app_t *pcf_app_find_by_app_session_id(char *app_session_id)
{
    ogs_assert(app_session_id);
    return pcf_app_find(atoll(app_session_id));
}

int pcf_instance_get_load(void)
{
    return (((ogs_pool_size(&pcf_ue_sm_pool) -
            ogs_pool_avail(&pcf_ue_sm_pool)) * 100) /
            ogs_pool_size(&pcf_ue_sm_pool));
}

int pcf_get_session_data(const char *supi,
                         const ogs_plmn_id_t *plmn_id,
                         const ogs_s_nssai_t *s_nssai,
                         const char *dnn,
                         ogs_session_data_t *session_data,
                         int flags)
{
    int rv = OGS_OK;
    ogs_app_policy_conf_t *policy_conf = NULL;

    /* Validate input parameters */
    ogs_assert(supi);
    ogs_assert(s_nssai);
    ogs_assert(dnn);
    ogs_assert(session_data);

    /* Initialize the session data structure */
    memset(session_data, 0, sizeof(*session_data));

    /* Attempt to locate a policy configuration */
    policy_conf = ogs_app_policy_conf_find(supi, plmn_id);
    if (policy_conf) {
        rv = ogs_app_config_session_data(
                supi, plmn_id, s_nssai, dnn, session_data);
        if (rv != OGS_OK) {
            if (!(flags & PCF_SESSION_DATA_FLAG_NO_ERROR_LOG))
                ogs_error("ogs_app_config_session_data() failed - "
                        "MCC[%d] MNC[%d] SST[%d] SD[0x%x] DNN[%s]",
                        ogs_plmn_id_mcc(plmn_id), ogs_plmn_id_mnc(plmn_id),
                        s_nssai->sst, s_nssai->sd.v, dnn);
        }
    } else {
        rv = ogs_dbi_session_data(supi, s_nssai, dnn, session_data);
        if (rv != OGS_OK) {
            if (!(flags & PCF_SESSION_DATA_FLAG_NO_ERROR_LOG))
                ogs_error("ogs_dbi_session_data() failed - "
                        "SUPI[%s] SST[%d] SD[0x%x] DNN[%s]",
                        supi, s_nssai->sst, s_nssai->sd.v, dnn);
        }
    }

    return rv;
}
