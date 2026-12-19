[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::simulated_disk

```cpp
#include <sgcl/io/simulated_disk.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class simulated_disk {
    public:
        struct options;
        struct statistics;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::simulated_disk` is a disk in memory for tests: files, directories and links, each in two states, what reads
see and what a power loss keeps for certain, with the changes between them pending in program order. Once
[installed](install.md) (or for the tasks of [run](run.md)), it is where io's files and paths go — `open`, `read`,
`write`, `sync`, `stat`, `mkdir`, `rename`, `remove`, `read_dir`, `copy_file`, `temp_file`, `lock_file`, `write_file`
with its atomic replace, and everything built on them — so the code under test runs as it is. A
[crash](crash.md) keeps what its kind keeps: a process crash every completed write; a power loss what was made
durable and a seeded part of the rest, in the order the barriers allow, a write of several sectors possibly torn.
Faults at rates of their own (`EIO`, a flipped bit in a sector read, a full disk) come from the seed, so a test sees
the same disk every run. Usable in any build; under [sgcl::sim](../../sim/README.md) every machine has one.

ALICE (OSDI 2014) and CrashMonkey test file systems and applications by replaying traces of system calls through
models of what a crash may keep; this is such a model, built into io, which the program needs no change to use.

## Rules

- One disk is installed at a time (asserted in debug builds). Like a manual clock, the object belongs to its scope:
  not copyable, not movable, its destructor uninstalls it. A task given to [run](run.md) is on that disk installed or
  not, and so is every task it starts and every blocking job it submits.
- Paths start at `/`; a relative one is taken from `/`. A fresh disk has `/` and `/tmp`, which `io::temp_dir()` is
  while a disk is in use. Symlinks are followed as POSIX says, at most 40 in a path (`ELOOP`); a name has at most 255
  bytes, a path 4096 (`ENAMETOOLONG`). Permissions are kept, not enforced. A file belongs to the account that made it: on a
  [machine](../../sim/machine_options.md) of a run, the machine's first account (its home made on the disk with
  it); on a disk installed alone, uid 0 and gid 0; `chown` changes it.
- `file::sync()` makes the file's data and metadata durable, not its name: a directory's sync (a file opened on the
  directory) makes its names durable, as fsync(2) says. An inode's metadata (mode, owner, times) persists with or
  after the link that made it, so syncing a new file whose metadata changed makes its first name durable too, as a
  journaled file system commits them together; its data may persist before any name, and the file then has the mode
  it was made with. `sync_data()` makes the data and the size durable, as io
  documents it on every system; `barrier()` orders the writes (those before it persist before those after it) and
  makes nothing durable. `open_flags::sync` makes each write durable when it returns. The kernel writes data back by
  itself: once the pending entries hold 64 MiB (or the capacity, at least 1 MiB), the oldest become durable; an entry
  counts its own words (about 300 bytes) besides its data, so metadata alone and one-byte writes reach that bound
  too. Data a sync made durable that the program no longer has (a file synced and removed before its name
  persisted, a truncate pending) is held until the entry that removes it persists, as a file system frees blocks
  only when the unlink commits; once such bytes pass the same bound, the whole log becomes durable, as a file system
  commits when space runs short.
- A sync that fails (`sync_error`, `EIO`) loses the file's pending writes for good: they stay visible, but no later
  sync makes them durable and a power loss drops them, as fsync(2) documents for write-back errors. Its truncates,
  metadata, stay pending.
- A write past the capacity is short, and the next one `ENOSPC`; `allocate` reserves the space a later write needs.
- A file opened before a crash fails with `EIO` from then on (its close succeeds); its locks are gone.
- Locks (`lock_file`) are per open file, as flock and OFD locks are: two opens exclude each other.
- What a test puts on the disk ([add_file](add_file.md), [import](import.md)) is durable at once.
- `io::glob` and `io::path::glob` are simulated: their listing and their tests of an entry's type go through the
  disk, as `read_dir` does.
