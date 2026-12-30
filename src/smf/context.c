/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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
#include <ctype.h>
#include <limits.h>

#include "context.h"
#include "gtp-path.h"
#include "pfcp-path.h"
#include "sbi-path.h"
#include "mbs-restore.h"
#include "mbs-charging.h"
#include "mbs-chf.h"
#include "pdu-charging.h"
#include "mbs-pcf.h"
#include "mbs-update.h"
#include "mbs-join.h"
#include "mbs-assoc.h"
#include "mbs-location.h"
#include "mbs-n19mb.h"
#include "mbs-nas.h"
#include "mbs-individual.h"
#include "gsm-command.h"
#include "mbs-nrf.h"
#include "mbs-config.h"
#include "mbs-qos.h"
#include "mbs-redirect.h"
#include "mbs-removal.h"
#include "mbs-upf.h"
#include "mbs-upf-group.h"
#include "mbs-upf-nrf.h"
#include "mbs-activity.h"
#include "mbs-subsc-context.h"
#include "mbs-subsc-copy.h"
#include "mbs-tmgi.h"
#include "nmbsmf-handler.h"
#include "iptv.h"

static smf_context_t self;
static ogs_diam_config_t g_diam_conf;

int __smf_log_domain;
int __gsm_log_domain;

static OGS_POOL(smf_gtp_node_pool, smf_gtp_node_t);
static OGS_POOL(smf_ue_pool, smf_ue_t);
static OGS_POOL(smf_bearer_pool, smf_bearer_t);
static OGS_POOL(smf_pf_pool, smf_pf_t);

static OGS_POOL(smf_sess_pool, smf_sess_t);
static OGS_POOL(smf_n4_seid_pool, ogs_pool_id_t);

static OGS_POOL(tmgi_pool, ogs_tmgi_t);
static OGS_POOL(smf_mbs_sess_pool, smf_mbs_sess_t);

static int context_initialized = 0;

static int num_of_smf_sess = 0;

static void stats_add_smf_session(void);
static void stats_remove_smf_session(smf_sess_t *sess);

static ogs_tmgi_t *smf_tmgi_add(void);
static void smf_tmgi_remove(ogs_tmgi_t *tmgi);
static void smf_tmgi_remove_all(void);

static void smf_mbs_sess_remove(smf_mbs_sess_t *smf_mbs_sess);
static void smf_mbs_sess_remove_all(void);

static void smf_mbs_sess_list_hash_destroy(ogs_hash_t *mbs_sess_list_hash);

static void smf_mbs_sessions_by_tmgi_add_mbs_sess(smf_mbs_sess_t *mbs_sess);
static void smf_mbs_sessions_by_tmgi_remove_mbs_sess(smf_mbs_sess_t *mbs_sess);
/* The key of the TMGI index is the identity of the TMGI (MBS Service ID and PLMN), not the bytes of the
 * ogs_tmgi_t, which also hold the addresses of its strings: the expiration time is replaced when a TMGI is
 * refreshed, which would move a session to another key while it is in use. The hash keeps the pointer of the
 * key it is given, so the key lives in the list object it indexes. */
#define SMF_MBS_TMGI_KEY_LEN (OGS_MAX_MBS_SERVICE_ID_LEN + sizeof(ogs_plmn_id_t))
typedef struct smf_mbs_sess_by_tmgi_s {
    ogs_list_t list;    /* must stay first: the hash value is used as an ogs_list_t */
    uint8_t key[SMF_MBS_TMGI_KEY_LEN];
} smf_mbs_sess_by_tmgi_t;
static void smf_mbs_tmgi_key(const ogs_tmgi_t *tmgi, uint8_t key[SMF_MBS_TMGI_KEY_LEN]);

static void smf_mbs_sessions_by_ssm_add_mbs_sess(smf_mbs_sess_t *mbs_sess);
static void smf_mbs_sessions_by_ssm_remove_mbs_sess(smf_mbs_sess_t *mbs_sess);
static void *smf_mbs_sessions_by_ssm_key(ogs_ssm_t *ssm, int *klen);

static bool smf_mbs_sess_list_service_areas_overlap(ogs_list_t *mbs_sess_list, smf_mbs_sess_t *mbs_session);
static bool smf_mbs_sess_service_areas_overlap(smf_mbs_sess_t *a, smf_mbs_sess_t *b);

static bool smf_tac_equal(const char *a, const char *b);
static bool smf_tai_equal(const ogs_tai_t *a, const ogs_tai_t *b);
static bool smf_ncgi_equal(const ogs_ncgi_t *a, const ogs_ncgi_t *b);

const char smf_mbs_sess_multicast_state_configured[] = "Configured";
const char smf_mbs_sess_multicast_state_active[] = "Active";
const char smf_mbs_sess_multicast_state_inactive[] = "Inactive";

int smf_ctf_config_init(smf_ctf_config_t *ctf_config)
{
    ctf_config->enabled = SMF_CTF_ENABLED_AUTO;
    return OGS_OK;
}

/* Shall Gy session be used according to policy and state? 1: yes, 0: no, -1: reject */
int smf_use_gy_iface(void)
{
    switch (smf_self()->ctf_config.enabled) {
    case SMF_CTF_ENABLED_AUTO:
        return ogs_diam_is_relay_or_app_advertised(
                OGS_DIAM_GY_APPLICATION_ID) ? 1 : 0;
    case SMF_CTF_ENABLED_YES:
        return ogs_diam_is_relay_or_app_advertised(
                OGS_DIAM_GY_APPLICATION_ID) ? 1 : -1;
    case SMF_CTF_ENABLED_NO:
        return 0;
    default:
        return -1;
    }
}

void smf_context_init(void)
{
    ogs_assert(context_initialized == 0);

    /* Initial FreeDiameter Config */
    memset(&g_diam_conf, 0, sizeof(ogs_diam_config_t));

    /* Initialize SMF context */
    memset(&self, 0, sizeof(smf_context_t));
    smf_ctf_config_init(&self.ctf_config);
    self.mbs_accept_foreign_tmgi = true;
    self.mbs_area_session_id_first = 1;
    self.mbs_area_session_id_last = UINT16_MAX;
    self.mbs_tmgi_validity = OGS_DEFAULT_EXPIRATION_TIME_VALIDITY;
    self.diam_config = &g_diam_conf;
    ogs_cpystrn(self.iptv.mld_rule, "mld", sizeof(self.iptv.mld_rule));

    ogs_log_install_domain(&__ogs_ngap_domain, "ngap", ogs_core()->log.level);
    ogs_log_install_domain(&__ogs_nas_domain, "nas", ogs_core()->log.level);
    ogs_log_install_domain(&__ogs_diam_domain, "diam", ogs_core()->log.level);
    ogs_log_install_domain(&__smf_log_domain, "smf", ogs_core()->log.level);
    ogs_log_install_domain(&__gsm_log_domain, "gsm", ogs_core()->log.level);

    ogs_pool_init(&smf_gtp_node_pool, ogs_app()->pool.nf);
    ogs_pool_init(&smf_ue_pool, ogs_global_conf()->max.ue);
    ogs_pool_init(&smf_bearer_pool, ogs_app()->pool.bearer);
    ogs_pool_init(&smf_pf_pool,
            ogs_app()->pool.bearer * OGS_MAX_NUM_OF_FLOW_IN_BEARER);

    ogs_pool_init(&smf_sess_pool, ogs_app()->pool.sess);
    /* the MBS sessions take their CP F-SEID from the same pool */
    ogs_pool_init(&smf_n4_seid_pool,
            ogs_app()->pool.sess + ogs_global_conf()->max.mbs.mbs_sessions * SMF_MBS_MAX_NUM_OF_UPF);
    ogs_pool_random_id_generate(&smf_n4_seid_pool);

    /* TS 23.003 V18.8.0 clause 30.2: "MBS Service ID consists of a 6-digit fixed-length hexadecimal number
     * between 000000 and FFFFFF." A TMGI pool larger than that cannot be given distinct identifiers. */
    if (ogs_global_conf()->max.mbs.tmgis > (uint64_t)OGS_MAX_MBS_SERVICE_ID + 1) {
        ogs_fatal("max.mbs.tmgis[%" PRIu64 "] exceeds the %u MBS Service IDs a TMGI can carry",
                ogs_global_conf()->max.mbs.tmgis, OGS_MAX_MBS_SERVICE_ID + 1);
        ogs_assert_if_reached();
    }

    ogs_pool_init(&tmgi_pool, ogs_global_conf()->max.mbs.tmgis);
    ogs_list_init(&self.tmgi_list);
    ogs_pool_init(&smf_mbs_sess_pool, ogs_global_conf()->max.mbs.mbs_sessions);
    ogs_list_init(&self.smf_mbs_sess_list);
    ogs_list_init(&self.mbs_fsa_id_list);

    self.supi_hash = ogs_hash_make();
    ogs_assert(self.supi_hash);
    self.imsi_hash = ogs_hash_make();
    ogs_assert(self.imsi_hash);
    self.smf_n4_seid_hash = ogs_hash_make();
    ogs_assert(self.smf_n4_seid_hash);
    self.smf_n4mb_seid_hash = ogs_hash_make();
    ogs_assert(self.smf_n4mb_seid_hash);
    self.ipv4_hash = ogs_hash_make();
    ogs_assert(self.ipv4_hash);
    self.ipv6_hash = ogs_hash_make();
    ogs_assert(self.ipv6_hash);
    self.n1n2message_hash = ogs_hash_make();
    ogs_assert(self.n1n2message_hash);
    self.smf_mbs_sessions_by_ssm = ogs_hash_make();
    ogs_assert(self.smf_mbs_sessions_by_ssm);
    self.smf_mbs_sessions_by_tmgi = ogs_hash_make();
    ogs_assert(self.smf_mbs_sessions_by_tmgi);

    ogs_sbi_restart_set_cb(smf_mbs_nf_restarted);

    context_initialized = 1;
}

void smf_context_final(void)
{
    int i;

    ogs_gtp_node_t *gnode = NULL, *next_gnode = NULL;
    ogs_assert(context_initialized == 1);

    smf_ue_remove_all();
    smf_mbs_context_copy_final();
    smf_mbs_ngran_restoration_remove_all();
    smf_mbs_sess_remove_all();
    smf_mbs_context_retry_final();
    smf_mbs_amf_change_final();
    smf_tmgi_remove_all();
    smf_tmgi_expiry_final();
    smf_mbs_nrf_final();
    smf_mbs_redirect_final();
    smf_mbs_qos_final();
    smf_mbs_pcf_final();
    smf_mbs_upf_final();
    smf_mbs_upf_nrf_final();
    smf_pdu_charging_final();
    ogs_mbs_service_area_free(self.mbs_service_area);
    self.mbs_service_area = NULL;

    if (self.nid) {
        ogs_free(self.nid);
        self.nid = NULL;
    }

    {
        smf_mbs_fsa_id_t *fsa_id = NULL, *next_fsa_id = NULL;

        ogs_list_for_each_safe(&self.mbs_fsa_id_list, next_fsa_id, fsa_id) {
            ogs_list_remove(&self.mbs_fsa_id_list, fsa_id);
            ogs_free(fsa_id);
        }
    }

    ogs_assert(self.supi_hash);
    ogs_hash_destroy(self.supi_hash);
    ogs_assert(self.imsi_hash);
    ogs_hash_destroy(self.imsi_hash);
    ogs_assert(self.smf_n4_seid_hash);
    ogs_hash_destroy(self.smf_n4_seid_hash);
    ogs_assert(self.smf_n4mb_seid_hash);
    ogs_hash_destroy(self.smf_n4mb_seid_hash);
    ogs_assert(self.ipv4_hash);
    ogs_hash_destroy(self.ipv4_hash);
    ogs_assert(self.ipv6_hash);
    ogs_hash_destroy(self.ipv6_hash);
    ogs_assert(self.n1n2message_hash);
    ogs_hash_destroy(self.n1n2message_hash);
    smf_mbs_sess_list_hash_destroy(self.smf_mbs_sessions_by_ssm);
    smf_mbs_sess_list_hash_destroy(self.smf_mbs_sessions_by_tmgi);

    ogs_pool_final(&smf_ue_pool);
    ogs_pool_final(&smf_bearer_pool);
    ogs_pool_final(&smf_pf_pool);

    ogs_pool_final(&smf_sess_pool);
    ogs_pool_final(&smf_n4_seid_pool);

    ogs_pool_final(&smf_mbs_sess_pool);
    ogs_pool_final(&tmgi_pool);

    ogs_list_for_each_entry_safe(&self.sgw_s5c_list, next_gnode, gnode, node) {
        smf_gtp_node_t *smf_gnode = gnode->data_ptr;
        ogs_assert(smf_gnode);
        smf_gtp_node_free(smf_gnode);
        ogs_gtp_node_remove(&self.sgw_s5c_list, gnode);
    }

    for (i = 0; i < self.num_of_p_cscf; i++)
        ogs_free(self.p_cscf[i]);
    for (i = 0; i < self.num_of_p_cscf6; i++)
        ogs_free(self.p_cscf6[i]);

    ogs_pool_final(&smf_gtp_node_pool);

    context_initialized = 0;
}

smf_context_t *smf_self(void)
{
    return &self;
}

bool smf_context_have_matching_mbs_session_id(smf_mbs_sess_t *mbs_session)
{
    if (mbs_session->mbs_session_id.is_tmgi) {
        void *key;
        int klen;

        ogs_debug("Checking MBS Session ID TMGI");
        uint8_t tmgi_key[SMF_MBS_TMGI_KEY_LEN];
        smf_mbs_tmgi_key(mbs_session->mbs_session_id.tmgi, tmgi_key);
        key = tmgi_key;
        klen = sizeof(tmgi_key);
        {
            ogs_list_t *mbs_sess_list = (ogs_list_t*)ogs_hash_get(self.smf_mbs_sessions_by_tmgi, key, klen);
            ogs_debug("Found %i sessions matching TMGI", mbs_sess_list?ogs_list_count(mbs_sess_list):0);
            if (smf_mbs_sess_list_service_areas_overlap(mbs_sess_list, mbs_session)) return true;
        }
    }

    if (mbs_session->mbs_session_id.is_ssm) {
        void *key;
        int klen;
        ogs_debug("Checking MBS Session ID SSM");
        key = smf_mbs_sessions_by_ssm_key(mbs_session->mbs_session_id.ssm, &klen);
        if (key) {
            ogs_list_t *mbs_sess_list = (ogs_list_t*)ogs_hash_get(self.smf_mbs_sessions_by_ssm, key, klen);
            ogs_debug("Found %i sessions matching SSM", mbs_sess_list?ogs_list_count(mbs_sess_list):0);
            if (smf_mbs_sess_list_service_areas_overlap(mbs_sess_list, mbs_session)) return true;
        }
    }

    return false;
}

static int smf_context_prepare(void)
{
    self.diam_config->cnf_port = DIAMETER_PORT;
    self.diam_config->cnf_port_tls = DIAMETER_SECURE_PORT;

    return OGS_OK;
}

static int smf_context_validation(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;

    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);

    if (self.dns[0] == NULL && self.dns6[0] == NULL) {
        ogs_error("No smf.dns in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    if (ogs_list_first(&ogs_gtp_self()->gtpu_list) == NULL) {
        ogs_error("No smf.gtpu.address in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    if (ogs_list_first(&ogs_pfcp_self()->subnet_list) == NULL) {
        ogs_error("No smf.session.subnet: in '%s'", ogs_app()->file);
        return OGS_ERROR;
    }
    if (!smf_mbs_redirect_config_is_valid())
        return OGS_ERROR;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        int i;
        ogs_sbi_smf_info_t *smf_info = &nf_info->smf;
        ogs_assert(smf_info);

        if (smf_info->num_of_slice == 0) {
            ogs_error("CHECK CONFIGURATION: No S-NSSAI in smfInfo");
            return OGS_ERROR;
        }

        for (i = 0; i < smf_info->num_of_slice; i++) {
            if (smf_info->slice[i].num_of_dnn == 0) {
                ogs_error("CHECK CONFIGURATION: No DNN in SST[%d] SD[0x%x]",
                            smf_info->slice[i].s_nssai.sst,
                            smf_info->slice[i].s_nssai.sd.v);
                return OGS_ERROR;
            }
        }
        for (i = 0; i < smf_info->num_of_nr_tai_range; i++) {
            if (smf_info->nr_tai_range[i].num_of_tac_range == 0) {
                ogs_error("CHECK CONFIGURATION: No TacRange in "
                        "MCC[%d] MNC[0x%x]",
                    ogs_plmn_id_mcc(&smf_info->nr_tai[i].plmn_id),
                    ogs_plmn_id_mnc(&smf_info->nr_tai[i].plmn_id));
                return OGS_ERROR;
            }
        }
    }

    if (self.security_indication.integrity_protection_indication ||
        self.security_indication.confidentiality_protection_indication) {
        if (!self.security_indication.integrity_protection_indication ||
            !self.security_indication.confidentiality_protection_indication) {
            ogs_error("Invalid security_indication [%s,%s]",
                self.security_indication.integrity_protection_indication ?
                self.security_indication.integrity_protection_indication :
                "No integrity_protection_indication",
                self.security_indication.confidentiality_protection_indication ?
                self.security_indication.confidentiality_protection_indication :
                "No confidentiality_protection_indication");
            return OGS_ERROR;
        }
        if (smf_integrity_protection_indication_value2enum(
            self.security_indication.integrity_protection_indication) < 0) {
            ogs_error("Invalid integrity_protection_indication [%s]",
                self.security_indication.integrity_protection_indication);
            return OGS_ERROR;
        }
        if (smf_confidentiality_protection_indication_value2enum(
            self.security_indication.
            confidentiality_protection_indication) < 0) {
            ogs_error("Invalid confidentiality_protection_indication [%s]",
                self.security_indication.confidentiality_protection_indication);
            return OGS_ERROR;
        }
    }

    if (self.security_indication.maximum_integrity_protected_data_rate_uplink) {
        NGAP_IntegrityProtectionIndication_t integrityProtectionIndication;
        if (smf_maximum_integrity_protected_data_rate_uplink_value2enum(
                self.security_indication.
                    maximum_integrity_protected_data_rate_uplink) < 0) {
            ogs_error("Invalid "
                "maximum_integrity_protected_data_rate_uplink [%s]",
                self.security_indication.
                    maximum_integrity_protected_data_rate_uplink);
            return OGS_ERROR;
        }
        integrityProtectionIndication =
            smf_integrity_protection_indication_value2enum(
                self.security_indication.integrity_protection_indication);
        if (integrityProtectionIndication ==
                NGAP_IntegrityProtectionIndication_required ||
            integrityProtectionIndication ==
                NGAP_IntegrityProtectionIndication_preferred) {
        } else {
            ogs_error("Invalid security_indication [%s:UL-%s]",
                self.security_indication.integrity_protection_indication ?
                self.security_indication.integrity_protection_indication :
                "No integrity_protection_indication",
                self.security_indication.
                    maximum_integrity_protected_data_rate_uplink ?
                self.security_indication.
                    maximum_integrity_protected_data_rate_uplink :
                "No integrity_protection_indication");
            return OGS_ERROR;
        }
    }

    if (self.security_indication.maximum_integrity_protected_data_rate_downlink) {
        if (smf_maximum_integrity_protected_data_rate_downlink_value2enum(
                self.security_indication.
                    maximum_integrity_protected_data_rate_downlink) < 0) {
            ogs_error("Invalid "
                "maximum_integrity_protected_data_rate_downlink [%s]",
                self.security_indication.
                    maximum_integrity_protected_data_rate_downlink);
            return OGS_ERROR;
        }
        if (!self.security_indication.
                maximum_integrity_protected_data_rate_uplink) {
            ogs_error("No maximum_integrity_protected_data_rate_uplink");
            return OGS_ERROR;
        }
    }

    return OGS_OK;
}

