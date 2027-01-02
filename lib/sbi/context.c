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

#include <regex.h>
#include "ogs-sbi.h"

int __ogs_sbi_domain;
static ogs_sbi_context_t self;
static int context_initialized = 0;

static OGS_POOL(nf_instance_pool, ogs_sbi_nf_instance_t);
static OGS_POOL(nf_service_pool, ogs_sbi_nf_service_t);
static OGS_POOL(xact_pool, ogs_sbi_xact_t);
static OGS_POOL(subscription_spec_pool, ogs_sbi_subscription_spec_t);
static OGS_POOL(subscription_data_pool, ogs_sbi_subscription_data_t);
static OGS_POOL(nf_info_pool, ogs_sbi_nf_info_t);

void ogs_sbi_context_init(OpenAPI_nf_type_e nf_type)
{
    char nf_instance_id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(nf_type);

    ogs_assert(context_initialized == 0);

    /* Initialize SBI context */
    memset(&self, 0, sizeof(ogs_sbi_context_t));

    ogs_log_install_domain(&__ogs_sbi_domain, "sbi", ogs_core()->log.level);

    ogs_sbi_message_init(ogs_app()->pool.message, ogs_app()->pool.message);
    ogs_sbi_server_init(ogs_app()->pool.event, ogs_app()->pool.event);
    ogs_sbi_client_init(ogs_app()->pool.event, ogs_app()->pool.event);

    ogs_list_init(&self.nf_instance_list);
    ogs_pool_init(&nf_instance_pool, ogs_app()->pool.nf);
    ogs_pool_init(&nf_service_pool, ogs_app()->pool.nf_service);

    ogs_pool_init(&xact_pool, ogs_app()->pool.xact);

    ogs_list_init(&self.subscription_spec_list);
    ogs_pool_init(&subscription_spec_pool, ogs_app()->pool.subscription);

    ogs_list_init(&self.subscription_data_list);
    ogs_pool_init(&subscription_data_pool, ogs_app()->pool.subscription);

    ogs_pool_init(&nf_info_pool, ogs_app()->pool.nf * OGS_MAX_NUM_OF_NF_INFO);

    /* Add SELF NF-Instance */
    self.nf_instance = ogs_sbi_nf_instance_add();
    ogs_assert(self.nf_instance);

    ogs_uuid_get(&self.uuid);
    ogs_uuid_format(nf_instance_id, &self.uuid);
    ogs_sbi_nf_instance_set_id(self.nf_instance, nf_instance_id);
    ogs_sbi_nf_instance_set_type(self.nf_instance, nf_type);

    /*
     * Why: the NF registers when it was (re)started, so that a consumer can tell that the resources it created in the NF before that
     * time are lost.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
     */
    self.nf_instance->recovery_time = ogs_sbi_localtime_string(ogs_time_now());

    /* Add NRF NF-Instance */
    if (nf_type != OpenAPI_nf_type_NRF) {
        self.nrf_instance = ogs_sbi_nf_instance_add();
        ogs_assert(self.nrf_instance);
        ogs_sbi_nf_instance_set_type(self.nrf_instance, OpenAPI_nf_type_NRF);
    }

    /* Add SCP NF-Instance */
    if (nf_type != OpenAPI_nf_type_NRF) {
        self.scp_instance = ogs_sbi_nf_instance_add();
        ogs_assert(self.scp_instance);
        ogs_sbi_nf_instance_set_type(self.scp_instance, OpenAPI_nf_type_SCP);
    }

    context_initialized = 1;
}

void ogs_sbi_context_final(void)
{
    ogs_assert(context_initialized == 1);

    ogs_sbi_subscription_data_remove_all();
    ogs_pool_final(&subscription_data_pool);

    ogs_sbi_subscription_spec_remove_all();
    ogs_pool_final(&subscription_spec_pool);

    ogs_pool_final(&xact_pool);

    ogs_sbi_overload_final();
    ogs_sbi_availability_final();

    ogs_sbi_nf_instance_remove_all();

    ogs_pool_final(&nf_instance_pool);
    ogs_pool_final(&nf_service_pool);
    ogs_pool_final(&nf_info_pool);

    ogs_sbi_oauth2_final();

    ogs_sbi_client_final();
    ogs_sbi_server_final();
    ogs_sbi_message_final();

    context_initialized = 0;
}

ogs_sbi_context_t *ogs_sbi_self(void)
{
    return &self;
}

static int ogs_sbi_context_prepare(void)
{
#if ENABLE_ACCEPT_ENCODING
    self.content_encoding = "gzip";
#endif

    self.tls.server.scheme = OpenAPI_uri_scheme_http;
    self.tls.client.scheme = OpenAPI_uri_scheme_http;

    /* Initialize delegated config with defaults */
    self.client_delegated_config.nrf.nfm  = OGS_SBI_CLIENT_DELEGATED_AUTO;
    self.client_delegated_config.nrf.disc = OGS_SBI_CLIENT_DELEGATED_AUTO;
    self.client_delegated_config.scp.next = OGS_SBI_CLIENT_DELEGATED_AUTO;

    return OGS_OK;
}

static int ogs_sbi_context_validation(
        const char *local, const char *nrf, const char *scp)
{
#define MAX_MODE 3
    int i;
    ogs_sbi_client_delegated_mode_e mode[MAX_MODE];

    ogs_assert(context_initialized == 1);

    /*
     * If SMF is only used in 4G EPC, no SBI interface is required.
     * The UPF has no SBI service: it needs an SBI client only to register at the NRF, when it is configured to.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 5.2.2.2.2.
     */
    if (local && strcmp(local, "smf") != 0 && strcmp(local, "upf") != 0 && ogs_sbi_server_first() == NULL) {
        ogs_error("No %s.sbi.address: in '%s'", local, ogs_app()->file);
        return OGS_ERROR;
    }

    mode[0] = self.client_delegated_config.nrf.nfm;
    mode[1] = self.client_delegated_config.nrf.disc;
    mode[2] = self.client_delegated_config.scp.next;

    for (i = 0; i < MAX_MODE; i++) {
        switch (mode[i]) {
        case OGS_SBI_CLIENT_DELEGATED_AUTO:
            if (local && strcmp(local, "nrf") == 0) {
                /* Skip NRF */
            } else if (local && strcmp(local, "scp") == 0) {
                /* Skip SCP */
            } else if (local && strcmp(local, "smf") == 0) {
                /* Skip SMF since SMF can run 4G */
            } else if (local && strcmp(local, "upf") == 0) {
                /* Skip UPF since the NRF registration of a UPF is optional */
            } else {
                if (NF_INSTANCE_CLIENT(self.nrf_instance) ||
                    NF_INSTANCE_CLIENT(self.scp_instance)) {
                } else {
                    ogs_error("[%d] DELEGATED_AUTO - "
                            "Both NRF and %s are unavailable",
                            i, scp && strcmp(scp, "next_scp") == 0 ?
                                "Next-hop SCP" : "SCP");
                    return OGS_ERROR;
                }
            }
            break;
        case OGS_SBI_CLIENT_DELEGATED_YES:
            if (NF_INSTANCE_CLIENT(self.scp_instance) == NULL) {
                ogs_error("[%d] DELEGATED_YES - no %s available",
                        i, scp && strcmp(scp, "next_scp") == 0 ?
                            "Next-hop SCP" : "SCP");
                return OGS_ERROR;
            }
            break;
        case OGS_SBI_CLIENT_DELEGATED_NO:
            if (NF_INSTANCE_CLIENT(self.nrf_instance) == NULL) {
                ogs_error("[%d] DELEGATED_NO - no NRF available", i);
                return OGS_ERROR;
            }
            break;
        default:
            ogs_fatal("[%d] Invalid dicovery-config delegated [%d]",
                    i, mode[i]);
            ogs_assert_if_reached();
        }
    }

    if (ogs_sbi_self()->tls.server.scheme == OpenAPI_uri_scheme_https) {
        if (!ogs_sbi_self()->tls.server.private_key) {
            ogs_error("HTTPS scheme enabled but no server key");
            return OGS_ERROR;
        }
        if (!ogs_sbi_self()->tls.server.cert) {
            ogs_error("HTTPS scheme enabled but no server certificate");
            return OGS_ERROR;
        }
    }

    if (ogs_sbi_self()->tls.server.verify_client) {
        if (!ogs_sbi_self()->tls.server.verify_client_cacert) {
            ogs_error("CLIENT verification enabled but no CA certificate");
            return OGS_ERROR;
        }
    }

    return OGS_OK;
}

