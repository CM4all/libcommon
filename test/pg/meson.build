if not pg_dep.found()
  subdir_done()
endif

test(
  'TestPg',
  executable(
    'TestPg',
    'TestDecodeArray.cxx',
    'TestDynamicParamWrapper.cxx',
    'TestEncodeArray.cxx',
    'TestHex.cxx',
    'TestParamWrapper.cxx',
    'TestInterval.cxx',
    'TestTimestamp.cxx',
    include_directories: inc,
    dependencies: [gtest, pg_dep, time_dep, util_dep],
  ),
)

if is_variable('event_dep')
  test(
    'TestAsyncPg',
    executable(
      'TestAsyncPg',
      'TestAsyncConnection.cxx',
      'TestSharedConnection.cxx',
      include_directories: inc,
      dependencies: [
        gtest,
        fmt_dep,
        pg_dep,
        net_dep,
      ],
    ),
  )
endif