int smf_context_parse_config(void)
{
    int rv;
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
    int idx = 0;

    document = ogs_app()->document;
    ogs_assert(document);

    rv = smf_context_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if ((!strcmp(root_key, "smf")) &&
            (idx++ == ogs_app()->config_section_id)) {
            ogs_yaml_iter_t smf_iter;
            ogs_yaml_iter_recurse(&root_iter, &smf_iter);
            while (ogs_yaml_iter_next(&smf_iter)) {
                const char *smf_key = ogs_yaml_iter_key(&smf_iter);
                ogs_assert(smf_key);
                if (!strcmp(smf_key, "freeDiameter")) {
                    yaml_node_t *node =
                        yaml_document_get_node(document, smf_iter.pair->value);
                    ogs_assert(node);
                    if (node->type == YAML_SCALAR_NODE) {
                        self.diam_conf_path = ogs_yaml_iter_value(&smf_iter);
                    } else if (node->type == YAML_MAPPING_NODE) {
                        ogs_yaml_iter_t fd_iter;
                        ogs_yaml_iter_recurse(&smf_iter, &fd_iter);

                        while (ogs_yaml_iter_next(&fd_iter)) {
                            const char *fd_key = ogs_yaml_iter_key(&fd_iter);
                            ogs_assert(fd_key);
                            if (!strcmp(fd_key, "identity")) {
                                self.diam_config->cnf_diamid =
                                    ogs_yaml_iter_value(&fd_iter);
                            } else if (!strcmp(fd_key, "realm")) {
                                self.diam_config->cnf_diamrlm =
                                    ogs_yaml_iter_value(&fd_iter);
                            } else if (!strcmp(fd_key, "port")) {
                                const char *v = ogs_yaml_iter_value(&fd_iter);
                                if (v) self.diam_config->cnf_port = atoi(v);
                            } else if (!strcmp(fd_key, "sec_port")) {
                                const char *v = ogs_yaml_iter_value(&fd_iter);
                                if (v) self.diam_config->cnf_port_tls = atoi(v);
                            } else if (!strcmp(fd_key, "listen_on")) {
                                self.diam_config->cnf_addr =
                                    ogs_yaml_iter_value(&fd_iter);
                            } else if (!strcmp(fd_key, "no_fwd")) {
                                self.diam_config->cnf_flags.no_fwd =
                                    ogs_yaml_iter_bool(&fd_iter);
                            } else if (!strcmp(fd_key, "load_extension")) {
                                ogs_yaml_iter_t ext_array, ext_iter;
                                ogs_yaml_iter_recurse(&fd_iter, &ext_array);
                                do {
                                    const char *module = NULL;
                                    const char *conf = NULL;

                                    if (ogs_yaml_iter_type(&ext_array) ==
                                        YAML_MAPPING_NODE) {
                                        memcpy(&ext_iter, &ext_array,
                                                sizeof(ogs_yaml_iter_t));
                                    } else if (ogs_yaml_iter_type(&ext_array) ==
                                        YAML_SEQUENCE_NODE) {
                                        if (!ogs_yaml_iter_next(&ext_array))
                                            break;
                                        ogs_yaml_iter_recurse(
                                                &ext_array, &ext_iter);
                                    } else if (ogs_yaml_iter_type(&ext_array) ==
                                        YAML_SCALAR_NODE) {
                                        break;
                                    } else
                                        ogs_assert_if_reached();

                                    while (ogs_yaml_iter_next(&ext_iter)) {
                                        const char *ext_key =
                                            ogs_yaml_iter_key(&ext_iter);
                                        ogs_assert(ext_key);
                                        if (!strcmp(ext_key, "module")) {
                                            module = ogs_yaml_iter_value(
                                                    &ext_iter);
                                        } else if (!strcmp(ext_key, "conf")) {
                                            conf = ogs_yaml_iter_value(
                                                    &ext_iter);
                                        } else
                                            ogs_warn("unknown key `%s`",
                                                    ext_key);
                                    }

                                    if (module) {
                                        self.diam_config->
                                            ext[self.diam_config->num_of_ext].
                                                module = module;
                                        self.diam_config->
                                            ext[self.diam_config->num_of_ext].
                                                conf = conf;
                                        self.diam_config->num_of_ext++;
                                    }
                                } while (ogs_yaml_iter_type(&ext_array) ==
                                        YAML_SEQUENCE_NODE);
                            } else if (!strcmp(fd_key, "connect")) {
                                ogs_yaml_iter_t conn_array, conn_iter;
                                ogs_yaml_iter_recurse(&fd_iter, &conn_array);
                                do {
                                    const char *identity = NULL;
                                    const char *addr = NULL;
                                    uint16_t port = 0;
                                    int tc_timer = 0;

                                    if (ogs_yaml_iter_type(&conn_array) ==
                                        YAML_MAPPING_NODE) {
                                        memcpy(&conn_iter, &conn_array,
                                                sizeof(ogs_yaml_iter_t));
                                    } else if (ogs_yaml_iter_type(
                                        &conn_array) == YAML_SEQUENCE_NODE) {
                                        if (!ogs_yaml_iter_next(&conn_array))
                                            break;
                                        ogs_yaml_iter_recurse(&conn_array,
                                                &conn_iter);
                                    } else if (ogs_yaml_iter_type(
                                            &conn_array) == YAML_SCALAR_NODE) {
                                        break;
                                    } else
                                        ogs_assert_if_reached();

                                    while (ogs_yaml_iter_next(&conn_iter)) {
                                        const char *conn_key =
                                            ogs_yaml_iter_key(&conn_iter);
                                        ogs_assert(conn_key);
                                        if (!strcmp(conn_key, "identity")) {
                                            identity =
                                                ogs_yaml_iter_value(&conn_iter);
                                        } else if (!strcmp(conn_key,
                                                    "address")) {
                                            addr =
                                                ogs_yaml_iter_value(&conn_iter);
                                        } else if (!strcmp(conn_key, "port")) {
                                            const char *v =
                                                ogs_yaml_iter_value(&conn_iter);
                                            if (v) port = atoi(v);
                                        } else if (!strcmp(conn_key, "tc_timer")) {
                                            const char *v =
                                                ogs_yaml_iter_value(&conn_iter);
                                            if (v) tc_timer = atoi(v);
                                        } else
                                            ogs_warn("unknown key `%s`",
                                                    conn_key);
                                    }

                                    if (identity && addr) {
                                        self.diam_config->
                                            conn[self.diam_config->num_of_conn].
                                                identity = identity;
                                        self.diam_config->
                                            conn[self.diam_config->num_of_conn].
                                                addr = addr;
                                        self.diam_config->
                                            conn[self.diam_config->num_of_conn].
                                                port = port;
                                        self.diam_config->
                                            conn[self.diam_config->num_of_conn].
                                                tc_timer = tc_timer;
                                        self.diam_config->num_of_conn++;
                                    }
                                } while (ogs_yaml_iter_type(&conn_array) ==
                                        YAML_SEQUENCE_NODE);
                            } else if (!strcmp(fd_key, "tc_timer")) {
                                const char *v = ogs_yaml_iter_value(&fd_iter);
                                if (v) self.diam_config->cnf_timer_tc = atoi(v);
                            } else
                                ogs_warn("unknown key `%s`", fd_key);
                        }
                    }
                } else if (!strcmp(smf_key, "ctf")) {
                    ogs_yaml_iter_t ctf_iter;
                    yaml_node_t *node =
                        yaml_document_get_node(document, smf_iter.pair->value);
                    ogs_assert(node);
                    ogs_assert(node->type == YAML_MAPPING_NODE);
                    ogs_yaml_iter_recurse(&smf_iter, &ctf_iter);
                    while (ogs_yaml_iter_next(&ctf_iter)) {
                        const char *ctf_key = ogs_yaml_iter_key(&ctf_iter);
                        ogs_assert(ctf_key);
                        if (!strcmp(ctf_key, "enabled")) {
                            yaml_node_t *ctf_node = yaml_document_get_node(
                                    document, ctf_iter.pair->value);
                            ogs_assert(ctf_node->type == YAML_SCALAR_NODE);
                            const char* enabled =
                                ogs_yaml_iter_value(&ctf_iter);
                            if (!strcmp(enabled, "auto"))
                                self.ctf_config.enabled = SMF_CTF_ENABLED_AUTO;
                            else if (!strcmp(enabled, "yes"))
                                self.ctf_config.enabled = SMF_CTF_ENABLED_YES;
                            else if (!strcmp(enabled, "no"))
                                self.ctf_config.enabled = SMF_CTF_ENABLED_NO;
                            else
                                ogs_warn("unknown 'enabled' value `%s`",
                                        enabled);
                        } else
                            ogs_warn("unknown key `%s`", ctf_key);
                    }
                } else if (!strcmp(smf_key, "gtpc")) {
                    /* handle config in gtp library */
                } else if (!strcmp(smf_key, "gtpu")) {
                    /* handle config in gtp library */
                } else if (!strcmp(smf_key, "dns")) {
                    ogs_yaml_iter_t dns_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &dns_iter);
                    ogs_assert(ogs_yaml_iter_type(&dns_iter) !=
                        YAML_MAPPING_NODE);

                    do {
                        const char *v = NULL;

                        if (ogs_yaml_iter_type(&dns_iter) ==
                                YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&dns_iter))
                                break;
                        }

                        v = ogs_yaml_iter_value(&dns_iter);
                        if (v && strlen(v)) {
                            ogs_ipsubnet_t ipsub;
                            rv = ogs_ipsubnet(&ipsub, v, NULL);
                            ogs_assert(rv == OGS_OK);

                            if (ipsub.family == AF_INET) {
                                if (self.dns[0] && self.dns[1])
                                    ogs_warn("Ignore DNS : %s", v);
                                else if (self.dns[0]) self.dns[1] = v;
                                else self.dns[0] = v;
                            }
                            else if (ipsub.family == AF_INET6) {
                                if (self.dns6[0] && self.dns6[1])
                                    ogs_warn("Ignore DNS : %s", v);
                                else if (self.dns6[0]) self.dns6[1] = v;
                                else self.dns6[0] = v;
                            } else
                                ogs_warn("Ignore DNS : %s", v);
                        }

                    } while (ogs_yaml_iter_type(&dns_iter) ==
                                YAML_SEQUENCE_NODE);
                } else if (!strcmp(smf_key, "mtu")) {
                    ogs_assert(ogs_yaml_iter_type(&smf_iter) !=
                            YAML_SCALAR_NODE);
                    self.mtu = atoi(ogs_yaml_iter_value(&smf_iter));
                    ogs_assert(self.mtu);
                } else if (!strcmp(smf_key, "p-cscf")) {
                    ogs_yaml_iter_t p_cscf_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &p_cscf_iter);
                    ogs_assert(ogs_yaml_iter_type(&p_cscf_iter) !=
                            YAML_MAPPING_NODE);

                    self.num_of_p_cscf = 0;
                    self.num_of_p_cscf6 = 0;
                    do {
                        const char *v = NULL;
                        ogs_sockaddr_t *resolved_list = NULL;
                        ogs_sockaddr_t *cur = NULL;
                        char buf[OGS_ADDRSTRLEN];
                        int res;

                        if (ogs_yaml_iter_type(&p_cscf_iter) ==
                                YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&p_cscf_iter))
                                break;
                        }
                        v = ogs_yaml_iter_value(&p_cscf_iter);
                        if (!v) {
                            ogs_error("No value for P-CSCF in configuration");
                            continue;
                        }

                        /* Use the new API to resolve IP or FQDN
                         * into one or more addresses */
                        res = ogs_sockaddr_from_ip_or_fqdn(
                                &resolved_list, AF_UNSPEC, v, 0);
                        if (res != OGS_OK || !resolved_list) {
                            ogs_error("Failed to resolve P-CSCF address: %s",
                                    v);
                            continue; /* Skip this entry and move to the next */
                        }

                        /* Iterate through all resolved addresses
                         * and store them */
                        for (cur = resolved_list; cur; cur = cur->next) {
                            if (cur->ogs_sa_family == AF_INET) {
                                if (self.num_of_p_cscf < MAX_NUM_OF_P_CSCF) {
                                    self.p_cscf[self.num_of_p_cscf++] =
                                        ogs_ipstrdup(cur);
                                } else {
                                    ogs_warn("Ignore P-CSCF IPv4 "
                                            "(max %d reached): %s",
                                             MAX_NUM_OF_P_CSCF,
                                             OGS_ADDR(cur, buf));
                                }
                            } else if (cur->ogs_sa_family == AF_INET6) {
                                if (self.num_of_p_cscf6 < MAX_NUM_OF_P_CSCF) {
                                    self.p_cscf6[self.num_of_p_cscf6++] =
                                        ogs_ipstrdup(cur);
                                } else {
                                    ogs_warn("Ignore P-CSCF IPv6 "
                                            "(max %d reached): %s",
                                             MAX_NUM_OF_P_CSCF,
                                             OGS_ADDR(cur, buf));
                                }
                            }
                        }
                        /* free the linked list */
                        ogs_freeaddrinfo(resolved_list);

                    } while (ogs_yaml_iter_type(&p_cscf_iter) ==
                            YAML_SEQUENCE_NODE);

                } else if (!strcmp(smf_key, "info")) {
                    ogs_sbi_nf_instance_t *nf_instance = NULL;

                    ogs_yaml_iter_t info_array, info_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &info_array);

                    nf_instance = ogs_sbi_self()->nf_instance;
                    ogs_assert(nf_instance);

                    do {
                        ogs_sbi_nf_info_t *nf_info = NULL;
                        ogs_sbi_smf_info_t *smf_info = NULL;

                        if (ogs_yaml_iter_type(&info_array) ==
                                YAML_MAPPING_NODE) {
                            memcpy(&info_iter, &info_array,
                                    sizeof(ogs_yaml_iter_t));
                        } else if (ogs_yaml_iter_type(&info_array) ==
                                    YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&info_array))
                                break;
                            ogs_yaml_iter_recurse(&info_array, &info_iter);
                        } else if (ogs_yaml_iter_type(&info_array) ==
                                    YAML_SCALAR_NODE) {
                            break;
                        } else
                            ogs_assert_if_reached();

                        nf_info = ogs_sbi_nf_info_add(
                                    &nf_instance->nf_info_list,
                                        OpenAPI_nf_type_SMF);
                        ogs_assert(nf_info);

                        smf_info = &nf_info->smf;
                        ogs_assert(smf_info);

                        while (ogs_yaml_iter_next(&info_iter)) {
                            const char *info_key =
                                ogs_yaml_iter_key(&info_iter);
                            ogs_assert(info_key);
                            if (!strcmp(info_key, "s_nssai")) {
                                int num_of_slice = 0;

                                ogs_yaml_iter_t s_nssai_array, s_nssai_iter;
                                ogs_yaml_iter_recurse(&info_iter,
                                        &s_nssai_array);
                                do {
                                    ogs_s_nssai_t *s_nssai = NULL;
                                    const char *sst = NULL, *sd = NULL;
                                    int num_of_dnn = 0;
                                    const char *dnn[OGS_MAX_NUM_OF_DNN];

                                    ogs_assert(num_of_slice <
                                            OGS_MAX_NUM_OF_SLICE);
                                    s_nssai = &smf_info->slice[num_of_slice].
                                            s_nssai;
                                    ogs_assert(s_nssai);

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

                                    while (ogs_yaml_iter_next(&s_nssai_iter)) {
                                        const char *s_nssai_key =
                                            ogs_yaml_iter_key(&s_nssai_iter);
                                        ogs_assert(s_nssai_key);
                                        if (!strcmp(s_nssai_key, "sst")) {
                                            sst = ogs_yaml_iter_value(
                                                    &s_nssai_iter);
                                        } else if (!strcmp(s_nssai_key, "sd")) {
                                            sd = ogs_yaml_iter_value(
                                                    &s_nssai_iter);
                                        } else if (!strcmp(s_nssai_key,
                                                    "dnn")) {
                                            ogs_yaml_iter_t dnn_iter;
                                            ogs_yaml_iter_recurse(&s_nssai_iter,
                                                    &dnn_iter);
                                            ogs_assert(ogs_yaml_iter_type(
                                                        &dnn_iter) !=
                                                        YAML_MAPPING_NODE);

                                            do {
                                                const char *v = NULL;

                                                if (ogs_yaml_iter_type(
                                                        &dnn_iter) ==
                                                        YAML_SEQUENCE_NODE) {
                                                    if (!ogs_yaml_iter_next(
                                                                &dnn_iter))
                                                        break;
                                                }

                                                v = ogs_yaml_iter_value(
                                                        &dnn_iter);
                                                if (v) {
                                                    ogs_assert(num_of_dnn <
                                                            OGS_MAX_NUM_OF_DNN);
                                                    dnn[num_of_dnn++] = v;
                                                }
                                            } while (ogs_yaml_iter_type(
                                                        &dnn_iter) ==
                                                        YAML_SEQUENCE_NODE);
                                        }
                                    }

                                    if (sst) {
                                        int i;

                                        s_nssai->sst = atoi(sst);
                                        if (sd)
                                            s_nssai->sd =
                                                ogs_uint24_from_string_hexadecimal(
                                                        (char*)sd);
                                        else
                                            s_nssai->sd.v =
                                                OGS_S_NSSAI_NO_SD_VALUE;

                                        ogs_assert(num_of_dnn <
                                                OGS_MAX_NUM_OF_DNN);

                                        for (i = 0; i < num_of_dnn; i++) {
                                            smf_info->slice[num_of_slice].
                                                dnn[i] = ogs_strdup(dnn[i]);
                                            ogs_assert(
                                                smf_info->slice[num_of_slice].
                                                    dnn[i]);
                                        }

                                        smf_info->slice[num_of_slice].
                                            num_of_dnn = num_of_dnn;

                                        num_of_slice++;
                                    }
                                } while (ogs_yaml_iter_type(&s_nssai_array) ==
                                        YAML_SEQUENCE_NODE);

                                smf_info->num_of_slice = num_of_slice;

                            } else if (!strcmp(info_key, "tai")) {
                                int num_of_nr_tai = 0;
                                int num_of_nr_tai_range = 0;

                                ogs_yaml_iter_t tai_array, tai_iter;
                                ogs_yaml_iter_recurse(&info_iter, &tai_array);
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
                                        const char *tai_key =
                                            ogs_yaml_iter_key(&tai_iter);
                                        ogs_assert(tai_key);
                                        if (!strcmp(tai_key, "plmn_id")) {
                                            ogs_yaml_iter_t plmn_id_iter;

                                            ogs_yaml_iter_recurse(
                                                    &tai_iter, &plmn_id_iter);
                                            while (ogs_yaml_iter_next(
                                                        &plmn_id_iter)) {
                                                const char *plmn_id_key =
                                                    ogs_yaml_iter_key(
                                                            &plmn_id_iter);
                                                ogs_assert(plmn_id_key);
                                                if (!strcmp(plmn_id_key,
                                                            "mcc")) {
                                                    mcc = ogs_yaml_iter_value(
                                                            &plmn_id_iter);
                                                } else if (!strcmp(plmn_id_key,
                                                            "mnc")) {
                                                    mnc = ogs_yaml_iter_value(
                                                            &plmn_id_iter);
                                                }
                                            }
                                        } else if (!strcmp(tai_key, "tac")) {
                                            ogs_yaml_iter_t tac_iter;
                                            ogs_yaml_iter_recurse(&tai_iter,
                                                    &tac_iter);
                                            ogs_assert(ogs_yaml_iter_type(
                                                    &tac_iter) !=
                                                        YAML_MAPPING_NODE);
                                            do {
                                                char *v = NULL;
                                                char *low = NULL, *high = NULL;

                                                if (ogs_yaml_iter_type(
                                                        &tac_iter) ==
                                                        YAML_SEQUENCE_NODE) {
                                                    if (!ogs_yaml_iter_next(
                                                                &tac_iter))
                                                        break;
                                                }

                                                v = (char *)ogs_yaml_iter_value(
                                                            &tac_iter);
                                                if (v) {
                                                    low = strsep(&v, "-");
                                                    if (low && strlen(low) == 0)
                                                        low = NULL;

                                                    high = v;
                                                    if (high &&
                                                            strlen(high) == 0)
                                                        high = NULL;

                                                    if (low) {
                                                        ogs_assert(num_of_tac <
                                                            OGS_MAX_NUM_OF_TAI);
                                                        start[num_of_tac].v =
                                                            atoi(low);
                                                        if (high) {
                                                            end[num_of_tac].v =
                                                                atoi(high);
                                                            if (end[num_of_tac].
                                                                    v <
                                                                start[
                                                                    num_of_tac].
                                                                    v)
                                                                ogs_error(
                                                                "Invalid TAI "
                                                                "range: LOW:%s,"
                                                                "HIGH:%s",
                                                                    low, high);
                                                            else
                                                                num_of_tac++;
                                                        } else {
                                                            end[num_of_tac].v =
                                                                start[
                                                                num_of_tac].v;
                                                            num_of_tac++;
                                                        }
                                                    }
                                                }
                                            } while (
                                                ogs_yaml_iter_type(&tac_iter) ==
                                                    YAML_SEQUENCE_NODE);

                                        } else
                                            ogs_warn("unknown key `%s`",
                                                    tai_key);
                                    }

                                    if (mcc && mnc && num_of_tac) {
                                        int tac, num_of_tac_range = 0;
                                        for (tac = 0; tac < num_of_tac; tac++) {
                                            ogs_assert(end[tac].v >=
                                                    start[tac].v);
                                            if (start[tac].v == end[tac].v) {
                                                ogs_assert(num_of_nr_tai <
                                                        OGS_MAX_NUM_OF_TAI);
                                                ogs_plmn_id_build(
                                                    &smf_info->nr_tai[
                                                        num_of_nr_tai].plmn_id,
                                                    atoi(mcc), atoi(mnc),
                                                    strlen(mnc));
                                                smf_info->nr_tai[num_of_nr_tai].
                                                    tac.v = start[tac].v;
                                                num_of_nr_tai++;
                                            } else if (start[tac].v <
                                                    end[tac].v) {
                                                ogs_assert(num_of_nr_tai_range <
                                                        OGS_MAX_NUM_OF_TAI);
                                                ogs_assert(num_of_tac_range <
                                                        OGS_MAX_NUM_OF_TAI);
                                                smf_info->nr_tai_range[
                                                    num_of_nr_tai_range].
                                                    start[num_of_tac_range].v =
                                                        start[tac].v;
                                                smf_info->nr_tai_range[
                                                    num_of_nr_tai_range].
                                                    end[num_of_tac_range].v =
                                                    end[tac].v;
                                                num_of_tac_range++;
                                            }
                                        }
                                        if (num_of_tac_range) {
                                            ogs_plmn_id_build(
                                                &smf_info->nr_tai_range[
                                                num_of_nr_tai_range].plmn_id,
                                                atoi(mcc), atoi(mnc),
                                                strlen(mnc));
                                            smf_info->nr_tai_range[
                                                num_of_nr_tai_range].
                                                num_of_tac_range =
                                                num_of_tac_range;
                                            num_of_nr_tai_range++;
                                        }
                                    } else {
                                        ogs_warn("Ignore tai : mcc(%p), "
                                                "mnc(%p), num_of_tac(%d)",
                                                mcc, mnc, num_of_tac);
                                    }
                                } while (ogs_yaml_iter_type(&tai_array) ==
                                        YAML_SEQUENCE_NODE);

                                smf_info->num_of_nr_tai = num_of_nr_tai;
                                smf_info->num_of_nr_tai_range =
                                    num_of_nr_tai_range;
                            } else
                                ogs_warn("unknown key `%s`", info_key);
                        }
                    } while (ogs_yaml_iter_type(&info_array) ==
                            YAML_SEQUENCE_NODE);

                } else if (!strcmp(smf_key, "security_indication")) {
                    ogs_yaml_iter_t security_indication_iter;
                    ogs_yaml_iter_recurse(
                            &smf_iter, &security_indication_iter);
                    while (ogs_yaml_iter_next(&security_indication_iter)) {
                        const char *security_indication_key =
                            ogs_yaml_iter_key(&security_indication_iter);
                        ogs_assert(security_indication_key);
                        if (!strcmp(security_indication_key,
                            "integrity_protection_indication")) {
                            self.security_indication.
                                integrity_protection_indication =
                                    ogs_yaml_iter_value(
                                        &security_indication_iter);
                        } else if (!strcmp(security_indication_key,
                            "confidentiality_protection_indication")) {
                            self.security_indication.
                                confidentiality_protection_indication =
                                    ogs_yaml_iter_value(
                                            &security_indication_iter);
                        } else if (!strcmp(security_indication_key,
                            "maximum_integrity_protected_data_rate_uplink")) {
                            self.security_indication.
                                maximum_integrity_protected_data_rate_uplink =
                                    ogs_yaml_iter_value(
                                            &security_indication_iter);
                        } else if (!strcmp(security_indication_key,
                            "maximum_integrity_protected_data_rate_downlink")) {
                            self.security_indication.
                                maximum_integrity_protected_data_rate_downlink =
                                    ogs_yaml_iter_value(
                                            &security_indication_iter);
                        }
                    }
                } else if (!strcmp(smf_key, "policy_features")) {
                    ogs_yaml_iter_t feature_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &feature_iter);
                    ogs_assert(ogs_yaml_iter_type(&feature_iter) !=
                        YAML_MAPPING_NODE);

                    do {
                        const char *v = NULL;
                        long n;

                        if (ogs_yaml_iter_type(&feature_iter) ==
                                YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&feature_iter))
                                break;
                        }

                        v = ogs_yaml_iter_value(&feature_iter);
                        n = v ? strtol(v, NULL, 10) : 0;
                        if (n >= 1 && n <= 64)
                            OGS_SBI_FEATURES_SET(self.extra_policy_features, n);
                        else if (n > 64 && n <= 128)
                            OGS_SBI_FEATURES_HI_SET(self.extra_policy_features_hi, n);
                        else if (v && strlen(v))
                            ogs_warn("Ignore policy_features [%s]", v);
                    } while (ogs_yaml_iter_type(&feature_iter) ==
                            YAML_SEQUENCE_NODE);
                } else if (!strcmp(smf_key, "serving")) {
                    /* handle config in app library */
                } else if (!strcmp(smf_key, "pfcp")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(smf_key, "upf")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(smf_key, "session")) {
                    /* handle config in pfcp library */
                } else if (!strcmp(smf_key, "default")) {
                    /* handle config in sbi library */
                } else if (!strcmp(smf_key, "sbi")) {
                    /* handle config in sbi library */
                } else if (!strcmp(smf_key, "nrf")) {
                    /* handle config in sbi library */
                } else if (!strcmp(smf_key, "scp")) {
                    /* handle config in sbi library */
                } else if (!strcmp(smf_key, "service_name")) {
                    /* handle config in sbi library */
                } else if (!strcmp(smf_key, "discovery")) {
                    /* handle config in sbi library */
                } else if (!strcmp(smf_key, "metrics")) {
                    /* handle config in metrics library */
                } else if (!strcmp(smf_key, "nid")) {
                    /* The NID of the SNPN this MB-SMF belongs to; TS 23.003 V18.8.0 cl. 12.7.1:
                     * "The NID shall consist of 11 hexadecimal digits". Absent for a PLMN. */
                    const char *nid = ogs_yaml_iter_value(&smf_iter);
                    if (!smf_nid_is_valid(nid)) {
                        ogs_error("`smf.nid` [%s] is not 11 hexadecimal digits",
                                nid ? nid : "");
                        return OGS_ERROR;
                    }
                    if (self.nid)
                        ogs_free(self.nid);
                    self.nid = ogs_strdup(nid);
                    ogs_assert(self.nid);
                } else if (!strcmp(smf_key, "maxResponseTime")) {
                    /* The maximum response time of a Namf_MBSBroadcast ContextCreate, which the MB-SMF may include
                     * (TS 29.518 V19.8.0 clause 5.6.2.2). No clause gives a default: it is the operator's, in seconds
                     * (DurationSec of TS 29.571). */
                    const char *value = ogs_yaml_iter_value(&smf_iter);
                    char *end = NULL;
                    long seconds = value ? strtol(value, &end, 10) : 0;

                    if (!value || !*value || *end || seconds <= 0 || seconds > INT_MAX) {
                        ogs_error("`smf.maxResponseTime` [%s] is not a positive number of seconds",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                    self.has_mbs_max_response_time = true;
                    self.mbs_max_response_time = (int)seconds;
                } else if (!strcmp(smf_key, "mbsFsaIds")) {
                    /* TS 23.247 V18.8.0 cl. 7.1.1.2 step 11: "if no MBS FSA ID(s) have been received, the MB-SMF
                     * selects MBS FSA ID(s) for the Broadcast MBS session based on local configuration." The
                     * clause names no format; this list, six hexadecimal digits each (TS 29.571 MbsFsaId), is the
                     * configuration: the MBS FSA IDs of a broadcast session whose Create request has none. */
                    ogs_yaml_iter_t ids_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &ids_iter);
                    if (ogs_yaml_iter_type(&ids_iter) == YAML_MAPPING_NODE) {
                        ogs_error("`smf.mbsFsaIds` is a list of MBS FSA IDs");
                        return OGS_ERROR;
                    }

                    do {
                        const char *id = NULL;

                        if (ogs_yaml_iter_type(&ids_iter) == YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&ids_iter))
                                break;
                        }

                        id = ogs_yaml_iter_value(&ids_iter);
                        if (!smf_mbs_fsa_id_configure(id)) {
                            ogs_error("`smf.mbsFsaIds` entry [%s] is not six hexadecimal digits, is repeated, or is "
                                    "more than %d", id ? id : "", SMF_MBS_MAX_FSA_IDS);
                            return OGS_ERROR;
                        }
                    } while (ogs_yaml_iter_type(&ids_iter) == YAML_SEQUENCE_NODE);
                } else if (!strcmp(smf_key, "mbsAcceptForeignTmgi")) {
                    /* TS 23.247 V19.3.0 clause 7.3.4: “an MB-SMF shall accept TMGIs allocated by other MB-SMF.” and TS 29.532 V19.3.0 clause 5.3.2.2.1: “For a location dependent broadcast MBS session, based on operator's policy, the MB-SMF shall accept a TMGI value allocated by another MB-SMF.”
                     * [Implementation-defined] Jaime (UPV): the policy is to accept them unless this key is `false`. */
                    const char *value = ogs_yaml_iter_value(&smf_iter);

                    if (!smf_mbs_foreign_tmgi_configure(value)) {
                        ogs_error("`smf.mbsAcceptForeignTmgi` [%s] is not true or false", value ? value : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsAreaSessionIdRange")) {
                    /* [Implementation-defined] Jaime (UPV): when several MB-SMFs serve the parts of a location dependent
                     * broadcast MBS session, no clause says how their Area Session IDs are different: each one has its
                     * own range. */
                    ogs_yaml_iter_t range_iter;
                    const char *start = NULL, *end = NULL;

                    ogs_yaml_iter_recurse(&smf_iter, &range_iter);
                    while (ogs_yaml_iter_type(&range_iter) == YAML_MAPPING_NODE && ogs_yaml_iter_next(&range_iter)) {
                        const char *range_key = ogs_yaml_iter_key(&range_iter);

                        ogs_assert(range_key);
                        if (!strcmp(range_key, "start"))
                            start = ogs_yaml_iter_value(&range_iter);
                        else if (!strcmp(range_key, "end"))
                            end = ogs_yaml_iter_value(&range_iter);
                        else
                            ogs_warn("unknown key `%s`", range_key);
                    }
                    if (!smf_mbs_area_session_id_range_configure(start, end)) {
                        ogs_error("`smf.mbsAreaSessionIdRange` has a start and an end, from 0 to %d and in order", UINT16_MAX);
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsDeactivateOnRelease")) {
                    const char *value = ogs_yaml_iter_value(&smf_iter);

                    if (!smf_mbs_deactivate_on_release_configure(value)) {
                        ogs_error("`smf.mbsDeactivateOnRelease` [%s] is not true or false", value ? value : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsTmgiValidity")) {
                    /* [Implementation-defined] Jaime (UPV): The MB-SMF sets the expiration time of the TMGIs it
                     * allocates or refreshes; no clause names a value, so it is this key, in seconds. */
                    const char *value = ogs_yaml_iter_value(&smf_iter);

                    if (!smf_mbs_tmgi_validity_configure(value)) {
                        ogs_error("`smf.mbsTmgiValidity` [%s] is not a positive number of seconds",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsInactivityTime")) {
                    const char *value = ogs_yaml_iter_value(&smf_iter);

                    if (!smf_mbs_inactivity_time_configure(value)) {
                        ogs_error("`smf.mbsInactivityTime` [%s] is not a positive number of seconds",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsDeleteInactiveTunnels")) {
                    self.mbs_delete_inactive_tunnels = ogs_yaml_iter_bool(&smf_iter);
                } else if (!strcmp(smf_key, "mbUpfDiscovery")) {
                    ogs_yaml_iter_t discovery_iter;

                    ogs_yaml_iter_recurse(&smf_iter, &discovery_iter);
                    if (!smf_mbs_upf_nrf_parse_config(&discovery_iter))
                        return OGS_ERROR;
                } else if (!strcmp(smf_key, "mbUpf")) {
                    ogs_yaml_iter_t mb_upf_iter;

                    ogs_yaml_iter_recurse(&smf_iter, &mb_upf_iter);
                    if (!smf_mbs_upf_parse_config(&mb_upf_iter))
                        return OGS_ERROR;
                } else if (!strcmp(smf_key, "mbsInfo")) {
                    ogs_yaml_iter_t mbs_info_iter;

                    ogs_yaml_iter_recurse(&smf_iter, &mbs_info_iter);
                    if (!smf_mbs_nrf_parse_config(&mbs_info_iter))
                        return OGS_ERROR;
                } else if (!strcmp(smf_key, "mbsRedirect")) {
                    ogs_yaml_iter_t mbs_redirect_iter;

                    ogs_yaml_iter_recurse(&smf_iter, &mbs_redirect_iter);
                    if (!smf_mbs_redirect_parse_config(&mbs_redirect_iter))
                        return OGS_ERROR;
                } else if (!strcmp(smf_key, "mbsQos")) {
                    ogs_yaml_iter_t mbs_qos_iter;

                    ogs_yaml_iter_recurse(&smf_iter, &mbs_qos_iter);
                    if (!smf_mbs_qos_parse_config(&mbs_qos_iter))
                        return OGS_ERROR;
                } else if (!strcmp(smf_key, "mbsPolicyControl")) {
                    /* TS 23.247 V19.3.0 clause 7.1.1.3: “Deployment of dynamic PCC is optional.” Off unless enabled is
                     * true; failureAction (reject or allow) is required with it, no clause gives a default. */
                    ogs_yaml_iter_t pcf_iter;
                    const char *enabled = NULL, *failure_action = NULL, *uri = NULL;

                    ogs_yaml_iter_recurse(&smf_iter, &pcf_iter);
                    while (ogs_yaml_iter_next(&pcf_iter)) {
                        const char *pcf_key = ogs_yaml_iter_key(&pcf_iter);
                        ogs_assert(pcf_key);
                        if (!strcmp(pcf_key, "enabled")) {
                            enabled = ogs_yaml_iter_value(&pcf_iter);
                        } else if (!strcmp(pcf_key, "failureAction")) {
                            failure_action = ogs_yaml_iter_value(&pcf_iter);
                        } else if (!strcmp(pcf_key, "uri")) {
                            uri = ogs_yaml_iter_value(&pcf_iter);
                        } else {
                            ogs_error("unknown key `smf.mbsPolicyControl.%s`", pcf_key);
                            return OGS_ERROR;
                        }
                    }
                    if (!smf_mbs_policy_control_configure(enabled, failure_action)) {
                        ogs_error("`smf.mbsPolicyControl` [enabled: %s, failureAction: %s] is not acceptable: "
                                "enabled is true or false; with true, failureAction is reject or allow",
                                enabled ? enabled : "", failure_action ? failure_action : "");
                        return OGS_ERROR;
                    }
                    if (uri && !smf_mbs_pcf_configure(uri)) {
                        ogs_error("`smf.mbsPolicyControl.uri` [%s] is not acceptable: http(s)://authority", uri);
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsOutOfAreaGracePeriod")) {
                    const char *v = ogs_yaml_iter_value(&smf_iter);

                    if (!smf_mbs_out_of_area_grace_period_configure(v)) {
                        ogs_error("`smf.mbsOutOfAreaGracePeriod` [%s] is not acceptable: seconds, 1 to 86400", v ? v : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsJoinAhead")) {
                    const char *v = ogs_yaml_iter_value(&smf_iter);

                    if (!smf_mbs_join_ahead_configure(v)) {
                        ogs_error("`smf.mbsJoinAhead` [%s] is not acceptable: seconds, 0 to 2592000", v ? v : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsIndividualDelivery")) {
                    /* TS 23.247 V19.3.0 clause 7.2.1.3: “Based on operator policy, the SMF may prepare for 5GC Individual MBS traffic delivery fall-back.” */
                    ogs_yaml_iter_t individual_iter;
                    const char *enabled = NULL, *transport = NULL, *keep_n19mb = NULL;

                    ogs_yaml_iter_recurse(&smf_iter, &individual_iter);
                    while (ogs_yaml_iter_next(&individual_iter)) {
                        const char *individual_key = ogs_yaml_iter_key(&individual_iter);
                        ogs_assert(individual_key);
                        if (!strcmp(individual_key, "enabled")) {
                            enabled = ogs_yaml_iter_value(&individual_iter);
                        } else if (!strcmp(individual_key, "n19mbTransport")) {
                            transport = ogs_yaml_iter_value(&individual_iter);
                        } else if (!strcmp(individual_key, "keepN19mbWhenInactive")) {
                            keep_n19mb = ogs_yaml_iter_value(&individual_iter);
                        } else {
                            ogs_error("unknown key `smf.mbsIndividualDelivery.%s`", individual_key);
                            return OGS_ERROR;
                        }
                    }
                    if (!smf_mbs_individual_delivery_configure(enabled, transport, keep_n19mb)) {
                        ogs_error("`smf.mbsIndividualDelivery` [enabled: %s, n19mbTransport: %s, keepN19mbWhenInactive: %s] is "
                                "not acceptable: enabled is true or false; with true, n19mbTransport is unicast or multicast, and "
                                "keepN19mbWhenInactive is true or false",
                                enabled ? enabled : "", transport ? transport : "", keep_n19mb ? keep_n19mb : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "iptv")) {
                    if (smf_iptv_parse_config(&smf_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(smf_key, "mbsPduSessionCharging")) {
                    ogs_yaml_iter_t pdu_charging_iter;
                    const char *rating_group = NULL, *uri = NULL;

                    ogs_yaml_iter_recurse(&smf_iter, &pdu_charging_iter);
                    while (ogs_yaml_iter_next(&pdu_charging_iter)) {
                        const char *pdu_charging_key = ogs_yaml_iter_key(&pdu_charging_iter);
                        ogs_assert(pdu_charging_key);
                        if (!strcmp(pdu_charging_key, "ratingGroup")) {
                            rating_group = ogs_yaml_iter_value(&pdu_charging_iter);
                        } else if (!strcmp(pdu_charging_key, "uri")) {
                            uri = ogs_yaml_iter_value(&pdu_charging_iter);
                        } else {
                            ogs_error("unknown key `smf.mbsPduSessionCharging.%s`", pdu_charging_key);
                            return OGS_ERROR;
                        }
                    }
                    if (!smf_pdu_charging_configure(rating_group, uri)) {
                        ogs_error("`smf.mbsPduSessionCharging` [ratingGroup: %s, uri: %s] is not acceptable: ratingGroup is "
                                "required, 1 to 4294967295, and uri is the http or https apiRoot of the CHF, without a path",
                                rating_group ? rating_group : "", uri ? uri : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "mbsCharging")) {
                    /* MBS charging is optional, TS 29.244 V19.6.0 clause 5.34.2.5: “the MB-SMF may request”. Off
                     * unless enabled is true; the volume threshold (octets) and the period (seconds) of the URR are
                     * the operator's and required with it: no clause gives a value. */
                    ogs_yaml_iter_t charging_iter;
                    const char *enabled = NULL, *volume = NULL, *period = NULL;
                    /* TS 32.279 V19.0.0 clause 5.2.1.1: "Converged charging may be performed by the MB-SMF interacting with
                     * CHF using Nchf": smf.mbsCharging.chf holds what the text leaves to the operator (clause 5.1.5, the CHF
                     * selection; TS 32.290 V19.5.0 clause 5.5.1.1, the failure handling "may be locally configured"; the
                     * rating group) */
                    const char *chf_selection = NULL, *chf_uri = NULL, *chf_rating_group = NULL, *chf_failure = NULL,
                          *chf_metering_method = NULL;
                    bool has_chf = false;

                    ogs_yaml_iter_recurse(&smf_iter, &charging_iter);
                    while (ogs_yaml_iter_next(&charging_iter)) {
                        const char *charging_key = ogs_yaml_iter_key(&charging_iter);
                        ogs_assert(charging_key);
                        if (!strcmp(charging_key, "enabled")) {
                            enabled = ogs_yaml_iter_value(&charging_iter);
                        } else if (!strcmp(charging_key, "volumeThreshold")) {
                            volume = ogs_yaml_iter_value(&charging_iter);
                        } else if (!strcmp(charging_key, "period")) {
                            period = ogs_yaml_iter_value(&charging_iter);
                        } else if (!strcmp(charging_key, "chf")) {
                            ogs_yaml_iter_t chf_iter;

                            has_chf = true;
                            ogs_yaml_iter_recurse(&charging_iter, &chf_iter);
                            while (ogs_yaml_iter_next(&chf_iter)) {
                                const char *chf_key = ogs_yaml_iter_key(&chf_iter);
                                ogs_assert(chf_key);
                                if (!strcmp(chf_key, "selection")) {
                                    chf_selection = ogs_yaml_iter_value(&chf_iter);
                                } else if (!strcmp(chf_key, "uri")) {
                                    chf_uri = ogs_yaml_iter_value(&chf_iter);
                                } else if (!strcmp(chf_key, "ratingGroup")) {
                                    chf_rating_group = ogs_yaml_iter_value(&chf_iter);
                                } else if (!strcmp(chf_key, "failureHandling")) {
                                    chf_failure = ogs_yaml_iter_value(&chf_iter);
                                } else if (!strcmp(chf_key, "meteringMethod")) {
                                    chf_metering_method = ogs_yaml_iter_value(&chf_iter);
                                } else {
                                    ogs_error("unknown key `smf.mbsCharging.chf.%s`", chf_key);
                                    return OGS_ERROR;
                                }
                            }
                        } else {
                            ogs_error("unknown key `smf.mbsCharging.%s`", charging_key);
                            return OGS_ERROR;
                        }
                    }
                    if (!smf_mbs_charging_configure(enabled, volume, period)) {
                        ogs_error("`smf.mbsCharging` [enabled: %s, volumeThreshold: %s, period: %s] is not acceptable: "
                                "enabled is true or false; with true, volumeThreshold (octets) and period (seconds) "
                                "are positive numbers", enabled ? enabled : "", volume ? volume : "",
                                period ? period : "");
                        return OGS_ERROR;
                    }
                    if (has_chf && (!enabled || strcmp(enabled, "true") ||
                                !smf_mbs_chf_configure(chf_selection, chf_uri, chf_rating_group, chf_failure))) {
                        ogs_error("`smf.mbsCharging.chf` [selection: %s, uri: %s, ratingGroup: %s, failureHandling: %s] is "
                                "not acceptable with `enabled: %s`: with enabled true, selection is nrf, local, "
                                "nrf,local or local,nrf (the order of priority), uri is the apiRoot of the CHF "
                                "(required with local), ratingGroup is a positive number and failureHandling is "
                                "TERMINATE, CONTINUE or RETRY_AND_TERMINATE", chf_selection ? chf_selection : "",
                                chf_uri ? chf_uri : "", chf_rating_group ? chf_rating_group : "",
                                chf_failure ? chf_failure : "", enabled ? enabled : "");
                        return OGS_ERROR;
                    }
                    if (chf_metering_method && !smf_mbs_chf_configure_metering_method(chf_metering_method)) {
                        ogs_error("`smf.mbsCharging.chf.meteringMethod` [%s] is not DURATION, VOLUME or DURATION_VOLUME",
                                chf_metering_method);
                        return OGS_ERROR;
                    }
                } else if (!strcmp(smf_key, "ngranRestoreDelay")) {
                    /* On a report of the release required by NG-RANs, TS 29.518 V19.8.0 clause 5.6.2.5: “the MB-SMF
                     * may attempt to re-establish the MBS session after some operator configurable time in these
                     * NG-RANs”. In seconds; with none configured the MB-SMF does not re-establish the session. */
                    const char *value = ogs_yaml_iter_value(&smf_iter);
                    char *end = NULL;
                    long seconds = value ? strtol(value, &end, 10) : 0;

                    if (!value || !*value || *end || seconds <= 0 || seconds > INT_MAX) {
                        ogs_error("`smf.ngranRestoreDelay` [%s] is not a positive number of seconds",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                    self.has_mbs_ngran_restore_delay = true;
                    self.mbs_ngran_restore_delay = (int)seconds;
                } else if (!strcmp(smf_key, "mbsContextRetryDelay")) {
                    /* TS 29.518 V19.8.0 clause 5.6.2.2 defines no failure code for a ContextCreate that finds no
                     * NG-RAN to carry it, so the AMF answers with the mandatory 500 (TS 29.500 table 5.2.7.1-1). When
                     * the MB-SMF creates a context again after the AMF of the session was lost, it asks again after
                     * this time, in seconds: no clause gives a default. */
                    const char *value = ogs_yaml_iter_value(&smf_iter);
                    char *end = NULL;
                    long seconds = value ? strtol(value, &end, 10) : 0;

                    if (!value || !*value || *end || seconds <= 0 || seconds > INT_MAX) {
                        ogs_error("`smf.mbsContextRetryDelay` [%s] is not a positive number of seconds",
                                value ? value : "");
                        return OGS_ERROR;
                    }
                    self.has_mbs_context_retry_delay = true;
                    self.mbs_context_retry_delay = (int)seconds;
                } else if (!strcmp(smf_key, "mbsAmfChangeWait")) {
                    const char *value = ogs_yaml_iter_value(&smf_iter);
                    char *end = NULL;
                    long seconds = value ? strtol(value, &end, 10) : 0;

                    if (!value || !*value || *end || seconds <= 0 || seconds > SMF_MBS_MAX_AMF_CHANGE_WAIT) {
                        ogs_error("`smf.mbsAmfChangeWait` [%s] is not a number of seconds from 1 to %d",
                                value ? value : "", SMF_MBS_MAX_AMF_CHANGE_WAIT);
                        return OGS_ERROR;
                    }
                    self.mbs_amf_change_wait = (int)seconds;
                } else if (!strcmp(smf_key, "mbsServiceArea")) {
                    /* The service area of this MB-SMF (TS 29.532 V19.3.0 clauses 5.3.2.2.1 and 5.3.2.3.1 step 2b,
                     * smf_mbs_service_area_reduce()): a list of TAIs, with plmn_id and tac as the tai of the AMF,
                     * without its ranges */
                    ogs_yaml_iter_t area_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &area_iter);
                    while (ogs_yaml_iter_next(&area_iter)) {
                        const char *area_key = ogs_yaml_iter_key(&area_iter);
                        ogs_assert(area_key);
                        if (!strcmp(area_key, "taiList")) {
                            ogs_yaml_iter_t tai_array;

                            ogs_yaml_iter_recurse(&area_iter, &tai_array);
                            if (!smf_mbs_parse_tai_list(&tai_array, "smf.mbsServiceArea.taiList",
                                        &self.mbs_service_area))
                                return OGS_ERROR;
                        } else
                            ogs_warn("unknown key `mbsServiceArea.%s`",
                                    area_key);
                    }
                } else if (!strcmp(smf_key, "test_only_mbs_join")) {
                    /* TEST-ONLY, NON-STANDARD BRIDGE. See src/smf/
                     * test-only-mbs-join.h's own top-of-file comment for
                     * what this is, why it exists, and why it MUST NOT be
                     * used outside test/development. Shape mirrors this
                     * same function's own "mbsServiceArea.taiList" block
                     * just above (nested ogs_yaml_iter_recurse()), not
                     * re-explained here. */
                    ogs_yaml_iter_t test_only_iter;
                    ogs_yaml_iter_recurse(&smf_iter, &test_only_iter);
                    while (ogs_yaml_iter_next(&test_only_iter)) {
                        const char *test_only_key =
                            ogs_yaml_iter_key(&test_only_iter);
                        ogs_assert(test_only_key);
                        if (!strcmp(test_only_key, "tmgi")) {
                            ogs_yaml_iter_t tmgi_iter;
                            const char *mbs_service_id = NULL;
                            const char *mcc = NULL, *mnc = NULL;

                            ogs_yaml_iter_recurse(
                                    &test_only_iter, &tmgi_iter);
                            while (ogs_yaml_iter_next(&tmgi_iter)) {
                                const char *tmgi_key =
                                    ogs_yaml_iter_key(&tmgi_iter);
                                ogs_assert(tmgi_key);
                                if (!strcmp(tmgi_key, "mbs_service_id")) {
                                    mbs_service_id =
                                        ogs_yaml_iter_value(&tmgi_iter);
                                } else if (!strcmp(tmgi_key, "plmn_id")) {
                                    ogs_yaml_iter_t plmn_id_iter;
                                    ogs_yaml_iter_recurse(
                                            &tmgi_iter, &plmn_id_iter);
                                    while (ogs_yaml_iter_next(
                                            &plmn_id_iter)) {
                                        const char *plmn_id_key =
                                            ogs_yaml_iter_key(&plmn_id_iter);
                                        ogs_assert(plmn_id_key);
                                        if (!strcmp(plmn_id_key, "mcc"))
                                            mcc = ogs_yaml_iter_value(
                                                    &plmn_id_iter);
                                        else if (!strcmp(
                                                plmn_id_key, "mnc"))
                                            mnc = ogs_yaml_iter_value(
                                                    &plmn_id_iter);
                                    }
                                } else
                                    ogs_warn("unknown key "
                                            "`test_only_mbs_join.tmgi.%s`",
                                            tmgi_key);
                            }

                            if (mbs_service_id && mcc && mnc) {
                                self.test_only_mbs_join_tmgi = ogs_calloc(
                                        1, sizeof(
                                            *self.test_only_mbs_join_tmgi));
                                ogs_assert(self.test_only_mbs_join_tmgi);
                                self.test_only_mbs_join_tmgi->mbs_service_id =
                                    ogs_strdup(mbs_service_id);
                                ogs_plmn_id_build(
                                        &self.test_only_mbs_join_tmgi->
                                            plmn_id,
                                        atoi(mcc), atoi(mnc), strlen(mnc));

                                /* The TMGI is allocated here: a Create only takes a TMGI that Nmbsmf_TMGI has
                                 * allocated, and that service picks its own. */
                                {
                                    ogs_tmgi_t *test_only_tmgi =
                                        smf_tmgi_add();
                                    if (test_only_tmgi) {
                                        test_only_tmgi->mbs_service_id =
                                            ogs_strdup(mbs_service_id);
                                        ogs_plmn_id_build(
                                                &test_only_tmgi->plmn_id,
                                                atoi(mcc), atoi(mnc),
                                                strlen(mnc));
                                        test_only_tmgi->expiration_time =
                                            smf_tmgi_gen_expiration_time(
                                                smf_mbs_tmgi_validity());
                                    } else {
                                        ogs_error("test_only_mbs_join.tmgi: "
                                            "could not pre-register TMGI "
                                            "(pool exhausted?)");
                                    }
                                }
                            } else {
                                ogs_warn("test_only_mbs_join.tmgi: missing "
                                        "mbs_service_id, plmn_id.mcc or "
                                        "plmn_id.mnc, ignored");
                            }
                        } else
                            ogs_warn("unknown key `test_only_mbs_join.%s`",
                                    test_only_key);
                    }
                } else
                    ogs_warn("unknown key `%s`", smf_key);
            }
        }
    }

    rv = smf_context_validation();
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

smf_gtp_node_t *smf_gtp_node_new(ogs_gtp_node_t *gnode)
{
    smf_gtp_node_t *smf_gnode = NULL;
    char addr[OGS_ADDRSTRLEN];

    ogs_pool_alloc(&smf_gtp_node_pool, &smf_gnode);
    if (!smf_gnode) {
        ogs_error("ogs_pool_alloc() failed");
        return NULL;
    }
    memset(smf_gnode, 0, sizeof(smf_gtp_node_t));

    addr[0] = '\0';
    ogs_assert(gnode->sa_list);
    ogs_inet_ntop(&gnode->sa_list[0].sa, addr, sizeof(addr));
    ogs_assert(smf_metrics_init_inst_gtp_node(smf_gnode->metrics, addr)
        == OGS_OK);

    smf_gnode->gnode = gnode;
    gnode->data_ptr = smf_gnode; /* Set backpointer */
    return smf_gnode;
}

void smf_gtp_node_free(smf_gtp_node_t *smf_gnode)
{
    ogs_assert(smf_gnode);
    if (smf_gnode->gnode)
        smf_gnode->gnode->data_ptr = NULL; /* Drop backpointer */
    smf_metrics_free_inst_gtp_node(smf_gnode->metrics);
    ogs_pool_free(&smf_gtp_node_pool, smf_gnode);
}

static smf_ue_t *smf_ue_add(void)
{
    smf_ue_t *smf_ue = NULL;

    ogs_pool_id_calloc(&smf_ue_pool, &smf_ue);
    if (!smf_ue) {
        ogs_error("Maximum number of smf_ue[%lld] reached",
                    (long long)ogs_global_conf()->max.ue);
        return NULL;
    }

    ogs_list_init(&smf_ue->sess_list);

    ogs_list_add(&self.smf_ue_list, smf_ue);

    smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_UES_ACTIVE);
    ogs_info("[Added] Number of SMF-UEs is now %d",
            ogs_list_count(&self.smf_ue_list));
    return smf_ue;
}

/*
 * Set and index SUPI in one place.  Callers decide which smf_ue_t to
 * use; this helper prevents a hash entry owned by another UE from being
 * overwritten by ogs_hash_set().
 */
static int smf_ue_set_supi(smf_ue_t *smf_ue, const char *supi)
{
    smf_ue_t *indexed_smf_ue = NULL;

    ogs_assert(smf_ue);

    if (!supi) {
        ogs_error("No SUPI");
        return OGS_ERROR;
    }
    if (strlen(supi) == 0) {
        ogs_error("Empty SUPI");
        return OGS_ERROR;
    }

    if (smf_ue->supi) {
        if (strcmp(smf_ue->supi, supi) != 0) {
            ogs_fatal("SUPI mismatch [%s:%s]", smf_ue->supi, supi);
            ogs_assert_if_reached();
            return OGS_ERROR;
        }
        return OGS_OK;
    }

    indexed_smf_ue = smf_ue_find_by_supi((char *)supi);
    if (indexed_smf_ue && indexed_smf_ue != smf_ue) {
        ogs_fatal("SUPI[%s] already indexed", supi);
        ogs_assert_if_reached();
        return OGS_ERROR;
    }

    smf_ue->supi = ogs_strdup(supi);
    ogs_assert(smf_ue->supi);

    ogs_hash_set(self.supi_hash,
            smf_ue->supi, strlen(smf_ue->supi), smf_ue);

    return OGS_OK;
}

/*
 * Set and index IMSI in one place.  Convert first to a temporary buffer
 * so an existing hash key is not modified before mismatch detection.
 */
static int smf_ue_set_imsi_bcd(smf_ue_t *smf_ue, const char *imsi_bcd)
{
    smf_ue_t *indexed_smf_ue = NULL;
    uint8_t imsi[OGS_MAX_IMSI_LEN];
    int imsi_len = 0;

    ogs_assert(smf_ue);
    ogs_assert(imsi_bcd);

    if (ogs_imsi_bcd_is_valid(imsi_bcd) == false) {
        ogs_error("ogs_imsi_bcd_is_valid() failed [%s]", imsi_bcd);
        return OGS_ERROR;
    }

    memset(imsi, 0, sizeof(imsi));
    ogs_bcd_to_buffer(imsi_bcd, imsi, &imsi_len);
    ogs_assert(imsi_len > 0);
    ogs_assert(imsi_len <= OGS_MAX_IMSI_LEN);

    if (smf_ue->imsi_len) {
        if (smf_ue->imsi_len != imsi_len ||
            memcmp(smf_ue->imsi, imsi, imsi_len) != 0) {
            ogs_fatal("IMSI mismatch [%s:%s]",
                    smf_ue->imsi_bcd, imsi_bcd);
            ogs_assert_if_reached();
            return OGS_ERROR;
        }
        return OGS_OK;
    }

    indexed_smf_ue = smf_ue_find_by_imsi(imsi, imsi_len);
    if (indexed_smf_ue && indexed_smf_ue != smf_ue) {
        ogs_fatal("IMSI[%s] already indexed", imsi_bcd);
        ogs_assert_if_reached();
        return OGS_ERROR;
    }

    smf_ue->imsi_len = imsi_len;
    memcpy(smf_ue->imsi, imsi, smf_ue->imsi_len);
    ogs_cpystrn(smf_ue->imsi_bcd, imsi_bcd, OGS_MAX_IMSI_BCD_LEN+1);

    ogs_hash_set(self.imsi_hash,
            smf_ue->imsi, smf_ue->imsi_len, smf_ue);

    return OGS_OK;
}

/*
 * The EPC path receives raw BCD bytes.  Convert them to the canonical
 * decimal IMSI string used by the SUPI path.
 */
static int smf_ue_set_imsi(smf_ue_t *smf_ue, uint8_t *imsi, int imsi_len)
{
    char imsi_bcd[OGS_MAX_IMSI_BCD_LEN+1];

    ogs_assert(smf_ue);
    ogs_assert(imsi);
    ogs_assert(imsi_len);

    if (imsi_len > OGS_MAX_IMSI_LEN) {
        ogs_error("Invalid IMSI length [%d]", imsi_len);
        return OGS_ERROR;
    }

    memset(imsi_bcd, 0, sizeof(imsi_bcd));
    ogs_buffer_to_bcd(imsi, imsi_len, imsi_bcd);

    if (smf_ue_set_imsi_bcd(smf_ue, imsi_bcd) != OGS_OK) {
        ogs_error("smf_ue_set_imsi_bcd() failed [%s]", imsi_bcd);
        return OGS_ERROR;
    }

    return OGS_OK;
}

smf_ue_t *smf_ue_add_by_supi(char *supi)
{
    smf_ue_t *smf_ue = NULL;
    char imsi_bcd[OGS_MAX_IMSI_BCD_LEN+1];
    uint8_t imsi[OGS_MAX_IMSI_LEN];
    int imsi_len = 0;
    bool created = false;
    bool imsi_supi = false;

    if (!supi) {
        ogs_error("No SUPI");
        return NULL;
    }
    if (strlen(supi) == 0) {
        ogs_error("Empty SUPI");
        return NULL;
    }

    memset(imsi_bcd, 0, sizeof(imsi_bcd));
    memset(imsi, 0, sizeof(imsi));

    if (ogs_supi_to_imsi_bcd(supi, imsi_bcd, &imsi_supi) != OGS_OK) {
        ogs_error("ogs_supi_to_imsi_bcd() failed [%s]", supi);
        return NULL;
    }

    /* First use the native SBI key. */
    smf_ue = smf_ue_find_by_supi(supi);

    /* If this is an IMSI SUPI, try the EPC IMSI key as an alias. */
    if (!smf_ue && imsi_supi == true) {
        ogs_bcd_to_buffer(imsi_bcd, imsi, &imsi_len);
        smf_ue = smf_ue_find_by_imsi(imsi, imsi_len);
    }

    if (!smf_ue) {
        smf_ue = smf_ue_add();
        if (!smf_ue) {
            ogs_error("smf_ue_add_by_supi() failed");
            return NULL;
        }
        created = true;
    }

    if (smf_ue_set_supi(smf_ue, supi) != OGS_OK) {
        ogs_error("smf_ue_set_supi() failed [%s]", supi);
        goto error;
    }

    if (imsi_supi == true &&
        smf_ue_set_imsi_bcd(smf_ue, imsi_bcd) != OGS_OK) {
        ogs_error("smf_ue_set_imsi_bcd() failed [%s:%s]",
                supi, imsi_bcd);
        goto error;
    }

    return smf_ue;

error:
    if (created == true)
        smf_ue_remove(smf_ue);
    return NULL;
}

smf_ue_t *smf_ue_add_by_imsi(uint8_t *imsi, int imsi_len)
{
    smf_ue_t *smf_ue = NULL;
    char imsi_bcd[OGS_MAX_IMSI_BCD_LEN+1];
    char *supi = NULL;
    bool created = false;

    ogs_assert(imsi);
    ogs_assert(imsi_len);

    if (imsi_len > OGS_MAX_IMSI_LEN) {
        ogs_error("Invalid IMSI length [%d]", imsi_len);
        return NULL;
    }

    memset(imsi_bcd, 0, sizeof(imsi_bcd));
    ogs_buffer_to_bcd(imsi, imsi_len, imsi_bcd);
    if (ogs_imsi_bcd_is_valid(imsi_bcd) == false) {
        ogs_error("ogs_imsi_bcd_is_valid() failed [%s]", imsi_bcd);
        return NULL;
    }

    supi = ogs_msprintf("%s-%s", OGS_ID_SUPI_TYPE_IMSI, imsi_bcd);
    ogs_assert(supi);

    /* First use the native EPC key. */
    smf_ue = smf_ue_find_by_imsi(imsi, imsi_len);

    /* Then try the canonical IMSI SUPI used by the SBI path. */
    if (!smf_ue)
        smf_ue = smf_ue_find_by_supi(supi);

    if (!smf_ue) {
        smf_ue = smf_ue_add();
        if (!smf_ue) {
            ogs_error("smf_ue_add() failed");
            goto error;
        }
        created = true;
    }

    if (smf_ue_set_imsi(smf_ue, imsi, imsi_len) != OGS_OK) {
        ogs_error("smf_ue_set_imsi() failed [%s]", imsi_bcd);
        goto error;
    }

    if (smf_ue_set_supi(smf_ue, supi) != OGS_OK) {
        ogs_error("smf_ue_set_supi() failed [%s]", supi);
        goto error;
    }

    ogs_free(supi);
    return smf_ue;

error:
    if (supi)
        ogs_free(supi);
    if (created == true)
        smf_ue_remove(smf_ue);
    return NULL;
}

void smf_ue_remove(smf_ue_t *smf_ue)
{
    ogs_assert(smf_ue);

    ogs_list_remove(&self.smf_ue_list, smf_ue);

    smf_sess_remove_all(smf_ue);

    if (smf_ue->mbs_subscription_data)
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);

    if (smf_ue->mbs_data_subscription.resource_uri)
        ogs_free(smf_ue->mbs_data_subscription.resource_uri);
    if (smf_ue->mbs_data_subscription.id)
        ogs_free(smf_ue->mbs_data_subscription.id);
    if (smf_ue->mbs_data_subscription.client)
        ogs_sbi_client_remove(smf_ue->mbs_data_subscription.client);

    if (smf_ue->supi) {
        ogs_hash_set(self.supi_hash, smf_ue->supi, strlen(smf_ue->supi), NULL);
        ogs_free(smf_ue->supi);
    }

    if (smf_ue->gpsi)
        ogs_free(smf_ue->gpsi);

    if (smf_ue->imsi_len) {
        ogs_hash_set(self.imsi_hash, smf_ue->imsi, smf_ue->imsi_len, NULL);
    }

    ogs_pool_id_free(&smf_ue_pool, smf_ue);

    smf_metrics_inst_global_dec(SMF_METR_GLOB_GAUGE_UES_ACTIVE);
    ogs_info("[Removed] Number of SMF-UEs is now %d",
            ogs_list_count(&self.smf_ue_list));
}

void smf_ue_remove_all(void)
{
    smf_ue_t *smf_ue = NULL, *next = NULL;;

    ogs_list_for_each_safe(&self.smf_ue_list, next, smf_ue)
        smf_ue_remove(smf_ue);
}

smf_ue_t *smf_ue_find_by_supi(char *supi)
{
    size_t supi_len;

    if (!supi) {
        ogs_error("No SUPI");
        return NULL;
    }

    supi_len = strlen(supi);
    if (supi_len == 0) {
        ogs_error("Empty SUPI");
        return NULL;
    }

    return (smf_ue_t *)ogs_hash_get(self.supi_hash, supi, supi_len);
}

smf_ue_t *smf_ue_find_by_imsi(uint8_t *imsi, int imsi_len)
{
    ogs_assert(imsi);
    ogs_assert(imsi_len);
    return (smf_ue_t *)ogs_hash_get(self.imsi_hash, imsi, imsi_len);
}

static bool compare_ue_info(ogs_pfcp_node_t *node, smf_sess_t *sess)
{
    int i;

    ogs_assert(node);
    ogs_assert(sess);
    ogs_assert(sess->session.name);

    for (i = 0; i < node->num_of_dnn; i++)
        if (ogs_strcasecmp(node->dnn[i], sess->session.name) == 0) return true;

    for (i = 0; i < node->num_of_e_cell_id; i++)
        if (sess->gtp_rat_type == OGS_GTP2_RAT_TYPE_EUTRAN &&
                node->e_cell_id[i] == sess->e_cgi.cell_id) return true;

    for (i = 0; i < node->num_of_nr_cell_id; i++)
        if (node->nr_cell_id[i] == sess->nr_cgi.cell_id) return true;

    for (i = 0; i < node->num_of_tac; i++)
        if ((sess->gtp_rat_type == OGS_GTP2_RAT_TYPE_EUTRAN &&
                node->tac[i] == sess->e_tai.tac) ||
            (node->tac[i] == sess->nr_tai.tac.v)) return true;

    return false;
}

/* With \p iptv, only a UPF that has the feature */
static bool is_candidate(ogs_pfcp_node_t *node, bool iptv)
{
    return OGS_FSM_CHECK(&node->sm, smf_pfcp_state_associated) &&
        !smf_mbs_upf_nrf_is_learnt(node) &&
        (!iptv || node->up_function_features.iptv);
}

static ogs_pfcp_node_t *selected_upf_node(
        ogs_pfcp_node_t *current, smf_sess_t *sess)
{
    ogs_pfcp_node_t *next, *node;
    bool iptv = false;

    ogs_assert(current);
    ogs_assert(sess);

    /* a PDU session with IPTV goes to a UPF that supports it, if there is one */
    if (smf_iptv_has_rules(sess))
        ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
            iptv |= is_candidate(node, true);

    /* continue search from current position */
    next = ogs_list_next(current);
    for (node = next; node; node = ogs_list_next(node)) {
        if (is_candidate(node, iptv) &&
            compare_ue_info(node, sess) == true) return node;
    }
    /* cyclic search from top to current position */
    for (node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
            node != next; node = ogs_list_next(node)) {
        if (is_candidate(node, iptv) &&
            compare_ue_info(node, sess) == true) return node;
    }

    if (ogs_global_conf()->parameter.no_pfcp_rr_select == 0) {
        /* continue search from current position */
        next = ogs_list_next(current);
        for (node = next; node; node = ogs_list_next(node)) {
            if (is_candidate(node, iptv))
                return node;
        }
        /* cyclic search from top to current position */
        for (node = ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
                node != next; node = ogs_list_next(node)) {
            if (is_candidate(node, iptv))
                return node;
        }
    }

    ogs_error("No UPFs are PFCP associated that are suited to RR");
    return ogs_list_first(&ogs_pfcp_self()->pfcp_peer_list);
}

void smf_sess_select_upf(smf_sess_t *sess)
{
    ogs_assert(sess);

    /*
     * When used for the first time, if last node is set,
     * the search is performed from the first UPF in a round-robin manner.
     */
    if (ogs_pfcp_self()->pfcp_node == NULL)
        ogs_pfcp_self()->pfcp_node =
            ogs_list_last(&ogs_pfcp_self()->pfcp_peer_list);

    if (ogs_pfcp_self()->pfcp_node) {
        /* setup GTP session with selected UPF */
        ogs_pfcp_self()->pfcp_node =
            selected_upf_node(ogs_pfcp_self()->pfcp_node, sess);
        ogs_assert(ogs_pfcp_self()->pfcp_node);
        OGS_SETUP_PFCP_NODE(sess, ogs_pfcp_self()->pfcp_node);
        ogs_debug("UE using UPF on IP %s",
                ogs_sockaddr_to_string_static(
                    ogs_pfcp_self()->pfcp_node->addr_list));
    } else {
        ogs_error("No suitable UPF found for session");
        ogs_assert(sess->pfcp_node == NULL);
    }
}

smf_sess_t *smf_sess_add_by_apn(smf_ue_t *smf_ue, char *apn, uint8_t rat_type)
{
    smf_event_t e;

    smf_sess_t *sess = NULL;

    ogs_assert(smf_ue);
    ogs_assert(apn);

    ogs_pool_id_calloc(&smf_sess_pool, &sess);
    if (!sess) {
        ogs_error("Maximum number of session[%lld] reached",
                    (long long)ogs_app()->pool.sess);
        return NULL;
    }

    ogs_pfcp_pool_init(&sess->pfcp);
    smf_qfi_pool_init(sess);
    smf_pf_precedence_pool_init(sess);

    sess->index = ogs_pool_index(&smf_sess_pool, sess);
    ogs_assert(sess->index > 0 && sess->index <= ogs_app()->pool.sess);

    /* Set TEID & SEID */
    ogs_pool_alloc(&smf_n4_seid_pool, &sess->smf_n4_seid_node);
    ogs_assert(sess->smf_n4_seid_node);

    sess->smf_n4_teid = *(sess->smf_n4_seid_node);
    sess->smf_n4_seid = *(sess->smf_n4_seid_node);

    ogs_hash_set(self.smf_n4_seid_hash, &sess->smf_n4_seid,
            sizeof(sess->smf_n4_seid), sess);

    /* Set Charging ID */
    sess->charging.id = sess->index;

    /* Create BAR in PFCP Session */
    ogs_pfcp_bar_new(&sess->pfcp);

    /* Set APN */
    sess->session.name = ogs_strdup(apn);
    ogs_assert(sess->session.name);

    /* Set RAT-Type */
    sess->gtp_rat_type = rat_type;
    ogs_assert(sess->gtp_rat_type);

    /* Set EPC */
    sess->epc = true;

    memset(&e, 0, sizeof(e));
    e.sess_id = sess->id;
    ogs_fsm_init(&sess->sm, smf_gsm_state_initial, smf_gsm_state_final, &e);

    sess->smf_ue_id = smf_ue->id;

    ogs_list_add(&smf_ue->sess_list, sess);

    stats_add_smf_session();

    return sess;
}

smf_sess_t *smf_sess_add_by_gtp1_message(ogs_gtp1_message_t *message)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;
    char apn[OGS_MAX_APN_LEN+1];

    ogs_gtp1_create_pdp_context_request_t *req = &message->create_pdp_context_request;

    if (req->imsi.presence == 0) {
        ogs_error("No IMSI");
        return NULL;
    }
    if (req->tunnel_endpoint_identifier_data_i.presence == 0) {
        ogs_error("No Tunnel Endpoint Identifier Data I");
        return NULL;
    }
    if (req->nsapi.presence == 0) {
        ogs_error("No NSAPI");
        return NULL;
    }
    if (req->access_point_name.presence == 0) {
        ogs_error("No APN");
        return NULL;
    } else {
        if (ogs_fqdn_parse(apn, req->access_point_name.data,
            ogs_min(req->access_point_name.len, OGS_MAX_APN_LEN)) <= 0) {
            ogs_error("Invalid APN");
            return NULL;
        }
    }

    if (req->sgsn_address_for_signalling.presence == 0) {
        ogs_error("No SGSN Address for signalling");
        return NULL;
    }
    if (req->sgsn_address_for_user_traffic.presence == 0) {
        ogs_error("No SGSN Address for user traffic");
        return NULL;
    }
    if (req->quality_of_service_profile.presence == 0) {
        ogs_error("No QoS Profile");
        return NULL;
    }
    if (req->rat_type.presence == 0) {
        ogs_error("No RAT Type");
        return NULL;
    }

    ogs_trace("smf_sess_add_by_message() [APN:%s]", apn);

    /*
     * 7.3.1 in 3GPP TS 29.060 Release 16
     *
     * If a new Create PDP Context Request is incoming on TEID 0 for an already
     * active PDP context, this Create PDP Context Request must be considered
     * related to a new session. The existing PDP context shall be torn down
     * locally, and the associated PDP contexts deleted locally, before the new
     * session is created.
     */

    smf_ue = smf_ue_find_by_imsi(req->imsi.data, req->imsi.len);
    if (!smf_ue) {
        smf_ue = smf_ue_add_by_imsi(req->imsi.data, req->imsi.len);
        if (!smf_ue)
            return NULL;
    }

    sess = smf_sess_find_by_apn(smf_ue, apn, req->rat_type.u8);
    if (sess) {
        ogs_warn("OLD Session Will Release [IMSI:%s,APN:%s]",
                smf_ue->imsi_bcd, sess->session.name);
        smf_sess_remove(sess);
    }

    sess = smf_sess_add_by_apn(smf_ue, apn, req->rat_type.u8);
    sess->gtp.version = 1;
    smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_GTP1_PDPCTXS_ACTIVE);
    return sess;
}

smf_sess_t *smf_sess_add_by_gtp2_message(ogs_gtp2_message_t *message)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;
    char apn[OGS_MAX_APN_LEN+1];

    ogs_gtp2_create_session_request_t *req = &message->create_session_request;

    if (req->imsi.presence == 0) {
        ogs_error("No IMSI");
        return NULL;
    }
    if (req->access_point_name.presence == 0) {
        ogs_error("No APN");
        return NULL;
    } else {
        if (ogs_fqdn_parse(apn, req->access_point_name.data,
            ogs_min(req->access_point_name.len, OGS_MAX_APN_LEN)) <= 0) {
            ogs_error("Invalid APN");
            return NULL;
        }
    }
    if (req->rat_type.presence == 0) {
        ogs_error("No RAT Type");
        return NULL;
    }

    ogs_trace("smf_sess_add_by_message() [APN:%s]", apn);

    /*
     * 7.2.1 in 3GPP TS 29.274 Release 15
     *
     * If the new Create Session Request received by the SMF collides with
     * an existing PDN connection context (the existing PDN connection context
     * is identified with the triplet [IMSI, EPS Bearer ID, Interface type],
     * where applicable Interface type here is S2a TWAN GTP-C interface or
     * S2b ePDG GTP-C interface or S5/S8 SGW GTP-C interface, and where IMSI
     * shall be replaced by TAC and SNR part of ME Identity for emergency
     * attached UE without UICC or authenticated IMSI), this Create Session
     * Request shall be treated as a request for a new session. Before creating
     * the new session, the SMF should delete:
     *
     * - the existing PDN connection context, if the Create Session Request
     *   collides with the default bearer of an existing PDN connection context;
     * - the existing dedicated bearer context, if the Create Session Request
     *   collides with a dedicated bearer of an existing PDN connection context.
     */

    smf_ue = smf_ue_find_by_imsi(req->imsi.data, req->imsi.len);
    if (!smf_ue) {
        smf_ue = smf_ue_add_by_imsi(req->imsi.data, req->imsi.len);
        if (!smf_ue)
            return NULL;
    }

    sess = smf_sess_find_by_apn(smf_ue, apn, req->rat_type.u8);
    if (sess) {
        ogs_info("OLD Session Will Release [IMSI:%s,APN:%s]",
                smf_ue->imsi_bcd, sess->session.name);
        smf_sess_remove(sess);
    }

    sess = smf_sess_add_by_apn(smf_ue, apn, req->rat_type.u8);
    sess->gtp.version = 2;
    smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_GTP2_SESSIONS_ACTIVE);
    return sess;
}

smf_sess_t *smf_sess_add_by_psi(smf_ue_t *smf_ue, uint8_t psi)
{
    smf_event_t e;

    smf_sess_t *sess = NULL;

    ogs_assert(smf_ue);
    ogs_assert(psi != OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);

    ogs_pool_id_calloc(&smf_sess_pool, &sess);
    if (!sess) {
        ogs_error("Maximum number of session[%lld] reached",
            (long long)ogs_app()->pool.sess);
        return NULL;
    }

    /* SBI Features */
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_DN_AUTHORIZATION);
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_UMC);
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_SPONSORED_CONNECTIVITY);
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_QOS_MONITORING);
    /* the alternative QoS parameter sets and the PDU Set QoS parameters go to the NG-RAN (TS 29.512 V19.7.0 clauses 4.2.6.2.1 and 4.2.6.6.2) */
    OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
            OGS_SBI_NPCF_SMPOLICYCONTROL_AUTHORIZATION_WITH_REQUIRED_QOS);
    OGS_SBI_FEATURES_HI_SET(sess->smpolicycontrol_features_hi,
            OGS_SBI_NPCF_SMPOLICYCONTROL_PDU_SET_HANDLING);
    /* the rules with Multicast Access Control (TS 29.512 V19.8.0 clause C.3) */
    if (self.iptv.enabled)
        OGS_SBI_FEATURES_SET(sess->smpolicycontrol_features,
                OGS_SBI_NPCF_SMPOLICYCONTROL_WWC);
    sess->smpolicycontrol_features |= self.extra_policy_features;
    sess->smpolicycontrol_features_hi |= self.extra_policy_features_hi;

    ogs_pfcp_pool_init(&sess->pfcp);
    smf_qfi_pool_init(sess);
    smf_pf_precedence_pool_init(sess);

    sess->index = ogs_pool_index(&smf_sess_pool, sess);
    ogs_assert(sess->index > 0 && sess->index <= ogs_app()->pool.sess);

    /* Set TEID & SEID */
    ogs_pool_alloc(&smf_n4_seid_pool, &sess->smf_n4_seid_node);
    ogs_assert(sess->smf_n4_seid_node);

    sess->smf_n4_teid = *(sess->smf_n4_seid_node);
    sess->smf_n4_seid = *(sess->smf_n4_seid_node);

    ogs_hash_set(self.smf_n4_seid_hash, &sess->smf_n4_seid,
            sizeof(sess->smf_n4_seid), sess);

    /* Set SmContextRef in 5GC */
    sess->sm_context_ref = ogs_msprintf("%d", sess->index);
    ogs_assert(sess->sm_context_ref);

    /* Set PduSessionRef in 5GC */
    sess->pdu_session_ref = ogs_msprintf("%d", sess->index);
    ogs_assert(sess->pdu_session_ref);

    /* Create BAR in PFCP Session */
    ogs_pfcp_bar_new(&sess->pfcp);

    /* Set PSI */
    sess->psi = psi;

    /* Set S-NSSAI */
    sess->s_nssai.sst = 0;
    sess->s_nssai.sd.v = OGS_S_NSSAI_NO_SD_VALUE;
    sess->mapped_hplmn.sst = 0;
    sess->mapped_hplmn.sd.v = OGS_S_NSSAI_NO_SD_VALUE;

    /* Set Charging Id */
    sess->charging.id = sess->index;
    sess->charging.start_time = ogs_time_now();

    memset(&e, 0, sizeof(e));
    e.sess_id = sess->id;
    ogs_fsm_init(&sess->sm, smf_gsm_state_initial, smf_gsm_state_final, &e);

    sess->smf_ue_id = smf_ue->id;

    ogs_list_add(&smf_ue->sess_list, sess);

    smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_PFCP_SESSIONS_ACTIVE);
    stats_add_smf_session();

    return sess;
}

smf_sess_t *smf_sess_add_by_sm_context(ogs_sbi_message_t *message)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;

    OpenAPI_sm_context_create_data_t *SmContextCreateData = NULL;

    ogs_assert(message);
    SmContextCreateData = message->SmContextCreateData;
    if (!SmContextCreateData) {
        ogs_error("No SmContextCreateData");
        return NULL;
    }

    if (!SmContextCreateData->supi) {
        ogs_error("No SUPI");
        return NULL;
    }
    if (strlen(SmContextCreateData->supi) == 0) {
        ogs_error("Empty SUPI");
        return NULL;
    }

    if (SmContextCreateData->is_pdu_session_id == false) {
        ogs_error("No PDU session identitiy");
        return NULL;
    }

    if (ogs_pdu_session_id_is_valid(
            SmContextCreateData->pdu_session_id) == false) {
        ogs_error("Invalid PDU session identity [%d]",
                SmContextCreateData->pdu_session_id);
        return NULL;
    }

    smf_ue = smf_ue_find_by_supi(SmContextCreateData->supi);
    if (!smf_ue) {
        smf_ue = smf_ue_add_by_supi(SmContextCreateData->supi);
        if (!smf_ue) {
            ogs_error("smf_ue_add_by_supi() failed");
            return NULL;
        }
    }

    sess = smf_sess_find_by_psi(smf_ue, SmContextCreateData->pdu_session_id);
    if (sess) {
        ogs_warn("OLD Session Will Release [SUPI:%s,PDU Session identity:%d]",
                SmContextCreateData->supi, SmContextCreateData->pdu_session_id);
        smf_metrics_inst_by_slice_add(&sess->serving_plmn_id, &sess->s_nssai,
                SMF_METR_GAUGE_SM_SESSIONNBR, -1);
        smf_sess_remove(sess);
    }

    sess = smf_sess_add_by_psi(smf_ue, SmContextCreateData->pdu_session_id);

    return sess;
}

smf_sess_t *smf_sess_add_by_pdu_session(ogs_sbi_message_t *message)
{
    smf_ue_t *smf_ue = NULL;
    smf_sess_t *sess = NULL;

    OpenAPI_pdu_session_create_data_t *PduSessionCreateData = NULL;

    ogs_assert(message);
    PduSessionCreateData = message->PduSessionCreateData;
    if (!PduSessionCreateData) {
        ogs_error("No PduSessionCreateData");
        return NULL;
    }

    if (!PduSessionCreateData->supi) {
        ogs_error("No SUPI");
        return NULL;
    }
    if (strlen(PduSessionCreateData->supi) == 0) {
        ogs_error("Empty SUPI");
        return NULL;
    }

    if (PduSessionCreateData->is_pdu_session_id == false) {
        ogs_error("No PDU session identitiy");
        return NULL;
    }

    if (ogs_pdu_session_id_is_valid(
            PduSessionCreateData->pdu_session_id) == false) {
        ogs_error("Invalid PDU session identity [%d]",
                PduSessionCreateData->pdu_session_id);
        return NULL;
    }

    smf_ue = smf_ue_find_by_supi(PduSessionCreateData->supi);
    if (!smf_ue) {
        smf_ue = smf_ue_add_by_supi(PduSessionCreateData->supi);
        if (!smf_ue) {
            ogs_error("smf_ue_add_by_supi() failed");
            return NULL;
        }
    }

    sess = smf_sess_find_by_psi(smf_ue, PduSessionCreateData->pdu_session_id);
    if (sess) {
        ogs_warn("OLD Session Will Release [SUPI:%s,PDU Session identity:%d]",
                PduSessionCreateData->supi,
                PduSessionCreateData->pdu_session_id);
        smf_metrics_inst_by_slice_add(&sess->serving_plmn_id, &sess->s_nssai,
                SMF_METR_GAUGE_SM_SESSIONNBR, -1);
        smf_sess_remove(sess);
    }

    sess = smf_sess_add_by_psi(smf_ue, PduSessionCreateData->pdu_session_id);

    return sess;
}

uint8_t smf_sess_set_ue_ip(smf_sess_t *sess)
{
    ogs_pfcp_subnet_t *subnet6 = NULL;
    smf_ue_t *smf_ue = NULL;

    uint8_t cause_value = OGS_PFCP_CAUSE_REQUEST_ACCEPTED;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    if (sess->session.session_type == OGS_PDU_SESSION_TYPE_IPV4V6) {

        /*
         * This is the case when the HSS is set to IPv4v6 and
         * the UE requests IPv4v6.
         *
         * At this time, it was changed to operate normally
         * even when SMF has no IPv4 or IPv6 subnet.
         *
         * If there is no IPv6 subnet, only IPv4 IP address is assigned.
         * If there is no IPv4 subnet, only IPv6 IP address is assigned.
         * If there are IPv4/IPv6 subnet, IPv4/IPv6 IP address are assigned.
         */

        ogs_pfcp_subnet_t *subnet = NULL;
        ogs_pfcp_subnet_t *subnet6 = NULL;

        ogs_assert(sess->session.name);
        subnet = ogs_pfcp_find_subnet_by_dnn(AF_INET, sess->session.name);
        subnet6 = ogs_pfcp_find_subnet_by_dnn(AF_INET6, sess->session.name);

        if (subnet != NULL && subnet6 == NULL) {
            sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV4;
            ogs_error("[%s] No IPv6 subnet or set to /63 or /64, "
                    "only IPv4 assigned", sess->session.name);
        } else if (subnet == NULL && subnet6 != NULL) {
            sess->session.session_type = OGS_PDU_SESSION_TYPE_IPV6;
            ogs_error("[%s] No IPv4 subnet or set to /31 or /32, "
                    "only IPv6 assigned", sess->session.name);
        }
    }

    sess->paa.session_type = sess->session.session_type;
    ogs_assert(sess->session.session_type);

    if (sess->ipv4) {
        ogs_hash_set(smf_self()->ipv4_hash,
                sess->ipv4->addr, OGS_IPV4_LEN, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv4);
    }
    if (sess->ipv6) {
        ogs_hash_set(smf_self()->ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv6);
    }

    if (sess->session.session_type == OGS_PDU_SESSION_TYPE_IPV4) {
        sess->ipv4 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET,
                sess->session.name, (uint8_t *)&sess->session.ue_ip.addr);
        if (!sess->ipv4) {
            ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
            return cause_value;
        }
        sess->paa.addr = sess->ipv4->addr[0];
        ogs_hash_set(smf_self()->ipv4_hash,
                sess->ipv4->addr, OGS_IPV4_LEN, sess);
    } else if (sess->session.session_type == OGS_PDU_SESSION_TYPE_IPV6) {
        sess->ipv6 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET6,
                sess->session.name, sess->session.ue_ip.addr6);
        if (!sess->ipv6) {
            ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
            return cause_value;
        }

        subnet6 = sess->ipv6->subnet;
        ogs_assert(subnet6);

        sess->paa.len = OGS_IPV6_DEFAULT_PREFIX_LEN;
        memcpy(sess->paa.addr6, sess->ipv6->addr, OGS_IPV6_LEN);
        ogs_hash_set(smf_self()->ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, sess);
    } else if (sess->session.session_type == OGS_PDU_SESSION_TYPE_IPV4V6) {
        sess->ipv4 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET,
                sess->session.name, (uint8_t *)&sess->session.ue_ip.addr);
        if (!sess->ipv4) {
            ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
            return cause_value;
        }
        sess->ipv6 = ogs_pfcp_ue_ip_alloc(&cause_value, AF_INET6,
                sess->session.name, sess->session.ue_ip.addr6);
        if (!sess->ipv6) {
            ogs_error("ogs_pfcp_ue_ip_alloc() failed[%d]", cause_value);
            ogs_assert(cause_value != OGS_PFCP_CAUSE_REQUEST_ACCEPTED);
            if (sess->ipv4) {
                ogs_hash_set(smf_self()->ipv4_hash,
                        sess->ipv4->addr, OGS_IPV4_LEN, NULL);
                ogs_pfcp_ue_ip_free(sess->ipv4);
                sess->ipv4 = NULL;
            }
            return cause_value;
        }

        subnet6 = sess->ipv6->subnet;
        ogs_assert(subnet6);

        sess->paa.both.addr = sess->ipv4->addr[0];
        sess->paa.both.len = OGS_IPV6_DEFAULT_PREFIX_LEN;
        memcpy(sess->paa.both.addr6, sess->ipv6->addr, OGS_IPV6_LEN);
        ogs_hash_set(smf_self()->ipv4_hash,
                sess->ipv4->addr, OGS_IPV4_LEN, sess);
        ogs_hash_set(smf_self()->ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, sess);
    } else {
        ogs_fatal("Invalid sess->session.session_type[%d]",
                sess->session.session_type);
        ogs_assert_if_reached();
    }

    return cause_value;
}

