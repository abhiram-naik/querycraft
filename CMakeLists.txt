cmake_minimum_required(VERSION 3.16)
project(QueryCraft VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(QC_BUILD_TESTS "Build unit tests" ON)
option(QC_SANITIZE "Build with AddressSanitizer + UBSan" OFF)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
  if(QC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
  endif()
endif()

# ---- core engine library ----
add_library(querycraft_core
  src/value.cpp
  src/lexer.cpp
  src/parser.cpp
  src/pager.cpp
  src/table_heap.cpp
  src/btree.cpp
  src/catalog.cpp
  src/executor.cpp
  src/database.cpp
  src/format.cpp
)
target_include_directories(querycraft_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ---- REPL ----
add_executable(querycraft src/main.cpp)
target_link_libraries(querycraft PRIVATE querycraft_core)

# ---- web playground server ----
add_library(querycraft_web src/server/http.cpp src/server/playground.cpp)
target_include_directories(querycraft_web PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/server)
target_link_libraries(querycraft_web PUBLIC querycraft_core)
find_package(Threads REQUIRED)
target_link_libraries(querycraft_web PUBLIC Threads::Threads)

add_executable(querycraft_server src/server/server_main.cpp)
target_link_libraries(querycraft_server PRIVATE querycraft_web)

# ---- micro benchmark ----
add_executable(qc_bench tools/bench.cpp)
target_link_libraries(qc_bench PRIVATE querycraft_core)

# ---- tests ----
if(QC_BUILD_TESTS)
  enable_testing()
  find_package(GTest QUIET)
  if(NOT GTest_FOUND)
    include(FetchContent)
    FetchContent_Declare(
      googletest
      URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
    )
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
  endif()

  add_executable(querycraft_tests
    tests/lexer_test.cpp
    tests/parser_test.cpp
    tests/pager_test.cpp
    tests/btree_test.cpp
    tests/table_heap_test.cpp
    tests/database_test.cpp
    tests/persistence_test.cpp
    tests/playground_test.cpp
  )
  target_link_libraries(querycraft_tests PRIVATE querycraft_web GTest::gtest_main)
  include(GoogleTest)
  gtest_discover_tests(querycraft_tests)
endif()