int ogs_sbi_context_parse_config(
        const char *local, const char *nrf, const char *scp)
{
    int rv;
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
    int idx = 0;

    document = ogs_app()->document;
    ogs_assert(document);

    rv = ogs_sbi_context_prepare();
    if (rv != OGS_OK) return rv;

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if (local && !strcmp(root_key, local) &&
            idx++ == ogs_app()->config_section_id) {
            ogs_yaml_iter_t local_iter;
            ogs_yaml_iter_recurse(&root_iter, &local_iter);
            while (ogs_yaml_iter_next(&local_iter)) {
                const char *local_key = ogs_yaml_iter_key(&local_iter);
                ogs_assert(local_key);
                if (!strcmp(local_key, "default")) {
                    ogs_yaml_iter_t default_iter;
                    ogs_yaml_iter_recurse(&local_iter, &default_iter);
                    while (ogs_yaml_iter_next(&default_iter)) {
                        const char *default_key =
                            ogs_yaml_iter_key(&default_iter);
                        ogs_assert(default_key);
                        if (!strcmp(default_key, "interface")) {
                           self.local_if = ogs_yaml_iter_value(&default_iter);
                        } else if (!strcmp(default_key, "tls")) {
                            ogs_yaml_iter_t tls_iter;
                            ogs_yaml_iter_recurse(&default_iter, &tls_iter);
                            while (ogs_yaml_iter_next(&tls_iter)) {
                                const char *tls_key =
                                    ogs_yaml_iter_key(&tls_iter);
                                ogs_assert(tls_key);
                                if (!strcmp(tls_key, "server")) {
                                    ogs_yaml_iter_t server_iter;
                                    ogs_yaml_iter_recurse(
                                            &tls_iter, &server_iter);
                                    while (ogs_yaml_iter_next(&server_iter)) {
                                        const char *server_key =
                                            ogs_yaml_iter_key(&server_iter);
                                        ogs_assert(server_key);
                                        if (!strcmp(server_key, "scheme")) {
                                            const char *v = ogs_yaml_iter_value(
                                                    &server_iter);
                                            if (v) {
                                                if (!ogs_strcasecmp(
                                                            v, "https"))
                                                    self.tls.server.scheme =
                                                    OpenAPI_uri_scheme_https;
                                                else if (!ogs_strcasecmp(
                                                            v, "http"))
                                                    self.tls.server.scheme =
                                                    OpenAPI_uri_scheme_http;
                                                else
                                                    ogs_warn(
                                                        "unknown scheme `%s`",
                                                        v);
                                            }
                                        } else if (!strcmp(server_key,
                                                    "private_key")) {
                                            self.tls.server.private_key =
                                                ogs_yaml_iter_value(
                                                        &server_iter);
                                        } else if (!strcmp(server_key,
                                                    "cert")) {
                                            self.tls.server.cert =
                                                ogs_yaml_iter_value(
                                                        &server_iter);
                                        } else if (!strcmp(server_key,
                                                    "sslkeylogfile")) {
                                            self.tls.server.sslkeylog =
                                                ogs_yaml_iter_value(
                                                        &server_iter);
                                        } else if (!strcmp(server_key,
                                                    "verify_client")) {
                                            self.tls.server.verify_client =
                                                ogs_yaml_iter_bool(
                                                        &server_iter);
                                        } else if (!strcmp(server_key,
                                                    "verify_client_cacert")) {
                                            self.tls.server.
                                                verify_client_cacert =
                                                    ogs_yaml_iter_value(
                                                        &server_iter);
                                        }
                                    }
                                } else if (!strcmp(tls_key, "client")) {
                                    ogs_yaml_iter_t client_iter;
                                    ogs_yaml_iter_recurse(
                                            &tls_iter, &client_iter);
                                    while (ogs_yaml_iter_next(&client_iter)) {
                                        const char *client_key =
                                            ogs_yaml_iter_key(&client_iter);
                                        ogs_assert(client_key);
                                        if (!strcmp(client_key, "scheme")) {
                                            const char *v = ogs_yaml_iter_value(
                                                    &client_iter);
                                            if (v) {
                                                if (!ogs_strcasecmp(
                                                            v, "https"))
                                                    self.tls.client.scheme =
                                                    OpenAPI_uri_scheme_https;
                                                else if (!ogs_strcasecmp(
                                                            v, "http"))
                                                    self.tls.client.scheme =
                                                    OpenAPI_uri_scheme_http;
                                                else
                                                    ogs_warn(
                                                        "unknown scheme `%s`",
                                                        v);
                                            }
                                        } else if (!strcmp(client_key,
                                                    "insecure_skip_verify")) {
                                            self.tls.client.
                                                insecure_skip_verify =
                                                    ogs_yaml_iter_bool(
                                                        &client_iter);
                                        } else if (!strcmp(client_key,
                                                    "cacert")) {
                                            self.tls.client.cacert =
                                                ogs_yaml_iter_value(
                                                        &client_iter);
                                        } else if (!strcmp(client_key,
                                                    "client_private_key")) {
                                            self.tls.client.private_key =
                                                ogs_yaml_iter_value(
                                                        &client_iter);
                                        } else if (!strcmp(client_key,
                                                    "client_cert")) {
                                            self.tls.client.cert =
                                                ogs_yaml_iter_value(
                                                        &client_iter);
                                        } else if (!strcmp(client_key,
                                                    "client_sslkeylogfile")) {
                                            self.tls.client.sslkeylog =
                                                ogs_yaml_iter_value(
                                                        &client_iter);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    idx = 0;
    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if (local && !strcmp(root_key, local) &&
            idx++ == ogs_app()->config_section_id) {
            ogs_yaml_iter_t local_iter;
            ogs_yaml_iter_recurse(&root_iter, &local_iter);
            while (ogs_yaml_iter_next(&local_iter)) {
                const char *local_key = ogs_yaml_iter_key(&local_iter);
                ogs_assert(local_key);
                if (!strcmp(local_key, "sbi")) {
                    ogs_yaml_iter_t sbi_iter;
                    ogs_yaml_iter_recurse(&local_iter, &sbi_iter);
                    while (ogs_yaml_iter_next(&sbi_iter)) {
                        const char *sbi_key = ogs_yaml_iter_key(&sbi_iter);
                        ogs_assert(sbi_key);
                        if (!strcmp(sbi_key, "server")) {
                            rv = ogs_sbi_context_parse_server_config(
                                    &sbi_iter, NULL);
                            if (rv != OGS_OK) {
                                ogs_error("ogs_sbi_context_parse_server_"
                                        "config() failed");
                                return rv;
                            }
                        } else if (!strcmp(sbi_key, "availability")) {
                            rv = ogs_sbi_availability_parse_config(&sbi_iter);
                            if (rv != OGS_OK) {
                                ogs_error("ogs_sbi_availability_parse_config()"
                                        " failed");
                                return rv;
                            }
                        } else if (!strcmp(sbi_key, "client")) {
                            ogs_yaml_iter_t client_iter;
                            ogs_yaml_iter_recurse(&sbi_iter, &client_iter);
                            while (ogs_yaml_iter_next(&client_iter)) {
                                const char *client_key =
                                    ogs_yaml_iter_key(&client_iter);
                                ogs_assert(client_key);
                                if (ogs_global_conf()->
                                        parameter.no_nrf == false &&
                                    nrf && !strcmp(client_key, nrf)) {
                                    ogs_yaml_iter_t nrf_array, nrf_iter;
                                    ogs_yaml_iter_recurse(&client_iter,
                                            &nrf_array);
                                    do {
                                        ogs_sbi_client_t *client = NULL;

                                        if (ogs_yaml_iter_type(&nrf_array) ==
                                                YAML_MAPPING_NODE) {
                                            memcpy(&nrf_iter, &nrf_array,
                                                    sizeof(ogs_yaml_iter_t));
                                        } else if (ogs_yaml_iter_type(
                                                    &nrf_array) ==
                                                YAML_SEQUENCE_NODE) {
                                            if (!ogs_yaml_iter_next(&nrf_array))
                                                break;
                                            ogs_yaml_iter_recurse(
                                                    &nrf_array, &nrf_iter);
                                        } else if (ogs_yaml_iter_type(
                                                    &nrf_array) ==
                                                YAML_SCALAR_NODE) {
                                            break;
                                        } else
                                            ogs_assert_if_reached();

                                        if (NF_INSTANCE_CLIENT(
                                                    self.nrf_instance)) {
                                            ogs_error("Only one NRF client "
                                                    "can be set");
                                            return OGS_ERROR;
                                        }

                                        client =
                                            ogs_sbi_context_parse_client_config(
                                                &nrf_iter);
                                        if (!client) {
                                            ogs_error("ogs_sbi_context_parse_"
                                                    "client_config() failed");
                                            return OGS_ERROR;
                                        }

                                        OGS_SBI_SETUP_CLIENT(
                                                self.nrf_instance, client);

                                    } while (ogs_yaml_iter_type(&nrf_array) ==
                                            YAML_SEQUENCE_NODE);
                                } else if (ogs_global_conf()->
                                        parameter.no_scp == false &&
                                        scp && !strcmp(client_key, scp)) {
                                    ogs_yaml_iter_t scp_array, scp_iter;
                                    ogs_yaml_iter_recurse(
                                            &client_iter, &scp_array);
                                    do {
                                        ogs_sbi_client_t *client = NULL;

                                        if (ogs_yaml_iter_type(&scp_array) ==
                                                YAML_MAPPING_NODE) {
                                            memcpy(&scp_iter, &scp_array,
                                                    sizeof(ogs_yaml_iter_t));
                                        } else if (ogs_yaml_iter_type(
                                                    &scp_array) ==
                                            YAML_SEQUENCE_NODE) {
                                            if (!ogs_yaml_iter_next(&scp_array))
                                                break;
                                            ogs_yaml_iter_recurse(
                                                    &scp_array, &scp_iter);
                                        } else if (ogs_yaml_iter_type(
                                                    &scp_array) ==
                                                YAML_SCALAR_NODE) {
                                            break;
                                        } else
                                            ogs_assert_if_reached();

                                        if (NF_INSTANCE_CLIENT(
                                                    self.scp_instance)) {
                                            ogs_error("Only one SCP client "
                                                    "can be set");
                                            return OGS_ERROR;
                                        }

                                        client =
                                            ogs_sbi_context_parse_client_config(
                                                &scp_iter);
                                        if (!client) {
                                            ogs_error("ogs_sbi_context_parse_"
                                                    "client_config() failed");
                                            return OGS_ERROR;
                                        }

                                        OGS_SBI_SETUP_CLIENT(
                                                self.scp_instance, client);

                                    } while (ogs_yaml_iter_type(&scp_array) ==
                                            YAML_SEQUENCE_NODE);
                                }
                                /* Parse delegated section */
                                else if (!strcmp(client_key, "delegated")) {
                                    ogs_yaml_iter_t delegated_iter;
                                    ogs_yaml_iter_recurse(&client_iter,
                                                          &delegated_iter);

                                    while (ogs_yaml_iter_next(
                                               &delegated_iter)) {
                                        const char *del_key =
                                            ogs_yaml_iter_key(
                                                &delegated_iter);
                                        if (!strcmp(del_key, "nrf")) {
                                            ogs_yaml_iter_t nrf_iter;
                                            ogs_yaml_iter_recurse(
                                                &delegated_iter, &nrf_iter);
                                            while (ogs_yaml_iter_next(
                                                       &nrf_iter)) {
                                                const char *nrf_key =
                                                    ogs_yaml_iter_key(
                                                        &nrf_iter);
                                                const char *nrf_val =
                                                    ogs_yaml_iter_value(
                                                        &nrf_iter);
                                                ogs_assert(nrf_key);

                                                if (!strcmp(nrf_key,"nfm")) {
                                                    if (!strcmp(nrf_val,"no")) {
                                                        self.client_delegated_config.nrf.nfm =
                                                        OGS_SBI_CLIENT_DELEGATED_NO;
                                                    } else if (!strcmp(
                                                        nrf_val,"yes")) {
                                                        self.client_delegated_config.nrf.nfm =
                                                        OGS_SBI_CLIENT_DELEGATED_YES;
                                                    } else if (!strcmp(
                                                        nrf_val,"auto")) {
                                                        self.client_delegated_config.nrf.nfm =
                                                        OGS_SBI_CLIENT_DELEGATED_AUTO;
                                                    } else {
                                                        ogs_warn("unknown "
                                                            "'nfm' `%s`",
                                                            nrf_val);
                                                    }
                                                } else if (!strcmp(
                                                           nrf_key,"disc")) {
                                                    if (!strcmp(nrf_val,"no")) {
                                                        self.client_delegated_config.nrf.disc =
                                                        OGS_SBI_CLIENT_DELEGATED_NO;
                                                    } else if (!strcmp(
                                                        nrf_val,"yes")) {
                                                        self.client_delegated_config.nrf.disc =
                                                        OGS_SBI_CLIENT_DELEGATED_YES;
                                                    } else if (!strcmp(
                                                        nrf_val,"auto")) {
                                                        self.client_delegated_config.nrf.disc =
                                                        OGS_SBI_CLIENT_DELEGATED_AUTO;
                                                    } else {
                                                        ogs_warn("unknown "
                                                            "'disc' `%s`",
                                                            nrf_val);
                                                    }
                                                } else {
                                                    ogs_warn("unknown nrf "
                                                        "delegated key `%s`",
                                                        nrf_key);
                                                }
                                            }
                                        } else if (!strcmp(del_key, "scp")) {
                                            ogs_yaml_iter_t scp_iter;
                                            ogs_yaml_iter_recurse(
                                                &delegated_iter, &scp_iter);
                                            while (ogs_yaml_iter_next(
                                                       &scp_iter)) {
                                                const char *scp_key =
                                                    ogs_yaml_iter_key(
                                                        &scp_iter);
                                                const char *scp_val =
                                                    ogs_yaml_iter_value(
                                                        &scp_iter);
                                                ogs_assert(scp_key);

                                                if (!strcmp(scp_key,"next")) {
                                                    if (!strcmp(scp_val,"no")) {
                                                        self.client_delegated_config.scp.next =
                                                        OGS_SBI_CLIENT_DELEGATED_NO;
                                                    } else if (!strcmp(
                                                        scp_val,"yes")) {
                                                        self.client_delegated_config.scp.next =
                                                        OGS_SBI_CLIENT_DELEGATED_YES;
                                                    } else if (!strcmp(
                                                        scp_val,"auto")) {
                                                        self.client_delegated_config.scp.next =
                                                        OGS_SBI_CLIENT_DELEGATED_AUTO;
                                                    } else {
                                                        ogs_warn("unknown "
                                                            "'next' `%s`",
                                                            scp_val);
                                                    }
                                                } else {
                                                    ogs_warn("unknown scp "
                                                        "delegated key `%s`",
                                                        scp_key);
                                                }
                                            }
                                        } else {
                                            ogs_warn("unknown delegated "
                                                "key `%s`", del_key);
                                        }
                                    }
                                }
                            }
                        } else if (!strcmp(sbi_key, "locality")) {
                            /* Silent sentence: the specification does not say where an NF learns its own location. */
                            const char *locality = ogs_yaml_iter_value(&sbi_iter);

                            if (locality && *locality) {
                                if (ogs_sbi_self()->nf_instance->locality)
                                    ogs_free(ogs_sbi_self()->nf_instance->locality);
                                ogs_sbi_self()->nf_instance->locality = ogs_strdup(locality);
                            }
                        } else
                            ogs_warn("unknown key `%s`", sbi_key);
                    }
                } else if (!strcmp(local_key, "oauth2")) {
                    ogs_yaml_iter_t oauth2_iter;
                    ogs_yaml_iter_recurse(&local_iter, &oauth2_iter);
                    rv = ogs_sbi_oauth2_parse_config(&oauth2_iter);
                    if (rv != OGS_OK) return rv;
                } else if (!strcmp(local_key, "service_name")) {
                    ogs_yaml_iter_t service_name_iter;
                    ogs_yaml_iter_recurse(&local_iter, &service_name_iter);
                    ogs_assert(ogs_yaml_iter_type(
                                &service_name_iter) != YAML_MAPPING_NODE);

                    do {
                        const char *v = NULL;

                        if (ogs_yaml_iter_type(&service_name_iter) ==
                                YAML_SEQUENCE_NODE) {
                            if (!ogs_yaml_iter_next(&service_name_iter))
                                break;
                        }

                        v = ogs_yaml_iter_value(&service_name_iter);
                        if (v && strlen(v)) {
                            OpenAPI_service_name_e name =
                                OpenAPI_service_name_FromString((char *)v);
                            if (name)
                                self.service_name[self.num_of_service_name++] =
                                    name;
                            else
                                ogs_warn("unknown service-name `%s`", v);
                        }

                    } while (ogs_yaml_iter_type(
                                &service_name_iter) == YAML_SEQUENCE_NODE);

                }
            }
        }
    }

    rv = ogs_sbi_context_validation(local, nrf, scp);
    if (rv != OGS_OK) return rv;

    return OGS_OK;
}

int ogs_sbi_context_parse_hnet_config(ogs_yaml_iter_t *root_iter)
{
    int rv;
    ogs_yaml_iter_t hnet_array, hnet_iter;

    ogs_assert(root_iter);
    ogs_yaml_iter_recurse(root_iter, &hnet_array);
    do {
        uint8_t id = 0, scheme = 0;
        const char *filename = NULL;

        if (ogs_yaml_iter_type(&hnet_array) == YAML_MAPPING_NODE) {
            memcpy(&hnet_iter, &hnet_array, sizeof(ogs_yaml_iter_t));
        } else if (ogs_yaml_iter_type(&hnet_array) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(&hnet_array))
                break;
            ogs_yaml_iter_recurse(&hnet_array, &hnet_iter);
        } else if (ogs_yaml_iter_type(&hnet_array) == YAML_SCALAR_NODE) {
            break;
        } else
            ogs_assert_if_reached();

        while (ogs_yaml_iter_next(&hnet_iter)) {
            const char *hnet_key = ogs_yaml_iter_key(&hnet_iter);
            ogs_assert(hnet_key);
            if (!strcmp(hnet_key, "id")) {
                const char *v = ogs_yaml_iter_value(&hnet_iter);
                if (v) {
                    if (atoi(v) >= 1 && atoi(v) <= 254)
                        id = atoi(v);
                }
            } else if (!strcmp(hnet_key, "scheme")) {
                const char *v = ogs_yaml_iter_value(&hnet_iter);
                if (v) {
                    if (atoi(v) == 1 || atoi(v) == 2)
                        scheme = atoi(v);
                }
            } else if (!strcmp(hnet_key, "key")) {
                filename = ogs_yaml_iter_value(&hnet_iter);
            } else
                ogs_warn("unknown key `%s`", hnet_key);
        }

        if (id >= OGS_HOME_NETWORK_PKI_VALUE_MIN &&
            id <= OGS_HOME_NETWORK_PKI_VALUE_MAX &&
            filename) {
            if (scheme == OGS_PROTECTION_SCHEME_PROFILE_A) {
                rv = ogs_pem_decode_curve25519_key(
                        filename, self.hnet[id].key);
                if (rv == OGS_OK) {
                    self.hnet[id].avail = true;
                    self.hnet[id].scheme = scheme;
                } else {
                    ogs_error("ogs_pem_decode_curve25519_key"
                            "[%s] failed", filename);
                }
            } else if (scheme == OGS_PROTECTION_SCHEME_PROFILE_B) {
                rv = ogs_pem_decode_secp256r1_key(
                        filename, self.hnet[id].key);
                if (rv == OGS_OK) {
                    self.hnet[id].avail = true;
                    self.hnet[id].scheme = scheme;
                } else {
                    ogs_error("ogs_pem_decode_secp256r1_key[%s]"
                            " failed", filename);
                }
            } else
                ogs_error("Invalid scheme [%d]", scheme);
        } else
            ogs_error("Invalid home network configuration "
                    "[id:%d, filename:%s]", id, filename);
    } while (ogs_yaml_iter_type(&hnet_array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

/*
 * TS 29.122 V19.8.0 clause 5.2.2.1: “For T8 APIs, support of HTTP/1.1 (IETF RFC 9112 [16], IETF RFC 9110 [17], IETF RFC 9111 [20]) over TLS is mandatory and support of HTTP/2 (IETF RFC 9113 [22]) over TLS is recommended.”
 */
static ogs_sbi_server_t *add_server(
        const char *interface, OpenAPI_uri_scheme_e scheme,
        ogs_sockaddr_t *addr, ogs_sockopt_t *option)
{
    if (interface && !strcmp(interface, OGS_SBI_INTERFACE_NAME_NORTHBOUND))
        return ogs_sbi_server_add_dual(interface, scheme, addr, option);

    return ogs_sbi_server_add(interface, scheme, addr, option);
}

int ogs_sbi_context_parse_server_config(
        ogs_yaml_iter_t *parent, const char *interface)
{
    int rv;
    ogs_sbi_server_t *server = NULL;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    ogs_list_t list, list6;
    ogs_socknode_t *node = NULL, *node6 = NULL;

    ogs_assert(parent);

    ogs_yaml_iter_t server_iter, server_array;
    ogs_yaml_iter_recurse(parent, &server_array);
    do {
        int i, family = AF_UNSPEC;
        int num = 0;
        const char *hostname[OGS_MAX_NUM_OF_HOSTNAME];
        int num_of_advertise = 0;
        const char *advertise[OGS_MAX_NUM_OF_HOSTNAME];

        uint16_t port = 0;
        const char *dev = NULL;
        ogs_sockaddr_t *addr = NULL;

        const char *private_key = NULL, *cert = NULL, *sslkeylog = NULL;

        bool verify_client = false;
        const char *verify_client_cacert = NULL;

        ogs_sockopt_t option;
        bool is_option = false;

        if (ogs_yaml_iter_type(&server_array) == YAML_MAPPING_NODE) {
            memcpy(&server_iter, &server_array, sizeof(ogs_yaml_iter_t));
        } else if (ogs_yaml_iter_type(&server_array) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(&server_array))
                break;
            ogs_yaml_iter_recurse(&server_array, &server_iter);
        } else if (ogs_yaml_iter_type(&server_array) == YAML_SCALAR_NODE) {
            break;
        } else
            ogs_assert_if_reached();

        while (ogs_yaml_iter_next(&server_iter)) {
            const char *server_key = ogs_yaml_iter_key(&server_iter);
            ogs_assert(server_key);
            if (!strcmp(server_key, OGS_SBI_INTERFACE_NAME_N32F)) {
                rv = ogs_sbi_context_parse_server_config(
                        &server_iter, server_key);
                if (rv != OGS_OK) {
                    ogs_error("ogs_sbi_context_parse_server_config() "
                            "failed[key:%s]", server_key);
                    return rv;
                }
            } else if (!strcmp(server_key, "family")) {
                const char *v = ogs_yaml_iter_value(&server_iter);
                if (v) family = atoi(v);
                if (family != AF_UNSPEC && family != AF_INET &&
                    family != AF_INET6) {
                    ogs_warn("Ignore family(%d) : AF_UNSPEC(%d), "
                        "AF_INET(%d), AF_INET6(%d) ",
                        family, AF_UNSPEC, AF_INET, AF_INET6);
                    family = AF_UNSPEC;
                }
            } else if (!strcmp(server_key, "address")) {
                ogs_yaml_iter_t hostname_iter;
                ogs_yaml_iter_recurse(&server_iter, &hostname_iter);
                ogs_assert(ogs_yaml_iter_type(
                            &hostname_iter) != YAML_MAPPING_NODE);

                do {
                    if (ogs_yaml_iter_type(
                                &hostname_iter) == YAML_SEQUENCE_NODE) {
                        if (!ogs_yaml_iter_next(&hostname_iter))
                            break;
                    }

                    ogs_assert(num < OGS_MAX_NUM_OF_HOSTNAME);
                    hostname[num++] = ogs_yaml_iter_value(&hostname_iter);
                } while (ogs_yaml_iter_type(
                            &hostname_iter) == YAML_SEQUENCE_NODE);
            } else if (!strcmp(server_key, "advertise")) {
                ogs_yaml_iter_t advertise_iter;
                ogs_yaml_iter_recurse(&server_iter, &advertise_iter);
                ogs_assert(ogs_yaml_iter_type(
                            &advertise_iter) != YAML_MAPPING_NODE);

                do {
                    if (ogs_yaml_iter_type(
                                &advertise_iter) == YAML_SEQUENCE_NODE) {
                        if (!ogs_yaml_iter_next(&advertise_iter))
                            break;
                    }

                    ogs_assert(num_of_advertise < OGS_MAX_NUM_OF_HOSTNAME);
                    advertise[num_of_advertise++] =
                        ogs_yaml_iter_value(&advertise_iter);
                } while (ogs_yaml_iter_type(
                            &advertise_iter) == YAML_SEQUENCE_NODE);
            } else if (!strcmp(server_key, "port")) {
                const char *v = ogs_yaml_iter_value(&server_iter);
                if (v)
                    port = atoi(v);
            } else if (!strcmp(server_key, "dev")) {
                dev = ogs_yaml_iter_value(&server_iter);
            } else if (!strcmp(server_key, "scheme")) {
                const char *v = ogs_yaml_iter_value(&server_iter);
                if (v) {
                    if (!ogs_strcasecmp(v, "https"))
                        scheme = OpenAPI_uri_scheme_https;
                    else if (!ogs_strcasecmp(v, "http"))
                        scheme = OpenAPI_uri_scheme_http;
                    else
                        ogs_warn("unknown scheme `%s`", v);
                }
            } else if (!strcmp(server_key, "private_key")) {
                private_key = ogs_yaml_iter_value(&server_iter);
            } else if (!strcmp(server_key, "cert")) {
                cert = ogs_yaml_iter_value(&server_iter);
            } else if (!strcmp(server_key, "sslkeylogfile")) {
                sslkeylog = ogs_yaml_iter_value(&server_iter);
            } else if (!strcmp(server_key, "verify_client")) {
                verify_client = ogs_yaml_iter_bool(&server_iter);
            } else if (!strcmp(server_key, "verify_client_cacert")) {
                verify_client_cacert = ogs_yaml_iter_value(&server_iter);
            } else if (!strcmp(server_key, "option")) {
                rv = ogs_app_parse_sockopt_config(&server_iter, &option);
                if (rv != OGS_OK) {
                    ogs_error("ogs_app_parse_sockopt_config() failed");
                    return rv;
                }
                is_option = true;
            }
        }

        if (scheme == OpenAPI_uri_scheme_NULL)
            scheme = ogs_sbi_self()->tls.server.scheme;

        if (!port) {
            if (scheme == OpenAPI_uri_scheme_https)
                port = OGS_SBI_HTTPS_PORT;
            else if (scheme == OpenAPI_uri_scheme_http)
                port = OGS_SBI_HTTP_PORT;
            else
                ogs_assert_if_reached();
        }

        addr = NULL;
        for (i = 0; i < num; i++) {
            rv = ogs_addaddrinfo(&addr, family, hostname[i], port, 0);
            ogs_assert(rv == OGS_OK);
        }

        ogs_list_init(&list);
        ogs_list_init(&list6);

        if (addr) {
            if (ogs_global_conf()->parameter.no_ipv4 == 0)
                ogs_socknode_add(&list, AF_INET, addr, NULL);
            if (ogs_global_conf()->parameter.no_ipv6 == 0)
                ogs_socknode_add(&list6, AF_INET6, addr, NULL);
            ogs_freeaddrinfo(addr);
        }

        if (dev) {
            rv = ogs_socknode_probe(
                ogs_global_conf()->parameter.no_ipv4 ?  NULL : &list,
                ogs_global_conf()->parameter.no_ipv6 ?  NULL : &list6,
                dev, port, NULL);
            ogs_assert(rv == OGS_OK);
        }

        addr = NULL;
        /* ----- Process advertise (Host+Port Parsing Logic) ----- */
        for (i = 0; i < num_of_advertise; i++) {
            uint16_t adv_port = port; /* Default to server's port */
            char *hostbuf = NULL;
            const char *colon_pos = strchr(advertise[i], ':');

            if (colon_pos) {
                /* If a colon exists, split host and port */
                size_t host_len = colon_pos - advertise[i];

                /* Allocate memory for the host part */
                hostbuf = (char *)ogs_malloc(host_len + 1);
                ogs_assert(hostbuf);

                /* Copy the host part into hostbuf */
                memcpy(hostbuf, advertise[i], host_len);
                hostbuf[host_len] = '\0';

                /* Parse the port part */
                adv_port = (uint16_t)atoi(colon_pos + 1);
            } else {
                /* If no colon, treat the entire string as the host */
                hostbuf = ogs_strdup(advertise[i]);
                ogs_assert(hostbuf);
            }

            /* Add the parsed address info */
            rv = ogs_addaddrinfo(&addr, family, hostbuf, adv_port, 0);
            ogs_assert(rv == OGS_OK);

            /* Free the allocated memory */
            ogs_free(hostbuf);
        }

        node = ogs_list_first(&list);
        if (node) {
            server = add_server(
                    interface, scheme, node->addr, is_option ? &option : NULL);
            ogs_assert(server);

            if (addr && ogs_global_conf()->parameter.no_ipv4 == 0)
                ogs_sbi_server_set_advertise(server, AF_INET, addr);

            if (verify_client == true)
                server->verify_client = true;

            if (verify_client_cacert) {
                if (server->verify_client_cacert)
                    ogs_free(server->verify_client_cacert);
                server->verify_client_cacert = ogs_strdup(verify_client_cacert);
                ogs_assert(server->verify_client_cacert);
            }

            if (server->verify_client == true &&
                !server->verify_client_cacert) {
                ogs_error("CLIENT verification enabled but no CA certificate");
                return OGS_ERROR;
            }

            if (private_key) {
                if (server->private_key)
                    ogs_free(server->private_key);
                server->private_key = ogs_strdup(private_key);
                ogs_assert(server->private_key);
            }
            if (cert) {
                if (server->cert)
                    ogs_free(server->cert);
                server->cert = ogs_strdup(cert);
                ogs_assert(server->cert);
            }
            if (sslkeylog) {
                if (server->sslkeylog)
                    ogs_free(server->sslkeylog);
                server->sslkeylog = ogs_strdup(sslkeylog);
                ogs_assert(server->sslkeylog);
            }

            if (scheme == OpenAPI_uri_scheme_https) {
                if (!server->private_key) {
                    ogs_error("HTTPS scheme enabled but no server key");
                    return OGS_ERROR;
                }
                if (!server->cert) {
                    ogs_error("HTTPS scheme enabled but no server certificate");
                    return OGS_ERROR;
                }
            }
        }
        node6 = ogs_list_first(&list6);
        if (node6) {
            server = add_server(
                    interface, scheme, node6->addr, is_option ? &option : NULL);
            ogs_assert(server);

            if (addr && ogs_global_conf()->parameter.no_ipv6 == 0)
                ogs_sbi_server_set_advertise(server, AF_INET6, addr);

            if (verify_client == true)
                server->verify_client = true;

            if (verify_client_cacert) {
                if (server->verify_client_cacert)
                    ogs_free(server->verify_client_cacert);
                server->verify_client_cacert = ogs_strdup(verify_client_cacert);
                ogs_assert(server->verify_client_cacert);
            }

            if (server->verify_client == true &&
                !server->verify_client_cacert) {
                ogs_error("CLIENT verification enabled but no CA certificate");
                return OGS_ERROR;
            }

            if (private_key) {
                if (server->private_key)
                    ogs_free(server->private_key);
                server->private_key = ogs_strdup(private_key);
                ogs_assert(server->private_key);
            }
            if (cert) {
                if (server->cert)
                    ogs_free(server->cert);
                server->cert = ogs_strdup(cert);
                ogs_assert(server->cert);
            }
            if (sslkeylog) {
                if (server->sslkeylog)
                    ogs_free(server->sslkeylog);
                server->sslkeylog = ogs_strdup(sslkeylog);
                ogs_assert(server->sslkeylog);
            }

            if (scheme == OpenAPI_uri_scheme_https) {
                if (!server->private_key) {
                    ogs_error("HTTPS scheme enabled but no server key");
                    return OGS_ERROR;
                }
                if (!server->cert) {
                    ogs_error("HTTPS scheme enabled but no server certificate");
                    return OGS_ERROR;
                }
            }
        }

        if (addr)
            ogs_freeaddrinfo(addr);

        ogs_socknode_remove_all(&list);
        ogs_socknode_remove_all(&list6);

    } while (ogs_yaml_iter_type(&server_array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

ogs_sbi_client_t *ogs_sbi_context_parse_client_config(ogs_yaml_iter_t *iter)
{
    ogs_sbi_client_t *client = NULL;
    const char *uri = NULL;

    int num_of_resolve = 0;
    const char *resolve[OGS_MAX_NUM_OF_HOSTNAME];

    bool insecure_skip_verify = false;
    const char *cacert = NULL;

    const char *client_private_key = NULL;
    const char *client_cert = NULL;
    const char *client_sslkeylog = NULL;
    const char *local_if = NULL;

    bool rc;

    OpenAPI_uri_scheme_e scheme =
        OpenAPI_uri_scheme_NULL;

    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL;
    ogs_sockaddr_t *addr6 = NULL;

    ogs_assert(iter);

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_assert(key);
        if (!strcmp(key, "uri")) {
            uri = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "resolve")) {
            ogs_yaml_iter_t resolve_iter;
            ogs_yaml_iter_recurse(iter, &resolve_iter);
            ogs_assert(ogs_yaml_iter_type(&resolve_iter) != YAML_MAPPING_NODE);

            do {
                if (ogs_yaml_iter_type(&resolve_iter) == YAML_SEQUENCE_NODE) {
                    if (!ogs_yaml_iter_next(&resolve_iter))
                        break;
                }

                ogs_assert(num_of_resolve < OGS_MAX_NUM_OF_HOSTNAME);
                resolve[num_of_resolve++] = ogs_yaml_iter_value(&resolve_iter);
            } while (ogs_yaml_iter_type(&resolve_iter) == YAML_SEQUENCE_NODE);

        } else if (!strcmp(key, "insecure_skip_verify")) {
            insecure_skip_verify = ogs_yaml_iter_bool(iter);
        } else if (!strcmp(key, "cacert")) {
            cacert = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "client_private_key")) {
            client_private_key = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "client_cert")) {
            client_cert = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "client_sslkeylogfile")) {
            client_sslkeylog = ogs_yaml_iter_value(iter);
        } else if (!strcmp(key, "interface")) {
            local_if = ogs_yaml_iter_value(iter);
        }
    }

    if (!uri) {
        ogs_error("URI[%s] is required", uri ? uri : "NULL");
        return NULL;
    }

    rc = ogs_sbi_getaddr_from_uri(
            &scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri);
    if (rc == false) {
        if (!scheme)
            ogs_error("Invalid Scheme in URI[%s]", uri);
        else
            ogs_error("Invalid URI[%s]", uri);

        return NULL;
    }

    switch (scheme) {
    case OpenAPI_uri_scheme_https:
        if (!fqdn) {
            ogs_error("HTTPS(TLS) must be set to FQDN [uri:%s]", uri);

            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);

            return NULL;
        }
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, NULL, NULL);
        ogs_assert(client);
        break;
    case OpenAPI_uri_scheme_http:
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        ogs_assert(client);
        break;
    default:
        ogs_fatal("Invalid Scheme[%d]", scheme);
        ogs_assert_if_reached();
    }

    if (num_of_resolve)
        client->resolve = ogs_sbi_client_resolve(
                scheme, fqdn, fqdn_port, resolve, num_of_resolve);

    if (insecure_skip_verify == true)
        client->insecure_skip_verify = true;

    if (cacert) {
        if (client->cacert)
            ogs_free(client->cacert);
        client->cacert = ogs_strdup(cacert);
        ogs_assert(client->cacert);
    }

    if (client_private_key) {
        if (client->private_key)
            ogs_free(client->private_key);
        client->private_key = ogs_strdup(client_private_key);
        ogs_assert(client->private_key);
    }

    if (client_cert) {
        if (client->cert)
            ogs_free(client->cert);
        client->cert = ogs_strdup(client_cert);
        ogs_assert(client->cert);
    }

    if (client_sslkeylog) {
        if (client->sslkeylog)
            ogs_free(client->sslkeylog);
        client->sslkeylog = ogs_strdup(client_sslkeylog);
        ogs_assert(client->sslkeylog);
    }

    if (local_if) {
        if (client->local_if)
            ogs_free(client->local_if);
        client->local_if = ogs_strdup(local_if);
        ogs_assert(client->local_if);
    }

    if ((!client_private_key && client_cert) ||
        (client_private_key && !client_cert)) {
        ogs_error("Either the private key or certificate is missing.");
        ogs_sbi_client_remove(client);
        return NULL;
    }

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    return client;
}

bool ogs_sbi_nf_service_is_available(const OpenAPI_service_name_e name)
{
    int i;

    ogs_assert(name);

    if (self.num_of_service_name == 0)
        /* If no service name is configured, all services are available */
        return true;

    for (i = 0; i < self.num_of_service_name; i++)
        /* Only services in the configuration are available */
        if (self.service_name[i] == name)
            return true;

    return false;
}

OpenAPI_collocated_nf_type_e ogs_collocated_nf_type_from_nf_type(OpenAPI_nf_type_e nf_type)
{
    switch (nf_type) {
    case OpenAPI_nf_type_MB_SMF:
        return OpenAPI_collocated_nf_type_MB_SMF;
    case OpenAPI_nf_type_MB_UPF:
        return OpenAPI_collocated_nf_type_MB_UPF;
    case OpenAPI_nf_type_SMF:
        return OpenAPI_collocated_nf_type_SMF;
    case OpenAPI_nf_type_UPF:
        return OpenAPI_collocated_nf_type_UPF;
    default:
        break;
    }
    return OpenAPI_collocated_nf_type_NULL;
}

OpenAPI_nf_type_e ogs_nf_type_from_collocated_nf_type(OpenAPI_collocated_nf_type_e nf_type)
{
    switch (nf_type) {
    case OpenAPI_collocated_nf_type_MB_SMF:
        return OpenAPI_nf_type_MB_SMF;
    case OpenAPI_collocated_nf_type_MB_UPF:
        return OpenAPI_nf_type_MB_UPF;
    case OpenAPI_collocated_nf_type_SMF:
        return OpenAPI_nf_type_SMF;
    case OpenAPI_collocated_nf_type_UPF:
        return OpenAPI_nf_type_UPF;
    default:
        break;
    }
    return OpenAPI_nf_type_NULL;
}

ogs_collocated_nf_instance_t *ogs_collocated_nf_instance_create(
        const char *nf_instance_id, OpenAPI_collocated_nf_type_e nf_type)
{
    ogs_collocated_nf_instance_t *collocated_nf_instance = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(nf_type);

    if (!nf_instance_id) {
        ogs_uuid_get(&uuid);
        ogs_uuid_format(id, &uuid);
        nf_instance_id = id;
    }

    collocated_nf_instance = ogs_calloc(1, sizeof(*collocated_nf_instance));
    ogs_assert(collocated_nf_instance);
    collocated_nf_instance->nf_instance_id = ogs_strdup(nf_instance_id);
    ogs_assert(collocated_nf_instance->nf_instance_id);
    collocated_nf_instance->nf_type = nf_type;

    return collocated_nf_instance;
}

void ogs_collocated_nf_instance_free(
        ogs_collocated_nf_instance_t *collocated_nf_instance)
{
    if (!collocated_nf_instance)
        return;

    if (collocated_nf_instance->nf_instance_id)
        ogs_free(collocated_nf_instance->nf_instance_id);
    ogs_free(collocated_nf_instance);
}

ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_add(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_pool_alloc(&nf_instance_pool, &nf_instance);
    if (!nf_instance) {
        ogs_error("OVERFLOW nf_instance_pool [pool:%llu]",
                (unsigned long long)ogs_app()->pool.nf);
        return NULL;
    }
    memset(nf_instance, 0, sizeof(ogs_sbi_nf_instance_t));

    nf_instance->time.heartbeat_interval =
            ogs_local_conf()->time.nf_instance.heartbeat_interval;

    nf_instance->priority = OGS_SBI_DEFAULT_PRIORITY;
    nf_instance->capacity = OGS_SBI_DEFAULT_CAPACITY;
    nf_instance->load = OGS_SBI_DEFAULT_LOAD;

    ogs_list_add(&ogs_sbi_self()->nf_instance_list, nf_instance);

    ogs_debug("[%s] NFInstance added with Ref [%s]",
            nf_instance->nf_type ?
                OpenAPI_nf_type_ToString(nf_instance->nf_type) : "NULL",
            nf_instance->id);

    return nf_instance;
}

/*
 * An NRF instance through which `registrant`, a second NF instance of this
 * process, is registered. It has no client of its own: the requests go the
 * way of ogs_sbi_self()->nrf_instance (the NRF or the SCP).
 */
ogs_sbi_nf_instance_t *ogs_sbi_nrf_instance_add_for(
        ogs_sbi_nf_instance_t *registrant)
{
    ogs_sbi_nf_instance_t *nrf_instance = NULL;

    ogs_assert(registrant);

    nrf_instance = ogs_sbi_nf_instance_add();
    if (!nrf_instance)
        return NULL;

    ogs_sbi_nf_instance_set_type(nrf_instance, OpenAPI_nf_type_NRF);
    nrf_instance->registrant = registrant;

    return nrf_instance;
}

/* The NRF instance through which `registrant` is registered, or NULL when it has none (see ogs_sbi_nrf_instance_add_for()) */
ogs_sbi_nf_instance_t *ogs_sbi_nrf_instance_find_for(
        ogs_sbi_nf_instance_t *registrant)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(registrant);

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (nf_instance->registrant == registrant &&
                NF_INSTANCE_TYPE_IS_NRF(nf_instance))
            return nf_instance;
    }

    return NULL;
}

/* The NF instance that a registration through this NRF instance is for */
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_registrant(
        ogs_sbi_nf_instance_t *nrf_instance)
{
    if (nrf_instance && nrf_instance->registrant)
        return nrf_instance->registrant;

    return ogs_sbi_self()->nf_instance;
}

void ogs_sbi_nf_instance_set_id(ogs_sbi_nf_instance_t *nf_instance, char *id)
{
    ogs_assert(nf_instance);
    ogs_assert(id);

    nf_instance->id = ogs_strdup(id);
    ogs_assert(nf_instance->id);
}

void ogs_sbi_nf_instance_set_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e nf_type)
{
    ogs_assert(nf_instance);
    ogs_assert(nf_type);

    nf_instance->nf_type = nf_type;
}

void ogs_sbi_nf_instance_set_status(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_status_e nf_status)
{
    ogs_assert(nf_instance);
    ogs_assert(nf_status);

    nf_instance->nf_status = nf_status;
}

void ogs_sbi_nf_instance_add_allowed_nf_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e allowed_nf_type)
{
    ogs_assert(nf_instance);
    ogs_assert(allowed_nf_type);

    if (nf_instance->num_of_allowed_nf_type < OGS_SBI_MAX_NUM_OF_NF_TYPE) {
        nf_instance->allowed_nf_type[nf_instance->num_of_allowed_nf_type] =
            allowed_nf_type;
        nf_instance->num_of_allowed_nf_type++;
    }
}

void ogs_sbi_nf_instance_add_collocated_nf_type(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_collocated_nf_type_e collocated_nf_type)
{
    ogs_assert(nf_instance);
    ogs_assert(collocated_nf_type);

    ogs_list_add(&nf_instance->collocated_nf_list,
            ogs_collocated_nf_instance_create(NULL, collocated_nf_type));
}

bool ogs_sbi_nf_instance_is_allowed_nf_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e allowed_nf_type)
{
    int i;

    ogs_assert(nf_instance);
    ogs_assert(allowed_nf_type);

    if (!nf_instance->num_of_allowed_nf_type) {
        return true;
    }

    for (i = 0; i < nf_instance->num_of_allowed_nf_type; i++) {
        if (nf_instance->allowed_nf_type[i] == allowed_nf_type)
            return true;
    }

    ogs_error("Not allowed nf-type[%s] in nf-instance[%s]",
            OpenAPI_nf_type_ToString(allowed_nf_type),
            OpenAPI_nf_type_ToString(nf_instance->nf_type));
    return false;
}