void smf_sess_set_paging_n1n2message_location(
        smf_sess_t *sess, char *n1n2message_location)
{
    ogs_assert(sess);
    ogs_assert(n1n2message_location);

    if (sess->paging.n1n2message_location) {
        ogs_hash_set(self.n1n2message_hash,
                sess->paging.n1n2message_location,
                strlen(sess->paging.n1n2message_location),
                NULL);
        ogs_free(sess->paging.n1n2message_location);
    }

    sess->paging.n1n2message_location = ogs_strdup(n1n2message_location);
    ogs_assert(sess->paging.n1n2message_location);

    ogs_hash_set(self.n1n2message_hash,
            sess->paging.n1n2message_location,
            strlen(sess->paging.n1n2message_location),
            sess);
}

void smf_sess_remove(smf_sess_t *sess)
{
    int i;
    smf_ue_t *smf_ue = NULL;
    smf_event_t e;

    char buf1[OGS_ADDRSTRLEN];
    char buf2[OGS_ADDRSTRLEN];

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    ogs_info("Removed Session: UE IMSI:[%s] DNN:[%s:%d] IPv4:[%s] IPv6:[%s]",
            smf_ue->supi ? smf_ue->supi : smf_ue->imsi_bcd,
            sess->session.name, sess->psi,
            sess->ipv4 ? OGS_INET_NTOP(&sess->ipv4->addr, buf1) : "",
            sess->ipv6 ? OGS_INET6_NTOP(&sess->ipv6->addr, buf2) : "");

    ogs_list_remove(&smf_ue->sess_list, sess);

    memset(&e, 0, sizeof(e));
    e.sess_id = sess->id;
    ogs_fsm_fini(&sess->sm, &e);

    OGS_TLV_CLEAR_DATA(&sess->gtp.ue_pco);
    OGS_TLV_CLEAR_DATA(&sess->gtp.ue_apco);
    OGS_TLV_CLEAR_DATA(&sess->gtp.ue_epco);
    OGS_TLV_CLEAR_DATA(&sess->gtp.user_location_information);
    OGS_TLV_CLEAR_DATA(&sess->gtp.ue_timezone);
    OGS_TLV_CLEAR_DATA(&sess->gtp.charging_characteristics);
    OGS_TLV_CLEAR_DATA(&sess->gtp.v1.qos);

    OGS_NAS_CLEAR_DATA(&sess->nas.ue_epco);
    OGS_NAS_CLEAR_DATA(&sess->nas.requested_mbs_container);

    /* TS 24.501 V19.8.0 clause 6.3.3.2: "the SMF shall consider the UE as removed from the associated multicast MBS sessions" */
    smf_mbs_leave_all(sess->id);
    smf_pdu_charging_release(sess);
    smf_gsm_command_abort_all(sess);
    smf_mbs_nas_session_info_list_free(&sess->mbs_request_list);
    smf_mbs_nas_session_info_list_free(&sess->mbs_removal_list);
    smf_mbs_nas_session_info_list_free(&sess->mbs_removal_sent_list);
    smf_mbs_location_remove_all(sess);
    smf_mbs_assoc_remove_all(sess);

    for (i = 0; i < sess->policy.num_of_pcc_rule; i++)
        OGS_PCC_RULE_FREE(&sess->policy.pcc_rule[i]);
    sess->policy.num_of_pcc_rule = 0;
    for (i = 0; i < sess->policy.num_of_succ_res_allo_rule; i++)
        ogs_free(sess->policy.succ_res_allo_rule_id[i]);
    sess->policy.num_of_succ_res_allo_rule = 0;
    ogs_hash_set(self.smf_n4_seid_hash, &sess->smf_n4_seid,
            sizeof(sess->smf_n4_seid), NULL);

    if (sess->ipv4) {
        ogs_hash_set(self.ipv4_hash, sess->ipv4->addr, OGS_IPV4_LEN, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv4);
    }
    if (sess->ipv6) {
        ogs_hash_set(self.ipv6_hash,
                sess->ipv6->addr, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3, NULL);
        ogs_pfcp_ue_ip_free(sess->ipv6);
    }

    if (sess->paging.n1n2message_location) {
        ogs_hash_set(self.n1n2message_hash,
                sess->paging.n1n2message_location,
                strlen(sess->paging.n1n2message_location),
                NULL);
        ogs_free(sess->paging.n1n2message_location);
    }

    if (sess->sm_context_ref)
        ogs_free(sess->sm_context_ref);
    if (sess->sm_context_status_uri)
        ogs_free(sess->sm_context_status_uri);
    if (sess->namf.client)
        ogs_sbi_client_remove(sess->namf.client);

    CLEAR_PDU_SESSION(sess);
    if (sess->pdu_session.client)
        ogs_sbi_client_remove(sess->pdu_session.client);

    PCF_SM_POLICY_CLEAR(sess);
    if (sess->policy_association.client)
        ogs_sbi_client_remove(sess->policy_association.client);

    UDM_SDM_CLEAR(sess);
    if (sess->data_change_subscription.client)
        ogs_sbi_client_remove(sess->data_change_subscription.client);

    if (sess->session.name)
        ogs_free(sess->session.name);
    if (sess->full_dnn)
        ogs_free(sess->full_dnn);

    if (sess->session.ipv4_framed_routes) {
        for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
            if (!sess->session.ipv4_framed_routes[i])
                break;
            ogs_free(sess->session.ipv4_framed_routes[i]);
        }
        ogs_free(sess->session.ipv4_framed_routes);
    }
    if (sess->session.ipv6_framed_routes) {
        for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
            if (!sess->session.ipv6_framed_routes[i])
                break;
            ogs_free(sess->session.ipv6_framed_routes[i]);
        }
        ogs_free(sess->session.ipv6_framed_routes);
    }

    if (sess->handover.local_dl_addr)
        ogs_freeaddrinfo(sess->handover.local_dl_addr);
    if (sess->handover.local_dl_addr6)
        ogs_freeaddrinfo(sess->handover.local_dl_addr6);

    if (sess->local_dl_addr)
        ogs_freeaddrinfo(sess->local_dl_addr);
    if (sess->local_dl_addr6)
        ogs_freeaddrinfo(sess->local_dl_addr6);
    if (sess->local_ul_addr)
        ogs_freeaddrinfo(sess->local_ul_addr);
    if (sess->local_ul_addr6)
        ogs_freeaddrinfo(sess->local_ul_addr6);

    if (sess->pcf_id)
        ogs_free(sess->pcf_id);
    if (sess->amf_nf_id)
        ogs_free(sess->amf_nf_id);

    /* H-SMF */
    if (sess->h_smf_uri)
        ogs_free(sess->h_smf_uri);
    if (sess->h_smf_id)
        ogs_free(sess->h_smf_id);
    if (sess->h_smf.client)
        ogs_sbi_client_remove(sess->h_smf.client);
    if (sess->vsmf_pdu_session_uri)
        ogs_free(sess->vsmf_pdu_session_uri);
    if (sess->v_smf.client)
        ogs_sbi_client_remove(sess->v_smf.client);

    if (sess->n1SmBufFromUe)
        ogs_pkbuf_free(sess->n1SmBufFromUe);

    OGS_NAS_CLEAR_DATA(&sess->h_smf_extended_protocol_configuration_options);
    sess->h_smf_gsm_cause = 0;

    CLEAR_QOS_FLOWS_SETUP_LIST(sess->h_smf_qos_flows_setup_list);
    CLEAR_QOS_FLOWS_ADD_MOD_REQUEST_LIST(
            sess->h_smf_qos_flows_add_mod_request_list);
    CLEAR_QOS_FLOWS_REL_REQUEST_LIST(sess->h_smf_qos_flows_rel_request_list);

    if (sess->pending_modification_xact)
        ogs_sbi_xact_remove(sess->pending_modification_xact);

    /* Free SBI object memory */
    ogs_sbi_object_free(&sess->sbi);

    if (sess->aaa_server_identifier.name)
        ogs_free(sess->aaa_server_identifier.name);
    if (sess->aaa_server_identifier.realm)
        ogs_free(sess->aaa_server_identifier.realm);

    OpenAPI_clear_and_free_string_list(sess->internal_group_ids);

    smf_iptv_remove(sess);
    smf_bearer_remove_all(sess);

    /* the usage monitoring control instances hold a URR each, which no bearer owns */
    for (i = 0; i < sess->policy.num_of_um; i++) {
        if (sess->policy.um[i].urr)
            ogs_pfcp_urr_remove(sess->policy.um[i].urr);
        if (sess->policy.um[i].id)
            ogs_free(sess->policy.um[i].id);
    }
    memset(sess->policy.um, 0, sizeof(sess->policy.um));
    sess->policy.num_of_um = 0;

    ogs_assert(sess->pfcp.bar);
    ogs_pfcp_bar_delete(sess->pfcp.bar);

    smf_sess_delete_cp_up_data_forwarding(sess);

    ogs_pfcp_pool_final(&sess->pfcp);
    smf_qfi_pool_final(sess);
    smf_pf_precedence_pool_final(sess);

    switch (sess->gtp.version) {
    case 1:
        smf_metrics_inst_global_dec(SMF_METR_GLOB_GAUGE_GTP1_PDPCTXS_ACTIVE);
        break;
    case 2:
        smf_metrics_inst_global_dec(SMF_METR_GLOB_GAUGE_GTP2_SESSIONS_ACTIVE);
        break;
    }
    smf_metrics_inst_global_dec(SMF_METR_GLOB_GAUGE_PFCP_SESSIONS_ACTIVE);
    stats_remove_smf_session(sess);

    ogs_pool_free(&smf_n4_seid_pool, sess->smf_n4_seid_node);
    ogs_pool_id_free(&smf_sess_pool, sess);
}

