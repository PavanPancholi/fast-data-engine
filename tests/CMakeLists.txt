include(GoogleTest)

add_executable(fde_tests
  unit/arguments_test.cpp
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
  unit/writer_test.cpp
  ${PROJECT_SOURCE_DIR}/apps/arguments.cpp)
target_include_directories(fde_tests PRIVATE unit ${PROJECT_SOURCE_DIR}/apps)
target_link_libraries(fde_tests PRIVATE fde fde_options GTest::gtest_main)
gtest_discover_tests(fde_tests)

# The integration tests run the real program and compare its answers with pandas.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  execute_process(COMMAND ${Python3_EXECUTABLE} -c "import pytest, pandas"
                  RESULT_VARIABLE missing_modules OUTPUT_QUIET ERROR_QUIET)
  if(missing_modules EQUAL 0)
    add_test(NAME integration
             COMMAND ${Python3_EXECUTABLE} -m pytest -q -p no:cacheprovider
                     ${CMAKE_CURRENT_SOURCE_DIR}/integration)
    set_tests_properties(integration PROPERTIES ENVIRONMENT "FDE_BINARY=$<TARGET_FILE:fde_cli>")
  else()
    message(STATUS "Integration tests are off: they need the Python packages pytest and pandas")
  endif()
endif()