bool ogs_sbi_nf_instance_is_collocated_nf_type(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_collocated_nf_type_e collocated_nf_type)
{
    ogs_assert(nf_instance);

    if (!collocated_nf_type) return false;

    ogs_collocated_nf_instance_t *node;
    ogs_list_for_each(&nf_instance->collocated_nf_list, node) {
	if (node->nf_type == collocated_nf_type) return true;
    }
    return false;
}

static void clear_default_notification_subscriptions(ogs_sbi_default_notification_subscription_t *list, int *num)
{
    int i;

    for (i = 0; i < *num; i++) {
        if (list[i].callback_uri)
            ogs_free(list[i].callback_uri);
        if (list[i].json)
            ogs_free(list[i].json);
        memset(&list[i], 0, sizeof(list[i]));
    }
    *num = 0;
}

/* A subscription with the same notification type, N1 message class and callback URI is the same one: it is kept once */
static bool add_default_notification_subscription(
        ogs_sbi_default_notification_subscription_t *list, int *num,
        OpenAPI_notification_type_e notification_type, const char *callback_uri,
        OpenAPI_n1_message_class_e n1_message_class, const char *json)
{
    int i;

    ogs_assert(callback_uri);

    for (i = 0; i < *num; i++) {
        if (list[i].notification_type == notification_type && list[i].n1_message_class == n1_message_class &&
                list[i].callback_uri && strcmp(list[i].callback_uri, callback_uri) == 0) {
            if (json) {
                if (list[i].json)
                    ogs_free(list[i].json);
                list[i].json = ogs_strdup(json);
            }
            return true;
        }
    }
    if (*num >= OGS_SBI_MAX_NUM_OF_DEFAULT_NOTIFICATION_SUBSCRIPTION) {
        ogs_error("Overflow: defaultNotificationSubscriptions exceeds %d", OGS_SBI_MAX_NUM_OF_DEFAULT_NOTIFICATION_SUBSCRIPTION);
        return false;
    }
    i = (*num)++;
    list[i].notification_type = notification_type;
    list[i].n1_message_class = n1_message_class;
    list[i].callback_uri = ogs_strdup(callback_uri);
    list[i].json = json ? ogs_strdup(json) : NULL;
    return true;
}

void ogs_sbi_nf_instance_clear(ogs_sbi_nf_instance_t *nf_instance)
{
    int i;
    ogs_collocated_nf_instance_t *node = NULL, *next = NULL;

    ogs_assert(nf_instance);

    if (nf_instance->fqdn)
        ogs_free(nf_instance->fqdn);
    nf_instance->fqdn = NULL;

    if (nf_instance->locality)
        ogs_free(nf_instance->locality);
    nf_instance->locality = NULL;

    if (nf_instance->recovery_time)
        ogs_free(nf_instance->recovery_time);
    nf_instance->recovery_time = NULL;

    for (i = 0; i < nf_instance->num_of_ipv4; i++) {
        if (nf_instance->ipv4[i])
            ogs_freeaddrinfo(nf_instance->ipv4[i]);
    }
    nf_instance->num_of_ipv4 = 0;

    for (i = 0; i < nf_instance->num_of_ipv6; i++) {
        if (nf_instance->ipv6[i])
            ogs_freeaddrinfo(nf_instance->ipv6[i]);
    }
    nf_instance->num_of_ipv6 = 0;

    ogs_list_for_each_safe(&nf_instance->collocated_nf_list, next, node) {
        ogs_list_remove(&nf_instance->collocated_nf_list, node);
        ogs_collocated_nf_instance_free(node);
    }

    nf_instance->num_of_allowed_nf_type = 0;

    nf_instance->num_of_s_nssai = 0;
    nf_instance->num_of_allowed_nssai = 0;

    nf_instance->num_of_per_plmn_snssai = 0;
    nf_instance->num_of_allowed_plmn = 0;
    for (i = 0; i < nf_instance->num_of_allowed_nf_domain; i++) {
        if (nf_instance->allowed_nf_domain[i])
            ogs_free(nf_instance->allowed_nf_domain[i]);
        nf_instance->allowed_nf_domain[i] = NULL;
    }
    nf_instance->num_of_allowed_nf_domain = 0;
    if (nf_instance->shutdown_time)
        ogs_free(nf_instance->shutdown_time);
    nf_instance->shutdown_time = NULL;
    if (nf_instance->supported_vendor_specific_features)
        cJSON_Delete(nf_instance->supported_vendor_specific_features);
    nf_instance->supported_vendor_specific_features = NULL;

    clear_default_notification_subscriptions(
            nf_instance->default_notification_subscription, &nf_instance->num_of_default_notification_subscription);
}

bool ogs_sbi_nf_instance_add_default_notification_subscription_json(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_notification_type_e notification_type,
        const char *callback_uri, OpenAPI_n1_message_class_e n1_message_class, const char *json)
{
    ogs_assert(nf_instance);

    return add_default_notification_subscription(
            nf_instance->default_notification_subscription, &nf_instance->num_of_default_notification_subscription,
            notification_type, callback_uri, n1_message_class, json);
}

bool ogs_sbi_nf_instance_add_default_notification_subscription(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_notification_type_e notification_type,
        const char *callback_uri, OpenAPI_n1_message_class_e n1_message_class)
{
    return ogs_sbi_nf_instance_add_default_notification_subscription_json(
            nf_instance, notification_type, callback_uri, n1_message_class, NULL);
}

bool ogs_sbi_nf_service_add_default_notification_subscription_json(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_notification_type_e notification_type,
        const char *callback_uri, OpenAPI_n1_message_class_e n1_message_class, const char *json)
{
    ogs_assert(nf_service);

    return add_default_notification_subscription(
            nf_service->default_notification_subscription, &nf_service->num_of_default_notification_subscription,
            notification_type, callback_uri, n1_message_class, json);
}

/* the callback URIs of \p list for the notification type and the N1 message class: how many, and the one at \p index (-1: none) */
static int count_default_notification_uris(
        const ogs_sbi_default_notification_subscription_t *list, int num,
        OpenAPI_notification_type_e notification_type, OpenAPI_n1_message_class_e n1_message_class,
        int index, const char **uri)
{
    int i, n = 0;

    for (i = 0; i < num; i++) {
        if (list[i].notification_type != notification_type || list[i].n1_message_class != n1_message_class)
            continue;
        if (n == index && uri)
            *uri = list[i].callback_uri;
        n++;
    }
    return n;
}

const char *ogs_sbi_nf_instance_default_notification_uri(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_notification_type_e notification_type,
        OpenAPI_n1_message_class_e n1_message_class)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    const char *uri = NULL;
    int n = 0, index;

    if (!nf_instance)
        return NULL;

    /*
     * Why: the endpoints of the NF services of the NF are used for the notification type when they have some, those of the NF
     * profile otherwise, and the subscriptions of one notification type are alternative endpoints, of which one is selected.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 10).
     */
    ogs_list_for_each(&nf_instance->nf_service_list, nf_service)
        n += count_default_notification_uris(nf_service->default_notification_subscription,
                nf_service->num_of_default_notification_subscription, notification_type, n1_message_class, -1, NULL);
    if (n) {
        index = ogs_random32() % n;
        ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
            int here = count_default_notification_uris(nf_service->default_notification_subscription,
                    nf_service->num_of_default_notification_subscription, notification_type, n1_message_class, -1, NULL);

            if (index < here) {
                count_default_notification_uris(nf_service->default_notification_subscription,
                        nf_service->num_of_default_notification_subscription, notification_type, n1_message_class, index, &uri);
                return uri;
            }
            index -= here;
        }
        return NULL;
    }

    n = count_default_notification_uris(nf_instance->default_notification_subscription,
            nf_instance->num_of_default_notification_subscription, notification_type, n1_message_class, -1, NULL);
    if (!n)
        return NULL;
    count_default_notification_uris(nf_instance->default_notification_subscription,
            nf_instance->num_of_default_notification_subscription, notification_type, n1_message_class,
            ogs_random32() % n, &uri);
    return uri;
}

void ogs_sbi_nf_instance_remove(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_assert(nf_instance);

    ogs_debug("[%s] NFInstance removed [%s]",
            nf_instance->nf_type ?
                OpenAPI_nf_type_ToString(nf_instance->nf_type) : "NULL",
            nf_instance->id);

    ogs_list_remove(&ogs_sbi_self()->nf_instance_list, nf_instance);

    ogs_sbi_nf_info_remove_all(&nf_instance->nf_info_list);

    ogs_sbi_nf_service_remove_all(nf_instance);

    ogs_sbi_nf_instance_clear(nf_instance);

    if (nf_instance->id) {
        ogs_sbi_subscription_data_remove_all_by_nf_instance_id(nf_instance->id);
        ogs_free(nf_instance->id);
    }

    if (nf_instance->hnrf_uri)
        ogs_free(nf_instance->hnrf_uri);

    if (nf_instance->client)
        ogs_sbi_client_remove(nf_instance->client);

    ogs_pool_free(&nf_instance_pool, nf_instance);
}

void ogs_sbi_nf_instance_remove_all(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL, *next_nf_instance = NULL;

    ogs_list_for_each_safe(
            &ogs_sbi_self()->nf_instance_list, next_nf_instance, nf_instance)
        ogs_sbi_nf_instance_remove(nf_instance);
}

ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_find(char *id)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    /*
     * This is related to Issue #3093.
     *
     * We want to be able to use 'ogs_sbi_nf_instance_id_find(char *id)'
     * even if the 'id' is NULL as in the use case below.
     *
     * ogs_sbi_nf_instance_find(
     *    sess->sbi.service_name_array[service_name].nf_instance_id));
     *
     * To do so, we changed the 'assert(id)' to 'if (!id) return NULL',
     * as shown below.
     */
    if (!id) return NULL;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (nf_instance->id && strcmp(nf_instance->id, id) == 0)
            break;
    }

    return nf_instance;
}

/*
 * The priority and the weight an NF instance has for a query: those of the NF service the query is for when it is for one and the
 * service registered them, which have precedence, else those of the NF profile.
 */
static void nf_selection_values(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option,
        int *priority, int *weight)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    *priority = nf_instance->priority;
    *weight = nf_instance->capacity;

    if (!discovery_option || discovery_option->num_of_service_names != 1)
        return;

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->name != discovery_option->service_names[0])
            continue;
        if (nf_service->is_priority)
            *priority = nf_service->priority;
        if (nf_service->is_capacity)
            *weight = nf_service->capacity;
        break;
    }
    if (*weight < 0)
        *weight = 0;
}

/*
 * Why: the NF instances that match are not all taken in the order of the list: the lowest priority value is chosen, and among those with
 * it a weighted random choice, as the servers of a DNS SRV record are chosen.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
 */
/*
 * TS 29.510 V19.8.0 table 6.1.6.3.7-1: “An NF instance cannot be discovered by other NFs if the NF status is set to "SUSPENDED" or "UNDISCOVERABLE".”
 * [Implementation-defined] Jaime (UPV): one that is known from before is not selected either, unless it is the target, as it can have resources to
 * update or release.
 */
static bool is_selectable(ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e target_nf_type, OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    if (ogs_sbi_discovery_param_is_matched(
                nf_instance, target_nf_type, requester_nf_type,
                discovery_option) == false)
        return false;

    if (discovery_option && discovery_option->target_nf_instance_id)
        return true;
    return ogs_sbi_nf_instance_is_discoverable(nf_instance);
}

/* One of the services that are looked for is, or any if there are none, at a server that is overloaded */
static bool is_overloaded(const ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    int i, num = discovery_option ? discovery_option->num_of_service_names : 0;

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (!nf_service->client ||
            !ogs_sbi_client_is_overloaded(nf_service->client))
            continue;
        for (i = 0; i < num; i++)
            if (discovery_option->service_names[i] == nf_service->name)
                break;
        if (!num || i < num)
            return true;
    }
    return false;
}

/* [skip_overloaded]: the NF instances at a server that is overloaded are left out */
static bool is_candidate(ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e target_nf_type, OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option, bool skip_overloaded)
{
    if (is_selectable(nf_instance, target_nf_type, requester_nf_type,
                discovery_option) == false)
        return false;

    return !(skip_overloaded && is_overloaded(nf_instance, discovery_option));
}

/* The NF instance is one of those that are not to be selected */
static bool is_excluded(const ogs_sbi_nf_instance_t *nf_instance,
        const char *const *excluded, int num_of_excluded)
{
    int i;

    for (i = 0; i < num_of_excluded; i++)
        if (nf_instance->id && excluded[i] && !strcmp(nf_instance->id, excluded[i]))
            return true;
    return false;
}

/*
 * TS 29.500 V19.7.1 clause 5.2.8: “A client should always prefer to retry requests to an alternative server if the initial server is overloaded.”
 * So the NF instances at a server that is overloaded are not selected, unless there is no other one.
 */
/* [excluded]: the IDs of NF instances that are not selected; [strict]: the NF instances at a server that is overloaded are never selected */
static ogs_sbi_nf_instance_t *nf_instance_select(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option,
        uint32_t random, const char *const *excluded, int num_of_excluded, bool strict)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL, *first_zero = NULL;
    int priority, weight, best = 0;
    uint64_t total = 0, running = 0, point;
    bool any = false, skip_overloaded = strict;

    ogs_assert(target_nf_type);
    ogs_assert(requester_nf_type);

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (is_excluded(nf_instance, excluded, num_of_excluded))
            continue;
        if (is_candidate(nf_instance, target_nf_type, requester_nf_type,
                    discovery_option, true)) {
            skip_overloaded = true;
            break;
        }
    }

    /* the lowest priority value (the highest priority) */
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (is_excluded(nf_instance, excluded, num_of_excluded) ||
                is_candidate(nf_instance, target_nf_type, requester_nf_type,
                    discovery_option, skip_overloaded) == false)
            continue;

        nf_selection_values(nf_instance, discovery_option, &priority, &weight);
        if (!any || priority < best)
            best = priority;
        any = true;
    }
    if (!any)
        return NULL;

    /* the sum of the weights with it, and the first one that has none */
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (is_excluded(nf_instance, excluded, num_of_excluded) ||
                is_candidate(nf_instance, target_nf_type, requester_nf_type,
                    discovery_option, skip_overloaded) == false)
            continue;

        nf_selection_values(nf_instance, discovery_option, &priority, &weight);
        if (priority != best)
            continue;
        total += weight;
        if (weight == 0 && !first_zero)
            first_zero = nf_instance;
    }

    /* a point from 0 to the sum: the one that has no weight is for 0 only, the others by the running sum of their weights */
    point = random % (total + 1);
    if (point == 0 && first_zero)
        return first_zero;
    if (total == 0)
        return first_zero;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (is_excluded(nf_instance, excluded, num_of_excluded) ||
                is_candidate(nf_instance, target_nf_type, requester_nf_type,
                    discovery_option, skip_overloaded) == false)
            continue;

        nf_selection_values(nf_instance, discovery_option, &priority, &weight);
        if (priority != best || weight == 0)
            continue;
        running += weight;
        if (running >= point)
            return nf_instance;
    }

    return first_zero;
}

ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_select(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option,
        uint32_t random)
{
    return nf_instance_select(target_nf_type, requester_nf_type,
            discovery_option, random, NULL, 0, false);
}

/*
 * The NF instance for the request that the ones that have it taken were too busy for: chosen as the first one is, by priority and then by
 * weight, among those that were not asked and are not at a server that is overloaded.
 * TS 29.510 V19.8.0 Table 6.1.6.2.2-1: “The priority and capacity attributes shall be used for NF selection in the same way that priority and weight are used for server selection as defined in IETF RFC 2782 [23].”
 */
ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_select_another(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option,
        uint32_t random, const char *const *asked, int num_of_asked)
{
    return nf_instance_select(target_nf_type, requester_nf_type,
            discovery_option, random, asked, num_of_asked, true);
}

ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_find_by_discovery_param(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    return ogs_sbi_nf_instance_select(
            target_nf_type, requester_nf_type, discovery_option,
            ogs_random32());
}

ogs_sbi_nf_instance_t *ogs_sbi_nf_instance_find_by_service(
        OpenAPI_service_name_e service_name,
        OpenAPI_nf_type_e requester_nf_type)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;

    ogs_assert(requester_nf_type);
    ogs_assert(service_name);
    target_nf_type = ogs_sbi_service_name_to_nf_type(service_name);
    ogs_assert(target_nf_type);

    discovery_option = ogs_sbi_discovery_option_new();
    ogs_assert(discovery_option);
    ogs_sbi_discovery_option_add_service_names(discovery_option, service_name);

    nf_instance = ogs_sbi_nf_instance_find_by_discovery_param(
            target_nf_type, requester_nf_type, discovery_option);

    ogs_sbi_discovery_option_free(discovery_option);

    return nf_instance;
}


ogs_sbi_nf_service_t *ogs_sbi_nf_service_add(
        ogs_sbi_nf_instance_t *nf_instance,
        char *id,
        const OpenAPI_service_name_e name,
        OpenAPI_uri_scheme_e scheme)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_assert(nf_instance);
    ogs_assert(id);
    ogs_assert(name);

    ogs_pool_alloc(&nf_service_pool, &nf_service);
    if (!nf_service) {
        ogs_error("OVERFLOW nf_service_pool [pool:%llu]",
                (unsigned long long)ogs_app()->pool.nf_service);
        return NULL;
    }
    memset(nf_service, 0, sizeof(ogs_sbi_nf_service_t));

    nf_service->id = ogs_strdup(id);
    if (!nf_service->id) {
        ogs_error("ogs_strdup() failed for nf_service->id");
        ogs_pool_free(&nf_service_pool, nf_service);
        return NULL;
    }
    nf_service->name = name;
    if (!nf_service->name) {
        ogs_error("ogs_strdup() failed for nf_service->name");
        ogs_free(nf_service->id);
        ogs_pool_free(&nf_service_pool, nf_service);
        return NULL;
    }
    nf_service->scheme = scheme;
    ogs_assert(nf_service->scheme);

    nf_service->status = OpenAPI_nf_service_status_REGISTERED;

    nf_service->priority = OGS_SBI_DEFAULT_PRIORITY;
    nf_service->capacity = OGS_SBI_DEFAULT_CAPACITY;
    nf_service->load = OGS_SBI_DEFAULT_LOAD;

    nf_service->nf_instance = nf_instance;

    ogs_list_add(&nf_instance->nf_service_list, nf_service);

    return nf_service;
}