void smf_sess_remove_all(smf_ue_t *smf_ue)
{
    smf_sess_t *sess = NULL, *next = NULL;;

    ogs_assert(smf_ue);

    ogs_list_for_each_safe(&smf_ue->sess_list, next, sess)
        smf_sess_remove(sess);
}

smf_sess_t *smf_sess_find_by_teid(uint32_t teid)
{
    return smf_sess_find_by_seid(teid);
}

smf_sess_t *smf_sess_find_by_seid(uint64_t seid)
{
    smf_sess_t *sess = ogs_hash_get(self.smf_n4_seid_hash, &seid, sizeof(seid));
    if (sess && sess != smf_sess_find_by_id(sess->id)) sess = NULL;
    return sess;
}

smf_sess_t *smf_sess_find_by_apn(smf_ue_t *smf_ue, char *apn, uint8_t rat_type)
{
    smf_sess_t *sess = NULL;

    ogs_assert(smf_ue);
    ogs_assert(apn);

    ogs_list_reverse_for_each(&smf_ue->sess_list, sess) {
        if (ogs_strcasecmp(sess->session.name, apn) == 0 &&
            sess->gtp_rat_type == rat_type)
            return sess;
    }

    return NULL;
}

smf_sess_t *smf_sess_find_by_psi(smf_ue_t *smf_ue, uint8_t psi)
{
    smf_sess_t *sess = NULL;

    ogs_assert(smf_ue);
    ogs_assert(psi != OGS_NAS_PDU_SESSION_IDENTITY_UNASSIGNED);

    ogs_list_reverse_for_each(&smf_ue->sess_list, sess) {
        if (sess->psi == psi)
            return sess;
    }

    return NULL;
}

smf_sess_t *smf_sess_find(uint32_t index)
{
    return ogs_pool_find(&smf_sess_pool, index);
}

smf_sess_t *smf_sess_find_by_charging_id(uint32_t charging_id)
{
    ogs_assert(charging_id);
    return smf_sess_find(charging_id);
}

smf_sess_t *smf_sess_find_by_sm_context_ref(char *sm_context_ref)
{
    ogs_assert(sm_context_ref);
    return smf_sess_find(atoll(sm_context_ref));
}

smf_sess_t *smf_sess_find_by_pdu_session_ref(char *pdu_session_ref)
{
    ogs_assert(pdu_session_ref);
    return smf_sess_find(atoll(pdu_session_ref));
}

smf_sess_t *smf_sess_find_by_ipv4(uint32_t addr)
{
    ogs_assert(self.ipv4_hash);
    return (smf_sess_t *)ogs_hash_get(self.ipv4_hash, &addr, OGS_IPV4_LEN);
}

smf_sess_t *smf_sess_find_by_ipv6(uint32_t *addr6)
{
    ogs_assert(self.ipv6_hash);
    ogs_assert(addr6);
    return (smf_sess_t *)ogs_hash_get(
            self.ipv6_hash, addr6, OGS_IPV6_DEFAULT_PREFIX_LEN >> 3);
}

smf_sess_t *smf_sess_find_by_paging_n1n2message_location(
        char *n1n2message_location)
{
    ogs_assert(self.n1n2message_hash);
    ogs_assert(n1n2message_location);
    return (smf_sess_t *)ogs_hash_get(self.n1n2message_hash,
            n1n2message_location, strlen(n1n2message_location));
}

ogs_pcc_rule_t *smf_pcc_rule_find_by_id(smf_sess_t *sess, char *pcc_rule_id)
{
    int i;

    ogs_assert(sess);
    ogs_assert(pcc_rule_id);

    for (i = 0; i < sess->policy.num_of_pcc_rule; i++) {
        ogs_pcc_rule_t *pcc_rule = &sess->policy.pcc_rule[i];
        if (pcc_rule->id && strcmp(pcc_rule->id, pcc_rule_id) == 0) {
            return pcc_rule;
        }
    }

    return NULL;
}

smf_bearer_t *smf_qos_flow_add(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_pfcp_pdr_t *dl_pdr = NULL;
    ogs_pfcp_pdr_t *ul_pdr = NULL;
    ogs_pfcp_far_t *dl_far = NULL;
    ogs_pfcp_far_t *ul_far = NULL;
    ogs_pfcp_urr_t *urr = NULL;
    ogs_pfcp_qer_t *qer = NULL;

    ogs_assert(sess);

    ogs_pool_id_calloc(&smf_bearer_pool, &qos_flow);
    ogs_assert(qos_flow);

    smf_pf_identifier_pool_init(qos_flow);

    ogs_list_init(&qos_flow->pf_list);

    /* PDR */
    dl_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(dl_pdr);
    qos_flow->dl_pdr = dl_pdr;

    ogs_assert(sess->session.name);
    dl_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(dl_pdr->apn);

    dl_pdr->src_if = OGS_PFCP_INTERFACE_CORE;

    dl_pdr->src_if_type_presence = true;
    dl_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;

    ul_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(ul_pdr);
    qos_flow->ul_pdr = ul_pdr;

    ogs_assert(sess->session.name);
    ul_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(ul_pdr->apn);

    ul_pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;

    ul_pdr->src_if_type_presence = true;
    if (HOME_ROUTED_ROAMING_IN_HSMF(sess))
        ul_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING;
    else
        ul_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    ul_pdr->outer_header_removal_len = 1;
    ul_pdr->outer_header_removal.description =
        OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;

    /* FAR */
    dl_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(dl_far);
    qos_flow->dl_far = dl_far;

    ogs_assert(sess->session.name);
    dl_far->apn = ogs_strdup(sess->session.name);
    ogs_assert(dl_far->apn);

    dl_far->dst_if = OGS_PFCP_INTERFACE_ACCESS;

    dl_far->dst_if_type_presence = true;
    if (HOME_ROUTED_ROAMING_IN_HSMF(sess))
        dl_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING;
    else
        dl_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    ogs_pfcp_pdr_associate_far(dl_pdr, dl_far);

    dl_far->apply_action =
        OGS_PFCP_APPLY_ACTION_BUFF| OGS_PFCP_APPLY_ACTION_NOCP;
    ogs_assert(sess->pfcp.bar);

    ul_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(ul_far);
    qos_flow->ul_far = ul_far;

    ogs_assert(sess->session.name);
    ul_far->apn = ogs_strdup(sess->session.name);
    ogs_assert(ul_far->apn);

    ul_far->dst_if = OGS_PFCP_INTERFACE_CORE;

    ul_far->dst_if_type_presence = true;
    ul_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;

    ogs_pfcp_pdr_associate_far(ul_pdr, ul_far);

    ul_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;

    /* URR */
    urr = ogs_pfcp_urr_add(&sess->pfcp);
    ogs_assert(urr);
    qos_flow->urr = urr;

    urr->meas_method = OGS_PFCP_MEASUREMENT_METHOD_VOLUME;
    urr->rep_triggers.volume_threshold = 1;
    urr->vol_threshold.tovol = 1;
    urr->vol_threshold.total_volume = 1024*1024*100;

    ogs_pfcp_pdr_associate_urr(dl_pdr, urr);

    /* QER */
    qer = ogs_pfcp_qer_add(&sess->pfcp);
    ogs_assert(qer);
    qos_flow->qer = qer;

    ogs_pfcp_pdr_associate_qer(dl_pdr, qer);
    ogs_pfcp_pdr_associate_qer(ul_pdr, qer);

    /* Allocate QFI */
    ogs_pool_alloc(&sess->qfi_pool, &qos_flow->qfi_node);
    ogs_assert(qos_flow->qfi_node);

    qos_flow->qfi = ul_pdr->qfi = qer->qfi = *(qos_flow->qfi_node);

    qos_flow->sess_id = sess->id;

    ogs_list_add(&sess->bearer_list, qos_flow);
    smf_metrics_inst_by_5qi_add(&sess->serving_plmn_id, &sess->s_nssai,
            sess->session.qos.index, SMF_METR_GAUGE_SM_QOSFLOWNBR, 1);
    smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_BEARERS_ACTIVE);

    return qos_flow;
}

smf_bearer_t *smf_vcn_tunnel_add(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_pfcp_pdr_t *dl_pdr = NULL;
    ogs_pfcp_pdr_t *ul_pdr = NULL;
    ogs_pfcp_far_t *dl_far = NULL;
    ogs_pfcp_far_t *ul_far = NULL;

    ogs_assert(sess);

    ogs_pool_id_calloc(&smf_bearer_pool, &qos_flow);
    ogs_assert(qos_flow);

    /*
     * Since smf_pf_identifier_pool_final() is executed by smf_bearer_remove(),
     * so even if there is no PF Rule in vcnTunnel,
     * we at least need to initialize it using smf_pf_identifier_pool_init().
     */
    smf_pf_identifier_pool_init(qos_flow);

    ogs_list_init(&qos_flow->pf_list);

    /* PDR */
    dl_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(dl_pdr);
    qos_flow->dl_pdr = dl_pdr;

    ogs_assert(sess->session.name);
    dl_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(dl_pdr->apn);

    dl_pdr->src_if = OGS_PFCP_INTERFACE_CORE;

    dl_pdr->src_if_type_presence = true;
    dl_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING;

    ul_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(ul_pdr);
    qos_flow->ul_pdr = ul_pdr;

    ogs_assert(sess->session.name);
    ul_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(ul_pdr->apn);

    ul_pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;

    ul_pdr->src_if_type_presence = true;
    ul_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    /* FAR */
    dl_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(dl_far);
    qos_flow->dl_far = dl_far;

    ogs_assert(sess->session.name);
    dl_far->apn = ogs_strdup(sess->session.name);
    ogs_assert(dl_far->apn);

    dl_far->dst_if = OGS_PFCP_INTERFACE_ACCESS;

    dl_far->dst_if_type_presence = true;
    dl_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    ogs_pfcp_pdr_associate_far(dl_pdr, dl_far);

    ogs_assert(sess->pfcp.bar);
    dl_far->apply_action =
        OGS_PFCP_APPLY_ACTION_BUFF| OGS_PFCP_APPLY_ACTION_NOCP;

    ul_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(ul_far);
    qos_flow->ul_far = ul_far;

    ogs_assert(sess->session.name);
    ul_far->apn = ogs_strdup(sess->session.name);
    ogs_assert(ul_far->apn);

    ul_far->dst_if = OGS_PFCP_INTERFACE_CORE;

    ul_far->dst_if_type_presence = true;
    ul_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING;

    ogs_pfcp_pdr_associate_far(ul_pdr, ul_far);

    ul_far->apply_action =
        OGS_PFCP_APPLY_ACTION_BUFF| OGS_PFCP_APPLY_ACTION_NOCP;

    /* URR --- SKIPPED */

    /* QER --- SKIPPED */

    qos_flow->sess_id = sess->id;

    ogs_list_add(&sess->bearer_list, qos_flow);

    return qos_flow;
}

bool smf_sess_has_pdrs_for_qos_flow(smf_sess_t *sess)
{
    int needed = 2;

    ogs_assert(sess);

    /* the indirect data forwarding of a handover takes one for each QoS flow */
    if (!smf_sess_have_indirect_data_forwarding(sess))
        needed += ogs_list_count(&sess->bearer_list) + 1;
    return ogs_pfcp_pdr_avail(&sess->pfcp) >= needed;
}

void smf_sess_handover_forget(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);

    sess->handover.prepared = false;
    sess->handover.pdu_set_known = false;
    smf_mbs_individual_handover_cancelled(sess);
    ogs_list_for_each(&sess->bearer_list, qos_flow) {
        ogs_assert(qos_flow->dl_far);
        qos_flow->dl_far->handover.prepared = false;
    }
}

bool smf_sess_create_indirect_data_forwarding(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->bearer_list, qos_flow) {
        ogs_pfcp_pdr_t *pdr = NULL;
        ogs_pfcp_far_t *far = NULL;
        ogs_pfcp_qer_t *qer = NULL;

        pdr = ogs_pfcp_pdr_add(&sess->pfcp);
        far = pdr ? ogs_pfcp_far_add(&sess->pfcp) : NULL;
        if (!far) {
            ogs_error("[%d] No PDR or FAR left for the indirect data forwarding", sess->psi);
            if (pdr)
                ogs_pfcp_pdr_remove(pdr);
            smf_sess_delete_indirect_data_forwarding(sess);
            return false;
        }

        ogs_assert(sess->session.name);
        pdr->apn = ogs_strdup(sess->session.name);
        ogs_assert(pdr->apn);

        pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;

        pdr->src_if_type_presence = true;
        pdr->src_if_type =
            OGS_PFCP_3GPP_INTERFACE_TYPE_SGW_UPF_GTP_U_FOR_UL_DATA_FORWARDING;

        pdr->outer_header_removal_len = 1;
        pdr->outer_header_removal.description =
            OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;

        ogs_assert(sess->session.name);
        far->apn = ogs_strdup(sess->session.name);
        ogs_assert(far->apn);

        far->dst_if = OGS_PFCP_INTERFACE_ACCESS;

        far->dst_if_type_presence = true;
        far->dst_if_type =
            OGS_PFCP_3GPP_INTERFACE_TYPE_SGW_UPF_GTP_U_FOR_DL_DATA_FORWARDING;

        ogs_pfcp_pdr_associate_far(pdr, far);

        far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;

        qer = qos_flow->qer;
        if (qer) {
            ogs_pfcp_pdr_associate_qer(pdr, qer);

            pdr->qfi = qos_flow->qfi;
        }

        ogs_assert(sess->pfcp_node);
        if (sess->pfcp_node->up_function_features.ftup) {

           /* TS 129 244 V16.5.0 8.2.3
            *
            * At least one of the V4 and V6 flags shall be set to "1",
            * and both may be set to "1" for both scenarios:
            *
            * - when the CP function is providing F-TEID, i.e.
            *   both IPv4 address field and IPv6 address field may be present;
            *   or
            * - when the UP function is requested to allocate the F-TEID,
            *   i.e. when CHOOSE bit is set to "1",
            *   and the IPv4 address and IPv6 address fields are not present.
            */

            pdr->f_teid.ipv4 = 1;
            pdr->f_teid.ipv6 = 1;
            pdr->f_teid.ch = 1;
            pdr->f_teid.chid = 1;
            pdr->f_teid.choose_id = OGS_PFCP_INDIRECT_DATA_FORWARDING_CHOOSE_ID;
            pdr->f_teid_len = 2;
        } else {
            /*
             * CHOOSE_ID is set in INDIRECT so that all PDRs must be set
             * to the same TEID.
             *
             * If sess->handover.local_dl_teid is set in the PDR of
             * the first QoS flow, the PDRs of the remaining QoS flows use
             * the same TEID.
             */
            if (ogs_list_first(&sess->bearer_list) == qos_flow) {
                if (sess->handover.local_dl_addr)
                    ogs_freeaddrinfo(sess->handover.local_dl_addr);
                if (sess->handover.local_dl_addr6)
                    ogs_freeaddrinfo(sess->handover.local_dl_addr6);

                ogs_assert(sess->pfcp_node->addr_list);
                if (sess->pfcp_node->addr_list->ogs_sa_family == AF_INET)
                    ogs_assert(OGS_OK == ogs_copyaddrinfo(
                        &sess->handover.local_dl_addr,
                        sess->pfcp_node->addr_list));
                else if (sess->pfcp_node->addr_list->ogs_sa_family ==
                        AF_INET6)
                    ogs_assert(OGS_OK == ogs_copyaddrinfo(
                        &sess->handover.local_dl_addr6,
                        sess->pfcp_node->addr_list));
                else
                    ogs_assert_if_reached();

                sess->handover.local_dl_teid = pdr->teid;
            }

            ogs_assert(OGS_OK ==
                ogs_pfcp_sockaddr_to_f_teid(
                    sess->handover.local_dl_addr, sess->handover.local_dl_addr6,
                    &pdr->f_teid, &pdr->f_teid_len));
            pdr->f_teid.teid = sess->handover.local_dl_teid;
        }

        ogs_assert(OGS_OK ==
            ogs_pfcp_ip_to_outer_header_creation(
                    &sess->handover.remote_dl_ip,
                    &far->outer_header_creation,
                    &far->outer_header_creation_len));
        far->outer_header_creation.teid = sess->handover.remote_dl_teid;

        /* Indirect Data Forwarding PDRs is set to highest precedence
         * (lowest precedence value) */
        pdr->precedence = OGS_PFCP_INDIRECT_PDR_PRECEDENCE;
    }

    return true;
}

bool smf_sess_have_indirect_data_forwarding(smf_sess_t *sess)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        ogs_pfcp_far_t *far = pdr->far;

        ogs_assert(far);

        if ((pdr->src_if == OGS_PFCP_INTERFACE_ACCESS) &&
            (far->dst_if == OGS_PFCP_INTERFACE_ACCESS)) {
            return true;
        }
    }

    return false;
}

void smf_sess_delete_indirect_data_forwarding(smf_sess_t *sess)
{
    ogs_pfcp_pdr_t *pdr = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->pfcp.pdr_list, next, pdr) {
        ogs_pfcp_far_t *far = pdr->far;

        ogs_assert(far);

        if ((pdr->src_if == OGS_PFCP_INTERFACE_ACCESS) &&
            (far->dst_if == OGS_PFCP_INTERFACE_ACCESS)) {
            ogs_pfcp_pdr_remove(pdr);
            ogs_pfcp_far_remove(far);
        }
    }
}

void smf_sess_create_cp_up_data_forwarding(smf_sess_t *sess)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_pfcp_pdr_t *cp2up_pdr = NULL;
    ogs_pfcp_pdr_t *up2cp_pdr = NULL;
    ogs_pfcp_far_t *cp2up_far = NULL;
    ogs_pfcp_far_t *up2cp_far = NULL;

    ogs_assert(sess);
    ogs_assert(sess->session.name);

    smf_sess_delete_cp_up_data_forwarding(sess);

    cp2up_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(cp2up_pdr);
    sess->cp2up_pdr = cp2up_pdr;

    if (ogs_global_conf()->parameter.use_upg_vpp == true) {
        cp2up_pdr->apn = ogs_strdup(sess->session.name);
        ogs_assert(cp2up_pdr->apn);
    }

    cp2up_pdr->src_if = OGS_PFCP_INTERFACE_CP_FUNCTION;

    cp2up_pdr->outer_header_removal_len = 1;
    cp2up_pdr->outer_header_removal.description =
        OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;

    up2cp_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(up2cp_pdr);
    sess->up2cp_pdr = up2cp_pdr;

    up2cp_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(up2cp_pdr->apn);

    up2cp_pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;

    up2cp_pdr->src_if_type_presence = true;
    if (HOME_ROUTED_ROAMING_IN_HSMF(sess))
        up2cp_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N9_FOR_ROAMING;
    else
        up2cp_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    up2cp_pdr->outer_header_removal_len = 1;
    up2cp_pdr->outer_header_removal.description =
        OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;

    qos_flow = smf_default_bearer_in_sess(sess);
    ogs_assert(qos_flow);
    ogs_assert(ogs_list_next(qos_flow) == NULL);

    /* We'll use the DL-FAR for CP2UP-FAR */
    cp2up_far = qos_flow->dl_far;
    ogs_assert(cp2up_far);
    ogs_pfcp_pdr_associate_far(cp2up_pdr, cp2up_far);
    sess->cp2up_far = cp2up_far;

    up2cp_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(up2cp_far);
    sess->up2cp_far = up2cp_far;

    if (ogs_global_conf()->parameter.use_upg_vpp == true) {
        up2cp_far->apn = ogs_strdup(sess->session.name);
        ogs_assert(up2cp_far->apn);
    }

    up2cp_far->dst_if = OGS_PFCP_INTERFACE_CP_FUNCTION;
    ogs_pfcp_pdr_associate_far(up2cp_pdr, up2cp_far);

    up2cp_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;

#if 0
    /*
     * MODIFIED the PDI matching for UP2CP
     * to not distinguish the QoS Flow Identifier.
     *
     * When omitted, the UPF was also adjusted to not compare the QFI.
     */
    if (qos_flow->qer && qos_flow->qfi) {
        /* To match the PDI of UP2CP_PDR(from ff02::2/128 to assigned)
         * Router-Solicitation has QFI in the Extended Header */
        up2cp_pdr->qfi = qos_flow->qfi;

        /* When UPF sends router advertisement to gNB,
         * it includes QFI in extension header */
        ogs_pfcp_pdr_associate_qer(cp2up_pdr, qos_flow->qer);
    }
#endif
}

void smf_sess_delete_cp_up_data_forwarding(smf_sess_t *sess)
{
    ogs_assert(sess);

    if (sess->cp2up_pdr)
        ogs_pfcp_pdr_remove(sess->cp2up_pdr);
    if (sess->up2cp_pdr)
        ogs_pfcp_pdr_remove(sess->up2cp_pdr);

    /* CP2UP-FAR == DL-FAR in Default QoS Flow
     * Should not remove CP2UP-FAR here */
    if (sess->up2cp_far)
        ogs_pfcp_far_remove(sess->up2cp_far);
}

smf_bearer_t *smf_qos_flow_find_by_qfi(smf_sess_t *sess, uint8_t qfi)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);
    ogs_list_for_each(&sess->bearer_list, qos_flow) {
        if (qos_flow->qfi == qfi)
            return qos_flow;
    }

    return qos_flow;
}

smf_bearer_t *smf_qos_flow_find_by_pcc_rule_id(
        smf_sess_t *sess, char *pcc_rule_id)
{
    smf_bearer_t *qos_flow = NULL;

    ogs_assert(sess);
    ogs_assert(pcc_rule_id);

    ogs_list_for_each(&sess->bearer_list, qos_flow) {
        if (qos_flow->pcc_rule.id &&
            strcmp(qos_flow->pcc_rule.id, pcc_rule_id) == 0)
            return qos_flow;
    }

    return NULL;
}

smf_bearer_t *smf_bearer_add(smf_sess_t *sess)
{
    smf_bearer_t *bearer = NULL;

    ogs_pfcp_pdr_t *dl_pdr = NULL;
    ogs_pfcp_pdr_t *ul_pdr = NULL;
    ogs_pfcp_far_t *dl_far = NULL;
    ogs_pfcp_far_t *ul_far = NULL;

    ogs_assert(sess);

    ogs_pool_id_calloc(&smf_bearer_pool, &bearer);
    ogs_assert(bearer);

    smf_pf_identifier_pool_init(bearer);

    ogs_list_init(&bearer->pf_list);

    /* PDR */
    dl_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(dl_pdr);
    bearer->dl_pdr = dl_pdr;

    ogs_assert(sess->session.name);
    dl_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(dl_pdr->apn);

    dl_pdr->src_if = OGS_PFCP_INTERFACE_CORE;

    dl_pdr->src_if_type_presence = true;
    dl_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;

    ul_pdr = ogs_pfcp_pdr_add(&sess->pfcp);
    ogs_assert(ul_pdr);
    bearer->ul_pdr = ul_pdr;

    ogs_assert(sess->session.name);
    ul_pdr->apn = ogs_strdup(sess->session.name);
    ogs_assert(ul_pdr->apn);

    ul_pdr->src_if = OGS_PFCP_INTERFACE_ACCESS;

    ul_pdr->src_if_type_presence = true;
    ul_pdr->src_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    ul_pdr->outer_header_removal_len = 1;
    ul_pdr->outer_header_removal.description =
        OGS_PFCP_OUTER_HEADER_REMOVAL_GTPU_UDP_IP;

    /* FAR */
    dl_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(dl_far);
    bearer->dl_far = dl_far;

    ogs_assert(sess->session.name);
    dl_far->apn = ogs_strdup(sess->session.name);
    ogs_assert(dl_far->apn);

    dl_far->dst_if = OGS_PFCP_INTERFACE_ACCESS;

    dl_far->dst_if_type_presence = true;
    dl_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N3_3GPP_ACCESS;

    ogs_pfcp_pdr_associate_far(dl_pdr, dl_far);

    dl_far->apply_action =
        OGS_PFCP_APPLY_ACTION_BUFF| OGS_PFCP_APPLY_ACTION_NOCP;
    ogs_assert(sess->pfcp.bar);

    ul_far = ogs_pfcp_far_add(&sess->pfcp);
    ogs_assert(ul_far);
    bearer->ul_far = ul_far;

    ogs_assert(sess->session.name);
    ul_far->apn = ogs_strdup(sess->session.name);
    ogs_assert(ul_far->apn);

    ul_far->dst_if = OGS_PFCP_INTERFACE_CORE;

    ul_far->dst_if_type_presence = true;
    ul_far->dst_if_type = OGS_PFCP_3GPP_INTERFACE_TYPE_N6;

    ogs_pfcp_pdr_associate_far(ul_pdr, ul_far);

    ul_far->apply_action = OGS_PFCP_APPLY_ACTION_FORW;

    bearer->sess_id = sess->id;

    ogs_list_add(&sess->bearer_list, bearer);

    smf_metrics_inst_global_inc(SMF_METR_GLOB_GAUGE_BEARERS_ACTIVE);
    return bearer;
}

int smf_um_find(smf_sess_t *sess, const char *um_id)
{
    int i;

    ogs_assert(sess);
    if (!um_id) return -1;
    for (i = 0; i < sess->policy.num_of_um; i++)
        if (sess->policy.um[i].id && !strcmp(sess->policy.um[i].id, um_id))
            return i;
    return -1;
}

int smf_um_find_by_urr(smf_sess_t *sess, uint32_t urr_id)
{
    int i;

    ogs_assert(sess);
    for (i = 0; i < sess->policy.num_of_um; i++)
        if (sess->policy.um[i].urr && sess->policy.um[i].urr->id == urr_id)
            return i;
    return -1;
}

int smf_um_add(smf_sess_t *sess, const char *um_id)
{
    int i;

    ogs_assert(sess);
    ogs_assert(um_id);
    if ((i = smf_um_find(sess, um_id)) >= 0) return i;
    if (sess->policy.num_of_um >= SMF_MAX_NUM_OF_UM) {
        ogs_error("Too many usage monitoring control instances [%d]", SMF_MAX_NUM_OF_UM);
        return -1;
    }
    i = sess->policy.num_of_um;
    memset(&sess->policy.um[i], 0, sizeof(sess->policy.um[i]));
    sess->policy.um[i].id = ogs_strdup(um_id);
    ogs_assert(sess->policy.um[i].id);
    sess->policy.um[i].urr = ogs_pfcp_urr_add(&sess->pfcp);
    if (!sess->policy.um[i].urr) {
        ogs_error("ogs_pfcp_urr_add() failed for the usage monitoring instance [%s]", um_id);
        ogs_free(sess->policy.um[i].id);
        memset(&sess->policy.um[i], 0, sizeof(sess->policy.um[i]));
        return -1;
    }
    sess->policy.um[i].urr->meas_method =
        OGS_PFCP_MEASUREMENT_METHOD_VOLUME|OGS_PFCP_MEASUREMENT_METHOD_DURATION;
    /* the time of the usage is metered from the creation of the URR */
    sess->policy.um[i].urr->meas_info.istm = 1;
    sess->policy.num_of_um++;
    return i;
}

/*
 * A Query URR whose usage report did not come (the UP function did not answer or had no usage to report): the PCF asked for the usage
 * and gets it as zero, so that what waits for the report (the deletion of an application session) is not left waiting.
 */
void smf_um_report_unanswered_queries(smf_sess_t *sess)
{
    int i;

    ogs_assert(sess);
    for (i = 0; i < sess->policy.num_of_um; i++) {
        if (!sess->policy.um[i].query_inflight)
            continue;
        sess->policy.um[i].query_inflight = false;
        smf_sbi_send_smpolicycontrol_usage_report(sess, sess->policy.um[i].id, 0, 0, 0, 0);
    }
}

void smf_um_urr_update(smf_sess_t *sess, int index)
{
    ogs_pfcp_urr_t *urr;

    ogs_assert(sess);
    ogs_assert(index >= 0 && index < sess->policy.num_of_um);
    urr = sess->policy.um[index].urr;
    ogs_assert(urr);

    memset(&urr->vol_threshold, 0, sizeof(urr->vol_threshold));
    urr->time_threshold = 0;
    memset(&urr->rep_triggers, 0, sizeof(urr->rep_triggers));
    if (!sess->policy.um[index].armed)
        return;

    if (sess->policy.um[index].volume_threshold) {
        urr->vol_threshold.tovol = 1;
        urr->vol_threshold.total_volume = sess->policy.um[index].volume_threshold;
    }
    if (sess->policy.um[index].volume_threshold_uplink) {
        urr->vol_threshold.ulvol = 1;
        urr->vol_threshold.uplink_volume = sess->policy.um[index].volume_threshold_uplink;
    }
    if (sess->policy.um[index].volume_threshold_downlink) {
        urr->vol_threshold.dlvol = 1;
        urr->vol_threshold.downlink_volume = sess->policy.um[index].volume_threshold_downlink;
    }
    if (urr->vol_threshold.flags)
        urr->rep_triggers.volume_threshold = 1;
    if (sess->policy.um[index].time_threshold) {
        urr->time_threshold = sess->policy.um[index].time_threshold;
        urr->rep_triggers.time_threshold = 1;
    }
}

int smf_bearer_remove(smf_bearer_t *bearer)
{
    smf_sess_t *sess = NULL;
    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    ogs_list_remove(&sess->bearer_list, bearer);
    if (ogs_list_exists(&sess->qos_flow_to_modify_list, &bearer->to_modify_node))
        ogs_list_remove(&sess->qos_flow_to_modify_list, &bearer->to_modify_node);

    ogs_assert(bearer->dl_pdr);
    ogs_pfcp_pdr_remove(bearer->dl_pdr);
    ogs_assert(bearer->ul_pdr);
    ogs_pfcp_pdr_remove(bearer->ul_pdr);
    ogs_assert(bearer->dl_far);
    ogs_pfcp_far_remove(bearer->dl_far);
    ogs_assert(bearer->ul_far);
    ogs_pfcp_far_remove(bearer->ul_far);
    if (bearer->urr)
        ogs_pfcp_urr_remove(bearer->urr);
    if (bearer->qer)
        ogs_pfcp_qer_remove(bearer->qer);

    if (bearer->pcc_rule.name)
        ogs_free(bearer->pcc_rule.name);
    if (bearer->pcc_rule.id)
        ogs_free(bearer->pcc_rule.id);
    if (bearer->pcc_rule.um_id)
        ogs_free(bearer->pcc_rule.um_id);
    if (bearer->pgw_s5u_addr)
        ogs_freeaddrinfo(bearer->pgw_s5u_addr);
    if (bearer->pgw_s5u_addr6)
        ogs_freeaddrinfo(bearer->pgw_s5u_addr6);

    smf_pf_remove_all(bearer);

    smf_pf_identifier_pool_final(bearer);

    if (SMF_IS_QOF_FLOW(bearer))
        ogs_pool_free(&sess->qfi_pool, bearer->qfi_node);

    ogs_pool_id_free(&smf_bearer_pool, bearer);

    smf_metrics_inst_global_dec(SMF_METR_GLOB_GAUGE_BEARERS_ACTIVE);
    return OGS_OK;
}

void smf_bearer_remove_all(smf_sess_t *sess)
{
    smf_bearer_t *bearer = NULL, *next_bearer = NULL;

    ogs_assert(sess);
    ogs_list_for_each_safe(&sess->bearer_list, next_bearer, bearer)
        smf_bearer_remove(bearer);
}

smf_bearer_t *smf_bearer_find_by_pgw_s5u_teid(
        smf_sess_t *sess, uint32_t pgw_s5u_teid)
{
    smf_bearer_t *bearer = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->bearer_list, bearer) {
        if (bearer->pgw_s5u_teid == pgw_s5u_teid)
            return bearer;
    }

    return NULL;
}

smf_bearer_t *smf_bearer_find_by_ebi(smf_sess_t *sess, uint8_t ebi)
{
    smf_bearer_t *bearer = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->bearer_list, bearer) {
        if (bearer->ebi == ebi)
            return bearer;
    }

    return NULL;
}

