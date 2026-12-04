if not jwt_dep.found()
  subdir_done()
endif

test_jwt_sources = []

if is_variable('crypto_dep') and crypto_dep.found()
  test_jwt_sources += [
    'TestES256.cxx',
    'TestOsslJWK.cxx',
    'TestOsslJWS.cxx',
  ]
endif

test(
  'TestJWT',
  executable(
    'TestJWT',
    test_jwt_sources,
    'TestEdDSA.cxx',
    include_directories: inc,
    dependencies: [gtest, jwt_dep],
  ),
)
