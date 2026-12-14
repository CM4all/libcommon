test(
  'TestSpawn',
  executable(
    'TestSpawn',
    'TestMountNamespaceOptions.cxx',
    'TestMount.cxx',
    'TestMakeId.cxx',
    include_directories: inc,
    dependencies: [
      gtest,
      spawn_options_dep,
      util_dep,
    ],
  ),
)

test(
  'TestSpawnServer',
  executable(
    'TestSpawnServer',
    'TestServer.cxx',
    include_directories: inc,
    dependencies: [
      gtest,
      spawn_dep,
      net_dep,
      util_dep,
    ],
  ),
)

if is_variable('libseccomp') and libseccomp.found()
  test(
    'TestSyscallFilter',
    executable(
      'TestSyscallFilter',
      'TestSyscallFilter.cxx',
      '../../src/spawn/SeccompFilter.cxx',
      '../../src/spawn/SyscallFilter.cxx',
      include_directories: inc,
      dependencies: [
        gtest,
        libseccomp,
        fmt_dep,
      ],
    ),
  )
endif
