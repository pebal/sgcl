[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::audit_file::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                              // (1)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const    // (2)
    noexcept;
```

Writes JSON lines into the chain: the bytes are split at their newlines (a buffered logger's batch is many lines), each
complete line gets `"audit_seq"` and `"audit_prev"` before its closing brace and is written, and a part line at the
end is held until its newline comes in a later write. A checkpoint follows a line when `checkpoint_every` records or
`checkpoint_after` have passed, and a rotation when the file's size says so. A logger with `json = true` writes
through it; a program may write its own JSON lines. The writes of text and of a byte, `copy_from` and their async forms
of [mixin::writer](../../io/mixin/writer/write.md), brought back beside these, end in (1) or (2): every record is
chained whatever form wrote it, and a line written a byte at a time chains as the same record written whole.

1. Writes on the calling thread, under the file's lock: `data` may be any memory (a stack array, a `std::vector`),
   no owner asked, and nothing of it is kept after the call; a part line at its end is copied into the file's own
   buffer.
2. The same for a task: the write runs on the blocking pool, since it takes the file's lock and may sign, sync or
   rotate. The job holds a handle of the file and the data, a slice that keeps its owner (a `string`, a `vector`)
   alive, so the caller's handles may go before the task is done. Its results are those of (1).

A write the file refuses or takes short (`ENOSPC`, `EFBIG`, `EIO`) returns that error, and the file is cut back to its
last whole line and the chain with it: the lines gathered since the file last took a write are not written, and the
next record is chained on what the file holds, so the chain stays whole. A cut that fails leaves the file failed:
every later write, [checkpoint](checkpoint.md) and [close](close.md) returns that error, and the part of a line left at
the file's end is what [verify_audit](../verify_audit.md) reports as `tail_cut`.

The part line held is one for the file, whoever writes it: two threads or tasks that each write lines in parts (a
byte at a time, a line in pieces) merge them into one record, chained and signed as one. Writers that share a file
write whole lines, as a [logger](../logger/README.md) does.

## Parameters

| Parameter | Description |
|---|---|
| `data` | bytes of one or more JSON lines, each a JSON object: (1) a span of any memory, (2) a slice |

## Return value

`data.size()`: all of the bytes are taken. Or the [io::error](../../io/error/README.md), its operation `audit`:
`io::errc::line_too_long` for a line over 1 MiB, `EINVAL` for a line that is no JSON object (neither written),
`io::errc::closed` after [close](close.md), the system's error of a write the file refused (the file cut back), or
the error a failed file keeps.

## Complexity

Linear in the bytes: one SHA-256 of each line and one `write` of it, under the file's lock; a checkpoint adds an
Ed25519 signature and a sync, a refused write one `ftruncate`. (2) adds a hand-over to the blocking pool and back.

## Exceptions

- (1) None.
- (2) `std::system_error` when the blocking pool has no thread and cannot start one: the task's `co_await` (or
  `wait()`) rethrows it, and nothing is written, as for [rotating_file](../rotating_file/write.md).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <sgcl/slog/audit.h>

using namespace sgcl;

int main() {
    auto audit = slog::audit_file::open("audit.log", crypto::ed25519::private_key::generate()).value();
    audit.write(string("{\"msg\":\"a\"}\n{\"msg\":")).value();  // a line and a part
    println("{}", audit.sequence());
    audit.write(string("\"b\"}\n")).value();
    println("{}", audit.sequence());
    audit.async_write("{\"msg\":\"c\"}\n").wait().value();  // on the blocking pool
    println("{}", audit.sequence());
    println("{}", audit.write(string("not json\n")).error().message());
    audit.close().value();
}
```

Output:

```text
1
2
3
audit audit.log: a line that is no JSON object: Invalid argument
```

## See also

- [mixin::writer::write](../../io/mixin/writer/write.md): text and one byte
- [checkpoint](checkpoint.md)
- [verify_audit](../verify_audit.md)
- [sgcl::slog::audit_file](README.md)
