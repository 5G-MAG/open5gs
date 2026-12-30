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

#include "context.h"
#include "af-token.h"
#include "area.h"
#include "mbs-tmgi.h"
#include "resource.h"
#include "schema.h"

/* The example of TS 29.580 table 6.1.6.2.2-1 */
#define DEFAULT_SERVICE_CLASS "urn:oma:bcast:oma_bsc:st:1.0"
#define DEFAULT_MAX_BIT_RATE "1 Mbps"

static nef_context_t self;

int __nef_log_domain;

static int context_initialized = 0;

static cJSON *json_from_yaml(yaml_document_t *document, yaml_node_t *node);
static cJSON *list_from_yaml(ogs_yaml_iter_t *iter);

nef_context_t *nef_self(void)
{
    return &self;
}

void nef_context_init(void)
{
    ogs_assert(context_initialized == 0);

    memset(&self, 0, sizeof(self));
    self.group_message.service_class = DEFAULT_SERVICE_CLASS;
    self.group_message.max_bit_rate = DEFAULT_MAX_BIT_RATE;

    ogs_log_install_domain(&__nef_log_domain, "nef", ogs_core()->log.level);

    nef_txn_init();
    nef_resource_init();
    nef_tmgi_init();

    context_initialized = 1;
}

void nef_context_final(void)
{
    ogs_assert(context_initialized == 1);

    nef_txn_final();
    nef_resource_final();
    nef_tmgi_final();

    cJSON_Delete(self.af_list);
    cJSON_Delete(self.area_list);
    nef_af_token_final();

    context_initialized = 0;
}

int nef_context_parse_config(void)
{
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
    bool has_oauth2 = false;
    int idx = 0;

    document = ogs_app()->document;
    ogs_assert(document);

    ogs_yaml_iter_init(&root_iter, document);
    while (ogs_yaml_iter_next(&root_iter)) {
        const char *root_key = ogs_yaml_iter_key(&root_iter);
        ogs_assert(root_key);
        if ((!strcmp(root_key, "nef")) &&
            (idx++ == ogs_app()->config_section_id)) {
            ogs_yaml_iter_t nef_iter;
            ogs_yaml_iter_recurse(&root_iter, &nef_iter);
            while (ogs_yaml_iter_next(&nef_iter)) {
                const char *nef_key = ogs_yaml_iter_key(&nef_iter);
                ogs_assert(nef_key);
                if (!strcmp(nef_key, "default")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "sbi")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "nrf")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "scp")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "service_name")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "discovery")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "northbound")) {
                    ogs_yaml_iter_t northbound_iter;

                    ogs_yaml_iter_recurse(&nef_iter, &northbound_iter);
                    while (ogs_yaml_iter_next(&northbound_iter)) {
                        const char *northbound_key =
                            ogs_yaml_iter_key(&northbound_iter);

                        ogs_assert(northbound_key);
                        if (!strcmp(northbound_key, "server")) {
                            if (ogs_sbi_context_parse_server_config(
                                    &northbound_iter,
                                    OGS_SBI_INTERFACE_NAME_NORTHBOUND) !=
                                    OGS_OK)
                                return OGS_ERROR;
                        } else if (!strcmp(northbound_key, "oauth2")) {
                            if (nef_af_token_parse_config(
                                        &northbound_iter) != OGS_OK)
                                return OGS_ERROR;
                            has_oauth2 = true;
                        } else
                            ogs_warn("unknown key `%s`", northbound_key);
                    }
                } else if (!strcmp(nef_key, "af")) {
                    cJSON *af = NULL;

                    self.af_list = list_from_yaml(&nef_iter);
                    cJSON_ArrayForEach(af, self.af_list) {
                        if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(
                                        af, "id"))) {
                            ogs_error("An `af` of the NEF has no `id`");
                            return OGS_ERROR;
                        }
                    }
                } else if (!strcmp(nef_key, "area")) {
                    cJSON *conf = list_from_yaml(&nef_iter);

                    self.area_list = nef_area_list_from_conf(conf);
                    cJSON_Delete(conf);
                    if (!self.area_list)
                        return OGS_ERROR;
                } else if (!strcmp(nef_key, "policy_authorization")) {
                    self.policy_authorization = ogs_yaml_iter_bool(&nef_iter);
                } else if (!strcmp(nef_key, "group_message")) {
                    ogs_yaml_iter_t group_iter;

                    ogs_yaml_iter_recurse(&nef_iter, &group_iter);
                    while (ogs_yaml_iter_next(&group_iter)) {
                        const char *group_key = ogs_yaml_iter_key(&group_iter);
                        const char *v = ogs_yaml_iter_value(&group_iter);

                        ogs_assert(group_key);
                        if (!strcmp(group_key, "service_class")) {
                            if (v) self.group_message.service_class = v;
                        } else if (!strcmp(group_key, "max_bit_rate")) {
                            if (!v || !nef_is_bit_rate(v)) {
                                ogs_error("Invalid `max_bit_rate` [%s]",
                                        v ? v : "");
                                return OGS_ERROR;
                            }
                            self.group_message.max_bit_rate = v;
                        } else if (!strcmp(group_key, "ingest")) {
                            if (!v || (strcmp(v, "pull") && strcmp(v, "push"))) {
                                ogs_error("Invalid `ingest` [%s]", v ? v : "");
                                return OGS_ERROR;
                            }
                            self.group_message.is_push = !strcmp(v, "push");
                        } else
                            ogs_warn("unknown key `%s`", group_key);
                    }
                } else
                    ogs_warn("unknown key `%s`", nef_key);
            }
        }
    }

    if (has_oauth2) {
        ogs_sbi_server_t *server = NULL;

        ogs_list_for_each(&ogs_sbi_self()->server_list, server)
            if (server->interface)
                break;
        if (!server) {
            ogs_error("nef.northbound.oauth2 needs nef.northbound.server");
            return OGS_ERROR;
        }
        if (server->scheme != OpenAPI_uri_scheme_https)
            ogs_warn("The AFs send their access tokens without TLS: "
                    "whoever reads one can use it");
    }

    return OGS_OK;
}

