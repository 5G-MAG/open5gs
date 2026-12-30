/*
 * Copyright (C) 2026 by 5G-MAG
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

#include "nnef-request.h"
#include "context.h"
#include "nnef-area.h"
#include "nnef-redirect.h"

static nef_context_t self;

int __nef_log_domain;

static OGS_POOL(nef_res_pool, nef_res_t);

static int context_initialized = 0;

void nef_context_init(void)
{
    ogs_assert(context_initialized == 0);

    memset(&self, 0, sizeof(nef_context_t));

    ogs_log_install_domain(&__nef_log_domain, "nef", ogs_core()->log.level);

    ogs_pool_init(&nef_res_pool, ogs_app()->pool.sess);

    self.res_hash = ogs_hash_make();
    ogs_assert(self.res_hash);
    {
        int i;
        for (i = 0; i < NEF_RES_MAX; i++)
            ogs_list_init(&self.res_list[i]);
    }
    ogs_list_init(&self.af_list);

    context_initialized = 1;
}

static void group_msg_conf_free(nef_group_msg_conf_t *c);

void nef_context_final(void)
{
    nef_af_t *af = NULL, *next = NULL;

    ogs_assert(context_initialized == 1);

    nef_res_remove_all();

    ogs_assert(self.res_hash);
    ogs_hash_destroy(self.res_hash);

    ogs_list_for_each_safe(&self.af_list, next, af) {
        ogs_list_remove(&self.af_list, af);
        ogs_free(af->id);
        ogs_free(af);
    }
    group_msg_conf_free(&self.group_msg);
    nef_area_table_clear();

    ogs_pool_final(&nef_res_pool);

    context_initialized = 0;
}

nef_context_t *nef_self(void)
{
    return &self;
}

bool nef_policy_authorization_enabled(void)
{
    return self.mbs_policy_authorization;
}

bool nef_pcf_binding_lookup_enabled(void)
{
    return self.mbs_pcf_binding_lookup;
}

bool nef_group_msg_configured(void)
{
    const nef_group_msg_conf_t *c = &self.group_msg;

    /* the object server is for the MBSTF that pulls the object: the NEF that pushes it has none */
    return c->service_id_prefix && c->service_class && c->service_name && c->service_language && c->num_ann_modes > 0 &&
           c->max_bit_rate && (c->push_objects || (c->object_address && c->object_port > 0));
}

static void set_string(char **dst, const char *value)
{
    if (*dst)
        ogs_free(*dst);
    *dst = value ? ogs_strdup(value) : NULL;
}

static void group_msg_conf_free(nef_group_msg_conf_t *c)
{
    int i;

    set_string(&c->service_id_prefix, NULL);
    set_string(&c->service_class, NULL);
    set_string(&c->service_name, NULL);
    set_string(&c->service_language, NULL);
    set_string(&c->max_bit_rate, NULL);
    set_string(&c->object_address, NULL);
    set_string(&c->object_advertise, NULL);
    for (i = 0; i < c->num_ann_modes; i++)
        set_string(&c->ann_modes[i], NULL);
    c->num_ann_modes = 0;
    c->push_objects = false;
    c->ann_wait_ms = NEF_GROUP_MSG_ANN_WAIT_MS;
}

static int parse_object_server(ogs_yaml_iter_t *parent, nef_group_msg_conf_t *c)
{
    ogs_yaml_iter_t iter;

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);
        const char *v = ogs_yaml_iter_has_value(&iter) ? ogs_yaml_iter_value(&iter) : NULL;

        if (!strcmp(key, "address")) {
            set_string(&c->object_address, v);
        } else if (!strcmp(key, "port")) {
            c->object_port = v ? atoi(v) : 0;
        } else if (!strcmp(key, "advertise")) {
            set_string(&c->object_advertise, v);
        } else {
            ogs_warn("unknown key `%s`", key);
        }
    }

    return OGS_OK;
}

/*
 * The response to the creation of a delivery has the announcement of the MBS User Service, which the MBSF passes back only for a
 * user service that has the PASSED_BACK announcement mode: the NEF provisions it besides the modes the operator lists.
 * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.2.
 */
