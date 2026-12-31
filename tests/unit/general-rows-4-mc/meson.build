# Unit tests whose names carry the ids of the requirement rows they prove (rows of general scope, fourth chunk, the part
# that only the multicast branch holds).

smf_security_rows_unit_exe = executable('smf-security-rows',
    sources : files('smf-security-rows-test.c'),
    include_directories : include_directories('../../../src/smf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsmf_dep)

test('smf-security-rows', smf_security_rows_unit_exe, is_parallel : false, suite: 'unit')
