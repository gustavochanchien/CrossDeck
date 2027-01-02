add_executable(LitePdfTest
  LitePdfTest.cpp
  ${REPO_ROOT}/src/util/LitePdf.cpp
  ${REPO_ROOT}/lib/miniz/src/InflateStream.cpp
  ${REPO_ROOT}/lib/miniz/src/miniz_impl.c
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp
  ${REPO_ROOT}/lib/hal/HalMemory.cpp
)

target_include_directories(LitePdfTest BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${REPO_ROOT}/src/util
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/hal
  ${REPO_ROOT}/lib/miniz/src
  ${REPO_ROOT}/test
)

target_link_libraries(LitePdfTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(LitePdfTest)