bool nef_group_msg_conf_add_passed_back(nef_group_msg_conf_t *c)
{
    int i;

    for (i = 0; i < c->num_ann_modes; i++) {
        if (!strcmp(c->ann_modes[i], "PASSED_BACK"))
            return true;
    }
    if (c->num_ann_modes >= NEF_GROUP_MSG_MAX_ANN_MODES)
        return false;
    c->ann_modes[c->num_ann_modes++] = ogs_strdup("PASSED_BACK");

    return true;
}

static int parse_group_msg_delivery(ogs_yaml_iter_t *parent)
{
    nef_group_msg_conf_t *c = &self.group_msg;
    ogs_yaml_iter_t iter;

    group_msg_conf_free(c);
    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);
        const char *v = ogs_yaml_iter_has_value(&iter) ? ogs_yaml_iter_value(&iter) : NULL;

        if (!strcmp(key, "service_id_prefix")) {
            set_string(&c->service_id_prefix, v);
        } else if (!strcmp(key, "service_class")) {
            set_string(&c->service_class, v);
        } else if (!strcmp(key, "service_name")) {
            set_string(&c->service_name, v);
        } else if (!strcmp(key, "service_language")) {
            set_string(&c->service_language, v);
        } else if (!strcmp(key, "max_content_bit_rate")) {
            set_string(&c->max_bit_rate, v);
        } else if (!strcmp(key, "service_announcement_modes")) {
            ogs_yaml_iter_t modes;

            ogs_yaml_iter_recurse(&iter, &modes);
            while (ogs_yaml_iter_next(&modes)) {
                const char *mode = ogs_yaml_iter_value(&modes);

                if (!mode || c->num_ann_modes >= NEF_GROUP_MSG_MAX_ANN_MODES) {
                    ogs_error("`nef.group_msg_delivery.service_announcement_modes` is a list of at most %d modes",
                            NEF_GROUP_MSG_MAX_ANN_MODES);
                    return OGS_ERROR;
                }
                c->ann_modes[c->num_ann_modes++] = ogs_strdup(mode);
            }
        } else if (!strcmp(key, "object_acquisition")) {
            /* pull: the MBSTF fetches the object from the NEF (the default); push: the NEF sends it to the MBSTF */
            if (v && !strcmp(v, "push")) {
                c->push_objects = true;
            } else if (v && !strcmp(v, "pull")) {
                c->push_objects = false;
            } else {
                ogs_error("`nef.group_msg_delivery.object_acquisition` is `pull` or `push`");
                return OGS_ERROR;
            }
        } else if (!strcmp(key, "announcement_wait_ms")) {
            /* how long the AF waits for the MBS User Service Announcement of a delivery that starts now, in milliseconds */
            char *end = NULL;
            long ms = v ? strtol(v, &end, 10) : -1;

            if (!v || !*v || *end || ms < 0 || ms > 60000) {
                ogs_error("`nef.group_msg_delivery.announcement_wait_ms` is a number of milliseconds from 0 to 60000");
                return OGS_ERROR;
            }
            c->ann_wait_ms = (int)ms;
        } else if (!strcmp(key, "object_server")) {
            if (parse_object_server(&iter, c) != OGS_OK)
                return OGS_ERROR;
        } else {
            ogs_warn("unknown key `%s`", key);
        }
    }

    if (c->num_ann_modes > 0 && !nef_group_msg_conf_add_passed_back(c)) {
        ogs_error("`nef.group_msg_delivery.service_announcement_modes` has no room for PASSED_BACK, which the NEF provisions");
        return OGS_ERROR;
    }

    if (!nef_group_msg_configured())
        ogs_warn("`nef.group_msg_delivery` is incomplete: group message deliveries are refused until it is");

    return OGS_OK;
}

bool nef_af_add(const char *af_id)
{
    nef_af_t *af = NULL;

    ogs_assert(af_id);

    if (!*af_id)
        return false;

    af = ogs_calloc(1, sizeof(*af));
    ogs_assert(af);
    af->id = ogs_strdup(af_id);
    ogs_assert(af->id);
    ogs_list_add(&self.af_list, af);

    return true;
}

/*
 * With no AF list every AF is authorised; with one, only the AFs of the list.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.5.2.
 */
bool nef_af_is_authorized(const char *af_id)
{
    nef_af_t *af = NULL;

    if (ogs_list_empty(&self.af_list))
        return true;

    if (!af_id)
        return false;

    ogs_list_for_each(&self.af_list, af) {
        if (!strcmp(af->id, af_id))
            return true;
    }

    return false;
}

