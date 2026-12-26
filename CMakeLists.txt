cmake_minimum_required(VERSION 3.20)
project(fast_data_engine VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(FDE_BUILD_TESTS "Build unit and integration tests" ON)
option(FDE_BUILD_BENCHMARKS "Build the Google Benchmark suite" OFF)
option(FDE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
set(FDE_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. address,undefined or thread")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Threads REQUIRED)

if(FDE_SANITIZE)
  # Applied globally so that GoogleTest is instrumented too.
  add_compile_options(-fsanitize=${FDE_SANITIZE} -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${FDE_SANITIZE})
endif()

add_library(fde_options INTERFACE)
target_compile_options(fde_options INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
                                             -Wno-sign-conversion)
if(FDE_WARNINGS_AS_ERRORS)
  target_compile_options(fde_options INTERFACE -Werror)
endif()

add_library(fde
  src/column.cpp
  src/correlation.cpp
  src/csv_reader.cpp
  src/dictionary.cpp
  src/evaluate.cpp
  src/expression.cpp
  src/generator.cpp
  src/group_by.cpp
  src/index.cpp
  src/log.cpp
  src/mapped_file.cpp
  src/number_format.cpp
  src/profiler.cpp
  src/sort.cpp
  src/statistics.cpp
  src/table.cpp
  src/thread_pool.cpp
  src/writer.cpp)
target_include_directories(fde PUBLIC include)
target_compile_features(fde PUBLIC cxx_std_20)
target_link_libraries(fde PUBLIC Threads::Threads PRIVATE fde_options)

add_executable(fde_cli apps/main.cpp apps/arguments.cpp apps/commands.cpp)
set_target_properties(fde_cli PROPERTIES OUTPUT_NAME fde)
target_link_libraries(fde_cli PRIVATE fde fde_options)

include(GNUInstallDirs)
install(TARGETS fde_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(FDE_BUILD_TESTS OR FDE_BUILD_BENCHMARKS)
  include(cmake/Dependencies.cmake)
endif()
if(FDE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
if(FDE_BUILD_BENCHMARKS)
  add_subdirectory(bench)
endif()