smf_bearer_t *smf_bearer_find_by_pcc_rule_name(
        smf_sess_t *sess, char *pcc_rule_name)
{
    smf_bearer_t *bearer = NULL;

    ogs_assert(sess);
    ogs_assert(pcc_rule_name);

    ogs_list_for_each(&sess->bearer_list, bearer) {
        if (bearer->pcc_rule.name &&
            strcmp(bearer->pcc_rule.name, pcc_rule_name) == 0)
            return bearer;
    }

    return NULL;
}

smf_bearer_t *smf_bearer_find_by_pdr_id(
        smf_sess_t *sess, ogs_pfcp_pdr_id_t pdr_id)
{
    smf_bearer_t *bearer = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->bearer_list, bearer) {
        ogs_pfcp_pdr_t *dl_pdr = NULL;
        ogs_pfcp_pdr_t *ul_pdr = NULL;

        dl_pdr = bearer->dl_pdr;
        ogs_assert(dl_pdr);
        ul_pdr = bearer->ul_pdr;
        ogs_assert(ul_pdr);

        if (dl_pdr->id == pdr_id || ul_pdr->id == pdr_id)
            return bearer;
    }

    return NULL;
}

void smf_bearer_tft_update(smf_bearer_t *bearer)
{
    smf_pf_t *pf = NULL;
    smf_sess_t *sess = NULL;
    bool mpx_ok;
    ogs_pfcp_pdr_t *dl_pdr = NULL, *ul_pdr = NULL;

    ogs_assert(bearer);

    dl_pdr = bearer->dl_pdr;
    ogs_assert(dl_pdr);
    ul_pdr = bearer->ul_pdr;
    ogs_assert(ul_pdr);

    dl_pdr->num_of_flow = 0;
    ul_pdr->num_of_flow = 0;

    /* the filters carry the (S)RTP multiplexed media information only to a UP function that supports it (TS 29.244 V19.6.0 clause 5.38.6) */
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);
    mpx_ok = sess->pfcp_node && sess->pfcp_node->up_function_features.muxmf;

    memset(dl_pdr->flow, 0, sizeof(dl_pdr->flow));
    memset(ul_pdr->flow, 0, sizeof(ul_pdr->flow));
    dl_pdr->num_of_flow = 0;
    ul_pdr->num_of_flow = 0;

    ogs_list_for_each(&bearer->pf_list, pf) {
        if (!mpx_ok && (pf->num_of_mpx_dl || pf->num_of_mpx_ul))
            ogs_warn("The UP function does not support MUXMF: the (S)RTP multiplexed media information of a flow is not sent");
        if (pf->direction == OGS_FLOW_DOWNLINK_ONLY) {
            dl_pdr->flow[dl_pdr->num_of_flow].fd = 1;
            dl_pdr->flow[dl_pdr->num_of_flow].description =
                pf->flow_description;
            if (mpx_ok && pf->num_of_mpx_dl) {
                dl_pdr->flow[dl_pdr->num_of_flow].smmii = 1;
                dl_pdr->flow[dl_pdr->num_of_flow].num_of_mpx = pf->num_of_mpx_dl;
                dl_pdr->flow[dl_pdr->num_of_flow].mpx = pf->mpx_dl;
            }
            dl_pdr->num_of_flow++;
        } else if (pf->direction == OGS_FLOW_UPLINK_ONLY) {
            ul_pdr->flow[ul_pdr->num_of_flow].fd = 1;
            ul_pdr->flow[ul_pdr->num_of_flow].description =
                pf->flow_description;
            if (mpx_ok && pf->num_of_mpx_ul) {
                ul_pdr->flow[ul_pdr->num_of_flow].smmii = 1;
                ul_pdr->flow[ul_pdr->num_of_flow].num_of_mpx = pf->num_of_mpx_ul;
                ul_pdr->flow[ul_pdr->num_of_flow].mpx = pf->mpx_ul;
            }
            ul_pdr->num_of_flow++;
        } else if (pf->direction == OGS_FLOW_BIDIRECTIONAL) {
            dl_pdr->flow[dl_pdr->num_of_flow].fd = 1;
            dl_pdr->flow[dl_pdr->num_of_flow].description =
                pf->flow_description;
            dl_pdr->flow[dl_pdr->num_of_flow].bid = 1;
            dl_pdr->flow[dl_pdr->num_of_flow].sdf_filter_id = pf->sdf_filter_id;
            if (mpx_ok && pf->num_of_mpx_dl) {
                dl_pdr->flow[dl_pdr->num_of_flow].smmii = 1;
                dl_pdr->flow[dl_pdr->num_of_flow].num_of_mpx = pf->num_of_mpx_dl;
                dl_pdr->flow[dl_pdr->num_of_flow].mpx = pf->mpx_dl;
            }
            dl_pdr->num_of_flow++;
            ul_pdr->flow[ul_pdr->num_of_flow].bid = 1;
            ul_pdr->flow[ul_pdr->num_of_flow].sdf_filter_id = pf->sdf_filter_id;
            if (mpx_ok && pf->num_of_mpx_ul) {
                ul_pdr->flow[ul_pdr->num_of_flow].smmii = 1;
                ul_pdr->flow[ul_pdr->num_of_flow].num_of_mpx = pf->num_of_mpx_ul;
                ul_pdr->flow[ul_pdr->num_of_flow].mpx = pf->mpx_ul;
            }
            ul_pdr->num_of_flow++;
        } else {
            ogs_fatal("Unsupported direction [%d]", pf->direction);
            ogs_assert_if_reached();
        }
    }
}

void smf_bearer_qos_update(smf_bearer_t *bearer)
{
    smf_sess_t *sess = NULL;

    ogs_pfcp_pdr_t *dl_pdr = NULL, *ul_pdr = NULL;
    ogs_pfcp_qer_t *qer = NULL;

    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    dl_pdr = bearer->dl_pdr;
    ogs_assert(dl_pdr);
    ul_pdr = bearer->ul_pdr;
    ogs_assert(ul_pdr);

    qer = bearer->qer;
    if (!qer) {
        qer = ogs_pfcp_qer_add(&sess->pfcp);
        ogs_assert(qer);
        bearer->qer = qer;
    }

    ogs_pfcp_pdr_associate_qer(dl_pdr, qer);
    ogs_pfcp_pdr_associate_qer(ul_pdr, qer);

    qer->mbr.uplink = bearer->qos.mbr.uplink;
    qer->mbr.downlink = bearer->qos.mbr.downlink;
    qer->gbr.uplink = bearer->qos.gbr.uplink;
    qer->gbr.downlink = bearer->qos.gbr.downlink;
}

smf_bearer_t *smf_default_bearer_in_sess(smf_sess_t *sess)
{
    ogs_assert(sess);
    return ogs_list_first(&sess->bearer_list);
}

smf_ue_t *smf_ue_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&smf_ue_pool, id);
}

smf_sess_t *smf_sess_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&smf_sess_pool, id);
}

smf_bearer_t *smf_bearer_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&smf_bearer_pool, id);
}

smf_bearer_t *smf_qos_flow_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&smf_bearer_pool, id);
}

smf_pf_t *smf_pf_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&smf_pf_pool, id);
}

smf_pf_t *smf_pf_add(smf_bearer_t *bearer)
{
    smf_sess_t *sess = NULL;
    smf_pf_t *pf = NULL;

    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    ogs_pool_id_calloc(&smf_pf_pool, &pf);
    ogs_assert(pf);

    ogs_pool_alloc(&bearer->pf_identifier_pool, &pf->identifier_node);
    if (!pf->identifier_node) {
        ogs_error("smf_pf_add: Expectation `pf->identifier_node' failed");
        ogs_pool_id_free(&smf_pf_pool, pf);
        return NULL;
    }

    pf->identifier = *(pf->identifier_node);
    ogs_assert(pf->identifier > 0 && pf->identifier <=
            OGS_MAX_NUM_OF_FLOW_IN_BEARER);

    ogs_pool_alloc(&sess->pf_precedence_pool, &pf->precedence_node);
    if (!pf->precedence_node) {
        ogs_error("smf_pf_add: Expectation `pf->precedence_node' failed");
        ogs_pool_free(&bearer->pf_identifier_pool, pf->identifier_node);
        ogs_pool_id_free(&smf_pf_pool, pf);
        return NULL;
    }

    pf->precedence = *(pf->precedence_node);
    ogs_assert(pf->precedence > 0 && pf->precedence <=
            (OGS_MAX_NUM_OF_BEARER * OGS_MAX_NUM_OF_FLOW_IN_BEARER));

    /* Re-use 'pf_precedence_pool' to generate SDF Filter ID */
    pf->sdf_filter_id = *(pf->precedence_node);

    pf->bearer_id = bearer->id;

    ogs_list_add(&bearer->pf_list, pf);

    return pf;
}

int smf_pf_remove(smf_pf_t *pf)
{
    smf_sess_t *sess = NULL;
    smf_bearer_t *bearer = NULL;

    ogs_assert(pf);
    bearer = smf_bearer_find_by_id(pf->bearer_id);
    ogs_assert(bearer);
    sess = smf_sess_find_by_id(bearer->sess_id);
    ogs_assert(sess);

    ogs_list_remove(&bearer->pf_list, pf);
    if (pf->flow_description)
        ogs_free(pf->flow_description);
    ogs_pfcp_mpx_free(pf->mpx_dl, pf->num_of_mpx_dl);
    ogs_pfcp_mpx_free(pf->mpx_ul, pf->num_of_mpx_ul);

    if (pf->identifier_node)
        ogs_pool_free(&bearer->pf_identifier_pool, pf->identifier_node);
    if (pf->precedence_node)
        ogs_pool_free(
                &sess->pf_precedence_pool, pf->precedence_node);

    ogs_pool_id_free(&smf_pf_pool, pf);

    return OGS_OK;
}

static void mpx_from_text(const char *text, uint8_t *num, ogs_pfcp_mpx_t **mpx)
{
    cJSON *array = NULL, *item = NULL;
    int count = 0;

    *num = 0;
    *mpx = NULL;
    if (!text || !text[0])
        return;
    array = cJSON_Parse(text);
    if (!cJSON_IsArray(array)) {
        ogs_error("The (S)RTP multiplexed media information is not a JSON array [%.40s]", text);
        cJSON_Delete(array);
        return;
    }
    *mpx = ogs_calloc(cJSON_GetArraySize(array), sizeof(ogs_pfcp_mpx_t));
    ogs_assert(*mpx);
    cJSON_ArrayForEach(item, array) {
        OpenAPI_mpx_media_info_t *info = OpenAPI_mpx_media_info_parseFromJSON(item);
        ogs_pfcp_mpx_t *m = &(*mpx)[count];

        if (!info) {
            ogs_error("Cannot parse an (S)RTP multiplexed media information");
            continue;
        }
        if (info->identification_tag && strlen(info->identification_tag) > 255) {
            /* its length is one octet (TS 29.244 V19.6.0 clause 8.2.5) */
            ogs_error("The Media Identification Tag is longer than 255 octets: the instance is dropped");
            OpenAPI_mpx_media_info_free(info);
            continue;
        }
        if (info->is_ssrc_id) {
            m->ssrc_presence = true;
            m->ssrc = (uint32_t)info->ssrc_id;
        }
        if (info->is_payload_type) {
            m->pt_presence = true;
            m->pt = info->payload_type & 0x7f;
        }
        if (info->identification_tag) {
            m->mid_presence = true;
            m->mid_len = strlen(info->identification_tag);
            if (m->mid_len) {
                m->mid = ogs_malloc(m->mid_len);
                ogs_assert(m->mid);
                memcpy(m->mid, info->identification_tag, m->mid_len);
            }
        }
        if (info->is_rtp_sdes_hdr_ext_id) {
            m->rhid_presence = true;
            m->rhid = info->rtp_sdes_hdr_ext_id;
        }
        if (info->is_rtcp_packet_type) {
            m->rtcp_presence = true;
            m->rtcp_type = info->rtcp_packet_type;
        }
        OpenAPI_mpx_media_info_free(info);
        count++;
    }
    cJSON_Delete(array);
    if (!count) {
        ogs_free(*mpx);
        *mpx = NULL;
    }
    *num = count;
}

void smf_pf_set_mpx(smf_pf_t *pf, const char *dl, const char *ul)
{
    ogs_assert(pf);

    ogs_pfcp_mpx_free(pf->mpx_dl, pf->num_of_mpx_dl);
    ogs_pfcp_mpx_free(pf->mpx_ul, pf->num_of_mpx_ul);
    mpx_from_text(dl, &pf->num_of_mpx_dl, &pf->mpx_dl);
    mpx_from_text(ul, &pf->num_of_mpx_ul, &pf->mpx_ul);
}

void smf_pf_remove_all(smf_bearer_t *bearer)
{
    smf_pf_t *pf = NULL, *next_pf = NULL;

    ogs_assert(bearer);
    ogs_list_for_each_safe(&bearer->pf_list, next_pf, pf)
        smf_pf_remove(pf);
}

smf_pf_t *smf_pf_find_by_identifier(
        smf_bearer_t *bearer, uint8_t identifier)
{
    smf_pf_t *pf = NULL;

    ogs_list_for_each(&bearer->pf_list, pf) {
        if (pf->identifier == identifier) return pf;
    }

    return NULL;
}

smf_pf_t *smf_pf_find_by_flow(
    smf_bearer_t *bearer, uint8_t direction, char *flow_description)
{
    smf_pf_t *pf = NULL;

    ogs_list_for_each(&bearer->pf_list, pf) {
        if ((pf->direction == direction) &&
            (!strcmp(pf->flow_description, flow_description))) {
            return pf;
        }
    }

    return NULL;
}

smf_pf_t *smf_pf_first(smf_bearer_t *bearer)
{
    return ogs_list_first(&bearer->pf_list);
}

smf_pf_t *smf_pf_next(smf_pf_t *pf)
{
    return ogs_list_next(pf);
}

/*
 * The following code is stolen from osmo-ggsn.
 * https://github.com/osmocom/osmo-ggsn/blob/master/ggsn/pco.c#L26-L43
 */

/* determine if IPCP contains given option */
static const uint8_t *ipcp_contains_option(
    const ogs_pco_ipcp_t *ipcp, size_t ipcp_len,
    enum ogs_pco_ipcp_options opt, size_t opt_minlen)
{
    const uint8_t *cur_opt = (const uint8_t *)ipcp->options;

    /* iterate over Options and check if protocol contained */
    while (cur_opt + sizeof(struct ogs_pco_ipcp_options_s) <=
            (uint8_t*)ipcp + ipcp_len) {
        const struct ogs_pco_ipcp_options_s *cur_opt_hdr =
            (const struct ogs_pco_ipcp_options_s *)cur_opt;
        /* length value includes 2 bytes type/length */
        if (cur_opt_hdr->len < 2)
            return NULL;
        if (cur_opt_hdr->type == opt &&
            cur_opt_hdr->len >= 2 + opt_minlen)
            return cur_opt;
        cur_opt += cur_opt_hdr->len;
    }
    return NULL;
}

#include "../version.h"
static const char *pap_welcome = "Welcome to open5gs-smfd " OPEN5GS_VERSION;

int smf_pco_build(uint8_t *pco_buf, uint8_t *buffer, int length)
{
    int rv;
    ogs_pco_t ue, smf;
    ogs_pco_pap_t pco_pap;
    ogs_pco_chap_t pco_chap;
#define OGS_PCO_MAX_NUM_OF_IPCP 4
    ogs_pco_ipcp_t pco_ipcp[OGS_PCO_MAX_NUM_OF_IPCP];
    int num_of_ipcp;
    int pco_size = 0;
    ogs_ipsubnet_t dns_primary, dns_secondary, dns6_primary, dns6_secondary;
    ogs_ipsubnet_t p_cscf, p_cscf6;
    int size = 0;
    int i = 0;
    uint16_t mtu = 0;

    ogs_assert(pco_buf);
    ogs_assert(buffer);
    ogs_assert(length);

    num_of_ipcp = 0;
    memset(&pco_ipcp, 0, sizeof(pco_ipcp));

    size = ogs_pco_parse(&ue, buffer, length);
    if (size != length) {
        ogs_error("ogs_pco_parse() failed [size:%d != length:%d]",
                size, length);
        return 0;
    }

    memset(&smf, 0, sizeof(ogs_pco_t));
    smf.ext = ue.ext;
    smf.configuration_protocol = ue.configuration_protocol;

    for (i = 0; i < ue.num_of_id; i++) {
        uint8_t *data = ue.ids[i].data;
        switch(ue.ids[i].id) {
        case OGS_PCO_ID_PASSWORD_AUTHENTICATION_PROTOCOL:
            if (data[0] == 1) { /* Code : Authenticate-Request */
                memset(&pco_pap, 0, sizeof(ogs_pco_pap_t));

                pco_pap.welcome_len = strlen(pap_welcome);
                memcpy(pco_pap.welcome, pap_welcome, pco_pap.welcome_len);

                pco_size =
                    4 + /* sizeof(code+identifier+len) */
                    1 + /* sizeof(welcome_len) */
                    pco_pap.welcome_len;

                pco_pap.code = 2; /* Code : Authenticate-Ack */
                pco_pap.identifier = data[1]; /* Identifier */
                pco_pap.len = htobe16(pco_size);

                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = pco_size;
                smf.ids[smf.num_of_id].data = (uint8_t *)&pco_pap;
                smf.num_of_id++;
            }
            break;
        case OGS_PCO_ID_CHALLENGE_HANDSHAKE_AUTHENTICATION_PROTOCOL:
            if (data[0] == 2) { /* Code : Response */
                memset(&pco_chap, 0, sizeof(ogs_pco_chap_t));
                pco_size = 4; /* sizeof(code+identifier+len) */

                pco_chap.code = 3; /* Code : Success */
                pco_chap.identifier = data[1]; /* Identifier */
                pco_chap.len = htobe16(pco_size);

                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = pco_size;
                smf.ids[smf.num_of_id].data = (uint8_t *)&pco_chap;
                smf.num_of_id++;
            }
            break;
        case OGS_PCO_ID_INTERNET_PROTOCOL_CONTROL_PROTOCOL:
            if (data[0] == 1) { /* Code : Configuration Request */
                ogs_pco_ipcp_t *ipcp = (ogs_pco_ipcp_t *)data;
                uint16_t in_len = 0;
                uint16_t out_len = 0;
                int num_of_option = 0;

                ogs_assert(smf_self()->dns[0] || smf_self()->dns[1]);

                ogs_assert(ipcp);
                in_len = be16toh(ipcp->len);

                ogs_assert(num_of_ipcp <= OGS_PCO_MAX_NUM_OF_IPCP);
                pco_ipcp[num_of_ipcp].code = 2; /* Code : Configuration Ack */
                pco_ipcp[num_of_ipcp].identifier = ipcp->identifier; /* ID: Needs to match request */

                out_len = 4;
                /* Primary DNS Server IP Address */
                if (smf_self()->dns[0] &&
                    ipcp_contains_option(ipcp, in_len,
                        OGS_IPCP_OPT_PRIMARY_DNS, 4)) {
                    rv = ogs_ipsubnet(
                            &dns_primary, smf_self()->dns[0], NULL);
                    ogs_assert(rv == OGS_OK);
                    ogs_assert(
                            num_of_option <= OGS_PCO_MAX_NUM_OF_IPCP_OPTIONS);
                    pco_ipcp[num_of_ipcp].options[num_of_option].type =
                        OGS_IPCP_OPT_PRIMARY_DNS;
                    pco_ipcp[num_of_ipcp].options[num_of_option].len = 6;
                    pco_ipcp[num_of_ipcp].options[num_of_option].addr =
                        dns_primary.sub[0];
                    num_of_option++;

                    out_len += 6;
                }

                /* Secondary DNS Server IP Address */
                if (smf_self()->dns[1] &&
                    ipcp_contains_option(ipcp, in_len,
                        OGS_IPCP_OPT_SECONDARY_DNS, 4)) {
                    rv = ogs_ipsubnet(
                            &dns_secondary, smf_self()->dns[1], NULL);
                    ogs_assert(rv == OGS_OK);
                    ogs_assert(
                            num_of_option <= OGS_PCO_MAX_NUM_OF_IPCP_OPTIONS);
                    pco_ipcp[num_of_ipcp].options[num_of_option].type =
                        OGS_IPCP_OPT_SECONDARY_DNS;
                    pco_ipcp[num_of_ipcp].options[num_of_option].len = 6;
                    pco_ipcp[num_of_ipcp].options[num_of_option].addr =
                        dns_secondary.sub[0];
                    num_of_option++;

                    out_len += 6;
                }

                pco_ipcp[num_of_ipcp].len = htobe16(out_len);

                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = out_len;
                smf.ids[smf.num_of_id].data = (uint8_t *)&pco_ipcp[num_of_ipcp];

                num_of_ipcp++;

                smf.num_of_id++;
            }
            break;
        case OGS_PCO_ID_DNS_SERVER_IPV4_ADDRESS_REQUEST:
            if (smf_self()->dns[0]) {
                rv = ogs_ipsubnet(
                        &dns_primary, smf_self()->dns[0], NULL);
                ogs_assert(rv == OGS_OK);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = OGS_IPV4_LEN;
                smf.ids[smf.num_of_id].data = dns_primary.sub;
                smf.num_of_id++;
            }

            if (smf_self()->dns[1]) {
                rv = ogs_ipsubnet(
                        &dns_secondary, smf_self()->dns[1], NULL);
                ogs_assert(rv == OGS_OK);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = OGS_IPV4_LEN;
                smf.ids[smf.num_of_id].data = dns_secondary.sub;
                smf.num_of_id++;
            }
            break;
        case OGS_PCO_ID_DNS_SERVER_IPV6_ADDRESS_REQUEST:
            if (smf_self()->dns6[0]) {
                rv = ogs_ipsubnet(
                        &dns6_primary, smf_self()->dns6[0], NULL);
                ogs_assert(rv == OGS_OK);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = OGS_IPV6_LEN;
                smf.ids[smf.num_of_id].data = dns6_primary.sub;
                smf.num_of_id++;
            }

            if (smf_self()->dns6[1]) {
                rv = ogs_ipsubnet(
                        &dns6_secondary, smf_self()->dns6[1], NULL);
                ogs_assert(rv == OGS_OK);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = OGS_IPV6_LEN;
                smf.ids[smf.num_of_id].data = dns6_secondary.sub;
                smf.num_of_id++;
            }
            break;
        case OGS_PCO_ID_P_CSCF_IPV4_ADDRESS_REQUEST:
            if (smf_self()->num_of_p_cscf) {
                rv = ogs_ipsubnet(&p_cscf,
                    smf_self()->p_cscf[smf_self()->p_cscf_index], NULL);
                ogs_assert(rv == OGS_OK);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = OGS_IPV4_LEN;
                smf.ids[smf.num_of_id].data = p_cscf.sub;
                smf.num_of_id++;

                smf_self()->p_cscf_index++;
                smf_self()->p_cscf_index %= smf_self()->num_of_p_cscf;
            }
            break;
        case OGS_PCO_ID_P_CSCF_IPV6_ADDRESS_REQUEST:
            if (smf_self()->num_of_p_cscf6) {
                rv = ogs_ipsubnet(&p_cscf6,
                    smf_self()->p_cscf6[smf_self()->p_cscf6_index], NULL);
                ogs_assert(rv == OGS_OK);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = OGS_IPV6_LEN;
                smf.ids[smf.num_of_id].data = p_cscf6.sub;
                smf.num_of_id++;

                smf_self()->p_cscf6_index++;
                smf_self()->p_cscf6_index %= smf_self()->num_of_p_cscf6;
            }
            break;
        case OGS_PCO_ID_IPV4_LINK_MTU_REQUEST:
            if (smf_self()->mtu) {
                mtu = htobe16(smf_self()->mtu);
                smf.ids[smf.num_of_id].id = ue.ids[i].id;
                smf.ids[smf.num_of_id].len = sizeof(uint16_t);
                smf.ids[smf.num_of_id].data = &mtu;
                smf.num_of_id++;
            }
            break;
        case OGS_PCO_ID_IP_ADDRESS_ALLOCATION_VIA_NAS_SIGNALLING:
            /* TODO */
            break;
        case OGS_PCO_ID_MS_SUPPORTS_BCM:
            /* TODO */
            break;
        case OGS_PCO_ID_MS_SUPPORT_LOCAL_ADDR_TFT_INDICATOR:
            smf.ids[smf.num_of_id].id = ue.ids[i].id;
            smf.ids[smf.num_of_id].len = 0;
            smf.ids[smf.num_of_id].data = 0;
            smf.num_of_id++;
            break;
        case OGS_PCO_ID_P_CSCF_RE_SELECTION_SUPPORT:
            /* TODO */
            break;
        default:
            ogs_warn("Unknown PCO ID:(0x%x)", ue.ids[i].id);
        }
    }

    size = ogs_pco_build(pco_buf, OGS_MAX_PCO_LEN, &smf);
    ogs_expect(size > 0);
    return size;
}

void smf_qfi_pool_init(smf_sess_t *sess)
{
    ogs_assert(sess);

    ogs_pool_create(&sess->qfi_pool, OGS_MAX_QOS_FLOW_ID);
    ogs_pool_sequence_id_generate(&sess->qfi_pool);
}

void smf_qfi_pool_final(smf_sess_t *sess)
{
    ogs_assert(sess);

    ogs_pool_destroy(&sess->qfi_pool);
}

void smf_pf_identifier_pool_init(smf_bearer_t *bearer)
{
    ogs_assert(bearer);

    ogs_pool_create(&bearer->pf_identifier_pool, OGS_MAX_NUM_OF_FLOW_IN_BEARER);
    ogs_pool_sequence_id_generate(&bearer->pf_identifier_pool);
}

void smf_pf_identifier_pool_final(smf_bearer_t *bearer)
{
    ogs_assert(bearer);

    ogs_pool_destroy(&bearer->pf_identifier_pool);
}

void smf_pf_precedence_pool_init(smf_sess_t *sess)
{
    ogs_assert(sess);

    ogs_pool_create(&sess->pf_precedence_pool,
            OGS_MAX_NUM_OF_BEARER * OGS_MAX_NUM_OF_FLOW_IN_BEARER);
    ogs_pool_sequence_id_generate(&sess->pf_precedence_pool);
}

void smf_pf_precedence_pool_final(smf_sess_t *sess)
{
    ogs_assert(sess);

    ogs_pool_destroy(&sess->pf_precedence_pool);
}

static void stats_add_smf_session(void)
{
    num_of_smf_sess = num_of_smf_sess + 1;
    ogs_info("[Added] Number of SMF-Sessions is now %d", num_of_smf_sess);
}

static void stats_remove_smf_session(smf_sess_t *sess)
{
    ogs_assert(sess);

    num_of_smf_sess = num_of_smf_sess - 1;
    ogs_info("[Removed] Number of SMF-Sessions is now %d", num_of_smf_sess);
}

int smf_instance_get_load(void)
{
    return (((ogs_pool_size(&smf_sess_pool) -
            ogs_pool_avail(&smf_sess_pool)) * 100) /
            ogs_pool_size(&smf_sess_pool));
}

int smf_integrity_protection_indication_value2enum(const char *value)
{
    ogs_assert(value);
    if (!strcmp(value, "required"))
        return NGAP_IntegrityProtectionIndication_required;
    else if (!strcmp(value, "preferred"))
        return NGAP_IntegrityProtectionIndication_preferred;
    else if (!strcmp(value, "not-needed"))
        return NGAP_IntegrityProtectionIndication_not_needed;
    else {
        ogs_error("Invalid value[%s]", value);
        return -1;
    }
}
int smf_confidentiality_protection_indication_value2enum(const char *value)
{
    ogs_assert(value);
    return smf_integrity_protection_indication_value2enum(value);
}
int smf_maximum_integrity_protected_data_rate_uplink_value2enum(
        const char *value)
{
    ogs_assert(value);
    if (!strcmp(value, "bitrate64kbs"))
        return NGAP_MaximumIntegrityProtectedDataRate_bitrate64kbs;
    else if (!strcmp(value, "maximum-UE-rate"))
        return NGAP_MaximumIntegrityProtectedDataRate_maximum_UE_rate;
    else {
        ogs_error("Invalid value[%s]", value);
        return -1;
    }
}
int smf_maximum_integrity_protected_data_rate_downlink_value2enum(
        const char *value)
{
    ogs_assert(value);
    return smf_maximum_integrity_protected_data_rate_uplink_value2enum(value);
}

static ogs_tmgi_t *smf_tmgi_add(void)
{
    ogs_tmgi_t *tmgi = NULL;

    ogs_pool_alloc(&tmgi_pool, &tmgi);
    if (!tmgi) {
        ogs_error("Maximum number of TMGIs[%" PRIu64 "] reached",
                  ogs_global_conf()->max.mbs.tmgis);
        return NULL;
    }
    memset(tmgi, 0, sizeof *tmgi);

    ogs_list_add(&self.tmgi_list, tmgi);

    ogs_info("[Added] Number of TMGIs in SMF is now %d",
                ogs_list_count(&self.tmgi_list));

    return tmgi;
}

static void smf_tmgi_remove(ogs_tmgi_t *tmgi)
{
    ogs_assert(tmgi);

    ogs_list_remove(&self.tmgi_list, tmgi);

    if (tmgi->mbs_service_id)
        ogs_free(tmgi->mbs_service_id);

    if (tmgi->expiration_time)
        ogs_free(tmgi->expiration_time);

    ogs_pool_free(&tmgi_pool, tmgi);

    ogs_info("[Removed] Number of TMGIs in SMF is now %d",
                ogs_list_count(&self.tmgi_list));
}

static void smf_tmgi_remove_all(void)
{
    ogs_tmgi_t *tmgi = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.tmgi_list, next, tmgi)
        smf_tmgi_remove(tmgi);
}

int smf_tmgi_count(void)
{
    return ogs_list_count(&self.tmgi_list);
}

/* TS 23.003 V18.8.0 clause 30.2: "MBS Service ID uniquely identifies an MBS service within a PLMN."
 * Starting at "start", returns the first 6-digit MBS Service ID (000000 to FFFFFF, wrapping) that no TMGI of
 * tmgi_list with the same PLMN carries, or NULL when every value is taken. With fewer TMGIs than values it
 * ends after at most one step per TMGI. */
char *smf_tmgi_pick_mbs_service_id(
        ogs_list_t *tmgi_list, const ogs_plmn_id_t *plmn_id, uint32_t start)
{
    return smf_tmgi_pick_mbs_service_id_in_range(tmgi_list, plmn_id, start, 0, OGS_MAX_MBS_SERVICE_ID);
}

char *smf_tmgi_pick_mbs_service_id_in_range(ogs_list_t *tmgi_list, const ogs_plmn_id_t *plmn_id,
        uint32_t start, uint32_t first, uint32_t last)
{
    uint32_t tried, count = last - first + 1;

    ogs_assert(tmgi_list);
    ogs_assert(plmn_id);

    for (tried = 0; tried < count; tried++) {
        ogs_tmgi_t *tmgi = NULL;
        bool in_use = false;
        char *mbs_service_id = ogs_msprintf("%06X",
                first + (start - first + tried) % count);

        ogs_assert(mbs_service_id);
        in_use = smf_mbs_nrf_tmgi_is_shared(plmn_id, mbs_service_id);

        ogs_list_for_each(tmgi_list, tmgi) {
            if (tmgi->mbs_service_id &&
                ogs_plmn_id_mcc(&tmgi->plmn_id) == ogs_plmn_id_mcc(plmn_id) &&
                ogs_plmn_id_mnc(&tmgi->plmn_id) == ogs_plmn_id_mnc(plmn_id) &&
                ogs_plmn_id_mnc_len(&tmgi->plmn_id) ==
                    ogs_plmn_id_mnc_len(plmn_id) &&
                ogs_strcasecmp(tmgi->mbs_service_id, mbs_service_id) == 0) {
                in_use = true;
                break;
            }
        }

        if (!in_use)
            return mbs_service_id;

        ogs_free(mbs_service_id);
    }

    return NULL;
}

// Using the 2024-05-13T13:05:40.483504Z format (UTC)
char *smf_tmgi_gen_expiration_time(int validity_seconds)
{
    char *expiration_time = NULL;

    expiration_time = ogs_sbi_gmtime_string(
        ogs_time_now() + ogs_time_from_sec(validity_seconds));

    return expiration_time;
}

/* The maximum response time configured for a Namf_MBSBroadcast ContextCreate, if any. */
bool smf_mbs_max_response_time(int *seconds)
{
    ogs_assert(seconds);

    if (!self.has_mbs_max_response_time)
        return false;
    *seconds = self.mbs_max_response_time;
    return true;
}

bool smf_mbs_policy_control_enabled(smf_mbs_pcf_failure_action_e *action)
{
    if (action)
        *action = self.mbs_pcf_failure_action;
    return self.mbs_pcf_enabled;
}

bool smf_mbs_foreign_tmgi_configure(const char *value)
{
    return smf_mbs_config_bool(value, &self.mbs_accept_foreign_tmgi);
}

static bool area_session_id_of(const char *value, uint32_t *id);

bool smf_mbs_area_session_id_range_configure(const char *start, const char *end)
{
    uint32_t first = 0, last = 0;

    if (!area_session_id_of(start, &first) || !area_session_id_of(end, &last) || first > last)
        return false;
    self.mbs_area_session_id_first = first;
    self.mbs_area_session_id_last = last;
    return true;
}

static bool area_session_id_of(const char *value, uint32_t *id)
{
    char *end = NULL;

    if (!value || !isdigit((unsigned char)*value))
        return false;
    *id = strtoul(value, &end, 10);
    return !*end && strlen(value) <= 5 && *id <= UINT16_MAX;
}

bool smf_mbs_deactivate_on_release_configure(const char *value)
{
    return smf_mbs_config_bool(value, &self.mbs_deactivate_on_release);
}

bool smf_mbs_accepts_foreign_tmgi(void)
{
    return self.mbs_accept_foreign_tmgi;
}

bool smf_mbs_tmgi_validity_configure(const char *value)
{
    char *end = NULL;
    long seconds = value ? strtol(value, &end, 10) : 0;

    if (!value || !*value || *end || seconds <= 0 || seconds > INT_MAX)
        return false;
    self.mbs_tmgi_validity = (int)seconds;
    return true;
}

int smf_mbs_tmgi_validity(void)
{
    return self.mbs_tmgi_validity;
}

ogs_tmgi_t *smf_tmgi_add_foreign(const ogs_tmgi_t *received, bool *invalid)
{
    ogs_tmgi_t *tmgi = NULL;
    int i;

    ogs_assert(received);
    if (invalid)
        *invalid = false;

    /* TS 29.571 V18.12.0 Tmgi, mbsServiceId pattern '^[A-Fa-f0-9]{6}$' */
    if (!received->mbs_service_id || strlen(received->mbs_service_id) != 6) {
        if (invalid)
            *invalid = true;
        return NULL;
    }
    for (i = 0; i < 6; i++) {
        if (!isxdigit((unsigned char)received->mbs_service_id[i])) {
            if (invalid)
                *invalid = true;
            return NULL;
        }
    }

    if ((tmgi = smf_tmgi_add()) == NULL)
        return NULL;
    tmgi->mbs_service_id = ogs_strdup(received->mbs_service_id);
    ogs_assert(tmgi->mbs_service_id);
    memcpy(&tmgi->plmn_id, &received->plmn_id, sizeof(tmgi->plmn_id));
    return tmgi;
}

bool smf_mbs_individual_delivery_configure(const char *enabled, const char *n19mb_transport, const char *keep_n19mb)
{
    bool on = enabled && !strcmp(enabled, "true");

    if (enabled && !on && strcmp(enabled, "false"))
        return false;
    if (n19mb_transport && (!on || (strcmp(n19mb_transport, "unicast") && strcmp(n19mb_transport, "multicast"))))
        return false;
    if (keep_n19mb && (!on || (strcmp(keep_n19mb, "true") && strcmp(keep_n19mb, "false"))))
        return false;
    self.mbs_individual_delivery = on;
    self.mbs_keep_n19mb = keep_n19mb && !strcmp(keep_n19mb, "true");
    self.mbs_n19mb_multicast = n19mb_transport && !strcmp(n19mb_transport, "multicast");
    return true;
}

bool smf_mbs_out_of_area_grace_period_configure(const char *value)
{
    char *end = NULL;
    long seconds = 0;

    if (!value || *value < '0' || *value > '9')
        return false;
    seconds = strtol(value, &end, 10);
    if (*end || seconds < 1 || seconds > 86400)
        return false;
    self.mbs_out_of_area_grace_period = ogs_time_from_sec(seconds);
    return true;
}

bool smf_mbs_join_ahead_configure(const char *value)
{
    char *end = NULL;
    long seconds = 0;

    if (!value || *value < '0' || *value > '9')
        return false;
    seconds = strtol(value, &end, 10);
    if (*end || seconds > 30 * 86400)
        return false;
    self.has_mbs_join_ahead = true;
    self.mbs_join_ahead = ogs_time_from_sec(seconds);
    return true;
}

