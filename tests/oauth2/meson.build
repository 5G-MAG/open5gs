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
