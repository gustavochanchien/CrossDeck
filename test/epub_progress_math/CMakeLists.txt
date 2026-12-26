add_executable(EpubProgressMathTest
  EpubProgressMathTest.cpp
)

target_include_directories(EpubProgressMathTest PRIVATE
  ${REPO_ROOT}/src/activities/reader
)

target_link_libraries(EpubProgressMathTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(EpubProgressMathTest)