void ogs_sbi_nf_service_add_version(ogs_sbi_nf_service_t *nf_service,
        const char *in_uri, const char *full, const char *expiry)
{
    ogs_assert(nf_service);

    ogs_assert(in_uri);
    ogs_assert(full);

    if (nf_service->num_of_version < OGS_SBI_MAX_NUM_OF_SERVICE_VERSION) {
        nf_service->version[nf_service->num_of_version].in_uri =
            ogs_strdup(in_uri);
        ogs_assert(nf_service->version[nf_service->num_of_version].in_uri);
        nf_service->version[nf_service->num_of_version].full =
            ogs_strdup(full);
        ogs_assert(nf_service->version[nf_service->num_of_version].full);
        if (expiry) {
            nf_service->version[nf_service->num_of_version].expiry =
                ogs_strdup(expiry);
            ogs_assert(
                nf_service->version[nf_service->num_of_version].expiry);

        }
        nf_service->num_of_version++;
    }
}

void ogs_sbi_nf_service_add_allowed_nf_type(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_nf_type_e allowed_nf_type)
{
    ogs_assert(nf_service);
    ogs_assert(allowed_nf_type);

    if (nf_service->num_of_allowed_nf_type < OGS_SBI_MAX_NUM_OF_NF_TYPE) {
        nf_service->allowed_nf_type[nf_service->num_of_allowed_nf_type] =
            allowed_nf_type;
        nf_service->num_of_allowed_nf_type++;
    }
}

bool ogs_sbi_nf_service_is_allowed_nf_type(
        ogs_sbi_nf_service_t *nf_service, OpenAPI_nf_type_e allowed_nf_type)
{
    int i;

    ogs_assert(nf_service);
    ogs_assert(allowed_nf_type);

    if (!nf_service->num_of_allowed_nf_type) {
        return true;
    }

    for (i = 0; i < nf_service->num_of_allowed_nf_type; i++) {
        if (nf_service->allowed_nf_type[i] == allowed_nf_type)
            return true;
    }

    ogs_error("Not allowed nf-type[%s] in nf-service[%s]",
            OpenAPI_nf_type_ToString(allowed_nf_type),
            OpenAPI_service_name_ToString(nf_service->name));
    return false;
}

void ogs_sbi_nf_service_clear(ogs_sbi_nf_service_t *nf_service)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    int i;

    ogs_assert(nf_service);
    nf_instance = nf_service->nf_instance;
    ogs_assert(nf_instance);

    if (nf_service->fqdn)
        ogs_free(nf_service->fqdn);
    nf_service->fqdn = NULL;

    for (i = 0; i < nf_service->num_of_version; i++) {
        if (nf_service->version[i].in_uri)
            ogs_free(nf_service->version[i].in_uri);
        if (nf_service->version[i].full)
            ogs_free(nf_service->version[i].full);
        if (nf_service->version[i].expiry)
            ogs_free(nf_service->version[i].expiry);
    }
    nf_service->num_of_version = 0;

    for (i = 0; i < nf_service->num_of_addr; i++) {
        if (nf_service->addr[i].ipv4)
            ogs_freeaddrinfo(nf_service->addr[i].ipv4);
        if (nf_service->addr[i].ipv6)
            ogs_freeaddrinfo(nf_service->addr[i].ipv6);
    }
    nf_service->num_of_addr = 0;

    nf_service->num_of_allowed_nf_type = 0;

    nf_service->num_of_allowed_plmn = 0;
    for (i = 0; i < nf_service->num_of_allowed_nf_domain; i++) {
        if (nf_service->allowed_nf_domain[i])
            ogs_free(nf_service->allowed_nf_domain[i]);
        nf_service->allowed_nf_domain[i] = NULL;
    }
    nf_service->num_of_allowed_nf_domain = 0;
    nf_service->num_of_allowed_nssai = 0;
    nf_service->num_of_s_nssai = 0;
    if (nf_service->per_plmn_snssai)
        ogs_free(nf_service->per_plmn_snssai);
    nf_service->per_plmn_snssai = NULL;
    nf_service->num_of_per_plmn_snssai = 0;
    if (nf_service->shutdown_time)
        ogs_free(nf_service->shutdown_time);
    nf_service->shutdown_time = NULL;

    if (nf_service->supported_features)
    {
        ogs_free(nf_service->supported_features);
        nf_service->supported_features = NULL;
    }

    if (nf_service->allowed_operations_per_nf_type)
        cJSON_Delete(nf_service->allowed_operations_per_nf_type);
    nf_service->allowed_operations_per_nf_type = NULL;
    if (nf_service->allowed_operations_per_nf_instance)
        cJSON_Delete(nf_service->allowed_operations_per_nf_instance);
    nf_service->allowed_operations_per_nf_instance = NULL;
    nf_service->is_allowed_operations_per_nf_instance_overrides = false;
    nf_service->allowed_operations_per_nf_instance_overrides = false;
    if (nf_service->supported_vendor_specific_features)
        cJSON_Delete(nf_service->supported_vendor_specific_features);
    nf_service->supported_vendor_specific_features = NULL;

    clear_default_notification_subscriptions(
            nf_service->default_notification_subscription, &nf_service->num_of_default_notification_subscription);
}

void ogs_sbi_nf_service_remove(ogs_sbi_nf_service_t *nf_service)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(nf_service);
    nf_instance = nf_service->nf_instance;
    ogs_assert(nf_instance);

    ogs_list_remove(&nf_instance->nf_service_list, nf_service);

    ogs_assert(nf_service->id);
    ogs_free(nf_service->id);

    ogs_sbi_nf_service_clear(nf_service);

    if (nf_service->client)
        ogs_sbi_client_remove(nf_service->client);

    ogs_pool_free(&nf_service_pool, nf_service);
}

void ogs_sbi_nf_service_remove_all(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_service_t *nf_service = NULL, *next_nf_service = NULL;

    ogs_assert(nf_instance);

    ogs_list_for_each_safe(&nf_instance->nf_service_list,
            next_nf_service, nf_service)
        ogs_sbi_nf_service_remove(nf_service);
}

ogs_sbi_nf_service_t *ogs_sbi_nf_service_find_by_id(
        ogs_sbi_nf_instance_t *nf_instance, char *id)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_assert(nf_instance);
    ogs_assert(id);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        ogs_assert(nf_service->id);
        if (strcmp(nf_service->id, id) == 0)
            break;
    }

    return nf_service;
}

ogs_sbi_nf_service_t *ogs_sbi_nf_service_find_by_name(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_assert(nf_instance);
    ogs_assert(name);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->name == name)
            return nf_service;
    }

    return NULL;
}

ogs_sbi_nf_info_t *ogs_sbi_nf_info_add(
        ogs_list_t *list, OpenAPI_nf_type_e nf_type)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(list);
    ogs_assert(nf_type);

    ogs_pool_alloc(&nf_info_pool, &nf_info);
    if (!nf_info) {
        ogs_error("OVERFLOW nf_info_pool [pool:%llu]",
                (unsigned long long)(ogs_app()->pool.nf *
                    OGS_MAX_NUM_OF_NF_INFO));
        return NULL;
    }
    memset(nf_info, 0, sizeof(*nf_info));

    nf_info->nf_type = nf_type;

    ogs_list_add(list, nf_info);

    return nf_info;
}

static void amf_info_free(ogs_sbi_amf_info_t *amf_info)
{
    ogs_assert(amf_info);

    amf_info->num_of_guami = 0;
    amf_info->num_of_backup_info_amf_failure = 0;
    amf_info->num_of_backup_info_amf_removal = 0;
    amf_info->num_of_nr_tai = 0;
    amf_info->num_of_nr_tai_range = 0;
}

static void smf_info_free(ogs_sbi_smf_info_t *smf_info)
{
    int i, j;
    ogs_assert(smf_info);

    if (smf_info->pgw_fqdn)
        ogs_free(smf_info->pgw_fqdn);
    smf_info->pgw_fqdn = NULL;

    for (i = 0; i < smf_info->num_of_slice; i++) {
        for (j = 0; j < smf_info->slice[i].num_of_dnn; j++)
            ogs_free(smf_info->slice[i].dnn[j]);
        smf_info->slice[i].num_of_dnn = 0;
    }
    smf_info->num_of_slice = 0;
    smf_info->num_of_nr_tai = 0;
    smf_info->num_of_nr_tai_range = 0;
}

static void scp_info_free(ogs_sbi_scp_info_t *scp_info)
{
    int i;
    for (i = 0; i < scp_info->num_of_domain; i++) {
        if (scp_info->domain[i].name)
            ogs_free(scp_info->domain[i].name);
        if (scp_info->domain[i].fqdn)
            ogs_free(scp_info->domain[i].fqdn);
    }
    scp_info->num_of_domain = 0;
}

static void sepp_info_free(ogs_sbi_sepp_info_t *sepp_info)
{
}

void ogs_sbi_nf_info_remove(ogs_list_t *list, ogs_sbi_nf_info_t *nf_info)
{
    int i;

    ogs_assert(list);
    ogs_assert(nf_info);

    ogs_list_remove(list, nf_info);

    switch(nf_info->nf_type) {
    case OpenAPI_nf_type_AMF:
        amf_info_free(&nf_info->amf);
        break;
    case OpenAPI_nf_type_SMF:
        smf_info_free(&nf_info->smf);
        break;
    case OpenAPI_nf_type_MB_SMF:
        smf_info_free(&nf_info->mb_smf.served);
        nf_info->mb_smf.num_of_tmgi_range = 0;
        if (nf_info->mb_smf.key)
            ogs_free(nf_info->mb_smf.key);
        nf_info->mb_smf.key = NULL;
        for (i = 0; i < nf_info->mb_smf.num_of_mbs_session; i++) {
            ogs_free(nf_info->mb_smf.mbs_session[i].key);
            ogs_free(nf_info->mb_smf.mbs_session[i].json);
        }
        if (nf_info->mb_smf.mbs_session)
            ogs_free(nf_info->mb_smf.mbs_session);
        nf_info->mb_smf.mbs_session = NULL;
        nf_info->mb_smf.num_of_mbs_session = 0;
        break;
    case OpenAPI_nf_type_MB_UPF:
        smf_info_free(&nf_info->mb_upf.served);
        for (i = 0; i < nf_info->mb_upf.num_of_mb_smf_serving_area; i++)
            ogs_free(nf_info->mb_upf.mb_smf_serving_area[i]);
        nf_info->mb_upf.num_of_mb_smf_serving_area = 0;
        if (nf_info->mb_upf.supported_pfcp_features)
            ogs_free(nf_info->mb_upf.supported_pfcp_features);
        nf_info->mb_upf.supported_pfcp_features = NULL;
        break;
    case OpenAPI_nf_type_UPF:
        smf_info_free(&nf_info->upf.served);
        if (nf_info->upf.json)
            ogs_free(nf_info->upf.json);
        nf_info->upf.json = NULL;
        break;
    case OpenAPI_nf_type_NEF:
    case OpenAPI_nf_type_NWDAF:
    case OpenAPI_nf_type_DCCF:
    case OpenAPI_nf_type_MFAF:
        nf_info->tai_scope.num_of_nr_tai = 0;
        nf_info->tai_scope.num_of_nr_tai_range = 0;
        if (nf_info->tai_scope.nef_id)
            ogs_free(nf_info->tai_scope.nef_id);
        nf_info->tai_scope.nef_id = NULL;
        break;
    case OpenAPI_nf_type_SCP:
        scp_info_free(&nf_info->scp);
        break;
    case OpenAPI_nf_type_SEPP:
        sepp_info_free(&nf_info->sepp);
        break;
    default:
        ogs_fatal("Not implemented NF-type[%s]",
                OpenAPI_nf_type_ToString(nf_info->nf_type));
        ogs_assert_if_reached();
    }

    ogs_pool_free(&nf_info_pool, nf_info);
}

void ogs_sbi_nf_info_remove_all(ogs_list_t *list)
{
    ogs_sbi_nf_info_t *nf_info = NULL, *next_nf_info = NULL;

    ogs_assert(list);

    ogs_list_for_each_safe(list, next_nf_info, nf_info)
        ogs_sbi_nf_info_remove(list, nf_info);
}

ogs_sbi_nf_info_t *ogs_sbi_nf_info_find(
        ogs_list_t *list, OpenAPI_nf_type_e nf_type)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(list);
    ogs_assert(nf_type);

    ogs_list_for_each(list, nf_info) {
        if (nf_info->nf_type == nf_type)
            return nf_info;
    }

    return NULL;
}

bool ogs_sbi_check_amf_info_guami(
        ogs_sbi_amf_info_t *amf_info, ogs_guami_t *guami)
{
    int i;

    ogs_assert(amf_info);
    ogs_assert(guami);

    for (i = 0; i < amf_info->num_of_guami; i++) {
        if ((memcmp(&amf_info->guami[i].amf_id, &guami->amf_id,
                        sizeof(ogs_amf_id_t)) == 0) &&
            (memcmp(&amf_info->guami[i].plmn_id, &guami->plmn_id,
                    OGS_PLMN_ID_LEN) == 0)) {
            return true;
        }
    }

    return false;
}

bool ogs_sbi_check_amf_info_backup_guami(
        ogs_sbi_amf_info_t *amf_info, ogs_guami_t *guami, bool failure)
{
    int i, num;
    ogs_guami_t *list;

    ogs_assert(amf_info);
    ogs_assert(guami);

    num = failure ? amf_info->num_of_backup_info_amf_failure :
        amf_info->num_of_backup_info_amf_removal;
    list = failure ? amf_info->backup_info_amf_failure :
        amf_info->backup_info_amf_removal;

    for (i = 0; i < num; i++) {
        if ((memcmp(&list[i].amf_id, &guami->amf_id,
                        sizeof(ogs_amf_id_t)) == 0) &&
            (memcmp(&list[i].plmn_id, &guami->plmn_id,
                    OGS_PLMN_ID_LEN) == 0)) {
            return true;
        }
    }

    return false;
}

bool ogs_sbi_check_amf_info_tai(
        ogs_sbi_amf_info_t *amf_info, ogs_5gs_tai_t *tai)
{
    int i, j;

    ogs_assert(amf_info);
    ogs_assert(tai);

    /* The absence of the taiList and the taiRangeList indicates that the AMF can be selected for any TAI */
    if (amf_info->num_of_nr_tai == 0 && amf_info->num_of_nr_tai_range == 0)
        return true;

    for (i = 0; i < amf_info->num_of_nr_tai; i++) {
        if (memcmp(&tai->plmn_id,
                &amf_info->nr_tai[i].plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                tai->tac.v == amf_info->nr_tai[i].tac.v)
            return true;
    }

    for (i = 0; i < amf_info->num_of_nr_tai_range; i++) {
        if (memcmp(&tai->plmn_id,
                &amf_info->nr_tai_range[i].plmn_id, OGS_PLMN_ID_LEN) == 0) {
            for (j = 0; j < amf_info->nr_tai_range[i].num_of_tac_range; j++) {
                if (tai->tac.v >= amf_info->nr_tai_range[i].start[j].v &&
                    tai->tac.v <= amf_info->nr_tai_range[i].end[j].v)
                    return true;
            }
        }
    }

    return false;
}

bool ogs_sbi_nf_type_has_tai_scope_info(OpenAPI_nf_type_e nf_type)
{
    return nf_type == OpenAPI_nf_type_NEF || nf_type == OpenAPI_nf_type_NWDAF ||
        nf_type == OpenAPI_nf_type_DCCF || nf_type == OpenAPI_nf_type_MFAF;
}

bool ogs_sbi_check_tai_scope_info_tai(
        ogs_sbi_tai_scope_info_t *tai_scope, ogs_5gs_tai_t *tai)
{
    int i, j;

    ogs_assert(tai_scope);
    ogs_assert(tai);

    /* The absence of the taiList and the taiRangeList indicates that the NF can be selected for any TAI */
    if (tai_scope->num_of_nr_tai == 0 && tai_scope->num_of_nr_tai_range == 0)
        return true;

    for (i = 0; i < tai_scope->num_of_nr_tai; i++) {
        if (memcmp(&tai->plmn_id, &tai_scope->nr_tai[i].plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                tai->tac.v == tai_scope->nr_tai[i].tac.v)
            return true;
    }

    for (i = 0; i < tai_scope->num_of_nr_tai_range; i++) {
        if (memcmp(&tai->plmn_id, &tai_scope->nr_tai_range[i].plmn_id, OGS_PLMN_ID_LEN) == 0) {
            for (j = 0; j < tai_scope->nr_tai_range[i].num_of_tac_range; j++) {
                if (tai->tac.v >= tai_scope->nr_tai_range[i].start[j].v &&
                        tai->tac.v <= tai_scope->nr_tai_range[i].end[j].v)
                    return true;
            }
        }
    }

    return false;
}

/* a DNN as its Network Identifier and its Operator Identifier ("mnc<MNC>.mcc<MCC>.gprs", with "nid<NID>." before it in an SNPN) */
typedef struct {
    size_t ni_len;
    const char *oi;     /* NULL when the DNN has the Network Identifier only */
    const char *plmn;   /* the "mnc<MNC>.mcc<MCC>.gprs" of the Operator Identifier */
} dnn_parts_t;

static bool is_digits(const char *p, int n)
{
    int i;

    for (i = 0; i < n; i++)
        if (p[i] < '0' || p[i] > '9')
            return false;
    return true;
}

static dnn_parts_t dnn_split(const char *dnn)
{
    /* ".mnc" + 3 digits + ".mcc" + 3 digits + ".gprs" */
    static const size_t oi_len = 19;
    size_t len = strlen(dnn);
    dnn_parts_t parts;
    const char *tail, *label;

    parts.ni_len = len;
    parts.oi = parts.plmn = NULL;
    if (len <= oi_len)
        return parts;
    tail = dnn + len - oi_len;
    if (ogs_strncasecmp(tail, ".mnc", 4) != 0 || !is_digits(tail + 4, 3) || ogs_strncasecmp(tail + 7, ".mcc", 4) != 0 ||
            !is_digits(tail + 11, 3) || ogs_strcasecmp(tail + 14, ".gprs") != 0)
        return parts;
    parts.ni_len = len - oi_len;
    parts.oi = parts.plmn = tail + 1;
    /* the label "nid<NID>" before it, of an SNPN, is a part of the Operator Identifier */
    for (label = dnn + parts.ni_len; label > dnn && label[-1] != '.'; label--)
        ;
    if (label > dnn && label != dnn + parts.ni_len && ogs_strncasecmp(label, "nid", 3) == 0) {
        parts.oi = label;
        parts.ni_len = (size_t)(label - dnn) - 1;
    }
    return parts;
}

bool ogs_sbi_dnn_is_matched(ogs_sbi_nf_instance_t *nf_instance, const char *query, const char *profile_dnn)
{
    dnn_parts_t q, p;
    int i, mnc, mcc;

    ogs_assert(query);
    ogs_assert(profile_dnn);

    q = dnn_split(query);
    p = dnn_split(profile_dnn);
    if (q.ni_len != p.ni_len || ogs_strncasecmp(query, profile_dnn, q.ni_len) != 0)
        return false;
    if (q.oi && p.oi)
        return ogs_strcasecmp(q.oi, p.oi) == 0;
    /* the Network Identifier only in the query: the profile's DNN has an Operator Identifier or none; both are the same */
    if (!q.oi)
        return true;
    /* the Operator Identifier is only in the query: the one of a PLMN of the NF */
    if (!nf_instance || !q.plmn)
        return false;
    mnc = (q.plmn[3] - '0') * 100 + (q.plmn[4] - '0') * 10 + (q.plmn[5] - '0');
    mcc = (q.plmn[10] - '0') * 100 + (q.plmn[11] - '0') * 10 + (q.plmn[12] - '0');
    for (i = 0; i < nf_instance->num_of_plmn_id; i++)
        if (ogs_plmn_id_mcc(&nf_instance->plmn_id[i]) == mcc && ogs_plmn_id_mnc(&nf_instance->plmn_id[i]) == mnc)
            return true;
    return false;
}

bool ogs_sbi_check_smf_info_slice(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_smf_info_t *smf_info, ogs_s_nssai_t *s_nssai, char *dnn)
{
    int i, j;

    ogs_assert(smf_info);

    for (i = 0; i < smf_info->num_of_slice; i++) {
        if (s_nssai && !ogs_sbi_snssai_intersect(s_nssai, NULL,
                    &smf_info->slice[i].s_nssai, &smf_info->slice[i].s_nssai_ext, NULL, NULL))
            continue;
        if (!dnn)
            return true;
        for (j = 0; j < smf_info->slice[i].num_of_dnn; j++) {
            if (ogs_sbi_dnn_is_matched(nf_instance, dnn, smf_info->slice[i].dnn[j]))
                return true;
        }
    }

    return false;
}
bool ogs_sbi_check_smf_info_tai(
        ogs_sbi_smf_info_t *smf_info, ogs_5gs_tai_t *tai)
{
    int i, j;

    ogs_assert(smf_info);
    ogs_assert(tai);

    if (smf_info->num_of_nr_tai == 0 && smf_info->num_of_nr_tai_range == 0)
        return true;

    for (i = 0; i < smf_info->num_of_nr_tai; i++) {
        if (memcmp(&tai->plmn_id,
                &smf_info->nr_tai[i].plmn_id, OGS_PLMN_ID_LEN) == 0) {
            if (tai->tac.v == smf_info->nr_tai[i].tac.v)
                return true;
        }
    }

    for (i = 0; i < smf_info->num_of_nr_tai_range; i++) {
        if (memcmp(&tai->plmn_id,
                &smf_info->nr_tai_range[i].plmn_id, OGS_PLMN_ID_LEN) == 0) {
            for (j = 0; j < smf_info->nr_tai_range[i].num_of_tac_range; j++) {
                if (tai->tac.v >= smf_info->nr_tai_range[i].start[j].v &&
                    tai->tac.v <= smf_info->nr_tai_range[i].end[j].v) {
                    return true;
                }
            }
        }
    }

    return false;
}

void ogs_sbi_nf_instance_build_default(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_server_t *server = NULL;
    char *hostname = NULL;

    ogs_assert(nf_instance);

    ogs_sbi_nf_instance_set_status(nf_instance, OpenAPI_nf_status_REGISTERED);

    hostname = NULL;
    for (server = ogs_sbi_server_first();
            server; server = ogs_sbi_server_next(server)) {
        ogs_sockaddr_t *advertise = NULL;

        advertise = server->advertise;
        if (!advertise)
            advertise = server->node.addr;
        ogs_assert(advertise);

        /* First FQDN is selected */
        if (!hostname)
            hostname = ogs_gethostname(advertise);

        if (nf_instance->num_of_ipv4 < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {
            ogs_sockaddr_t *addr = NULL;
            ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr, advertise));
            ogs_assert(addr);

            if (addr->ogs_sa_family == AF_INET) {
                nf_instance->ipv4[nf_instance->num_of_ipv4] = addr;
                nf_instance->num_of_ipv4++;
            } else if (addr->ogs_sa_family == AF_INET6) {
                nf_instance->ipv6[nf_instance->num_of_ipv6] = addr;
                nf_instance->num_of_ipv6++;
            } else
                ogs_assert_if_reached();
        }
    }

    if (hostname) {
        nf_instance->fqdn = ogs_strdup(hostname);
        ogs_assert(nf_instance->fqdn);
    }

    nf_instance->time.heartbeat_interval =
            ogs_local_conf()->time.nf_instance.heartbeat_interval;

    if (ogs_local_conf()->num_of_serving_plmn_id) {
        memcpy(nf_instance->plmn_id, ogs_local_conf()->serving_plmn_id,
                sizeof(nf_instance->plmn_id));
        nf_instance->num_of_plmn_id = ogs_local_conf()->num_of_serving_plmn_id;
    }
}

ogs_sbi_nf_service_t *ogs_sbi_nf_service_build_default(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_service_name_e name)
{
    ogs_sbi_server_t *server = NULL;
    ogs_sbi_nf_service_t *nf_service = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];
    char *hostname = NULL;

    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;

    ogs_assert(nf_instance);
    ogs_assert(name);

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);

    server = ogs_sbi_server_first();
    ogs_assert(server);

    scheme = server->scheme;
    ogs_assert(scheme);

    nf_service = ogs_sbi_nf_service_add(nf_instance, id, name, scheme);
    if (!nf_service) {
        ogs_error("Cannot build default NF service [%s]: "
                "nf_service_pool exhausted at startup. "
                "Increase 'max.peer' (current pool capacity = "
                "max.peer * 16 = %llu).",
                OpenAPI_service_name_ToString(name),
                (unsigned long long)ogs_app()->pool.nf_service);
        return NULL;
    }

    hostname = NULL;
    for (server = ogs_sbi_server_first();
            server; server = ogs_sbi_server_next(server)) {
        ogs_sockaddr_t *advertise = NULL;

        advertise = server->advertise;
        if (!advertise)
            advertise = server->node.addr;
        ogs_assert(advertise);

        /* First FQDN is selected */
        if (!hostname)
            hostname = ogs_gethostname(advertise);

        if (nf_service->num_of_addr < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {
            bool is_port = true;
            int port = 0;
            ogs_sockaddr_t *addr = NULL;
            ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr, advertise));
            ogs_assert(addr);

            port = OGS_PORT(addr);
            if (nf_service->scheme == OpenAPI_uri_scheme_https) {
                if (port == OGS_SBI_HTTPS_PORT) is_port = false;
            } else if (nf_service->scheme == OpenAPI_uri_scheme_http) {
                if (port == OGS_SBI_HTTP_PORT) is_port = false;
            }

            nf_service->addr[nf_service->num_of_addr].is_port = is_port;
            nf_service->addr[nf_service->num_of_addr].port = port;
            if (addr->ogs_sa_family == AF_INET) {
                nf_service->addr[nf_service->num_of_addr].ipv4 = addr;
            } else if (addr->ogs_sa_family == AF_INET6) {
                nf_service->addr[nf_service->num_of_addr].ipv6 = addr;
            } else
                ogs_assert_if_reached();

            nf_service->num_of_addr++;
        }
    }

    if (hostname) {
        nf_service->fqdn = ogs_strdup(hostname);
        ogs_assert(nf_service->fqdn);
    }

    ogs_info("NF Service [%s]",
            OpenAPI_service_name_ToString(nf_service->name));

    return nf_service;
}

