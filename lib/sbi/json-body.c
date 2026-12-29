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

#include "ogs-sbi.h"

cJSON *ogs_sbi_json_get(const cJSON *object, const char *name)
{
    return cJSON_IsObject(object) ? cJSON_GetObjectItemCaseSensitive((cJSON *)object, name) : NULL;
}

const char *ogs_sbi_json_get_string(const cJSON *object, const char *name)
{
    const cJSON *item = ogs_sbi_json_get(object, name);

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

bool ogs_sbi_json_is_integer(const cJSON *item, double min, double max)
{
    return cJSON_IsNumber(item) && item->valuedouble >= min && item->valuedouble <= max &&
        item->valuedouble <= (double)(int64_t)item->valuedouble && item->valuedouble >= (double)(int64_t)item->valuedouble;
}

void ogs_sbi_json_set(cJSON *object, const char *name, cJSON *item)
{
    ogs_assert(object);
    ogs_assert(item);

    cJSON_DeleteItemFromObjectCaseSensitive(object, name);
    ogs_assert(cJSON_AddItemToObject(object, name, item));
}

static int compare_names(const void *a, const void *b);

bool ogs_sbi_json_has_repeated_name(const cJSON *item)
{
    const cJSON *member = NULL;
    const char **names = NULL;
    int i, num = 0;
    bool found = false;

    cJSON_ArrayForEach(member, item)
        if (ogs_sbi_json_has_repeated_name(member))
            return true;

    if (!cJSON_IsObject(item) || !item->child || !item->child->next)
        return false;
    names = ogs_malloc(cJSON_GetArraySize(item) * sizeof(*names));
    ogs_assert(names);
    cJSON_ArrayForEach(member, item)
        names[num++] = member->string;
    qsort(names, num, sizeof(*names), compare_names);
    for (i = 1; i < num && !found; i++)
        found = !strcmp(names[i - 1], names[i]);
    ogs_free(names);
    return found;
}

static int compare_names(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

bool ogs_sbi_json_is_equal(const cJSON *a, const cJSON *b)
{
    const cJSON *item = NULL, *other = NULL;

    if (cJSON_IsObject(a) && cJSON_IsObject(b)) {
        cJSON_ArrayForEach(item, a)
            if (!ogs_sbi_json_is_equal(item, ogs_sbi_json_get(b, item->string)))
                return false;
        cJSON_ArrayForEach(item, b)
            if (!ogs_sbi_json_get(a, item->string))
                return false;
        return true;
    }
    if (cJSON_IsArray(a) && cJSON_IsArray(b)) {
        other = b->child;
        cJSON_ArrayForEach(item, a) {
            if (!ogs_sbi_json_is_equal(item, other))
                return false;
            other = other->next;
        }
        return !other;
    }
    return cJSON_Compare(a, b, true);
}

void ogs_sbi_json_merge_patch(cJSON *target, const cJSON *patch)
{
    const cJSON *item = NULL;

    ogs_assert(target);

    cJSON_ArrayForEach(item, patch) {
        if (cJSON_IsNull(item)) {
            cJSON_DeleteItemFromObjectCaseSensitive(target, item->string);
        } else if (cJSON_IsObject(item)) {
            cJSON *existing = ogs_sbi_json_get(target, item->string);

            if (!cJSON_IsObject(existing)) {
                existing = cJSON_CreateObject();
                ogs_assert(existing);
                ogs_sbi_json_set(target, item->string, existing);
            }
            ogs_sbi_json_merge_patch(existing, item);
        } else {
            ogs_sbi_json_set(target, item->string, cJSON_Duplicate(item, 1));
        }
    }
}

/* === JSON Patch === */

/* RFC 6901: the item that contains the location, whose own name or index is left in last, to be freed */
static cJSON *pointer_parent(cJSON *root, const char *pointer, char **last)
{
    const char *p = pointer;

    if (!p || *p != '/')
        return NULL;
    while (root) {
        size_t len = strcspn(++p, "/");
        char *name = ogs_strndup(p, len), *in, *out;
        const cJSON *parent = root;

        ogs_assert(name);
        for (in = out = name; *in; in++)
            *out++ = *in == '~' && (in[1] == '0' || in[1] == '1') ? (*++in == '0' ? '~' : '/') : *in;
        *out = 0;
        p += len;
        if (!*p) {
            *last = name;
            return root;
        }
        if (cJSON_IsArray(parent))
            root = isdigit((unsigned char)*name) ? cJSON_GetArrayItem(parent, atoi(name)) : NULL;
        else
            root = ogs_sbi_json_get(parent, name);
        ogs_free(name);
    }
    return NULL;
}

/* The index that a name is in an array, from 0 to max; -1 if it is not one */
static int array_index(const char *name, int max)
{
    size_t len = strspn(name, "0123456789");
    int index;

    if (!len || name[len] || len > 9 || (len > 1 && *name == '0'))
        return -1;
    index = atoi(name);
    return index <= max ? index : -1;
}

static cJSON *pointer_get(cJSON *root, const char *pointer)
{
    char *name = NULL;
    cJSON *parent = pointer_parent(root, pointer, &name), *item = NULL;

    if (!*pointer)
        return root;
    if (cJSON_IsArray(parent)) {
        int index = array_index(name, cJSON_GetArraySize(parent) - 1);

        item = index >= 0 ? cJSON_GetArrayItem(parent, index) : NULL;
    } else if (parent) {
        item = ogs_sbi_json_get(parent, name);
    }
    if (name)
        ogs_free(name);
    return item;
}

/* The value is taken if it is added */
static bool pointer_add(cJSON *root, const char *pointer, cJSON *value)
{
    char *name = NULL;
    cJSON *parent = pointer_parent(root, pointer, &name);
    bool done = false;

    if (cJSON_IsArray(parent)) {
        int size = cJSON_GetArraySize(parent), index = !strcmp(name, "-") ? size : array_index(name, size);

        done = index >= 0 && cJSON_InsertItemInArray(parent, index, value);
    } else if (cJSON_IsObject(parent)) {
        ogs_sbi_json_set(parent, name, value);
        done = true;
    }
    if (name)
        ogs_free(name);
    return done;
}

const char *ogs_sbi_json_patch(cJSON *target, const cJSON *item)
{
    const char *op = ogs_sbi_json_get_string(item, "op"), *path = ogs_sbi_json_get_string(item, "path");
    const char *from = ogs_sbi_json_get_string(item, "from");
    const cJSON *value = ogs_sbi_json_get(item, "value");
    cJSON *existing, *source, *copy, *parent;
    char *name = NULL;

    ogs_assert(target);
    if (!op || !path)
        return "No op or path";
    existing = pointer_get(target, path);

    if (!strcmp(op, "test"))
        return value && existing && ogs_sbi_json_is_equal(existing, value) ? NULL : "The value is another one";
    if (!*path)
        return "The whole document cannot be changed";

    if (!strcmp(op, "add") || !strcmp(op, "copy")) {
        bool is_copy = !strcmp(op, "copy");
        const cJSON *added = !is_copy ? value : from ? pointer_get(target, from) : NULL;

        if (!added)
            return "No value to add";
        if (!ogs_sbi_json_patch_fits(path, added, is_copy ? target : NULL))
            return "The document would be too large or too deep";
        copy = cJSON_Duplicate(added, 1);
        ogs_assert(copy);
        if (pointer_add(target, path, copy))
            return NULL;
        cJSON_Delete(copy);
        return "No such location";
    } else if (!strcmp(op, "replace")) {
        if (!value || !existing)
            return value ? "No such location" : "No value";
        if (!ogs_sbi_json_patch_fits(path, value, NULL))
            return "The document would be too deep";
        copy = cJSON_Duplicate(value, 1);
        ogs_assert(copy);
        parent = pointer_parent(target, path, &name);
        if (cJSON_IsArray(parent))
            ogs_assert(cJSON_ReplaceItemViaPointer(parent, existing, copy));
        else
            ogs_sbi_json_set(parent, name, copy);
        ogs_free(name);
        return NULL;
    } else if (!strcmp(op, "remove")) {
        if (!existing)
            return "No such location";
        parent = pointer_parent(target, path, &name);
        ogs_assert(parent);
        ogs_free(name);
        cJSON_Delete(cJSON_DetachItemViaPointer(parent, existing));
        return NULL;
    } else if (!strcmp(op, "move")) {
        size_t len = from ? strlen(from) : 0;

        source = from ? pointer_get(target, from) : NULL;
        /* RFC 6902 clause 4.4: a location cannot be moved into one of its children */
        if (!source || (!strncmp(path, from, len) && path[len] == '/'))
            return "No such location";
        if (!ogs_sbi_json_patch_fits(path, source, NULL))
            return "The document would be too deep";
        parent = pointer_parent(target, from, &name);
        ogs_assert(parent);
        ogs_free(name);
        source = cJSON_DetachItemViaPointer(parent, source);
        if (pointer_add(target, path, source))
            return NULL;
        /* it goes back to where it was */
        ogs_assert(pointer_add(target, from, source));
        return "No such location";
    }
    return "Unknown op";
}

/* === BitRate === */

static const struct {
    const char *name;
    uint64_t factor;
} bitrate_units[] = {
    { "bps", 1 }, { "Kbps", 1000 }, { "Mbps", 1000000 }, { "Gbps", 1000000000 }, { "Tbps", 1000000000000 }
};

/* TS 29.571 V19.8.0 table 5.5.2-1, BitRate: Pattern: '^\d+(\.\d+)? (bps|Kbps|Mbps|Gbps|Tbps)$' */
bool ogs_sbi_bitrate_parse(const char *str, uint64_t *bps)
{
    const char *p = str;
    double value;
    int i;

    if (!str || !isdigit((unsigned char)*p))
        return false;
    while (isdigit((unsigned char)*p))
        p++;
    if (*p == '.') {
        p++;
        if (!isdigit((unsigned char)*p))
            return false;
        while (isdigit((unsigned char)*p))
            p++;
    }
    if (*p++ != ' ')
        return false;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(bitrate_units); i++) {
        if (strcmp(p, bitrate_units[i].name))
            continue;
        value = strtod(str, NULL) * bitrate_units[i].factor;
        if (value >= (double)INT64_MAX)
            return false;
        if (bps)
            *bps = (uint64_t)(value + 0.5);
        return true;
    }
    return false;
}

char *ogs_sbi_bitrate_print(uint64_t bps)
{
    int i = OGS_ARRAY_SIZE(bitrate_units) - 1;

    while (i > 0 && (!bps || bps % bitrate_units[i].factor))
        i--;
    return ogs_msprintf("%llu %s", (unsigned long long)(bps / bitrate_units[i].factor), bitrate_units[i].name);
}

bool ogs_sbi_server_send_json(ogs_sbi_stream_t *stream, int status, const char *content_type, const char *location, const cJSON *body)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;

    ogs_assert(stream);

    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.http.location = (char *)location;
    response = ogs_sbi_build_response(&sendmsg, status);
    ogs_assert(response);
    if (body) {
        char *text = cJSON_PrintUnformatted(body);

        ogs_assert(text);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, content_type);
        response->http.content = ogs_strdup(text);
        ogs_assert(response->http.content);
        response->http.content_length = strlen(text);
        cJSON_free(text);
    }
    return ogs_sbi_server_send_response(stream, response);
}

