add_executable(MidnightSleepScheduleTest
  MidnightSleepScheduleTest.cpp
)

target_include_directories(MidnightSleepScheduleTest PRIVATE
  ${REPO_ROOT}/src/util
)

target_link_libraries(MidnightSleepScheduleTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(MidnightSleepScheduleTest)
