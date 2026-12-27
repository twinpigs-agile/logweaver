# LogWeaver

The C and C++20 clients write to the same local `events.lw` storage. The
first write opens the file and creates it if needed. Call `initialize()`
explicitly to check startup status before writing.

```cpp
#include <logweaver/logger.hpp>

void received(std::span<const std::byte> bytes)
{
    using namespace logweaver;
    write(Severity::info, "network", "Packet received",
          {"application/octet-stream", bytes});
}
```

See the complete [C](examples/logger.c) and [C++](examples/logger.cpp)
examples. Both APIs return a status that callers may ignore. Success is
`LOGWEAVER_OK` in C and `logweaver::Status::ok` in C++. Errors stay inside
the ABI. A failed initialization can be retried.

## Storage

Set `LOGWEAVER_HOME` to a writable directory, or use
`LOGWEAVER_PORTABLE=1` to store files in `logweaver/` beside the program.
The home setting takes priority. Otherwise the client uses system locations.
Choose these settings before the first call and keep them stable while
logging. The [example logweaver.conf](examples/logweaver.conf) matches
the built-in defaults.

| Ring | Size | Severity |
| --- | ---: | --- |
| 0 | 1 MiB | system (internal only) |
| 1 | 4 MiB | fatal, critical |
| 2 | 8 MiB | error |
| 3 | 16 MiB | warning |
| 4 | 32 MiB | info |
| 5 | 64 MiB | debug, trace |

Only a new file uses these defaults or the INI file. Existing storage
retains its partition and routing. See [storage configuration and
deployment](src/storage/README.md) for paths, permissions and recovery.

## Calls and lifetimes

- Text and attachment lengths are byte counts. Embedded zeros are preserved.
  Keep each buffer readable until the call returns. C callers can pass
  `NULL, 0` for an empty field. Each record must fit its selected ring.
- Before locking storage for a write, the client reads one byte at each
  page-size interval and the last byte of each input range. This can move
  page faults outside the critical section. It cannot validate pointers
  or guarantee that pages stay resident.
- The client records the process ID, native thread ID, host, executable
  name, current storage time base and boot-relative monotonic nanoseconds.
  The shared event counter orders records.
- Initialization is thread-safe. After the first success the client keeps
  its process metadata and storage mapping until process exit, including
  while other static objects are being destroyed. Changing the environment
  or configuration does not redirect an initialized client.
- Normal writes allocate no heap memory and take only the storage mutex.
  Keep the shared library loaded for the lifetime of the process.

## POSIX prefork workers

Initialize the client in a single-threaded parent before calling `fork()`.
Either `initialize()` or the first successful write does this. Fork between
logging calls, with no storage lock held. Parent and child can then log to
the inherited mapping using the same interprocess mutex and event counter.
Repeated and nested forks are supported. Each child refreshes its own cached
PID without reopening storage. If handler registration fails, initialization
returns `Status::platform_error` and can be retried.

When a **multithreaded** process calls `fork()`, the child must restrict
itself to async-signal-safe operations until a successful `exec()`. Neither
logging nor initialization is async-signal-safe. Do not call them from the
child before exec, including from other fork handlers. Use `_exit()` if
exec fails. See [pthread_atfork(3)](https://man7.org/linux/man-pages/man3/pthread_atfork.3.html).
Only use regular `fork()` for prefork logging. Calls that bypass the
registered handlers, such as `_Fork()` or a raw system call, cannot refresh
the cached PID.

## Build and install the client

The client requires a C++20 compiler and native platform libraries. Tests
use GoogleTest. For a standalone shared library without test dependencies,
run the following commands from the source directory.

```sh
cmake -S . -B build/client -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=ON
cmake --build build/client --target logweaver_client
cmake --install build/client --prefix build/sdk
```

Use `-DBUILD_SHARED_LIBS=OFF` for a static archive. Point
`CMAKE_PREFIX_PATH` at the install prefix in a consuming CMake project.

```cmake
find_package(logweaver CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE logweaver::client)
```

For static linking from C, enable C++ as a project language so the linker
can include the C++ runtime. The shared library exposes the two functions
in [logger.h](include/logweaver/logger.h). The [C++ wrapper](include/logweaver/logger.hpp)
calls that same ABI.