char *ogs_sbi_json_to_uri_component(const cJSON *item)
{
    char *text = cJSON_PrintUnformatted(item), *encoded, *q;
    const char *p;

    ogs_assert(text);
    q = encoded = ogs_malloc(3 * strlen(text) + 1);
    ogs_assert(encoded);
    /* RFC 3986 clause 2.3: the unreserved characters */
    for (p = text; *p; p++) {
        if (isalnum((unsigned char)*p) || strchr("-._~", *p))
            *q++ = *p;
        else
            q += ogs_snprintf(q, 4, "%%%02X", (unsigned char)*p);
    }
    *q = 0;
    cJSON_free(text);
    return encoded;
}

bool ogs_sbi_is_ext_group_id(const char *text)
{
    static const char prefix[] = "extgroupid-";
    const char *at;

    if (!text || strncmp(text, prefix, strlen(prefix)))
        return false;
    text += strlen(prefix);
    at = strchr(text, '@');
    return at && at != text && at[1] && !strchr(at + 1, '@');
}

/* === MbsSessionId === */

static bool is_string_of(const char *str, int min, int max, int (*is_class)(int))
{
    int len;

    for (len = 0; str && str[len]; len++)
        if (len >= max || !is_class((unsigned char)str[len]))
            return false;
    return len >= min;
}

