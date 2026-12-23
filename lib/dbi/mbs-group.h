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

#if !defined(OGS_DBI_INSIDE) && !defined(OGS_DBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_DBI_MBS_GROUP_H
#define OGS_DBI_MBS_GROUP_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * A multicast MBS group (TS 29.503 clause 6.5.6.2.23 MulticastMbsGroupMemb) in the "mbs_groups" collection, one document per
 * External Group ID: {_id: ExtGroupId, internalGroupId, afInstanceId, gpsi: [...]}.
 */
typedef struct ogs_mbs_group_s {
    char *ext_group_id;                 /* ExtGroupId, the key */
    char *internal_group_id;            /* GroupId assigned by the UDM */
    char *af_instance_id;               /* the originating AF, NULL if none */
    char **gpsi;                        /* the members */
    int num_of_gpsi;
} ogs_mbs_group_t;

typedef struct ogs_mbs_group_list_s {
    ogs_mbs_group_t *group;
    int num_of_group;
} ogs_mbs_group_list_t;

void ogs_mbs_group_clear(ogs_mbs_group_t *group);
void ogs_mbs_group_list_clear(ogs_mbs_group_list_t *list);

/* OGS_OK, OGS_DONE when the External Group ID is taken, OGS_ERROR */
int ogs_dbi_mbs_group_create(const ogs_mbs_group_t *group);
/* fills group (the caller clears it): OGS_OK, OGS_DONE when there is no such group, OGS_ERROR */
int ogs_dbi_mbs_group_read(const char *ext_group_id, ogs_mbs_group_t *group);
/* replaces the group of the same External Group ID: OGS_OK, OGS_DONE when there is none, OGS_ERROR */
int ogs_dbi_mbs_group_update(const ogs_mbs_group_t *group);
/* OGS_OK, OGS_DONE when there is none, OGS_ERROR */
int ogs_dbi_mbs_group_remove(const char *ext_group_id);
/*
 * The groups of which at least one member is in gpsi (when num_of_gpsi > 0) and whose Internal Group ID is one of
 * internal_group_id (when num_of_internal > 0); both empty: all groups
 */
int ogs_dbi_mbs_group_query(char *const *gpsi, int num_of_gpsi, char *const *internal_group_id, int num_of_internal,
        ogs_mbs_group_list_t *list);

#ifdef __cplusplus
}
#endif

#endif /* OGS_DBI_MBS_GROUP_H */