bool smf_mbs_policy_control_configure(const char *enabled, const char *failure_action)
{
    bool on = false;
    smf_mbs_pcf_failure_action_e act = SMF_MBS_PCF_FAILURE_ACTION_NONE;

    if (enabled) {
        if (!strcmp(enabled, "true"))
            on = true;
        else if (strcmp(enabled, "false"))
            return false;
    }
    if (failure_action) {
        if (!strcmp(failure_action, "reject"))
            act = SMF_MBS_PCF_FAILURE_ACTION_REJECT;
        else if (!strcmp(failure_action, "allow"))
            act = SMF_MBS_PCF_FAILURE_ACTION_ALLOW;
        else
            return false;
    }
    /* TS 29.537 V18.x cl. 5.2.2.2.2 leaves the action to "the internally configured failure actions": no default */
    if (on && act == SMF_MBS_PCF_FAILURE_ACTION_NONE)
        return false;

    self.mbs_pcf_enabled = on;
    self.mbs_pcf_failure_action = act;
    return true;
}

/* The time after which an NG-RAN that required the release of a broadcast MBS session gets it again, if configured. */
bool smf_mbs_ngran_restore_delay(int *seconds)
{
    ogs_assert(seconds);

    if (!self.has_mbs_ngran_restore_delay)
        return false;
    *seconds = self.mbs_ngran_restore_delay;
    return true;
}

bool smf_mbs_context_retry_delay(int *seconds)
{
    ogs_assert(seconds);

    if (!self.has_mbs_context_retry_delay)
        return false;
    *seconds = self.mbs_context_retry_delay;
    return true;
}

/* TS 29.571 V18.12.0 DateTime: an RFC 3339 date-time. */
bool smf_is_date_time(const char *date_time)
{
    ogs_time_t t;

    /* the library parser also takes a date alone; an RFC 3339 date-time has a time part, after a "T" */
    return date_time && strchr(date_time, 'T') &&
        ogs_sbi_time_from_string(&t, (char *)date_time);
}

/* TS 23.003 V18.8.0 clause 12.7.1: "The NID shall consist of 11 hexadecimal digits"; TS 29.571 V18.12.0
 * Nid, pattern '^[A-Fa-f0-9]{11}$'. */
bool smf_nid_is_valid(const char *nid)
{
    int i;

    if (!nid || strlen(nid) != 11)
        return false;
    for (i = 0; i < 11; i++)
        if (!isxdigit((unsigned char)nid[i]))
            return false;
    return true;
}

/* The NID of this MB-SMF's SNPN, or NULL when it belongs to a PLMN. */
const char *smf_own_nid(void)
{
    return self.nid;
}

/* TS 29.518 V19.8.0 table 6.5.6.2.2-1: “If an MB-SMF does not receive the S-NSSAI from the NEF/MBSF, the MB-SMF shall include a pre-configured default SNSSAI.”
 * [Implementation-defined] Jaime (UPV): it is the first slice of smf.info, else the first one of smf.mbsInfo, else SST 1 (eMBB)
 * without SD, the slice of the configuration files that come with the core. */
const ogs_s_nssai_t *smf_mbs_default_s_nssai(void)
{
    static const ogs_s_nssai_t embb = { .sst = 1, .sd.v = OGS_S_NSSAI_NO_SD_VALUE };
    const ogs_s_nssai_t *s_nssai = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;

    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_SMF && nf_info->smf.num_of_slice > 0)
            return &nf_info->smf.slice[0].s_nssai;
    }

    s_nssai = smf_mbs_nrf_first_s_nssai();
    return s_nssai ? s_nssai : &embb;
}

/* TS 23.003 V18.8.0 clause 30.2, item 3: "The MNC identifies the PLMN which the MB-SMF belongs to". That
 * PLMN is the first of the serving PLMNs of the configuration and, when none is configured, the PLMN of
 * the first tracking area of the SMF information (smf.info.tai). Returns false when the configuration
 * names no PLMN, so that a TMGI is never given an all-zero PLMN. */
bool smf_tmgi_own_plmn(ogs_plmn_id_t *plmn_id)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(plmn_id);

    if (ogs_local_conf()->num_of_serving_plmn_id > 0) {
        memcpy(plmn_id, &ogs_local_conf()->serving_plmn_id[0], sizeof(*plmn_id));
        return true;
    }

    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_SMF)
            continue;
        if (nf_info->smf.num_of_nr_tai > 0) {
            memcpy(plmn_id, &nf_info->smf.nr_tai[0].plmn_id, sizeof(*plmn_id));
            return true;
        }
    }

    return false;
}

ogs_tmgi_t *smf_tmgi_allocate(char *expiration_time)
{
    ogs_tmgi_t *tmgi = NULL;
    uint32_t first, last;

    ogs_assert(expiration_time);

    if ((tmgi = smf_tmgi_add()) == NULL) {
        ogs_error("smf_tmgi_allocate() failed");
        return NULL;
    }

    /* The PLMN of the MB-SMF, then a random MBS Service ID of its TMGI range that is free within that PLMN */
    if (!smf_tmgi_own_plmn(&tmgi->plmn_id)) {
        ogs_error("smf_tmgi_allocate(): no PLMN is configured for this MB-SMF (global serving PLMN or smf.info.tai)");
        smf_tmgi_remove(tmgi);
        return NULL;
    }

    smf_mbs_nrf_tmgi_range(&first, &last);
    tmgi->mbs_service_id = smf_tmgi_pick_mbs_service_id_in_range(&self.tmgi_list, &tmgi->plmn_id,
            first + ogs_random32() % (last - first + 1), first, last);
    if (!tmgi->mbs_service_id) {
        ogs_error("smf_tmgi_allocate(): every MBS Service ID of the PLMN is in use");
        smf_tmgi_remove(tmgi);
        return NULL;
    }

    tmgi->expiration_time = ogs_strdup(expiration_time);

    return tmgi;
}

void smf_tmgi_deallocate(ogs_tmgi_t *tmgi) {
    smf_tmgi_remove(tmgi);
}

// An expired TMGI is not a live allocation. TS 29.532 V18.6.0, clause 6.1.7.3, table 6.1.7.3-1,
// row UNKNOWN_TMGI: "The requested TMGI Allocate or TMGI Deallocate service operation failed,
// because requested TMGI expired or cannot be found." The expiration time generated here, returned
// to the consumer and carried over N4mb was otherwise never read back, so nothing in this SMF could
// tell an expired TMGI from a live one and every allocation was held for the process's lifetime.
// Skips any TMGI a live MBS session still references. Returns the number reclaimed.
int smf_tmgi_reclaim_expired(void)
{
    ogs_tmgi_t *tmgi = NULL, *next = NULL;
    ogs_time_t now = ogs_time_now();
    int reclaimed = 0;

    ogs_list_for_each_safe(&self.tmgi_list, next, tmgi) {
        ogs_time_t expiry;

        if (!tmgi->expiration_time)
            continue;
        if (ogs_sbi_time_from_string(&expiry, tmgi->expiration_time) == false) {
            ogs_warn("TMGI reclaim: unparsable expiration time [%s], keeping TMGI",
                    tmgi->expiration_time);
            continue;
        }
        if (expiry > now)
            continue;
        if (smf_mbs_sess_find_by_tmgi(tmgi)) {
            ogs_warn("TMGI reclaim: expired TMGI still in use by an MBS session, keeping it");
            continue;
        }
        smf_tmgi_remove(tmgi);
        reclaimed++;
    }

    if (reclaimed)
        ogs_info("TMGI reclaim: released %d expired TMGI(s)", reclaimed);

    return reclaimed;
}

/* True when the TMGI's advertised expiration time has passed. A TMGI without a parsable expiration
 * time is not reported as expired, as in smf_tmgi_reclaim_expired(). */
bool smf_tmgi_is_expired(ogs_tmgi_t *tmgi)
{
    ogs_time_t expiry;

    ogs_assert(tmgi);

    if (!tmgi->expiration_time)
        return false;
    if (ogs_sbi_time_from_string(&expiry, tmgi->expiration_time) == false)
        return false;

    return expiry <= ogs_time_now();
}

/* The MBS Service ID is six hexadecimal digits of either case (TS 29.571 Tmgi.mbsServiceId pattern '^[A-Fa-f0-9]{6}$'),
 * so every lookup by TMGI compares it without regard to case, as the allocation does (ogs_strcasecmp above). */
ogs_tmgi_t *smf_tmgi_find_by_tmgi(ogs_tmgi_t *tmgi_to_find)
{
    ogs_tmgi_t *tmgi = NULL;

    ogs_assert(tmgi_to_find);

    ogs_list_for_each(&self.tmgi_list, tmgi) {

        ogs_assert(tmgi);

        // Check same MBS Session ID
        if (ogs_plmn_id_mcc(&tmgi->plmn_id) == ogs_plmn_id_mcc(&tmgi_to_find->plmn_id) &&
            ogs_plmn_id_mnc(&tmgi->plmn_id) == ogs_plmn_id_mnc(&tmgi_to_find->plmn_id) &&
            ogs_plmn_id_mnc_len(&tmgi->plmn_id) == ogs_plmn_id_mnc_len(&tmgi_to_find->plmn_id) &&
            strcasecmp(tmgi->mbs_service_id, tmgi_to_find->mbs_service_id) == 0) {
            return tmgi;
        }
    }

    return NULL;
}

/*
 * Finds an MBS Session by the TMGI it carries, wherever that TMGI sits.
 *
 * Needed in addition to smf_context_have_matching_mbs_session_id(), which only sees a TMGI that is
 * itself the MBS Session ID (mbs_session_id.is_tmgi). A MULTICAST session identified by an SSM
 * carries its TMGI separately, in smf_mbs_sess->tmgi, and that one is invisible to the other
 * lookup. smf_mbs_sess->tmgi is always set, whichever role it ended up in (see
 * smf_mbs_sess_create()), so scanning it covers both. The comparison matches
 * smf_tmgi_find_by_tmgi() above.
 */
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi(ogs_tmgi_t *tmgi_to_find)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(tmgi_to_find);

    ogs_list_for_each(&self.smf_mbs_sess_list, mbs_sess) {
        ogs_assert(mbs_sess);

        if (!mbs_sess->tmgi) continue;

        if (strcasecmp(mbs_sess->tmgi->mbs_service_id, tmgi_to_find->mbs_service_id) == 0) {
            /* Compared as integers rather than through ogs_plmn_id_mcc_string()/mnc_string(): those
             * allocate, and a two-digit and a three-digit MNC are different PLMNs, which the packed
             * representation already distinguishes. */
            if (ogs_plmn_id_mcc(&mbs_sess->tmgi->plmn_id) == ogs_plmn_id_mcc(&tmgi_to_find->plmn_id) &&
                ogs_plmn_id_mnc(&mbs_sess->tmgi->plmn_id) == ogs_plmn_id_mnc(&tmgi_to_find->plmn_id) &&
                ogs_plmn_id_mnc_len(&mbs_sess->tmgi->plmn_id) == ogs_plmn_id_mnc_len(&tmgi_to_find->plmn_id))
                return mbs_sess;
        }
    }

    return NULL;
}

/* The MBS session of an SSM */
smf_mbs_sess_t *smf_mbs_sess_find_by_ssm(const ogs_ssm_t *ssm)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(ssm);

    ogs_list_for_each(&self.smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->ssm && ogs_ssm_equal(mbs_sess->ssm, ssm))
            return mbs_sess;
    }

    return NULL;
}

smf_mbs_amf_t *smf_mbs_sess_amf_add(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_amf_t *amf = NULL;

    ogs_assert(mbs_sess);

    amf = ogs_calloc(1, sizeof(*amf));
    ogs_assert(amf);
    amf->id = ++mbs_sess->next_amf_id;
    amf->upf = mbs_sess->upf;
    ogs_list_add(&mbs_sess->amf_list, amf);

    return amf;
}

smf_mbs_amf_t *smf_mbs_sess_amf_find(smf_mbs_sess_t *mbs_sess, uint32_t id)
{
    smf_mbs_amf_t *amf = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (amf->id == id)
            return amf;

    return NULL;
}

void smf_mbs_sess_amf_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);
    ogs_assert(amf);

    ogs_list_remove(&mbs_sess->amf_list, amf);
    if (amf->mbs_context_ref)
        ogs_free(amf->mbs_context_ref);
    if (amf->nf_instance_id)
        ogs_free(amf->nf_instance_id);
    ogs_free(amf);
}

smf_mbs_dl_tunnel_t *smf_mbs_sess_dl_tunnel_find(smf_mbs_sess_t *mbs_sess, const char *ran_id)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);

    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (strcmp(tunnel->ran_id, ran_id) == 0)
            return tunnel;

    return NULL;
}

smf_mbs_dl_tunnel_t *smf_mbs_sess_dl_tunnel_set(smf_mbs_sess_t *mbs_sess, const char *ran_id,
        const ogs_ip_t *addr, uint32_t teid, bool *changed)
{
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);
    ogs_assert(addr);

    tunnel = smf_mbs_sess_dl_tunnel_find(mbs_sess, ran_id);
    if (tunnel) {
        if (changed)
            *changed = tunnel->teid != teid || tunnel->addr.ipv4 != addr->ipv4 || tunnel->addr.ipv6 != addr->ipv6 ||
                tunnel->addr.addr != addr->addr || memcmp(tunnel->addr.addr6, addr->addr6, OGS_IPV6_LEN) != 0;
    } else {
        tunnel = ogs_calloc(1, sizeof(*tunnel));
        ogs_assert(tunnel);
        tunnel->ran_id = ogs_strdup(ran_id);
        tunnel->unicast_params_id = ++mbs_sess->next_dl_tunnel_id;
        tunnel->upf = mbs_sess->upf;
        ogs_list_add(&mbs_sess->dl_tunnel_list, tunnel);
        if (changed)
            *changed = true;
    }
    tunnel->addr = *addr;
    tunnel->teid = teid;

    return tunnel;
}

void smf_mbs_sess_dl_tunnel_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_dl_tunnel_t *tunnel)
{
    ogs_assert(mbs_sess);
    ogs_assert(tunnel);

    smf_nmbsmf_dl_tunnel_removed(mbs_sess, tunnel);
    ogs_list_remove(&mbs_sess->dl_tunnel_list, tunnel);
    ogs_mbs_service_area_free(tunnel->node_tais);
    ogs_free(tunnel->ran_id);
    ogs_free(tunnel);
}

smf_mbs_shared_node_t *smf_mbs_sess_shared_node_find(
        smf_mbs_sess_t *mbs_sess, const char *amf_instance_id, const char *ran_id)
{
    smf_mbs_shared_node_t *node = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(amf_instance_id);
    ogs_assert(ran_id);

    ogs_list_for_each(&mbs_sess->shared_node_list, node)
        if (strcmp(node->amf_instance_id, amf_instance_id) == 0 && strcmp(node->ran_id, ran_id) == 0)
            return node;

    return NULL;
}

bool smf_mbs_sess_shared_node_set(smf_mbs_sess_t *mbs_sess, const char *amf_instance_id, const char *ran_id)
{
    smf_mbs_shared_node_t *node = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(amf_instance_id);
    ogs_assert(ran_id);

    if (smf_mbs_sess_shared_node_find(mbs_sess, amf_instance_id, ran_id))
        return false;

    node = ogs_calloc(1, sizeof(*node));
    ogs_assert(node);
    node->amf_instance_id = ogs_strdup(amf_instance_id);
    node->ran_id = ogs_strdup(ran_id);
    ogs_assert(node->amf_instance_id && node->ran_id);
    smf_mbs_amf_set_of(amf_instance_id, &node->amf_set);
    node->upf = smf_mbs_sess_upf_of_amf(mbs_sess, amf_instance_id);
    ogs_list_add(&mbs_sess->shared_node_list, node);
    return true;
}

void smf_mbs_sess_shared_node_remove(smf_mbs_sess_t *mbs_sess, smf_mbs_shared_node_t *node)
{
    ogs_assert(mbs_sess);
    ogs_assert(node);

    ogs_list_remove(&mbs_sess->shared_node_list, node);
    ogs_free(node->amf_instance_id);
    ogs_free(node->ran_id);
    ogs_free(node);
}

int smf_mbs_sess_shared_node_remove_ran(smf_mbs_sess_t *mbs_sess, const char *ran_id)
{
    smf_mbs_shared_node_t *node = NULL, *next = NULL;
    int removed = 0;

    ogs_assert(mbs_sess);
    ogs_assert(ran_id);

    ogs_list_for_each_safe(&mbs_sess->shared_node_list, next, node) {
        if (strcmp(node->ran_id, ran_id) != 0)
            continue;
        smf_mbs_sess_shared_node_remove(mbs_sess, node);
        removed++;
    }

    return removed;
}

int smf_mbs_sess_shared_amf_instances(smf_mbs_sess_t *mbs_sess, const char **ids, int max)
{
    smf_mbs_shared_node_t *node = NULL;
    int count = 0, i;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->shared_node_list, node) {
        bool seen = false;

        for (i = 0; i < count && i < max; i++)
            if (strcmp(ids[i], node->amf_instance_id) == 0) {
                seen = true;
                break;
            }
        if (seen)
            continue;
        if (count < max)
            ids[count] = node->amf_instance_id;
        count++;
    }

    return count;
}

int smf_mbs_sess_shared_amf_remove(smf_mbs_sess_t *mbs_sess, const char *amf_instance_id)
{
    smf_mbs_shared_node_t *node = NULL, *next = NULL;
    int removed = 0;

    ogs_assert(mbs_sess);
    ogs_assert(amf_instance_id);

    ogs_list_for_each_safe(&mbs_sess->shared_node_list, next, node) {
        if (strcmp(node->amf_instance_id, amf_instance_id) != 0)
            continue;
        smf_mbs_sess_shared_node_remove(mbs_sess, node);
        removed++;
    }

    return removed;
}

/* The AMF reported its broadcast MBS session context released: there is no mbsContextRef to address any more, so
 * a later release of the MBS session sends nothing to that AMF. */
void smf_mbs_sess_context_released(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf)
{
    ogs_assert(mbs_sess);

    if (amf)
        smf_mbs_sess_amf_remove(mbs_sess, amf);
}

/* The MBS session of a TMGI that a notification names: for a location dependent MBS session the part with
 * the Area Session ID of the notification, otherwise the session of the TMGI. */
smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi_and_area(
        ogs_tmgi_t *tmgi_to_find, bool has_area_session_id, int area_session_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(tmgi_to_find);

    ogs_list_for_each(&self.smf_mbs_sess_list, mbs_sess) {
        if (!mbs_sess->tmgi)
            continue;
        if (strcasecmp(mbs_sess->tmgi->mbs_service_id, tmgi_to_find->mbs_service_id) != 0 ||
                ogs_plmn_id_mcc(&mbs_sess->tmgi->plmn_id) != ogs_plmn_id_mcc(&tmgi_to_find->plmn_id) ||
                ogs_plmn_id_mnc(&mbs_sess->tmgi->plmn_id) != ogs_plmn_id_mnc(&tmgi_to_find->plmn_id) ||
                ogs_plmn_id_mnc_len(&mbs_sess->tmgi->plmn_id) != ogs_plmn_id_mnc_len(&tmgi_to_find->plmn_id))
            continue;
        if (has_area_session_id && mbs_sess->location_dependent &&
                mbs_sess->area_session_id != area_session_id)
            continue;
        return mbs_sess;
    }

    return NULL;
}

bool smf_mbs_area_session_id_is_valid(int area_session_id)
{
    return area_session_id >= 0 && area_session_id <= UINT16_MAX;
}

smf_mbs_sess_t *smf_mbs_sess_find_by_mbs_session_id(
        OpenAPI_mbs_session_id_t *mbs_session_id, bool has_area_session_id, int area_session_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    ogs_ssm_t ssm;

    ogs_assert(mbs_session_id);

    if (mbs_session_id->tmgi) {
        ogs_tmgi_t tmgi;

        memset(&tmgi, 0, sizeof(tmgi));
        ogs_sbi_parse_tmgi(&tmgi, mbs_session_id->tmgi);
        mbs_sess = tmgi.mbs_service_id ?
            smf_mbs_sess_find_by_tmgi_and_area(&tmgi, has_area_session_id, area_session_id) : NULL;
        /* TS 23.247 V19.3.0 clause 6.5.2: "In SNPN (Stand-alone Non-Public Network), TMGI is used together with NID (Network
         * Identifier) defined in TS 23.003 [12] to identify an MBS Session." */
        if (mbs_sess && mbs_session_id->nid && (!mbs_sess->mbs_session_id.nid ||
                    ogs_strcasecmp(mbs_sess->mbs_session_id.nid, mbs_session_id->nid) != 0))
            return NULL;
        return mbs_sess && !mbs_sess->context_copy_id ? mbs_sess : NULL;
    }

    if (!mbs_session_id->ssm || !ogs_sbi_parse_ssm(&ssm, mbs_session_id->ssm))
        return NULL;
    ogs_list_for_each(&self.smf_mbs_sess_list, mbs_sess) {
        if (!mbs_sess->context_copy_id && mbs_sess->ssm && ogs_ssm_equal(mbs_sess->ssm, &ssm) &&
                !(has_area_session_id && mbs_sess->location_dependent && mbs_sess->area_session_id != area_session_id))
            return mbs_sess;
    }

    return NULL;
}

bool smf_mbs_sess_same_tmgi(const smf_mbs_sess_t *mbs_sess, const ogs_tmgi_t *tmgi)
{
    return mbs_sess->tmgi && strcasecmp(mbs_sess->tmgi->mbs_service_id, tmgi->mbs_service_id) == 0 &&
        ogs_plmn_id_mcc(&mbs_sess->tmgi->plmn_id) == ogs_plmn_id_mcc(&tmgi->plmn_id) &&
        ogs_plmn_id_mnc(&mbs_sess->tmgi->plmn_id) == ogs_plmn_id_mnc(&tmgi->plmn_id) &&
        ogs_plmn_id_mnc_len(&mbs_sess->tmgi->plmn_id) == ogs_plmn_id_mnc_len(&tmgi->plmn_id);
}

smf_mbs_sess_t *smf_mbs_sess_next_part(const smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *part)
{
    const char *nid = NULL;

    ogs_assert(mbs_sess);

    if (!mbs_sess->location_dependent || !mbs_sess->tmgi)
        return NULL;
    nid = mbs_sess->mbs_session_id.nid ? mbs_sess->mbs_session_id.nid : "";
    for (part = part ? ogs_list_next(part) : ogs_list_first(&self.smf_mbs_sess_list); part; part = ogs_list_next(part))
        if (part != mbs_sess && part->location_dependent && !part->context_copy_id && !part->release_triggered &&
                smf_mbs_sess_same_tmgi(part, mbs_sess->tmgi) &&
                ogs_strcasecmp(part->mbs_session_id.nid ? part->mbs_session_id.nid : "", nid) == 0)
            return part;
    return NULL;
}

/* Whether the TAI or the NR cell lies in the MBS service area (its TAIs and its cells) */
static bool mbs_service_area_covers(const ogs_mbs_service_area_t *area, const ogs_5gs_tai_t *tai,
        const ogs_nr_cgi_t *cgi)
{
    ogs_tai_t *area_tai = NULL;
    ogs_ncgi_tai_t *ncgi_tai = NULL;

    if (!area)
        return false;
    if (area->tai_list) {
        ogs_list_for_each(area->tai_list, area_tai) {
            if (memcmp(&area_tai->plmn_id, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0 && area_tai->tac &&
                    ogs_uint24_from_string_hexadecimal(area_tai->tac).v == tai->tac.v)
                return true;
        }
    }
    if (area->ncgi_tai_list) {
        ogs_list_for_each(area->ncgi_tai_list, ncgi_tai) {
            ogs_ncgi_t *ncgi = NULL;

            ogs_list_for_each(&ncgi_tai->cell_list, ncgi) {
                if (memcmp(&ncgi->plmn_id, &cgi->plmn_id, OGS_PLMN_ID_LEN) == 0 && ncgi->nr_cell_id &&
                        ogs_uint64_from_string_hexadecimal(ncgi->nr_cell_id) == cgi->cell_id)
                    return true;
            }
        }
    }
    return false;
}

bool smf_mbs_sess_serves_location(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi)
{
    const ogs_mbs_service_area_t *area = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(tai);
    ogs_assert(cgi);

    area = mbs_sess->mbs_service_area;
    if (!area || ((!area->tai_list || ogs_list_empty(area->tai_list)) &&
                (!area->ncgi_tai_list || ogs_list_empty(area->ncgi_tai_list))))
        return true;
    return mbs_service_area_covers(area, tai, cgi);
}

smf_mbs_sess_t *smf_mbs_sess_find_by_tmgi_and_location(ogs_tmgi_t *tmgi, const ogs_5gs_tai_t *tai,
        const ogs_nr_cgi_t *cgi)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(tmgi);
    ogs_assert(tai);
    ogs_assert(cgi);

    ogs_list_for_each(&self.smf_mbs_sess_list, mbs_sess) {
        if (mbs_sess->location_dependent && smf_mbs_sess_same_tmgi(mbs_sess, tmgi) &&
                mbs_service_area_covers(mbs_sess->mbs_service_area, tai, cgi))
            return mbs_sess;
    }

    return NULL;
}

smf_mbs_sess_t *smf_mbs_sess_find_joined_by_tmgi(ogs_tmgi_t *tmgi, ogs_pool_id_t sess_id)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(tmgi);

    ogs_list_for_each(&self.smf_mbs_sess_list, mbs_sess) {
        if (smf_mbs_sess_same_tmgi(mbs_sess, tmgi) && smf_mbs_sess_has_joined_ue(mbs_sess, sess_id))
            return mbs_sess;
    }

    return NULL;
}

void smf_sess_set_location(smf_sess_t *sess, OpenAPI_nr_location_t *NrLocation)
{
    ogs_assert(sess);
    ogs_assert(NrLocation);

    if (!NrLocation->tai || !NrLocation->tai->plmn_id || !NrLocation->tai->tac ||
            !NrLocation->ncgi || !NrLocation->ncgi->plmn_id || !NrLocation->ncgi->nr_cell_id)
        return;

    ogs_sbi_parse_nr_location(&sess->nr_tai, &sess->nr_cgi, NrLocation);
    if (NrLocation->ue_location_timestamp)
        ogs_sbi_time_from_string(&sess->ue_location_timestamp, NrLocation->ue_location_timestamp);

    ogs_debug("    TAI[PLMN_ID:%06x,TAC:%d]", ogs_plmn_id_hexdump(&sess->nr_tai.plmn_id), sess->nr_tai.tac.v);
    ogs_debug("    NR_CGI[PLMN_ID:%06x,CELL_ID:0x%llx]",
            ogs_plmn_id_hexdump(&sess->nr_cgi.plmn_id), (long long)sess->nr_cgi.cell_id);

    smf_mbs_location_follow(sess);
}

static smf_mbs_sess_t *smf_mbs_sess_add(void)
{
    smf_mbs_sess_t *smf_mbs_sess = NULL;

    ogs_pool_id_calloc(&smf_mbs_sess_pool, &smf_mbs_sess);
    if (!smf_mbs_sess) {
        ogs_error("Maximum number of MBS Sessions[%" PRIu64 "] reached",
                    ogs_global_conf()->max.mbs.mbs_sessions);
        return NULL;
    }

    smf_mbs_sess->index = ogs_pool_index(&smf_mbs_sess_pool, smf_mbs_sess);
    ogs_assert(smf_mbs_sess->index > 0 && smf_mbs_sess->index <= ogs_global_conf()->max.mbs.mbs_sessions);

    // TS 23.247 cl.7.2.1.3 join-state tracking (mbs-join.h) -- empty until a UE joins.
    ogs_list_init(&smf_mbs_sess->joined_sess_list);
    ogs_list_init(&smf_mbs_sess->shared_node_list);
    ogs_list_init(&smf_mbs_sess->n19mb_list);

    // Set mbsSessionRef
    smf_mbs_sess->mbs_session_ref = ogs_msprintf("%d", smf_mbs_sess->index);
    ogs_assert(smf_mbs_sess->mbs_session_ref);

    // PFCP initialization
    ogs_pfcp_pool_init(&smf_mbs_sess->pfcp);

    ogs_list_init(&smf_mbs_sess->upf_list);
    smf_mbs_upf_add(smf_mbs_sess);

    ogs_list_add(&self.smf_mbs_sess_list, smf_mbs_sess);

    ogs_info("[Added] Number of MBS Sessions in SMF is now %d",
            ogs_list_count(&self.smf_mbs_sess_list));

    return smf_mbs_sess;
}

static void smf_mbs_sess_free(smf_mbs_sess_t *smf_mbs_sess)
{
    if (!smf_mbs_sess) return;

    smf_nmbsmf_mbs_session_removed(smf_mbs_sess);

    /* the subscriptions of the session end with it */
    smf_mbs_subsc_remove_all(smf_mbs_sess);
    smf_mbs_n19mb_remove_all(smf_mbs_sess);

    if (smf_mbs_sess->mbs_session_ref)
        ogs_free(smf_mbs_sess->mbs_session_ref);

    {
        smf_mbs_amf_t *amf = NULL, *next_amf = NULL;

        ogs_list_for_each_safe(&smf_mbs_sess->amf_list, next_amf, amf)
            smf_mbs_sess_amf_remove(smf_mbs_sess, amf);
    }

    {
        smf_mbs_dl_tunnel_t *tunnel = NULL, *next_tunnel = NULL;

        ogs_list_for_each_safe(&smf_mbs_sess->dl_tunnel_list, next_tunnel, tunnel)
            smf_mbs_sess_dl_tunnel_remove(smf_mbs_sess, tunnel);
    }

    {
        smf_mbs_shared_node_t *node = NULL, *next_node = NULL;

        ogs_list_for_each_safe(&smf_mbs_sess->shared_node_list, next_node, node)
            smf_mbs_sess_shared_node_remove(smf_mbs_sess, node);
    }

    if (smf_mbs_sess->service_type)
        ogs_free(smf_mbs_sess->service_type);

    if (smf_mbs_sess->dnn)
        ogs_free(smf_mbs_sess->dnn);

    if (smf_mbs_sess->start_time)
        ogs_free(smf_mbs_sess->start_time);

    if (smf_mbs_sess->termination_time)
        ogs_free(smf_mbs_sess->termination_time);

    smf_mbs_pcf_sess_clear(smf_mbs_sess);
    smf_mbs_chf_sess_clear(smf_mbs_sess);

    if (smf_mbs_sess->mbs_serv_info_json)
        ogs_free(smf_mbs_sess->mbs_serv_info_json);

    if (smf_mbs_sess->associated_session_id)
        OpenAPI_associated_session_id_free(smf_mbs_sess->associated_session_id);

    if (smf_mbs_sess->mbs_service_area_json)
        ogs_free(smf_mbs_sess->mbs_service_area_json);

    // The TMGI is deallocated separately (smf_mbs_sess_keep_tmgi()), unless it has expired, the session was not created
    // or another MB-SMF allocated it. Location dependent sessions of one TMGI share it: it goes with the last of them.
    if (smf_mbs_sess->context_copy_id) {
        ogs_free(smf_mbs_sess->tmgi->mbs_service_id);
        ogs_free(smf_mbs_sess->tmgi);
    } else if (smf_mbs_sess->tmgi) {
        smf_mbs_sess_t *sharing = smf_mbs_sess_find_by_tmgi(smf_mbs_sess->tmgi);
        if (sharing) {
            if (smf_mbs_sess->tmgi_allocated)
                sharing->tmgi_allocated = true;     /* the TMGI now goes with that session */
        } else if (smf_mbs_sess->tmgi_allocated || smf_tmgi_is_expired(smf_mbs_sess->tmgi)) {
            smf_tmgi_deallocate(smf_mbs_sess->tmgi);
        }
    }

    if (smf_mbs_sess->mbs_session_id.is_ssm) {
        ogs_free(smf_mbs_sess->mbs_session_id.ssm);
    }

    if (smf_mbs_sess->ssm && (!smf_mbs_sess->mbs_session_id.is_ssm || smf_mbs_sess->ssm != smf_mbs_sess->mbs_session_id.ssm))
        ogs_free(smf_mbs_sess->ssm);

    if (smf_mbs_sess->mbs_session_id.nid)
        ogs_free(smf_mbs_sess->mbs_session_id.nid);

    if (smf_mbs_sess->mbs_security_context)
        OpenAPI_mbs_security_context_free(smf_mbs_sess->mbs_security_context);

    if (smf_mbs_sess->upf_patch_json)
        ogs_free(smf_mbs_sess->upf_patch_json);

    while (smf_mbs_sess->upf)
        smf_mbs_upf_remove(smf_mbs_sess->upf);

    // PFCP finalization
    ogs_pfcp_pool_final(&smf_mbs_sess->pfcp);

    ogs_mbs_service_area_free(smf_mbs_sess->mbs_service_area);
    ogs_ext_mbs_service_area_free(smf_mbs_sess->ext_mbs_service_area);

    {
        smf_mbs_qos_flow_t *qos_flow = NULL, *next_qos_flow = NULL;
        ogs_list_for_each_safe(&smf_mbs_sess->mbs_qos_flow_list, next_qos_flow, qos_flow)
            smf_mbs_qos_flow_free(qos_flow);
    }

    {
        smf_mbs_fsa_id_t *fsa_id = NULL, *next_fsa_id = NULL;
        ogs_list_for_each_safe(&smf_mbs_sess->mbs_fsa_id_list, next_fsa_id, fsa_id)
            ogs_free(fsa_id);
    }

    {
        /* TS 23.247 cl.7.2.1.3 join-state tracking (mbs-join.h). Frees the
         * bookkeeping node only -- the joined smf_sess_t itself is owned and
         * freed independently (see mbs-join.h's own comment on why this
         * list stores a stable id, not a pointer). */
        smf_mbs_join_t *join = NULL, *next_join = NULL;
        ogs_list_for_each_safe(&smf_mbs_sess->joined_sess_list, next_join, join)
            ogs_free(join);
    }

    ogs_pool_id_free(&smf_mbs_sess_pool, smf_mbs_sess);
}

/* TS 23.247 V19.3.0 clause 7.3.2: “It is possible for AF to stop MBS Session but keep TMGI allocated.” The TMGI that
 * another MB-SMF allocated, without an expiration time here, is not this one's to keep. */
void smf_mbs_sess_keep_tmgi(smf_mbs_sess_t *smf_mbs_sess)
{
    ogs_assert(smf_mbs_sess);
    ogs_assert(smf_mbs_sess->tmgi);

    if (smf_mbs_sess->tmgi->expiration_time)
        smf_mbs_sess->tmgi_allocated = false;
}

static void smf_mbs_sess_remove(smf_mbs_sess_t *smf_mbs_sess)
{
    bool served;

    ogs_assert(smf_mbs_sess);

    served = smf_mbs_sess->served;
    smf_mbs_context_subsc_session_removed(smf_mbs_sess);

    ogs_list_remove(&self.smf_mbs_sess_list, smf_mbs_sess);
    ogs_pfcp_sess_clear(&smf_mbs_sess->pfcp);

    /* A transaction left behind would unlink itself from the freed session when it ends; an answer still to come is
     * then dropped as one for a removed transaction */
    ogs_sbi_xact_remove_all(&smf_mbs_sess->sbi);
    ogs_sbi_object_free(&smf_mbs_sess->sbi);

    if (smf_mbs_sess->mbs_session_id.is_tmgi) {
        smf_mbs_sessions_by_tmgi_remove_mbs_sess(smf_mbs_sess);
    }

    if (smf_mbs_sess->mbs_session_id.is_ssm) {
        smf_mbs_sessions_by_ssm_remove_mbs_sess(smf_mbs_sess);
    }

    smf_mbs_sess_free(smf_mbs_sess);

    ogs_info("[Removed] Number of MBS Sessions in SMF is now %d",
            ogs_list_count(&self.smf_mbs_sess_list));

    if (served)
        smf_mbs_nrf_sessions_changed();
}

static void smf_mbs_sess_remove_all(void)
{
    smf_mbs_sess_t *smf_mbs_sess = NULL, *next = NULL;

    ogs_list_for_each_safe(&self.smf_mbs_sess_list, next, smf_mbs_sess)
        smf_mbs_sess_remove(smf_mbs_sess);
}

/* Whether two MBS service areas are the same set of TAIs and of NCGIs. Two sessions without any area (the
 * global area) are the same; external areas are not compared (see smf_mbs_sess_service_areas_overlap()). */
static bool smf_mbs_service_areas_equal(const smf_mbs_sess_t *a, const smf_mbs_sess_t *b)
{
    ogs_tai_t *a_tai, *b_tai;
    ogs_ncgi_tai_t *a_nt, *b_nt;
    ogs_ncgi_t *a_ncgi, *b_ncgi;
    int a_count, b_count;

    if (a->ext_mbs_service_area || b->ext_mbs_service_area)
        return false;
    if (!a->mbs_service_area && !b->mbs_service_area)
        return true;
    if (!a->mbs_service_area || !b->mbs_service_area)
        return false;

    a_count = a->mbs_service_area->tai_list ? ogs_list_count(a->mbs_service_area->tai_list) : 0;
    b_count = b->mbs_service_area->tai_list ? ogs_list_count(b->mbs_service_area->tai_list) : 0;
    if (a_count != b_count)
        return false;
    if (a_count) {
        ogs_list_for_each(a->mbs_service_area->tai_list, a_tai) {
            bool found = false;
            ogs_list_for_each(b->mbs_service_area->tai_list, b_tai)
                if (smf_tai_equal(a_tai, b_tai)) { found = true; break; }
            if (!found)
                return false;
        }
    }

    a_count = a->mbs_service_area->ncgi_tai_list ? ogs_list_count(a->mbs_service_area->ncgi_tai_list) : 0;
    b_count = b->mbs_service_area->ncgi_tai_list ? ogs_list_count(b->mbs_service_area->ncgi_tai_list) : 0;
    if (a_count != b_count)
        return false;
    if (a_count) {
        ogs_list_for_each(a->mbs_service_area->ncgi_tai_list, a_nt) {
            bool found = false;
            ogs_list_for_each(b->mbs_service_area->ncgi_tai_list, b_nt) {
                if (!smf_tai_equal(&a_nt->tai, &b_nt->tai) ||
                        ogs_list_count(&a_nt->cell_list) != ogs_list_count(&b_nt->cell_list))
                    continue;
                found = true;
                ogs_list_for_each(&a_nt->cell_list, a_ncgi) {
                    bool cell_found = false;
                    ogs_list_for_each(&b_nt->cell_list, b_ncgi)
                        if (smf_ncgi_equal(a_ncgi, b_ncgi)) { cell_found = true; break; }
                    if (!cell_found) { found = false; break; }
                }
                if (found)
                    break;
            }
            if (!found)
                return false;
        }
    }

    return true;
}