- Not simulated: `io::map`, shared memory, pipes, `io::watch` (the real file system's), processes; a call of them
  goes to the system's. `io::dir_fs`, a tree that works by its root's descriptor, is refused instead, with `ENOTSUP`
  (`std::errc::not_supported`), and in a run of [sgcl::sim](../../sim/README.md) fails the run with
  `failure_kind::escape`; so does `watch_text_files`, which makes one, and so does
  [move_to_trash](../move_to_trash.md), whose trash is the real file system's: the host's file of the path is never
  touched.

## How it works

Every change the program makes is an entry — a write with its bytes, a truncate, a name linked, unlinked or renamed,
a mode, a time — applied to the volatile tree at once and appended to the log, where it waits until it persists. Each
entry records the barrier epoch it was made in and the entries it needs persisted first (a rename after the link of
its source, a name in a directory after the directory's own). A power loss draws, epoch by epoch, which entries persist:
each on a coin of the seed, under its dependencies, as a prefix when `reorder` (or, for a directory's names,
`any_namespace_order`) is off, a write longer than a sector kept in whole sectors on a `torn` draw; when an epoch is not
kept whole, no later epoch keeps anything, which is what a barrier means. The durable tree is then what reads see.

An operation is a lock of the disk's mutex, a lookup of the path (a map per directory) and a copy of the bytes, held
twice while they are pending (in the tree and in the log): a write of n bytes costs 2n bytes until it persists, and
each pending entry about 300 B of its own. A file's buffer in each tree grows geometrically (by doubling on libc++ and libstdc++), so a file grown by appends
holds up to twice its size, three times while it is copied into a larger buffer, and at that moment up to four times
when all of it is still pending. The
durable tree holds at most the volatile tree's bytes plus the writeback's bound (64 MiB at the default capacity):
past it the whole log persists, a pass over the log. A directory's removal (which waits for the pending entries
naming in it) and its sync find those entries by an index of the pending names by directory, a 48-byte node per
directory an entry names in: a removal costs the directory's own entries, not the log; a sync of a directory, as one
of a file, then persists what it found in a pass over the whole log. A power loss copies the durable tree. io's real files pay nothing per read or write: a file of the disk is an
`io::file` whose descriptor is closed from the start, and only the closed branch of each operation looks at it; a
path-level call (open, stat, mkdir...) makes one load of a flag while no simulated disk exists at all.

## Member types

| Type | Definition |
|---|---|
| [options](../simulated_disk-options.md) | the seed, the capacity, the sector, the latency, the fault rates, the crash model |
| [statistics](../simulated_disk-statistics.md) | the counts of what happened on the disk |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](simulated_disk.md) | a disk with `/` and `/tmp`, not yet installed |
| `(destructor)` | uninstalls the disk when it is installed |

#### Installation

| Function | Description |
|---|---|
| [install](install.md) | makes the disk where io's files and paths go |
| [uninstall](uninstall.md) | gives them back to the system |
| [installed](installed.md) | checks whether this disk is installed |
| [run](run.md) | a task run on the disk, installed or not |

#### Setup and inspection

| Function | Description |
|---|---|
| [add_file](add_file.md) | a file put on the disk by the test, durable |
| [import](import.md) | a real directory's tree copied in, durable |
| [durable](durable.md) | what a power loss now keeps of a file at least |
| [crash](crash.md) | a process crash or a power loss |
| [get_statistics](get_statistics.md) | the counts of what happened |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk;
    disk.install();
    io::write_file("/journal", string("synced"));
    auto f = io::open("/journal", io::open_flags::write | io::open_flags::append);
    f->sync();
    io::open("/")->sync();   // the name durable too
    f->write(string("+pending"));
    disk.crash(io::crash_kind::power);
    string after = *io::read_text("/journal");
    println("{}", after == "synced" || after == "synced+pending");
}
```

Output:

```text
true
```

## See also

- [simulated_disk::options](../simulated_disk-options.md), [crash_kind](../crash_kind.md)
- [file::sync](../file/sync.md)
- [sgcl::sim](../../sim/README.md): a disk per machine of a deterministic run
