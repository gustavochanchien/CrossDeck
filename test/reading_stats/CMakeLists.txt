add_executable(ReadingStatsTest
  ReadingStatsTest.cpp
  ${REPO_ROOT}/src/util/ReadingStats.cpp
)

target_include_directories(ReadingStatsTest PRIVATE
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/util
)

target_compile_definitions(ReadingStatsTest PRIVATE
  READING_STATS_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/sessions.jsonl"
)

target_link_libraries(ReadingStatsTest PRIVATE
  crosspoint_test_common
  ArduinoJson
  GTest::gtest_main
)

gtest_discover_tests(ReadingStatsTest)