/* TS 29.532 V18.6.0 table 6.2.7.3-1, MBS_SESSION_ALREADY_CREATED: "For a location dependent MBS session, this
 * error shall be used if the MBS session associated to the indicated MBS session identifier and MBS service area
 * has already been created in the MB-SMF. For non location dependent MBS session, this error shall be used if the
 * MBS session indicated by the MBS session identifier has been created in the MB-SMF.", and
 * OVERLAPPING_MBS_SERVICE_AREA: "if the new MBS service area overlaps with the service area of any MBS session
 * with the same MBS session identifier." Looks at the sessions already indexed under the MBS session ID of
 * mbs_session (which is not indexed yet). */
static smf_mbs_sess_create_result_e smf_mbs_sess_create_collision(smf_mbs_sess_t *mbs_session)
{
    smf_mbs_sess_create_result_e result = SMF_MBS_SESS_CREATE_OK;
    ogs_list_t *lists[2] = { NULL, NULL };
    uint8_t tmgi_key[SMF_MBS_TMGI_KEY_LEN];
    int i;

    if (mbs_session->mbs_session_id.is_tmgi) {
        smf_mbs_tmgi_key(mbs_session->mbs_session_id.tmgi, tmgi_key);
        lists[0] = (ogs_list_t*)ogs_hash_get(self.smf_mbs_sessions_by_tmgi, tmgi_key, sizeof(tmgi_key));
    }
    if (mbs_session->mbs_session_id.is_ssm) {
        void *key;
        int klen;
        key = smf_mbs_sessions_by_ssm_key(mbs_session->mbs_session_id.ssm, &klen);
        if (key)
            lists[1] = (ogs_list_t*)ogs_hash_get(self.smf_mbs_sessions_by_ssm, key, klen);
    }

    for (i = 0; i < 2; i++) {
        smf_mbs_sess_lnode_t *node;

        if (!lists[i])
            continue;
        ogs_list_for_each(lists[i], node) {
            smf_mbs_sess_t *existing = node->mbs_session;

            if (existing == mbs_session)
                continue;
            if (!mbs_session->location_dependent || !existing->location_dependent)
                return SMF_MBS_SESS_CREATE_ALREADY_CREATED;
            if (smf_mbs_service_areas_equal(existing, mbs_session))
                return SMF_MBS_SESS_CREATE_ALREADY_CREATED;
            if ((!mbs_session->mbs_service_area && !mbs_session->ext_mbs_service_area) ||
                    smf_mbs_sess_service_areas_overlap(existing, mbs_session))
                result = SMF_MBS_SESS_CREATE_OVERLAPPING_MBS_SERVICE_AREA;
        }
    }

    return result;
}

/* TS 29.532 V18.6.0 cl. 5.3.2.2.1: "For a location dependent MBS service, the MB-SMF shall allocate a unique Area
 * Session ID within the MBS session for the MBS Service Area."; TS 23.003 V18.8.0 cl. 30.3: "An Area Session
 * Identity shall be a decimal number between 0 and 65535 (inclusive)." The lowest value of the range of this MB-SMF that no
 * other location dependent session of the same TMGI holds; false when there is none. */
static bool smf_mbs_sess_alloc_area_session_id(smf_mbs_sess_t *mbs_session)
{
    uint32_t candidate;

    for (candidate = self.mbs_area_session_id_first; candidate <= self.mbs_area_session_id_last; candidate++) {
        smf_mbs_sess_t *other = NULL;
        bool in_use = false;

        ogs_list_for_each(&self.smf_mbs_sess_list, other) {
            if (other != mbs_session && other->location_dependent &&
                    other->tmgi == mbs_session->tmgi &&
                    other->area_session_id == candidate) {
                in_use = true;
                break;
            }
        }
        if (!in_use) {
            mbs_session->area_session_id = candidate;
            return true;
        }
    }
    return false;
}

smf_mbs_sess_t *smf_mbs_sess_create(ogs_tmgi_t *tmgi, bool tmgi_allocated, ogs_ssm_t *ssm, const char *service_type,
        ogs_mbs_service_area_t *mbs_service_area, ogs_ext_mbs_service_area_t *ext_mbs_service_area,
        bool location_dependent, smf_mbs_sess_create_result_e *result)
{
    smf_mbs_sess_t *smf_mbs_sess = NULL;
    smf_mbs_sess_create_result_e collision;

    ogs_assert(tmgi);
    ogs_assert(service_type);

    if (result)
        *result = SMF_MBS_SESS_CREATE_OK;

    if ((smf_mbs_sess = smf_mbs_sess_add()) == NULL) {
        ogs_error("smf_mbs_sess_add() failed");
        if (result)
            *result = SMF_MBS_SESS_CREATE_POOL_FULL;
        /* a TMGI allocated for this request is given up with the session that was not created, as it is with
         * one that is released */
        if (tmgi_allocated)
            smf_tmgi_deallocate(tmgi);
        /* what the caller handed over is not kept either */
        if (mbs_service_area)
            ogs_mbs_service_area_free(mbs_service_area);
        if (ext_mbs_service_area)
            ogs_ext_mbs_service_area_free(ext_mbs_service_area);
        if (ssm)
            ogs_free(ssm);
        return NULL;
    }

    smf_mbs_sess->location_dependent = location_dependent;

    smf_mbs_sess->tmgi = tmgi;
    smf_mbs_sess->tmgi_allocated = tmgi_allocated;

    smf_mbs_sess->service_type = ogs_strdup(service_type);

    /* TS 29.532 V18.6.0 cl. 5.3.2.2.1: "If the MBS service area received in the request cannot be entirely
     * covered by the MB-SMF service area, the MB-SMF shall reduce the MBS service area to be within the MB-SMF
     * service area and continue the Create service operation using the reduced MBS service area." */
    {
        ogs_mbs_service_area_t *reduced = NULL;

        if (mbs_service_area && smf_mbs_service_area_reduce(mbs_service_area, &reduced)) {
            ogs_mbs_service_area_free(mbs_service_area);
            mbs_service_area = reduced;
            smf_mbs_sess->service_area_reduced = true;
        }
    }

    smf_mbs_sess->mbs_service_area = mbs_service_area;
    smf_mbs_sess->ext_mbs_service_area = ext_mbs_service_area;

    if (ogs_strcasecmp(smf_mbs_sess->service_type, "BROADCAST") == 0) {
        smf_mbs_sess->mbs_session_id.tmgi = tmgi;
        smf_mbs_sess->mbs_session_id.is_tmgi = 1;
        if (ssm)
            smf_mbs_sess->ssm = ssm;
    } else if (ogs_strcasecmp(smf_mbs_sess->service_type, "MULTICAST") == 0) {
        if (ssm) {
            /* Make sure unused bits are zero'd */
            if (!ssm->src_ip_addr.ipv4) memset(&ssm->src_ip_addr.addr, 0, sizeof(ssm->src_ip_addr.addr));
            if (!ssm->src_ip_addr.ipv6) memset(ssm->src_ip_addr.addr6, 0, sizeof(ssm->src_ip_addr.addr6));
            ssm->src_ip_addr.reserved = 0;
            if (!ssm->dest_ip_addr.ipv4) memset(&ssm->dest_ip_addr.addr, 0, sizeof(ssm->dest_ip_addr.addr));
            if (!ssm->dest_ip_addr.ipv6) memset(ssm->dest_ip_addr.addr6, 0, sizeof(ssm->dest_ip_addr.addr6));
            ssm->dest_ip_addr.reserved = 0;
            smf_mbs_sess->mbs_session_id.ssm = ssm;
            smf_mbs_sess->mbs_session_id.is_ssm = 1;

            smf_mbs_sess->ssm = ssm;
        } else {
            smf_mbs_sess->mbs_session_id.tmgi = tmgi;
            smf_mbs_sess->mbs_session_id.is_tmgi = 1;
        }
        smf_mbs_sess->state = smf_mbs_sess_multicast_state_configured;
    }

    collision = smf_mbs_sess_create_collision(smf_mbs_sess);
    if (collision == SMF_MBS_SESS_CREATE_OK && location_dependent && !smf_mbs_sess_alloc_area_session_id(smf_mbs_sess))
        collision = SMF_MBS_SESS_CREATE_NO_AREA_SESSION_ID;
    if (collision != SMF_MBS_SESS_CREATE_OK) {
        ogs_debug("New MBS Session collides with an existing MBS Session or gets no Area Session ID, aborting create");
        /* smf_mbs_sess_add() listed the session: take it out before freeing it */
        ogs_list_remove(&self.smf_mbs_sess_list, smf_mbs_sess);
        smf_mbs_sess_free(smf_mbs_sess);
        smf_mbs_sess = NULL;
        if (result)
            *result = collision;
    } else {
        if (smf_mbs_sess->mbs_session_id.is_tmgi)
            smf_mbs_sessions_by_tmgi_add_mbs_sess(smf_mbs_sess);
        if (smf_mbs_sess->mbs_session_id.is_ssm)
            smf_mbs_sessions_by_ssm_add_mbs_sess(smf_mbs_sess);
    }

    return smf_mbs_sess;
}

static smf_mbs_sess_t *smf_mbs_sess_find(uint32_t index)
{
    return ogs_pool_find(&smf_mbs_sess_pool, index);
}

smf_mbs_sess_t *smf_mbs_sess_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&smf_mbs_sess_pool, id);
}

smf_mbs_sess_t *smf_mbs_sess_find_copy(uint32_t index)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_find(index);

    return mbs_sess && mbs_sess->context_copy_id ? mbs_sess : NULL;
}

smf_mbs_sess_t *smf_mbs_sess_find_by_mbs_session_ref(char *mbs_session_ref)
{
    smf_mbs_sess_t *mbs_sess = NULL;

    ogs_assert(mbs_session_ref);
    mbs_sess = smf_mbs_sess_find(atoll(mbs_session_ref));
    return mbs_sess && !mbs_sess->context_copy_id ? mbs_sess : NULL;
}

smf_mbs_sess_t *smf_mbs_sess_add_copy(const ogs_tmgi_t *tmgi, const ogs_ssm_t *ssm)
{
    smf_mbs_sess_t *mbs_sess = smf_mbs_sess_add();

    ogs_assert(tmgi);

    if (!mbs_sess)
        return NULL;
    mbs_sess->tmgi = ogs_calloc(1, sizeof(*mbs_sess->tmgi));
    ogs_assert(mbs_sess->tmgi);
    mbs_sess->tmgi->mbs_service_id = ogs_strdup(tmgi->mbs_service_id);
    mbs_sess->tmgi->plmn_id = tmgi->plmn_id;
    if (ssm)
        mbs_sess->ssm = ogs_memdup(ssm, sizeof(*ssm));
    mbs_sess->service_type = ogs_strdup("MULTICAST");
    ogs_list_init(&mbs_sess->mbs_qos_flow_list);
    ogs_list_init(&mbs_sess->mbs_fsa_id_list);
    return mbs_sess;
}

void smf_mbs_sess_release(smf_mbs_sess_t *smf_mbs_sess)
{
    smf_mbs_sess_remove(smf_mbs_sess);
}

/* The S-NSSAI the Create request carried, as an SBI Snssai, or NULL when it carried none. */
OpenAPI_snssai_t *smf_mbs_sess_build_snssai(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->has_s_nssai)
        return NULL;

    return OpenAPI_snssai_create(mbs_sess->s_nssai.sst,
            mbs_sess->s_nssai.sd.v != OGS_S_NSSAI_NO_SD_VALUE ?
                ogs_s_nssai_sd_to_string(mbs_sess->s_nssai.sd) : NULL);
}

/* The MBS FSA IDs of the session as the list of six hexadecimal digits of TS 29.571 MbsFsaId, or NULL when it
 * has none. */
OpenAPI_list_t *smf_mbs_sess_build_fsa_id_list(const smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *list = NULL;
    smf_mbs_fsa_id_t *fsa_id = NULL;

    ogs_assert(mbs_sess);

    if (ogs_list_empty(&mbs_sess->mbs_fsa_id_list))
        return NULL;

    list = OpenAPI_list_create();
    ogs_list_for_each(&mbs_sess->mbs_fsa_id_list, fsa_id)
        OpenAPI_list_add(list, ogs_uint24_to_0string(fsa_id->id));

    return list;
}

/* The MBS session of the Create (201) and Update (200) responses. The attributes the AF writes (tmgiAllocReq,
 * ingressTunAddrReq, ssm, mbsServiceArea, extMbsServiceArea, dnn, snssai, anyUeInd) are not given back:
 * TS 29.571 table 5.9.4.6-1 marks them Write-Only. serviceType is Write-Only too, but the generated encoder
 * refuses an MbsSession without it. red_mbs_serv_area and mbs_session_subsc go into the result. */
OpenAPI_ext_mbs_session_t *smf_mbs_sess_build_representation(const smf_mbs_sess_t *mbs_sess,
        OpenAPI_mbs_service_area_t *red_mbs_serv_area, OpenAPI_mbs_session_subscription_t *mbs_session_subsc)
{
    OpenAPI_mbs_session_id_t *mbs_session_id = NULL;
    OpenAPI_tmgi_t *tmgi = NULL;
    OpenAPI_list_t *ingress_tun_addr = NULL;
    char *expiration_time = NULL;

    ogs_assert(mbs_sess);

    tmgi = ogs_sbi_build_tmgi(mbs_sess->tmgi);
    if (mbs_sess->mbs_session_id.is_tmgi)
        mbs_session_id = OpenAPI_mbs_session_id_create(OpenAPI_tmgi_copy(NULL, tmgi), NULL,
                mbs_sess->mbs_session_id.nid ? ogs_strdup(mbs_sess->mbs_session_id.nid) : NULL);
    if (mbs_sess->mbs_session_id.is_ssm) {
        if (mbs_session_id)
            OpenAPI_mbs_session_id_free(mbs_session_id);
        mbs_session_id = OpenAPI_mbs_session_id_create(
                NULL, ogs_sbi_build_ssm(mbs_sess->mbs_session_id.ssm), NULL /* nid */);
    }

    ingress_tun_addr = smf_mbs_sess_build_ingress_tun_addr_list(mbs_sess);

    if (mbs_sess->tmgi)
        expiration_time = ogs_strdup(mbs_sess->tmgi->expiration_time);

    return OpenAPI_ext_mbs_session_create(
            false            /* is_mbs_session_id_null */,
            mbs_session_id   /* mbs_session_id */,
            false            /* is_tmgi_alloc_req */, 0 /* tmgi_alloc_req */,
            tmgi             /* tmgi */,
            expiration_time  /* expiration_time */,
            OpenAPI_mbs_service_type_FromString(mbs_sess->service_type) /* service_type */,
            /* the allocation made (TS 29.532 clause 5.3.2.2.1) */
            mbs_sess->location_dependent /* is_location_dependent */, mbs_sess->location_dependent /* location_dependent */,
            mbs_sess->location_dependent /* is_area_session_id */, mbs_sess->area_session_id /* area_session_id */,
            false            /* is_ingress_tun_addr_req */, 0 /* ingress_tun_addr_req */,
            ingress_tun_addr /* ingress_tun_addr */,
            NULL             /* ssm */,
            false            /* is_mbs_service_area_null */,
            NULL             /* mbs_service_area */,
            NULL             /* ext_mbs_service_area */,
            false            /* is_red_mbs_serv_area_null */,
            red_mbs_serv_area /* red_mbs_serv_area */,
            NULL             /* ext_red_mbs_serv_area */,
            NULL             /* dnn */,
            NULL             /* snssai */,
            NULL             /* activation_time */,
            mbs_sess->start_time ? ogs_strdup(mbs_sess->start_time) : NULL /* start_time */,
            mbs_sess->termination_time ? ogs_strdup(mbs_sess->termination_time) : NULL /* termination_time */,
            NULL             /* mbs_serv_info */,
            mbs_session_subsc /* mbs_session_subsc */,
            mbs_sess->activity_status /* activity_status */,
            false            /* is_any_ue_ind */, 0 /* any_ue_ind */,
            smf_mbs_sess_build_fsa_id_list(mbs_sess) /* mbs_fsa_id_list */,
            NULL             /* associated_session_id */,
            OpenAPI_nr_red_cap_ue_info_NULL /* nr_red_cap_ue_info */,
            NULL             /* mbs_security_context */,
            false            /* is_contact_pcf_ind */, 0 /* contact_pcf_ind */,
            false            /* is_area_session_policy_id */, 0 /* area_session_policy_id */);
}

OpenAPI_list_t *smf_mbs_sess_build_ingress_tun_addr_list(const smf_mbs_sess_t *mbs_sess)
{
    OpenAPI_list_t *list = NULL;
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each(&mbs_sess->upf_list, upf) {
        ogs_sockaddr_t *addr = upf->deleting || upf->added ? NULL : upf->ingress_tun_addr;
        char buf[OGS_ADDRSTRLEN];

        if (!addr || upf->deleting)
            continue;
        if (!list)
            list = OpenAPI_list_create();
        OpenAPI_list_add(list, OpenAPI_tunnel_address_create(
                addr->ogs_sa_family == AF_INET ? ogs_strdup(OGS_ADDR(addr, buf)) : NULL,
                addr->ogs_sa_family == AF_INET6 ? ogs_strdup(OGS_ADDR(addr, buf)) : NULL, OGS_PORT(addr)));
    }
    return list;
}

smf_mbs_nr_red_cap_e smf_mbs_nr_red_cap_from_string(const char *value)
{
    if (!value)
        return SMF_MBS_NR_RED_CAP_NONE;
    if (strcmp(value, "NR_REDCAP_UE_ONLY") == 0)
        return SMF_MBS_NR_RED_CAP_UE_ONLY;
    if (strcmp(value, "BOTH_NR_REDCAP_UE_AND_NON_REDCAP_UE") == 0)
        return SMF_MBS_NR_RED_CAP_BOTH;
    if (strcmp(value, "NON_REDCAP_UE_ONLY") == 0)
        return SMF_MBS_NR_RED_CAP_NON_REDCAP_UE_ONLY;
    return SMF_MBS_NR_RED_CAP_NONE;
}

smf_mbs_upf_t *smf_mbs_upf_add(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    upf = ogs_calloc(1, sizeof(*upf));
    ogs_assert(upf);
    upf->mbs_sess = mbs_sess;

    ogs_pool_alloc(&smf_n4_seid_pool, &upf->smf_n4mb_seid_node);
    ogs_assert(upf->smf_n4mb_seid_node);
    upf->smf_n4mb_seid = *(upf->smf_n4mb_seid_node);
    ogs_hash_set(self.smf_n4mb_seid_hash, &upf->smf_n4mb_seid, sizeof(upf->smf_n4mb_seid), upf);

    // NOTE (borieher): When using PLLSSM the MB-UPF selects the lower layer SSM and the C-TEID
    upf->apply_action = OGS_PFCP_APPLY_ACTION_FSSM;

    ogs_list_add(&mbs_sess->upf_list, upf);
    smf_mbs_sess_set_first_upf(mbs_sess);
    return upf;
}

void smf_mbs_sess_set_first_upf(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_upf_t *upf = NULL;

    ogs_assert(mbs_sess);

    mbs_sess->upf = ogs_list_first(&mbs_sess->upf_list);
    ogs_list_for_each(&mbs_sess->upf_list, upf) {
        if (!upf->deleting) {
            mbs_sess->upf = upf;
            break;
        }
    }
}

void smf_mbs_upf_remove(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = NULL;
    smf_mbs_amf_t *amf = NULL;
    smf_mbs_shared_node_t *node = NULL;
    smf_mbs_dl_tunnel_t *tunnel = NULL;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;
    ogs_assert(mbs_sess);

    smf_nmbsmf_mbs_upf_removed(upf);
    smf_mbs_flow_removals_forget(upf);
    ogs_list_remove(&mbs_sess->upf_list, upf);
    smf_mbs_sess_set_first_upf(mbs_sess);
    ogs_list_for_each(&mbs_sess->amf_list, amf)
        if (amf->upf == upf)
            amf->upf = mbs_sess->upf;
    ogs_list_for_each(&mbs_sess->shared_node_list, node)
        if (node->upf == upf)
            node->upf = mbs_sess->upf;
    ogs_list_for_each(&mbs_sess->dl_tunnel_list, tunnel)
        if (tunnel->upf == upf)
            tunnel->upf = mbs_sess->upf;

    ogs_hash_set(self.smf_n4mb_seid_hash, &upf->smf_n4mb_seid, sizeof(upf->smf_n4mb_seid), NULL);
    ogs_pool_free(&smf_n4_seid_pool, upf->smf_n4mb_seid_node);

    if (upf->upf_n3mb_addr)
        ogs_freeaddrinfo(upf->upf_n3mb_addr);
    if (upf->upf_n3mb_addr6)
        ogs_freeaddrinfo(upf->upf_n3mb_addr6);
    if (upf->ingress_tun_addr)
        ogs_freeaddrinfo(upf->ingress_tun_addr);
    ogs_free(upf);
}

smf_mbs_upf_t *smf_mbs_upf_find_by_seid(uint64_t seid)
{
    return ogs_hash_get(self.smf_n4mb_seid_hash, &seid, sizeof(seid));
}

void smf_mbs_upf_set_node(smf_mbs_upf_t *upf, ogs_pfcp_node_t *node)
{
    ogs_sockaddr_t node_addr;

    ogs_assert(upf);
    ogs_assert(node);

    if (upf->upf_n3mb_addr)
        ogs_freeaddrinfo(upf->upf_n3mb_addr);
    upf->upf_n3mb_addr = NULL;
    if (upf->upf_n3mb_addr6)
        ogs_freeaddrinfo(upf->upf_n3mb_addr6);
    upf->upf_n3mb_addr6 = NULL;

    OGS_SETUP_PFCP_NODE(upf, node);
    node_addr = smf_pfcp_node_addr(node);
    if (node_addr.ogs_sa_family == AF_INET)
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&upf->upf_n3mb_addr, &node_addr));
    else if (node_addr.ogs_sa_family == AF_INET6)
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&upf->upf_n3mb_addr6, &node_addr));
}

bool smf_mbs_sess_select_upf(smf_mbs_sess_t *mbs_sess)
{
    ogs_pfcp_node_t *nodes[SMF_MBS_MAX_NUM_OF_UPF];
    int i, num;

    ogs_assert(mbs_sess);

    num = smf_mbs_select_upfs(mbs_sess, mbs_sess->mbs_service_area, NULL, 0, NULL, nodes);
    if (num <= 0)
        return false;
    for (i = 0; i < num; i++)
        smf_mbs_upf_set_node(i ? smf_mbs_upf_add(mbs_sess) : mbs_sess->upf, nodes[i]);
    return true;
}

/* The bit rates the MB-UPF enforces on a flow of its own: the MFBR and GFBR of a GBR flow (TS 29.244 clause 7.5.2.5,
 * Maximum Bitrate and Guaranteed Bitrate of the Create QER). Returns whether they changed. */
static bool smf_mbs_qos_flow_set_qer_bit_rates(const smf_mbs_qos_flow_t *flow, ogs_pfcp_qer_t *qer)
{
    uint64_t mbr = flow->gbr ? flow->mfbr : 0;
    uint64_t gbr = flow->gbr ? flow->gfbr : 0;
    bool changed = qer->mbr.downlink != mbr || qer->gbr.downlink != gbr;

    qer->mbr.downlink = mbr;
    qer->gbr.downlink = gbr;
    return changed;
}

/* The MBS Session-AMBR of the flows, 0 for none */
static uint64_t smf_mbs_qos_flows_session_ambr(const ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow = NULL;

    ogs_list_for_each(flows, flow)
        if (flow->session_ambr)
            return flow->session_ambr;
    return 0;
}

/* The QER of the MBS Session-AMBR, whose Maximum Bitrate is
 * TS 29.244 V19.6.0 clause 7.5.2.5: “Session-AMBR, for a QER that is referenced by all the PDRs of the non-GBR QoS flows”.
 * Returns it if it is new.
 *
 * [Implementation-defined] Jaime (UPV): no clause shares the Session-AMBR out among several MB-UPFs. Each one gets all of it, as each one
 * has a whole copy of the traffic. */
static ogs_pfcp_qer_t *smf_mbs_sess_add_ambr_qer(smf_mbs_sess_t *mbs_sess, uint64_t ambr)
{
    if (mbs_sess->ambr_qer || !ambr)
        return NULL;
    mbs_sess->ambr_qer = ogs_pfcp_qer_add(&mbs_sess->pfcp);
    ogs_assert(mbs_sess->ambr_qer);
    mbs_sess->ambr_qer->mbr.downlink = ambr;
    return mbs_sess->ambr_qer;
}

/* The PDR of a flow has the QER of the flow, and that of the MBS Session-AMBR if this limits the flow. Returns whether they
 * are others. */
static bool smf_mbs_qos_flow_set_pdr_qers(const smf_mbs_sess_t *mbs_sess, const smf_mbs_qos_flow_t *flow, ogs_pfcp_pdr_t *pdr)
{
    int before = pdr->num_of_other_qer;

    ogs_pfcp_pdr_associate_qer(pdr, pdr->qer);
    if (flow->session_ambr)
        ogs_assert(ogs_pfcp_pdr_add_qer(pdr, mbs_sess->ambr_qer));
    return pdr->num_of_other_qer != before;
}

/* Added to the Precedence of the PDR of a flow without SDF filters, which matches every packet: the PDRs with
 * filters are looked up first (TS 29.244 clause 5.2.1). */
#define SMF_MBS_UNFILTERED_PRECEDENCE (UINT32_C(1) << 31)

/* The downlink PDR, FAR and QER of one MBS QoS flow (see below). ordinal is the ordinal of the flow, from 1: a
 * Precedence of 0 is not sent (ogs_pfcp_build_create_pdr() leaves it out) and the MB-UPF requires the IE. */
static ogs_pfcp_pdr_t *smf_mbs_sess_add_flow_forwarding(
        smf_mbs_sess_t *mbs_sess, const smf_mbs_qos_flow_t *flow, uint32_t ordinal)
{
    ogs_pfcp_pdr_t *dl_pdr = NULL;
    ogs_pfcp_far_t *dl_far = NULL;
    ogs_pfcp_qer_t *dl_qer = NULL;
    int i;

    ogs_assert(mbs_sess);

    /* DL PDR */
    dl_pdr = ogs_pfcp_pdr_add(&mbs_sess->pfcp);
    ogs_assert(dl_pdr);
    dl_pdr->src_if = OGS_PFCP_INTERFACE_CORE;
    dl_pdr->precedence = flow->pcc_rules ? flow->precedence :
        ordinal + (flow->num_of_flow_desc ? 0 : SMF_MBS_UNFILTERED_PRECEDENCE);

    /* TS 29.244 table 7.5.2.2-2, SDF Filter: "this IE shall identify the SDF filter to match for the incoming
     * packet"; the PDR points to the descriptions of the flow. */
    for (i = 0; i < flow->num_of_flow_desc; i++) {
        dl_pdr->flow[i].fd = 1;
        dl_pdr->flow[i].description = flow->flow_desc[i];
    }
    dl_pdr->num_of_flow = flow->num_of_flow_desc;

    // For the PDR in MBS
    if (mbs_sess->ssm) {
        // TODO (borieher): Add support for IP ranges
        // SSM from the AF
        if (mbs_sess->ssm->dest_ip_addr.ipv4) {
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address.octet5 = 0;
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address.v4 = 1;
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address.s_ipv4_addr = mbs_sess->ssm->dest_ip_addr.addr;
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address_len =
                sizeof(dl_pdr->ip_multicast_addressing_info.ip_multicast_address.octet5) +
                sizeof(dl_pdr->ip_multicast_addressing_info.ip_multicast_address.s_ipv4_addr);
        } else if (mbs_sess->ssm->dest_ip_addr.ipv6) {
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address.octet5 = 0;
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address.v6 = 1;
            memcpy(dl_pdr->ip_multicast_addressing_info.ip_multicast_address.s_ipv6_addr,
                mbs_sess->ssm->dest_ip_addr.addr6, OGS_IPV6_LEN);
            dl_pdr->ip_multicast_addressing_info.ip_multicast_address_len =
                sizeof(dl_pdr->ip_multicast_addressing_info.ip_multicast_address.octet5) +
                sizeof(dl_pdr->ip_multicast_addressing_info.ip_multicast_address.s_ipv6_addr);
        }

        // AF source IP address
        if (mbs_sess->ssm->src_ip_addr.ipv4) {
            dl_pdr->ip_multicast_addressing_info.source_ip_address.octet5 = 0;
            dl_pdr->ip_multicast_addressing_info.source_ip_address.v4 = 1;
            dl_pdr->ip_multicast_addressing_info.source_ip_address.ipv4_addr = mbs_sess->ssm->src_ip_addr.addr;
            dl_pdr->ip_multicast_addressing_info.source_ip_address_len =
                sizeof(dl_pdr->ip_multicast_addressing_info.source_ip_address.octet5) +
                sizeof(dl_pdr->ip_multicast_addressing_info.source_ip_address.ipv4_addr);
        } else if(mbs_sess->ssm->src_ip_addr.ipv6) {
            dl_pdr->ip_multicast_addressing_info.source_ip_address.octet5 = 0;
            dl_pdr->ip_multicast_addressing_info.source_ip_address.v6 = 1;
            memcpy(dl_pdr->ip_multicast_addressing_info.source_ip_address.ipv6_addr,
                mbs_sess->ssm->src_ip_addr.addr6, OGS_IPV6_LEN);
            dl_pdr->ip_multicast_addressing_info.source_ip_address_len =
                sizeof(dl_pdr->ip_multicast_addressing_info.source_ip_address.octet5) +
                sizeof(dl_pdr->ip_multicast_addressing_info.source_ip_address.ipv6_addr);
        }

        dl_pdr->ip_multicast_addressing_info_len = dl_pdr->ip_multicast_addressing_info.ip_multicast_address_len +
            dl_pdr->ip_multicast_addressing_info.source_ip_address_len;
    }

    /* FAR */
    dl_far = ogs_pfcp_far_add(&mbs_sess->pfcp);
    ogs_assert(dl_far);
    dl_far->dst_if = OGS_PFCP_INTERFACE_ACCESS;
    ogs_pfcp_pdr_associate_far(dl_pdr, dl_far);

    /* every flow of a session is forwarded in the same way: the Apply Action is that of the MB-UPF (smf_mbs_upf_t) */
    memset(&dl_far->outer_header_creation, 0, sizeof(ogs_pfcp_outer_header_creation_t));
    //dl_far->outer_header_creation.gtpu4 = 1;
    dl_far->outer_header_creation.ssm_c_teid = 1;
    // The Outer Header Creation Description alone (2 octets): with the "Low Layer SSM and C-TEID" bit set the TEID,
    // address and port fields are not present.
    dl_far->outer_header_creation_len = 2;

        // The MBS DL PDR is given a QER, because pdr->qer is what decides whether the GTP-U PDU Session
        // Container extension header (TS 29.281/38.415) carrying the QFI is added: ogs_pfcp_send_g_pdu()
        // (lib/pfcp/path.c) guards on "if (pdr->qer && pdr->qer->qfi)". Without one, every N3mb downlink G-PDU
        // the UPF emits for a broadcast or multicast session lacks that mandatory header and a gNB rejects it
        // ("Incomplete PDU at NG-U interface: missing or invalid PDU session container").
        //
        // TS 29.244 V18.10.0 cl. 5.34.2.2, "for each MBS QoS flow": a Create PDR with its PDI, a Create QER
        // "instructing the MB-UPF to insert the QFI of the MBS QoS flow in user plane packets" and a Create FAR,
        // the QER and the FAR associated with the PDR. This is that set for one flow, with the QFI of the flow.
    dl_qer = ogs_pfcp_qer_add(&mbs_sess->pfcp);
    ogs_assert(dl_qer);
    dl_qer->qfi = flow->qfi;
    smf_mbs_qos_flow_set_qer_bit_rates(flow, dl_qer);
    ogs_pfcp_pdr_associate_qer(dl_pdr, dl_qer);
    smf_mbs_qos_flow_set_pdr_qers(mbs_sess, flow, dl_pdr);

    return dl_pdr;
}


bool smf_mbs_sess_create_mbs_data_forwarding(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_qos_flow_t *flow = NULL;
    uint32_t ordinal = 1;

    ogs_assert(mbs_sess);

    if (!smf_mbs_sess_select_upf(mbs_sess)) {
        ogs_error("No MB-UPF is configured");
        return false;
    }

    if (ogs_list_count(&mbs_sess->mbs_qos_flow_list) > SMF_MBS_MAX_FLOWS) {
        ogs_error("%d MBS QoS flows exceed the %d that a PFCP session has QERs for",
                ogs_list_count(&mbs_sess->mbs_qos_flow_list), SMF_MBS_MAX_FLOWS);
        return false;
    }

    // TS 29.244 V18.10.0 cl. 5.34.2.2: "for each MBS QoS flow: a Create PDR ... a Create QER ... a Create FAR".
    // A session whose request carried no QoS requirement (the handler always adds one) has the one flow QFI 1.
    if (ogs_list_empty(&mbs_sess->mbs_qos_flow_list)) {
        flow = ogs_calloc(1, sizeof(*flow));
        ogs_assert(flow);
        flow->qfi = 1;
        flow->five_qi = 9;
        ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
    }

    smf_mbs_sess_add_ambr_qer(mbs_sess, smf_mbs_qos_flows_session_ambr(&mbs_sess->mbs_qos_flow_list));
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, flow)
        flow->pdr = smf_mbs_sess_add_flow_forwarding(mbs_sess, flow, ordinal++);

    return true;
}

void smf_mbs_sess_set_first_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *flows)
{
    smf_mbs_qos_flow_t *flow = NULL, *next = NULL;
    uint32_t ordinal = 1;

    ogs_assert(mbs_sess);
    ogs_assert(flows);

    ogs_list_for_each_safe(&mbs_sess->mbs_qos_flow_list, next, flow) {
        ogs_list_remove(&mbs_sess->mbs_qos_flow_list, flow);
        if (flow->pdr) {
            ogs_pfcp_far_remove(flow->pdr->far);
            ogs_pfcp_qer_remove(flow->pdr->qer);
            ogs_pfcp_pdr_remove(flow->pdr);
        }
        smf_mbs_qos_flow_free(flow);
    }
    if (mbs_sess->ambr_qer)
        ogs_pfcp_qer_remove(mbs_sess->ambr_qer);
    mbs_sess->ambr_qer = NULL;
    smf_mbs_sess_add_ambr_qer(mbs_sess, smf_mbs_qos_flows_session_ambr(flows));
    ogs_list_for_each_safe(flows, next, flow) {
        ogs_list_remove(flows, flow);
        ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
        flow->qfi = ordinal;
        flow->pdr = smf_mbs_sess_add_flow_forwarding(mbs_sess, flow, ordinal++);
    }
}

static bool same_text(const char *a, const char *b)
{
    return a && b ? strcmp(a, b) == 0 : a == b;
}

bool smf_mbs_qos_flow_same_binding(const smf_mbs_qos_flow_t *a, const smf_mbs_qos_flow_t *b)
{
    return a->five_qi == b->five_qi && a->arp_present == b->arp_present &&
        a->arp_priority_level == b->arp_priority_level && a->arp_may_preempt == b->arp_may_preempt &&
        a->arp_preemptable == b->arp_preemptable && a->priority_level == b->priority_level &&
        a->aver_window_present == b->aver_window_present && a->aver_window == b->aver_window &&
        a->max_data_burst_vol_present == b->max_data_burst_vol_present &&
        a->max_data_burst_vol == b->max_data_burst_vol;
}

static bool smf_mbs_qos_flow_same_qos(const smf_mbs_qos_flow_t *a, const smf_mbs_qos_flow_t *b)
{
    return smf_mbs_qos_flow_same_binding(a, b) && a->gbr == b->gbr && a->mfbr == b->mfbr && a->gfbr == b->gfbr &&
        a->dynamic_5qi == b->dynamic_5qi && a->delay_critical == b->delay_critical &&
        a->packet_delay_budget == b->packet_delay_budget && a->packet_error_scalar == b->packet_error_scalar &&
        a->packet_error_exponent == b->packet_error_exponent;
}

/* Gives each of new_flows the QFI and the PDR of the flow of the session that stays as it: the one of the same media
 * component or of the same PCC rules, and for a flow of PCC rules another one with the same binding parameters. TS 23.503
 * V19.8.0 clause 6.1.3.2.4: "If a QoS Flow with QoS parameters identical to the binding parameters exists, the SMF binds
 * the PCC Rule to this QoS Flow". A QFI of 0 is a flow that comes. Returns how many stay. */
