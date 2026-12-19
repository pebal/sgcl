[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::rotating_file

```cpp
#include <sgcl/slog/rotating_file.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class rotating_file {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;

        friend bool operator==(const rotating_file& a, const rotating_file& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::rotating_file` is a log file that rotates itself: a writer of io for a logger's
[options](../options.md)`::out`, or for any `io::writer`. A write is one `write` to the file opened for appending,
from the calling thread, with no lock: the module's rule of one record, one write. A write that would take the file
past its [rotation](../rotation.md)'s size, or that comes after the next time of its cron, rotates it first: the file
is renamed to `name-YYYY-MM-DDTHH-MM-SS.mmm.ext` (the time in UTC, so that a clock set back in the autumn never sorts
a newer file before an older one; `-1`, `-2` after it for a name taken in the same millisecond), the path is opened
anew, the writes go on into it, and the old descriptor is closed. A write of another thread already under way on the
old descriptor ends in the renamed file, and one that reaches the closed descriptor is made again on the new file:
none is lost or split. The gzip of a rotated file and the removal of those past `keep` run on the blocking pool, one
job at a time, so the thread that logs pays a rename and an open; a file is gzipped only once the writes under way
on its descriptor have ended.

Go's `log/slog` writes to an `io.Writer` and leaves rotation to packages such as lumberjack, whose names this
follows (a timestamp in the name, never a cascade of renames); the times of a [cron](../../time/cron/README.md) in
place of an interval, so `@daily` rotates at midnight of its zone, across a change of the clock too.

## Rules

- A rotating_file is a handle: one word, a tracked word to the file's state, which copies share;
  [operator==](operator_cmp.md) says whether two are the same. It declares `io::family::closer` and
  `io::family::writer`, and a value made of it (`io::writer out = f;`, a logger's `out`) binds the state, not the
  handle, as an `io::writer` of an `io::file` does: the handle may go first.
- The file is rotated by the write that crosses, never in between: a file quiet past its time is rotated by its next
  write. A size is never passed but by the writes in flight while one thread rotates, by a single write longer
  than the size, and while rotations fail.
- A rotation that fails (a directory that cannot be written, no descriptor left for the open) costs no record: the
  write goes to the file it had, the failure is said once on stderr until a rotation succeeds, and the next write
  that crosses tries again. A line that cannot be written (stderr non-blocking and full where the reactor's thread
  cannot be made) is dropped, the record written all the same, and the next rotation that fails tries the line again. After a rename that went through and an open that did not, the writes go on into the
  renamed file and the next rotation only opens the path.
- The gzip and the removal past `keep` are a job of the blocking pool, started by the rotation. Where the pool has no
  thread and the system refuses one (a process at its limit of threads), the rotation and its write go on all the
  same: the refusal is said once on stderr until a start succeeds, and the next rotation (or a [reopen](reopen.md)
  after a rename whose open failed) starts the job, which takes every rotated file of the log there is. Until then the
  rotated files stay as they were renamed, plain, and more than `keep` of them stay. A rotation that asks for neither
  (`compress` off, `keep` 0) starts no job.
- The rotated files of the log are the names `name-<time>[-n].ext` and their `.gz`, nothing else: another log in the
  same directory (`app` beside `app.log`) keeps its own. A name that starts with a dot (`.app`) has no extension. A
  file gzipped is written beside its plain one under a temporary name, synced, renamed into place, and only then is
  the plain one removed; while both are there they count once toward `keep`.
- A [close](close.md) ends it: a write after it is `errc::closed`. A file never closed is closed by the collector, and
  a SIGHUP watch lets go of a file nobody holds.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](rotating_file.md) | a handle of the same file |
| [open](open.md) | opens a log file, or says why it cannot |
| `(destructor)` | lets go of the handle |

#### Writing

| Function | Description |
|---|---|
| [write, async_write](write.md) | appends bytes, rotating first when the size or the time says so; in a task, on the blocking pool |
| [rotate](rotate.md) | rotates now |
| [reopen](reopen.md) | opens the path again, after an outside tool moved the file |
| [close](close.md) | closes the file |

#### Observers

| Function | Description |
|---|---|
| [path](path.md) | the path of the current file |
| [size](size.md) | the bytes in the current file |

#### From io::mixin::writer

The rest of a writer by name ([mixin::writer](../../io/mixin/writer/README.md)), over a value of the file's state,
brought back beside the file's own `write` and `async_write`.

| Function | Description |
|---|---|
| [write, async_write](../../io/mixin/writer/write.md) | writes text or one byte |
| [copy_from, async_copy_from](../../io/mixin/writer/copy_from.md) | writes everything a reader gives, to its end |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same file |

## Complexity

A write is one system call; a rotation a rename and an open more.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::rotating_file out = slog::rotating_file::open("app.log", {.max_size = 200, .keep = 2});
    slog::logger log(slog::options{.out = out, .json = true});
    for (int i : range(20)) {
        log.info("tick", "i", i);
    }
    println("{} bytes in the current file", out.size() <= 200 ? "at most 200" : "too many");
}
```

Output:

```text
at most 200 bytes in the current file
```

## See also

- [rotation](../rotation.md): when and how
- [logger](../logger/README.md), [options](../options.md): what writes to it
- [io::file](../../io/file/README.md): a file without rotation
