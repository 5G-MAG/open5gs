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

testunit_unit_sources = files('''
    abts-main.c
    proto-message-test.c
    s1ap-message-test.c
    nas-message-test.c
    nas-qos-parse-test.c
    gtp-message-test.c
    ngap-message-test.c
    sbi-message-test.c
    security-test.c
    nrf-discovery-test.c
    pfcp-qer-test.c
    crash-test.c
    pfcp-types-test.c
    mbs-nas-container-test.c
    mbs-join-test.c
    mbs-join-relay-test.c
    test-only-mbs-join-test.c
    ../../src/smf/mbs-nas.c
    ../../src/smf/mbs-join.c
    ../../src/smf/mbs-assoc.c
    ../../src/smf/ngap-build.c
    ../../src/smf/mbs-config.c
    ../../src/smf/mbs-qos.c
    ../../src/smf/test-only-mbs-join.c
'''.split())

testunit_unit_exe = executable('unit',
    sources : testunit_unit_sources,
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    include_directories : include_directories('../../src/smf'),
    dependencies : [libs1ap_dep,
                    libgtp_dep,
                    libpfcp_dep,
                    libngap_dep,
                    libnas_eps_dep,
                    libpfcp_dep,
                    libnas_5gs_dep,
                    libsbi_dep,
                    libmetrics_dep,
                    libdiameter_gx_dep,
                    libdiameter_gy_dep,
                    libdiameter_s6b_dep,
                    libpfcp_dep])

