if not avahi_dep.found()
  subdir_done()
endif

test(
  'TestAvahi',
  executable(
    'TestAvahi',
    'TestWeight.cxx',
    include_directories: inc,
    dependencies: [
      gtest,
      avahi_dep,
    ],
  ),
)