/* The value of the key as a list, even if it is only one element; the scalars are strings. */
static cJSON *list_from_yaml(ogs_yaml_iter_t *iter)
{
    cJSON *json = json_from_yaml(iter->document,
            yaml_document_get_node(iter->document, iter->pair->value));
    cJSON *list = NULL;

    if (cJSON_IsArray(json))
        return json;

    list = cJSON_CreateArray();
    ogs_assert(list);
    cJSON_AddItemToArray(list, json);

    return list;
}

static cJSON *json_from_yaml(yaml_document_t *document, yaml_node_t *node)
{
    cJSON *json = NULL;
    yaml_node_pair_t *pair = NULL;
    yaml_node_item_t *item = NULL;

    ogs_assert(node);

    switch (node->type) {
    case YAML_MAPPING_NODE:
        json = cJSON_CreateObject();
        ogs_assert(json);
        for (pair = node->data.mapping.pairs.start;
                pair < node->data.mapping.pairs.top; pair++) {
            yaml_node_t *key = yaml_document_get_node(document, pair->key);

            ogs_assert(key && key->type == YAML_SCALAR_NODE);
            cJSON_AddItemToObject(json,
                    (const char *)key->data.scalar.value,
                    json_from_yaml(document,
                        yaml_document_get_node(document, pair->value)));
        }
        break;
    case YAML_SEQUENCE_NODE:
        json = cJSON_CreateArray();
        ogs_assert(json);
        for (item = node->data.sequence.items.start;
                item < node->data.sequence.items.top; item++)
            cJSON_AddItemToArray(json, json_from_yaml(document,
                        yaml_document_get_node(document, *item)));
        break;
    default:
        json = cJSON_CreateString(node->type == YAML_SCALAR_NODE ?
                (const char *)node->data.scalar.value : "");
        ogs_assert(json);
        break;
    }

    return json;
}
