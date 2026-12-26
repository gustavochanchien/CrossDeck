add_executable(HotspotNameTest
  HotspotNameTest.cpp
)

target_include_directories(HotspotNameTest PRIVATE
  ${REPO_ROOT}/src/network
)

target_link_libraries(HotspotNameTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(HotspotNameTest)
