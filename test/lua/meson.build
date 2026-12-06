if not lua_dep.found()
  subdir_done()
endif

test_lua_sources = [
  'TestClass.cxx',
  'TestChrono.cxx',
  'TestCoroutine.cxx',
  'TestCoRunner.cxx',
  'TestError.cxx',
  'TestForEach.cxx',
]

if coroutines_dep.found()
  test_lua_sources += 'TestCoAwaitable.cxx'
endif

if lua_sodium_dep.found()
  test_lua_sources += 'TestLuaSodium.cxx'
endif

if lua_json_dep.found()
  test_lua_sources += 'TestLuaJson.cxx'
endif

if is_variable('lua_mariadb_dep') and mariadb_dep.found()
  test(
    'TestLuaMariaDB',
    executable(
      'TestLuaMariaDB',
      'TestLuaMariaDB.cxx',
      include_directories: inc,
      dependencies: [
        gtest,
        lua_dep,
        lua_mariadb_dep,
        mariadb_dep,
        net_dep,
        util_dep,
      ],
    ),
  )
endif

test(
  'TestLua',
  executable(
    'TestLua',
    test_lua_sources,
    include_directories: inc,
    dependencies: [
      gtest,
      lua_dep,
      lua_event_dep,
      lua_json_dep,
      lua_sodium_dep,
    ],
  ),
)
