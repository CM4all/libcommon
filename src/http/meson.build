http_sources = [
  'HeaderName.cxx',
  'List.cxx',
  'ETag.cxx',
  'Date.cxx',
  'Range.cxx',
  'Status.cxx',
]

http = static_library(
  'http',
  http_sources,
  include_directories: inc,
  dependencies: [
    util_dep,
    time_dep,
  ],
)

http_dep = declare_dependency(
  link_with: http,
)
