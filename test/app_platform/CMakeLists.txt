add_library(wasm3_host_test STATIC
  ${REPO_ROOT}/lib/wasm3/src/m3_bind.c
  ${REPO_ROOT}/lib/wasm3/src/m3_code.c
  ${REPO_ROOT}/lib/wasm3/src/m3_compile.c
  ${REPO_ROOT}/lib/wasm3/src/m3_core.c
  ${REPO_ROOT}/lib/wasm3/src/m3_emit.c
  ${REPO_ROOT}/lib/wasm3/src/m3_env.c
  ${REPO_ROOT}/lib/wasm3/src/m3_exec.c
  ${REPO_ROOT}/lib/wasm3/src/m3_function.c
  ${REPO_ROOT}/lib/wasm3/src/m3_info.c
  ${REPO_ROOT}/lib/wasm3/src/m3_module.c
  ${REPO_ROOT}/lib/wasm3/src/m3_optimize.c
  ${REPO_ROOT}/lib/wasm3/src/m3_parse.c
)
target_include_directories(wasm3_host_test PUBLIC
  ${REPO_ROOT}/lib/wasm3/src
)
target_compile_definitions(wasm3_host_test PUBLIC
  d_m3MaxLinearMemoryPages=1
  d_m3CodePageAlignSize=1024
  d_m3MaxFunctionStackHeight=128
  d_m3VerboseErrorMessages=0
)

add_executable(AppPlatformTest
  AppPlatformTest.cpp
  ${REPO_ROOT}/src/apps/AppStore.cpp
  ${REPO_ROOT}/lib/Serialization/PersistableStore.cpp
)
target_include_directories(AppPlatformTest PRIVATE
  stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/Serialization
)
target_compile_definitions(AppPlatformTest PRIVATE
  CROSSINK_REPO_ROOT="${REPO_ROOT}"
)
target_link_libraries(AppPlatformTest PRIVATE
  crosspoint_test_common
  wasm3_host_test
  GTest::gtest_main
  ArduinoJson
)
gtest_discover_tests(AppPlatformTest)