int nef_context_parse_config(void)
{
    yaml_document_t *document = NULL;
    ogs_yaml_iter_t root_iter;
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
                if (!strcmp(nef_key, "default") ||
                    !strcmp(nef_key, "sbi") ||
                    !strcmp(nef_key, "nrf") ||
                    !strcmp(nef_key, "scp") ||
                    !strcmp(nef_key, "service_name") ||
                    !strcmp(nef_key, "discovery") ||
                    !strcmp(nef_key, "oauth2")) {
                    /* handle config in sbi library */
                } else if (!strcmp(nef_key, "request")) {
                    if (nef_request_parse_config(&nef_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(nef_key, "unavailable")) {
                    /* Silent sentence: the causes say that the NF or its service is unavailable, and no sentence says when an NEF that
                     * still answers is, so the operator says it. Off when absent. */
                    if (nef_request_parse_unavailable(ogs_yaml_iter_value(&nef_iter)) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(nef_key, "mbs_policy_authorization")) {
                    const char *v = ogs_yaml_iter_value(&nef_iter);

                    self.mbs_policy_authorization = v && (!strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "1"));
                } else if (!strcmp(nef_key, "mbs_pcf_binding_lookup")) {
                    const char *v = ogs_yaml_iter_value(&nef_iter);

                    self.mbs_pcf_binding_lookup = v && (!strcmp(v, "true") || !strcmp(v, "yes") || !strcmp(v, "1"));
                } else if (!strcmp(nef_key, "redirect")) {
                    /* Off unless `uri` is given: the alternative NEF that a request is redirected to.
                     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.2.3.3.3. */
                    ogs_yaml_iter_t redirect_iter;
                    const char *uri = NULL, *nf_instance_id = NULL, *status = NULL, *when = NULL;

                    ogs_yaml_iter_recurse(&nef_iter, &redirect_iter);
                    while (ogs_yaml_iter_next(&redirect_iter)) {
                        const char *redirect_key = ogs_yaml_iter_key(&redirect_iter);
                        ogs_assert(redirect_key);
                        if (!strcmp(redirect_key, "uri")) {
                            uri = ogs_yaml_iter_value(&redirect_iter);
                        } else if (!strcmp(redirect_key, "nf_instance_id")) {
                            nf_instance_id = ogs_yaml_iter_value(&redirect_iter);
                        } else if (!strcmp(redirect_key, "status")) {
                            status = ogs_yaml_iter_value(&redirect_iter);
                        } else if (!strcmp(redirect_key, "when")) {
                            when = ogs_yaml_iter_value(&redirect_iter);
                        } else {
                            ogs_error("unknown key `nef.redirect.%s`", redirect_key);
                            return OGS_ERROR;
                        }
                    }
                    if (!nef_redirect_configure(uri, nf_instance_id, status, when)) {
                        ogs_error("`nef.redirect` [uri: %s, nf_instance_id: %s, status: %s, when: %s] is not acceptable: uri is an "
                                "http or https apiRoot without a path; status is 307 or 308; when is unknownResource or always",
                                uri ? uri : "", nf_instance_id ? nf_instance_id : "", status ? status : "",
                                when ? when : "");
                        return OGS_ERROR;
                    }
                } else if (!strcmp(nef_key, "external_areas")) {
                    if (nef_area_table_parse(&nef_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(nef_key, "group_msg_delivery")) {
                    if (parse_group_msg_delivery(&nef_iter) != OGS_OK)
                        return OGS_ERROR;
                } else if (!strcmp(nef_key, "af_list")) {
                    ogs_yaml_iter_t af_iter;

                    ogs_yaml_iter_recurse(&nef_iter, &af_iter);
                    while (ogs_yaml_iter_next(&af_iter)) {
                        const char *af_id = ogs_yaml_iter_value(&af_iter);

                        if (!af_id || !nef_af_add(af_id)) {
                            ogs_error("`nef.af_list` is a list of AF identifiers");
                            return OGS_ERROR;
                        }
                    }
                } else
                    ogs_warn("unknown key `%s`", nef_key);
            }
        }
    }

    return OGS_OK;
}

nef_res_t *nef_res_add(nef_res_kind_e kind, const char *producer_uri, const char *body)
{
    nef_res_t *res = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    ogs_assert(kind > NEF_RES_NONE && kind < NEF_RES_MAX);

    ogs_pool_id_calloc(&nef_res_pool, &res);
    if (!res) {
        ogs_error("Maximum number of resources[%lld] reached", (long long)ogs_app()->pool.sess);
        return NULL;
    }

    res->kind = kind;
    res->del_status = -1;

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    res->res_id = ogs_strdup(id);
    ogs_assert(res->res_id);

    if (producer_uri)
        res->producer_uri = ogs_strdup(producer_uri);
    if (body)
        res->body = ogs_strdup(body);

    ogs_hash_set(self.res_hash, res->res_id, strlen(res->res_id), res);
    ogs_list_add(&self.res_list[kind], res);

    return res;
}

void nef_res_set_body(nef_res_t *res, const char *body)
{
    ogs_assert(res);

    if (res->body)
        ogs_free(res->body);
    res->body = body ? ogs_strdup(body) : NULL;
}

void nef_res_remove(nef_res_t *res)
{
    ogs_assert(res);

    ogs_list_remove(&self.res_list[res->kind], res);
    ogs_hash_set(self.res_hash, res->res_id, strlen(res->res_id), NULL);

    ogs_sbi_object_free(&res->sbi);

    ogs_free(res->res_id);
    if (res->producer_uri)
        ogs_free(res->producer_uri);
    if (res->body)
        ogs_free(res->body);
    if (res->pending_body)
        ogs_free(res->pending_body);
    if (res->af_id)
        ogs_free(res->af_id);
    if (res->pcf_uri)
        ogs_free(res->pcf_uri);
    if (res->pcf_nf_id)
        ogs_free(res->pcf_nf_id);
    if (res->pcf_binding)
        ogs_free(res->pcf_binding);
    if (res->alloc_text)
        ogs_free(res->alloc_text);
    if (res->iptv_patch)
        ogs_free(res->iptv_patch);
    if (res->iptv_ids)
        ogs_free(res->iptv_ids);
    if (res->push_uri)
        ogs_free(res->push_uri);
    if (res->area_text)
        ogs_free(res->area_text);
    if (res->pcf_text)
        ogs_free(res->pcf_text);
    if (res->serv_info)
        ogs_free(res->serv_info);
    if (res->pending_serv_info)
        ogs_free(res->pending_serv_info);
    if (res->ext_area)
        ogs_free(res->ext_area);
    if (res->pending_ext_area)
        ogs_free(res->pending_ext_area);
    if (res->us_uri)
        ogs_free(res->us_uri);
    if (res->subsc_uri)
        ogs_free(res->subsc_uri);
    if (res->ing_text)
        ogs_free(res->ing_text);
    if (res->dist_key)
        ogs_free(res->dist_key);
    if (res->af_notif_uri)
        ogs_free(res->af_notif_uri);
    if (res->pending_notif_uri)
        ogs_free(res->pending_notif_uri);
    if (res->timer)
        ogs_timer_delete(res->timer);

    ogs_pool_id_free(&nef_res_pool, res);
}

void nef_res_remove_all(void)
{
    nef_res_t *res = NULL, *next = NULL;
    int i;

    for (i = 0; i < NEF_RES_MAX; i++)
        ogs_list_for_each_safe(&self.res_list[i], next, res)
            nef_res_remove(res);
}

nef_res_t *nef_res_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&nef_res_pool, id);
}

nef_res_t *nef_res_find(nef_res_kind_e kind, const char *res_id)
{
    nef_res_t *res = NULL;

    if (!res_id)
        return NULL;

    res = ogs_hash_get(self.res_hash, res_id, strlen(res_id));
    if (res && res->kind != kind)
        return NULL;

    return res;
}

int nef_res_count(nef_res_kind_e kind)
{
    nef_res_t *res = NULL;
    int n = 0;

    ogs_list_for_each(&self.res_list[kind], res)
        n++;

    return n;
}

int get_sess_load(void)
{
    int load = 0;
    int max = ogs_app()->pool.sess;
    int used = 0, i;

    for (i = 0; i < NEF_RES_MAX; i++)
        used += nef_res_count(i);

    if (max > 0)
        load = (100 * used) / max;
    if (load > 100)
        load = 100;

    return load;
}
