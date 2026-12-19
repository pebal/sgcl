[sgcl](../../README.md) › [slog](../README.md) › [audit_file](README.md)

# sgcl::slog::audit_file::open

```cpp
static expected<audit_file, io::error> open(const string& path, crypto::ed25519::private_key key,
                                            const audit_options& o = {});
```

Opens an audit file for appending, or continues one: a file that is there has its last line read from its tail — the
sequence and the hash taken on from it — so a program restarted goes on with the chain. A last line that is no audit
line, or a checkpoint whose signature does not verify under the key's public half, refuses to continue: the program
decides what to do, and [verify_audit](../verify_audit.md) says where the file broke. A last record cut short (no
newline after it: a crash in a write) is not a break of the chain but refuses to continue too, with an error of its
own: the program cuts the file back to its last newline to go on, and verify_audit reports the record as `tail_cut`.
A rotated file's continuation is a new file at `path`, as the rotation left it. The key is checked first: a key moved
from throws before the file is touched. A refused open closes the file it opened and lets go of the key, its bytes
zeroed, before it returns: no descriptor and no copy of the key is left to the collector.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the audit file |
| `key` | the Ed25519 key the checkpoints are signed with, moved into plain memory of the file's state, which zeroes it at [close](close.md) or when the open is refused |
| `o` | the checkpoints, the rotation and the syncs ([audit_options](../audit_options.md)) |

## Return value

The file, or the [io::error](../../io/error/README.md), its operation `audit`, the reason in the error's path:
`io::errc::unexpected_eof` for a last record cut short (`audit.log: its last record is cut short (no newline after
it)`), `std::errc::illegal_byte_sequence` for a file that cannot be continued (`… its last checkpoint does not verify
under the key`); the system's error of the open.

## Complexity

Constant: the open, and a read of the file's last line (at most 1 MiB) for a file that is there.

## Exceptions

`logic_error` when `key` was moved from, thrown before the file is opened or made.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <sgcl/slog/audit.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    auto first = slog::audit_file::open("audit.log", key.clone()).value();
    first.write(string("{\"msg\":\"one\"}\n")).value();
    first.close().value();  // the line and a checkpoint

    auto again = slog::audit_file::open("audit.log", key.clone()).value();
    println("{}", again.sequence());  // the chain taken on
    again.close().value();

    auto stranger = crypto::ed25519::private_key::generate();
    println("{}", slog::audit_file::open("audit.log", std::move(stranger)).error().message());

    io::append_file("audit.log", "{\"msg\":\"cut").value();  // a crash in a write
    println("{}", slog::audit_file::open("audit.log", key.clone()).error().message());
}
```

Output:

```text
2
audit audit.log: its last checkpoint does not verify under the key: Illegal byte sequence
audit audit.log: its last record is cut short (no newline after it): unexpected end of stream
```

## See also

- [close](close.md)
- [verify_audit](../verify_audit.md)
- [sgcl::slog::audit_file](README.md)
