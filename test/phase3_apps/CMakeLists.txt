add_executable(Phase3AppsTest
  Phase3AppsTest.cpp
  ${REPO_ROOT}/src/util/ZMachine.cpp
)
target_include_directories(Phase3AppsTest PRIVATE
  ${REPO_ROOT}/test/weather_anki_store/stubs
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/src
)
target_link_libraries(Phase3AppsTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(Phase3AppsTest)