static int smf_mbs_sess_match_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows)
{
    smf_mbs_qos_flow_t *flow = NULL, *old = NULL;
    uint64_t taken = 0;     /* bit q: the flow of QFI q stays */
    int pass, num = 0;

    ogs_list_for_each(new_flows, flow) {
        flow->qfi = 0;
        flow->pdr = NULL;
    }
    for (pass = 0; pass < 2; pass++) {
        ogs_list_for_each(new_flows, flow) {
            if (flow->qfi || (pass == 1 && !flow->pcc_rules))
                continue;
            ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, old) {
                if (taken & ((uint64_t)1 << old->qfi))
                    continue;
                if (pass == 0 ? !same_text(flow->med_comp_num, old->med_comp_num) ||
                            !same_text(flow->pcc_rules, old->pcc_rules) :
                        !smf_mbs_qos_flow_same_binding(flow, old))
                    continue;
                flow->qfi = old->qfi;
                flow->pdr = old->pdr;
                taken |= (uint64_t)1 << old->qfi;
                num++;
                break;
            }
        }
    }
    return num;
}

/* Gives the PDR the SDF filters and the precedence of the flow. Returns whether they are others. */
static bool smf_mbs_qos_flow_set_pdr_filters(const smf_mbs_qos_flow_t *flow, ogs_pfcp_pdr_t *pdr)
{
    uint32_t precedence = pdr->precedence;
    bool changed = pdr->num_of_flow != flow->num_of_flow_desc;
    int i;

    for (i = 0; !changed && i < flow->num_of_flow_desc; i++)
        changed = strcmp(pdr->flow[i].description, flow->flow_desc[i]) != 0;

    if (flow->pcc_rules)
        precedence = flow->precedence;
    else if (flow->num_of_flow_desc)
        precedence %= SMF_MBS_UNFILTERED_PRECEDENCE;
    else if (precedence < SMF_MBS_UNFILTERED_PRECEDENCE)
        precedence += SMF_MBS_UNFILTERED_PRECEDENCE;
    if (pdr->precedence != precedence)
        changed = true;
    pdr->precedence = precedence;

    /* the descriptions belong to the flow, which stays in the session as long as the PDR */
    memset(pdr->flow, 0, sizeof(pdr->flow));
    for (i = 0; i < flow->num_of_flow_desc; i++) {
        pdr->flow[i].fd = 1;
        pdr->flow[i].description = flow->flow_desc[i];
    }
    pdr->num_of_flow = flow->num_of_flow_desc;
    return changed;
}

void smf_mbs_qos_flow_free(smf_mbs_qos_flow_t *flow)
{
    int i;

    if (flow->med_comp_num)
        ogs_free(flow->med_comp_num);
    if (flow->pcc_rules)
        ogs_free(flow->pcc_rules);
    for (i = 0; i < flow->num_of_flow_desc; i++)
        ogs_free(flow->flow_desc[i]);
    ogs_free(flow);
}

/* Replaces the QoS flows of an MBS session by new_flows (their key and 5QI set, QFI and PDR not), and the
 * user plane rules with them: a flow that stays (smf_mbs_sess_match_flows()) keeps its QFI and its rules, another
 * flow gets the lowest free QFI and a PDR, a FAR and a QER, a flow of the session that is not in new_flows is
 * taken out with its rules. The rules of the new flows are added before those of the removed flows are taken
 * out, so that no identifier is used by both in one PFCP message. TS 29.244 V18.10.0 cl. 5.34.2.2: "for each
 * MBS QoS flow: a Create PDR ... a Create QER ... a Create FAR". On success new_flows is consumed (its flows
 * are the session's) and *change tells what the user plane has to be told. On failure nothing is changed and
 * new_flows is not touched. */
bool smf_mbs_sess_replace_flows(smf_mbs_sess_t *mbs_sess, ogs_list_t *new_flows, smf_mbs_flow_change_t *change)
{
    smf_mbs_qos_flow_t *flow = NULL, *next = NULL, *old = NULL;
    uint64_t used_qfi = 0;      /* bit q: QFI q is the QFI of a flow that stays or was added */
    uint32_t precedence = 0;
    int num_kept = 0, num_new = 0, num_old = 0, tries;
    uint64_t ambr = smf_mbs_qos_flows_session_ambr(new_flows);
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(new_flows);
    ogs_assert(change);

    memset(change, 0, sizeof(*change));

    /* which flows stay: they decide how many rules the session has to hold at once */
    num_kept = smf_mbs_sess_match_flows(mbs_sess, new_flows);
    ogs_list_for_each(new_flows, flow)
        num_new++;
    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, old)
        num_old++;

    /* the rules of the flows that go and those that come are in the session together for one message */
    if (num_old + (num_new - num_kept) > SMF_MBS_MAX_FLOWS) {
        ogs_error("MBS QoS flows %d -> %d with %d kept are more than the %d that a PFCP session has QERs for",
                num_old, num_new, num_kept, SMF_MBS_MAX_FLOWS);
        return false;
    }

    ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, old)
        if (old->pdr && old->pdr->precedence % SMF_MBS_UNFILTERED_PRECEDENCE > precedence)
            precedence = old->pdr->precedence % SMF_MBS_UNFILTERED_PRECEDENCE;

    /* flows that stay */
    ogs_list_for_each(new_flows, flow) {
        ogs_list_for_each(&mbs_sess->mbs_qos_flow_list, old) {
            if (!flow->qfi || flow->qfi != old->qfi)
                continue;
            if (!smf_mbs_qos_flow_same_qos(flow, old)) {
                change->qos_changed = true;
                change->modified_qfi[change->num_modified++] = flow->qfi;
            }
            used_qfi |= (uint64_t)1 << flow->qfi;
            break;
        }
    }

    /* flows that come: the lowest free QFI, 1 to SMF_MBS_MAX_QOS_FLOWS */
    ogs_list_for_each(new_flows, flow) {
        uint8_t qfi;

        if (flow->qfi)
            continue;
        /* one that no MB-UPF gives to a flow that left, if there is any */
        for (qfi = 1; qfi <= 63 && ((used_qfi & ((uint64_t)1 << qfi)) || smf_mbs_flow_removals_have_qfi(mbs_sess, qfi)); qfi++)
            ;
        if (qfi > 63)
            for (qfi = 1; qfi <= 63 && (used_qfi & ((uint64_t)1 << qfi)); qfi++)
                ;
        if (qfi > 63) {
            ogs_error("No free QFI for an MBS QoS flow");
            return false;
        }
        flow->qfi = qfi;
        used_qfi |= (uint64_t)1 << qfi;
    }

    /* From here nothing can fail. The flows that stay with other bit rates get an Update QER. */
    ogs_list_for_each(new_flows, flow)
        if (flow->pdr && smf_mbs_qos_flow_set_qer_bit_rates(flow, flow->pdr->qer))
            change->updated[change->num_updated++] = flow->pdr;
    change->ambr_qer_added = smf_mbs_sess_add_ambr_qer(mbs_sess, ambr);
    if (ambr && mbs_sess->ambr_qer->mbr.downlink != ambr) {
        mbs_sess->ambr_qer->mbr.downlink = ambr;
        change->ambr_qer_updated = mbs_sess->ambr_qer;
    }
    ogs_list_for_each(new_flows, flow) {
        bool changed = false;

        if (!flow->pdr)
            continue;
        changed = smf_mbs_qos_flow_set_pdr_filters(flow, flow->pdr);
        if (smf_mbs_qos_flow_set_pdr_qers(mbs_sess, flow, flow->pdr))
            changed = true;
        if (changed)
            change->refiltered[change->num_refiltered++] = flow->pdr;
    }

    /* The rules of the flows that come are added first. */
    ogs_list_for_each(new_flows, flow) {
        if (flow->pdr)
            continue;
        /* TS 29.244 V19.6.0 clause 6.3.3.2: “The CP function shall not include multiple updates in a PFCP Modification Request message, e.g. Create PDR, Update PDR and Remove PDR, for the same rule identified by the Rule ID.”
         * An MB-UPF that has not removed a rule yet does not take another one with its ID. The IDs are given in turn. */
        for (precedence++, tries = 0;; tries++) {
            pdr = smf_mbs_sess_add_flow_forwarding(mbs_sess, flow, precedence);
            if (tries == 2 * OGS_MAX_NUM_OF_PDR || !smf_mbs_flow_removals_have_rules_of(mbs_sess, pdr))
                break;
            ogs_pfcp_far_remove(pdr->far);
            ogs_pfcp_qer_remove(pdr->qer);
            ogs_pfcp_pdr_remove(pdr);
        }
        flow->pdr = pdr;
        change->added[change->num_added++] = pdr;
    }

    /* flows that go */
    ogs_list_for_each_safe(&mbs_sess->mbs_qos_flow_list, next, old) {
        bool stays = false;

        ogs_list_for_each(new_flows, flow) {
            if (flow->pdr == old->pdr) {
                stays = true;
                break;
            }
        }
        ogs_list_remove(&mbs_sess->mbs_qos_flow_list, old);
        if (!stays && old->pdr) {
            change->removed[change->num_removed].pdr_id = old->pdr->id;
            change->removed[change->num_removed].far_id = old->pdr->far->id;
            change->removed[change->num_removed].qer_id = old->pdr->qer->id;
            change->removed[change->num_removed].qfi = old->qfi;
            change->num_removed++;
            ogs_pfcp_far_remove(old->pdr->far);
            ogs_pfcp_qer_remove(old->pdr->qer);
            ogs_pfcp_pdr_remove(old->pdr);
        }
        smf_mbs_qos_flow_free(old);
    }
    if (!ambr && mbs_sess->ambr_qer) {
        change->ambr_qer_removed = mbs_sess->ambr_qer->id;
        ogs_pfcp_qer_remove(mbs_sess->ambr_qer);
        mbs_sess->ambr_qer = NULL;
    }

    ogs_list_for_each_safe(new_flows, next, flow) {
        ogs_list_remove(new_flows, flow);
        ogs_list_add(&mbs_sess->mbs_qos_flow_list, flow);
    }

    return true;
}

static int smf_mbs_sess_list_delete_hash_entry(void *rec, const void *key, int klen, const void *value)
{
    ogs_hash_t *mbs_sess_list_hash = (ogs_hash_t*)rec;
    ogs_list_t *mbs_sess_list = (ogs_list_t*)value;
    smf_mbs_sess_lnode_t *lnode;
    smf_mbs_sess_lnode_t *next;

    ogs_hash_set(mbs_sess_list_hash, key, klen, NULL);

    ogs_list_for_each_safe(mbs_sess_list, next, lnode) {
        ogs_list_remove(mbs_sess_list, lnode);
        ogs_free(lnode);
    }

    ogs_free(mbs_sess_list);

    return 1;
}

static void smf_mbs_sess_list_hash_destroy(ogs_hash_t *mbs_sess_list_hash)
{
    ogs_assert(mbs_sess_list_hash);
    ogs_hash_do(smf_mbs_sess_list_delete_hash_entry, mbs_sess_list_hash, mbs_sess_list_hash);
    ogs_hash_destroy(mbs_sess_list_hash);
}

static void smf_mbs_sessions_by_tmgi_add_mbs_sess(smf_mbs_sess_t *mbs_sess)
{
    uint8_t key[SMF_MBS_TMGI_KEY_LEN];

    if (mbs_sess && mbs_sess->mbs_session_id.is_tmgi) {
        smf_mbs_sess_by_tmgi_t *entry = NULL;

        smf_mbs_tmgi_key(mbs_sess->mbs_session_id.tmgi, key);
        entry = (smf_mbs_sess_by_tmgi_t*)ogs_hash_get(self.smf_mbs_sessions_by_tmgi, key, sizeof(key));
        if (!entry) {
            entry = (smf_mbs_sess_by_tmgi_t*)ogs_calloc(1, sizeof(*entry));
            ogs_assert(entry);
            memcpy(entry->key, key, sizeof(key));
            ogs_hash_set(self.smf_mbs_sessions_by_tmgi, entry->key, sizeof(entry->key), entry);
        }
        smf_mbs_sess_lnode_t *lnode = (smf_mbs_sess_lnode_t*)ogs_calloc(1, sizeof(smf_mbs_sess_lnode_t));
        lnode->mbs_session = mbs_sess;
        ogs_list_add(&entry->list, lnode);
    }
}

static void smf_mbs_sessions_by_tmgi_remove_mbs_sess(smf_mbs_sess_t *mbs_sess)
{
    uint8_t key[SMF_MBS_TMGI_KEY_LEN];

    if (mbs_sess && mbs_sess->mbs_session_id.is_tmgi) {
        smf_mbs_sess_by_tmgi_t *entry = NULL;

        smf_mbs_tmgi_key(mbs_sess->mbs_session_id.tmgi, key);
        entry = (smf_mbs_sess_by_tmgi_t*)ogs_hash_get(self.smf_mbs_sessions_by_tmgi, key, sizeof(key));
        if (entry) {
            smf_mbs_sess_lnode_t *next;
            smf_mbs_sess_lnode_t *lnode;
            ogs_list_for_each_safe(&entry->list, next, lnode) {
                if (lnode->mbs_session == mbs_sess) {
                    ogs_list_remove(&entry->list, lnode);
                    ogs_free(lnode);
                    break;
                }
            }
            if (ogs_list_count(&entry->list) == 0) {
                ogs_hash_set(self.smf_mbs_sessions_by_tmgi, key, sizeof(key), NULL);
                ogs_free(entry);
            }
        }
    }
}

static void smf_mbs_tmgi_key(const ogs_tmgi_t *tmgi, uint8_t key[SMF_MBS_TMGI_KEY_LEN])
{
    ogs_assert(tmgi);

    memset(key, 0, SMF_MBS_TMGI_KEY_LEN);
    if (tmgi->mbs_service_id)
        memcpy(key, tmgi->mbs_service_id,
                strnlen(tmgi->mbs_service_id, OGS_MAX_MBS_SERVICE_ID_LEN));
    memcpy(key + OGS_MAX_MBS_SERVICE_ID_LEN, &tmgi->plmn_id, sizeof(tmgi->plmn_id));
}

static void smf_mbs_sessions_by_ssm_add_mbs_sess(smf_mbs_sess_t *mbs_sess)
{
    int klen;
    void *key;

    if (mbs_sess && mbs_sess->mbs_session_id.is_ssm) {
        key = smf_mbs_sessions_by_ssm_key(mbs_sess->mbs_session_id.ssm, &klen);
        ogs_list_t *mbs_sess_list = (ogs_list_t*)ogs_hash_get(self.smf_mbs_sessions_by_ssm, key, klen);
        if (!mbs_sess_list) {
            mbs_sess_list = (ogs_list_t*)ogs_calloc(1, sizeof(ogs_list_t));
            ogs_assert(mbs_sess_list);
            ogs_hash_set(self.smf_mbs_sessions_by_ssm, key, klen, mbs_sess_list);
        }
        smf_mbs_sess_lnode_t *lnode = (smf_mbs_sess_lnode_t*)ogs_calloc(1, sizeof(smf_mbs_sess_lnode_t));
        lnode->mbs_session = mbs_sess;
        ogs_list_add(mbs_sess_list, lnode);
    }
}

static void smf_mbs_sessions_by_ssm_remove_mbs_sess(smf_mbs_sess_t *mbs_sess)
{
    int klen;
    void *key;

    if (mbs_sess && mbs_sess->mbs_session_id.is_ssm) {
        key = smf_mbs_sessions_by_ssm_key(mbs_sess->mbs_session_id.ssm, &klen);
        ogs_list_t *mbs_sess_list = (ogs_list_t*)ogs_hash_get(self.smf_mbs_sessions_by_ssm, key, klen);
        if (mbs_sess_list) {
            smf_mbs_sess_lnode_t *next;
            smf_mbs_sess_lnode_t *lnode;
            ogs_list_for_each_safe(mbs_sess_list, next, lnode) {
                if (lnode->mbs_session == mbs_sess) {
                    ogs_list_remove(mbs_sess_list, lnode);
                    ogs_free(lnode);
                    break;
                }
            }
            if (ogs_list_count(mbs_sess_list) == 0) {
                ogs_hash_set(self.smf_mbs_sessions_by_ssm, key, klen, NULL);
                ogs_free(mbs_sess_list);
            }
        }
    }
}

static void *smf_mbs_sessions_by_ssm_key(ogs_ssm_t *ssm, int *klen)
{
    if (!ssm) {
        *klen = 0;
        return NULL;
    }

    *klen = sizeof(ogs_ssm_t) - sizeof(ogs_lnode_t);
    return (void*)(((char*)ssm) + sizeof(ogs_lnode_t));
}

static bool smf_mbs_sess_list_service_areas_overlap(ogs_list_t *mbs_sess_list, smf_mbs_sess_t *mbs_session)
{
    smf_mbs_sess_lnode_t *node;

    if (!mbs_sess_list || !mbs_session) return false;

        // The list is checked for entries before reporting an overlap. "No service area means overlaps with
        // everything" holds only once there is at least one session to overlap with: ogs_hash_get can return a
        // live but empty list object rather than NULL once its one-time occupant is torn down, so returning true
        // on the bucket alone rejects a brand-new SSM address as "already exists" on its first use.
    /* The global-Service-Area case does not depend on the list entry, so it is answered before the
     * loop rather than re-evaluated on every iteration. */
    if (ogs_list_empty(mbs_sess_list)) return false;
    if (!mbs_session->mbs_service_area && !mbs_session->ext_mbs_service_area) return true;

    ogs_list_for_each(mbs_sess_list, node) {
        if (smf_mbs_sess_service_areas_overlap(node->mbs_session, mbs_session)) return true;
    }

    return false;
}

static bool service_areas_overlap(const ogs_mbs_service_area_t *a, const ogs_mbs_service_area_t *b)
{
    if (a->ncgi_tai_list) {
        ogs_ncgi_tai_t *a_ncgi_tai;
        ogs_list_for_each(a->ncgi_tai_list, a_ncgi_tai) {
            if (b->ncgi_tai_list) {
                ogs_ncgi_tai_t *b_ncgi_tai;
                ogs_list_for_each(b->ncgi_tai_list, b_ncgi_tai) {
                    if (smf_tai_equal(&a_ncgi_tai->tai, &b_ncgi_tai->tai)) {
                        ogs_ncgi_t *a_ncgi;
                        ogs_list_for_each(&a_ncgi_tai->cell_list, a_ncgi) {
                            ogs_ncgi_t *b_ncgi;
                            ogs_list_for_each(&b_ncgi_tai->cell_list, b_ncgi) {
                                if (smf_ncgi_equal(a_ncgi, b_ncgi)) return true;
                            }
                        }
                    }
                }
            }
            if (b->tai_list) {
                ogs_tai_t *b_tai;
                ogs_list_for_each(b->tai_list, b_tai) {
                    if (smf_tai_equal(&a_ncgi_tai->tai, b_tai)) return true;
                }
            }
        }
    }
    if (a->tai_list) {
        ogs_tai_t *a_tai;
        ogs_list_for_each(a->tai_list, a_tai) {
            if (b->ncgi_tai_list) {
                ogs_ncgi_tai_t *b_ncgi_tai;
                ogs_list_for_each(b->ncgi_tai_list, b_ncgi_tai) {
                    if (smf_tai_equal(a_tai, &b_ncgi_tai->tai)) return true;
                }
            }
            if (b->tai_list) {
                ogs_tai_t *b_tai;
                ogs_list_for_each(b->tai_list, b_tai) {
                    if (smf_tai_equal(a_tai, b_tai)) return true;
                }
            }
        }
    }
    return false;
}

static bool is_one_of_the_tais(const ogs_tai_t *tai, const ogs_list_t *list);

bool smf_mbs_service_area_is_in_tais(const ogs_mbs_service_area_t *area, const ogs_mbs_service_area_t *tais)
{
    ogs_ncgi_tai_t *cells = NULL;
    ogs_tai_t *tai = NULL;

    ogs_assert(area);
    ogs_assert(tais && tais->tai_list);

    if (!area->tai_list && !area->ncgi_tai_list)
        return true;
    if (area->tai_list)
        ogs_list_for_each(area->tai_list, tai)
            if (is_one_of_the_tais(tai, tais->tai_list))
                return true;
    if (area->ncgi_tai_list)
        ogs_list_for_each(area->ncgi_tai_list, cells)
            if (is_one_of_the_tais(&cells->tai, tais->tai_list))
                return true;
    return false;
}

/* The TAI of NGAP has no NID, so it is not compared */
static bool is_one_of_the_tais(const ogs_tai_t *tai, const ogs_list_t *list)
{
    ogs_tai_t *other = NULL;

    ogs_list_for_each(list, other)
        if (!memcmp(&tai->plmn_id, &other->plmn_id, OGS_PLMN_ID_LEN) && smf_tac_equal(tai->tac, other->tac))
            return true;
    return false;
}

static bool smf_mbs_sess_service_areas_overlap(smf_mbs_sess_t *a, smf_mbs_sess_t *b)
{
    // If either MBS Session is for the global Service Area, then there's an overlap.
    if (!a->mbs_service_area && !a->ext_mbs_service_area) return true;
    // if (!b->mbs_service_area && !b->ext_mbs_service_area) return true; // Already tested

    if (a->mbs_service_area && b->mbs_service_area && service_areas_overlap(a->mbs_service_area, b->mbs_service_area))
        return true;

    if (a->ext_mbs_service_area && b->ext_mbs_service_area) {
        // TODO: check External MBS Service Areas overlap
        ogs_warn("smf_mbs_sess_service_areas_overlap: External MBS Service Area comparison not implemented yet!");
    }

    return false;
}

bool smf_mbs_sess_area_overlaps_another_part(const smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area)
{
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(area);

    if (!mbs_sess->location_dependent)
        return false;
    while ((part = smf_mbs_sess_next_part(mbs_sess, part)))
        if (part->mbs_service_area && service_areas_overlap(part->mbs_service_area, area))
            return true;
    return false;
}

/* TS 29.532 V19.3.0 clause 5.3.2.3.1: “If the MBS service area
 * received in the request cannot be entirely covered by the MB-SMF service area, the MB-SMF shall reduce the MBS
 * service area to be within the MB-SMF service area and continue the Update service operation using the reduced MBS
 * service area.” Clause 5.3.2.2.1 has the same for the Create service operation. The reduced area is reported in
 * redMbsServArea. The MB-SMF service area is the one of the
 * configuration (smf.mbsServiceArea.taiList); without one, nothing is restricted.
 *
 * It is a TAI list. An NcgiTai of the requested area (TS 29.571 NcgiTai: "tai" and "cellList") names the TAI its cells
 * belong to, so a cell list is within the service area when its TAI is: an NcgiTai whose TAI is outside is left out
 * with its cells, one whose TAI is inside keeps all its cells.
 *
 * Returns true only if \p requested has a TAI, or an NcgiTai, outside the service area, and then allocates \p reduced
 * (ogs_mbs_service_area_free()) with exactly the TAIs and NcgiTai that are within it. Otherwise \p reduced is not
 * touched. */
bool smf_mbs_service_area_is_empty(const ogs_mbs_service_area_t *area)
{
    return !area || ((!area->tai_list || ogs_list_count(area->tai_list) == 0) &&
            (!area->ncgi_tai_list || ogs_list_count(area->ncgi_tai_list) == 0));
}

ogs_mbs_service_area_t *smf_mbs_own_service_area(void)
{
    ogs_mbs_service_area_t *own = smf_self()->mbs_service_area, *area;
    ogs_tai_t *tai;

    if (!own || !own->tai_list || ogs_list_count(own->tai_list) == 0)
        return NULL;

    area = ogs_calloc(1, sizeof(*area));
    ogs_assert(area);
    area->tai_list = ogs_calloc(1, sizeof(*area->tai_list));
    ogs_assert(area->tai_list);
    ogs_list_for_each(own->tai_list, tai) {
        ogs_tai_t *copy = ogs_calloc(1, sizeof(*copy));

        ogs_assert(copy);
        copy->plmn_id = tai->plmn_id;
        copy->tac = tai->tac ? ogs_strdup(tai->tac) : NULL;
        copy->nid = tai->nid ? ogs_strdup(tai->nid) : NULL;
        ogs_list_add(area->tai_list, copy);
    }
    return area;
}

static bool tai_in_coverage(const ogs_tai_t *tai, ogs_mbs_service_area_t *own)
{
    ogs_tai_t *own_tai;

    ogs_list_for_each(own->tai_list, own_tai)
        if (smf_tai_equal(tai, own_tai))
            return true;
    return false;
}

bool smf_mbs_service_area_reduce(
        ogs_mbs_service_area_t *requested, ogs_mbs_service_area_t **reduced)
{
    ogs_mbs_service_area_t *own;
    ogs_tai_t *req_tai;
    ogs_ncgi_tai_t *req_nt;
    bool any_uncovered = false;

    ogs_assert(requested);
    ogs_assert(reduced);

    own = smf_self()->mbs_service_area;
    if (!own || !own->tai_list) return false;
    if (!requested->tai_list && !requested->ncgi_tai_list) return false;

    if (requested->tai_list)
        ogs_list_for_each(requested->tai_list, req_tai)
            if (!tai_in_coverage(req_tai, own)) { any_uncovered = true; break; }
    if (!any_uncovered && requested->ncgi_tai_list)
        ogs_list_for_each(requested->ncgi_tai_list, req_nt)
            if (!tai_in_coverage(&req_nt->tai, own)) { any_uncovered = true; break; }
    if (!any_uncovered) return false;

    *reduced = ogs_calloc(1, sizeof(**reduced));
    if (requested->tai_list)
        ogs_list_for_each(requested->tai_list, req_tai) {
            if (tai_in_coverage(req_tai, own)) {
                ogs_tai_t *copy = ogs_calloc(1, sizeof(*copy));
                if (!(*reduced)->tai_list)
                    (*reduced)->tai_list = ogs_calloc(1, sizeof(*(*reduced)->tai_list));
                copy->plmn_id = req_tai->plmn_id;
                copy->tac = ogs_strdup(req_tai->tac);
                if (req_tai->nid) copy->nid = ogs_strdup(req_tai->nid);
                ogs_list_add((*reduced)->tai_list, copy);
            }
        }
    if (requested->ncgi_tai_list)
        ogs_list_for_each(requested->ncgi_tai_list, req_nt) {
            ogs_ncgi_tai_t *copy;
            ogs_ncgi_t *cell;

            if (!tai_in_coverage(&req_nt->tai, own))
                continue;
            if (!(*reduced)->ncgi_tai_list)
                (*reduced)->ncgi_tai_list = ogs_calloc(1, sizeof(*(*reduced)->ncgi_tai_list));
            copy = ogs_calloc(1, sizeof(*copy));
            copy->tai.plmn_id = req_nt->tai.plmn_id;
            copy->tai.tac = ogs_strdup(req_nt->tai.tac);
            if (req_nt->tai.nid) copy->tai.nid = ogs_strdup(req_nt->tai.nid);
            ogs_list_for_each(&req_nt->cell_list, cell) {
                ogs_ncgi_t *cell_copy = ogs_calloc(1, sizeof(*cell_copy));

                cell_copy->plmn_id = cell->plmn_id;
                if (cell->nr_cell_id) cell_copy->nr_cell_id = ogs_strdup(cell->nr_cell_id);
                if (cell->nid) cell_copy->nid = ogs_strdup(cell->nid);
                ogs_list_add(&copy->cell_list, cell_copy);
            }
            ogs_list_add((*reduced)->ncgi_tai_list, copy);
        }
    /* The NR NTN Intended Service Areas only further restrict, inside the NG-RAN, the cells of the TAIs and cells above
     * (TS 29.571 V19.8.0 clause 5.9.4.4 NOTE 2); the MB-SMF transfers them as they came, so the reduced area keeps them. */
    if (requested->intended_area_list && ogs_list_count(requested->intended_area_list)) {
        ogs_intended_service_area_t *isa;

        (*reduced)->intended_area_list = ogs_calloc(1, sizeof(*(*reduced)->intended_area_list));
        ogs_list_for_each(requested->intended_area_list, isa) {
            ogs_intended_service_area_t *isa_copy = ogs_calloc(1, sizeof(*isa_copy));

            isa_copy->bytes = ogs_strdup(isa->bytes);
            ogs_list_add((*reduced)->intended_area_list, isa_copy);
        }
    }
    return true;
}

smf_mbs_service_area_result_e smf_mbs_service_area_complete(ogs_mbs_service_area_t **area, bool in_request,
        const char *service_type, bool location_dependent, const char **detail)
{
    ogs_mbs_service_area_t *reduced = NULL;

    ogs_assert(area);
    ogs_assert(service_type);
    ogs_assert(detail);

    if (in_request) {
        /* TS 29.571 V19.8.0 clause 5.9.4.4 NOTE 1: “At least one of the ncgiList IE and taiList IE shall be present.” */
        if (smf_mbs_service_area_is_empty(*area)) {
            *detail = "[mbsServiceArea] has neither a TAI nor a cell";
            return SMF_MBS_SERVICE_AREA_ERRONEOUS;
        }
        /* [Implementation-defined] Jaime (UPV): an area entirely outside the MB-SMF service area is refused.
         * TS 29.532 V19.3.0 clause 5.3.2.2.1 and clause 5.3.2.3.1 only have the area reduced, and nothing is left of it. */
        if (smf_mbs_service_area_reduce(*area, &reduced)) {
            bool nothing_left = smf_mbs_service_area_is_empty(reduced);

            ogs_mbs_service_area_free(reduced);
            if (nothing_left) {
                *detail = "[mbsServiceArea] is outside the MB-SMF service area";
                return SMF_MBS_SERVICE_AREA_DENIED;
            }
        }
        return SMF_MBS_SERVICE_AREA_OK;
    }

    if (location_dependent) {
        *detail = "a location dependent MBS session needs [mbsServiceArea]";
        return SMF_MBS_SERVICE_AREA_ERRONEOUS;
    }

    /* TS 29.518 V19.8.0 table 6.5.6.2.2-1: “Either the mbsServiceAreaInfoList IE or the mbsServiceArea IE shall
     * be present.” The MBS service area is requested for a location dependent or a local MBS service (TS 29.532 V19.3.0
     * clause 5.3.2.2.1); a broadcast session requested without one is delivered in the MB-SMF service area, and an MB-SMF
     * that has none configured cannot deliver it (Table 6.2.7.3-1, MBS_POLICY_CONTEXT_DENIED: "rejected due to operator
     * policies and/or local configuration"). */
    if (ogs_strcasecmp(service_type, "BROADCAST") == 0) {
        *area = smf_mbs_own_service_area();
        if (!*area) {
            *detail = "no MBS service area requested and none configured in the MB-SMF";
            return SMF_MBS_SERVICE_AREA_DENIED;
        }
    }
    return SMF_MBS_SERVICE_AREA_OK;
}

/* The address of a PFCP peer, one entry of its address list (the one in use, else the first), as a standalone value */
ogs_sockaddr_t smf_pfcp_node_addr(ogs_pfcp_node_t *node)
{
    ogs_sockaddr_t addr;
    const ogs_sockaddr_t *src = NULL;

    ogs_assert(node);
    src = node->current_addr ? node->current_addr : node->addr_list;
    memset(&addr, 0, sizeof(addr));
    if (src) {
        addr = *src;
        addr.next = NULL;
    }
    return addr;
}

/* A TAC string read as a hexadecimal number of at most 24 bits, the way the AMF reads one (ogs_uint24_from_string()).
 * False for anything else, such as an empty string, a sign, a "0x" prefix or a longer number. */
static bool smf_tac_value(const char *tac, uint32_t *value)
{
    uint32_t v = 0;

    if (!tac || !*tac) return false;
    for (; *tac; tac++) {
        unsigned char c = (unsigned char)*tac;

        if (!isxdigit(c)) return false;
        v = v * 16 + (uint32_t)(c <= '9' ? c - '0' : tolower(c) - 'a' + 10);
        if (v > 0xFFFFFF) return false;
    }
    *value = v;
    return true;
}

/* The same TAC in any spelling ("1", "000001", "0000FF" and "ff") is the same TAC, as it is for the AMF; what is not a
 * number is compared as text. */
static bool smf_tac_equal(const char *a, const char *b)
{
    uint32_t va, vb;

    if (!a || !b) return !a && !b;
    if (smf_tac_value(a, &va) && smf_tac_value(b, &vb)) return va == vb;
    return strcmp(a, b) == 0;
}

/* TS 29.571 V19.8.0 clause 5.4.2: “Pattern: '^[A-Fa-f0-9]{11}$'” */
static bool smf_nid_equal(const char *a, const char *b)
{
    return a && b ? ogs_strcasecmp(a, b) == 0 : a == b;
}

static bool smf_tai_equal(const ogs_tai_t *a, const ogs_tai_t *b)
{
    if (!a && !b) return true;
    if (!a || !b) return false;
    if (ogs_plmn_id_mcc(&a->plmn_id) == ogs_plmn_id_mcc(&b->plmn_id) &&
        ogs_plmn_id_mnc(&a->plmn_id) == ogs_plmn_id_mnc(&b->plmn_id)) {
        return smf_tac_equal(a->tac, b->tac) && smf_nid_equal(a->nid, b->nid);
    }
    return false;
}

static bool smf_ncgi_equal(const ogs_ncgi_t *a, const ogs_ncgi_t *b)
{
    if (!a && !b) return true;
    if (!a || !b) return false;
    if (ogs_plmn_id_mcc(&a->plmn_id) == ogs_plmn_id_mcc(&b->plmn_id) &&
        ogs_plmn_id_mnc(&a->plmn_id) == ogs_plmn_id_mnc(&b->plmn_id)) {
        /* the same clause: “Pattern: '^[A-Fa-f0-9]{9}$'” */
        return ogs_strcasecmp(a->nr_cell_id, b->nr_cell_id) == 0 && smf_nid_equal(a->nid, b->nid);
    }
    return false;
}

/* ---- the status subscriptions of MBS sessions ---- */

bool smf_mbs_subsc_set_notify_uri(smf_mbs_subsc_t *subsc, const char *notify_uri)
{
    ogs_sbi_client_t *client = NULL;

    ogs_assert(subsc);
    ogs_assert(notify_uri);

    client = ogs_sbi_client_from_uri(notify_uri);
    if (!client)
        return false;

    /* the client holds the address only; the target of a notification is the whole URI */
    if (subsc->notify_uri)
        ogs_free(subsc->notify_uri);
    subsc->notify_uri = ogs_strdup(notify_uri);
    subsc->client = client;
    return true;
}

smf_mbs_subsc_t *smf_mbs_subsc_add(smf_mbs_sess_t *mbs_sess, uint32_t events, const char *notify_uri,
        const char *notify_correlation_id, const char *expiry_time, const char *nf_instance_id)
{
    smf_mbs_subsc_t *subsc = NULL;

    ogs_assert(mbs_sess);
    ogs_assert(notify_uri);

    subsc = ogs_calloc(1, sizeof(*subsc));
    ogs_assert(subsc);
    subsc->id = ogs_msprintf("%u", ++self.next_mbs_subsc_id);
    subsc->mbs_sess_id = mbs_sess->id;
    subsc->events = events;
    if (!smf_mbs_subsc_set_notify_uri(subsc, notify_uri)) {
        ogs_free(subsc->id);
        ogs_free(subsc);
        return NULL;
    }
    if (notify_correlation_id)
        subsc->notify_correlation_id = ogs_strdup(notify_correlation_id);
    if (expiry_time)
        subsc->expiry_time = ogs_strdup(expiry_time);
    if (nf_instance_id)
        subsc->nf_instance_id = ogs_strdup(nf_instance_id);
    ogs_list_add(&self.smf_mbs_subsc_list, subsc);

    return subsc;
}

smf_mbs_subsc_t *smf_mbs_subsc_find_by_id(const char *id)
{
    smf_mbs_subsc_t *subsc = NULL;

    if (!id)
        return NULL;
    ogs_list_for_each(&self.smf_mbs_subsc_list, subsc)
        if (strcmp(subsc->id, id) == 0)
            return subsc;

    return NULL;
}

void smf_mbs_subsc_remove(smf_mbs_subsc_t *subsc)
{
    ogs_assert(subsc);

    ogs_list_remove(&self.smf_mbs_subsc_list, subsc);
    ogs_free(subsc->id);
    if (subsc->notify_uri)
        ogs_free(subsc->notify_uri);
    if (subsc->notify_correlation_id)
        ogs_free(subsc->notify_correlation_id);
    if (subsc->expiry_time)
        ogs_free(subsc->expiry_time);
    if (subsc->nf_instance_id)
        ogs_free(subsc->nf_instance_id);
    ogs_free(subsc);
}

void smf_mbs_subsc_remove_all(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_subsc_t *subsc = NULL, *next = NULL;

    ogs_assert(mbs_sess);

    ogs_list_for_each_safe(&self.smf_mbs_subsc_list, next, subsc)
        if (subsc->mbs_sess_id == mbs_sess->id)
            smf_mbs_subsc_remove(subsc);
}

bool smf_mbs_subsc_is_expired(const smf_mbs_subsc_t *subsc)
{
    ogs_time_t expiry;

    ogs_assert(subsc);

    if (!subsc->expiry_time)
        return false;
    if (ogs_sbi_time_from_string(&expiry, subsc->expiry_time) == false)
        return false;

    return expiry <= ogs_time_now();
}
