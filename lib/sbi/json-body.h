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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_JSON_BODY_H
#define OGS_SBI_JSON_BODY_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Helpers of the services whose bodies are handled as JSON, because the generated models lose what the service needs (the null members of a
 * merge patch) or do not exist.
 */

/* The member of an object, NULL if there is none; the name is case sensitive */
cJSON *ogs_sbi_json_get(const cJSON *object, const char *name);
/* The same for a string member */
const char *ogs_sbi_json_get_string(const cJSON *object, const char *name);
/* A number without decimals from min to max */
bool ogs_sbi_json_is_integer(const cJSON *item, double min, double max);
/* Put a member in an object in place of the one with the same name; the object takes the item */
void ogs_sbi_json_set(cJSON *object, const char *name, cJSON *item);

/* The same value, whatever the order of the members of the objects. The time that cJSON_Compare() takes doubles with each level of nesting. */
bool ogs_sbi_json_is_equal(const cJSON *a, const cJSON *b);

/* An object of the document, or in it, has two members with the same name */
bool ogs_sbi_json_has_repeated_name(const cJSON *item);

/* RFC 7396 JSON Merge Patch of an object */
void ogs_sbi_json_merge_patch(cJSON *target, const cJSON *patch);

/* RFC 6901: the index, from 0 to max, that a reference token is in an array; -1 if it is not one */
int ogs_sbi_json_array_index(const char *token, int max);

/*
 * One operation of an RFC 6902 JSON Patch on a document. NULL if it was done; otherwise the reason why it was not, and the document is as it was.
 */
const char *ogs_sbi_json_patch(cJSON *target, const cJSON *item);

/* BitRate of TS 29.571: false if the string is not one */
bool ogs_sbi_bitrate_parse(const char *str, uint64_t *bps);
/* The BitRate of a value in bit/s, in the largest unit that gives an integer */
char *ogs_sbi_bitrate_print(uint64_t bps);

/* Answer with a JSON body, or without one if there is no body; the body is not freed */
bool ogs_sbi_server_send_json(ogs_sbi_stream_t *stream, int status, const char *content_type, const char *location, const cJSON *body);

/* An item as text for one component of the path of a URI, or for the value of a query parameter, with the percent encoding; to be freed */
char *ogs_sbi_json_to_uri_component(const cJSON *item);

/* The text is an ExternalGroupId of TS 29.571: extgroupid-<local identifier>@<domain identifier> */
bool ogs_sbi_is_ext_group_id(const char *text);

/*
 * MbsSessionId of TS 29.571. An MBS session has up to two identities, the TMGI (with the NID in an SNPN) and the source specific multicast
 * address; each has one key, whatever the way in which the consumer writes the hexadecimal digits or the IPv6 addresses.
 */
typedef struct ogs_sbi_mbs_session_key_s {
    char *tmgi;     /* NULL if the MbsSessionId has none */
    char *ssm;
} ogs_sbi_mbs_session_key_t;

/* The keys of an MbsSessionId; false if the JSON is not one */
bool ogs_sbi_mbs_session_key_parse(ogs_sbi_mbs_session_key_t *key, const cJSON *mbs_session_id);
void ogs_sbi_mbs_session_key_free(ogs_sbi_mbs_session_key_t *key);
/* The two name the same MBS session: by the TMGI when both have it, by the multicast address otherwise */
bool ogs_sbi_mbs_session_key_match(const ogs_sbi_mbs_session_key_t *a, const ogs_sbi_mbs_session_key_t *b);
/* The same for two MbsSessionId */
bool ogs_sbi_mbs_session_id_match(const cJSON *a, const cJSON *b);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_JSON_BODY_H */
