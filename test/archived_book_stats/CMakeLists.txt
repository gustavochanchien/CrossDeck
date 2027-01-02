add_executable(ArchivedBookStatsTest
  ArchivedBookStatsTest.cpp
  ${REPO_ROOT}/src/util/ArchivedBookStats.cpp
)

target_include_directories(ArchivedBookStatsTest PRIVATE
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/util
)

target_link_libraries(ArchivedBookStatsTest PRIVATE
  crosspoint_test_common
  ArduinoJson
  GTest::gtest_main
)

gtest_discover_tests(ArchivedBookStatsTest)
