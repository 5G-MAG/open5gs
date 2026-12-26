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

int __nef_log_domain;

static int context_initialized = 0;

void nef_context_init(void)
{
    ogs_assert(context_initialized == 0);

    ogs_log_install_domain(&__nef_log_domain, "nef", ogs_core()->log.level);

    context_initialized = 1;
}

void nef_context_final(void)
{
    ogs_assert(context_initialized == 1);

    context_initialized = 0;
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
                } else
                    ogs_warn("unknown key `%s`", nef_key);
            }
        }
    }

    return OGS_OK;
}
