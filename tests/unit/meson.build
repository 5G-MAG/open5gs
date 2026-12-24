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
                 '-Wl,--wrap=ngap_send_distribution_setup_failure'],
    dependencies : libamf_dep)

test('amf-mbs-context', amf_mbs_context_unit_exe, is_parallel : false, suite: 'unit')

amf_inactive_unit_exe = executable('amf-inactive',
    sources : files('amf-inactive-test.c'),
    include_directories : include_directories('../../src/amf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libamf_dep)

test('amf-inactive', amf_inactive_unit_exe, is_parallel : false, suite: 'unit')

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

smf_mbs_unit_exe = executable('smf-mbs',
    sources : files('smf-mbs-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=smf_sbi_send_mbs_multicast_n2_message_transfer',
                 '-Wl,--wrap=smf_sbi_send_mbs_status_notify',
                 '-Wl,--wrap=smf_namf_comm_send_n1_n2_message_transfer',
                 '-Wl,--wrap=smf_5gc_pfcp_send_qos_flow_list_modification_request',
                 '-Wl,--wrap=smf_sbi_send_amf_event_unsubscribe',
                 '-Wl,--wrap=smf_gtp2_send_modify_bearer_response',
                 '-Wl,--wrap=ogs_sbi_stream_find_by_id'],
    dependencies : libsmf_dep)

test('smf-mbs', smf_mbs_unit_exe, is_parallel : false, suite: 'unit')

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

smf_mbs_redirect_unit_exe = executable('smf-mbs-redirect',
    sources : files('smf-mbs-redirect-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : ['-Wl,--wrap=ogs_sbi_send_request_to_client',
                 '-Wl,--wrap=ogs_sbi_server_send_response',
                 '-Wl,--wrap=ogs_sbi_server_send_error',
                 '-Wl,--wrap=ogs_sbi_server_from_stream'],
    dependencies : libsmf_dep)

test('smf-mbs-redirect', smf_mbs_redirect_unit_exe, is_parallel : false, suite: 'unit')

smf_mbs_pcc_unit_exe = executable('smf-mbs-pcc',
    sources : files('smf-mbs-pcc-test.c'),
    include_directories : include_directories('../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-mbs-pcc', smf_mbs_pcc_unit_exe, is_parallel : false, suite: 'unit')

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
    link_args : ['-Wl,--wrap=ogs_nnrf_nfm_send_mb_smf_session_update'],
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

upf_mbs_tunnel_unit_exe = executable('upf-mbs-tunnel',
    sources : files('upf-mbs-tunnel-test.c'),
    include_directories : include_directories('../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-mbs-tunnel', upf_mbs_tunnel_unit_exe, is_parallel : false, suite: 'unit')

nas_bitrate_unit_exe = executable('nas-bitrate',
    sources : files('nas-bitrate-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libnas_5gs_dep)

test('nas-bitrate', nas_bitrate_unit_exe, is_parallel : false, suite: 'unit')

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
