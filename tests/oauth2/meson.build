# Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>

# This file is part of Open5GS.

# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU Affero General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.

# OAuth 2.0 access tokens (TS 29.510 clause 5.4, TS 29.500 clause 6.7.3, TS 33.501 clause 13.4.1): the token library of lib/sbi
oauth2_unit_exe = executable('oauth2',
    sources : files('oauth2-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('oauth2', oauth2_unit_exe, is_parallel : false, suite: 'unit')

# The authorization server of the NRF (Nnrf_AccessToken): the token endpoint and the Retrieve Key Request custom operation
nrf_oauth2_unit_exe = executable('nrf-oauth2',
    sources : files('nrf-oauth2-test.c'),
    include_directories : include_directories('../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libnrf_dep)

test('nrf-oauth2', nrf_oauth2_unit_exe, is_parallel : false, suite: 'unit')

# The NF service consumer: a token from the NRF before the request, kept for the next, not used again after a Bearer challenge
oauth2_consumer_unit_exe = executable('oauth2-consumer',
    sources : files('oauth2-consumer-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('oauth2-consumer', oauth2_consumer_unit_exe, is_parallel : false, suite: 'unit')

# The Client Credentials Assertion (TS 33.501 clause 13.3.8, TS 29.500 clause 6.7.5.2): built, verified, and refused with its four causes
oauth2_cca_unit_exe = executable('oauth2-cca',
    sources : files('oauth2-cca-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('oauth2-cca', oauth2_cca_unit_exe, is_parallel : false, suite: 'unit')

# The configuration parser of every NF with an sbi section leaves the "oauth2" section to the sbi library (no "unknown key" warning)
oauth2_nf_keys_unit_exe = executable('oauth2-nf-keys',
    sources : files('oauth2-nf-keys-test.c'))

test('oauth2-nf-keys', oauth2_nf_keys_unit_exe,
    args : [join_paths(meson.project_source_root(), 'src')], is_parallel : false, suite: 'unit')
