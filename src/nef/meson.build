# Copyright (C) 2019-2022 by Sukchan Lee <acetcom@gmail.com>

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

libnef_sources = files('''
    context.c
    event.c
    sbi-path.c
    nef-sm.c

    json.c
    schema.c
    txn.c
    resource.c
    northbound.c
    af-token.c
    notify.c
    area.c
    intended-area.c
    mb-smf.c
    mbs-tmgi.c
    mbs-session.c
    mbs-subsc.c
    mbs-pp.c
    mbsf.c
    group-msg.c
    iptv.c

    init.c
'''.split())

libm_dep = cc.find_library('m', required : false)

libnef = static_library('nef',
    sources : libnef_sources,
    dependencies : [libsbi_dep, libm_dep],
    install : false)

libnef_dep = declare_dependency(
    link_with : libnef,
    dependencies : [libsbi_dep, libm_dep])

nef_sources = files('''
    app.c
    ../main.c
'''.split())

executable('open5gs-nefd',
    sources : nef_sources,
    c_args : '-DDEFAULT_CONFIG_FILENAME="@0@/nef.yaml"'.format(open5gs_sysconfdir),
    include_directories : srcinc,
    dependencies : libnef_dep,
    install_rpath : libdir,
    install : true)