static ogs_sbi_client_t *nf_instance_find_client(
        ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_client_t *client = NULL;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;

    ogs_sbi_nf_info_t *nf_info = NULL;
    uint16_t port = 0;

    scheme = ogs_sbi_self()->tls.client.scheme;
    ogs_assert(scheme);

    switch (nf_instance->nf_type) {
    case OpenAPI_nf_type_SEPP:
        nf_info = ogs_sbi_nf_info_find(
                    &nf_instance->nf_info_list, nf_instance->nf_type);
        if (nf_info) {
            if (scheme == OpenAPI_uri_scheme_https)
                port = nf_info->sepp.https.port;
            else if (scheme == OpenAPI_uri_scheme_http)
                port = nf_info->sepp.http.port;
            else
                ogs_error("Unknown scheme [%d]", scheme);
        }
        break;
    case OpenAPI_nf_type_SCP:
        nf_info = ogs_sbi_nf_info_find(
                    &nf_instance->nf_info_list, nf_instance->nf_type);
        if (nf_info) {
            if (scheme == OpenAPI_uri_scheme_https)
                port = nf_info->scp.https.port;
            else if (scheme == OpenAPI_uri_scheme_http)
                port = nf_info->scp.http.port;
            else
                ogs_error("Unknown scheme [%d]", scheme);
        }
        break;
    default:
        break;
    }

    /*
     * One of the addresses is taken at random, so that no address is overloaded.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
     */
    if (nf_instance->num_of_ipv4)
        addr = nf_instance->ipv4[ogs_random32() % nf_instance->num_of_ipv4];
    if (nf_instance->num_of_ipv6)
        addr6 = nf_instance->ipv6[ogs_random32() % nf_instance->num_of_ipv6];

    if (port) {
        if (addr)
            addr->ogs_sin_port = htobe16(port);
        if (addr6)
            addr6->ogs_sin_port = htobe16(port);
    }

    if (nf_instance->fqdn || addr || addr6) {
        client = ogs_sbi_client_find(
                scheme, nf_instance->fqdn, port, addr, addr6);
        if (!client) {
            ogs_debug("%s: ogs_sbi_client_add()", OGS_FUNC);
            client = ogs_sbi_client_add(
                    scheme, nf_instance->fqdn, port, addr, addr6);
            if (!client) {
                ogs_error("%s: ogs_sbi_client_add() failed", OGS_FUNC);
                return NULL;
            }
        }
    } else
        ogs_error("[%s] No instance-level endpoint, "
                "client association skipped [id:%s]",
                OpenAPI_nf_type_ToString(nf_instance->nf_type),
                nf_instance->id);

    return client;
}

static void nf_service_associate_client(ogs_sbi_nf_service_t *nf_service)
{
    ogs_sbi_client_t *client = NULL;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    char *fqdn = nf_service->fqdn;
    uint16_t port = 0;
    int index = 0;

    ogs_assert(nf_service->scheme);

    /*
     * With TLS the FQDN of the NF service is used, else that of the NF profile.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
     */
    if (!fqdn && nf_service->scheme == OpenAPI_uri_scheme_https &&
            nf_service->nf_instance)
        fqdn = nf_service->nf_instance->fqdn;

    /* One of the addresses is taken at random (the same clause). */
    if (nf_service->num_of_addr) {
        index = ogs_random32() % nf_service->num_of_addr;
        addr = nf_service->addr[index].ipv4;
        addr6 = nf_service->addr[index].ipv6;

        /*
         * Added support for using custom port numbers with FQDN.
         *
         * This code checks if a user-defined port number is provided in the
         * NFService structure. If the is_port flag is set, the port is
         * assigned the specified value.
         *
         * This ensures that services using non-default ports can be accessed
         * correctly, regardless of whether TLS is enabled or not.
         */
        if (nf_service->addr[index].is_port)
            port = nf_service->addr[index].port;
    }

    if (fqdn || addr || addr6) {
        client = ogs_sbi_client_find(
                nf_service->scheme, fqdn, port, addr, addr6);
        if (!client) {
            ogs_debug("%s: ogs_sbi_client_add()", OGS_FUNC);
            client = ogs_sbi_client_add(
                    nf_service->scheme, fqdn, port, addr, addr6);
            if (!client) {
                ogs_error("%s: ogs_sbi_client_add() failed", OGS_FUNC);
                return;
            }
        }
    } else
        ogs_error("[%s] No service-level endpoint, "
                "client association skipped [id:%s]",
                OpenAPI_service_name_ToString(nf_service->name),
                nf_service->id);

    if (client) {
        ogs_info("[%s] NFService associated [%s]",
                OpenAPI_service_name_ToString(nf_service->name),
                nf_service->id);
        OGS_SBI_SETUP_CLIENT(nf_service, client);
    }
}

static void nf_service_associate_client_all(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service)
        nf_service_associate_client(nf_service);
}

/*
 * Whether the PFCP features an MB-UPF supports include all that are required: each two characters of the required features
 * are an octet of the UP Function Features, and every bit set in it has to be set in the same octet of what the MB-UPF
 * supports. A profile without supportedPfcpFeatures is not left out.
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.2.3.2.3.1 and 6.1.6.2.94.
 */
static bool pfcp_features_are_supported(const char *required, const char *supported)
{
    size_t i, n_required, n_supported;

    if (!supported)
        return true;

    n_required = strlen(required) / 2;
    n_supported = strlen(supported) / 2;
    for (i = 0; i < n_required; i++) {
        char octet[3];
        unsigned long need, have = 0;

        octet[0] = required[2 * i];
        octet[1] = required[2 * i + 1];
        octet[2] = '\0';
        need = strtoul(octet, NULL, 16);
        if (i < n_supported) {
            octet[0] = supported[2 * i];
            octet[1] = supported[2 * i + 1];
            have = strtoul(octet, NULL, 16);
        }
        if (need & ~have & 0xff)
            return false;
    }
    return true;
}

/* The MB-UPF serves the serving area of the MB-SMF when it names none or names that one */
static bool mb_upf_serves_area(const ogs_sbi_mb_upf_info_t *mb_upf, const char *area)
{
    int i;

    if (mb_upf->num_of_mb_smf_serving_area == 0)
        return true;
    for (i = 0; i < mb_upf->num_of_mb_smf_serving_area; i++)
        if (strcmp(mb_upf->mb_smf_serving_area[i], area) == 0)
            return true;
    return false;
}

/* Both have no NID (a PLMN), or both have the same one: the NID is not case sensitive.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 6.5.2. */
static bool same_nid(const char *a, const char *b)
{
    if (a && !*a)
        a = NULL;
    if (b && !*b)
        b = NULL;
    if (!a || !b)
        return !a && !b;
    return ogs_strcasecmp(a, b) == 0;
}

/* The two MBS Session IDs name the same MBS session: the same TMGI (MBS Service ID, PLMN and NID) or the same SSM address. */
static bool same_mbs_session_id(const OpenAPI_mbs_session_id_t *a, const OpenAPI_mbs_session_id_t *b)
{
    if (a->tmgi && b->tmgi) {
        ogs_plmn_id_t plmn_a, plmn_b;

        if (!a->tmgi->mbs_service_id || !b->tmgi->mbs_service_id || !a->tmgi->plmn_id || !b->tmgi->plmn_id ||
                !a->tmgi->plmn_id->mcc || !a->tmgi->plmn_id->mnc || !b->tmgi->plmn_id->mcc || !b->tmgi->plmn_id->mnc)
            return false;
        if (ogs_strcasecmp(a->tmgi->mbs_service_id, b->tmgi->mbs_service_id) != 0)
            return false;
        if (!ogs_sbi_parse_plmn_id(&plmn_a, a->tmgi->plmn_id) || !ogs_sbi_parse_plmn_id(&plmn_b, b->tmgi->plmn_id))
            return false;
        return memcmp(&plmn_a, &plmn_b, OGS_PLMN_ID_LEN) == 0 && same_nid(a->nid, b->nid);
    }
    if (a->ssm && b->ssm) {
        ogs_ssm_t ssm_a, ssm_b;

        if (!a->ssm->source_ip_addr || !a->ssm->dest_ip_addr || !b->ssm->source_ip_addr || !b->ssm->dest_ip_addr)
            return false;
        memset(&ssm_a, 0, sizeof(ssm_a));
        memset(&ssm_b, 0, sizeof(ssm_b));
        if (!ogs_sbi_parse_ssm(&ssm_a, a->ssm) || !ogs_sbi_parse_ssm(&ssm_b, b->ssm))
            return false;
        return ssm_a.src_ip_addr.ipv4 == ssm_b.src_ip_addr.ipv4 && ssm_a.src_ip_addr.ipv6 == ssm_b.src_ip_addr.ipv6 &&
            ssm_a.dest_ip_addr.ipv4 == ssm_b.dest_ip_addr.ipv4 && ssm_a.dest_ip_addr.ipv6 == ssm_b.dest_ip_addr.ipv6 &&
            (!ssm_a.src_ip_addr.ipv4 || ssm_a.src_ip_addr.addr == ssm_b.src_ip_addr.addr) &&
            (!ssm_a.dest_ip_addr.ipv4 || ssm_a.dest_ip_addr.addr == ssm_b.dest_ip_addr.addr) &&
            (!ssm_a.src_ip_addr.ipv6 || memcmp(ssm_a.src_ip_addr.addr6, ssm_b.src_ip_addr.addr6, OGS_IPV6_LEN) == 0) &&
            (!ssm_a.dest_ip_addr.ipv6 || memcmp(ssm_a.dest_ip_addr.addr6, ssm_b.dest_ip_addr.addr6, OGS_IPV6_LEN) == 0);
    }
    return false;
}

/* The TAI is one of the TAIs of the MBS Service Area. An area with no TAI list does not name it. */
static bool mbs_service_area_has_tai(const OpenAPI_mbs_service_area_t *area, const ogs_5gs_tai_t *tai)
{
    OpenAPI_lnode_t *node = NULL;

    if (!area || !area->tai_list)
        return false;
    OpenAPI_list_for_each(area->tai_list, node) {
        const OpenAPI_tai_t *item = node->data;
        ogs_plmn_id_t plmn;
        uint32_t tac;
        char *end = NULL;

        if (!item || !item->plmn_id || !item->plmn_id->mcc || !item->plmn_id->mnc || !item->tac)
            continue;
        if (!ogs_sbi_parse_plmn_id(&plmn, item->plmn_id))
            continue;
        tac = (uint32_t)strtoul(item->tac, &end, 16);
        if (*end == '\0' && memcmp(&plmn, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0 && tac == tai->tac.v)
            return true;
    }
    return false;
}

/*
 * The MB-SMF serves one MBS session of the discovery: its TMGI is in a TMGI range of the MB-SMF (not for an area session) or the
 * session is one the MB-SMF serves now (mbsSessionList, with the Area Session ID if one is asked for); with a TAI in the
 * discovery, a TMGI of a range needs the TAI to be served by the MB-SMF, and a session of the list needs the TAI to be in
 * its MBS Service Area when it was registered with one.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
static bool mb_smf_serves_mbs_session(
        const ogs_sbi_mb_smf_info_t *mb_smf, const OpenAPI_mbs_session_id_t *wanted,
        const ogs_sbi_discovery_option_t *option)
{
    int i;
    bool area_asked = option->has_area_session_id;

    if (!area_asked && wanted->tmgi && wanted->tmgi->mbs_service_id && wanted->tmgi->plmn_id &&
            wanted->tmgi->plmn_id->mcc && wanted->tmgi->plmn_id->mnc && strlen(wanted->tmgi->mbs_service_id) == 6) {
        ogs_plmn_id_t plmn;
        bool hex = true;

        for (i = 0; i < 6; i++)
            if (!isxdigit((unsigned char)wanted->tmgi->mbs_service_id[i]))
                hex = false;
        if (hex && ogs_sbi_parse_plmn_id(&plmn, wanted->tmgi->plmn_id)) {
            uint32_t id = ogs_uint24_from_string_hexadecimal(wanted->tmgi->mbs_service_id).v;

            for (i = 0; i < mb_smf->num_of_tmgi_range; i++) {
                if (memcmp(&plmn, &mb_smf->tmgi_range[i].plmn_id, OGS_PLMN_ID_LEN) != 0 ||
                        !same_nid(wanted->nid, mb_smf->tmgi_range[i].nid))
                    continue;
                if (id < mb_smf->tmgi_range[i].start.v ||
                        id > mb_smf->tmgi_range[i].end.v)
                    continue;
                if (!option->tai_presence ||
                        ogs_sbi_check_smf_info_tai((ogs_sbi_smf_info_t *)&mb_smf->served, (ogs_5gs_tai_t *)&option->tai))
                    return true;
            }
        }
    }

    for (i = 0; i < mb_smf->num_of_mbs_session; i++) {
        cJSON *json = cJSON_Parse(mb_smf->mbs_session[i].json);
        OpenAPI_mbs_session_t *session = json ? OpenAPI_mbs_session_parseFromJSON(json) : NULL;
        bool serves = false;

        if (session && session->mbs_session_id && same_mbs_session_id(session->mbs_session_id, wanted)) {
            if (!session->mbs_area_sessions) {
                /* a session with no area sessions has no MBS Service Area to name an area session or to hold the TAI */
                serves = !area_asked;
            } else {
                OpenAPI_lnode_t *node = NULL;

                serves = false;
                OpenAPI_list_for_each(session->mbs_area_sessions, node) {
                    const OpenAPI_map_t *entry = node->data;
                    const OpenAPI_mbs_service_area_info_t *info = entry ? entry->value : NULL;

                    if (!info)
                        continue;
                    if (area_asked && info->area_session_id != (int)option->area_session_id)
                        continue;
                    if (!option->tai_presence || mbs_service_area_has_tai(info->mbs_service_area, &option->tai)) {
                        serves = true;
                        break;
                    }
                }
            }
        }
        if (session)
            OpenAPI_mbs_session_free(session);
        if (json)
            cJSON_Delete(json);
        if (serves)
            return true;
    }

    return false;
}

/* The MB-SMF serves at least one of the MBS sessions of the discovery. The Area Session ID applies to a list of one session. */
static bool mb_smf_serves_mbs_sessions(const ogs_sbi_mb_smf_info_t *mb_smf, const ogs_sbi_discovery_option_t *option)
{
    cJSON *array = cJSON_Parse(option->mbs_session_id_list), *item = NULL;
    bool serves = false;
    ogs_sbi_discovery_option_t single;

    if (!array)
        return false;
    single = *option;
    if (single.has_area_session_id && cJSON_GetArraySize(array) != 1)
        single.has_area_session_id = false;
    cJSON_ArrayForEach(item, array) {
        OpenAPI_mbs_session_id_t *wanted = OpenAPI_mbs_session_id_parseFromJSON(item);

        if (wanted && mb_smf_serves_mbs_session(mb_smf, wanted, &single))
            serves = true;
        if (wanted)
            OpenAPI_mbs_session_id_free(wanted);
        if (serves)
            break;
    }
    cJSON_Delete(array);

    return serves;
}

/* The GUAMIs of the AMFs found failed: a ring, the oldest entry is the first one lost */
#define OGS_SBI_MAX_NUM_OF_FAILED_GUAMI 64
static ogs_guami_t failed_amf_guami[OGS_SBI_MAX_NUM_OF_FAILED_GUAMI];
static int num_of_failed_amf_guami = 0, next_failed_amf_guami = 0;

static int failed_amf_guami_index(ogs_guami_t *guami)
{
    int i;

    for (i = 0; i < num_of_failed_amf_guami; i++) {
        if (memcmp(&failed_amf_guami[i].amf_id, &guami->amf_id,
                    sizeof(ogs_amf_id_t)) == 0 &&
                memcmp(&failed_amf_guami[i].plmn_id, &guami->plmn_id,
                    OGS_PLMN_ID_LEN) == 0)
            return i;
    }
    return -1;
}

/*
 * The NRF detects the failure of an AMF by its missing heartbeat; the AMF that is under planned removal de-registers.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
void ogs_sbi_nf_instance_set_amf_failed(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    int i;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_AMF)
            continue;
        for (i = 0; i < nf_info->amf.num_of_guami; i++) {
            if (failed_amf_guami_index(&nf_info->amf.guami[i]) >= 0)
                continue;
            failed_amf_guami[next_failed_amf_guami] = nf_info->amf.guami[i];
            next_failed_amf_guami =
                (next_failed_amf_guami + 1) % OGS_SBI_MAX_NUM_OF_FAILED_GUAMI;
            if (num_of_failed_amf_guami < OGS_SBI_MAX_NUM_OF_FAILED_GUAMI)
                num_of_failed_amf_guami++;
        }
    }
}

void ogs_sbi_nf_instance_clear_amf_failed(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    int i, index;

    ogs_assert(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_AMF)
            continue;
        for (i = 0; i < nf_info->amf.num_of_guami; i++) {
            index = failed_amf_guami_index(&nf_info->amf.guami[i]);
            if (index < 0)
                continue;
            /* the last entry takes its place; the ring then continues after it */
            failed_amf_guami[index] =
                failed_amf_guami[num_of_failed_amf_guami - 1];
            num_of_failed_amf_guami--;
            next_failed_amf_guami = num_of_failed_amf_guami %
                OGS_SBI_MAX_NUM_OF_FAILED_GUAMI;
        }
    }
}

/*
 * The AMF that served the GUAMI is gone: it failed when the NRF remembers it, else it was removed as planned.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
bool ogs_sbi_discovery_option_is_backup_amf_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_discovery_option_t without_guami;
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool failure, backup = false;

    ogs_assert(nf_instance);
    ogs_assert(requester_nf_type);
    ogs_assert(discovery_option);

    if (nf_instance->nf_type != OpenAPI_nf_type_AMF ||
            !discovery_option->guami_presence)
        return false;

    failure = failed_amf_guami_index(&discovery_option->guami) >= 0;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_AMF &&
                ogs_sbi_check_amf_info_backup_guami(
                    &nf_info->amf, &discovery_option->guami, failure)) {
            backup = true;
            break;
        }
    }
    if (!backup)
        return false;

    /* the other parameters are those of the discovery; the GUAMI is the one of the AMF that is gone */
    without_guami = *discovery_option;
    without_guami.guami_presence = false;

    return ogs_sbi_discovery_option_is_matched(
            nf_instance, requester_nf_type, &without_guami);
}

/*
 * The NF has to support all the TAIs of the tai-list (NEF, MB-SMF, AMF, NWDAF, DCCF and MFAF); an NF that registers no info is not
 * held to the list.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
static bool tai_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool has_info = false;
    int i;

    if (nf_instance->nf_type != OpenAPI_nf_type_AMF &&
            nf_instance->nf_type != OpenAPI_nf_type_MB_SMF &&
            !ogs_sbi_nf_type_has_tai_scope_info(nf_instance->nf_type))
        return true;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == nf_instance->nf_type)
            has_info = true;
    }
    if (!has_info)
        return true;

    for (i = 0; i < discovery_option->num_of_tai_list; i++) {
        bool served = false;

        ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
            if (nf_info->nf_type == OpenAPI_nf_type_AMF)
                served = ogs_sbi_check_amf_info_tai(
                        &nf_info->amf, &discovery_option->tai_list[i]);
            else if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF)
                served = ogs_sbi_check_smf_info_tai(
                        &nf_info->mb_smf.served, &discovery_option->tai_list[i]);
            else if (ogs_sbi_nf_type_has_tai_scope_info(nf_info->nf_type))
                served = ogs_sbi_check_tai_scope_info_tai(
                        &nf_info->tai_scope, &discovery_option->tai_list[i]);
            if (served)
                break;
        }
        if (!served)
            return false;
    }

    return true;
}

/* The NF instance is an NEF with that NEF ID in its NefInfo */
static bool nf_instance_has_nef_id(ogs_sbi_nf_instance_t *nf_instance, const char *nef_id)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_NEF && nf_info->tai_scope.nef_id &&
                strcmp(nf_info->tai_scope.nef_id, nef_id) == 0)
            return true;
    }
    return false;
}

