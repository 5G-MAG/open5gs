/*
 * Copyright (C) 2019-2023 by Sukchan Lee <acetcom@gmail.com>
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

#include "context.h"
#include "tsn-tl.h"
#include "nw-tt.h"
#include "smf-set.h"
#include "pim.h"
#include "path-management.h"
#include "mbs-charging.h"
#include "mbs-n19mb.h"
#include "ip-multicast.h"
#include "pfcp-path.h"
#include "qos-monitoring.h"
#include "multicastrouter/multicastrouter.h"

static upf_context_t self;

int __upf_log_domain;

static OGS_POOL(upf_sess_pool, upf_sess_t);
static OGS_POOL(upf_n4_seid_pool, ogs_pool_id_t);

static OGS_POOL(upf_mbs_sess_pool, upf_mbs_sess_t);

static int context_initialized = 0;

static void upf_mbs_sess_remove_all(void);
static unsigned long long _ull_from_string(const char *str, unsigned long long min_value, unsigned long long max_value,
                                           char **error_string);
static uint16_t _uint16_from_string(const char *str, uint16_t min_value, uint16_t max_value, char **error_string);
static bool _take_interface_name(char name[IFNAMSIZ], const char *value, const char *key);

void upf_context_init(void)
{
    ogs_assert(context_initialized == 0);

    /* Initialize UPF context */
    memset(&self, 0, sizeof(upf_context_t));
    self.qer_averaging_window = 2000;
    self.n3mb_ttl = UPF_N3MB_DEFAULT_TTL;

    ogs_log_install_domain(&__upf_log_domain, "upf", ogs_core()->log.level);

    /* Setup UP Function Features */
    ogs_pfcp_self()->up_function_features.ftup = 1;
    ogs_pfcp_self()->up_function_features.empu = 1;
    ogs_pfcp_self()->up_function_features.mnop = 1;
    ogs_pfcp_self()->up_function_features.vtime = 1;
    ogs_pfcp_self()->up_function_features.frrt = 1;
    /* per QoS flow per UE QoS monitoring for packet delay (TS 29.244 V19.6.0 clause 5.24.4.1), octet 9 of the features */
    ogs_pfcp_self()->up_function_features.qfqm = 1;
    /* ECN marking for L4S (TS 29.244 V19.6.0 clause 5.38.1), octet 12 of the features */
    ogs_pfcp_self()->up_function_features.eml4s = 1;
    /* PDU Set marking (TS 29.244 V19.6.0 clause 5.38.3), octet 13 of the features */
    ogs_pfcp_self()->up_function_features.pdusm = 1;
    /* TS 29.244 V19.6.0 clause 5.38.6: traffic identification and differentiated QoS for multiplexed media flows */
    ogs_pfcp_self()->up_function_features.muxmf = 1;
    /* MBS charging (TS 29.244 cl. 5.34.2.5: "The MB-UPF shall set the MBSCH feature flag in the UP Function Features IE ... if it supports MBS charging"),
     * octet 14 bit 1: the IE is sent up to that octet */
    ogs_pfcp_self()->up_function_features.mbsch = 1;
    /* The UPF sends the MBS data it receives over N19mb to the PDU sessions that are associated with the MBS session.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 8.2.25. */
    ogs_pfcp_self()->up_function_features.mbsn4 = 1;
    /* The UPF supports IPTV: it ends the IGMP and MLD messages of the UE and replicates the IP multicast traffic of N6.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25. */
    ogs_pfcp_self()->up_function_features.iptv = 1;
    /* The UPF forwards the traffic of a 5G VN group by its internal interface, locally between the PDU sessions of the group.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.23.1. */
    ogs_pfcp_self()->up_function_features.gcom = 1;
    /* The CP function stops and resumes the usage measurement of the URRs with ASPOC with the SUMPC and RUMUC flags.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.30. */
    ogs_pfcp_self()->up_function_features.nspoc = 1;
    /* The UPF activates and deactivates pre-defined PDRs on request of the SMF (octet 7).
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.19. */
    ogs_pfcp_self()->up_function_features.adpdp = 1;
    ogs_pfcp_self()->up_function_features_len = 10;

    ogs_list_init(&self.sess_list);
    ogs_pool_init(&upf_sess_pool, ogs_app()->pool.sess);
    /* the MBS sessions take their UP F-SEID from the same pool */
    ogs_pool_init(&upf_n4_seid_pool, (ogs_app()->pool.sess + ogs_global_conf()->max.mbs.mbs_sessions));
    ogs_pool_random_id_generate(&upf_n4_seid_pool);

    ogs_pool_init(&upf_mbs_sess_pool, ogs_global_conf()->max.mbs.mbs_sessions);
    ogs_list_init(&self.upf_mbs_sess_list);

    self.upf_n4_seid_hash = ogs_hash_make();
    ogs_assert(self.upf_n4_seid_hash);
    self.smf_n4_f_seid_hash = ogs_hash_make();
    ogs_assert(self.smf_n4_f_seid_hash);
    self.ipv4_hash = ogs_hash_make();
    ogs_assert(self.ipv4_hash);
    self.ipv6_hash = ogs_hash_make();
    ogs_assert(self.ipv6_hash);
    self.mbs_ipv4_hash = ogs_hash_make();
    ogs_assert(self.mbs_ipv4_hash);
    self.mbs_ipv6_hash = ogs_hash_make();
    ogs_assert(self.mbs_ipv6_hash);

    memset(self.mbs_multicastrouter_input_interface, 0, sizeof self.mbs_multicastrouter_input_interface);
    memset(self.mbs_multicastrouter_output_interface, 0, sizeof self.mbs_multicastrouter_output_interface);
    self.mbs_multicastrouter_activate = false;

    upf_ipmc_init();

    context_initialized = 1;
}

static void free_upf_route_trie_node(struct upf_route_trie_node *node)
{
    if (!node)
        return;
    free_upf_route_trie_node(node->left);
    free_upf_route_trie_node(node->right);
    ogs_free(node);
}

void upf_context_final(void)
{
    ogs_assert(context_initialized == 1);

    upf_gtpu_path_final();
    upf_sess_remove_all();
    upf_ipmc_final();
    upf_tsn_final();
    upf_nwtt_final();
    upf_pim_final();
    upf_n19mb_final();
    upf_mbs_sess_remove_all();

    ogs_assert(self.upf_n4_seid_hash);
    ogs_hash_destroy(self.upf_n4_seid_hash);
    ogs_assert(self.smf_n4_f_seid_hash);
    ogs_hash_destroy(self.smf_n4_f_seid_hash);
    ogs_assert(self.ipv4_hash);
    ogs_hash_destroy(self.ipv4_hash);
    ogs_assert(self.ipv6_hash);
    ogs_hash_destroy(self.ipv6_hash);
    ogs_assert(self.mbs_ipv4_hash);
    ogs_hash_destroy(self.mbs_ipv4_hash);
    ogs_assert(self.mbs_ipv6_hash);
    ogs_hash_destroy(self.mbs_ipv6_hash);

    free_upf_route_trie_node(self.ipv4_framed_routes);
    free_upf_route_trie_node(self.ipv6_framed_routes);

    ogs_pool_final(&upf_sess_pool);
    ogs_pool_final(&upf_n4_seid_pool);

    ogs_pool_final(&upf_mbs_sess_pool);

    // MBS UDP Tunnel configuration
    ogs_freeaddrinfo(self.mbs_udp_tun_base_addr);
    if (self.mbs_udp_tun_ports_free) ogs_free(self.mbs_udp_tun_ports_free);
    if (self.mbs_udp_tun_ports) ogs_free(self.mbs_udp_tun_ports);

    context_initialized = 0;
}

upf_context_t *upf_self(void)
{
    return &self;
}

static int upf_context_prepare(void)
{
    return OGS_OK;
}

