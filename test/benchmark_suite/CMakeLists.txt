add_executable(BenchmarkSuiteTest
  BenchmarkSuiteTest.cpp
  ${REPO_ROOT}/src/util/PowerEstimator.cpp
)

target_include_directories(BenchmarkSuiteTest PRIVATE
  ${REPO_ROOT}/src
)

target_link_libraries(BenchmarkSuiteTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(BenchmarkSuiteTest)
