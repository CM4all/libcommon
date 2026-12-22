libavahi_client = dependency('avahi-client', required: get_variable('libcommon_require_avahi', true))
if not libavahi_client.found()
  avahi_dep = dependency('', required: false)
  subdir_done()
endif

avahi_sources = []
avahi_dependencies = []

avahi = static_library(
  'avahi',
  'Arch.cxx',
  'Check.cxx',
  'Client.cxx',
  'Error.cxx',
  'Poll.cxx',
  'Publisher.cxx',
  'Service.cxx',
  'ServiceConfig.cxx',
  'Explorer.cxx',
  'ExplorerConfig.cxx',
  'Weight.cxx',
  'TxtUtil.cxx',
  avahi_sources,
  include_directories: inc,
  dependencies: [
    libavahi_client,
    fmt_dep,
    time_dep,
    avahi_dependencies,
  ],
)

avahi_dep = declare_dependency(
  link_with: avahi,
  dependencies: [
    event_dep,
    net_dep,
  ],
)
