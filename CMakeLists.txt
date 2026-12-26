cmake_minimum_required(VERSION 3.20)
project(battleship LANGUAGES C)

set(THREADS_PREFER_PTHREAD_FLAG TRUE)
find_package(Threads REQUIRED)

add_executable(battleship src/battleship.c)
set_target_properties(battleship PROPERTIES
    C_STANDARD 17
    C_STANDARD_REQUIRED YES
    C_EXTENSIONS NO
)
target_link_libraries(battleship PRIVATE Threads::Threads)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(battleship PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME baseline
        COMMAND "${CMAKE_COMMAND}" -E env "BATTLESHIP=$<TARGET_FILE:battleship>"
                "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_baseline.py"
    )
    set_tests_properties(baseline PROPERTIES TIMEOUT 30)
endif()
