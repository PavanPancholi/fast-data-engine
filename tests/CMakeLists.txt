include(GoogleTest)

add_executable(fde_tests
  unit/thread_pool_test.cpp)
target_include_directories(fde_tests PRIVATE unit)
target_link_libraries(fde_tests PRIVATE fde fde_options GTest::gtest_main)
gtest_discover_tests(fde_tests)
