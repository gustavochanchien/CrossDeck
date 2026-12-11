add_executable(WeatherAnkiStoreTest
  WeatherAnkiStoreTest.cpp
  ${REPO_ROOT}/src/util/WeatherStore.cpp
  ${REPO_ROOT}/src/util/AnkiStore.cpp
  ${REPO_ROOT}/src/util/DailySnippetStore.cpp
  ${REPO_ROOT}/src/util/QrWalletStore.cpp
  ${REPO_ROOT}/src/util/TodoStore.cpp
)
target_include_directories(WeatherAnkiStoreTest PRIVATE
  stubs
  ${REPO_ROOT}/src
)
target_link_libraries(WeatherAnkiStoreTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
  ArduinoJson
)
gtest_discover_tests(WeatherAnkiStoreTest)