/* TS 29.571 V19.8.0 table 5.9.4.2-1: a TMGI has the mbsServiceId, of 6 hexadecimal digits, and the plmnId */
static char *tmgi_key(const cJSON *tmgi, const char *nid)
{
    const char *service_id = ogs_sbi_json_get_string(tmgi, "mbsServiceId");
    const char *mcc = ogs_sbi_json_get_string(ogs_sbi_json_get(tmgi, "plmnId"), "mcc");
    const char *mnc = ogs_sbi_json_get_string(ogs_sbi_json_get(tmgi, "plmnId"), "mnc");
    char *key, *p;

    if (!is_string_of(service_id, 6, 6, isxdigit) || !is_string_of(mcc, 3, 3, isdigit) || !is_string_of(mnc, 2, 3, isdigit))
        return NULL;

    key = ogs_msprintf("tmgi-%s-%s-%s%s%s", mcc, mnc, service_id, nid ? "-" : "", nid ? nid : "");
    ogs_assert(key);
    for (p = key; *p; p++)
        *p = tolower((unsigned char)*p);
    return key;
}

static bool ip_addr_print(const cJSON *ip_addr, char *buf, size_t size)
{
    const char *ipv4 = ogs_sbi_json_get_string(ip_addr, "ipv4Addr"), *ipv6 = ogs_sbi_json_get_string(ip_addr, "ipv6Addr");
    uint8_t addr[OGS_IPV6_LEN];

    if (ipv4)
        return inet_pton(AF_INET, ipv4, addr) == 1 && inet_ntop(AF_INET, addr, buf, size);
    if (ipv6)
        return inet_pton(AF_INET6, ipv6, addr) == 1 && inet_ntop(AF_INET6, addr, buf, size);
    return false;
}

