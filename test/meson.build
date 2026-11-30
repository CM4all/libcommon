gtest = dependency('gtest', main: true,
                   include_type: 'system',
                   required: get_option('test'),
                   fallback: ['gtest', 'gtest_main_dep'])
if not gtest.found()
  subdir_done()
endif

subdir('util')
subdir('uri')
subdir('http')
subdir('io')
subdir('io/config')
subdir('net')
if is_variable('net_rh_dep')
  subdir('net/rh')
endif
if is_variable('avahi_dep') and avahi_dep.found()
  subdir('lib/avahi')
endif
if is_variable('event_net_dep')
  subdir('event/net')
endif
subdir('djb')
subdir('pcre')
subdir('pg')
subdir('memory')
subdir('nettle')
subdir('sodium')
subdir('jwt')
subdir('ssl')
subdir('stock')
subdir('time')
subdir('co')
subdir('lua')
subdir('spawn')
subdir('was')
