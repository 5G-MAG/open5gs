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

#ifndef OGS_SBI_PATTERN_H
#define OGS_SBI_PATTERN_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Whether the text matches a regular expression that another NF gave: all of it, if is_whole, or a part of it. A pattern that is not valid, or
 * that would take too much memory, matches nothing.
 */
bool ogs_sbi_pattern_matches(const char *pattern, const char *text, bool is_whole);

/* Whether the pattern is small enough to be compiled: a pattern of more than 256 characters, or of more than 1000 with its repetitions written out, is not */
bool ogs_sbi_pattern_is_cheap(const char *pattern);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_PATTERN_H */