/* TS 29.571 V19.8.0 table 5.9.4.3-1: an Ssm has the source and the destination IP address */
static char *ssm_key(const cJSON *ssm)
{
    char source[INET6_ADDRSTRLEN], dest[INET6_ADDRSTRLEN];

    if (!ip_addr_print(ogs_sbi_json_get(ssm, "sourceIpAddr"), source, sizeof(source)) ||
        !ip_addr_print(ogs_sbi_json_get(ssm, "destIpAddr"), dest, sizeof(dest)))
        return NULL;
    return ogs_msprintf("ssm-%s-%s", source, dest);
}

bool ogs_sbi_mbs_session_key_parse(ogs_sbi_mbs_session_key_t *key, const cJSON *mbs_session_id)
{
    const cJSON *tmgi = ogs_sbi_json_get(mbs_session_id, "tmgi"), *ssm = ogs_sbi_json_get(mbs_session_id, "ssm");
    const cJSON *nid = ogs_sbi_json_get(mbs_session_id, "nid");

    ogs_assert(key);
    memset(key, 0, sizeof(*key));

    /* the NID of a stand-alone non-public network has 11 hexadecimal digits */
    if (nid && (!cJSON_IsString(nid) || !is_string_of(nid->valuestring, 11, 11, isxdigit)))
        return false;
    if (tmgi) {
        key->tmgi = tmgi_key(tmgi, nid ? nid->valuestring : NULL);
        if (!key->tmgi)
            return false;
    }
    if (ssm) {
        key->ssm = ssm_key(ssm);
        if (!key->ssm) {
            ogs_sbi_mbs_session_key_free(key);
            return false;
        }
    }
    /* TS 29.571 V19.8.0 table 5.9.4.1-1: “At least one of the tmgi IE and ssm IE shall be present.” */
    return key->tmgi || key->ssm;
}

void ogs_sbi_mbs_session_key_free(ogs_sbi_mbs_session_key_t *key)
{
    ogs_assert(key);
    if (key->tmgi)
        ogs_free(key->tmgi);
    if (key->ssm)
        ogs_free(key->ssm);
    memset(key, 0, sizeof(*key));
}

bool ogs_sbi_mbs_session_key_match(const ogs_sbi_mbs_session_key_t *a, const ogs_sbi_mbs_session_key_t *b)
{
    ogs_assert(a);
    ogs_assert(b);
    if (a->tmgi && b->tmgi)
        return !strcmp(a->tmgi, b->tmgi);
    return a->ssm && b->ssm && !strcmp(a->ssm, b->ssm);
}

bool ogs_sbi_mbs_session_id_match(const cJSON *a, const cJSON *b)
{
    ogs_sbi_mbs_session_key_t key_a, key_b;
    bool match = false;

    if (!ogs_sbi_mbs_session_key_parse(&key_a, a))
        return false;
    if (ogs_sbi_mbs_session_key_parse(&key_b, b)) {
        match = ogs_sbi_mbs_session_key_match(&key_a, &key_b);
        ogs_sbi_mbs_session_key_free(&key_b);
    }
    ogs_sbi_mbs_session_key_free(&key_a);
    return match;
}
