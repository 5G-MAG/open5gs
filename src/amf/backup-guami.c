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
#include "backup-guami.h"

enum { BACKUP_FOR_FAILURE, BACKUP_FOR_REMOVAL, NUM_OF_BACKUP };

static struct {
    int num;
    ogs_guami_t guami[OGS_MAX_NUM_OF_SERVED_GUAMI];
} config[NUM_OF_BACKUP];

/* === Configuration === */

static int parse_list(ogs_yaml_iter_t *parent, int backup);
static bool parse_guami(ogs_yaml_iter_t *iter, ogs_guami_t *guami);
static bool parse_number(const char *v, int max, int *number);

int amf_backup_guami_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;

    ogs_assert(parent);
    memset(config, 0, sizeof(config));

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);
        int rv = OGS_OK;

        ogs_assert(key);
        if (!strcmp(key, "failure"))
            rv = parse_list(&iter, BACKUP_FOR_FAILURE);
        else if (!strcmp(key, "removal"))
            rv = parse_list(&iter, BACKUP_FOR_REMOVAL);
        else
            ogs_warn("unknown key `%s`", key);
        if (rv != OGS_OK)
            return rv;
    }
    return OGS_OK;
}

static int parse_list(ogs_yaml_iter_t *parent, int backup)
{
    ogs_yaml_iter_t array, iter;

    ogs_yaml_iter_recurse(parent, &array);
    do {
        if (ogs_yaml_iter_type(&array) == YAML_MAPPING_NODE) {
            memcpy(&iter, &array, sizeof(iter));
        } else if (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE) {
            if (!ogs_yaml_iter_next(&array))
                break;
            ogs_yaml_iter_recurse(&array, &iter);
        } else
            break;

        if (config[backup].num == OGS_MAX_NUM_OF_SERVED_GUAMI) {
            ogs_error("Too many GUAMIs in `amf.backup_guami`");
            return OGS_ERROR;
        }
        if (!parse_guami(&iter,
                    &config[backup].guami[config[backup].num])) {
            ogs_error("Invalid GUAMI in `amf.backup_guami`");
            return OGS_ERROR;
        }
        config[backup].num++;
    } while (ogs_yaml_iter_type(&array) == YAML_SEQUENCE_NODE);

    return OGS_OK;
}

static bool parse_guami(ogs_yaml_iter_t *iter, ogs_guami_t *guami)
{
    const char *mcc = NULL, *mnc = NULL;
    int mcc_number, mnc_number, region = -1, set = -1, pointer = 0;

    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter);
        ogs_yaml_iter_t part;

        ogs_assert(key);
        if (strcmp(key, "plmn_id") && strcmp(key, "amf_id")) {
            ogs_warn("unknown key `%s`", key);
            continue;
        }
        ogs_yaml_iter_recurse(iter, &part);
        while (ogs_yaml_iter_next(&part)) {
            const char *name = ogs_yaml_iter_key(&part);
            const char *v = ogs_yaml_iter_value(&part);

            ogs_assert(name);
            if (!strcmp(name, "mcc"))
                mcc = v;
            else if (!strcmp(name, "mnc"))
                mnc = v;
            else if ((!strcmp(name, "region") &&
                        !parse_number(v, 0xff, &region)) ||
                    (!strcmp(name, "set") && !parse_number(v, 0x3ff, &set)) ||
                    (!strcmp(name, "pointer") &&
                        !parse_number(v, 0x3f, &pointer)))
                return false;
        }
    }

    if (!mcc || strlen(mcc) != 3 || !parse_number(mcc, 999, &mcc_number) ||
        !mnc || strlen(mnc) < 2 || strlen(mnc) > 3 ||
        !parse_number(mnc, 999, &mnc_number) || region < 0 || set < 0)
        return false;

    ogs_plmn_id_build(&guami->plmn_id, mcc_number, mnc_number, strlen(mnc));
    ogs_amf_id_build(&guami->amf_id, region, set, pointer);
    return true;
}

static bool parse_number(const char *v, int max, int *number)
{
    if (!v || !*v || strlen(v) > 4 || strspn(v, "0123456789") != strlen(v))
        return false;
    *number = atoi(v);
    return *number <= max;
}

/* === NFProfile === */

void amf_backup_guami_to_amf_info(ogs_sbi_amf_info_t *amf_info)
{
    ogs_assert(amf_info);

    amf_info->num_of_backup_info_amf_failure = config[BACKUP_FOR_FAILURE].num;
    memcpy(amf_info->backup_info_amf_failure, config[BACKUP_FOR_FAILURE].guami,
            sizeof(config[BACKUP_FOR_FAILURE].guami));
    amf_info->num_of_backup_info_amf_removal = config[BACKUP_FOR_REMOVAL].num;
    memcpy(amf_info->backup_info_amf_removal, config[BACKUP_FOR_REMOVAL].guami,
            sizeof(config[BACKUP_FOR_REMOVAL].guami));
}
