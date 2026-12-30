# Unit tests whose names carry the ids of the requirement rows they prove (rows of general scope, second chunk).

nef_tmgi_rows_unit_exe = executable('nef-tmgi-rows',
    sources : files('nef-tmgi-rows-test.c', '../nef-rows-harness.c'),
    include_directories : [include_directories('../../../src/nef'), include_directories('..')],
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-tmgi-rows', nef_tmgi_rows_unit_exe, is_parallel : false, suite: 'unit')

nef_types_rows_unit_exe = executable('nef-types-rows',
    sources : files('nef-types-rows-test.c', '../nef-rows-harness.c'),
    include_directories : [include_directories('../../../src/nef'), include_directories('..')],
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-types-rows', nef_types_rows_unit_exe, is_parallel : false, suite: 'unit')
