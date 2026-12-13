add_executable(MenuFitTest
  MenuFitTest.cpp
)

target_include_directories(MenuFitTest PRIVATE
  ${REPO_ROOT}/src/components/themes
)

target_link_libraries(MenuFitTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(MenuFitTest)
