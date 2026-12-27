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

#ifndef OGS_DBI_DOCUMENT_H
#define OGS_DBI_DOCUMENT_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The data that the UDR keeps as it exchanges it, as JSON documents. The queries and the updates are those of MongoDB, also as JSON text.
 */
#define OGS_DBI_SUBSCRIBERS "subscribers"
/* A multicast MBS group: { _id: external group ID, data: MulticastMbsGroupMemb, pp_data: PpData, mbs_assistance: [ MbsAssistanceInfo ] } */
#define OGS_DBI_MBS_GROUPS "mbs_groups"
/* Who may manage a group: { _id: external group ID or "ALL", allowed_mbs_infos: [ AllowedMbsInfo ] } */
#define OGS_DBI_MBS_GROUP_PROFILES "mbs_group_profiles"
/* The policy control data of an MBS session: { session: MbsSessPolDataId, data: MbsSessPolCtrlData } */
#define OGS_DBI_MBS_SESSION_POLICIES "mbs_session_policies"
/* An IPTV configuration: { _id: configuration ID, data: IptvConfigData } */
#define OGS_DBI_IPTV_CONFIGURATIONS "iptv_configurations"
/* A subscription to the changes of the application data: { _id: subscription ID, data: ApplicationDataSubs } */
#define OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS "application_data_subscriptions"

typedef enum {
    OGS_DBI_DONE = 0,
    OGS_DBI_NOT_FOUND,
    OGS_DBI_EXISTS,         /* there is a document with the same _id */
    OGS_DBI_FAILED,         /* the database did not do it */
} ogs_dbi_result_e;

/* The documents that a query gives, as a JSON array to be freed with ogs_free(): it can be empty. NULL if the database fails. */
char *ogs_dbi_document_find(const char *collection, const char *query);
ogs_dbi_result_e ogs_dbi_document_insert(const char *collection, const char *document);
/* The first document that the query gives */
ogs_dbi_result_e ogs_dbi_document_update(const char *collection, const char *query, const char *update);
ogs_dbi_result_e ogs_dbi_document_delete(const char *collection, const char *query);

#ifdef __cplusplus
}
#endif

#endif /* OGS_DBI_DOCUMENT_H */
