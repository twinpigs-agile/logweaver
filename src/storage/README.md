# Shared local storage

`Storage(path, sizes)` opens or creates a v5 file. Sizes include both ring
headers. `Storage(path)` only opens an existing file. Opening always validates
the collection and attempts recovery if needed. A missing or conflicting UUID
prevents access. A changed OS boot ID updates the clock generation and clears
the prior correction without rewriting records.

```cpp
#include "storage.hpp"
#include <array>

void append(const std::filesystem::path& path)
{
    using namespace logweaver::impl;
    constexpr std::array<std::uint64_t, 2> sizes{65536, 16384};
    constexpr SeverityMapping mapping{0, 0, 0, 0, 0, 1, 1, 1};
    Storage storage(path, sizes, mapping);
    auto access = storage.lock();
    const auto result = access->write({.severity = Severity::info, .message = "ready"});
    if (!result) {
        access.require_recovery();
        throw StorageError(result.error);
    }
}
```

The eight ring indices correspond to `system`, `fatal`, `critical`, `error`,
`warning`, `info`, `debug` and `trace` in that order. Each must be less than the
ring count. The example sends info, debug and trace to ring 1. Omitting the
mapping routes every level to ring 0 on creation and reads the stored mapping
on reopen. An explicit mapping must match the existing one.

Entries default to `info`. Routed `write(entry)` rejects `system`, which is
reserved for LogWeaver diagnostics via `write_system(entry)`. Low-level
`write(index, entry)` bypasses routing. Each record retains its own level,
available through `record.severity()` even when several levels share a ring.

Keep the storage instance alive for the whole scope of the guard. Never
reacquire the same mutex on that thread. Readers, iterators and record views
borrow mapped bytes and must stay inside the guard. For longer processing,
use `copy_after` under the guard and inspect the caller-owned batch afterwards.
Do not reinitialize a live collection through the guard.

## Deployment

- Share the **directory** containing the data file and its `.lw-lock` file.
  Mounting only the data file into containers creates separate lock domains.
  Use a local filesystem with coherent shared mappings on one kernel.
  Do not mix different hosts, VMs or operating systems on the same live file.
- Give the participating accounts read/write access to both files. Configure
  the parent directory's inherited ACLs or POSIX group, default ACL and umask
  for new files. Creation also needs permission to publish a file in that
  directory. Protect the directory from replacement by untrusted accounts.
- Use one stable filename. Hard links are rejected. Never remove, truncate,
  resize or replace either live file. The lock file is native coordination
  state and is separate from the portable v5 bytes.
- On Linux the volume must support open-file-description locks and shared
  futexes. All clients need a compatible pthread ABI and a consistent boot ID.
  A shared `/dev/shm` or identical absolute mount path is unnecessary.
- Windows clients including services must share the Global kernel object
  namespace. Isolated Windows container silos cannot coordinate across
  separate namespaces. The mutex key uses the companion file's volume and ID.
- macOS uses independent file locks, a mapped recovery marker and a pthread
  exit hook. Process exit releases the file lock. Forced Mach thread termination
  that bypasses pthread cleanup while the process lives is unsupported.

## Interrupted operations

The next owner validates and repairs before granting access after abandonment
or an explicit `require_recovery()`. If recovery throws, the obligation passes
to the next owner. Supply the original sizes when opening a file that needs
both configuration tables rebuilt. If both mapping copies are lost, also
supply the original mapping for a non-default configuration. Recovery checks
the reconstructed configuration against the stored fingerprint.

An open with mismatched sizes or mapping rejects the caller's configuration without
marking a healthy file for recovery.

Creation publishes a completed file by a no-replace rename. Each open holds
the storage mutex while cleaning up orphaned staging files. Reserve the name
`<filename>.lw-init-<high>-<low>` for staging, with the two UUIDv4 halves
in decimal. Cleanup skips links, directories, files with their own
`.lw-lock` companion and files whose published UUID differs from the name.
Files that cannot be removed are retried on later opens. The protocol covers
process termination and interrupted writes. It does not guarantee durability
of every record across power loss.
