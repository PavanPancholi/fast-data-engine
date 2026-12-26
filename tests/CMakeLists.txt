include(GoogleTest)

add_executable(fde_tests
  unit/column_test.cpp
  unit/csv_reader_test.cpp
  unit/evaluate_test.cpp
  unit/expression_test.cpp
  unit/group_by_test.cpp
  unit/index_test.cpp
  unit/number_format_test.cpp
  unit/sort_test.cpp
  unit/statistics_test.cpp
  unit/thread_pool_test.cpp
  unit/writer_test.cpp)
target_include_directories(fde_tests PRIVATE unit)
target_link_libraries(fde_tests PRIVATE fde fde_options GTest::gtest_main)
gtest_discover_tests(fde_tests)
