file(GLOB LUA_CORE_SOURCES
  ${REPO_ROOT}/lib/lua/src/lapi.c
  ${REPO_ROOT}/lib/lua/src/lauxlib.c
  ${REPO_ROOT}/lib/lua/src/lbaselib.c
  ${REPO_ROOT}/lib/lua/src/lcode.c
  ${REPO_ROOT}/lib/lua/src/lcorolib.c
  ${REPO_ROOT}/lib/lua/src/lctype.c
  ${REPO_ROOT}/lib/lua/src/ldebug.c
  ${REPO_ROOT}/lib/lua/src/ldo.c
  ${REPO_ROOT}/lib/lua/src/ldump.c
  ${REPO_ROOT}/lib/lua/src/lfunc.c
  ${REPO_ROOT}/lib/lua/src/lgc.c
  ${REPO_ROOT}/lib/lua/src/llex.c
  ${REPO_ROOT}/lib/lua/src/lmathlib.c
  ${REPO_ROOT}/lib/lua/src/lmem.c
  ${REPO_ROOT}/lib/lua/src/lobject.c
  ${REPO_ROOT}/lib/lua/src/lopcodes.c
  ${REPO_ROOT}/lib/lua/src/lparser.c
  ${REPO_ROOT}/lib/lua/src/lstate.c
  ${REPO_ROOT}/lib/lua/src/lstring.c
  ${REPO_ROOT}/lib/lua/src/lstrlib.c
  ${REPO_ROOT}/lib/lua/src/ltable.c
  ${REPO_ROOT}/lib/lua/src/ltablib.c
  ${REPO_ROOT}/lib/lua/src/ltm.c
  ${REPO_ROOT}/lib/lua/src/lundump.c
  ${REPO_ROOT}/lib/lua/src/lutf8lib.c
  ${REPO_ROOT}/lib/lua/src/lvm.c
  ${REPO_ROOT}/lib/lua/src/lzio.c
)

add_library(xtapp_lua STATIC ${LUA_CORE_SOURCES})
target_include_directories(xtapp_lua PUBLIC ${REPO_ROOT}/lib/lua/src)
target_compile_options(xtapp_lua PRIVATE -Wno-unused-parameter -Wno-implicit-fallthrough)
if(UNIX)
  target_link_libraries(xtapp_lua PUBLIC m)
endif()

add_executable(XtAppRuntimeTest
  XtAppRuntimeTest.cpp
  ${REPO_ROOT}/src/apps/XtAppStore.cpp
  ${REPO_ROOT}/src/apps/XtAppHost.cpp
  ${REPO_ROOT}/src/apps/PocketAiEngine.cpp
  ${REPO_ROOT}/src/apps/PocketAiAtlas.cpp
)
target_include_directories(XtAppRuntimeTest PRIVATE
  stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/lua/src
)
target_link_libraries(XtAppRuntimeTest PRIVATE
  crosspoint_test_common
  xtapp_lua
  GTest::gtest_main
  ArduinoJson
)
if(CROSSDECK_HAVE_ASAN_UBSAN)
  target_compile_options(xtapp_lua PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_compile_options(XtAppRuntimeTest PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(XtAppRuntimeTest PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
endif()
gtest_discover_tests(XtAppRuntimeTest)
