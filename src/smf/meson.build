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

smf_conf = configuration_data()

smf_headers = ('''
    net/if.h
    netinet/ip.h
    netinet/ip6.h
    netinet/ip_icmp.h
    netinet/icmp6.h
'''.split())

foreach h : smf_headers
    if cc.has_header(h)
        define = 'HAVE_' + h.underscorify().to_upper()
        smf_conf.set(define, 1)
    endif
endforeach

configure_file(output : 'smf-config.h', configuration : smf_conf)

libsmf_sources = files('''
    event.h
    timer.h
    context.h
    smf-sm.h
    gtp-path.h
    dhcp4-client.h
    dhcp6-relay.h
    gn-build.h
    gn-handler.h
    s5c-build.h
    s5c-handler.h
    fd-path.h
    gx-handler.h
    gy-handler.h
    pfcp-path.h
    n4-build.h
    iptv.h
    vn-group.h
    charging-pause.h
    hr-sbo.h
    tsn-cuc.h
    umic.h
    n4-handler.h
    binding.h
    nnrf-handler.h
    nudm-build.h
    nudm-handler.h
    nsmf-build.h
    nsmf-handler.h
    namf-build.h
    namf-handler.h
    npcf-build.h
    npcf-handler.h
    sbi-path.h
    gsmue-message.h
    gsm-build.h
    gsm-handler.h
    nas-path.h
    ngap-build.h
    ngap-handler.h
    ngap-path.h
    local-path.h
    metrics.h
    pdu-info.h
    nmbsmf-handler.h
    mbs-nrf.h
    mbs-upf-nrf.h
    mbs-update.h
    mbs-subsc.h
    mbs-ctxcons.h
    mbs-ctxsubsc.h
    mbs-redirect.h
    mbs-features.h
    mbs-http.h
    mbs-legs.h
    mbs-n3mb.h
    mbs-n19mb.h
    mbs-indiv.h
    mbs-mobility.h
    mbs-assistance.h
    mbs-security.h
    mbs-removal.h
    mbs-timer.h
    n4mb-ids.h
    mbs-restore.h
    mbs-retained.h
    mbs-tmgi.h
    mbs-charging.h
    mbs-chf.h
    pdu-chf.h
    mbs-chf-info.h
    mbs-pcf.h
    n4mb-build.h
    n4mb-handler.h
    mbs-nas.h
    mbs-qosflow.h
    mbs-activity.h
    mbs-join.h
    mbs-aoi.h
    mbs-aoi-delivery.h
    test-only-mbs-join.h

    init.c
    event.c
    timer.c
    context.c
    smf-sm.c
    gsm-sm.c
    pfcp-sm.c
    gtp-path.c
    dhcp4-client.c
    dhcp6-relay.c
    gn-build.c
    gn-handler.c
    s5c-build.c
    s5c-handler.c
    fd-path.c
    gx-path.c
    gy-path.c
    s6b-path.c
    gx-handler.c
    gy-handler.c
    pfcp-path.c
    n4-build.c
    iptv.c
    vn-group.c
    charging-pause.c
    hr-sbo.c
    tsn-cuc.c
    umic.c
    n4-handler.c
    binding.c
    nnrf-handler.c
    nudm-build.c
    nudm-handler.c
    nsmf-build.c
    nsmf-handler.c
    namf-build.c
    namf-handler.c
    npcf-build.c
    npcf-handler.c
    sbi-path.c
    gsmue-message.c
    gsm-build.c
    gsm-handler.c
    nas-path.c
    ngap-build.c
    ngap-handler.c
    ngap-path.c
    local-path.c
    metrics.c
    pdu-info.c
    ../../lib/metrics/prometheus/json_pager.c
    nmbsmf-handler.c
    mbs-nrf.c
    mbs-upf-nrf.c
    mbs-update.c
    mbs-subsc.c
    mbs-ctxcons.c
    mbs-ctxsubsc.c
    mbs-redirect.c
    mbs-features.c
    mbs-http.c
    mbs-legs.c
    mbs-n3mb.c
    mbs-n19mb.c
    mbs-indiv.c
    mbs-mobility.c
    mbs-assistance.c
    mbs-security.c
    mbs-removal.c
    mbs-timer.c
    n4mb-ids.c
    mbs-restore.c
    mbs-retained.c
    mbs-tmgi.c
    mbs-charging.c
    mbs-chf.c
    pdu-chf.c
    mbs-chf-info.c
    mbs-pcf.c
    mbs-amf-area.c
    mbs-pcc.c
    n4mb-build.c
    n4mb-handler.c
    mbs-nas.c
    mbs-join.c
    mbs-qosflow.c
    mbs-activity.c
    mbs-aoi.c
    mbs-aoi-delivery.c
    test-only-mbs-join.c
'''.split())

libsmf = static_library('smf',
    sources : libsmf_sources,
    dependencies : [libmetrics_dep,
                    libsbi_dep,
                    libngap_dep,
                    libnas_5gs_dep,
                    libdiameter_gx_dep,
                    libdiameter_gy_dep,
                    libdiameter_s6b_dep,
                    libpfcp_dep],
    install : false)

libsmf_dep = declare_dependency(
    link_with : libsmf,
    dependencies : [libmetrics_dep,
                    libsbi_dep,
                    libngap_dep,
                    libnas_5gs_dep,
                    libdiameter_gx_dep,
                    libdiameter_gy_dep,
                    libdiameter_s6b_dep,
                    libpfcp_dep])

smf_sources = files('''
    app.c
    ../main.c
'''.split())

executable('open5gs-smfd',
    sources : smf_sources,
    c_args : '-DDEFAULT_CONFIG_FILENAME="@0@/smf.yaml"'.format(open5gs_sysconfdir),
    include_directories : srcinc,
    dependencies : libsmf_dep,
    install_rpath : libdir,
    install : true)
