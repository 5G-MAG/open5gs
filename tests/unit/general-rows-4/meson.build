# Unit tests whose names carry the ids of the requirement rows they prove (rows of general scope, fourth chunk: the information
# elements of the N4mb interface of the MB-UPF, the Nmbsmf_MBSSession API and the data types of the MB-SMF).

pfcp_ie_rows_unit_exe = executable('pfcp-ie-rows',
    sources : files('pfcp-ie-rows-test.c'),
    c_args : testunit_core_cc_flags,
    dependencies : libpfcp_dep)

test('pfcp-ie-rows', pfcp_ie_rows_unit_exe, is_parallel : false, suite: 'unit')
