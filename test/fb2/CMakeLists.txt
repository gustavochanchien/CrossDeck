find_package(EXPAT REQUIRED)

# FB2 -> unpacked EPUB package converter (lib/Fb2), its single-byte encodings,
# and the CacheIntegrity fingerprint that keys FB2 package freshness.
add_executable(Fb2Tests
  Fb2EncodingTest.cpp
  Fb2ConverterTest.cpp
  ${REPO_ROOT}/lib/Fb2/Fb2.cpp
  ${REPO_ROOT}/lib/Fb2/Fb2Encoding.cpp
  ${REPO_ROOT}/lib/Memory/BuildScratch.cpp
)

target_include_directories(Fb2Tests BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/mocks
  ${REPO_ROOT}/lib/Fb2
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/Serialization
  ${REPO_ROOT}/test
)

target_compile_definitions(Fb2Tests PRIVATE FB2_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

target_link_libraries(Fb2Tests PRIVATE
  crosspoint_test_common
  EXPAT::EXPAT
  GTest::gtest_main
)

gtest_discover_tests(Fb2Tests)
