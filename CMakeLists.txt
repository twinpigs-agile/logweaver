cmake_minimum_required(VERSION 3.25)

project(LogWeaver VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


set(LOGWEAVER_CORE_SOURCES

        src/ringbuffer/binary.hpp

        src/ringbuffer/record.hpp
        src/ringbuffer/record.cpp
        src/ringbuffer/recordbatch.hpp

        src/ringbuffer/ringbuffer.hpp
        src/ringbuffer/ringbuffer.cpp

        src/ringbuffer/ringbuffers.hpp
        src/ringbuffer/ringbuffers.cpp
        src/ringbuffer/ringiterator.cpp
)


add_library(logweaver_core STATIC
        ${LOGWEAVER_CORE_SOURCES}
)


include(CTest)

if(BUILD_TESTING)

    find_package(GTest CONFIG REQUIRED)

    include(GoogleTest)


    # --------------------------------------------------------
    # Regular unit tests
    # --------------------------------------------------------

    add_executable(logweaver_tests
            tests/ringbuffer/test_record.cpp
            tests/ringbuffer/test_ringbuffer.cpp
            tests/ringbuffer/test_ringbuffers.cpp
            tests/ringbuffer/test_recordbatch.cpp
    )

    target_link_libraries(logweaver_tests PRIVATE
            logweaver_core
            GTest::gtest_main
    )

    gtest_discover_tests(logweaver_tests)


    # --------------------------------------------------------
    # Fault injection tests
    # --------------------------------------------------------

    add_executable(logweaver_crash_tests

            ${LOGWEAVER_CORE_SOURCES}

            tests/ringbuffer/test_crash.cpp
            tests/ringbuffer/test_ringbuffers_crash.cpp
    )

    target_compile_definitions(logweaver_crash_tests PRIVATE
            LOGWEAVER_FAULT_INJECTION
    )

    target_link_libraries(logweaver_crash_tests PRIVATE
            GTest::gtest_main
    )

    gtest_discover_tests(logweaver_crash_tests)

endif()
