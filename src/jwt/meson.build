if not sodium_dep.found() or not nlohmann_json_dep.found()
  jwt_dep = dependency('', required: false)
  subdir_done()
endif

jwt_sources = []
jwt_dependencies = []

if is_variable('crypto_dep') and crypto_dep.found()
  jwt_sources += [
    'ES256.cxx',
    'RS256.cxx',
    'OsslJWK.cxx',
    'OsslJWS.cxx',
  ]
  jwt_crypto_dep = crypto_dep
else
  jwt_crypto_dep = dependency('', required: false)
endif

jwt = static_library(
  'jwt',
  jwt_sources,
  'String.cxx',
  'EdDSA.cxx',
  include_directories: inc,
  dependencies: [
    jwt_crypto_dep,
    sodium_dep,
    nlohmann_json_dep,
  ],
)

jwt_dep = declare_dependency(
  link_with: jwt,
  dependencies: [
    jwt_crypto_dep,
    nlohmann_json_dep,
  ],
)
