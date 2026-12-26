add_executable(fde_bench engine_benchmark.cpp)
target_link_libraries(fde_bench PRIVATE fde fde_options benchmark::benchmark)
