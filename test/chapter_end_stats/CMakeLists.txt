add_executable(ChapterEndStatsTest
  ChapterEndStatsTest.cpp
  ${REPO_ROOT}/src/util/ChapterEndStats.cpp
  ${REPO_ROOT}/src/util/ReadingStats.cpp
)

target_include_directories(ChapterEndStatsTest PRIVATE
  ${REPO_ROOT}/src
  ${REPO_ROOT}/src/util
)

target_link_libraries(ChapterEndStatsTest PRIVATE
  crosspoint_test_common
  ArduinoJson
  GTest::gtest_main
)

gtest_discover_tests(ChapterEndStatsTest)
