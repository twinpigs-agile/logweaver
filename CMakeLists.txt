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
        src/ringbuffer/storageformat.hpp
        src/ringbuffer/ringbuffers.cpp
        src/ringbuffer/ringiterator.cpp
)


if(WIN32)
    set(LOGWEAVER_MUTEX_SOURCE src/platform/namedmutex_windows.cpp)
    set(LOGWEAVER_MUTEX_LIBRARIES shell32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)
    set(LOGWEAVER_MUTEX_SOURCE src/platform/namedmutex_linux.cpp)
    set(LOGWEAVER_MUTEX_LIBRARIES Threads::Threads)
else()
    message(FATAL_ERROR "NamedMutex requires Windows or Linux")
endif()

add_library(logweaver_core STATIC
        ${LOGWEAVER_CORE_SOURCES}
        src/platform/namedmutex.hpp
        src/platform/mutexname.hpp
        ${LOGWEAVER_MUTEX_SOURCE}
)

target_link_libraries(logweaver_core PRIVATE ${LOGWEAVER_MUTEX_LIBRARIES})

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

    # A custom main also runs the child processes used by these tests.
    add_executable(logweaver_mutex_tests
            ${LOGWEAVER_MUTEX_SOURCE}
            tests/platform/test_namedmutex.cpp
    )
    target_compile_definitions(logweaver_mutex_tests PRIVATE LOGWEAVER_FAULT_INJECTION)
    target_link_libraries(logweaver_mutex_tests PRIVATE GTest::gtest ${LOGWEAVER_MUTEX_LIBRARIES})
    gtest_discover_tests(logweaver_mutex_tests PROPERTIES TIMEOUT 60)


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