static int upf_context_validation(void)
{
    if (ogs_list_first(&ogs_gtp_self()->gtpu_list) == NULL) {
        ogs_error("No upf.gtpu.address in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    if (ogs_list_first(&ogs_pfcp_self()->subnet_list) == NULL) {
        ogs_error("No upf.session.subnet: in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    /*
     * The S-NSSAI list of an MbUpfInfo has at least one entry; the profile builder lists the DNNs of each S-NSSAI.
     * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.94 and 6.1.6.2.14.
     */
    if (ogs_sbi_self()->nf_instance) {
        ogs_sbi_nf_info_t *nf_info = NULL;
        int i;

        ogs_list_for_each(&ogs_sbi_self()->nf_instance->nf_info_list, nf_info) {
            if (nf_info->nf_type != OpenAPI_nf_type_MB_UPF)
                continue;
            if (nf_info->mb_upf.served.num_of_slice == 0) {
                ogs_error("No upf.mbs.info.s_nssai in '%s'", ogs_app()->file);
                return OGS_ERROR;
            }
            for (i = 0; i < nf_info->mb_upf.served.num_of_slice; i++) {
                if (nf_info->mb_upf.served.slice[i].num_of_dnn == 0) {
                    ogs_error("No DNN for upf.mbs.info.s_nssai [SST:%d] in '%s'",
                            nf_info->mb_upf.served.slice[i].s_nssai.sst, ogs_app()->file);
                    return OGS_ERROR;
                }
            }
        }
    }
    /* TS 29.281 cl. 7.2.1: an Echo Request is not sent "more often than every 60 s on each path"; cl. 12.2: T3-RESPONSE has
     * no value in the specification, and cl. 12.3 gives 5 as the recommended N3-REQUESTS */
    if (self.mbs_path_echo_interval) {
        if (self.mbs_path_echo_interval < 60) {
            ogs_error("upf.mbs.gtpu_path.echo_interval is %u: not less than 60 s (TS 29.281 7.2.1) in '%s'",
                    self.mbs_path_echo_interval, ogs_app()->file);
            return OGS_ERROR;
        }
        if (self.mbs_path_t3_response == 0) {
            ogs_error("No upf.mbs.gtpu_path.t3_response in '%s' (TS 29.281 gives no value)", ogs_app()->file);
            return OGS_ERROR;
        }
        if (self.mbs_path_n3_requests == 0)
            self.mbs_path_n3_requests = 5;
    } else if (self.mbs_path_t3_response || self.mbs_path_n3_requests) {
        ogs_error("upf.mbs.gtpu_path.t3_response and n3_requests without echo_interval in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    return OGS_OK;
}

/*
 * One entry of upf.mbs.info: the MbUpfInfo of an MB-UPF. The keys are those of smf.info (s_nssai with dnn, tai) and
 * mb_smf_serving_area. The entry is kept as an nf_info of type MB_UPF of the NF instance of this UPF; the NF instance of
 * the MB-UPF takes it over (see upf_sbi_build_nf_instances()).
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.94.
 */
static int parse_mb_upf_info(ogs_yaml_iter_t *info_iter)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    ogs_sbi_mb_upf_info_t *mb_upf = NULL;
    ogs_sbi_smf_info_t *served = NULL;

    nf_info = ogs_sbi_nf_info_add(&ogs_sbi_self()->nf_instance->nf_info_list, OpenAPI_nf_type_MB_UPF);
    if (!nf_info) {
        ogs_error("Too many upf.mbs.info entries in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    mb_upf = &nf_info->mb_upf;
    served = &mb_upf->served;

    while (ogs_yaml_iter_next(info_iter)) {
        const char *info_key = ogs_yaml_iter_key(info_iter);

        ogs_assert(info_key);
        if (!strcmp(info_key, "s_nssai")) {
            ogs_yaml_iter_t s_nssai_array, s_nssai_iter;

            ogs_yaml_iter_recurse(info_iter, &s_nssai_array);
            do {
                const char *sst = NULL, *sd = NULL, *dnn[OGS_MAX_NUM_OF_DNN];
                int i, num_of_dnn = 0;

                OGS_YAML_ARRAY_NEXT(&s_nssai_array, &s_nssai_iter);
                while (ogs_yaml_iter_next(&s_nssai_iter)) {
                    const char *key = ogs_yaml_iter_key(&s_nssai_iter);

                    ogs_assert(key);
                    if (!strcmp(key, "sst")) {
                        sst = ogs_yaml_iter_value(&s_nssai_iter);
                    } else if (!strcmp(key, "sd")) {
                        sd = ogs_yaml_iter_value(&s_nssai_iter);
                    } else if (!strcmp(key, "dnn")) {
                        ogs_yaml_iter_t dnn_array;

                        ogs_yaml_iter_recurse(&s_nssai_iter, &dnn_array);
                        do {
                            const char *v = NULL;

                            if (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&dnn_array))
                                break;
                            v = ogs_yaml_iter_value(&dnn_array);
                            if (v && num_of_dnn < OGS_MAX_NUM_OF_DNN)
                                dnn[num_of_dnn++] = v;
                        } while (ogs_yaml_iter_type(&dnn_array) == YAML_SEQUENCE_NODE);
                    } else
                        ogs_warn("unknown key `%s` in upf/mbs/info/s_nssai", key);
                }

                if (!sst || served->num_of_slice >= OGS_MAX_NUM_OF_SLICE)
                    continue;
                served->slice[served->num_of_slice].s_nssai.sst = atoi(sst);
                if (sd)
                    served->slice[served->num_of_slice].s_nssai.sd = ogs_uint24_from_string_hexadecimal((char *)sd);
                else
                    served->slice[served->num_of_slice].s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
                for (i = 0; i < num_of_dnn; i++)
                    served->slice[served->num_of_slice].dnn[i] = ogs_strdup(dnn[i]);
                served->slice[served->num_of_slice].num_of_dnn = num_of_dnn;
                served->num_of_slice++;
            } while (ogs_yaml_iter_type(&s_nssai_array) == YAML_SEQUENCE_NODE);

        } else if (!strcmp(info_key, "mb_smf_serving_area")) {
            ogs_yaml_iter_t area_array;

            ogs_yaml_iter_recurse(info_iter, &area_array);
            do {
                const char *v = NULL;

                if (ogs_yaml_iter_type(&area_array) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&area_array))
                    break;
                v = ogs_yaml_iter_value(&area_array);
                if (!v)
                    continue;
                if (mb_upf->num_of_mb_smf_serving_area >= OGS_SBI_MAX_NUM_OF_MB_SMF_SERVING_AREA) {
                    ogs_error("More than %d upf.mbs.info.mb_smf_serving_area in '%s'",
                            OGS_SBI_MAX_NUM_OF_MB_SMF_SERVING_AREA, ogs_app()->file);
                    return OGS_ERROR;
                }
                mb_upf->mb_smf_serving_area[mb_upf->num_of_mb_smf_serving_area++] = ogs_strdup(v);
            } while (ogs_yaml_iter_type(&area_array) == YAML_SEQUENCE_NODE);

        } else if (!strcmp(info_key, "tai")) {
            ogs_yaml_iter_t tai_array, tai_iter;

            ogs_yaml_iter_recurse(info_iter, &tai_array);
            do {
                const char *mcc = NULL, *mnc = NULL;
                int i, num_of_tac = 0;
                ogs_uint24_t start[OGS_MAX_NUM_OF_TAI], end[OGS_MAX_NUM_OF_TAI];

                OGS_YAML_ARRAY_NEXT(&tai_array, &tai_iter);
                while (ogs_yaml_iter_next(&tai_iter)) {
                    const char *key = ogs_yaml_iter_key(&tai_iter);

                    ogs_assert(key);
                    if (!strcmp(key, "plmn_id")) {
                        ogs_yaml_iter_t plmn_id_iter;

                        ogs_yaml_iter_recurse(&tai_iter, &plmn_id_iter);
                        while (ogs_yaml_iter_next(&plmn_id_iter)) {
                            const char *plmn_id_key = ogs_yaml_iter_key(&plmn_id_iter);

                            ogs_assert(plmn_id_key);
                            if (!strcmp(plmn_id_key, "mcc"))
                                mcc = ogs_yaml_iter_value(&plmn_id_iter);
                            else if (!strcmp(plmn_id_key, "mnc"))
                                mnc = ogs_yaml_iter_value(&plmn_id_iter);
                        }
                    } else if (!strcmp(key, "tac")) {
                        ogs_yaml_iter_t tac_array;

                        ogs_yaml_iter_recurse(&tai_iter, &tac_array);
                        do {
                            char *v = NULL, *low = NULL, *high = NULL;

                            if (ogs_yaml_iter_type(&tac_array) == YAML_SEQUENCE_NODE && !ogs_yaml_iter_next(&tac_array))
                                break;
                            v = (char *)ogs_yaml_iter_value(&tac_array);
                            if (!v || num_of_tac >= OGS_MAX_NUM_OF_TAI)
                                continue;
                            /* a TAC, or a range LOW-HIGH of TACs */
                            low = strsep(&v, "-");
                            high = v;
                            if (!low || !*low)
                                continue;
                            start[num_of_tac].v = atoi(low);
                            end[num_of_tac].v = (high && *high) ? atoi(high) : start[num_of_tac].v;
                            if (end[num_of_tac].v < start[num_of_tac].v)
                                ogs_error("Invalid TAI range: LOW:%s,HIGH:%s", low, high);
                            else
                                num_of_tac++;
                        } while (ogs_yaml_iter_type(&tac_array) == YAML_SEQUENCE_NODE);
                    } else
                        ogs_warn("unknown key `%s` in upf/mbs/info/tai", key);
                }

                if (!mcc || !mnc || !num_of_tac) {
                    ogs_warn("Ignore tai : mcc(%p), mnc(%p), num_of_tac(%d)", mcc, mnc, num_of_tac);
                    continue;
                }
                for (i = 0; i < num_of_tac; i++) {
                    if (start[i].v == end[i].v) {
                        if (served->num_of_nr_tai >= OGS_MAX_NUM_OF_TAI)
                            continue;
                        ogs_plmn_id_build(&served->nr_tai[served->num_of_nr_tai].plmn_id, atoi(mcc), atoi(mnc),
                                strlen(mnc));
                        served->nr_tai[served->num_of_nr_tai].tac.v = start[i].v;
                        served->num_of_nr_tai++;
                    } else {
                        /* the ranges of one PLMN are the entry of nr_tai_range of that PLMN */
                        ogs_sbi_smf_info_t *ranges = served;
                        int r = ranges->num_of_nr_tai_range;

                        if (r == 0 || ranges->nr_tai_range[r - 1].num_of_tac_range >= OGS_MAX_NUM_OF_TAI ||
                                ogs_plmn_id_mcc(&ranges->nr_tai_range[r - 1].plmn_id) != atoi(mcc)) {
                            if (r >= OGS_MAX_NUM_OF_TAI)
                                continue;
                            ogs_plmn_id_build(&ranges->nr_tai_range[r].plmn_id, atoi(mcc), atoi(mnc), strlen(mnc));
                            ranges->num_of_nr_tai_range = ++r;
                        }
                        ranges->nr_tai_range[r - 1].start[ranges->nr_tai_range[r - 1].num_of_tac_range].v = start[i].v;
                        ranges->nr_tai_range[r - 1].end[ranges->nr_tai_range[r - 1].num_of_tac_range].v = end[i].v;
                        ranges->nr_tai_range[r - 1].num_of_tac_range++;
                    }
                }
            } while (ogs_yaml_iter_type(&tai_array) == YAML_SEQUENCE_NODE);

        } else
            ogs_warn("unknown key `%s` in upf/mbs/info", info_key);
    }

    return OGS_OK;
}

int upf_context_parse_config(void)
{
    int rv;
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
    int idx = 0;

    document = ogs_app()->document;
    ogs_assert(document);

    rv = upf_context_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if ((!strcmp(root_key, "upf")) &&
            (idx++ == ogs_app()->config_section_id)) {
            ogs_yaml_iter_t upf_iter;
            ogs_yaml_iter_recurse(&root_iter, &upf_iter);
            while (ogs_yaml_iter_next(&upf_iter)) {
                const char *upf_key = ogs_yaml_iter_key(&upf_iter);
                ogs_assert(upf_key);
                if (!strcmp(upf_key, "gtpu")) {
                    /* handle config in gtp library */
                } else if (!strcmp(upf_key, "pfcp")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(upf_key, "smf")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(upf_key, "session")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(upf_key, "metrics")) {
                    /* handle config in metrics library */
                } else if (!strcmp(upf_key, "default")) {
                    /* handle config in sbi library */
                } else if (!strcmp(upf_key, "sbi")) {
                    /* handle config in sbi library: the NRF the UPF registers at */
                } else if (!strcmp(upf_key, "nrf")) {
                    /* handle config in sbi library */
                } else if (!strcmp(upf_key, "scp")) {
                    /* handle config in sbi library */
                } else if (!strcmp(upf_key, "service_name")) {
                    /* handle config in sbi library */
                } else if (!strcmp(upf_key, "discovery")) {
                    /* handle config in sbi library */
                } else if (!strcmp(upf_key, "oauth2")) {
                    /* handle config in sbi library */
                } else if (!strcmp(upf_key, "averaging_window")) {
                    const char *v = ogs_yaml_iter_value(&upf_iter);
                    if (v && atoi(v) > 0)
                        self.qer_averaging_window = atoi(v);
                    else
                        ogs_warn("upf.averaging_window must be a number of milliseconds greater than 0");
                } else if (!strcmp(upf_key, "predefined_pdr")) {
                    /*
                     * The pre-defined PDRs that the SMF can activate: each has a name, an IP protocol and, for ICMP and ICMPv6, the
                     * ICMP types:   predefined_pdr: [ { name: mld, ip_protocol: 58, icmp_type: [131, 132, 143] } ]
                     */
                    ogs_yaml_iter_t predefined_array, predefined_iter;

                    ogs_yaml_iter_recurse(&upf_iter, &predefined_array);
                    do {
                        const char *name = NULL;
                        int ip_protocol = -1, num_of_icmp_type = 0;
                        uint8_t icmp_type[OGS_PFCP_MAX_NUM_OF_PREDEFINED_ICMP_TYPE];

                        OGS_YAML_ARRAY_NEXT(&predefined_array, &predefined_iter);
                        while (ogs_yaml_iter_next(&predefined_iter)) {
                            const char *key = ogs_yaml_iter_key(&predefined_iter);

                            ogs_assert(key);
                            if (!strcmp(key, "name")) {
                                name = ogs_yaml_iter_value(&predefined_iter);
                            } else if (!strcmp(key, "ip_protocol")) {
                                const char *v = ogs_yaml_iter_value(&predefined_iter);

                                if (v)
                                    ip_protocol = atoi(v);
                            } else if (!strcmp(key, "icmp_type")) {
                                ogs_yaml_iter_t type_array;

                                ogs_yaml_iter_recurse(&predefined_iter, &type_array);
                                do {
                                    const char *v = NULL;

                                    if (ogs_yaml_iter_type(&type_array) == YAML_SEQUENCE_NODE &&
                                            !ogs_yaml_iter_next(&type_array))
                                        break;
                                    v = ogs_yaml_iter_value(&type_array);
                                    if (!v)
                                        continue;
                                    if (num_of_icmp_type >= OGS_PFCP_MAX_NUM_OF_PREDEFINED_ICMP_TYPE) {
                                        ogs_error("More than %d upf.predefined_pdr.icmp_type in '%s'",
                                                OGS_PFCP_MAX_NUM_OF_PREDEFINED_ICMP_TYPE, ogs_app()->file);
                                        return OGS_ERROR;
                                    }
                                    icmp_type[num_of_icmp_type++] = atoi(v);
                                } while (ogs_yaml_iter_type(&type_array) == YAML_SEQUENCE_NODE);
                            } else {
                                ogs_warn("unknown key `%s` in upf/predefined_pdr section", key);
                            }
                        }
                        if (!name || ip_protocol < 0 || ip_protocol > 255) {
                            ogs_error("An upf.predefined_pdr in '%s' needs a name and an ip_protocol of 0 to 255", ogs_app()->file);
                            return OGS_ERROR;
                        }
                        if (!ogs_pfcp_predefined_pdr_add(name, ip_protocol, icmp_type, num_of_icmp_type))
                            return OGS_ERROR;
                    } while (ogs_yaml_iter_type(&predefined_array) == YAML_SEQUENCE_NODE);
                } else if (!strcmp(upf_key, "ip_multicast")) {
                    /* the N6 signalling of the IP multicast routing: the policy of the UPF (src/upf/pim.c) */
                    if (upf_pim_parse_config(&upf_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(upf_key, "smf_set")) {
                    /* the SMF sets: the features of the UP function that the UPF advertises (src/upf/smf-set.c) */
                    if (upf_smf_set_parse_config(&upf_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(upf_key, "nw_tt")) {
                    /* the NW-TT of the TSN: the UMIC of the TSN AF (src/upf/nw-tt.c) */
                    if (upf_nwtt_parse_config(&upf_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(upf_key, "tsn")) {
                    /* the CN-TL function of the UPF: the End Station interfaces that the SMF/CUC configures (src/upf/tsn-tl.c) */
                    if (upf_tsn_parse_config(&upf_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(upf_key, "mbs")) {
                    ogs_yaml_iter_t upf_mbs_iter;
                    ogs_yaml_iter_recurse(&upf_iter, &upf_mbs_iter);
                    while (ogs_yaml_iter_next(&upf_mbs_iter)) {
                        const char *upf_mbs_key = ogs_yaml_iter_key(&upf_mbs_iter);
                        ogs_assert(upf_mbs_key);
                        if (!strcmp(upf_mbs_key, "n3mb")) {
                            ogs_yaml_iter_t n3mb_iter;
                            ogs_yaml_iter_recurse(&upf_mbs_iter, &n3mb_iter);
                            while (ogs_yaml_iter_next(&n3mb_iter)) {
                                const char *n3mb_key = ogs_yaml_iter_key(&n3mb_iter);
                                const char *n3mb_val = ogs_yaml_iter_value(&n3mb_iter);
                                ogs_assert(n3mb_key);
                                if (!strcmp(n3mb_key, "ttl")) {
                                    char *error = NULL;
                                    uint16_t ttl = _uint16_from_string(n3mb_val, 1, 255, &error);
                                    if (error) {
                                        ogs_error("upf/mbs/n3mb/ttl: %s", error);
                                        ogs_free(error);
                                        return OGS_ERROR;
                                    }
                                    self.n3mb_ttl = (uint8_t)ttl;
                                } else if (!strcmp(n3mb_key, "llssm")) {
                                    struct in_addr base;
                                    /* TS 29.281 clause 4.2.6.2: an address "in the multicast address range as specified in
                                     * IETF RFC 4607", 232.0.0.0/8 for IPv4 */
                                    if (!n3mb_val || inet_pton(AF_INET, n3mb_val, &base) != 1 ||
                                            (be32toh(base.s_addr) & 0xff000000) != 0xe8000000) {
                                        ogs_error("upf/mbs/n3mb/llssm `%s` is not an IPv4 address of 232.0.0.0/8, the "
                                                "source specific multicast range", n3mb_val ? n3mb_val : "");
                                        return OGS_ERROR;
                                    }
                                    ogs_pfcp_self()->llssm_base = be32toh(base.s_addr);
                                } else
                                    ogs_warn("unknown key `upf.mbs.n3mb.%s`", n3mb_key);
                            }
                        } else if (!strcmp(upf_mbs_key, "udptunnel")) {
                            ogs_yaml_iter_t upf_mbs_tunnel_iter;
                            ogs_yaml_iter_recurse(&upf_mbs_iter, &upf_mbs_tunnel_iter);
                            while (ogs_yaml_iter_next(&upf_mbs_tunnel_iter)) {
                                const char *upf_mbs_tunnel_key = ogs_yaml_iter_key(&upf_mbs_tunnel_iter);
                                ogs_assert(upf_mbs_tunnel_key);
                                if (!strcmp(upf_mbs_tunnel_key, "address")) {
                                    /* expect either a single IPv4 / IPv6 address or hostname */
                                    int port = 0;
                                    ogs_yaml_iter_t upf_mbs_tunnel_address_iter;
                                    ogs_yaml_iter_recurse(&upf_mbs_tunnel_iter, &upf_mbs_tunnel_address_iter);

                                    if (ogs_yaml_iter_type(&upf_mbs_tunnel_address_iter) == YAML_SCALAR_NODE) {
                                        const char *upf_mbs_tunnel_addr = ogs_yaml_iter_value(&upf_mbs_tunnel_address_iter);
                                        ogs_freeaddrinfo(self.mbs_udp_tun_base_addr);
                                        rv = ogs_getaddrinfo(&self.mbs_udp_tun_base_addr, AF_UNSPEC, upf_mbs_tunnel_addr, port, 0);
                                        if (rv != OGS_OK || !self.mbs_udp_tun_base_addr) {
                                            ogs_error("ogs_getaddrinfo[%s] failed", upf_mbs_tunnel_addr);
                                            return OGS_ERROR;
                                        }
                                        /* The address of the tunnel is what the CP function tells the sender of the MBS data (the
                                         * Local Ingress Tunnel, TS 29.244 cl. 8.2.209): an address the sender can send to */
                                        if ((self.mbs_udp_tun_base_addr->ogs_sa_family == AF_INET &&
                                                    self.mbs_udp_tun_base_addr->sin.sin_addr.s_addr == 0) ||
                                                (self.mbs_udp_tun_base_addr->ogs_sa_family == AF_INET6 &&
                                                    IN6_IS_ADDR_UNSPECIFIED(&self.mbs_udp_tun_base_addr->sin6.sin6_addr))) {
                                            ogs_error("upf/mbs/udptunnel/address `%s` is the wildcard address: it must be an address "
                                                    "the sender of the MBS data can send to", upf_mbs_tunnel_addr);
                                            return OGS_ERROR;
                                        }
                                        if (!self.mbs_udp_tun_base_addr->hostname) {
                                            self.mbs_udp_tun_base_addr->hostname = ogs_strdup(upf_mbs_tunnel_addr);
                                        }
                                    } else {
                                        ogs_error("upf/mbs/udptunnel/address must be a single address or hostname");
                                        return OGS_ERROR;
                                    }
                                } else if (!strcmp(upf_mbs_tunnel_key, "port")) {
                                    ogs_yaml_iter_t upf_mbs_tunnel_port_iter;
                                    ogs_yaml_iter_recurse(&upf_mbs_tunnel_iter, &upf_mbs_tunnel_port_iter);
                                    if (ogs_yaml_iter_type(&upf_mbs_tunnel_port_iter) == YAML_SCALAR_NODE) {
                                        /* single value = single port (0=ephemeral) */
                                        const char *upf_mbs_tunnel_port_str = ogs_yaml_iter_value(&upf_mbs_tunnel_port_iter);
                                        char *error = NULL;
                                        uint16_t upf_mbs_tunnel_port = _uint16_from_string(upf_mbs_tunnel_port_str, 0, 0xfffe, &error);
                                        if (error) {
                                            ogs_error("UDP tunnel port error: %s", error);
                                            ogs_free(error);
                                            return OGS_ERROR;
                                        }
                                        if (upf_mbs_tunnel_port) {
                                            self.mbs_udp_tun_ephemeral_port = false;
                                            self.mbs_udp_tun_num_of_ports = 1;
                                            self.mbs_udp_tun_ports = ogs_malloc(sizeof(*self.mbs_udp_tun_ports));
                                            self.mbs_udp_tun_ports[0] = upf_mbs_tunnel_port;
                                            self.mbs_udp_tun_ports_free = ogs_malloc(sizeof(*self.mbs_udp_tun_ports_free));
                                            self.mbs_udp_tun_ports_free[0] = self.mbs_udp_tun_ports;
                                            self.mbs_udp_tun_ports_next_free = 1;
                                        } else {
                                            self.mbs_udp_tun_ephemeral_port = true;
                                        }
                                    } else if (ogs_yaml_iter_type(&upf_mbs_tunnel_port_iter) == YAML_MAPPING_NODE) {
                                        /* object value = range, expect "start" and "end" values */
                                        uint16_t start_port = 0, end_port = 0;
                                        while (ogs_yaml_iter_next(&upf_mbs_tunnel_port_iter)) {
                                            const char *upf_mbs_tunnel_port_key = ogs_yaml_iter_key(&upf_mbs_tunnel_port_iter);
                                            if (!strcmp(upf_mbs_tunnel_port_key, "start")) {
                                                ogs_yaml_iter_t upf_mbs_tunnel_port_start_iter;
                                                ogs_yaml_iter_recurse(&upf_mbs_tunnel_port_iter, &upf_mbs_tunnel_port_start_iter);
                                                if (ogs_yaml_iter_type(&upf_mbs_tunnel_port_start_iter) == YAML_SCALAR_NODE) {
                                                    const char *start_val = ogs_yaml_iter_value(&upf_mbs_tunnel_port_start_iter);
                                                    char *error = NULL;
                                                    start_port = _uint16_from_string(start_val, 0, 0xfffe, &error);
                                                    if (error) {
                                                        ogs_error("UDP tunnel start port error: %s", error);
                                                        ogs_free(error);
                                                        return OGS_ERROR;
                                                    }
                                                    if (start_port == 0) {
                                                        ogs_warn("UDP tunnel start port is 0, ephemeral port allocation will be used");
                                                    }
                                                } else {
                                                    ogs_warn("wrong type for key `%s` in upf/mbs/udptunnel/port section, ignoring", upf_mbs_tunnel_port_key);
                                                }
                                            } else if (!strcmp(upf_mbs_tunnel_port_key, "end")) {
                                                ogs_yaml_iter_t upf_mbs_tunnel_port_end_iter;
                                                ogs_yaml_iter_recurse(&upf_mbs_tunnel_port_iter, &upf_mbs_tunnel_port_end_iter);
                                                if (ogs_yaml_iter_type(&upf_mbs_tunnel_port_end_iter) == YAML_SCALAR_NODE) {
                                                    const char *end_val = ogs_yaml_iter_value(&upf_mbs_tunnel_port_end_iter);
                                                    char *error = NULL;
                                                    end_port = _uint16_from_string(end_val, 0, 0xfffe, &error);
                                                    if (error) {
                                                        ogs_error("UDP tunnel end port error: %s", error);
                                                        ogs_free(error);
                                                        return OGS_ERROR;
                                                    }
                                                    if (end_port == 0) {
                                                        ogs_warn("UDP tunnel end port is 0, ephemeral port allocation will be used");
                                                    }
                                                } else {
                                                    ogs_warn("wrong type for key `%s` in upf/mbs/udptunnel/port section, ignoring", upf_mbs_tunnel_port_key);
                                                }
                                            } else {
                                                ogs_warn("unknown key `%s` in upf/mbs/udptunnel/port section", upf_mbs_tunnel_port_key);
                                            }
                                        }
                                        if (!start_port || !end_port) {
                                            self.mbs_udp_tun_ephemeral_port = true;
                                        } else {
                                            uint32_t i, port;
                                            if (end_port < start_port) {
                                                start_port ^= end_port;
                                                end_port ^= start_port;
                                                start_port ^= end_port;
                                            }
                                            size_t num_of_ports = end_port - start_port + 1;
                                            self.mbs_udp_tun_ephemeral_port = false;
                                            self.mbs_udp_tun_num_of_ports = num_of_ports;
                                            self.mbs_udp_tun_ports = ogs_malloc(sizeof(*self.mbs_udp_tun_ports) * num_of_ports);
                                            self.mbs_udp_tun_ports_free = ogs_malloc(sizeof(*self.mbs_udp_tun_ports_free) * num_of_ports);
                                            self.mbs_udp_tun_ports_next_free = num_of_ports;
                                            for (i = 0, port = start_port; port <= end_port; i++,port++) {
                                                 self.mbs_udp_tun_ports[i] = port;
                                                 self.mbs_udp_tun_ports_free[i] = self.mbs_udp_tun_ports + i;
                                            }
                                        }
                                    } else if  (ogs_yaml_iter_type(&upf_mbs_tunnel_port_iter) == YAML_SEQUENCE_NODE) {
                                        /*
                                         * BUG FIX: this used to check upf_mbs_tunnel_iter's type (the
                                         * "port" key's own iterator, before recursing into its value) --
                                         * always a MAPPING node at this point, never SEQUENCE, since the
                                         * YAML "port:" key itself is a mapping-node entry. That made this
                                         * whole branch permanently unreachable, so the list-of-ports form
                                         * (e.g. "port: [1000, 1001, 1002]") could never actually be
                                         * parsed. Check upf_mbs_tunnel_port_iter (the already-recursed
                                         * child, matching the SCALAR/MAPPING checks above) instead.
                                         */
                                        /* array value = list of port numbers */
                                                                                // num_of_ports is assigned, not only incremented: an
                                                                                // uninitialised value is undefined behaviour and, once this
                                                                                // branch is reachable, a garbage allocation size.
                                        size_t num_of_ports = 0;
                                        bool ephemeral = false;
                                        while (ogs_yaml_iter_next(&upf_mbs_tunnel_port_iter)) {
                                            ogs_yaml_iter_t upf_mbs_tunnel_port_value_iter;
                                            ogs_yaml_iter_recurse(&upf_mbs_tunnel_port_iter, &upf_mbs_tunnel_port_value_iter);
                                            if (ogs_yaml_iter_type(&upf_mbs_tunnel_port_value_iter) == YAML_SCALAR_NODE) {
                                                char *error = NULL;
                                                const char *port_val = ogs_yaml_iter_value(&upf_mbs_tunnel_port_value_iter);
                                                uint16_t port = _uint16_from_string(port_val, 0, 0xfffe, &error);
                                                if (error) {
                                                    ogs_error("UDP tunnel port value error: %s", error);
                                                    ogs_free(error);
                                                    return OGS_ERROR;
                                                }
                                                if (port == 0) {
                                                    ogs_warn("UDP tunnel port is 0, ephemeral port allocation will be used");
                                                    ephemeral = true;
                                                    break;
                                                }
                                                num_of_ports++;
                                            } else {
                                                ogs_error("UDP tunnel port value error: Value is not a scalar type");
                                                return OGS_ERROR;
                                            }
                                        }
                                        if (ephemeral) {
                                            self.mbs_udp_tun_ephemeral_port = true;
                                        } else {
                                            size_t i;
                                            self.mbs_udp_tun_ephemeral_port = false;
                                            self.mbs_udp_tun_ports = ogs_malloc(sizeof(*self.mbs_udp_tun_ports) * num_of_ports);
                                            self.mbs_udp_tun_ports_free = ogs_malloc(sizeof(*self.mbs_udp_tun_ports_free) * num_of_ports);
                                            self.mbs_udp_tun_ports_next_free = num_of_ports;
                                            ogs_yaml_iter_recurse(&upf_mbs_tunnel_iter, &upf_mbs_tunnel_port_iter);
                                            for (i=0; ogs_yaml_iter_next(&upf_mbs_tunnel_port_iter); i++) {
                                                ogs_yaml_iter_t upf_mbs_tunnel_port_value_iter;
                                                ogs_yaml_iter_recurse(&upf_mbs_tunnel_port_iter, &upf_mbs_tunnel_port_value_iter);
                                                const char *str = ogs_yaml_iter_value(&upf_mbs_tunnel_port_value_iter);
                                                self.mbs_udp_tun_ports[i] = _uint16_from_string(str, 0, 0xfffe, NULL);
                                                self.mbs_udp_tun_ports_free[i] = self.mbs_udp_tun_ports + i;
                                            }
                                            self.mbs_udp_tun_num_of_ports = i;
                                        }
                                    } else {
                                        ogs_error("Unknown YAML node type");
                                        return OGS_ERROR;
                                    }
                                } else {
                                    ogs_warn("unknown key `%s` in upf/mbs/udptunnel section", upf_mbs_tunnel_key);
                                }
                            }
                        } else if (!strcmp(upf_mbs_key, "multicast_router")) {
                            ogs_yaml_iter_t upf_mbs_multicastrouter_iter;
                            ogs_yaml_iter_recurse(&upf_mbs_iter, &upf_mbs_multicastrouter_iter);
                            while (ogs_yaml_iter_next(&upf_mbs_multicastrouter_iter)) {
                                const char *upf_mbs_multicastrouter_key = ogs_yaml_iter_key(&upf_mbs_multicastrouter_iter);
                                ogs_assert(upf_mbs_multicastrouter_key);
                                if (!strcmp(upf_mbs_multicastrouter_key, "input_interface")) {
                                    ogs_yaml_iter_t upf_mbs_multicastrouter_address_iter;
                                    ogs_yaml_iter_recurse(&upf_mbs_multicastrouter_iter, &upf_mbs_multicastrouter_address_iter);
                                    if (!_take_interface_name(self.mbs_multicastrouter_input_interface,
                                                ogs_yaml_iter_value(&upf_mbs_multicastrouter_address_iter),
                                                upf_mbs_multicastrouter_key))
                                        return OGS_ERROR;
                                }else if (!strcmp(upf_mbs_multicastrouter_key, "output_interface")) {
                                    ogs_yaml_iter_t upf_mbs_multicastrouter_address_iter;
                                    ogs_yaml_iter_recurse(&upf_mbs_multicastrouter_iter, &upf_mbs_multicastrouter_address_iter);
                                    if (!_take_interface_name(self.mbs_multicastrouter_output_interface,
                                                ogs_yaml_iter_value(&upf_mbs_multicastrouter_address_iter),
                                                upf_mbs_multicastrouter_key))
                                        return OGS_ERROR;
                                }else if (!strcmp(upf_mbs_multicastrouter_key, "activate")) {
                                    ogs_yaml_iter_t upf_mbs_multicastrouter_address_iter;
                                    ogs_yaml_iter_recurse(&upf_mbs_multicastrouter_iter, &upf_mbs_multicastrouter_address_iter);
                                    const char *value = ogs_yaml_iter_value(&upf_mbs_multicastrouter_address_iter);
                                    if(strcmp(value, "true") == 0){
                                        self.mbs_multicastrouter_activate = true;
                                    }else if(strcmp(value, "false") == 0){
                                        self.mbs_multicastrouter_activate = false;
                                    }else{
                                        ogs_warn("unkown value `%s` in mbs/multicast_router_activate, must be either true or false", value);
                                        self.mbs_multicastrouter_activate = false;
                                    }
                                } else {
                                    ogs_warn("unknown key `%s` in upf/mbs/multicastrouter section", upf_mbs_multicastrouter_key);
                                }
                            }

                        } else if (!strcmp(upf_mbs_key, "gtpu_path")) {
                            ogs_yaml_iter_t upf_mbs_path_iter;
                            ogs_yaml_iter_recurse(&upf_mbs_iter, &upf_mbs_path_iter);
                            while (ogs_yaml_iter_next(&upf_mbs_path_iter)) {
                                const char *upf_mbs_path_key = ogs_yaml_iter_key(&upf_mbs_path_iter);
                                const char *value = ogs_yaml_iter_value(&upf_mbs_path_iter);
                                char *end = NULL;
                                unsigned long number;

                                ogs_assert(upf_mbs_path_key);
                                number = value ? strtoul(value, &end, 10) : 0;
                                if (!value || !*value || *end || number == 0 || number > 0xffffff) {
                                    ogs_error("upf/mbs/gtpu_path/%s must be a positive number of seconds or times, not `%s`",
                                            upf_mbs_path_key, value ? value : "");
                                    return OGS_ERROR;
                                }
                                if (!strcmp(upf_mbs_path_key, "echo_interval")) {
                                    self.mbs_path_echo_interval = number;
                                } else if (!strcmp(upf_mbs_path_key, "t3_response")) {
                                    self.mbs_path_t3_response = number;
                                } else if (!strcmp(upf_mbs_path_key, "n3_requests")) {
                                    self.mbs_path_n3_requests = number;
                                } else {
                                    ogs_warn("unknown key `%s` in upf/mbs/gtpu_path section", upf_mbs_path_key);
                                }
                            }
                        } else if (!strcmp(upf_mbs_key, "info")) {
                            ogs_yaml_iter_t info_array, info_iter;

                            ogs_yaml_iter_recurse(&upf_mbs_iter, &info_array);
                            do {
                                OGS_YAML_ARRAY_NEXT(&info_array, &info_iter);
                                if (parse_mb_upf_info(&info_iter) != OGS_OK)
                                    return OGS_ERROR;
                            } while (ogs_yaml_iter_type(&info_array) == YAML_SEQUENCE_NODE);
                        } else {
                            ogs_warn("unknown key `%s` in upf/mbs section", upf_mbs_key);
                        }
                    }
                } else {
                    ogs_warn("unknown key `%s` in upf section", upf_key);
                }
            }
        }
    }

    /*
     * Default pre-defined PDRs, when none is configured: "igmp" matches the IGMP messages (IP protocol 2) and "mld" the MLD messages
     * (IPv6 Next Header 58) that an UE sends: the reports (131, 143) and the MLDv1 Done (132).
     * Assumption: TS 29.244 V19.6.0 clause 5.25 names the ICMP types 131 and 143; the type 132 is added so that a leave of MLDv1 is
     * taken, the configuration can reduce the list to the two of the clause.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.19.
     */
    if (!ogs_list_first(&ogs_pfcp_self()->predefined_pdr_list)) {
        static const uint8_t mld_type[] = { 131, 132, 143 };

        ogs_pfcp_predefined_pdr_add("igmp", 2, NULL, 0);
        ogs_pfcp_predefined_pdr_add("mld", 58, mld_type, sizeof(mld_type));
    }

    rv = upf_context_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

upf_sess_t *upf_sess_add(ogs_pfcp_f_seid_t *cp_f_seid)
{
    upf_sess_t *sess = NULL;

    ogs_assert(cp_f_seid);

    ogs_pool_id_calloc(&upf_sess_pool, &sess);
    if (!sess) {
        ogs_error("Maximum number of Session reached");
        return NULL;
    }

    ogs_pfcp_pool_init(&sess->pfcp);

    /* Set UPF-N4-SEID */
    ogs_pool_alloc(&upf_n4_seid_pool, &sess->upf_n4_seid_node);
    ogs_assert(sess->upf_n4_seid_node);

    sess->upf_n4_seid = *(sess->upf_n4_seid_node);

    ogs_hash_set(self.upf_n4_seid_hash, &sess->upf_n4_seid,
            sizeof(sess->upf_n4_seid), sess);

    /* Since F-SEID is composed of ogs_ip_t and uint64-seid,
     * all these values must be put into the structure-smf_n4_f_seid
     * before creating hash */
    sess->smf_n4_f_seid.seid = cp_f_seid->seid;
    ogs_assert(OGS_OK ==
            ogs_pfcp_f_seid_to_ip(cp_f_seid, &sess->smf_n4_f_seid.ip));

    ogs_hash_set(self.smf_n4_f_seid_hash, &sess->smf_n4_f_seid,
            sizeof(sess->smf_n4_f_seid), sess);

    ogs_list_add(&self.sess_list, sess);
    upf_metrics_inst_global_inc(UPF_METR_GLOB_GAUGE_UPF_SESSIONNBR);

    ogs_info("[Added] Number of UPF-Sessions is now %d",
            ogs_list_count(&self.sess_list));

    return sess;
}

int upf_sess_remove(upf_sess_t *sess)
{
    ogs_assert(sess);

    upf_n19mb_sess_remove(sess);
    /* The PDU session that is removed leaves the IP multicast groups it has joined.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.25.2. */
    upf_ipmc_sess_remove(sess);
    upf_sess_urr_acc_remove_all(sess);
    upf_qos_monitoring_remove_all(sess);

    ogs_list_remove(&self.sess_list, sess);
    ogs_pfcp_sess_clear(&sess->pfcp);

    ogs_hash_set(self.upf_n4_seid_hash, &sess->upf_n4_seid,
            sizeof(sess->upf_n4_seid), NULL);

    ogs_hash_set(self.smf_n4_f_seid_hash, &sess->smf_n4_f_seid,
            sizeof(sess->smf_n4_f_seid), NULL);

    if (sess->ipv4) {
        ogs_hash_set(self.ipv4_hash, sess->ipv4->addr, OGS_IPV4_LEN, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv4);
    }
    if (sess->ipv6) {
        ogs_hash_set(self.ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv6);
    }

    upf_sess_set_ue_ipv4_framed_routes(sess, NULL);
    upf_sess_set_ue_ipv6_framed_routes(sess, NULL);

    ogs_pfcp_pool_final(&sess->pfcp);

    ogs_pool_free(&upf_n4_seid_pool, sess->upf_n4_seid_node);
    ogs_pool_id_free(&upf_sess_pool, sess);
    if (sess->apn_dnn)
        ogs_free(sess->apn_dnn);
    upf_metrics_inst_global_dec(UPF_METR_GLOB_GAUGE_UPF_SESSIONNBR);

    ogs_info("[Removed] Number of UPF-sessions is now %d",
            ogs_list_count(&self.sess_list));

    return OGS_OK;
}

void upf_sess_remove_all(void)
{
    upf_sess_t *sess = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.sess_list, next, sess) {
        upf_sess_remove(sess);
    }
}

upf_sess_t *upf_sess_find_by_smf_n4_f_seid(ogs_pfcp_f_seid_t *f_seid)
{
    struct {
        uint64_t seid;
        ogs_ip_t ip;
    } key;

    ogs_assert(f_seid);
    memset(&key, 0, sizeof(key));   /* the padding is part of the hash key */
    ogs_assert(OGS_OK == ogs_pfcp_f_seid_to_ip(f_seid, &key.ip));
    key.seid = f_seid->seid;

    return ogs_hash_get(self.smf_n4_f_seid_hash, &key, sizeof(key));
}

upf_sess_t *upf_sess_find_by_upf_n4_seid(uint64_t seid)
{
    return ogs_hash_get(self.upf_n4_seid_hash, &seid, sizeof(seid));
}

upf_sess_t *upf_sess_find_by_ipv4(uint32_t addr)
{
    upf_sess_t *ret;
    struct upf_route_trie_node *trie = self.ipv4_framed_routes;
    const int nbits = sizeof(addr) << 3;
    int i;

    ogs_assert(self.ipv4_hash);

    ret = ogs_hash_get(self.ipv4_hash, &addr, OGS_IPV4_LEN);
    if (ret)
        return ret;

    for (i =  0; i <= nbits; i++) {
        int bit = nbits - i - 1;

        if (!trie)
            break;
        if (trie->sess)
            ret = trie->sess;
        if (i == nbits)
            break;

        if ((1 << bit) & be32toh(addr))
            trie = trie->right;
        else
            trie = trie->left;
    }
    return ret;
}

upf_sess_t *upf_sess_find_by_ipv6(uint32_t *addr6)
{
    upf_sess_t *ret = NULL;
    struct upf_route_trie_node *trie = self.ipv6_framed_routes;
    int i;
    const int chunk_size = sizeof(*addr6) << 3;

    ogs_assert(self.ipv6_hash);
    ogs_assert(addr6);
    ret = ogs_hash_get(
            self.ipv6_hash, addr6, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3);
    if (ret)
        return ret;

    for (i = 0; i <= OGS_IPV6_128_PREFIX_LEN; i++) {
        int part = i / chunk_size;
        int bit = (OGS_IPV6_128_PREFIX_LEN - i - 1) % chunk_size;

        if (!trie)
            break;
        if (trie->sess)
            ret = trie->sess;
        if (i == OGS_IPV6_128_PREFIX_LEN)
            break;

        if ((1 << bit) & be32toh(addr6[part]))
            trie = trie->right;
        else
            trie = trie->left;
    }
    return ret;
}

upf_sess_t *upf_sess_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&upf_sess_pool, id);
}

upf_sess_t *upf_sess_of_pfcp(ogs_pfcp_sess_t *pfcp)
{
    uintptr_t at = (uintptr_t)UPF_SESS(pfcp);
    uintptr_t first = (uintptr_t)upf_sess_pool.array;

    /* the sessions of the pool are the PDU sessions; the PFCP session of an MBS session is in a structure of another type */
    if (at < first || at >= first + sizeof(upf_sess_t) * upf_sess_pool.size || (at - first) % sizeof(upf_sess_t))
        return NULL;
    return UPF_SESS(pfcp);
}

/* The CP F-SEIDs of the PDU sessions and of the MBS sessions are in the same hash: whether the one found there is an MBS session */
static bool is_mbs_sess(const void *found)
{
    upf_mbs_sess_t *mbs_sess = NULL;

    ogs_list_for_each(&self.upf_mbs_sess_list, mbs_sess)
        if (mbs_sess == found)
            return true;
    return false;
}

/* Whether the CP F-SEID of a PFCP Session Establishment Request is that of a PFCP session of the other kind: an MBS session when the
 * request is for a PDU session, a PDU session when it is for an MBS session. The message is not changed. */
bool upf_cp_f_seid_is_of_other_kind(const ogs_pfcp_message_t *message, bool mbs_request)
{
    const ogs_pfcp_session_establishment_request_t *req = &message->pfcp_session_establishment_request;
    ogs_pfcp_f_seid_t f_seid;
    void *found = NULL;

    if (req->cp_f_seid.presence == 0 || req->cp_f_seid.data == NULL)
        return false;
    memset(&f_seid, 0, sizeof(f_seid));
    memcpy(&f_seid, req->cp_f_seid.data, ogs_min(req->cp_f_seid.len, sizeof(f_seid)));
    if (f_seid.ipv4 == 0 && f_seid.ipv6 == 0)
        return false;
    f_seid.seid = be64toh(f_seid.seid);

    found = mbs_request ? (void *)upf_mbs_sess_find_by_smf_n4mb_f_seid(&f_seid) : (void *)upf_sess_find_by_smf_n4_f_seid(&f_seid);
    return found != NULL && is_mbs_sess(found) != mbs_request;
}

upf_sess_t *upf_sess_add_by_message(ogs_pfcp_message_t *message)
{
    upf_sess_t *sess = NULL;
    ogs_pfcp_f_seid_t *f_seid = NULL;

    ogs_pfcp_session_establishment_request_t *req =
        &message->pfcp_session_establishment_request;;

    f_seid = req->cp_f_seid.data;
    if (req->cp_f_seid.presence == 0 || f_seid == NULL) {
        ogs_error("No CP F-SEID");
        return NULL;
    }
    if (f_seid->ipv4 == 0 && f_seid->ipv6 == 0) {
        ogs_error("No IPv4 or IPv6");
        return NULL;
    }
    f_seid->seid = be64toh(f_seid->seid);

    sess = upf_sess_find_by_smf_n4_f_seid(f_seid);
    /* a SEID identifies one PFCP session at an address, of whichever kind.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.6.2. */
    if (sess && is_mbs_sess(sess)) {
        ogs_error("The CP F-SEID is that of an MBS session");
        return NULL;
    }
    if (!sess) {
        sess = upf_sess_add(f_seid);
        if (!sess) {
            ogs_error("No Session Context");
            return NULL;
        }
    }
    ogs_assert(sess);

    return sess;
}

uint8_t upf_sess_set_ue_ip(upf_sess_t *sess,
        uint8_t session_type, ogs_pfcp_pdr_t *pdr)
{
    ogs_pfcp_ue_ip_addr_t *ue_ip = NULL;
    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    ogs_assert(sess);
    ogs_assert(pdr);
    ogs_assert(pdr->ue_ip_addr_len);
    ue_ip = &pdr->ue_ip_addr;
    ogs_assert(ue_ip);

    if (sess->ipv4) {
        ogs_hash_set(self.ipv4_hash,
                sess->ipv4->addr, OGS_IPV4_LEN, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv4);
        sess->ipv4 = NULL;
    }
    if (sess->ipv6) {
        ogs_hash_set(self.ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv6);
        sess->ipv6 = NULL;
    }

    /* Set PDN-Type and UE IP Address */
    if (session_type == OGS_PDU_SESSION_TYPE_IPV4) {
        if (ue_ip->ipv4 || pdr->dnn) {
            sess->ipv4 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET,
                            pdr->dnn, (uint8_t *)&(ue_ip->addr));
            if (!sess->ipv4) {
                ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
                ogs_assert(cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
                return cause_value;
            }
            ogs_hash_set(self.ipv4_hash, sess->ipv4->addr, OGS_IPV4_LEN, sess);
        } else {
            ogs_warn("Cannot support PDN-Type[%d], [IPv4:%d IPv6:%d DNN:%s]",
                session_type, ue_ip->ipv4, ue_ip->ipv6,
                pdr->dnn ? pdr->dnn : "");
        }
    } else if (session_type == OGS_PDU_SESSION_TYPE_IPV6) {
        if (ue_ip->ipv6 || pdr->dnn) {
            sess->ipv6 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET6,
                            pdr->dnn, ue_ip->addr6);
            if (!sess->ipv6) {
                ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
                ogs_assert(cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
                return cause_value;
            }
            ogs_hash_set(self.ipv6_hash, sess->ipv6->addr,
                    OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, sess);
        } else {
            ogs_warn("Cannot support PDN-Type[%d], [IPv4:%d IPv6:%d DNN:%s]",
                session_type, ue_ip->ipv4, ue_ip->ipv6,
                pdr->dnn ? pdr->dnn : "");
        }
    } else if (session_type == OGS_PDU_SESSION_TYPE_IPV4V6) {
        if (ue_ip->ipv4 || pdr->dnn) {
            sess->ipv4 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET,
                            pdr->dnn, (uint8_t *)&(ue_ip->both.addr));
            if (!sess->ipv4) {
                ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
                ogs_assert(cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
                return cause_value;
            }
            ogs_hash_set(self.ipv4_hash, sess->ipv4->addr, OGS_IPV4_LEN, sess);
        } else {
            ogs_warn("Cannot support PDN-Type[%d], [IPv4:%d IPv6:%d DNN:%s]",
                session_type, ue_ip->ipv4, ue_ip->ipv6,
                pdr->dnn ? pdr->dnn : "");
        }

        if (ue_ip->ipv6 || pdr->dnn) {
            sess->ipv6 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET6,
                            pdr->dnn, ue_ip->both.addr6);
            if (!sess->ipv6) {
                ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
                ogs_assert(cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
                if (sess->ipv4) {
                    ogs_hash_set(self.ipv4_hash,
                            sess->ipv4->addr, OGS_IPV4_LEN, NULL);
                    ogs_pfcp_ue_ip_free(sess->ipv4);
                    sess->ipv4 = NULL;
                }
                return cause_value;
            }
            ogs_hash_set(self.ipv6_hash, sess->ipv6->addr,
                    OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, sess);
        } else {
            ogs_warn("Cannot support PDN-Type[%d], [IPv4:%d IPv6:%d DNN:%s]",
                session_type, ue_ip->ipv4, ue_ip->ipv6,
                pdr->dnn ? pdr->dnn : "");
        }
    } else {
        ogs_error("Invalid PDN-Type[%d], [IPv4:%d IPv6:%d DNN:%s]",
                session_type, ue_ip->ipv4, ue_ip->ipv6,
                pdr->dnn ? pdr->dnn : "");
        return OGS_PFCP_CAUSE_SERVICE_NOT_SUPPORTED;
    }

    ogs_info("UE F-SEID[UP:0x%lx CP:0x%lx] "
             "APN[%s] PDN-Type[%d] IPv4[%s] IPv6[%s]",
        (long)sess->upf_n4_seid, (long)sess->smf_n4_f_seid.seid,
        pdr->dnn, session_type,
        sess->ipv4 ? OGS_INET_NTOP(&sess->ipv4->addr, buf1) : "",
        sess->ipv6 ? OGS_INET6_NTOP(&sess->ipv6->addr, buf2) : "");

    return cause_value;
}

/* Remove amd free framed ROUTE from TRIE. It isn't an error if the framed
   route doesn't exist in TRIE. */
static void free_framed_route_from_trie(ogs_ipsubnet_t *route)
{
    const int chunk_size = sizeof(route->sub[0]) << 3;
    const int is_ipv4 = route->family == AF_INET;
    const int nbits = is_ipv4 ? chunk_size : OGS_IPV6_128_PREFIX_LEN;
    struct upf_route_trie_node **trie =
        is_ipv4 ? &self.ipv4_framed_routes : &self.ipv6_framed_routes;

    struct upf_route_trie_node **to_free_tries[OGS_IPV6_128_PREFIX_LEN + 1];
    int free_from = 0;
    int i = 0;

    for (i = 0; i <= nbits; i++) {
        int part = i / chunk_size;
        int bit = (nbits - i - 1) % chunk_size;

        if (!*trie)
            break;
        to_free_tries[i] = trie;

        if (i == nbits ||
            ((1 << bit) & be32toh(route->mask[part])) == 0) {
            (*trie)->sess = NULL;
            if ((*trie)->left || (*trie)->right)
                free_from = i + 1;
            i++;
            break;
        }

        if ((1 << bit) & be32toh(route->sub[part])) {
            if ((*trie)->left || (*trie)->sess)
                free_from = i + 1;
            trie = &(*trie)->right;
        } else {
            if ((*trie)->right || (*trie)->sess)
                free_from = i + 1;
            trie = &(*trie)->left;
        }
    }

    for (i = i - 1; i >= free_from; i--) {
        trie = to_free_tries[i];
        ogs_free(*trie);
        *trie = NULL;
    }
}

static void add_framed_route_to_trie(ogs_ipsubnet_t *route, upf_sess_t *sess)
{
    const int chunk_size = sizeof(route->sub[0]) << 3;
    const int is_ipv4 = route->family == AF_INET;
    const int nbits = is_ipv4 ? chunk_size : OGS_IPV6_128_PREFIX_LEN;
    struct upf_route_trie_node **trie =
        is_ipv4 ? &self.ipv4_framed_routes : &self.ipv6_framed_routes;
    int i = 0;

    for (i = 0; i <= nbits; i++) {
        int part = i / chunk_size;
        int bit = (nbits - i - 1) % chunk_size;

        if (!*trie)
            *trie = ogs_calloc(1, sizeof(**trie));

        if (i == nbits ||
            ((1 << bit) & be32toh(route->mask[part])) == 0) {
            (*trie)->sess = sess;
            break;
        }

        if ((1 << bit) & be32toh(route->sub[part])) {
            trie = &(*trie)->right;
        } else {
            trie = &(*trie)->left;
        }
    }
}

static int parse_framed_route(ogs_ipsubnet_t *subnet, const char *framed_route)
{
    char *mask = ogs_strdup(framed_route);
    char *addr = strsep(&mask, "/");
    int rv;

    rv = ogs_ipsubnet(subnet, addr, mask);
    ogs_free(addr);
    return rv;
}

uint8_t upf_sess_set_ue_ipv4_framed_routes(upf_sess_t *sess,
        char *framed_routes[])
{
    int i = 0, j = 0, rv;
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    ogs_assert(sess);

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        if (!sess->ipv4_framed_routes || !sess->ipv4_framed_routes[i].family)
            break;
        free_framed_route_from_trie(&sess->ipv4_framed_routes[i]);
        memset(&sess->ipv4_framed_routes[i], 0,
               sizeof(sess->ipv4_framed_routes[i]));
    }

    for (i = 0, j = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        if (!framed_routes || !framed_routes[i])
            break;

        if (sess->ipv4_framed_routes == NULL) {
            sess->ipv4_framed_routes = ogs_calloc(
                OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI, sizeof(ogs_ipsubnet_t));
            ogs_assert(sess->ipv4_framed_routes);
        }

        rv = parse_framed_route(&sess->ipv4_framed_routes[j], framed_routes[i]);

        if (rv != OGS_OK) {
            ogs_warn("Ignoring invalid framed route %s", framed_routes[i]);
            memset(&sess->ipv4_framed_routes[j], 0,
                   sizeof(sess->ipv4_framed_routes[j]));
            continue;
        }
        add_framed_route_to_trie(&sess->ipv4_framed_routes[j], sess);
        j++;
    }
    if (j == 0 && sess->ipv4_framed_routes) {
        ogs_free(sess->ipv4_framed_routes);
        sess->ipv4_framed_routes = NULL;
    }

    return cause_value;
}

uint8_t upf_sess_set_ue_ipv6_framed_routes(upf_sess_t *sess,
        char *framed_routes[])
{
    int i = 0, j = 0, rv;
    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    ogs_assert(sess);

    for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        if (!sess->ipv6_framed_routes || !sess->ipv6_framed_routes[i].family)
            break;
        free_framed_route_from_trie(&sess->ipv6_framed_routes[i]);
    }

    for (i = 0, j = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
        if (!framed_routes || !framed_routes[i])
            break;

        if (sess->ipv6_framed_routes == NULL) {
            sess->ipv6_framed_routes = ogs_calloc(
                OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI, sizeof(ogs_ipsubnet_t));
            ogs_assert(sess->ipv6_framed_routes);
        }

        rv = parse_framed_route(&sess->ipv6_framed_routes[j], framed_routes[i]);

        if (rv != OGS_OK) {
            ogs_warn("Ignoring invalid framed route %s", framed_routes[i]);
            memset(&sess->ipv6_framed_routes[j], 0,
                   sizeof(sess->ipv6_framed_routes[j]));
            continue;
        }
        add_framed_route_to_trie(&sess->ipv6_framed_routes[j], sess);
        j++;
    }
    if (j == 0 && sess->ipv6_framed_routes) {
        ogs_free(sess->ipv6_framed_routes);
        sess->ipv6_framed_routes = NULL;
    }

    return cause_value;
}

void upf_sess_urr_acc_add(upf_sess_t *sess, ogs_pfcp_urr_t *urr, size_t size, bool is_uplink)
{
    upf_sess_urr_acc_t *urr_acc = NULL;
    uint64_t vol;

    /* A URR whose measurement is stopped counts nothing.
     * Basis: 3GPP TS 29.244 V19.6.0, clause 5.30. */
    if (urr->inactive)
        return;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    /* Increment total & ul octets + pkts */
    urr_acc->total_octets += size;
    urr_acc->total_pkts++;
    if (is_uplink) {
        urr_acc->ul_octets += size;
        urr_acc->ul_pkts++;
    } else {
        urr_acc->dl_octets += size;
        urr_acc->dl_pkts++;
    }

    urr_acc->time_of_last_packet = ogs_time_now();
    if (urr_acc->time_of_first_packet == 0)
        urr_acc->time_of_first_packet = urr_acc->time_of_last_packet;

    /* generate report if volume threshold/quota is reached */
    vol = urr_acc->total_octets - urr_acc->last_report.total_octets;
    if ((urr->rep_triggers.volume_quota && urr->vol_quota.tovol && vol >= urr->vol_quota.total_volume) ||
        (urr->rep_triggers.volume_threshold && urr->vol_threshold.tovol && vol >= urr->vol_threshold.total_volume) ||
        (urr->rep_triggers.volume_threshold && urr->vol_threshold.ulvol &&
            urr_acc->ul_octets - urr_acc->last_report.ul_octets >= urr->vol_threshold.uplink_volume) ||
        (urr->rep_triggers.volume_threshold && urr->vol_threshold.dlvol &&
            urr_acc->dl_octets - urr_acc->last_report.dl_octets >= urr->vol_threshold.downlink_volume)) {
        ogs_pfcp_user_plane_report_t report;
        memset(&report, 0, sizeof(report));
        upf_sess_urr_acc_fill_usage_report(sess, urr, &report, 0);
        report.num_of_usage_report = 1;
        upf_sess_urr_acc_snapshot(sess, urr);

        ogs_assert(OGS_OK ==
            upf_pfcp_send_session_report_request(sess, &report));
        /* Start new report period/iteration: */
        upf_sess_urr_acc_timers_setup(sess, urr);
    }
}

/* report struct must be memzeroed before first use of this function.
 * report->num_of_usage_report must be set by the caller */
void upf_sess_urr_acc_fill_usage_report(upf_sess_t *sess, const ogs_pfcp_urr_t *urr,
                                  ogs_pfcp_user_plane_report_t *report, unsigned int idx)
{
    upf_sess_urr_acc_t *urr_acc = NULL;
    ogs_time_t last_report_timestamp;
    ogs_time_t now;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    now = ogs_time_now(); /* we need UTC for start_time and end_time */

    if (urr_acc->last_report.timestamp)
        last_report_timestamp = urr_acc->last_report.timestamp;
    else if (urr_acc->time_start)
        last_report_timestamp = ogs_time_from_ntp32(urr_acc->time_start);
    else
        last_report_timestamp = now; /* the time metering has not started: no duration */

    report->type.usage_report = 1;
    report->usage_report[idx].id = urr->id;
    report->usage_report[idx].seqn = urr_acc->report_seqn++;
    report->usage_report[idx].start_time = urr_acc->time_start;
    report->usage_report[idx].end_time = ogs_time_to_ntp32(now);
    report->usage_report[idx].vol_measurement = (ogs_pfcp_volume_measurement_t){
        .dlnop = 1,
        .ulnop = 1,
        .tonop = 1,
        .dlvol = 1,
        .ulvol = 1,
        .tovol = 1,
        .total_volume = urr_acc->total_octets - urr_acc->last_report.total_octets,
        .uplink_volume = urr_acc->ul_octets - urr_acc->last_report.ul_octets,
        .downlink_volume = urr_acc->dl_octets - urr_acc->last_report.dl_octets,
        .total_n_packets = urr_acc->total_pkts - urr_acc->last_report.total_pkts,
        .uplink_n_packets = urr_acc->ul_pkts - urr_acc->last_report.ul_pkts,
        .downlink_n_packets = urr_acc->dl_pkts - urr_acc->last_report.dl_pkts,
    };
    if (now >= last_report_timestamp)
        report->usage_report[idx].dur_measurement = ((now - last_report_timestamp) + (OGS_USEC_PER_SEC/2)) / OGS_USEC_PER_SEC; /* FIXME: should use MONOTONIC here */
    /* else memset sets it to 0 */
    report->usage_report[idx].time_of_first_packet = ogs_time_to_ntp32(urr_acc->time_of_first_packet); /* TODO: First since last report? */
    report->usage_report[idx].time_of_last_packet = ogs_time_to_ntp32(urr_acc->time_of_last_packet);

    /* Time triggers: */
    if (urr->quota_validity_time > 0 &&
            report->usage_report[idx].dur_measurement >= urr->quota_validity_time)
        report->usage_report[idx].rep_trigger.quota_validity_time = 1;
    if (urr->time_quota > 0 &&
            report->usage_report[idx].dur_measurement >= urr->time_quota)
        report->usage_report[idx].rep_trigger.time_quota = 1;
    if (urr->time_threshold > 0 &&
            report->usage_report[idx].dur_measurement >= urr->time_threshold)
        report->usage_report[idx].rep_trigger.time_threshold = 1;

    /* Volume triggers: */
    if (urr->rep_triggers.volume_quota && urr->vol_quota.tovol &&
            report->usage_report[idx].vol_measurement.total_volume >= urr->vol_quota.total_volume)
        report->usage_report[idx].rep_trigger.volume_quota = 1;
    if (urr->rep_triggers.volume_threshold && urr->vol_threshold.tovol &&
            report->usage_report[idx].vol_measurement.total_volume >= urr->vol_threshold.total_volume)
        report->usage_report[idx].rep_trigger.volume_threshold = 1;
    if (urr->rep_triggers.volume_threshold && urr->vol_threshold.ulvol &&
            report->usage_report[idx].vol_measurement.uplink_volume >= urr->vol_threshold.uplink_volume)
        report->usage_report[idx].rep_trigger.volume_threshold = 1;
    if (urr->rep_triggers.volume_threshold && urr->vol_threshold.dlvol &&
            report->usage_report[idx].vol_measurement.downlink_volume >= urr->vol_threshold.downlink_volume)
        report->usage_report[idx].rep_trigger.volume_threshold = 1;
}

void upf_sess_urr_acc_snapshot(upf_sess_t *sess, ogs_pfcp_urr_t *urr)
{
    upf_sess_urr_acc_t *urr_acc = NULL;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    urr_acc->last_report.total_octets = urr_acc->total_octets;
    urr_acc->last_report.dl_octets = urr_acc->dl_octets;
    urr_acc->last_report.ul_octets = urr_acc->ul_octets;
    urr_acc->last_report.total_pkts = urr_acc->total_pkts;
    urr_acc->last_report.dl_pkts = urr_acc->dl_pkts;
    urr_acc->last_report.ul_pkts = urr_acc->ul_pkts;
    urr_acc->last_report.timestamp = ogs_time_now();
}

static void upf_sess_urr_acc_timers_cb(void *data)
{
    ogs_pfcp_urr_t *urr = (ogs_pfcp_urr_t *)data;
    ogs_pfcp_user_plane_report_t report;
    ogs_pfcp_sess_t *pfcp_sess = urr->sess;
    upf_sess_t *sess = UPF_SESS(pfcp_sess);

    ogs_info("upf_time_threshold_cb() triggered! urr=%p", urr);

    if (urr->rep_triggers.quota_validity_time ||
        urr->rep_triggers.time_quota ||
        urr->rep_triggers.time_threshold) {
        memset(&report, 0, sizeof(report));
        upf_sess_urr_acc_fill_usage_report(sess, urr, &report, 0);
        report.num_of_usage_report = 1;
        upf_sess_urr_acc_snapshot(sess, urr);

        ogs_assert(OGS_OK ==
            upf_pfcp_send_session_report_request(sess, &report));
    }
    /* Start new report period/iteration: */
    upf_sess_urr_acc_timers_setup(sess, urr);
}

static void upf_sess_urr_acc_validity_time_setup(upf_sess_t *sess, ogs_pfcp_urr_t *urr)
{
    upf_sess_urr_acc_t *urr_acc = NULL;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    ogs_debug("Installing URR Quota Validity Time timer");
    urr_acc->reporting_enabled = true;
    if (!urr_acc->t_validity_time)
        urr_acc->t_validity_time = ogs_timer_add(ogs_app()->timer_mgr,
                                        upf_sess_urr_acc_timers_cb, urr);
    ogs_timer_start(urr_acc->t_validity_time,
            ogs_time_from_sec(urr->quota_validity_time));
}

static void upf_sess_urr_acc_time_quota_setup(upf_sess_t *sess, ogs_pfcp_urr_t *urr)
{
    upf_sess_urr_acc_t *urr_acc = NULL;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    ogs_debug("Installing URR Time Quota timer");
    urr_acc->reporting_enabled = true;
    if (!urr_acc->t_time_quota)
        urr_acc->t_time_quota = ogs_timer_add(ogs_app()->timer_mgr,
                                        upf_sess_urr_acc_timers_cb, urr);
    ogs_timer_start(urr_acc->t_time_quota, ogs_time_from_sec(urr->time_quota));
}

static void upf_sess_urr_acc_time_threshold_setup(upf_sess_t *sess, ogs_pfcp_urr_t *urr)
{
    upf_sess_urr_acc_t *urr_acc = NULL;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    ogs_debug("Installing URR Time Threshold timer");
    urr_acc->reporting_enabled = true;
    if (!urr_acc->t_time_threshold)
        urr_acc->t_time_threshold = ogs_timer_add(ogs_app()->timer_mgr,
                                        upf_sess_urr_acc_timers_cb, urr);
    ogs_timer_start(urr_acc->t_time_threshold,
            ogs_time_from_sec(urr->time_threshold));
}

void upf_sess_urr_acc_timers_setup(upf_sess_t *sess, ogs_pfcp_urr_t *urr)
{
    upf_sess_urr_acc_t *urr_acc = NULL;

    ogs_assert(urr->id > 0 && urr->id <= OGS_MAX_NUM_OF_URR);
    urr_acc = &sess->urr_acc[urr->id-1];

    urr_acc->time_start = ogs_time_ntp32_now();
    if (urr->rep_triggers.quota_validity_time && urr->quota_validity_time > 0)
        upf_sess_urr_acc_validity_time_setup(sess, urr);
    if (urr->rep_triggers.time_quota && urr->time_quota > 0)
        upf_sess_urr_acc_time_quota_setup(sess, urr);
    if (urr->rep_triggers.time_threshold && urr->time_threshold > 0)
        upf_sess_urr_acc_time_threshold_setup(sess, urr);
}

void upf_sess_urr_acc_timers_stop(upf_sess_t *sess, ogs_pfcp_urr_id_t id)
{
    upf_sess_urr_acc_t *urr_acc = NULL;

    ogs_assert(sess);
    if (id < 1 || id > OGS_ARRAY_SIZE(sess->urr_acc))
        return;
    urr_acc = &sess->urr_acc[id-1];

    if (urr_acc->t_time_threshold) {
        ogs_timer_delete(urr_acc->t_time_threshold);
        urr_acc->t_time_threshold = NULL;
    }
    if (urr_acc->t_validity_time) {
        ogs_timer_delete(urr_acc->t_validity_time);
        urr_acc->t_validity_time = NULL;
    }
    if (urr_acc->t_time_quota) {
        ogs_timer_delete(urr_acc->t_time_quota);
        urr_acc->t_time_quota = NULL;
    }
}

void upf_sess_urr_acc_remove_all(upf_sess_t *sess)
{
    unsigned int i;

    for (i = 1; i <= OGS_ARRAY_SIZE(sess->urr_acc); i++)
        upf_sess_urr_acc_timers_stop(sess, i);
}

static upf_mbs_sess_t *upf_mbs_sess_add(ogs_pfcp_f_seid_t *cp_f_seid)
{
    upf_mbs_sess_t *upf_mbs_sess = NULL;

    ogs_pool_alloc(&upf_mbs_sess_pool, &upf_mbs_sess);
    if (!upf_mbs_sess) {
        ogs_error("Maximum number of MBS Sessions[%" PRIu64 "] reached",
                    ogs_global_conf()->max.mbs.mbs_sessions);
        return NULL;
    }
    memset(upf_mbs_sess, 0, sizeof *upf_mbs_sess);

    // PFCP initialization
    ogs_pfcp_pool_init(&upf_mbs_sess->pfcp);

    // Set SEID
    ogs_pool_alloc(&upf_n4_seid_pool, &upf_mbs_sess->upf_n4mb_seid_node);
    ogs_assert(upf_mbs_sess->upf_n4mb_seid_node);

    upf_mbs_sess->upf_n4mb_seid = *(upf_mbs_sess->upf_n4mb_seid_node);

    ogs_hash_set(self.upf_n4_seid_hash, &upf_mbs_sess->upf_n4mb_seid,
        sizeof(upf_mbs_sess->upf_n4mb_seid), upf_mbs_sess);

    /* Since F-SEID is composed of ogs_ip_t and uint64-seid,
     * all these values must be put into the structure-smf_n4mb_f_seid
     * before creating hash */
    upf_mbs_sess->smf_n4mb_f_seid.seid = cp_f_seid->seid;
    ogs_assert(OGS_OK ==
            ogs_pfcp_f_seid_to_ip(cp_f_seid, &upf_mbs_sess->smf_n4mb_f_seid.ip));

    ogs_hash_set(self.smf_n4_f_seid_hash, &upf_mbs_sess->smf_n4mb_f_seid,
            sizeof(upf_mbs_sess->smf_n4mb_f_seid), upf_mbs_sess);

    ogs_list_add(&self.upf_mbs_sess_list, upf_mbs_sess);

    ogs_info("[Added] Number of MBS Sessions in UPF is now %d",
            ogs_list_count(&self.upf_mbs_sess_list));

    return upf_mbs_sess;
}

/*
 * Frees what an MBS Session Identifier holds: the TMGI with its MBS Service ID string, or the SSM, and the NID. The
 * TMGI and the SSM share the pointer (a union), so which one it is comes from the flags.
 */
void upf_mbs_session_id_clear(ogs_mbs_session_id_t *id)
{
    ogs_assert(id);

    if (id->is_tmgi && id->tmgi) {
        if (id->tmgi->mbs_service_id)
            ogs_free(id->tmgi->mbs_service_id);
        if (id->tmgi->expiration_time)
            ogs_free(id->tmgi->expiration_time);
        ogs_free(id->tmgi);
    } else if (id->is_ssm && id->ssm) {
        ogs_free(id->ssm);
    }
    id->tmgi = NULL;
    if (id->nid)
        ogs_free(id->nid);
    id->nid = NULL;
    id->is_tmgi = 0;
    id->is_ssm = 0;
}

// Non-static so upf_n4mb_handle_session_deletion_request() below can call it at runtime. Reachable only
// through upf_mbs_sess_remove_all(), which runs from upf_context_final() at process shutdown, the
// fixed-size MBS session pool (OGS_MAX_NUM_OF_MBS_SESSIONS) never drains across create and delete cycles.
// Mirrors amf_mbs_context_remove() on the AMF side.
void upf_mbs_sess_remove(upf_mbs_sess_t *upf_mbs_sess)
{
    ogs_assert(upf_mbs_sess);

    ogs_list_remove(&self.upf_mbs_sess_list, upf_mbs_sess);

    // The session's entry in the destination hashes, handed to another session on the same group if there is one.
    if (upf_mbs_sess->ssm.dest_ip_addr.ipv4 && !upf_mbs_sess->ssm_dest_any && !upf_mbs_sess->ssm_dest_range &&
            ogs_hash_get(self.mbs_ipv4_hash, &upf_mbs_sess->ssm.dest_ip_addr.addr, OGS_IPV4_LEN) == upf_mbs_sess) {
        upf_mbs_sess_t *it;

        ogs_hash_set(self.mbs_ipv4_hash, &upf_mbs_sess->ssm.dest_ip_addr.addr, OGS_IPV4_LEN, NULL);
        ogs_list_for_each(&self.upf_mbs_sess_list, it) {
            if (upf_mbs_sess_same_group(it, 4, (const uint8_t *)&upf_mbs_sess->ssm.dest_ip_addr.addr)) {
                ogs_hash_set(self.mbs_ipv4_hash, &it->ssm.dest_ip_addr.addr, OGS_IPV4_LEN, it);
                break;
            }
        }
    }
    if (upf_mbs_sess->ssm.dest_ip_addr.ipv6 && !upf_mbs_sess->ssm_dest_any && !upf_mbs_sess->ssm_dest_range &&
            ogs_hash_get(self.mbs_ipv6_hash, upf_mbs_sess->ssm.dest_ip_addr.addr6,
                OGS_IPV6_LEN) == upf_mbs_sess) {
        upf_mbs_sess_t *it;

        ogs_hash_set(self.mbs_ipv6_hash, upf_mbs_sess->ssm.dest_ip_addr.addr6,
                OGS_IPV6_LEN, NULL);
        ogs_list_for_each(&self.upf_mbs_sess_list, it) {
            if (upf_mbs_sess_same_group(it, 6, upf_mbs_sess->ssm.dest_ip_addr.addr6)) {
                ogs_hash_set(self.mbs_ipv6_hash, it->ssm.dest_ip_addr.addr6,
                        OGS_IPV6_LEN, it);
                break;
            }
        }
    }

    // The multicast channel joined for JMBSSM
    if (upf_mbs_sess->mc_joined) {
        multicastrouter_leave(upf_mbs_sess->mc_family,
                upf_mbs_sess->mc_has_source ? upf_mbs_sess->mc_source : NULL, upf_mbs_sess->mc_group);
        upf_mbs_sess->mc_joined = false;
    }

    // A session has a low-layer SSM only if the MB-SMF asked for one (PLLSSM).
    if (upf_mbs_sess->ll_ssm) {
        ogs_pfcp_llssm_remove(upf_mbs_sess->ll_ssm);
        upf_mbs_sess->ll_ssm = NULL;
    }
    ogs_pfcp_sess_clear(&upf_mbs_sess->pfcp);

    ogs_hash_set(self.upf_n4_seid_hash, &upf_mbs_sess->upf_n4mb_seid,
            sizeof(upf_mbs_sess->upf_n4mb_seid), NULL);

    ogs_hash_set(self.smf_n4_f_seid_hash, &upf_mbs_sess->smf_n4mb_f_seid,
            sizeof(upf_mbs_sess->smf_n4mb_f_seid), NULL);

    // MBS UDP Tunnels. Released before the session goes back to its pool: the entry must not be read after that.
    if (upf_mbs_sess->udp_tunnel_poll) {
        ogs_pollset_remove(upf_mbs_sess->udp_tunnel_poll);
        upf_mbs_sess->udp_tunnel_poll = NULL;
    }
    // The tunnel port goes back into the free pool whether or not the socket was opened: it is taken before the bind
    if (upf_mbs_sess->udp_tunnel_port_pooled) {
        uint16_t port = upf_mbs_sess->udp_tunnel_pooled_port;
        size_t i;
        for (i=0; i < self.mbs_udp_tun_num_of_ports && self.mbs_udp_tun_ports[i] != port; i++);
        if (i < self.mbs_udp_tun_num_of_ports) {
            self.mbs_udp_tun_ports_free[self.mbs_udp_tun_ports_next_free++] = self.mbs_udp_tun_ports + i;
        }
        upf_mbs_sess->udp_tunnel_port_pooled = false;
    }
    if (upf_mbs_sess->udp_tunnel) {
        ogs_sock_destroy(upf_mbs_sess->udp_tunnel);
        upf_mbs_sess->udp_tunnel = NULL;
    }
    if (upf_mbs_sess->udp_tunnel_pkbuf_pool) {
        ogs_pkbuf_pool_destroy(upf_mbs_sess->udp_tunnel_pkbuf_pool);
        upf_mbs_sess->udp_tunnel_pkbuf_pool = NULL;
    }

    upf_mbs_urr_free_all(upf_mbs_sess);
    if (upf_mbs_sess->t_up_inactivity) {
        ogs_timer_delete(upf_mbs_sess->t_up_inactivity);
        upf_mbs_sess->t_up_inactivity = NULL;
    }

    upf_mbs_session_id_clear(&upf_mbs_sess->mbs_session_id);

    if (upf_mbs_sess->dnn) {
        ogs_free(upf_mbs_sess->dnn);
        upf_mbs_sess->dnn = NULL;
    }

    // PFCP finalization
    ogs_pfcp_pool_final(&upf_mbs_sess->pfcp);

    ogs_pool_free(&upf_n4_seid_pool, upf_mbs_sess->upf_n4mb_seid_node);

    ogs_pool_free(&upf_mbs_sess_pool, upf_mbs_sess);

    ogs_info("[Removed] Number of MBS Sessions in UPF is now %d",
            ogs_list_count(&self.upf_mbs_sess_list));
}

static void upf_mbs_sess_remove_all(void)
{
    upf_mbs_sess_t *upf_mbs_sess = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.upf_mbs_sess_list, next, upf_mbs_sess)
        upf_mbs_sess_remove(upf_mbs_sess);
}

/*
 * The CP function changed the F-SEID of the session: the keys the session is found by follow. False, with the session as
 * it was, when the F-SEID has no address or is the one of another session.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 7.5.4.1.
 */
bool upf_mbs_sess_set_smf_n4mb_f_seid(upf_mbs_sess_t *mbs_sess, ogs_pfcp_f_seid_t *f_seid)
{
    struct {
        uint64_t seid;
        ogs_ip_t ip;
    } key;
    upf_mbs_sess_t *other;

    ogs_assert(mbs_sess);
    ogs_assert(f_seid);

    memset(&key, 0, sizeof(key));
    key.seid = f_seid->seid;
    if (ogs_pfcp_f_seid_to_ip(f_seid, &key.ip) != OGS_OK)
        return false;

    other = ogs_hash_get(self.smf_n4_f_seid_hash, &key, sizeof(key));
    if (other && other != mbs_sess)
        return false;

    ogs_hash_set(self.smf_n4_f_seid_hash, &mbs_sess->smf_n4mb_f_seid,
            sizeof(mbs_sess->smf_n4mb_f_seid), NULL);

    memset(&mbs_sess->smf_n4mb_f_seid, 0, sizeof(mbs_sess->smf_n4mb_f_seid));
    mbs_sess->smf_n4mb_f_seid.seid = key.seid;
    mbs_sess->smf_n4mb_f_seid.ip = key.ip;

    ogs_hash_set(self.smf_n4_f_seid_hash, &mbs_sess->smf_n4mb_f_seid,
            sizeof(mbs_sess->smf_n4mb_f_seid), mbs_sess);

    return true;
}

/*
 * The (MB-)SMF that takes the PFCP session over gives its CP F-SEID: the keys the session is found by follow. False, with the session as it
 * was, when the F-SEID has no address or is the one of another session.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.22.3.
 */
bool upf_sess_set_smf_n4_f_seid(upf_sess_t *sess, ogs_pfcp_f_seid_t *f_seid)
{
    struct {
        uint64_t seid;
        ogs_ip_t ip;
    } key;
    void *other;

    ogs_assert(sess);
    ogs_assert(f_seid);

    memset(&key, 0, sizeof(key));
    key.seid = f_seid->seid;
    if (ogs_pfcp_f_seid_to_ip(f_seid, &key.ip) != OGS_OK)
        return false;

    other = ogs_hash_get(self.smf_n4_f_seid_hash, &key, sizeof(key));
    if (other && other != sess)
        return false;

    ogs_hash_set(self.smf_n4_f_seid_hash, &sess->smf_n4_f_seid, sizeof(sess->smf_n4_f_seid), NULL);

    memset(&sess->smf_n4_f_seid, 0, sizeof(sess->smf_n4_f_seid));
    sess->smf_n4_f_seid.seid = key.seid;
    sess->smf_n4_f_seid.ip = key.ip;

    ogs_hash_set(self.smf_n4_f_seid_hash, &sess->smf_n4_f_seid, sizeof(sess->smf_n4_f_seid), sess);

    return true;
}

upf_mbs_sess_t *upf_mbs_sess_find_by_smf_n4mb_f_seid(ogs_pfcp_f_seid_t *f_seid)
{
    struct {
        uint64_t seid;
        ogs_ip_t ip;
    } key;

    ogs_assert(f_seid);
    memset(&key, 0, sizeof(key));   /* the padding is part of the hash key */
    ogs_assert(OGS_OK == ogs_pfcp_f_seid_to_ip(f_seid, &key.ip));
    key.seid = f_seid->seid;

    return ogs_hash_get(self.smf_n4_f_seid_hash, &key, sizeof(key));
}

/*
 * BUG FIX: no way existed to look up an upf_mbs_sess_t by its own (UPF-assigned) SEID -- only by the SMF's
 * F-SEID (above, only present in the Establishment Request). A PFCP Session Deletion Request carries no
 * IEs of its own (ogs_pfcp_session_deletion_request_t is empty) and is addressed purely by the SEID in
 * the PFCP header, so this is what pfcp-sm.c's deletion dispatch needs to tell an MBS session's SEID
 * apart from a regular session's before routing to the right handler -- both types' SEIDs are drawn from
 * the same shared upf_n4_seid_pool/hash (see upf_mbs_sess_add() above), so blindly treating the shared
 * hash's result as a upf_sess_t* (as the pre-existing deletion dispatch code did) is a type-confusion bug
 * whenever the SEID actually belongs to an MBS session.
 */
upf_mbs_sess_t *upf_mbs_sess_find_by_seid(uint64_t seid)
{
    upf_mbs_sess_t *upf_mbs_sess = NULL;

    ogs_list_for_each(&self.upf_mbs_sess_list, upf_mbs_sess) {
        if (upf_mbs_sess->upf_n4mb_seid == seid)
            return upf_mbs_sess;
    }

    return NULL;
}

upf_mbs_sess_t *upf_mbs_sess_add_by_message(ogs_pfcp_message_t *message)
{
    upf_mbs_sess_t *mbs_sess = NULL;
    ogs_pfcp_f_seid_t *f_seid = NULL;

    ogs_pfcp_session_establishment_request_t *req =
        &message->pfcp_session_establishment_request;

    f_seid = req->cp_f_seid.data;
    if (req->cp_f_seid.presence == 0 || f_seid == NULL) {
        ogs_error("No CP F-SEID");
        return NULL;
    }
    f_seid->seid = be64toh(f_seid->seid);

    mbs_sess = upf_mbs_sess_find_by_smf_n4mb_f_seid(f_seid);
    if (mbs_sess && !is_mbs_sess(mbs_sess)) {
        ogs_error("The CP F-SEID is that of a PDU session");
        return NULL;
    }
    if (!mbs_sess) {
        mbs_sess = upf_mbs_sess_add(f_seid);
        if (!mbs_sess) {
            ogs_error("No MBS Session Context");
            return NULL;
        }
    }
    ogs_assert(mbs_sess);

    return mbs_sess;
}

upf_mbs_sess_t *upf_mbs_sess_find_by_ipv4(uint32_t addr)
{
    ogs_assert(self.mbs_ipv4_hash);

    return ogs_hash_get(self.mbs_ipv4_hash, &addr, OGS_IPV4_LEN);
}

upf_mbs_sess_t *upf_mbs_sess_find_by_ipv6(uint32_t *addr6)
{
    ogs_assert(self.mbs_ipv6_hash);
    ogs_assert(addr6);

    return ogs_hash_get(
            self.mbs_ipv6_hash, addr6, OGS_IPV6_LEN);
}

/* True if the session receives exactly the group dst of the IP version (not a range, not any group). */
bool upf_mbs_sess_same_group(const upf_mbs_sess_t *mbs_sess, int ip_version, const uint8_t *dst)
{
    if (mbs_sess->ssm_dest_any || mbs_sess->ssm_dest_range)
        return false;
    if (ip_version == 4)
        return mbs_sess->ssm.dest_ip_addr.ipv4 && memcmp(&mbs_sess->ssm.dest_ip_addr.addr, dst, OGS_IPV4_LEN) == 0;
    return mbs_sess->ssm.dest_ip_addr.ipv6 && memcmp(mbs_sess->ssm.dest_ip_addr.addr6, dst, OGS_IPV6_LEN) == 0;
}

void upf_mbs_sess_set_ssm(upf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    /* A session for a range of groups or for any group has no single address to key the lookup on:
     * upf_mbs_sess_find_by_ssm() scans for it. */
    if (mbs_sess->ssm_dest_any || mbs_sess->ssm_dest_range)
        return;

    /* The slot of a group holds one session. Another session on the same group (another source: the group is only
     * half of an SSM channel) keeps the slot of the first; upf_mbs_sess_find_by_ssm() finds the others by scanning. */
    if (mbs_sess->ssm.dest_ip_addr.ipv4) {
        upf_mbs_sess_t *other = ogs_hash_get(self.mbs_ipv4_hash, &mbs_sess->ssm.dest_ip_addr.addr, OGS_IPV4_LEN);

        if (!other || other == mbs_sess)
            ogs_hash_set(self.mbs_ipv4_hash, &mbs_sess->ssm.dest_ip_addr.addr, OGS_IPV4_LEN, mbs_sess);
    }

    if (mbs_sess->ssm.dest_ip_addr.ipv6) {
        upf_mbs_sess_t *other = ogs_hash_get(self.mbs_ipv6_hash,
                &mbs_sess->ssm.dest_ip_addr.addr6, OGS_IPV6_LEN);

        if (!other || other == mbs_sess)
            ogs_hash_set(self.mbs_ipv6_hash,
                &mbs_sess->ssm.dest_ip_addr.addr6, OGS_IPV6_LEN, mbs_sess);
    }
}

void upf_mbs_sess_set_llssm(upf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    mbs_sess->ll_ssm = ogs_pfcp_llssm_add();
}

static unsigned long long _ull_from_string(const char *str, unsigned long long min_value, unsigned long long max_value,
                                           char **error_string)
{
    unsigned long long val = 0;
    if (str) {
        char *end_ptr = NULL;
        val = strtoull(str, &end_ptr, 0);
        if (!end_ptr || *end_ptr != '\0') {
            if (error_string)
                *error_string = ogs_msprintf("The string \"%s\" could not be parsed as an unsigned integer", str);
            return 0;
        }
    }
    if (val < min_value || val > max_value) {
        if (error_string)
            *error_string = ogs_msprintf("Value %llu out of range: value must be between %llu and %llu inclusive", val, min_value, max_value);
        return 0;
    }
    return val;
}

static uint16_t _uint16_from_string(const char *str, uint16_t min_value, uint16_t max_value, char **error_string)
{
    return (uint16_t)_ull_from_string(str, (unsigned long long)min_value, (unsigned long long)max_value, error_string);
}

/* An interface of the multicast router. Left empty, it is chosen as if the key were not there. */
static bool _take_interface_name(char name[IFNAMSIZ], const char *value, const char *key)
{
    if (strlen(value) >= IFNAMSIZ) {
        ogs_error("upf.mbs.multicast_router.%s [%s] is longer than an interface name, %d characters", key, value,
                IFNAMSIZ - 1);
        return false;
    }
    strcpy(name, value);
    return true;
}
