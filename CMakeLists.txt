cmake_minimum_required(VERSION 3.25)

project(LogWeaver VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


add_library(logweaver_core STATIC
        src/ringbuffer/record.hpp
        src/ringbuffer/record.cpp
)


include(CTest)

if(BUILD_TESTING)

    find_package(GTest CONFIG REQUIRED)

    add_executable(logweaver_tests
            tests/ringbuffer/test_record.cpp
    )

    target_link_libraries(logweaver_tests PRIVATE
            logweaver_core
            GTest::gtest_main
    )

    include(GoogleTest)

    gtest_discover_tests(logweaver_tests)

endif()
