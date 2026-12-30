# Unit tests whose names carry the ids of the requirement rows they prove (the o5gs core gap lane of 2026-12-30, the part that
# only the multicast branch holds).

smf_preemption_row_unit_exe = executable('smf-preemption-row',
    sources : files('smf-preemption-row-test.c'),
    include_directories : include_directories('../../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-preemption-row', smf_preemption_row_unit_exe, is_parallel : false, suite: 'unit')
