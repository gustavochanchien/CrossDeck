# Real FreeInk panel drivers linked against a recording fake bus (FakeEpdBus.h).
foreach(driver Uc8279 Uc8253)
  if(driver STREQUAL "Uc8253")
    set(src ${REPO_ROOT}/freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8253X3Driver.cpp)
  else()
    set(src ${REPO_ROOT}/freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8279Driver.cpp)
  endif()
  add_executable(${driver}DriverTest ${driver}DriverTest.cpp ${src})
  target_include_directories(${driver}DriverTest BEFORE PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/mocks
                             ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${driver}DriverTest PRIVATE crosspoint_test_common GTest::gtest_main)
  gtest_discover_tests(${driver}DriverTest)
endforeach()
