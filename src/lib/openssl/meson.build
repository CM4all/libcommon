if not is_variable('openssl_min_version')
  openssl_min_version = '3'
endif

if not is_variable('openssl_api_compat')
  openssl_api_compat = '0x30000000L'
endif

libcrypto = dependency('libcrypto', version: '>= ' + openssl_min_version,
                       include_type: 'system',
                       required: get_variable('libcommon_require_libcrypto', true))
if not libcrypto.found()
  crypto_dep = libcrypto
  subdir_done()
endif

libcrypto = declare_dependency(
  compile_args: ['-DOPENSSL_API_COMPAT=' + openssl_api_compat],
  dependencies: libcrypto,
)

if get_variable('libcommon_enable_libssl', true)
  libssl = dependency('libssl',
                      include_type: 'system',
                      version: '>= ' + openssl_min_version)

  libssl = declare_dependency(
    compile_args: ['-DOPENSSL_API_COMPAT=' + openssl_api_compat],
    dependencies: libssl,
  )
else
  libssl = disabler()
endif

crypto = static_library(
  'crypto',
  'AltName.cxx',
  'BNAlloc.cxx',
  'Buffer.cxx',
  'EvpParam.cxx',
  'Request.cxx',
  'Certificate.cxx',
  'Dummy.cxx',
  'Edit.cxx',
  'Error.cxx',
  'Hash.cxx',
  'Key.cxx',
  'MemBio.cxx',
  'LoadFile.cxx',
  'Name.cxx',
  'PemKey.cxx',
  'SHA1.cxx',
  'SHA3.cxx',
  'Time.cxx',
  'TrivialExDataIndex.cxx',
  include_directories: inc,
  dependencies: [
    libcrypto,
    fmt_dep,
  ],
)

crypto_dep = declare_dependency(
  link_with: crypto,
  dependencies: [
    util_dep,
    libcrypto,
  ],
)

ssl_dep = declare_dependency(
  dependencies: [
    crypto_dep,
    util_dep,
    libssl,
  ],
)
