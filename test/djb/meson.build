test(
  'TestDjb',
  executable(
    'TestDjb',
    'TestNetstringHeader.cxx',
    'TestNetstringInput.cxx',
    include_directories: inc,
    dependencies: [
      gtest,
      net_djb_dep,
      io_dep,
    ],
  ),
)

if is_variable('event_net_djb_dep')
  test(
    'TestEventDjb',
    executable(
      'TestEventDjb',
      'TestNetstringClient.cxx',
      include_directories: inc,
      dependencies: [
        gtest,
        event_net_djb_dep,
        io_dep,
      ],
    ),
  )
endif