/* The NF instance is a combined SMF/PGW-C: one of its SmfInfo has the pgwFqdn */
static bool nf_instance_is_combined_smf_pgw(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_SMF && nf_info->smf.pgw_fqdn)
            return true;
    }
    return false;
}

/*
 * The NF instance can serve the TAI: one of its infos does, or it has none for its type (no restriction).
 */
static bool nf_instance_serves_tai(ogs_sbi_nf_instance_t *nf_instance, ogs_5gs_tai_t *tai)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool has_info = false;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != nf_instance->nf_type)
            continue;
        has_info = true;

        if (nf_info->nf_type == OpenAPI_nf_type_SMF) {
            if (ogs_sbi_check_smf_info_tai(&nf_info->smf, tai))
                return true;
        } else if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF) {
            if (ogs_sbi_check_smf_info_tai(&nf_info->mb_smf.served, tai))
                return true;
        } else if (nf_info->nf_type == OpenAPI_nf_type_AMF) {
            if (ogs_sbi_check_amf_info_tai(&nf_info->amf, tai))
                return true;
        } else if (ogs_sbi_nf_type_has_tai_scope_info(nf_info->nf_type)) {
            if (ogs_sbi_check_tai_scope_info_tai(&nf_info->tai_scope, tai))
                return true;
        } else {
            return true;
        }
    }

    return !has_info;
}

uint32_t ogs_sbi_discovery_option_preferences(
        ogs_sbi_discovery_option_t *discovery_option)
{
    uint32_t preferences = 0;

    ogs_assert(discovery_option);

    if (discovery_option->preferred_nf_instances)
        preferences |= OGS_SBI_PREFERENCE_NF_INSTANCE;
    if (discovery_option->preferred_tai_presence)
        preferences |= OGS_SBI_PREFERENCE_TAI;
    if (discovery_option->preferred_locality)
        preferences |= OGS_SBI_PREFERENCE_LOCALITY;
    if (discovery_option->preferred_pgw_ind_presence)
        preferences |= OGS_SBI_PREFERENCE_PGW;
    if (discovery_option->num_of_preferred_collocated_nf_types)
        preferences |= OGS_SBI_PREFERENCE_COLLOCATED;

    return preferences;
}

/*
 * Why: a query can say which NFs it prefers: those that can serve a TAI, the NF instances it lists, those at a location, and the
 * combined SMF/PGW-C or the standalone SMF; the NRF tells which of them an NF meets, and prefers the ones that meet them.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
uint32_t ogs_sbi_discovery_option_preferences_met(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option)
{
    uint32_t met = 0;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    if (discovery_option->preferred_nf_instances &&
            ogs_sbi_discovery_option_is_preferred_nf_instance(
                discovery_option, nf_instance->id))
        met |= OGS_SBI_PREFERENCE_NF_INSTANCE;

    if (discovery_option->preferred_tai_presence &&
            nf_instance_serves_tai(
                nf_instance, &discovery_option->preferred_tai))
        met |= OGS_SBI_PREFERENCE_TAI;

    if (discovery_option->preferred_locality && nf_instance->locality &&
            strcmp(nf_instance->locality,
                discovery_option->preferred_locality) == 0)
        met |= OGS_SBI_PREFERENCE_LOCALITY;

    /* the collocated NF types that the NF is collocated with, one of those asked for */
    if (discovery_option->num_of_preferred_collocated_nf_types) {
        int i;

        for (i = 0; i < discovery_option->num_of_preferred_collocated_nf_types; i++)
            if (ogs_sbi_nf_instance_is_collocated_nf_type(
                        nf_instance, discovery_option->preferred_collocated_nf_types[i])) {
                met |= OGS_SBI_PREFERENCE_COLLOCATED;
                break;
            }
    }

    /* the preference for a combined SMF/PGW-C or a standalone SMF is for SMFs only */
    if (discovery_option->preferred_pgw_ind_presence &&
            (nf_instance->nf_type != OpenAPI_nf_type_SMF ||
             nf_instance_is_combined_smf_pgw(nf_instance) ==
                discovery_option->preferred_pgw_ind))
        met |= OGS_SBI_PREFERENCE_PGW;

    return met;
}

/*
 * Why: the NRF prefers the NF profiles that meet a preference of the query, and returns the others when no NF profile meets it.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
uint32_t ogs_sbi_discovery_required_preferences(
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    uint32_t wanted, met = 0, required;
    bool all_met = false;

    ogs_assert(discovery_option);

    wanted = ogs_sbi_discovery_option_preferences(discovery_option);
    if (!wanted)
        return 0;

    /* the preferences that some NF that matches the query meets */
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(nf_instance))
            continue;
        if (nf_instance->nf_type != target_nf_type)
            continue;
        if (ogs_sbi_nf_instance_is_allowed_nf_type(
                nf_instance, requester_nf_type) == false)
            continue;
        if (ogs_sbi_discovery_option_is_matched(
                nf_instance, requester_nf_type, discovery_option) == false)
            continue;

        met |= ogs_sbi_discovery_option_preferences_met(
                nf_instance, discovery_option);
    }
    required = wanted & met;
    if (!required)
        return 0;

    /*
     * Why: when no NF meets all those preferences together, the NFs that match the query without them are returned, as when no
     * NF meets a preference at all.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(nf_instance))
            continue;
        if (nf_instance->nf_type != target_nf_type)
            continue;
        if (ogs_sbi_nf_instance_is_allowed_nf_type(
                nf_instance, requester_nf_type) == false)
            continue;
        if (ogs_sbi_discovery_option_is_matched(
                nf_instance, requester_nf_type, discovery_option) == false)
            continue;

        if ((required & ~ogs_sbi_discovery_option_preferences_met(
                        nf_instance, discovery_option)) == 0) {
            all_met = true;
            break;
        }
    }

    return all_met ? required : 0;
}

static bool s_nssai_is_in_ext(
        const ogs_s_nssai_t *list, const ogs_sbi_snssai_ext_t *list_ext, int num,
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext);

bool ogs_sbi_discovery_option_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool smf_info_checked = false;
    bool smf_match_found = false;
    bool need_smf_slice = false;   /* requires both S-NSSAI and DNN */
    bool need_smf_tai = false;     /* TAI filter present */
    bool need_smf_any = false;     /* any SMF-specific filter */
    bool mb_upf_checked = false;
    bool mb_upf_match_found = false;
    bool upf_checked = false;
    bool upf_match_found = false;
    int i;

    ogs_assert(nf_instance);
    ogs_assert(requester_nf_type);
    ogs_assert(discovery_option);

    /* --------------------------------------------------------------
     * Step 1. Common pre-checks for all NF types
     * -------------------------------------------------------------- */
    if (discovery_option->target_nf_instance_id &&
        nf_instance->id &&
        strcmp(nf_instance->id,
           discovery_option->target_nf_instance_id) != 0)
        return false;

    if (discovery_option->num_of_service_names &&
        ogs_sbi_discovery_option_service_names_is_matched(
            nf_instance, requester_nf_type, discovery_option) == false)
        return false;

    if (discovery_option->num_of_target_plmn_list &&
        ogs_sbi_discovery_option_target_plmn_list_is_matched(
            nf_instance, discovery_option) == false)
        return false;

    /*
     * Why: a combined SMF/PGW-C is an SMF whose SmfInfo has the pgwFqdn, and the query asks for a combined one or a standalone one.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    if (discovery_option->pgw_ind_presence &&
            nf_instance->nf_type == OpenAPI_nf_type_SMF &&
            nf_instance_is_combined_smf_pgw(nf_instance) !=
                discovery_option->pgw_ind)
        return false;

    if (discovery_option->num_of_tai_list &&
        tai_list_is_matched(nf_instance, discovery_option) == false)
        return false;

    /*
     * Why: the requester looks for the NEF that has the NEF ID it gave; an NEF without that NEF ID in its NefInfo is not the one.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    if (discovery_option->nef_id &&
        nf_instance_has_nef_id(nf_instance, discovery_option->nef_id) == false)
        return false;

    if (nf_instance->nf_type == OpenAPI_nf_type_NRF &&
        ogs_sbi_discovery_option_hnrf_uri_is_matched(
            nf_instance, discovery_option) == false)
        return false;

    /*
     * TS 33.518 4.2.2.2.1 - Target allowed_nssai filtering
     *
     * If the target NF registered with allowedNssais, it may only be
     * discovered for queries whose S-NSSAI falls within that set.
     */
    if (nf_instance->num_of_allowed_nssai &&
            discovery_option->num_of_snssais) {
        bool nssai_allowed = false;

        for (i = 0; i < discovery_option->num_of_snssais; i++) {
            if (s_nssai_is_in_ext(nf_instance->allowed_nssai, nf_instance->allowed_nssai_ext,
                        nf_instance->num_of_allowed_nssai, &discovery_option->snssais[i], NULL)) {
                nssai_allowed = true;
                break;
            }
        }

        if (!nssai_allowed)
            return false;
    }

    /*
     * The S-NSSAIs of the query have to be served by the NF (the S-NSSAI of the query and that of the profile are the same when
     * the SST and the SD are both the same), in the PLMNs of target-plmn-list for a profile with a perPlmnSnssaiList.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    if (discovery_option->num_of_snssais &&
            ogs_sbi_discovery_option_snssais_is_matched(nf_instance, discovery_option) == false)
        return false;

    if (discovery_option->num_of_plmn_specific_snssai_list &&
            ogs_sbi_discovery_option_plmn_specific_snssai_list_is_matched(nf_instance, discovery_option) == false)
        return false;

    /* Determine which SMF filters are requested (the MbSmfInfo of an MB-SMF has the same S-NSSAI, DNN and TAI data) */
    if (nf_instance->nf_type == OpenAPI_nf_type_SMF ||
            nf_instance->nf_type == OpenAPI_nf_type_MB_SMF) {
        /*
         * Why: an SmfInfo is one combination of S-NSSAI, DNN and TAI, so the S-NSSAIs and the DNN of the query are checked in each
         * of them whether the other is in the query or not.
         * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2 (NOTE 26).
         */
        need_smf_slice = (discovery_option->num_of_snssais || discovery_option->dnn) ? true : false;
        need_smf_tai = discovery_option->tai_presence ? true : false;

        /* If more SMF filters are added later, OR them here */
        need_smf_any = (need_smf_slice || need_smf_tai) ? true : false;

        /* the MBS sessions an MB-SMF is asked for, which give the TAI a meaning of their own */
        if (nf_instance->nf_type == OpenAPI_nf_type_MB_SMF &&
                discovery_option->mbs_session_id_list) {
            need_smf_any = true;
        }
    }

    /* --------------------------------------------------------------
     * Step 2. NF-type specific matching
     * -------------------------------------------------------------- */
    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_instance->nf_type != nf_info->nf_type) {
            ogs_error("Invalid NF-Type [%d:%d]",
                nf_instance->nf_type, nf_info->nf_type);
            return false;
        }

        /* --- AMF --- */
        if (nf_info->nf_type == OpenAPI_nf_type_AMF) {
            /*
             * Why: the AMFs that the NRF returns for an AMF Region or an AMF Set are the ones whose AmfInfo has that region and that set.
             * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
             */
            if (discovery_option->amf_region_id_presence &&
                    nf_info->amf.amf_region_id != discovery_option->amf_region_id)
                return false;
            if (discovery_option->amf_set_id_presence &&
                    nf_info->amf.amf_set_id != discovery_option->amf_set_id)
                return false;
            if (requester_nf_type == OpenAPI_nf_type_AMF &&
                discovery_option->guami_presence &&
                ogs_sbi_check_amf_info_guami(
                    &nf_info->amf,
                    &discovery_option->guami) == false)
                return false;
        }

        /* --- SMF, and MB-SMF whose MbSmfInfo is checked the same way --- */
        else if (nf_info->nf_type == OpenAPI_nf_type_SMF ||
                nf_info->nf_type == OpenAPI_nf_type_MB_SMF) {
            /* the S-NSSAIs, DNNs and TAIs are the first member of the MbSmfInfo, as in the SmfInfo */
            ogs_sbi_smf_info_t *served = nf_info->nf_type == OpenAPI_nf_type_SMF ?
                &nf_info->smf : &nf_info->mb_smf.served;

            /* Skip expensive checks if no SMF filter is requested */
            smf_info_checked = true;

            /*
             * The MBS sessions an MB-SMF is discovered for (mbs-session-id-list, with area-session-id): the MB-SMF has to
             * serve one of them, with the TAI as that decides.
             * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
             */
            if (nf_info->nf_type == OpenAPI_nf_type_MB_SMF && discovery_option->mbs_session_id_list &&
                    mb_smf_serves_mbs_sessions(&nf_info->mb_smf, discovery_option) == false)
                continue;

            /*
             * Slice (S-NSSAI + DNN) filter. An MbSmfInfo without S-NSSAIs does not restrict them (those of the
             * NFProfile apply). Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.85.
             */
            if (need_smf_slice && (nf_info->nf_type == OpenAPI_nf_type_SMF || served->num_of_slice > 0)) {
                bool slice_ok = false;
                if (discovery_option->num_of_snssais == 0) {
                    slice_ok = ogs_sbi_check_smf_info_slice(nf_instance, served, NULL, discovery_option->dnn);
                } else {
                    for (i = 0; i < discovery_option->num_of_snssais; i++) {
                        if (ogs_sbi_check_smf_info_slice(
                                nf_instance, served,
                                &discovery_option->snssais[i],
                                discovery_option->dnn)) {
                            slice_ok = true;
                            break;
                        }
                    }
                }
                if (slice_ok == false)
                    continue; /* this smfInfo does not match slice */
            }

            /* TAI filter (applied after slice if present); for MBS sessions the TAI was decided with them */
            if (need_smf_tai && !(nf_info->nf_type == OpenAPI_nf_type_MB_SMF && discovery_option->mbs_session_id_list)) {
                if (ogs_sbi_check_smf_info_tai(
                        served,
                        &discovery_option->tai) == false)
                    continue; /* this smfInfo does not match TAI */
            }

            /* If we reached here, all requested filters passed */
            smf_match_found = true;
            break; /* OR logic across smfInfo blocks */
        }

        /*
         * --- MB-UPF ---
         * The MbUpfInfo has the S-NSSAIs with DNNs and the TAIs of an SmfInfo as well (those of the NFProfile apply to an
         * MbUpfInfo without S-NSSAIs); the MB-SMF service area and the PFCP features are its own.
         * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.94 and 6.2.3.2.3.1.
         */
        else if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            ogs_sbi_mb_upf_info_t *mb_upf = &nf_info->mb_upf;
            bool slice_ok = true;

            if ((discovery_option->num_of_snssais || discovery_option->dnn) && mb_upf->served.num_of_slice > 0) {
                slice_ok = false;
                if (discovery_option->num_of_snssais == 0) {
                    slice_ok = ogs_sbi_check_smf_info_slice(nf_instance, &mb_upf->served, NULL, discovery_option->dnn);
                } else {
                    for (i = 0; i < discovery_option->num_of_snssais; i++) {
                        if (ogs_sbi_check_smf_info_slice(nf_instance, &mb_upf->served, &discovery_option->snssais[i],
                                discovery_option->dnn)) {
                            slice_ok = true;
                            break;
                        }
                    }
                }
            }

            mb_upf_checked = true;
            if (slice_ok == false)
                continue;
            if (discovery_option->tai_presence &&
                    ogs_sbi_check_smf_info_tai(&mb_upf->served, &discovery_option->tai) == false)
                continue;
            if (discovery_option->mbsmf_serving_area &&
                    mb_upf_serves_area(mb_upf, discovery_option->mbsmf_serving_area) == false)
                continue;
            if (discovery_option->required_pfcp_features &&
                    pfcp_features_are_supported(discovery_option->required_pfcp_features,
                        mb_upf->supported_pfcp_features) == false)
                continue;

            mb_upf_match_found = true;
            break; /* OR logic across the MbUpfInfo blocks */
        }

        /*
         * --- UPF ---
         * Each UpfInfo is an independent combination of S-NSSAIs with their DNNs, TAIs and the support of the interworking with EPS
         * (iwkEpsInd, false when it is absent): the UPF is found when one of them has what the query asks for.
         * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.1.6.2.2 (NOTE 26) and 6.2.3.2.3.1 (NOTE 3).
         */
        else if (nf_info->nf_type == OpenAPI_nf_type_UPF) {
            ogs_sbi_upf_info_t *upf = &nf_info->upf;
            bool slice_ok = true;

            upf_checked = true;
            if ((discovery_option->num_of_snssais || discovery_option->dnn) && upf->served.num_of_slice > 0) {
                slice_ok = false;
                if (discovery_option->num_of_snssais == 0) {
                    slice_ok = ogs_sbi_check_smf_info_slice(nf_instance, &upf->served, NULL, discovery_option->dnn);
                } else {
                    for (i = 0; i < discovery_option->num_of_snssais; i++) {
                        if (ogs_sbi_check_smf_info_slice(nf_instance, &upf->served, &discovery_option->snssais[i],
                                discovery_option->dnn)) {
                            slice_ok = true;
                            break;
                        }
                    }
                }
            }
            if (slice_ok == false)
                continue;
            if (discovery_option->tai_presence &&
                    ogs_sbi_check_smf_info_tai(&upf->served, &discovery_option->tai) == false)
                continue;
            if (discovery_option->upf_iwk_eps_ind_presence &&
                    (upf->is_iwk_eps_ind && upf->iwk_eps_ind) != discovery_option->upf_iwk_eps_ind)
                continue;

            upf_match_found = true;
            break; /* OR logic across the UpfInfo objects */
        }

        /* Other NF types: no additional checks here */
    }

    /* --------------------------------------------------------------
     * Step 3. Final validation for SMF
     * -------------------------------------------------------------- */
    if ((nf_instance->nf_type == OpenAPI_nf_type_SMF ||
            nf_instance->nf_type == OpenAPI_nf_type_MB_SMF) &&
        smf_info_checked &&
        need_smf_any &&
        smf_match_found == false)
        return false;

    if (nf_instance->nf_type == OpenAPI_nf_type_MB_UPF && mb_upf_checked && mb_upf_match_found == false)
        return false;

    if (nf_instance->nf_type == OpenAPI_nf_type_UPF) {
        if (upf_checked && upf_match_found == false)
            return false;
        /* a UPF with no UpfInfo does not support the interworking with EPS */
        if (!upf_checked && discovery_option->upf_iwk_eps_ind_presence && discovery_option->upf_iwk_eps_ind)
            return false;
    }

    return true;
}

/*
 * The service has to support the supported-features, which the NRF takes only with a single service name.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
 */
static bool nf_service_supports_features(
        ogs_sbi_nf_service_t *nf_service,
        ogs_sbi_discovery_option_t *discovery_option)
{
    uint64_t supported;

    if (discovery_option->num_of_service_names != 1 ||
            !discovery_option->supported_features)
        return true;

    if (!nf_service->supported_features)
        return false;

    supported = ogs_uint64_from_string_hexadecimal(
            nf_service->supported_features);
    if (ogs_errno == EINVAL || ogs_errno == ERANGE)
        return false;

    return (supported & discovery_option->supported_features) ==
        discovery_option->supported_features;
}

