# SPDX-License-Identifier: Apache-2.0
cmake_minimum_required(VERSION 3.25)

project(LogWeaver VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


set(LOGWEAVER_CORE_SOURCES

        src/severity.hpp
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
        src/ringbuffer/ringsnapshot.hpp
        src/ringbuffer/ringsnapshot.cpp
)


set(LOGWEAVER_PLATFORM_SOURCES
        src/clockmetadata.hpp
        src/ini.cpp
        src/ini.hpp
        src/platform/clock.hpp src/platform/offset.hpp
        src/platform/mappedfile.hpp
        src/platform/storageextent.hpp
        src/platform/namedmutex.hpp
        src/platform/mutexname.hpp
        src/platform/paths.hpp
        src/platform/paths.cpp
        src/platform/process.hpp
        src/platform/process.cpp
        src/storage/config.hpp
        src/storage/config.cpp
        src/storage/storage.hpp
        src/storage/storage.cpp
)

if(WIN32)
    list(APPEND LOGWEAVER_PLATFORM_SOURCES
            src/platform/mappedfile_windows.cpp
            src/platform/clock_windows.cpp
            src/platform/namedmutex_windows.cpp)
    set(LOGWEAVER_PLATFORM_LIBRARIES shell32 advapi32 bcrypt)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    find_package(Threads REQUIRED)
    list(APPEND LOGWEAVER_PLATFORM_SOURCES
            src/platform/mappedfile_posix.cpp
            src/platform/clock_posix.cpp)
    if(APPLE)
        list(APPEND LOGWEAVER_PLATFORM_SOURCES src/platform/namedmutex_macos.cpp)
    else()
        list(APPEND LOGWEAVER_PLATFORM_SOURCES src/platform/namedmutex_linux.cpp)
    endif()
    set(LOGWEAVER_PLATFORM_LIBRARIES Threads::Threads)
else()
    message(FATAL_ERROR "Storage requires Windows, Linux or macOS")
endif()

add_library(logweaver_objects OBJECT
        ${LOGWEAVER_CORE_SOURCES}
        ${LOGWEAVER_PLATFORM_SOURCES}
)
set_target_properties(logweaver_objects PROPERTIES
        POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_libraries(logweaver_objects PRIVATE ${LOGWEAVER_PLATFORM_LIBRARIES})

add_library(logweaver_core STATIC $<TARGET_OBJECTS:logweaver_objects>)
target_link_libraries(logweaver_core PRIVATE ${LOGWEAVER_PLATFORM_LIBRARIES})

include(GNUInstallDirs)
add_library(logweaver_client
        src/logger.cpp
        $<TARGET_OBJECTS:logweaver_objects>
)
add_library(logweaver::client ALIAS logweaver_client)
set_target_properties(logweaver_client PROPERTIES
        OUTPUT_NAME logweaver EXPORT_NAME client
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_include_directories(logweaver_client PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(logweaver_client PUBLIC cxx_std_20)
target_link_libraries(logweaver_client PRIVATE ${LOGWEAVER_PLATFORM_LIBRARIES})
if(BUILD_SHARED_LIBS)
    target_compile_definitions(logweaver_client PUBLIC LOGWEAVER_SHARED PRIVATE LOGWEAVER_BUILDING_CLIENT)
    if(APPLE)
        target_link_options(logweaver_client PRIVATE "LINKER:-exported_symbol,_logweaver_initialize"
                "LINKER:-exported_symbol,_logweaver_write")
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(exports "${CMAKE_CURRENT_SOURCE_DIR}/src/platform/client.map")
        target_link_options(logweaver_client PRIVATE "LINKER:--version-script=${exports}")
        set_property(TARGET logweaver_client APPEND PROPERTY LINK_DEPENDS "${exports}")
    endif()
endif()

install(TARGETS logweaver_client EXPORT logweaverTargets)
install(DIRECTORY include/logweaver DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT logweaverTargets NAMESPACE logweaver:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/logweaver)
install(FILES cmake/logweaverConfig.cmake DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/logweaver)

add_library(logweaver_query STATIC EXCLUDE_FROM_ALL
        src/query/ir.hpp src/query/types.hpp src/query/context.hpp
        src/query/calendar.hpp src/query/calendar.cpp
        src/query/parser.cpp src/query/parser.hpp src/query/text.hpp
        src/query/lexer.cpp src/query/lexer.hpp src/query/source.hpp
        src/query/names.hpp src/query/parameters.hpp src/query/parameters.cpp
        src/query/semantic.hpp src/query/semantic.cpp src/query/operations.cpp
        src/query/sql.hpp src/query/executor.hpp src/query/sqlitelayout.hpp src/query/sqlitegenerator.hpp src/query/sqlitegenerator.cpp)
target_compile_features(logweaver_query PUBLIC cxx_std_20)

add_library(logweaver_viewer_index STATIC EXCLUDE_FROM_ALL
        src/viewer/chronologicalindex.cpp src/viewer/chronologicalindex.hpp
        src/viewer/viewport.cpp src/viewer/viewport.hpp)
target_compile_features(logweaver_viewer_index PUBLIC cxx_std_20)

add_executable(logweaver-viewer-bench EXCLUDE_FROM_ALL tests/benchmarks/viewer.cpp)
target_link_libraries(logweaver-viewer-bench PRIVATE logweaver_viewer_index)

add_executable(logweaver-prefetch-bench EXCLUDE_FROM_ALL tests/benchmarks/prefetch.cpp)
target_link_libraries(logweaver-prefetch-bench PRIVATE logweaver_viewer_index)

option(LOGWEAVER_BUILD_DAEMON "Build logweaverd and its tests" ON)
option(LOGWEAVER_BUILD_SQLITE_QUERY "Build the SQLite query executor and connection helpers" ${LOGWEAVER_BUILD_DAEMON})
if(LOGWEAVER_BUILD_DAEMON OR LOGWEAVER_BUILD_SQLITE_QUERY)
    find_package(SQLite3 CONFIG REQUIRED)
    add_library(logweaver_sqlite_schema STATIC
            src/daemon/sqliteschema.cpp src/daemon/sqliteschema.hpp
            src/daemon/sqlitestatement.hpp src/daemon/sqlitedefinition.hpp)
    target_compile_features(logweaver_sqlite_schema PUBLIC cxx_std_20)
    target_link_libraries(logweaver_sqlite_schema PUBLIC SQLite::SQLite3 PRIVATE logweaver_core)
endif()
if(LOGWEAVER_BUILD_SQLITE_QUERY)
    add_library(logweaver_query_sqlite STATIC src/query/sqlitefunctions.hpp src/query/sqlitefunctions.cpp
            src/query/sqliteexecutor.hpp src/query/sqliteexecutor.cpp)
    target_link_libraries(logweaver_query_sqlite PUBLIC logweaver_query SQLite::SQLite3 PRIVATE logweaver_sqlite_schema)
endif()

if(LOGWEAVER_BUILD_DAEMON)
    if(WIN32)
        set(LOGWEAVER_HOST src/daemon/host_windows.cpp)
    else()
        set(LOGWEAVER_HOST src/daemon/host_posix.cpp)
    endif()
    set(LOGWEAVER_DAEMON_SOURCES
            src/daemon/collector.cpp
            src/daemon/collector.hpp
            src/daemon/diagnostics.hpp
            src/daemon/offsets.hpp
            src/daemon/output.hpp
            src/daemon/daemonconfig.cpp
            src/daemon/daemonconfig.hpp
            src/daemon/database.cpp
            src/daemon/database.hpp
            src/daemon/sqlitedatabase.cpp
            src/daemon/sqlitedatabase.hpp
            src/daemon/sqliteretention.hpp)
    add_executable(logweaverd
            src/daemon/main.cpp
            src/daemon/application.cpp
            src/daemon/host.hpp
            ${LOGWEAVER_DAEMON_SOURCES}
            ${LOGWEAVER_HOST})
    target_compile_definitions(logweaverd PRIVATE LOGWEAVER_VERSION="${PROJECT_VERSION}")
    target_link_libraries(logweaverd PRIVATE logweaver_core logweaver_sqlite_schema)
    if(APPLE)
        # Older libc++ releases gate C++20 stop tokens behind this flag.
        include(CheckCXXSourceCompiles)
        check_cxx_source_compiles("#include <stop_token>
            int main() { std::stop_source stop; stop.request_stop(); }" LOGWEAVER_HAS_STOP_TOKEN)
        if(NOT LOGWEAVER_HAS_STOP_TOKEN)
            target_compile_options(logweaverd PRIVATE -fexperimental-library)
        endif()
    endif()
    install(TARGETS logweaverd RUNTIME_DEPENDENCY_SET daemon_runtime COMPONENT daemon EXCLUDE_FROM_ALL)
    if(MINGW)
        # A Windows service cannot rely on the developer's PATH.
        get_filename_component(LOGWEAVER_TOOLCHAIN_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
        install(RUNTIME_DEPENDENCY_SET daemon_runtime
                DIRECTORIES "${LOGWEAVER_TOOLCHAIN_BIN}"
                PRE_INCLUDE_REGEXES "^lib(gcc_s_|stdc[+][+]|winpthread-)"
                PRE_EXCLUDE_REGEXES ".*"
                RUNTIME COMPONENT daemon EXCLUDE_FROM_ALL)
    endif()
endif()

include(CTest)
option(LOGWEAVER_BUILD_EXAMPLES "Build the C and C++ client examples" ${BUILD_TESTING})
if(LOGWEAVER_BUILD_EXAMPLES OR BUILD_TESTING)
    enable_language(C)
endif()

if(LOGWEAVER_BUILD_EXAMPLES)
    add_executable(logweaver_example_c examples/logger.c)
    target_link_libraries(logweaver_example_c PRIVATE logweaver::client)
endif()

# The daemon integration tests launch the public C++ client in its own process.
if(LOGWEAVER_BUILD_EXAMPLES OR (BUILD_TESTING AND LOGWEAVER_BUILD_DAEMON))
    add_executable(logweaver_example_cpp examples/logger.cpp)
    target_link_libraries(logweaver_example_cpp PRIVATE logweaver::client)
endif()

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
            tests/ringbuffer/test_ringsnapshot.cpp
            tests/storage/test_config.cpp
    )

    target_link_libraries(logweaver_tests PRIVATE
            logweaver_core
            GTest::gtest_main
    )

    gtest_discover_tests(logweaver_tests)

    add_executable(logweaver_viewer_tests tests/viewer/chronologicalindex.cpp tests/viewer/viewport.cpp)
    target_link_libraries(logweaver_viewer_tests PRIVATE logweaver_viewer_index GTest::gtest_main)
    gtest_discover_tests(logweaver_viewer_tests)

    add_executable(logweaver_query_tests
            tests/query/test_language.cpp tests/query/test_ir.cpp tests/query/test_types.cpp tests/query/test_semantic.cpp)
    target_link_libraries(logweaver_query_tests PRIVATE logweaver_query GTest::gtest_main)
    gtest_discover_tests(logweaver_query_tests)

    add_executable(logweaver_client_tests tests/client/test_logger.cpp tests/client/c_client.c)
    target_link_libraries(logweaver_client_tests PRIVATE logweaver::client logweaver_core GTest::gtest)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT BUILD_SHARED_LIBS)
        # Exercise registration failure without any hooks in the shipped client.
        target_compile_definitions(logweaver_client_tests PRIVATE LOGWEAVER_WRAP_ATFORK)
        target_link_options(logweaver_client_tests PRIVATE "LINKER:--wrap=pthread_atfork")
    endif()
    gtest_discover_tests(logweaver_client_tests)

    if(LOGWEAVER_BUILD_DAEMON)
        add_executable(logweaver_daemon_tests
                tests/daemon/test_daemon.cpp
                tests/daemon/test_collector.cpp
                tests/daemon/test_sqlitedatabase.cpp
                ${LOGWEAVER_DAEMON_SOURCES})
        target_link_libraries(logweaver_daemon_tests PRIVATE logweaver_core logweaver_sqlite_schema GTest::gtest_main)
        if(LOGWEAVER_BUILD_SQLITE_QUERY)
            target_sources(logweaver_daemon_tests PRIVATE tests/query/test_sql.cpp tests/query/test_execution.cpp)
            target_link_libraries(logweaver_daemon_tests PRIVATE logweaver_query_sqlite)
        endif()
        add_dependencies(logweaver_daemon_tests logweaverd logweaver_example_cpp)
        if(WIN32)
            add_executable(logweaver_noisy_host
                    src/daemon/main.cpp src/daemon/host_windows.cpp tests/daemon/noisy_application.cpp)
            target_compile_definitions(logweaver_noisy_host PRIVATE LOGWEAVER_VERSION="${PROJECT_VERSION}")
            target_link_libraries(logweaver_noisy_host PRIVATE logweaver_core)
            add_dependencies(logweaver_daemon_tests logweaver_noisy_host)
        endif()
        gtest_discover_tests(logweaver_daemon_tests PROPERTIES TIMEOUT 30)
    endif()

    # A custom main also runs the child processes used by these tests.
    add_executable(logweaver_mutex_tests
            ${LOGWEAVER_CORE_SOURCES}
            ${LOGWEAVER_PLATFORM_SOURCES}
            src/logger.cpp
            tests/platform/test_namedmutex.cpp
            tests/storage/test_storage.cpp
    )
    target_include_directories(logweaver_mutex_tests PRIVATE include)
    target_compile_definitions(logweaver_mutex_tests PRIVATE LOGWEAVER_STORAGE_TESTING LOGWEAVER_FAULT_INJECTION)
    target_link_libraries(logweaver_mutex_tests PRIVATE GTest::gtest ${LOGWEAVER_PLATFORM_LIBRARIES})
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

option(LOGWEAVER_BUILD_RPC "Build internal native query RPC components" OFF)
option(LOGWEAVER_BUILD_RPC_TESTS "Build isolated loopback RPC tests" OFF)
if(LOGWEAVER_BUILD_RPC OR LOGWEAVER_BUILD_RPC_TESTS)
    if(NOT LOGWEAVER_BUILD_SQLITE_QUERY OR (LOGWEAVER_BUILD_RPC_TESTS AND NOT BUILD_TESTING))
        message(FATAL_ERROR "RPC needs SQLite query execution and RPC tests require BUILD_TESTING")
    endif()
    include(cmake/RpcTests.cmake)
endif()