test('unit', testunit_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_unit_exe = executable('amf-mbs',
    sources : files('amf-mbs-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbs', amf_mbs_unit_exe, is_parallel : false, suite: 'unit')

amf_qmc_unit_exe = executable('amf-qmc',
    sources : files('amf-qmc-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-qmc', amf_qmc_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_context_unit_exe = executable('amf-mbs-context',
    sources : files('amf-mbs-context-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=amf_mbs_multicast_gnb_context_sbi_discover_and_send',
                 '-Wl,--wrap=ngap_send_distribution_release_response',
                 '-Wl,--wrap=ngap_send_distribution_setup_failure',
                 '-Wl,--wrap=ngap_send_distribution_setup_response',
                 '-Wl,--wrap=ngap_send_to_gnb',
                 '-Wl,--wrap=amf_sbi_send_mbs_broadcast_context_status_notify',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=amf_sbi_send_mbs_broadcast_ngran_event',
                 '-Wl,--wrap=amf_sbi_send_mbs_broadcast_transport_request',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libamf_dep)

test('amf-mbs-context', amf_mbs_context_unit_exe, is_parallel : false, suite: 'unit')

amf_inactive_unit_exe = executable('amf-inactive',
    sources : files('amf-inactive-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-inactive', amf_inactive_unit_exe, is_parallel : false, suite: 'unit')

amf_nas_repeat_unit_exe = executable('amf-nas-repeat',
    sources : files('amf-nas-repeat-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-nas-repeat', amf_nas_repeat_unit_exe, is_parallel : false, suite: 'unit')

amf_paging_unit_exe = executable('amf-paging',
    sources : files('amf-paging-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=amf_sbi_send_activating_session'],
    dependencies : libamf_dep)
test('amf-paging', amf_paging_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_ue_unit_exe = executable('amf-mbs-ue',
    sources : files('amf-mbs-ue-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libamf_dep)

test('amf-mbs-ue', amf_mbs_ue_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_unit_exe = executable('amf-mbsr',
    sources : files('amf-mbsr-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client',
        '-Wl,--wrap=amf_sess_sbi_discover_and_send'],
    dependencies : libamf_dep)

test('amf-mbsr', amf_mbsr_unit_exe, is_parallel : false, suite: 'unit')

amf_evts_unit_exe = executable('amf-evts',
    sources : files('amf-evts-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libamf_dep)

test('amf-evts', amf_evts_unit_exe, is_parallel : false, suite: 'unit')

mme_s1ap_unit_exe = executable('mme-s1ap',
    sources : files('mme-s1ap-test.c'),
    include_directories : include_directories('../../src/mme'),
    c_args : testunit_core_cc_flags,
    dependencies : libmme_dep)

test('mme-s1ap', mme_s1ap_unit_exe, is_parallel : false, suite: 'unit')

nrf_mbs_unit_exe = executable('nrf-mbs',
    sources : files('nrf-mbs-test.c'),
    include_directories : include_directories('../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=nrf_nnrf_nfm_send_nf_status_notify_all'],
    dependencies : libnrf_dep)

test('nrf-mbs', nrf_mbs_unit_exe, is_parallel : false, suite: 'unit')

sbi_cca_unit_exe = executable('sbi-cca',
    sources : files('sbi-cca-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-cca', sbi_cca_unit_exe, is_parallel : false, suite: 'unit')

sbi_problem_unit_exe = executable('sbi-problem',
    sources : files('sbi-problem-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-problem', sbi_problem_unit_exe, is_parallel : false, suite: 'unit')

sbi_client_unit_exe = executable('sbi-client',
    sources : files('sbi-client-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-client', sbi_client_unit_exe, is_parallel : false, suite: 'unit')

sbi_server_unit_exe = executable('sbi-server',
    sources : files('sbi-server-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-server', sbi_server_unit_exe, is_parallel : false, suite: 'unit')

sbi_peer_info_unit_exe = executable('sbi-peer-info',
    sources : files('sbi-peer-info-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-peer-info', sbi_peer_info_unit_exe, is_parallel : false, suite: 'unit')

sbi_availability_unit_exe = executable('sbi-availability',
    sources : files('sbi-availability-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-availability', sbi_availability_unit_exe, is_parallel : false, suite: 'unit')

sbi_discovery_unit_exe = executable('sbi-discovery',
    sources : files('sbi-discovery-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-discovery', sbi_discovery_unit_exe, is_parallel : false, suite: 'unit')

scp_sbi_unit_exe = executable('scp-sbi',
    sources : files('scp-sbi-test.c'),
    include_directories : include_directories('../../src/scp'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libscp_dep)

test('scp-sbi', scp_sbi_unit_exe, is_parallel : false, suite: 'unit')

scp_tls_unit_exe = executable('scp-tls',
    sources : files('scp-tls-test.c'),
    include_directories : include_directories('../../src/scp'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libscp_dep)

test('scp-tls', scp_tls_unit_exe, is_parallel : false, suite: 'unit')

nrf_access_token_unit_exe = executable('nrf-access-token',
    sources : files('nrf-access-token-test.c'),
    include_directories : include_directories('../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : '-Wl,--wrap=ogs_sbi_stream_find_by_id',
    dependencies : libnrf_dep)

test('nrf-access-token', nrf_access_token_unit_exe, is_parallel : false, suite: 'unit')

nrf_profile_unit_exe = executable('nrf-profile',
    sources : files('nrf-profile-test.c'),
    include_directories : include_directories('../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libnrf_dep)

test('nrf-profile', nrf_profile_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_unit_exe = executable('smf-mbs',
    sources : files('smf-mbs-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_sbi_send_mbs_multicast_n2_message_transfer',
                 '-Wl,--wrap=smf_sbi_send_mbs_multicast_n3mb_path_failure',
                 '-Wl,--wrap=smf_sbi_send_mbs_status_notify',
                 '-Wl,--wrap=smf_sbi_old_discover_and_send',
                 '-Wl,--wrap=smf_namf_comm_send_n1_n2_message_transfer',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_log_printf',
                 '-Wl,--wrap=smf_5gc_pfcp_send_qos_flow_list_modification_request'],
    dependencies : libsmf_dep)

test('smf-mbs', smf_mbs_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_nrf_unit_exe = executable('smf-mbs-nrf',
    sources : files('smf-mbs-nrf-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : '-Wl,--wrap=ogs_log_printf',
    dependencies : libsmf_dep)

test('smf-mbs-nrf', smf_mbs_nrf_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_context_unit_exe = executable('smf-mbs-context',
    sources : files('smf-mbs-context-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-context', smf_mbs_context_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_update_unit_exe = executable('smf-mbs-update',
    sources : files('smf-mbs-update-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-update', smf_mbs_update_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_select_unit_exe = executable('smf-mbs-select',
    sources : files('smf-mbs-select-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-select', smf_mbs_select_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_upfs_unit_exe = executable('smf-mbs-upfs',
    sources : files('smf-mbs-upfs-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ngap_build_distribution_setup_response_transfer'],
    dependencies : libsmf_dep)

test('smf-mbs-upfs', smf_mbs_upfs_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_upf_nrf_unit_exe = executable('smf-mbs-upf-nrf',
    sources : files('smf-mbs-upf-nrf-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-upf-nrf', smf_mbs_upf_nrf_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_areas_unit_exe = executable('smf-mbs-areas',
    sources : files('smf-mbs-areas-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-areas', smf_mbs_areas_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_activity_unit_exe = executable('smf-mbs-activity',
    sources : files('smf-mbs-activity-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-activity', smf_mbs_activity_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_pcc_unit_exe = executable('smf-mbs-pcc',
    sources : files('smf-mbs-pcc-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-pcc', smf_mbs_pcc_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_chf_unit_exe = executable('smf-mbs-chf',
    sources : files('smf-mbs-chf-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-chf', smf_mbs_chf_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_tmgi_unit_exe = executable('smf-mbs-tmgi',
    sources : files('smf-mbs-tmgi-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-tmgi', smf_mbs_tmgi_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_qos_unit_exe = executable('smf-mbs-qos',
    sources : files('smf-mbs-qos-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-qos', smf_mbs_qos_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_redirect_unit_exe = executable('smf-mbs-redirect',
    sources : files('smf-mbs-redirect-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-redirect', smf_mbs_redirect_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_restore_unit_exe = executable('smf-mbs-restore',
    sources : files('smf-mbs-restore-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-restore', smf_mbs_restore_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_copy_unit_exe = executable('smf-mbs-copy',
    sources : files('smf-mbs-copy-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_mbs_individual_multicast_changed'],
    dependencies : libsmf_dep)

test('smf-mbs-copy', smf_mbs_copy_unit_exe, is_parallel : false, suite: 'unit', timeout : 180)

smf_qos_modify_unit_exe = executable('smf-qos-modify',
    sources : files('smf-qos-modify-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_sbi_send_sm_context_update_error',
                 '-Wl,--wrap=smf_sbi_send_hsmf_update_error',
                 '-Wl,--wrap=smf_5gc_pfcp_send_qos_flow_list_modification_request'],
    dependencies : libsmf_dep)

test('smf-qos-modify', smf_qos_modify_unit_exe, is_parallel : false, suite: 'unit')

smf_n4_unit_exe = executable('smf-n4',
    sources : files('smf-n4-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-n4', smf_n4_unit_exe, is_parallel : false, suite: 'unit')

smf_individual_unit_exe = executable('smf-individual',
    sources : files('smf-individual-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=smf_namf_comm_send_n1_n2_message_transfer',
                 '-Wl,--wrap=smf_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_diam_is_relay_or_app_advertised',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libsmf_dep)

test('smf-individual', smf_individual_unit_exe, is_parallel : false, suite: 'unit')

smf_iptv_unit_exe = executable('smf-iptv',
    sources : files('smf-iptv-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=smf_namf_comm_send_n1_n2_message_transfer',
                 '-Wl,--wrap=smf_sbi_discover_and_send'],
    dependencies : libsmf_dep)

test('smf-iptv', smf_iptv_unit_exe, is_parallel : false, suite: 'unit')

upf_mbs_tunnel_unit_exe = executable('upf-mbs-tunnel',
    sources : files('upf-mbs-tunnel-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-mbs-tunnel', upf_mbs_tunnel_unit_exe, is_parallel : false, suite: 'unit')

upf_n19mb_unit_exe = executable('upf-n19mb',
    sources : files('upf-n19mb-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=ogs_pfcp_send_error_message',
                 '-Wl,--wrap=upf_pfcp_send_session_report_request'],
    dependencies : libupf_dep)

test('upf-n19mb', upf_n19mb_unit_exe, is_parallel : false, suite: 'unit')

upf_smf_set_unit_exe = executable('upf-smf-set',
    sources : files('upf-smf-set-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : testunit_core_cc_flags,
    dependencies : libupf_dep)

test('upf-smf-set', upf_smf_set_unit_exe, is_parallel : false, suite: 'unit')

upf_nrf_unit_exe = executable('upf-nrf',
    sources : files('upf-nrf-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-nrf', upf_nrf_unit_exe, is_parallel : false, suite: 'unit')

upf_group_router_unit_exe = executable('upf-group-router',
    sources : files('upf-group-router-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : testunit_core_cc_flags,
    dependencies : libupf_dep)

test('upf-group-router', upf_group_router_unit_exe, is_parallel : false, suite: 'unit')

upf_iptv_unit_exe = executable('upf-iptv',
    sources : files('upf-iptv-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=ogs_pfcp_send_error_message',
                 '-Wl,--wrap=ogs_pfcp_send_error_message_failed_pdr',
                 '-Wl,--wrap=upf_pfcp_send_session_report_request',
                 '-Wl,--wrap=multicastrouter_join',
                 '-Wl,--wrap=multicastrouter_leave'],
    dependencies : libupf_dep)

test('upf-iptv', upf_iptv_unit_exe, is_parallel : false, suite: 'unit')

multicastrouter_unit_exe = executable('multicastrouter',
    sources : files('multicastrouter-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : [libcore_dep, libmulticastrouter_dep])

test('multicastrouter', multicastrouter_unit_exe, is_parallel : false, suite: 'unit')

nas_bitrate_unit_exe = executable('nas-bitrate',
    sources : files('nas-bitrate-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libnas_5gs_dep)

test('nas-bitrate', nas_bitrate_unit_exe, is_parallel : false, suite: 'unit')

dbi_document_unit_exe = executable('dbi-document',
    sources : files('dbi-document-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libdbi_dep)

test('dbi-document', dbi_document_unit_exe, is_parallel : false, suite: 'unit')

pfcp_bitrate_unit_exe = executable('pfcp-bitrate',
    sources : files('pfcp-bitrate-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-bitrate', pfcp_bitrate_unit_exe, is_parallel : false, suite: 'unit')

sbi_json_body_unit_exe = executable('sbi-json-body',
    sources : files('sbi-json-body-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-json-body', sbi_json_body_unit_exe, is_parallel : false, suite: 'unit')

foreach nf, dep : {'amf' : libamf_dep, 'ausf' : libausf_dep, 'bsf' : libbsf_dep, 'nef' : libnef_dep, 'nrf' : libnrf_dep,
        'nssf' : libnssf_dep, 'pcf' : libpcf_dep, 'smf' : libsmf_dep, 'udm' : libudm_dep, 'udr' : libudr_dep}
    sbi_routes_unit_exe = executable('sbi-routes-' + nf,
        sources : files('sbi-routes-test.c'),
        include_directories : include_directories('../../src/' + nf),
        c_args : [testunit_core_cc_flags, sbi_cc_flags, '-DNF=' + nf, '-DNF_TYPE=OpenAPI_nf_type_' + nf.to_upper()],
        link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                     '-Wl,--wrap=ogs_sbi_discover_and_send'],
        dependencies : dep)

    test('sbi-routes-' + nf, sbi_routes_unit_exe, is_parallel : false, suite: 'unit')
endforeach

sbi_jwt_unit_exe = executable('sbi-jwt',
    sources : files('sbi-jwt-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-jwt', sbi_jwt_unit_exe, is_parallel : false, suite: 'unit')

sbi_oauth2_unit_exe = executable('sbi-oauth2',
    sources : files('sbi-oauth2-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-oauth2', sbi_oauth2_unit_exe, is_parallel : false, suite: 'unit')

bsf_mbs_unit_exe = executable('bsf-mbs',
    sources : files('bsf-mbs-test.c'),
    include_directories : include_directories('../../src/bsf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send'],
    dependencies : libbsf_dep)

test('bsf-mbs', bsf_mbs_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_unit_exe = executable('pcf-mbs',
    sources : files('pcf-mbs-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send'],
    dependencies : libpcf_dep)

test('pcf-mbs', pcf_mbs_unit_exe, is_parallel : false, suite: 'unit')

pcf_iptv_unit_exe = executable('pcf-iptv',
    sources : files('pcf-iptv-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libpcf_dep)

test('pcf-iptv', pcf_iptv_unit_exe, is_parallel : false, suite: 'unit')

udr_mbs_unit_exe = executable('udr-mbs',
    sources : files('udr-mbs-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_dbi_subscription_data',
                 '-Wl,--wrap=ogs_dbi_document_find',
                 '-Wl,--wrap=ogs_dbi_document_insert',
                 '-Wl,--wrap=ogs_dbi_document_update',
                 '-Wl,--wrap=ogs_dbi_document_delete'],
    dependencies : libudr_dep)

test('udr-mbs', udr_mbs_unit_exe, is_parallel : false, suite: 'unit')

udr_application_data_unit_exe = executable('udr-application-data',
    sources : files('udr-application-data-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_dbi_document_find',
                 '-Wl,--wrap=ogs_dbi_document_insert',
                 '-Wl,--wrap=ogs_dbi_document_update',
                 '-Wl,--wrap=ogs_dbi_document_delete'],
    dependencies : libudr_dep)

test('udr-application-data', udr_application_data_unit_exe, is_parallel : false, suite: 'unit')

udm_mbs_unit_exe = executable('udm-mbs',
    sources : files('udm-mbs-test.c'),
    include_directories : include_directories('../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libudm_dep)

test('udm-mbs', udm_mbs_unit_exe, is_parallel : false, suite: 'unit')

nef_unit_link_args = ['-Wl,--wrap=ogs_sbi_server_start_all',
                      '-Wl,--wrap=ogs_sbi_server_stop_all',
                      '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                      '-Wl,--wrap=ogs_sbi_discover_and_send',
                      '-Wl,--wrap=ogs_sbi_client_send_request']

foreach nef_test : ['nef', 'nef-mbs-tmgi', 'nef-mbs-session', 'nef-mbs-ingest',
                     'nef-group-msg', 'nef-mbs-pp', 'nef-iptv', 'nef-af-token']
    nef_unit_exe = executable(nef_test,
        sources : files(nef_test + '-test.c', 'nef-fixture.c'),
        include_directories : include_directories('../../src/nef'),
        c_args : [testunit_core_cc_flags, sbi_cc_flags],
        link_args : nef_unit_link_args,
        dependencies : libnef_dep)

    test(nef_test, nef_unit_exe, is_parallel : false, suite: 'unit')
endforeach