bool ogs_sbi_discovery_option_service_names_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    int i;

    ogs_assert(nf_instance);
    ogs_assert(requester_nf_type);
    ogs_assert(discovery_option);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        for (i = 0; i < discovery_option->num_of_service_names; i++) {
            if (nf_service->name &&
                discovery_option->service_names[i] &&
                nf_service->name == discovery_option->service_names[i]) {
                if (ogs_sbi_nf_service_is_allowed_nf_type(
                        nf_service, requester_nf_type) == true &&
                    nf_service_supports_features(
                        nf_service, discovery_option) == true) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool ogs_sbi_discovery_param_serving_plmn_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance)
{
    int i, j;

    ogs_assert(nf_instance);

    /*
     * The PLMN-ID is optional and may not be set.
     *
     * Does not compare if serving PLMN-ID is not set or NF-Instance is not set.
     */
    if (ogs_local_conf()->num_of_serving_plmn_id == 0 ||
            nf_instance->num_of_plmn_id == 0)
        return true;

    for (i = 0; i < nf_instance->num_of_plmn_id; i++) {
        for (j = 0; j < ogs_local_conf()->num_of_serving_plmn_id; j++) {
            if (memcmp(&nf_instance->plmn_id[i],
                        &ogs_local_conf()->serving_plmn_id[j],
                        OGS_PLMN_ID_LEN) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool ogs_sbi_nf_instance_is_discoverable(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_assert(nf_instance);

    return nf_instance->nf_status != OpenAPI_nf_status_SUSPENDED &&
        nf_instance->nf_status != OpenAPI_nf_status_UNDISCOVERABLE;
}

/* The SD values that an ExtSnssai stands for, as intervals: one value, the ranges of sdRanges, or all of them for wildcardSd */
typedef struct sd_interval_s {
    uint32_t start;
    uint32_t end;
} sd_interval_t;

static int s_nssai_intervals(const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *ext, sd_interval_t *interval)
{
    int i, n = 0;

    /*
     * Why: wildcardSd stands for every SD of the SST (the SST without an SD too), sdRanges for the SDs in its ranges, and an
     * ExtSnssai with neither for the one SD it has, so that the S-NSSAI without an SD is not the one with an SD.
     * Basis: 3GPP TS 29.571 V19.8.0, clause 5.4.4.66.
     */
    if (ext && ext->wildcard_sd) {
        interval[0].start = 0;
        interval[0].end = OGS_S_NSSAI_NO_SD_VALUE;
        return 1;
    }
    if (ext && ext->num_of_sd_range) {
        for (i = 0; i < ext->num_of_sd_range && i < OGS_SBI_MAX_NUM_OF_SD_RANGE; i++) {
            if (ext->sd_range[i].start > ext->sd_range[i].end)
                continue;
            interval[n].start = ext->sd_range[i].start;
            interval[n].end = ext->sd_range[i].end;
            n++;
        }
        return n;
    }
    interval[0].start = interval[0].end = s_nssai->sd.v;
    return 1;
}

bool ogs_sbi_snssai_intersect(
        const ogs_s_nssai_t *a, const ogs_sbi_snssai_ext_t *a_ext,
        const ogs_s_nssai_t *b, const ogs_sbi_snssai_ext_t *b_ext,
        ogs_s_nssai_t *out, ogs_sbi_snssai_ext_t *out_ext)
{
    sd_interval_t ia[OGS_SBI_MAX_NUM_OF_SD_RANGE], ib[OGS_SBI_MAX_NUM_OF_SD_RANGE];
    sd_interval_t both[OGS_SBI_MAX_NUM_OF_SD_RANGE * OGS_SBI_MAX_NUM_OF_SD_RANGE], merged[OGS_SBI_MAX_NUM_OF_SD_RANGE];
    int na, nb, nboth = 0, nmerged = 0, i, j;

    ogs_assert(a);
    ogs_assert(b);

    if (out)
        memset(out, 0, sizeof(*out));
    if (out_ext)
        memset(out_ext, 0, sizeof(*out_ext));

    if (a->sst != b->sst)
        return false;

    na = s_nssai_intervals(a, a_ext, ia);
    nb = s_nssai_intervals(b, b_ext, ib);
    for (i = 0; i < na; i++) {
        for (j = 0; j < nb; j++) {
            uint32_t start = ia[i].start > ib[j].start ? ia[i].start : ib[j].start;
            uint32_t end = ia[i].end < ib[j].end ? ia[i].end : ib[j].end;

            if (start <= end) {
                both[nboth].start = start;
                both[nboth].end = end;
                nboth++;
            }
        }
    }
    if (!nboth)
        return false;
    if (!out)
        return true;

    /* the SDs that are in both, in order, with the intervals that touch put together */
    for (i = 1; i < nboth; i++) {
        sd_interval_t one = both[i];

        for (j = i - 1; j >= 0 && both[j].start > one.start; j--)
            both[j + 1] = both[j];
        both[j + 1] = one;
    }
    for (i = 0; i < nboth; i++) {
        if (nmerged && both[i].start <= merged[nmerged - 1].end + 1) {
            if (both[i].end > merged[nmerged - 1].end)
                merged[nmerged - 1].end = both[i].end;
        } else if (nmerged < OGS_SBI_MAX_NUM_OF_SD_RANGE) {
            merged[nmerged++] = both[i];
        } else {
            ogs_warn("The S-NSSAIs have more than %d ranges of SD in common", OGS_SBI_MAX_NUM_OF_SD_RANGE);
            merged[nmerged - 1].end = both[nboth - 1].end;
            break;
        }
    }

    out->sst = a->sst;
    if (nmerged == 1 && merged[0].start == merged[0].end) {
        out->sd.v = merged[0].start;
    } else if (nmerged == 1 && merged[0].start == 0 && merged[0].end == OGS_S_NSSAI_NO_SD_VALUE) {
        out->sd.v = 0;
        if (out_ext)
            out_ext->wildcard_sd = true;
    } else {
        out->sd.v = merged[0].start;
        if (out_ext) {
            for (i = 0; i < nmerged; i++) {
                out_ext->sd_range[i].start = merged[i].start;
                out_ext->sd_range[i].end = merged[i].end;
            }
            out_ext->num_of_sd_range = nmerged;
        }
    }
    return true;
}

bool ogs_sbi_snssai_ext_is_equal(const ogs_sbi_snssai_ext_t *a, const ogs_sbi_snssai_ext_t *b)
{
    int i;

    if (a->wildcard_sd != b->wildcard_sd || a->num_of_sd_range != b->num_of_sd_range)
        return false;
    for (i = 0; i < a->num_of_sd_range; i++)
        if (a->sd_range[i].start != b->sd_range[i].start || a->sd_range[i].end != b->sd_range[i].end)
            return false;
    return true;
}

void ogs_sbi_snssai_ext_parse(
        ogs_s_nssai_t *s_nssai, ogs_sbi_snssai_ext_t *ext, const OpenAPI_ext_snssai_t *ExtSnssai)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(s_nssai);
    ogs_assert(ExtSnssai);

    s_nssai->sst = ExtSnssai->sst;
    s_nssai->sd = ogs_s_nssai_sd_from_string(ExtSnssai->sd);
    if (!ext)
        return;

    memset(ext, 0, sizeof(*ext));
    if (ExtSnssai->is_wildcard_sd && ExtSnssai->wildcard_sd)
        ext->wildcard_sd = true;
    OpenAPI_list_for_each(ExtSnssai->sd_ranges, node) {
        OpenAPI_sd_range_t *SdRange = node->data;

        if (!SdRange || !SdRange->start || !SdRange->end)
            continue;
        if (ext->num_of_sd_range >= OGS_SBI_MAX_NUM_OF_SD_RANGE) {
            ogs_warn("Overflow: sdRanges exceeds %d", OGS_SBI_MAX_NUM_OF_SD_RANGE);
            break;
        }
        ext->sd_range[ext->num_of_sd_range].start = ogs_s_nssai_sd_from_string(SdRange->start).v;
        ext->sd_range[ext->num_of_sd_range].end = ogs_s_nssai_sd_from_string(SdRange->end).v;
        ext->num_of_sd_range++;
    }
}

OpenAPI_ext_snssai_t *ogs_sbi_snssai_ext_build(const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *ext)
{
    OpenAPI_list_t *SdRangeList = NULL;
    int i;

    ogs_assert(s_nssai);

    if (ext && !ext->wildcard_sd && ext->num_of_sd_range) {
        SdRangeList = OpenAPI_list_create();
        ogs_assert(SdRangeList);
        for (i = 0; i < ext->num_of_sd_range; i++) {
            ogs_uint24_t start, end;

            start.v = ext->sd_range[i].start;
            end.v = ext->sd_range[i].end;
            /* an SD that is not a value, the one of "no SD", is written as its 6 hexadecimal digits */
            OpenAPI_list_add(SdRangeList, OpenAPI_sd_range_create(ogs_uint24_to_0string(start), ogs_uint24_to_0string(end)));
        }
    }
    return OpenAPI_ext_snssai_create(s_nssai->sst, ogs_s_nssai_sd_to_string(s_nssai->sd), SdRangeList,
            ext && ext->wildcard_sd ? true : false, ext && ext->wildcard_sd ? true : false);
}

static bool s_nssai_is_in_ext(
        const ogs_s_nssai_t *list, const ogs_sbi_snssai_ext_t *list_ext, int num,
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext)
{
    int i;

    for (i = 0; i < num; i++)
        if (ogs_sbi_snssai_intersect(&list[i], list_ext ? &list_ext[i] : NULL, s_nssai, s_nssai_ext, NULL, NULL))
            return true;
    return false;
}

static bool plmn_is_in(const ogs_plmn_id_t *list, int num, const ogs_plmn_id_t *plmn_id)
{
    int i;

    for (i = 0; i < num; i++)
        if (memcmp(&list[i], plmn_id, OGS_PLMN_ID_LEN) == 0)
            return true;
    return false;
}

static bool serves_s_nssai_with_lists(
        ogs_sbi_nf_instance_t *nf_instance,
        const ogs_sbi_plmn_snssai_t *per_plmn, int num_of_per_plmn,
        const ogs_s_nssai_t *list, const ogs_sbi_snssai_ext_t *list_ext, int num_of_list,
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext, const ogs_plmn_id_t *plmn_id)
{
    int i;

    /* the perPlmnSnssaiList overrides the sNssais */
    if (num_of_per_plmn) {
        for (i = 0; i < num_of_per_plmn; i++) {
            const ogs_sbi_plmn_snssai_t *entry = &per_plmn[i];

            if (plmn_id && memcmp(&entry->plmn_id, plmn_id, OGS_PLMN_ID_LEN) != 0)
                continue;
            if (s_nssai_is_in_ext(entry->s_nssai, entry->s_nssai_ext, entry->num_of_s_nssai, s_nssai, s_nssai_ext))
                return true;
        }
        return false;
    }

    /* the sNssais are those of every PLMN of the NF; an NF without a plmnList is one of the PLMN of the NRF */
    if (plmn_id) {
        if (nf_instance->num_of_plmn_id) {
            if (!plmn_is_in(nf_instance->plmn_id, nf_instance->num_of_plmn_id, plmn_id))
                return false;
        } else if (ogs_local_conf()->num_of_serving_plmn_id &&
                !plmn_is_in(ogs_local_conf()->serving_plmn_id, ogs_local_conf()->num_of_serving_plmn_id, plmn_id)) {
            return false;
        }
    }

    /* the NF can serve any S-NSSAI when it gave neither list */
    return num_of_list == 0 || s_nssai_is_in_ext(list, list_ext, num_of_list, s_nssai, s_nssai_ext);
}

bool ogs_sbi_nf_instance_serves_s_nssai_ext(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext,
        const ogs_plmn_id_t *plmn_id)
{
    ogs_assert(nf_instance);
    ogs_assert(s_nssai);

    return serves_s_nssai_with_lists(nf_instance, nf_instance->per_plmn_snssai, nf_instance->num_of_per_plmn_snssai,
            nf_instance->s_nssai, nf_instance->s_nssai_ext, nf_instance->num_of_s_nssai, s_nssai, s_nssai_ext, plmn_id);
}

bool ogs_sbi_nf_instance_serves_s_nssai(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_s_nssai_t *s_nssai, const ogs_plmn_id_t *plmn_id)
{
    return ogs_sbi_nf_instance_serves_s_nssai_ext(nf_instance, s_nssai, NULL, plmn_id);
}

bool ogs_sbi_nf_service_serves_s_nssai_ext(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_service_t *nf_service,
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext, const ogs_plmn_id_t *plmn_id)
{
    ogs_assert(nf_instance);
    ogs_assert(nf_service);
    ogs_assert(s_nssai);

    /*
     * Why: the S-NSSAIs of the NF service prevail over those of the NF instance, and its perPlmnSnssaiList overrides its sNssais.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.3.
     */
    if (nf_service->num_of_per_plmn_snssai)
        return serves_s_nssai_with_lists(nf_instance, nf_service->per_plmn_snssai, nf_service->num_of_per_plmn_snssai,
                NULL, NULL, 0, s_nssai, s_nssai_ext, plmn_id);
    if (nf_service->num_of_s_nssai)
        return serves_s_nssai_with_lists(nf_instance, NULL, 0, nf_service->s_nssai, nf_service->s_nssai_ext,
                nf_service->num_of_s_nssai, s_nssai, s_nssai_ext, plmn_id);
    return ogs_sbi_nf_instance_serves_s_nssai_ext(nf_instance, s_nssai, s_nssai_ext, plmn_id);
}

/* The NF service is one that the query is about: any when it has no service-names, else one of those */
static bool nf_service_is_asked_for(ogs_sbi_nf_service_t *nf_service, const ogs_sbi_discovery_option_t *discovery_option)
{
    int i;

    if (!discovery_option || !discovery_option->num_of_service_names)
        return true;
    for (i = 0; i < discovery_option->num_of_service_names; i++)
        if (nf_service->name == discovery_option->service_names[i])
            return true;
    return false;
}

/*
 * The NF (service) instance supports the S-NSSAI in the PLMN: one of the NF services that the query is about does, with the S-NSSAIs
 * of the NF instance for a service that has none of its own; an NF instance without NF services, by its own.
 */
static bool nf_serves_s_nssai(
        ogs_sbi_nf_instance_t *nf_instance, const ogs_sbi_discovery_option_t *discovery_option,
        const ogs_s_nssai_t *s_nssai, const ogs_sbi_snssai_ext_t *s_nssai_ext, const ogs_plmn_id_t *plmn_id)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    bool any = false;

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (!nf_service_is_asked_for(nf_service, discovery_option))
            continue;
        any = true;
        if (ogs_sbi_nf_service_serves_s_nssai_ext(nf_instance, nf_service, s_nssai, s_nssai_ext, plmn_id))
            return true;
    }
    return any ? false : ogs_sbi_nf_instance_serves_s_nssai_ext(nf_instance, s_nssai, s_nssai_ext, plmn_id);
}

bool ogs_sbi_discovery_option_snssais_is_matched(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *discovery_option)
{
    int i, j;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    for (i = 0; i < discovery_option->num_of_snssais; i++) {
        /* the PLMNs of target-plmn-list; the NRF assumes any of the PLMNs it supports when the query has none */
        if (!discovery_option->num_of_target_plmn_list) {
            if (nf_serves_s_nssai(nf_instance, discovery_option, &discovery_option->snssais[i], NULL, NULL))
                return true;
            continue;
        }
        for (j = 0; j < discovery_option->num_of_target_plmn_list; j++)
            if (nf_serves_s_nssai(
                        nf_instance, discovery_option, &discovery_option->snssais[i], NULL, &discovery_option->target_plmn_list[j]))
                return true;
    }
    return false;
}

bool ogs_sbi_discovery_option_plmn_specific_snssai_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *discovery_option)
{
    int i, j;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    for (i = 0; i < discovery_option->num_of_plmn_specific_snssai_list; i++) {
        const ogs_sbi_plmn_snssai_t *entry = &discovery_option->plmn_specific_snssai_list[i];

        for (j = 0; j < entry->num_of_s_nssai; j++)
            if (nf_serves_s_nssai(nf_instance, discovery_option, &entry->s_nssai[j], &entry->s_nssai_ext[j], &entry->plmn_id))
                return true;
    }
    return false;
}

/*
 * The pattern (the regular expression of allowedNfDomains) is found in the FQDN of the requester. The pattern is read as a POSIX
 * extended regular expression, which is the ECMA-262 dialect for the patterns of a domain name (anchors, classes, groups, alternation).
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
 */
static bool nf_domain_pattern_is_found(const char *pattern, const char *fqdn)
{
    regex_t re;
    bool found;

    if (!ogs_sbi_pattern_is_cheap(pattern) ||
            regcomp(&re, pattern, REG_EXTENDED | REG_NOSUB | REG_ICASE) != 0) {
        ogs_error("allowedNfDomains [%.256s] is not a regular expression, or is too large", pattern);
        return false;
    }
    found = regexec(&re, fqdn, 0, NULL, 0) == 0;
    regfree(&re);
    return found;
}

/*
 * Why: the profile of an NF limits the PLMNs, the NF types, the NF domains and the slices that may discover it, and the NRF returns it
 * to those only; an attribute of the NF service prevails over the one of the profile, and the profile applies to a service that has
 * none (the PLMNs of the profile are allowed to a service that has allowedPlmns).
 * Basis: 3GPP TS 29.510 V19.8.0, clauses 6.2.3.2.3.1 and 6.1.6.2.3, NOTE 5.
 */
static bool requester_is_authorized(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_service_t *nf_service,
        OpenAPI_nf_type_e requester_nf_type, ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_instance_t *requester = NULL;
    const char *fqdn = NULL;
    const ogs_plmn_id_t *plmn_list = NULL;
    const ogs_plmn_id_t *allowed_plmn = nf_instance->allowed_plmn;
    int num_of_allowed_plmn = nf_instance->num_of_allowed_plmn;
    char **allowed_nf_domain = nf_instance->allowed_nf_domain;
    int num_of_allowed_nf_domain = nf_instance->num_of_allowed_nf_domain;
    const ogs_s_nssai_t *allowed_nssai = nf_instance->allowed_nssai;
    const ogs_sbi_snssai_ext_t *allowed_nssai_ext = nf_instance->allowed_nssai_ext;
    int num_of_allowed_nssai = nf_instance->num_of_allowed_nssai;
    const OpenAPI_nf_type_e *allowed_nf_type = nf_instance->allowed_nf_type;
    int num_of_allowed_nf_type = nf_instance->num_of_allowed_nf_type;
    bool service_plmns = false;
    int num_of_plmn = 0, i, j;
    bool same_plmn = true;

    if (nf_service) {
        if (nf_service->num_of_allowed_plmn) {
            allowed_plmn = nf_service->allowed_plmn;
            num_of_allowed_plmn = nf_service->num_of_allowed_plmn;
            service_plmns = true;
        }
        if (nf_service->num_of_allowed_nf_domain) {
            allowed_nf_domain = nf_service->allowed_nf_domain;
            num_of_allowed_nf_domain = nf_service->num_of_allowed_nf_domain;
        }
        if (nf_service->num_of_allowed_nssai) {
            allowed_nssai = nf_service->allowed_nssai;
            allowed_nssai_ext = nf_service->allowed_nssai_ext;
            num_of_allowed_nssai = nf_service->num_of_allowed_nssai;
        }
        if (nf_service->num_of_allowed_nf_type) {
            allowed_nf_type = nf_service->allowed_nf_type;
            num_of_allowed_nf_type = nf_service->num_of_allowed_nf_type;
        }
    }

    /* the type of the NF that may access the NF (the requester gives its type) */
    if (requester_nf_type && num_of_allowed_nf_type) {
        bool allowed = false;

        for (i = 0; i < num_of_allowed_nf_type; i++)
            if (allowed_nf_type[i] == requester_nf_type)
                allowed = true;
        if (!allowed)
            return false;
    }

    if (discovery_option && discovery_option->requester_nf_instance_id)
        requester = ogs_sbi_nf_instance_find(discovery_option->requester_nf_instance_id);

    /* the PLMNs of the requester: those of the query, else those of the NRF */
    if (discovery_option && discovery_option->num_of_requester_plmn_list) {
        plmn_list = discovery_option->requester_plmn_list;
        num_of_plmn = discovery_option->num_of_requester_plmn_list;
        same_plmn = false;
        for (i = 0; i < num_of_plmn; i++)
            if (!ogs_local_conf()->num_of_serving_plmn_id ||
                    plmn_is_in(ogs_local_conf()->serving_plmn_id, ogs_local_conf()->num_of_serving_plmn_id, &plmn_list[i]))
                same_plmn = true;
    } else {
        plmn_list = ogs_local_conf()->serving_plmn_id;
        num_of_plmn = ogs_local_conf()->num_of_serving_plmn_id;
    }

    /* the PLMNs that may access the NF (the PLMNs of the profile too, for a service that has allowedPlmns) */
    if (num_of_allowed_plmn) {
        bool allowed = false;

        for (i = 0; i < num_of_plmn; i++) {
            if (plmn_is_in(allowed_plmn, num_of_allowed_plmn, &plmn_list[i]))
                allowed = true;
            if (service_plmns) {
                if (nf_instance->num_of_plmn_id ?
                        plmn_is_in(nf_instance->plmn_id, nf_instance->num_of_plmn_id, &plmn_list[i]) :
                        (!ogs_local_conf()->num_of_serving_plmn_id ||
                         plmn_is_in(ogs_local_conf()->serving_plmn_id, ogs_local_conf()->num_of_serving_plmn_id, &plmn_list[i])))
                    allowed = true;
            }
        }
        if (!allowed)
            return false;
    }

    /*
     * The NF domains that may access the NF: the FQDN of the requester of the query, else the one it registered; a requester of
     * another PLMN has no domain among those of the PLMN of the NRF (the IE is ignored when it comes from another PLMN).
     */
    if (num_of_allowed_nf_domain) {
        bool allowed = false;

        if (same_plmn) {
            fqdn = discovery_option ? discovery_option->requester_nf_instance_fqdn : NULL;
            if (!fqdn && requester)
                fqdn = requester->fqdn;
        }
        if (!fqdn)
            return false;
        for (i = 0; i < num_of_allowed_nf_domain; i++)
            if (nf_domain_pattern_is_found(allowed_nf_domain[i], fqdn))
                allowed = true;
        if (!allowed)
            return false;
    }

    /* the slices that may access the NF, when the requester gave its slices (a query without them is left to the S-NSSAIs of the query) */
    if (num_of_allowed_nssai && discovery_option &&
            (discovery_option->num_of_requester_snssais || discovery_option->num_of_requester_plmn_specific_snssai_list)) {
        bool allowed = false;

        for (i = 0; i < discovery_option->num_of_requester_snssais; i++)
            if (s_nssai_is_in_ext(allowed_nssai, allowed_nssai_ext, num_of_allowed_nssai,
                        &discovery_option->requester_snssais[i], &discovery_option->requester_snssais_ext[i]))
                allowed = true;
        for (i = 0; i < discovery_option->num_of_requester_plmn_specific_snssai_list; i++) {
            const ogs_sbi_plmn_snssai_t *entry = &discovery_option->requester_plmn_specific_snssai_list[i];

            if (num_of_allowed_plmn && !plmn_is_in(allowed_plmn, num_of_allowed_plmn, &entry->plmn_id))
                continue;
            for (j = 0; j < entry->num_of_s_nssai; j++)
                if (s_nssai_is_in_ext(allowed_nssai, allowed_nssai_ext, num_of_allowed_nssai,
                            &entry->s_nssai[j], &entry->s_nssai_ext[j]))
                    allowed = true;
        }
        if (!allowed)
            return false;
    }

    return true;
}

bool ogs_sbi_discovery_option_requester_is_authorized(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(nf_instance);

    return requester_is_authorized(nf_instance, NULL, OpenAPI_nf_type_NULL, discovery_option);
}

bool ogs_sbi_nf_service_requester_is_authorized(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_nf_service_t *nf_service,
        OpenAPI_nf_type_e requester_nf_type, ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(nf_instance);
    ogs_assert(nf_service);

    return requester_is_authorized(nf_instance, nf_service, requester_nf_type, discovery_option);
}

bool ogs_sbi_nf_instance_allows_requester(
        ogs_sbi_nf_instance_t *nf_instance, OpenAPI_nf_type_e requester_nf_type, ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    bool any = false;

    ogs_assert(nf_instance);

    /*
     * Why: a profile is returned when it includes at least one NF service that allows the requester, one that the query asks for.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.2.3.2.3.1.
     */
    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (!nf_service_is_asked_for(nf_service, discovery_option))
            continue;
        any = true;
        if (requester_is_authorized(nf_instance, nf_service, requester_nf_type, discovery_option))
            return true;
    }
    return any ? false : requester_is_authorized(nf_instance, NULL, requester_nf_type, discovery_option);
}

