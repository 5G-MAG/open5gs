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
    ../../src/smf/mbs-qosflow.c
    ../../src/smf/ngap-build.c
    ../../src/smf/mbs-assistance.c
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

amf_mbs_ran_failure_unit_exe = executable('amf-mbs-ran-failure',
    sources : files('amf-mbs-ran-failure-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbs-ran-failure', amf_mbs_ran_failure_unit_exe, is_parallel : false, suite: 'unit')

amf_path_switch_ack_unit_exe = executable('amf-path-switch-ack',
    sources : files('amf-path-switch-ack-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-path-switch-ack', amf_path_switch_ack_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_n2_transfer_unit_exe = executable('amf-mbs-n2-transfer',
    sources : files('amf-mbs-n2-transfer-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response'],
    dependencies : libamf_dep)

test('amf-mbs-n2-transfer', amf_mbs_n2_transfer_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_paging_area_unit_exe = executable('amf-mbs-paging-area',
    sources : files('amf-mbs-paging-area-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbs-paging-area', amf_mbs_paging_area_unit_exe, is_parallel : false, suite: 'unit')

amf_notification_response_unit_exe = executable('amf-notification-response',
    sources : files('amf-notification-response-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=nas_5gs_send_service_accept'],
    dependencies : libamf_dep)

test('amf-notification-response', amf_notification_response_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_distribution_setup_unit_exe = executable('amf-mbs-distribution-setup',
    sources : files('amf-mbs-distribution-setup-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=amf_mbs_multicast_gnb_context_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ngap_send_distribution_setup_failure'],
    dependencies : libamf_dep)

test('amf-mbs-distribution-setup', amf_mbs_distribution_setup_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_broadcast_handlers_unit_exe = executable('amf-mbs-broadcast-handlers',
    sources : files('amf-mbs-broadcast-handlers-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_method_not_allowed',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libamf_dep)

test('amf-mbs-broadcast-handlers', amf_mbs_broadcast_handlers_unit_exe, is_parallel : false, suite: 'unit')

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
                 '-Wl,--wrap=ngap_send_to_gnb',
                 '-Wl,--wrap=amf_sbi_send_mbs_broadcast_context_status_notify',
                 '-Wl,--wrap=amf_sbi_send_mbs_broadcast_transport_request',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libamf_dep)

test('amf-mbs-context', amf_mbs_context_unit_exe, is_parallel : false, suite: 'unit')

amf_evts_unit_exe = executable('amf-evts',
    sources : files('amf-evts-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libamf_dep)

test('amf-evts', amf_evts_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_set_unit_exe = executable('amf-mbs-set',
    sources : files('amf-mbs-set-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libamf_dep)

test('amf-mbs-set', amf_mbs_set_unit_exe, is_parallel : false, suite: 'unit')

nrf_profile_changed_unit_exe = executable('nrf-profile-changed',
    sources : files('nrf-profile-changed-test.c'),
    include_directories : include_directories('../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libnrf_dep)

test('nrf-profile-changed', nrf_profile_changed_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_policy_unit_exe = executable('pcf-mbs-policy',
    sources : files('pcf-mbs-policy-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-policy', pcf_mbs_policy_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_auth_unit_exe = executable('pcf-mbs-auth',
    sources : files('pcf-mbs-auth-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-auth', pcf_mbs_auth_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_udr_data_unit_exe = executable('pcf-mbs-udr-data',
    sources : files('pcf-mbs-udr-data-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-udr-data', pcf_mbs_udr_data_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_sbi_unit_exe = executable('pcf-mbs-sbi',
    sources : files('pcf-mbs-sbi-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-sbi', pcf_mbs_sbi_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_charging_unit_exe = executable('pcf-mbs-charging',
    sources : files('pcf-mbs-charging-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-charging', pcf_mbs_charging_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_qoschar_unit_exe = executable('pcf-mbs-qoschar',
    sources : files('pcf-mbs-qoschar-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-qoschar', pcf_mbs_qoschar_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_redirect_unit_exe = executable('pcf-mbs-redirect',
    sources : files('pcf-mbs-redirect-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-redirect', pcf_mbs_redirect_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_triggers_unit_exe = executable('pcf-mbs-triggers',
    sources : files('pcf-mbs-triggers-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-triggers', pcf_mbs_triggers_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_failure_unit_exe = executable('pcf-mbs-failure',
    sources : files('pcf-mbs-failure-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libpcf_dep)

test('pcf-mbs-failure', pcf_mbs_failure_unit_exe, is_parallel : false, suite: 'unit')

bsf_mbs_binding_unit_exe = executable('bsf-mbs-binding',
    sources : files('bsf-mbs-binding-test.c'),
    include_directories : include_directories('../../src/bsf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libbsf_dep)

test('bsf-mbs-binding', bsf_mbs_binding_unit_exe, is_parallel : false, suite: 'unit')

udr_mbs_policy_unit_exe = executable('udr-mbs-policy',
    sources : files('udr-mbs-policy-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-mbs-policy', udr_mbs_policy_unit_exe, is_parallel : false, suite: 'unit')

udr_iptv_config_unit_exe = executable('udr-iptv-config',
    sources : files('udr-iptv-config-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-iptv-config', udr_iptv_config_unit_exe, is_parallel : false, suite: 'unit')

udr_identity_unit_exe = executable('udr-identity',
    sources : files('udr-identity-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_dbi_msisdn_data'],
    dependencies : libudr_dep)

test('udr-identity', udr_identity_unit_exe, is_parallel : false, suite: 'unit')

udm_identity_unit_exe = executable('udm-identity',
    sources : files('udm-identity-test.c'),
    include_directories : include_directories('../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudm_dep)

test('udm-identity', udm_identity_unit_exe, is_parallel : false, suite: 'unit')

udm_pp_unit_exe = executable('udm-pp',
    sources : files('udm-pp-test.c'),
    include_directories : include_directories('../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri'],
    dependencies : libudm_dep)

test('udm-pp', udm_pp_unit_exe, is_parallel : false, suite: 'unit')

udr_app_subs_unit_exe = executable('udr-app-subs',
    sources : files('udr-app-subs-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-app-subs', udr_app_subs_unit_exe, is_parallel : false, suite: 'unit')

udr_iptv_yaml_unit_exe = executable('udr-iptv-yaml',
    sources : files('udr-iptv-yaml-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-iptv-yaml', udr_iptv_yaml_unit_exe, is_parallel : false, suite: 'unit')
foreach refused : ['no-id', 'supi-and-group', 'no-channel', 'same-id-twice', 'id-with-capitals', 'unknown-access-status']
    test('udr-iptv-yaml-' + refused, udr_iptv_yaml_unit_exe, args : [refused], is_parallel : false, suite: 'unit')
endforeach

udr_mbsr_operation_allowed_unit_exe = executable('udr-mbsr-operation-allowed',
    sources : files('udr-mbsr-operation-allowed-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libudr_dep, libdbi_dep])

test('udr-mbsr-operation-allowed', udr_mbsr_operation_allowed_unit_exe, is_parallel : false, suite: 'unit')

udr_cag_data_unit_exe = executable('udr-cag-data',
    sources : files('udr-cag-data-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libudr_dep, libdbi_dep])

test('udr-cag-data', udr_cag_data_unit_exe, is_parallel : false, suite: 'unit')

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
    dependencies : libamf_dep)

test('amf-paging', amf_paging_unit_exe, is_parallel : false, suite: 'unit')

amf_mbs_ue_unit_exe = executable('amf-mbs-ue',
    sources : files('amf-mbs-ue-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=amf_sbi_send_ue_reachability_info_notify'],
    dependencies : libamf_dep)

test('amf-mbs-ue', amf_mbs_ue_unit_exe, is_parallel : false, suite: 'unit')

mme_s1ap_unit_exe = executable('mme-s1ap',
    sources : files('mme-s1ap-test.c'),
    include_directories : include_directories('../../src/mme'),
    c_args : testunit_core_cc_flags,
    dependencies : libmme_dep)

test('mme-s1ap', mme_s1ap_unit_exe, is_parallel : false, suite: 'unit')

sbi_problem_unit_exe = executable('sbi-problem',
    sources : files('sbi-problem-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-problem', sbi_problem_unit_exe, is_parallel : false, suite: 'unit')

sbi_server_unit_exe = executable('sbi-server',
    sources : files('sbi-server-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-server', sbi_server_unit_exe, is_parallel : false, suite: 'unit')

sbi_availability_unit_exe = executable('sbi-availability',
    sources : files('sbi-availability-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-availability', sbi_availability_unit_exe, is_parallel : false, suite: 'unit')

scp_sbi_unit_exe = executable('scp-sbi',
    sources : files('scp-sbi-test.c'),
    include_directories : include_directories('../../src/scp'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libscp_dep)

test('scp-sbi', scp_sbi_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_unit_exe = executable('smf-mbs',
    sources : files('smf-mbs-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_sbi_send_mbs_multicast_n2_message_transfer',
                 '-Wl,--wrap=smf_sbi_send_mbs_status_notify',
                 '-Wl,--wrap=smf_sbi_old_discover_and_send',
                 '-Wl,--wrap=smf_namf_comm_send_n1_n2_message_transfer',
                 '-Wl,--wrap=smf_5gc_pfcp_send_qos_flow_list_modification_request',
                 '-Wl,--wrap=smf_sbi_send_amf_event_unsubscribe',
                 '-Wl,--wrap=smf_sbi_send_amf_event_update',
                 '-Wl,--wrap=smf_gtp2_send_modify_bearer_response',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_log_printf'],
    dependencies : libsmf_dep)

test('smf-mbs', smf_mbs_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_nmbsmf_api_unit_exe = executable('smf-mbs-nmbsmf-api',
    sources : files('smf-mbs-nmbsmf-api-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_pfcp_xact_local_create',
                 '-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=smf_mbs_nrf_session_created',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)

test('smf-mbs-nmbsmf-api', smf_mbs_nmbsmf_api_unit_exe, is_parallel : false, suite: 'unit')
smf_mbs_nmbsmf_ctx_api_unit_exe = executable('smf-mbs-nmbsmf-ctx-api',
    sources : files('smf-mbs-nmbsmf-ctx-api-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)

test('smf-mbs-nmbsmf-ctx-api', smf_mbs_nmbsmf_ctx_api_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_mobility_unit_exe = executable('smf-mbs-mobility',
    sources : files('smf-mbs-mobility-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_send_response',
                 '-Wl,--wrap=smf_sbi_send_sm_context_updated_data',
                 '-Wl,--wrap=smf_namf_comm_send_n1_n2_message_transfer',
                 '-Wl,--wrap=smf_pdu_chf_joined',
                 '-Wl,--wrap=smf_pdu_chf_left',
                 '-Wl,--wrap=smf_pdu_chf_delivery_observer'],
    dependencies : libsmf_dep)

test('smf-mbs-mobility', smf_mbs_mobility_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_legs_unit_exe = executable('smf-mbs-legs',
    sources : files('smf-mbs-legs-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_pfcp_xact_local_create',
                 '-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=smf_mbs_nrf_session_created',
                 '-Wl,--wrap=smf_sbi_send_mbs_broadcast_context_update_all',
                 '-Wl,--wrap=smf_mbs_sess_report_ingress_tunnel_change',
                 '-Wl,--wrap=ogs_asn_ip_to_BIT_STRING'],
    dependencies : libsmf_dep)

test('smf-mbs-legs', smf_mbs_legs_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_subsc_unit_exe = executable('smf-mbs-subsc',
    sources : files('smf-mbs-subsc-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)

test('smf-mbs-subsc', smf_mbs_subsc_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_redirect_unit_exe = executable('smf-mbs-redirect',
    sources : files('smf-mbs-redirect-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=smf_sbi_old_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream'],
    dependencies : libsmf_dep)

test('smf-mbs-redirect', smf_mbs_redirect_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_features_unit_exe = executable('smf-mbs-features',
    sources : files('smf-mbs-features-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream'],
    dependencies : libsmf_dep)

test('smf-mbs-features', smf_mbs_features_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_http_unit_exe = executable('smf-mbs-http',
    sources : files('smf-mbs-http-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_send_method_not_allowed'],
    dependencies : libsmf_dep)

test('smf-mbs-http', smf_mbs_http_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_pcc_unit_exe = executable('smf-mbs-pcc',
    sources : files('smf-mbs-pcc-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-pcc', smf_mbs_pcc_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_pcf_local_unit_exe = executable('smf-mbs-pcf-local',
    sources : files('smf-mbs-pcf-local-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libsmf_dep)

test('smf-mbs-pcf-local', smf_mbs_pcf_local_unit_exe, is_parallel : false, suite: 'unit')

smf_pdu_chf_unit_exe = executable('smf-pdu-chf',
    sources : files('smf-pdu-chf-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-pdu-chf', smf_pdu_chf_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_notify_unit_exe = executable('smf-mbs-notify',
    sources : files('smf-mbs-notify-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-notify', smf_mbs_notify_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_ctxqos_unit_exe = executable('smf-mbs-ctxqos',
    sources : files('smf-mbs-ctxqos-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-ctxqos', smf_mbs_ctxqos_unit_exe, is_parallel : false, suite: 'unit')

smf_nf_instance_unit_exe = executable('smf-nf-instance',
    sources : files('smf-nf-instance-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_nnrf_nfm_send_mb_smf_session_update',
                 '-Wl,--wrap=ogs_log_printf'],
    dependencies : libsmf_dep)

test('smf-nf-instance', smf_nf_instance_unit_exe, is_parallel : false, suite: 'unit')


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

smf_s_nssai_update_unit_exe = executable('smf-s-nssai-update',
    sources : files('smf-s-nssai-update-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_5gc_pfcp_send_s_nssai_update_request',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=smf_sbi_send_sm_context_update_error'],
    dependencies : libsmf_dep)

test('smf-s-nssai-update', smf_s_nssai_update_unit_exe, is_parallel : false, suite: 'unit')

smf_vn_group_unit_exe = executable('smf-vn-group',
    sources : files('smf-vn-group-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-vn-group', smf_vn_group_unit_exe, is_parallel : false, suite: 'unit')

smf_dhcp4_client_unit_exe = executable('smf-dhcp4-client',
    sources : files('smf-dhcp4-client-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_sbi_discover_and_send',
                 '-Wl,--wrap=smf_sbi_send_sm_context_create_error',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libsmf_dep)

test('smf-dhcp4-client', smf_dhcp4_client_unit_exe, is_parallel : false, suite: 'unit')

smf_dhcp6_relay_unit_exe = executable('smf-dhcp6-relay',
    sources : files('smf-dhcp6-relay-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-dhcp6-relay', smf_dhcp6_relay_unit_exe, is_parallel : false, suite: 'unit')

smf_charging_pause_unit_exe = executable('smf-charging-pause',
    sources : files('smf-charging-pause-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_5gc_pfcp_send_charging_pause_request',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=smf_sbi_send_sm_context_update_error'],
    dependencies : libsmf_dep)

test('smf-charging-pause', smf_charging_pause_unit_exe, is_parallel : false, suite: 'unit')

smf_hr_sbo_unit_exe = executable('smf-hr-sbo',
    sources : files('smf-hr-sbo-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-hr-sbo', smf_hr_sbo_unit_exe, is_parallel : false, suite: 'unit')

smf_tsn_cuc_unit_exe = executable('smf-tsn-cuc',
    sources : files('smf-tsn-cuc-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_5gc_pfcp_send_tl_container_request'],
    dependencies : libsmf_dep)

test('smf-tsn-cuc', smf_tsn_cuc_unit_exe, is_parallel : false, suite: 'unit')

smf_sset_takeover_unit_exe = executable('smf-sset-takeover',
    sources : files('smf-sset-takeover-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_pfcp_send_session_report_response',
                 '-Wl,--wrap=smf_pfcp_send_session_report_response_takeover'],
    dependencies : libsmf_dep)

test('smf-sset-takeover', smf_sset_takeover_unit_exe, is_parallel : false, suite: 'unit')

smf_umic_unit_exe = executable('smf-umic',
    sources : files('smf-umic-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_5gc_pfcp_send_umic_request',
                 '-Wl,--wrap=smf_sbi_send_smpolicycontrol_umic_report'],
    dependencies : libsmf_dep)

test('smf-umic', smf_umic_unit_exe, is_parallel : false, suite: 'unit')

smf_iptv_unit_exe = executable('smf-iptv',
    sources : files('smf-iptv-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-iptv', smf_iptv_unit_exe, is_parallel : false, suite: 'unit')

upf_mbs_tunnel_unit_exe = executable('upf-mbs-tunnel',
    sources : files('upf-mbs-tunnel-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-mbs-tunnel', upf_mbs_tunnel_unit_exe, is_parallel : false, suite: 'unit')

upf_nf_instance_unit_exe = executable('upf-nf-instance',
    sources : files('upf-nf-instance-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-nf-instance', upf_nf_instance_unit_exe, is_parallel : false, suite: 'unit')

upf_urr_timers_unit_exe = executable('upf-urr-timers',
    sources : files('upf-urr-timers-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-urr-timers', upf_urr_timers_unit_exe, is_parallel : false, suite: 'unit')

nrf_discovery_answer_unit_exe = executable('nrf-discovery-answer',
    sources : files('nrf-discovery-answer-test.c'),
    include_directories : include_directories('../../src/nrf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error'],
    dependencies : libnrf_dep)

test('nrf-discovery-answer', nrf_discovery_answer_unit_exe, is_parallel : false, suite: 'unit')

nrf_discovery_selection_unit_exe = executable('nrf-discovery-selection',
    sources : files('nrf-discovery-selection-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('nrf-discovery-selection', nrf_discovery_selection_unit_exe, is_parallel : false, suite: 'unit')

nef_session_discovery_unit_exe = executable('nef-session-discovery',
    sources : files('nef-session-discovery-test.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libnef_dep)

test('nef-session-discovery', nef_session_discovery_unit_exe, is_parallel : false, suite: 'unit')

smf_mb_smf_features_unit_exe = executable('smf-mb-smf-features',
    sources : files('smf-mb-smf-features-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mb-smf-features', smf_mb_smf_features_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_upf_nrf_unit_exe = executable('smf-mbs-upf-nrf',
    sources : files('smf-mbs-upf-nrf-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-upf-nrf', smf_mbs_upf_nrf_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_takeover_unit_exe = executable('smf-mbs-takeover',
    sources : files('smf-mbs-takeover-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-takeover', smf_mbs_takeover_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_nmbsmf_rows2_unit_exe = executable('smf-mbs-nmbsmf-rows2',
    sources : files('smf-mbs-nmbsmf-rows2-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_pfcp_xact_local_create',
                 '-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=smf_mbs_nrf_session_created',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)

test('smf-mbs-nmbsmf-rows2', smf_mbs_nmbsmf_rows2_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_routed_unit_exe = executable('smf-mbs-routed',
    sources : files('smf-mbs-routed-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_pfcp_xact_local_create',
                 '-Wl,--wrap=ogs_pfcp_xact_update_tx',
                 '-Wl,--wrap=ogs_pfcp_xact_commit',
                 '-Wl,--wrap=smf_mbs_nrf_session_created',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_discover_and_send'],
    dependencies : libsmf_dep)

test('smf-mbs-routed', smf_mbs_routed_unit_exe, is_parallel : false, suite: 'unit')
smf_mbs_nmbsmf_ctxrows_unit_exe = executable('smf-mbs-nmbsmf-ctxrows',
    sources : files('smf-mbs-nmbsmf-ctxrows-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libsmf_dep)

test('smf-mbs-nmbsmf-ctxrows', smf_mbs_nmbsmf_ctxrows_unit_exe, is_parallel : false, suite: 'unit')

nef_unit_exe = executable('nef',
    sources : files('nef-test.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libnef_dep)

test('nef', nef_unit_exe, is_parallel : false, suite: 'unit')

nef_redirect_unit_exe = executable('nef-redirect',
    sources : files('nef-redirect-test.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error'],
    dependencies : libnef_dep)

test('nef-redirect', nef_redirect_unit_exe, is_parallel : false, suite: 'unit')

scp_redirect_unit_exe = executable('scp-redirect',
    sources : files('scp-redirect-test.c'),
    include_directories : include_directories('../../src/scp'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libscp_dep)

test('scp-redirect', scp_redirect_unit_exe, is_parallel : false, suite: 'unit')

nef_iptv_unit_exe = executable('nef-iptv',
    sources : files('nef-iptv-test.c'),
    include_directories : [include_directories('../../src/nef'), include_directories('../../src')],
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_dbi_msisdn_data',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri',
                 '-Wl,--wrap=nef_sbi_discover_and_send'],
    dependencies : [libnef_dep, libudm_dep, libudr_dep])

test('nef-iptv', nef_iptv_unit_exe, is_parallel : false, suite: 'unit')

nef_groupmsg_push_unit_exe = executable('nef-groupmsg-push',
    sources : files('nef-groupmsg-push-test.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri',
                 '-Wl,--wrap=nef_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_client_find_or_add_by_uri',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libnef_dep)

test('nef-groupmsg-push', nef_groupmsg_push_unit_exe, is_parallel : false, suite: 'unit')

nef_mbs_pp_unit_exe = executable('nef-mbs-pp',
    sources : files('nef-mbs-pp-test.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libnef_dep)

test('nef-mbs-pp', nef_mbs_pp_unit_exe, is_parallel : false, suite: 'unit')

sbi_server_error_unit_exe = executable('sbi-server-error',
    sources : files('sbi-server-error-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-server-error', sbi_server_error_unit_exe, is_parallel : false, suite: 'unit')

multicastrouter_unit_exe = executable('multicastrouter',
    sources : files('multicastrouter-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : [libcore_dep, libmulticastrouter_dep])

test('multicastrouter', multicastrouter_unit_exe, is_parallel : false, suite: 'unit')

upf_group_router_unit_exe = executable('upf-group-router',
    sources : files('upf-group-router-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : testunit_core_cc_flags,
    dependencies : libupf_dep)

test('upf-group-router', upf_group_router_unit_exe, is_parallel : false, suite: 'unit')

nas_bitrate_unit_exe = executable('nas-bitrate',
    sources : files('nas-bitrate-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libnas_5gs_dep)

test('nas-bitrate', nas_bitrate_unit_exe, is_parallel : false, suite: 'unit')

nas_feature_authorization_unit_exe = executable('nas-feature-authorization',
    sources : files('nas-feature-authorization-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libnas_5gs_dep)

test('nas-feature-authorization', nas_feature_authorization_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_unit_exe = executable('amf-mbsr',
    sources : files('amf-mbsr-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=nas_5gs_send_configuration_update_command'],
    dependencies : libamf_dep)

test('amf-mbsr', amf_mbsr_unit_exe, is_parallel : false, suite: 'unit')

sbi_custom_headers_unit_exe = executable('sbi-custom-headers',
    sources : files('sbi-custom-headers-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-custom-headers', sbi_custom_headers_unit_exe, is_parallel : false, suite: 'unit')

sbi_client_unit_exe = executable('sbi-client',
    sources : files('sbi-client-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : [libsbi_dep, libapp_dep])

test('sbi-client', sbi_client_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_recur_unit_exe = executable('amf-mbsr-recur',
    sources : files('amf-mbsr-recur-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbsr-recur', amf_mbsr_recur_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_handover_unit_exe = executable('amf-mbsr-handover',
    sources : files('amf-mbsr-handover-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbsr-handover', amf_mbsr_handover_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_relocation_unit_exe = executable('amf-mbsr-relocation',
    sources : files('amf-mbsr-relocation-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client'],
    dependencies : libamf_dep)

test('amf-mbsr-relocation', amf_mbsr_relocation_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_reroute_unit_exe = executable('amf-mbsr-reroute',
    sources : files('amf-mbsr-reroute-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbsr-reroute', amf_mbsr_reroute_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_reroute_flow_unit_exe = executable('amf-mbsr-reroute-flow',
    sources : files('amf-mbsr-reroute-flow-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_send_response',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_send_request_to_nrf',
                 '-Wl,--wrap=ogs_sbi_discover_and_send'],
    dependencies : libamf_dep)

test('amf-mbsr-reroute-flow', amf_mbsr_reroute_flow_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_cag_unit_exe = executable('amf-mbsr-cag',
    sources : files('amf-mbsr-cag-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_server_send_response'],
    dependencies : libamf_dep)

test('amf-mbsr-cag', amf_mbsr_cag_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_lmf_unit_exe = executable('amf-mbsr-lmf',
    sources : files('amf-mbsr-lmf-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-mbsr-lmf', amf_mbsr_lmf_unit_exe, is_parallel : false, suite: 'unit')

amf_additional_uli_unit_exe = executable('amf-additional-uli',
    sources : files('amf-additional-uli-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-additional-uli', amf_additional_uli_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_dereg_unit_exe = executable('amf-mbsr-deregistration',
    sources : files('amf-mbsr-deregistration-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=nas_5gs_send_de_registration_request'],
    dependencies : libamf_dep)

test('amf-mbsr-deregistration', amf_mbsr_dereg_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_update_modes_unit_exe = executable('amf-mbsr-update-modes',
    sources : files('amf-mbsr-update-modes-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=nas_5gs_send_de_registration_request',
                 '-Wl,--wrap=nas_5gs_send_gmm_reject',
                 '-Wl,--wrap=amf_ue_sbi_discover_and_send'],
    dependencies : libamf_dep)

test('amf-mbsr-update-modes', amf_mbsr_update_modes_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_held_back_unit_exe = executable('amf-mbsr-held-back',
    sources : files('amf-mbsr-held-back-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=nas_5gs_send_de_registration_request',
                 '-Wl,--wrap=nas_5gs_send_gmm_reject',
                 '-Wl,--wrap=amf_ue_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_sbi_server_send_response'],
    dependencies : libamf_dep)

test('amf-mbsr-held-back', amf_mbsr_held_back_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_ue_context_unit_exe = executable('amf-mbsr-ue-context',
    sources : files('amf-mbsr-ue-context-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_send_response'],
    dependencies : libamf_dep)

test('amf-mbsr-ue-context', amf_mbsr_ue_context_unit_exe, is_parallel : false, suite: 'unit')

amf_mbsr_ran_update_unit_exe = executable('amf-mbsr-ran-update',
    sources : files('amf-mbsr-ran-update-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=amf_sess_sbi_discover_and_send'],
    dependencies : libamf_dep)

test('amf-mbsr-ran-update', amf_mbsr_ran_update_unit_exe, is_parallel : false, suite: 'unit')
dbi_mbs_unit_exe = executable('dbi-mbs',
    sources : files('dbi-mbs-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libdbi_dep)

test('dbi-mbs', dbi_mbs_unit_exe, is_parallel : false, suite: 'unit')

pfcp_bitrate_unit_exe = executable('pfcp-bitrate',
    sources : files('pfcp-bitrate-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-bitrate', pfcp_bitrate_unit_exe, is_parallel : false, suite: 'unit')

# The 5G MBS Group data of the UDR (TS 29.505 clauses 5.2.54 to 5.2.56), the groups of the Nudm_PP mbs-group-membership resource
udr_mbs_group_unit_exe = executable('udr-mbs-group',
    sources : files('udr-mbs-group-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-mbs-group', udr_mbs_group_unit_exe, is_parallel : false, suite: 'unit')

# The 5G MBS Group provisioning of the UDM (TS 29.503 clauses 5.6.2 and 6.5.3.5, resource mbs-group-membership of Nudm_PP)
udm_mbs_group_unit_exe = executable('udm-mbs-group',
    sources : files('udm-mbs-group-test.c'),
    include_directories : include_directories('../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudm_dep)

test('udm-mbs-group', udm_mbs_group_unit_exe, is_parallel : false, suite: 'unit')

# The MBS subscription data of the UDR (TS 29.503 clause 6.1.6.2.84, TS 29.505 clauses 5.2.46 and 5.4.2.8) built from the subscriber record
udr_mbs_subscription_unit_exe = executable('udr-mbs-subscription',
    sources : files('udr-mbs-subscription-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-mbs-subscription', udr_mbs_subscription_unit_exe, is_parallel : false, suite: 'unit')

# The SubscriptionDataSets of the UDM (TS 29.503 clause 6.1.3.11) made from the ProvisionedDataSets of the UDR (TS 29.505 clause 5.4.2.8)
udm_subscription_data_sets_unit_exe = executable('udm-subscription-data-sets',
    sources : files('udm-subscription-data-sets-test.c'),
    include_directories : include_directories('../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudm_dep)

test('udm-subscription-data-sets', udm_subscription_data_sets_unit_exe, is_parallel : false, suite: 'unit')

# The provisioned parameter data of the UDR (TS 29.505 clause 5.2.14, TS 29.503 clause 6.5.6.2.2): GET and PATCH of pp-data
udr_pp_data_unit_exe = executable('udr-pp-data',
    sources : files('udr-pp-data-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudr_dep)

test('udr-pp-data', udr_pp_data_unit_exe, is_parallel : false, suite: 'unit')

# The update of the provisioned parameter data of the UDM (TS 29.503 clauses 5.6.2.2.2 and 6.5.3.2.3.1): mbsAssistanceInfo and 5mbsAuthorizationInfo of PpData
udm_pp_data_unit_exe = executable('udm-pp-data',
    sources : files('udm-pp-data-test.c'),
    include_directories : include_directories('../../src/udm'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libudm_dep)

test('udm-pp-data', udm_pp_data_unit_exe, is_parallel : false, suite: 'unit')

pfcp_update_pdr_unit_exe = executable('pfcp-update-pdr',
    sources : files('pfcp-update-pdr-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-update-pdr', pfcp_update_pdr_unit_exe, is_parallel : false, suite: 'unit')

pfcp_ip_multicast_report_unit_exe = executable('pfcp-ip-multicast-report',
    sources : files('pfcp-ip-multicast-report-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-ip-multicast-report', pfcp_ip_multicast_report_unit_exe, is_parallel : false, suite: 'unit')

pfcp_tl_container_unit_exe = executable('pfcp-tl-container',
    sources : files('pfcp-tl-container-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-tl-container', pfcp_tl_container_unit_exe, is_parallel : false, suite: 'unit')

pfcp_smf_set_unit_exe = executable('pfcp-smf-set',
    sources : files('pfcp-smf-set-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-smf-set', pfcp_smf_set_unit_exe, is_parallel : false, suite: 'unit')

pcf_iptv_unit_exe = executable('pcf-iptv',
    sources : files('pcf-iptv-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_send_response'],
    dependencies : libpcf_dep)

test('pcf-iptv', pcf_iptv_unit_exe, is_parallel : false, suite: 'unit')

pcf_iptv_refresh_unit_exe = executable('pcf-iptv-refresh',
    sources : files('pcf-iptv-refresh-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_discover_and_send',
                 '-Wl,--wrap=ogs_timer_add',
                 '-Wl,--wrap=ogs_timer_start_debug',
                 '-Wl,--wrap=ogs_timer_delete_debug',
                 '-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id',
                 '-Wl,--wrap=ogs_sbi_id_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=pcf_nudr_dr_handle_query_iptv_config'],
    dependencies : libpcf_dep)

test('pcf-iptv-refresh', pcf_iptv_refresh_unit_exe, is_parallel : false, suite: 'unit')

bsf_mbs_rows_unit_exe = executable('bsf-mbs-rows',
    sources : files('bsf-mbs-rows-test.c'),
    include_directories : include_directories('../../src/bsf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri'],
    dependencies : libbsf_dep)

test('bsf-mbs-rows', bsf_mbs_rows_unit_exe, is_parallel : false, suite: 'unit')

pcf_mbs_rows_unit_exe = executable('pcf-mbs-rows',
    sources : files('pcf-mbs-rows-test.c'),
    include_directories : include_directories('../../src/pcf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_from_stream',
                 '-Wl,--wrap=ogs_sbi_server_uri'],
    dependencies : libpcf_dep)

test('pcf-mbs-rows', pcf_mbs_rows_unit_exe, is_parallel : false, suite: 'unit')

udr_mbs_allowed_sessions_unit_exe = executable('udr-mbs-allowed-sessions',
    sources : files('udr-mbs-allowed-sessions-test.c'),
    include_directories : include_directories('../../src/udr'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_dbi_subscription_data',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error'],
    dependencies : [libudr_dep, libdbi_dep])

test('udr-mbs-allowed-sessions', udr_mbs_allowed_sessions_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_status_notify_answer_unit_exe = executable('smf-mbs-status-notify-answer',
    sources : files('smf-mbs-status-notify-answer-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error'],
    dependencies : libsmf_dep)

test('smf-mbs-status-notify-answer', smf_mbs_status_notify_answer_unit_exe, is_parallel : false, suite: 'unit')
nef_rows_link_args = ['-Wl,--wrap=ogs_sbi_server_send_response',
                      '-Wl,--wrap=ogs_sbi_server_send_error',
                      '-Wl,--wrap=ogs_sbi_server_send_invalid_param',
                      '-Wl,--wrap=ogs_sbi_server_from_stream',
                      '-Wl,--wrap=ogs_sbi_server_uri',
                      '-Wl,--wrap=nef_sbi_discover_and_send',
                      '-Wl,--wrap=nef_sbi_discover_for_area',
                      '-Wl,--wrap=ogs_sbi_client_find_or_add_by_uri',
                      '-Wl,--wrap=ogs_sbi_send_request_to_client',
                      '-Wl,--wrap=ogs_sbi_id_from_stream',
                      '-Wl,--wrap=ogs_sbi_stream_find_by_id']

nef_rows_tmgi_unit_exe = executable('nef-rows-tmgi',
    sources : files('nef-rows-tmgi-test.c', 'nef-rows-harness.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-rows-tmgi', nef_rows_tmgi_unit_exe, is_parallel : false, suite: 'unit')

nef_rows_groupmsg_unit_exe = executable('nef-rows-groupmsg',
    sources : files('nef-rows-groupmsg-test.c', 'nef-rows-harness.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-rows-groupmsg', nef_rows_groupmsg_unit_exe, is_parallel : false, suite: 'unit')

nef_rows_relay_unit_exe = executable('nef-rows-relay',
    sources : files('nef-rows-relay-test.c', 'nef-rows-harness.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-rows-relay', nef_rows_relay_unit_exe, is_parallel : false, suite: 'unit')

nef_rows_session_unit_exe = executable('nef-rows-session',
    sources : files('nef-rows-session-test.c', 'nef-rows-harness.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-rows-session', nef_rows_session_unit_exe, is_parallel : false, suite: 'unit')

nef_rows_pp_unit_exe = executable('nef-rows-pp',
    sources : files('nef-rows-pp-test.c', 'nef-rows-harness.c'),
    include_directories : include_directories('../../src/nef'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-rows-pp', nef_rows_pp_unit_exe, is_parallel : false, suite: 'unit')
subdir('misc-rows')

subdir('general-rows')

subdir('general-rows-2')

subdir('general-rows-3')

subdir('general-rows-4')

# Unit tests whose names carry the ids of the requirement rows they prove (the o5gs core gap lane, broadcast part)
subdir('gapl-core-rows')

# Unit tests whose names carry the ids of the requirement rows they prove (rows of general scope, fourth chunk, multicast part)
subdir('general-rows-4-mc')

# Unit tests whose names carry the ids of the requirement rows they prove (the o5gs core gap lane, multicast part)
subdir('gapl-core-rows-mc')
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
