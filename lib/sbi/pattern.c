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

#include <regex.h>

#include "ogs-sbi.h"

/*
 * [Implementation-defined] Jaime (UPV): the patterns are of the NFs, and some of a few octets, like nested repetitions, take all the memory when
 * they are compiled, which makes a copy of what is repeated for each time. The ones that have more characters than these, with the copies, or
 * back references, match nothing.
 */
#define MAX_LEN 256
#define MAX_EXPANDED 1000

static bool is_cheap(const char *pattern);

bool ogs_sbi_pattern_matches(const char *pattern, const char *text, bool is_whole)
{
    regex_t regex;
    regmatch_t match;
    bool matches;

    ogs_assert(pattern);
    ogs_assert(text);

    if (!is_cheap(pattern) || regcomp(&regex, pattern, REG_EXTENDED)) {
        ogs_error("Invalid pattern, or too large [%.*s]", MAX_LEN, pattern);
        return false;
    }
    matches = !regexec(&regex, text, 1, &match, 0) && (!is_whole || (!match.rm_so && !text[match.rm_eo]));
    regfree(&regex);
    return matches;
}

static const char *skip_brackets(const char *p);
static int get_copies(const char **p);

static bool is_cheap(const char *pattern)
{
    int before[MAX_LEN];        /* what is before each group that is open */
    int depth = 0, size = 0, last = 0;
    const char *p;

    if (strlen(pattern) > MAX_LEN)
        return false;
    for (p = pattern; *p; p++) {
        int copies = 1;

        switch (*p) {
        case '(':
            before[depth++] = size;
            size = last = 0;
            continue;
        case ')':
            if (!depth)
                return false;
            last = size;
            size += before[--depth];
            break;
        case '*':
        case '?':
        case '+':
        case '{':
            copies = get_copies(&p);
            if (!copies)
                return false;
            size += last * (copies - 1);
            last *= copies;
            break;
        case '[':
            p = skip_brackets(p);
            if (!p)
                return false;
            size += last = 1;
            break;
        case '\\':
            if (!*++p || isdigit((unsigned char)*p))
                return false;
            size += last = 1;
            break;
        default:
            size += last = 1;
        }
        if (size > MAX_EXPANDED)
            return false;
    }
    return true;
}

/* How many times a repetition writes what it repeats, 0 if it is not valid or too many; p is left in its last character */
static int get_copies(const char **p)
{
    const char *end = NULL;
    unsigned long least, most;
    char *next = NULL;

    if (**p == '+')
        return 2;       /* a+ is aa* */
    if (**p != '{')
        return 1;
    end = strchr(*p, '}');
    if (!end || !isdigit((unsigned char)(*p)[1]))
        return 0;
    least = most = strtoul(*p + 1, &next, 10);
    if (*next == ',')
        most = next + 1 == end ? least + 1 : isdigit((unsigned char)next[1]) ? strtoul(next + 1, &next, 10) : 0;
    if (*next == ',')
        next++;
    if (next != end || least > MAX_EXPANDED || most > MAX_EXPANDED)
        return 0;
    *p = end;
    return ogs_max(ogs_max(least, most), 1);
}

/* The last character of a bracket expression, NULL if it does not end */
static const char *skip_brackets(const char *p)
{
    p++;
    if (*p == '^')
        p++;
    if (*p == ']')
        p++;
    for (; *p && *p != ']'; p++)
        if (*p == '[' && (p[1] == ':' || p[1] == '.' || p[1] == '=')) {
            char type = p[1];

            for (p += 2; *p && !(*p == type && p[1] == ']'); p++)
                ;
            if (!*p)
                return NULL;
            p++;
        }
    return *p ? p : NULL;
}
