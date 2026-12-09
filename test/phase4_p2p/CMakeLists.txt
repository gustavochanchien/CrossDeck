add_executable(Phase4P2pGamesTest
  Phase4P2pGamesTest.cpp
  ${REPO_ROOT}/src/apps/P2pLink.cpp
)
target_include_directories(Phase4P2pGamesTest PRIVATE
  ${REPO_ROOT}/src
)
target_compile_definitions(Phase4P2pGamesTest PRIVATE
  SIMULATOR=1
)
target_link_libraries(Phase4P2pGamesTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(Phase4P2pGamesTest)
