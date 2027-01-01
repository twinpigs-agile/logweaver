# SPDX-License-Identifier: GPL-3.0-only
find_package(CapnProto 1.6.1 EXACT CONFIG REQUIRED)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
set(CAPNPC_SRC_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/tests/rpc")
capnp_generate_cpp(rpc_sources rpc_headers tests/rpc/reader.capnp)
add_library(logweaver_rpc_fixture STATIC ${rpc_sources} ${rpc_headers}
    tests/rpc/convert.cpp tests/rpc/worker.cpp tests/rpc/service.cpp src/daemon/sqlitedatabase.cpp)
target_include_directories(logweaver_rpc_fixture PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(logweaver_rpc_fixture PUBLIC logweaver_query_sqlite logweaver_sqlite_schema
    CapnProto::capnp-rpc Threads::Threads)
foreach(role server client)
    add_executable(logweaver-rpc-test-${role} tests/rpc/${role}.cpp)
    target_link_libraries(logweaver-rpc-test-${role} PRIVATE logweaver_rpc_fixture)
endforeach()
add_executable(logweaver_rpc_tests tests/rpc/unit.cpp)
target_link_libraries(logweaver_rpc_tests PRIVATE logweaver_rpc_fixture GTest::gtest_main)
add_test(NAME Rpc.ConversionAndWorkers COMMAND logweaver_rpc_tests)
add_test(NAME Rpc.Loopback COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/scripts/rpc_fixture.py"
    $<TARGET_FILE:logweaver-rpc-test-server> $<TARGET_FILE:logweaver-rpc-test-client>)
set_tests_properties(Rpc.ConversionAndWorkers Rpc.Loopback PROPERTIES TIMEOUT 90)
