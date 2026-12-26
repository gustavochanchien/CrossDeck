add_executable(FavoriteBooksStoreTest
  FavoriteBooksStoreTest.cpp
  ${REPO_ROOT}/src/FavoriteBooksStore.cpp
  ${REPO_ROOT}/lib/Serialization/PersistableStore.cpp
)
target_include_directories(FavoriteBooksStoreTest PRIVATE
  stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib/Serialization
)
target_link_libraries(FavoriteBooksStoreTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
  ArduinoJson
)
gtest_discover_tests(FavoriteBooksStoreTest)
