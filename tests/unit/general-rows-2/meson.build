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

sbi_content_rows_unit_exe = executable('sbi-content-rows',
    sources : files('sbi-content-rows-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('sbi-content-rows', sbi_content_rows_unit_exe, is_parallel : false, suite: 'unit')

mbs_enum_rows_unit_exe = executable('mbs-enum-rows',
    sources : files('mbs-enum-rows-test.c'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libsbi_dep)

test('mbs-enum-rows', mbs_enum_rows_unit_exe, is_parallel : false, suite: 'unit')

nef_us_rows_unit_exe = executable('nef-us-rows',
    sources : files('nef-us-rows-test.c', '../nef-rows-harness.c'),
    include_directories : [include_directories('../../../src/nef'), include_directories('..')],
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    link_args : nef_rows_link_args,
    dependencies : libnef_dep)

test('nef-us-rows', nef_us_rows_unit_exe, is_parallel : false, suite: 'unit')

upf_urr_rows_unit_exe = executable('upf-urr-rows',
    sources : files('upf-urr-rows-test.c'),
    include_directories : include_directories('../../../src/upf'),
    c_args : [testunit_core_cc_flags, sbi_cc_flags],
    dependencies : libupf_dep)

test('upf-urr-rows', upf_urr_rows_unit_exe, is_parallel : false, suite: 'unit')
