add_executable(AppPlatformTest
  AppPlatformTest.cpp
  ${REPO_ROOT}/src/apps/AppIcon.cpp
  ${REPO_ROOT}/src/apps/AppStore.cpp
  ${REPO_ROOT}/src/apps/UnifiedStore.cpp
  ${REPO_ROOT}/lib/Serialization/PersistableStore.cpp
)
target_include_directories(AppPlatformTest PRIVATE
  stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/Serialization
)
target_link_libraries(AppPlatformTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
  ArduinoJson
)
gtest_discover_tests(AppPlatformTest)
