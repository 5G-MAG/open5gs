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

#if !defined(OGS_TEST_INSIDE) && !defined(OGS_TEST_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef TEST_COMMON_OAUTH2_H
#define TEST_COMMON_OAUTH2_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * With TEST_OAUTH2=scp or TEST_OAUTH2=direct in the environment, the NFs of the test ask for an access token in each request (TS 33.501 clause
 * 13.4.1), and they reach each other through the SCP of the configuration or without it. Returns the configuration file for that, made
 * of conf_file with keys that are generated each time and that are removed at the end; conf_file itself without TEST_OAUTH2.
 */
const char *test_oauth2_configure(const char *conf_file);
bool test_oauth2_is_enabled(void);
/* The "Authorization" header field with a token for the NF service that the URL is of, to be freed; NULL if it needs none */
char *test_oauth2_header(const char *url);

#ifdef __cplusplus
}
#endif

#endif /* TEST_COMMON_OAUTH2_H */