bool ogs_sbi_discovery_option_requester_plmn_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option)
{
    int i, j;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    for (i = 0; i < nf_instance->num_of_plmn_id; i++) {
        for (j = 0; j < discovery_option->num_of_requester_plmn_list; j++) {
            if (memcmp(&nf_instance->plmn_id[i],
                       &discovery_option->requester_plmn_list[j],
                       OGS_PLMN_ID_LEN) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool ogs_sbi_discovery_option_target_plmn_list_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option)
{
    int i, j;

    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    /*
     * BUG FIX (code-derived, source-derived basis below): TS 29.510 V18.11.0's own NFProfile
     * plmnList field description: "If neither the plmnList IE nor the snpnList IE are provided,
     * PLMN ID(s) of the PLMN of the NRF are assumed for the NF." An NF that registered with no
     * plmnList at all (nf_instance->num_of_plmn_id == 0) must therefore be treated as belonging to
     * the NRF's own configured PLMN, not as matching nothing.
     * ogs_sbi_discovery_param_serving_plmn_list_is_matched() (this file) already implements this
     * exact fallback for the target-plmn-list-ABSENT case (see its own comment, quoting the same
     * clause for target-plmn-list itself); this function, used when target-plmn-list IS present,
     * had no equivalent, so a same-PLMN NF with no registered plmnList was wrongly excluded from
     * every target-plmn-list-filtered discovery, regardless of whether its PLMN was in fact the
     * one requested.
     */
    if (nf_instance->num_of_plmn_id == 0) {
        if (ogs_local_conf()->num_of_serving_plmn_id == 0)
            return true; /* nothing configured to assume either; do not filter this NF out */
        for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
            for (j = 0; j < discovery_option->num_of_target_plmn_list; j++) {
                if (memcmp(&ogs_local_conf()->serving_plmn_id[i],
                           &discovery_option->target_plmn_list[j],
                           OGS_PLMN_ID_LEN) == 0) {
                    return true;
                }
            }
        }
        return false;
    }

    for (i = 0; i < nf_instance->num_of_plmn_id; i++) {
        for (j = 0; j < discovery_option->num_of_target_plmn_list; j++) {
            if (memcmp(&nf_instance->plmn_id[i],
                       &discovery_option->target_plmn_list[j],
                       OGS_PLMN_ID_LEN) == 0) {
                return true;
            }
        }
    }
    return false;
}

bool ogs_sbi_discovery_option_hnrf_uri_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(nf_instance);
    ogs_assert(discovery_option);

    if (nf_instance->hnrf_uri == NULL && discovery_option->hnrf_uri == NULL)
        return true;
    else if (nf_instance->hnrf_uri == NULL ||
            discovery_option->hnrf_uri == NULL)
        return false;

    return ogs_strcasecmp(nf_instance->hnrf_uri,
            discovery_option->hnrf_uri) == 0;
}

bool ogs_sbi_discovery_param_is_matched(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_nf_type_e target_nf_type,
        OpenAPI_nf_type_e requester_nf_type,
        ogs_sbi_discovery_option_t *discovery_option)
{
    ogs_assert(nf_instance);
    ogs_assert(target_nf_type);
    ogs_assert(requester_nf_type);

    if (NF_INSTANCE_EXCLUDED_FROM_DISCOVERY(nf_instance))
        return false;

    /*
     * Only NF instances of the target NF type satisfy the filter criteria.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 5.3.2.2.2.
     */
    if (nf_instance->nf_type != target_nf_type)
        return false;

    /*
     * For the same PLMN, The target-plmn-list may not be included
     * in discovery request.
     *
     * If the Serving PLMN needs to be discovered, but the target-plmn-list
     * is not included, the NF of the Home PLMN can be discovered.
     *
     * To avoid this situation, if the target-plmn-list is not included
     * and the serving PLMN is known, it is compared first.
     *
     * Refer to the following standard for this issue.
     *
     * TS29.510
     * 6.2 Nnrf_NFDiscovery Service API
     * 6.2.3 Resources
     * Table 6.2.3.2.3.1-1: URI query parameters supported
     * by the GET method on this resource
     *
     * NAME: target-plmn-list
     * Data type: array(PlmnId)
     * P: C
     * Cardinality: 1..N
     *
     * This IE shall be included when NF services in a different PLMN,
     * or NF services of specific PLMN ID(s) in a same PLMN
     * comprising multiple PLMN IDs, need to be discovered.
     * When included, this IE shall contain the PLMN ID of the target NF.
     * If more than one PLMN ID is included, NFs from any PLMN ID present
     * in the list matches the query parameter. This IE shall also
     * be included in SNPN scenarios, when the entity owning
     * the subscription, the Credentials Holder
     * (see clause 5.30.2.9 in 3GPP TS 23.501 [2]) is a PLMN.
     *
     * For inter-PLMN service discovery, at most 1 PLMN ID shall
     * be included in the list; it shall be included
     * in the service discovery from the NF in the source PLMN sent
     * to the NRF in the same PLMN, while it may be absent
     * in the service discovery request sent from the source NRF
     * to the target NRF. In such case, if the NRF receives more than
     * 1 PLMN ID, it shall only consider the first element of the array,
     * and ignore the rest.
     */
    if (!discovery_option || !discovery_option->num_of_target_plmn_list) {
        if (ogs_sbi_discovery_param_serving_plmn_list_is_matched(
                nf_instance) == false)
            return false;
    }

    if (discovery_option) {
        if (ogs_sbi_discovery_option_is_matched(
            nf_instance, requester_nf_type, discovery_option) == false)
        return false;
    }

    return true;
}

void ogs_sbi_client_associate(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_client_t *client = NULL;

    ogs_assert(nf_instance);

    client = nf_instance_find_client(nf_instance);
    if (client) {
        ogs_info("[%s] NFInstance associated [%s]",
                nf_instance->nf_type ?
                    OpenAPI_nf_type_ToString(nf_instance->nf_type) : "NULL",
                nf_instance->id);

        OGS_SBI_SETUP_CLIENT(nf_instance, client);
    }

    nf_service_associate_client_all(nf_instance);
}

bool nf_instance_has_usable_client(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_assert(nf_instance);

    /* Instance-level client */
    if (NF_INSTANCE_CLIENT(nf_instance))
        return true;

    /* Service-level clients */
    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->client)
            return true;
    }

    return false;
}

int ogs_sbi_default_client_port(OpenAPI_uri_scheme_e scheme)
{
    if (scheme == OpenAPI_uri_scheme_NULL)
        scheme = ogs_sbi_self()->tls.client.scheme;

    return scheme == OpenAPI_uri_scheme_https ?
            OGS_SBI_HTTPS_PORT : OGS_SBI_HTTP_PORT;
}

ogs_sbi_client_t *ogs_sbi_client_find_by_service_name(
        ogs_sbi_nf_instance_t *nf_instance, char *name, char *version)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;
    int i;

    ogs_assert(nf_instance);
    ogs_assert(name);
    ogs_assert(version);

    service_name = OpenAPI_service_name_FromString(name);
    if (!service_name) {
        ogs_error("Invalid service-name[%s]", name);
        return NULL;
    }

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        ogs_assert(nf_service->name);
        if (nf_service->name == service_name) {
            for (i = 0; i < nf_service->num_of_version; i++) {
                if (strcmp(nf_service->version[i].in_uri, version) == 0) {
                    return nf_service->client;
                }
            }
        }
    }

    return NULL;
}

ogs_sbi_client_t *ogs_sbi_client_find_by_service(
        ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name)
{
    ogs_sbi_nf_service_t *nf_service = NULL;

    ogs_assert(nf_instance);
    ogs_assert(service_name);

    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->name == service_name)
            return nf_service->client;
    }

    return NULL;
}

void ogs_sbi_object_free(ogs_sbi_object_t *sbi_object)
{
    int i;

    ogs_assert(sbi_object);

    if (ogs_list_count(&sbi_object->xact_list)) {
        ogs_sbi_xact_t *xact = NULL; \
        ogs_error("SBI running [%d]", ogs_list_count(&sbi_object->xact_list));
        ogs_list_for_each(&sbi_object->xact_list, xact)
            OGS_SBI_XACT_LOG(xact);
    }

    for (i = 0; i < OGS_SBI_MAX_NUM_OF_SERVICE_NAME; i++) {
        if (sbi_object->service_name_array[i].nf_instance_id)
            ogs_free(sbi_object->service_name_array[i].nf_instance_id);
    }
    for (i = 0; i < OGS_SBI_MAX_NUM_OF_NF_TYPE; i++) {
        if (sbi_object->nf_type_array[i].nf_instance_id)
            ogs_free(sbi_object->nf_type_array[i].nf_instance_id);
    }
    if (sbi_object->home_nsmf_pdusession.nf_instance_id)
        ogs_free(sbi_object->home_nsmf_pdusession.nf_instance_id);
}

ogs_sbi_xact_t *ogs_sbi_xact_add(
        ogs_pool_id_t sbi_object_id,
        ogs_sbi_object_t *sbi_object,
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_build_f build, void *context, void *data)
{
    ogs_sbi_xact_t *xact = NULL;

    ogs_assert(sbi_object);

    ogs_pool_id_calloc(&xact_pool, &xact);
    if (!xact) {
        ogs_error("ogs_pool_id_calloc() failed");
        return NULL;
    }

    xact->sbi_object_id = sbi_object_id;
    xact->sbi_object = sbi_object;
    xact->service_name = service_name;
    xact->requester_nf_type = NF_INSTANCE_TYPE(ogs_sbi_self()->nf_instance);
    ogs_assert(xact->requester_nf_type);

    /*
     * Insert one service-name in the discovery option in the function below.
     *
     * - ogs_sbi_xact_add()
     * - ogs_sbi_send_notification_request()
     */
    if (!discovery_option) {
        discovery_option = ogs_sbi_discovery_option_new();
        ogs_assert(discovery_option);

        /* ALWAYS add Service-MAP to requester-features in Discovery Option */
        OGS_SBI_FEATURES_SET(discovery_option->requester_features,
                OGS_SBI_NNRF_DISC_SERVICE_MAP);
    }

    if (!discovery_option->num_of_service_names) {
        ogs_sbi_discovery_option_add_service_names(
                discovery_option, service_name);
    }
    xact->discovery_option = discovery_option;

    xact->t_response = ogs_timer_add(
            ogs_app()->timer_mgr, ogs_timer_sbi_client_wait_expire,
            OGS_UINT_TO_POINTER(xact->id));
    if (!xact->t_response) {
        ogs_error("ogs_timer_add() failed");

        if (xact->discovery_option)
            ogs_sbi_discovery_option_free(xact->discovery_option);
        ogs_pool_id_free(&xact_pool, xact);

        return NULL;
    }

    ogs_timer_start(xact->t_response,
            ogs_local_conf()->time.message.sbi.client_wait_duration);

    if (build) {
        xact->request = (*build)(context, data);
        if (!xact->request) {
            ogs_error("SBI build failed");

            if (xact->discovery_option)
                ogs_sbi_discovery_option_free(xact->discovery_option);

            ogs_timer_delete(xact->t_response);
            ogs_pool_id_free(&xact_pool, xact);

            return NULL;
        }
        if (!xact->request->h.uri) {
            const char *service_name = NULL;

            ogs_assert(xact->service_name);
            service_name = OpenAPI_service_name_ToString(xact->service_name);
            ogs_assert(service_name);
            ogs_assert(xact->request->h.service.name);

            /*
             * Make sure the service matches
             * between discover and build functions:
             *
             * DISCOVER : amf_ue_sbi_discover_and_send(
             *              OGS_SBI_SERVICE_TYPE_NPCF_AM_POLICY_CONTROL,
             * BUILD    : amf_npcf_am_policy_control_build_create()
             *            message.h.service.name =
             *              (char *)OGS_SBI_SERVICE_NAME_NPCF_AM_POLICY_CONTROL;
             */

            if (strcmp(service_name, xact->request->h.service.name) != 0) {
                ogs_fatal("[%s:%d] is not the same with [%s]",
                            service_name, xact->service_name,
                            xact->request->h.service.name);
                ogs_assert_if_reached();
            }
        }
    }

    ogs_list_add(&sbi_object->xact_list, xact);

    return xact;
}

void ogs_sbi_xact_remove(ogs_sbi_xact_t *xact)
{
    ogs_sbi_object_t *sbi_object = NULL;

    ogs_assert(xact);

    sbi_object = xact->sbi_object;
    ogs_assert(sbi_object);

    if (xact->discovery_option)
        ogs_sbi_discovery_option_free(xact->discovery_option);

    ogs_assert(xact->t_response);
    ogs_timer_delete(xact->t_response);

    if (xact->request)
        ogs_sbi_request_free(xact->request);

    if (xact->target_apiroot)
        ogs_free(xact->target_apiroot);
    if (xact->selected_nf_instance_id)
        ogs_free(xact->selected_nf_instance_id);
    if (xact->asked_nf_instance_id) {
        int i;

        for (i = 0; i < xact->num_of_asked_nf_instance_id; i++)
            ogs_free(xact->asked_nf_instance_id[i]);
        ogs_free(xact->asked_nf_instance_id);
    }

    /*
     * Detach from the originating stream's xact_list, if attached.
     *
     * Two paths reach here:
     *
     *   (a) Normal completion: a response arrived (or the send
     *       failed early) and the NF calls ogs_sbi_xact_remove().
     *       xact_detach() unlinks via the cached to_stream_list
     *       head in O(1), no stream lookup needed.
     *
     *   (b) Stream close: stream_remove_xact_all() (or its MHD
     *       counterpart) walks the stream's xact_list and calls
     *       ogs_sbi_xact_remove() on each entry. This detach runs
     *       first and unlinks the node before the for_each_safe
     *       iterator advances; the iterator's cached "next" pointer
     *       keeps the loop sound.
     *
     * Idempotent for transactions that never had an inbound stream
     * (NRF discovery initiated by the NF itself, status
     * notifications): to_stream_list stays NULL and the helper is
     * a no-op.
     */
    ogs_sbi_server_detach_xact(xact);

    /*
     * Release optional user context attached to the transaction.
     * The transaction owns this memory and is responsible for
     * freeing it when the transaction is destroyed.
     */
    if (xact->user_data) {
        if (xact->user_data_free)
            xact->user_data_free(xact->user_data);
    }

    ogs_list_remove(&sbi_object->xact_list, xact);
    ogs_pool_id_free(&xact_pool, xact);
}

void ogs_sbi_xact_remove_all(ogs_sbi_object_t *sbi_object)
{
    ogs_sbi_xact_t *xact = NULL, *next_xact = NULL;

    ogs_assert(sbi_object);

    ogs_list_for_each_safe(&sbi_object->xact_list, next_xact, xact)
        ogs_sbi_xact_remove(xact);
}

ogs_sbi_xact_t *ogs_sbi_xact_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&xact_pool, id);
}

ogs_sbi_subscription_spec_t *ogs_sbi_subscription_spec_add(
        OpenAPI_nf_type_e nf_type, const OpenAPI_service_name_e service_name)
{
    ogs_sbi_subscription_spec_t *subscription_spec = NULL;

    /* Issue #2630 : The format of subscrCond is invalid. Must be 'oneOf'. */
    ogs_assert(!nf_type || !service_name);

    ogs_pool_alloc(&subscription_spec_pool, &subscription_spec);
    ogs_assert(subscription_spec);
    memset(subscription_spec, 0, sizeof(ogs_sbi_subscription_spec_t));

    if (nf_type)
        subscription_spec->subscr_cond.nf_type = nf_type;
    else if (service_name)
        subscription_spec->subscr_cond.service_name = service_name;
    else {
        ogs_fatal("SubscrCond must be 'oneOf'.");
        ogs_assert_if_reached();
    }

    ogs_list_add(&ogs_sbi_self()->subscription_spec_list, subscription_spec);

    return subscription_spec;
}

void ogs_sbi_subscription_spec_remove(
        ogs_sbi_subscription_spec_t *subscription_spec)
{
    ogs_assert(subscription_spec);

    ogs_list_remove(&ogs_sbi_self()->subscription_spec_list, subscription_spec);

    ogs_pool_free(&subscription_spec_pool, subscription_spec);
}

void ogs_sbi_subscription_spec_remove_all(void)
{
    ogs_sbi_subscription_spec_t *subscription_spec = NULL;
    ogs_sbi_subscription_spec_t *next_subscription_spec = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->subscription_spec_list,
            next_subscription_spec, subscription_spec)
        ogs_sbi_subscription_spec_remove(subscription_spec);
}

ogs_sbi_subscription_data_t *ogs_sbi_subscription_data_add(void)
{
    ogs_sbi_subscription_data_t *subscription_data = NULL;

    ogs_pool_alloc(&subscription_data_pool, &subscription_data);
    if (!subscription_data) {
        ogs_error("OVERFLOW subscription_data_pool [pool:%llu]",
                (unsigned long long)ogs_app()->pool.subscription);
        return NULL;
    }

    memset(subscription_data, 0, sizeof(ogs_sbi_subscription_data_t));

    ogs_list_add(&ogs_sbi_self()->subscription_data_list, subscription_data);

    return subscription_data;
}

void ogs_sbi_subscription_data_set_resource_uri(
        ogs_sbi_subscription_data_t *subscription_data, char *resource_uri)
{
    ogs_assert(subscription_data);
    ogs_assert(resource_uri);

    if (subscription_data->resource_uri)
        ogs_free(subscription_data->resource_uri);
    subscription_data->resource_uri = ogs_strdup(resource_uri);
    ogs_assert(subscription_data->resource_uri);
}

void ogs_sbi_subscription_data_set_id(
        ogs_sbi_subscription_data_t *subscription_data, char *id)
{
    ogs_assert(subscription_data);
    ogs_assert(id);

    if (subscription_data->id)
        ogs_free(subscription_data->id);
    subscription_data->id = ogs_strdup(id);
    ogs_assert(subscription_data->id);
}

void ogs_sbi_subscription_data_remove(
        ogs_sbi_subscription_data_t *subscription_data)
{
    ogs_assert(subscription_data);

    ogs_list_remove(&ogs_sbi_self()->subscription_data_list, subscription_data);

    if (subscription_data->id)
        ogs_free(subscription_data->id);

    if (subscription_data->notification_uri)
        ogs_free(subscription_data->notification_uri);

    if (subscription_data->resource_uri)
        ogs_free(subscription_data->resource_uri);

    if (subscription_data->req_nf_instance_id)
        ogs_free(subscription_data->req_nf_instance_id);

    if (subscription_data->requester)
        ogs_sbi_discovery_option_free(subscription_data->requester);

    if (subscription_data->subscr_cond.nf_instance_id)
        ogs_free(subscription_data->subscr_cond.nf_instance_id);

    if (subscription_data->t_validity)
        ogs_timer_delete(subscription_data->t_validity);

    if (subscription_data->t_patch)
        ogs_timer_delete(subscription_data->t_patch);

    if (subscription_data->client)
        ogs_sbi_client_remove(subscription_data->client);

    ogs_pool_free(&subscription_data_pool, subscription_data);
}

void ogs_sbi_subscription_data_remove_all_by_nf_instance_id(
        char *nf_instance_id)
{
    ogs_sbi_subscription_data_t *subscription_data = NULL;
    ogs_sbi_subscription_data_t *next_subscription_data = NULL;

    ogs_assert(nf_instance_id);

    ogs_list_for_each_safe(&ogs_sbi_self()->subscription_data_list,
            next_subscription_data, subscription_data) {
        if (subscription_data->req_nf_instance_id &&
            strcmp(subscription_data->req_nf_instance_id,
                nf_instance_id) == 0) {
            ogs_sbi_subscription_data_remove(subscription_data);
        }
    }
}

/*
 * Send DELETE requests to NRF for all subscriptions belonging
 * to the given NF instance before re-registration.
 *
 * This prevents subscription accumulation during repeated
 * re-registration loops (e.g., heartbeat flapping).
 *
 * IMPORTANT:
 * Local subscription_data MUST NOT be removed here.
 * Cleanup is performed asynchronously in the unsubscribe
 * response handler once NRF confirms deletion.
 */
void ogs_sbi_subscription_data_delete_and_remove_all_by_nf_instance_id(
        const char *nf_instance_id)
{
    ogs_sbi_subscription_data_t *subscription_data = NULL;

    ogs_assert(nf_instance_id);

    ogs_list_for_each(
            &ogs_sbi_self()->subscription_data_list, subscription_data) {

        if (!subscription_data->id) {
            ogs_error("Skip subscription delete: id is NULL");
            continue;
        }

        if (!subscription_data->req_nf_instance_id) {
            ogs_error("Skip subscription delete: req_nf_instance_id is NULL");
            continue;
        }

        if (!subscription_data->resource_uri) {
            ogs_error("Skip subscription delete: resource_uri is NULL");
            continue;
        }

        if (strcmp(subscription_data->req_nf_instance_id,
                   nf_instance_id) != 0) {
            ogs_error("Skip subscription delete: nf_instance_id mismatch "
                  "[target:%s, current:%s]",
                  subscription_data->req_nf_instance_id, nf_instance_id);
            continue;
        }

        /*
         * Prevent duplicate DELETE transmissions.
         * (Simple guard using existing state field or flag placeholder)
         */
        if (subscription_data->flags & OGS_SBI_SUBSCRIPTION_DELETE_SENT) {
            ogs_debug("[%s] Skip subscription delete: DELETE already sent",
                    subscription_data->id);
            continue;
        }

        subscription_data->flags |= OGS_SBI_SUBSCRIPTION_DELETE_SENT;

        /*
         * If we have a subscription resource identifier,
         * send DELETE to NRF to cleanup remote subscription state.
         *
         * Typical resource:
         *   /nnrf-nfm/v1/subscriptions/{subscriptionId}
         */
        ogs_info("[%s] Sending NRF subscription DELETE before "
                "NF re-registration", subscription_data->id);


        /* Build DELETE request */
        ogs_nnrf_nfm_send_nf_status_unsubscribe(subscription_data);

        /*
         * NOTE:
         * Do NOT remove subscription_data here.
         *
         * Local cleanup is performed in the unsubscribe
         * response handler once NRF confirms deletion.
         *
         * Removing here could lead to:
         *   - Use-after-free
         *   - Double free
         *   - Dangling transaction context
         */
    }
}

void ogs_sbi_subscription_data_remove_all(void)
{
    ogs_sbi_subscription_data_t *subscription_data = NULL;
    ogs_sbi_subscription_data_t *next_subscription_data = NULL;

    ogs_list_for_each_safe(&ogs_sbi_self()->subscription_data_list,
            next_subscription_data, subscription_data)
        ogs_sbi_subscription_data_remove(subscription_data);
}

ogs_sbi_subscription_data_t *ogs_sbi_subscription_data_find(char *id)
{
    ogs_sbi_subscription_data_t *subscription_data = NULL;

    ogs_assert(id);

    ogs_list_for_each(&ogs_sbi_self()->subscription_data_list,
            subscription_data) {
        ogs_assert(subscription_data->id);
        if (strcmp(subscription_data->id, id) == 0)
            break;
    }

    return subscription_data;
}

bool ogs_sbi_supi_in_vplmn(char *supi)
{
    char imsi_bcd[OGS_MAX_IMSI_BCD_LEN+1];
    bool home_network = false;
    int i;

    ogs_assert(supi);

    if (ogs_local_conf()->num_of_serving_plmn_id == 0) {
        return false;
    }

    ogs_extract_digit_from_string(imsi_bcd, supi);

    for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
        char buf[OGS_PLMNIDSTRLEN];
        ogs_plmn_id_to_string(&ogs_local_conf()->serving_plmn_id[i], buf);

        if (strncmp(imsi_bcd, buf, strlen(buf)) == 0) {
            home_network = true;
            break;
        }
    }

    if (home_network == false)
        return true;

    return false;
}

bool ogs_sbi_plmn_id_in_vplmn(ogs_plmn_id_t *plmn_id)
{
    bool home_network = false;
    int i;

    ogs_assert(plmn_id);

    if (ogs_local_conf()->num_of_serving_plmn_id == 0) {
        return false;
    }

    if (ogs_plmn_id_mcc(plmn_id) == 0) {
        ogs_error("No MCC");
        return false;
    }

    if (ogs_plmn_id_mnc(plmn_id) == 0) {
        ogs_error("No MNC");
        return false;
    }

    for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
        if (memcmp(&ogs_local_conf()->serving_plmn_id[i],
                    plmn_id, OGS_PLMN_ID_LEN) == 0) {
            home_network = true;
            break;
        }
    }

    if (home_network == false)
        return true;

    return false;
}

bool ogs_sbi_fqdn_in_vplmn(char *fqdn)
{
    bool home_network = false;
    int i;

    ogs_assert(fqdn);

    if (ogs_local_conf()->num_of_serving_plmn_id == 0) {
        return false;
    }

    if (ogs_dnn_oi_from_fqdn(fqdn) == NULL) {
        return false;
    }

    for (i = 0; i < ogs_local_conf()->num_of_serving_plmn_id; i++) {
        if (ogs_plmn_id_mcc_from_fqdn(fqdn) ==
            ogs_plmn_id_mcc(&ogs_local_conf()->serving_plmn_id[i]) &&
            ogs_plmn_id_mnc_from_fqdn(fqdn) ==
            ogs_plmn_id_mnc(&ogs_local_conf()->serving_plmn_id[i])) {
            home_network = true;
            break;
        }
    }

    if (home_network == false)
        return true;

    return false;
}

/* OpenSSL Key Log Callback */
void ogs_sbi_keylog_callback(const SSL *ssl, const char *line)
{
    SSL_CTX *ctx = NULL;
    FILE *file = NULL;
    const char *sslkeylog_file = NULL;

    ogs_assert(ssl);
    ogs_assert(line);

    /* Retrieve SSL_CTX from SSL object */
    ctx = SSL_get_SSL_CTX(ssl);
    ogs_assert(ctx);

    sslkeylog_file = (const char *)SSL_CTX_get_app_data(ctx);
    ogs_assert(sslkeylog_file);

    file = fopen(sslkeylog_file, "a");
    if (file) {
        fprintf(file, "%s\n", line);
        fclose(file);
    } else {
        ogs_error("Failed to open SSL key log file: %s", sslkeylog_file);
    }
}
