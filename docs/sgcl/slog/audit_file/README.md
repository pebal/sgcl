[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::audit_file

```cpp
#include <sgcl/slog/audit.h>   // not in <sgcl/slog.h>: it names crypto's keys

namespace sgcl::slog {
    class audit_file {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;

        friend bool operator==(const audit_file& a, const audit_file& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::audit_file` is a tamper-evident log: a writer of io for a JSON logger's [options](../options.md)`::out`, on
a thread or in a task, whose lines are chained by hashes and signed at checkpoints, so that a line changed, inserted or
removed after it was written shows when the files are checked by [verify_audit](../verify_audit.md). Each line gets two
fields before its closing brace: `audit_seq`, its number (1, 2, …), and `audit_prev`, the SHA-256 of the previous line's
bytes in base64url (of the empty text for the first line). Every `checkpoint_every` records, or at the first record
after `checkpoint_after`, a line `audit checkpoint` carries `audit_sig`, an Ed25519 signature over `"sgcl-audit-v1\n" +
seq + "\n" + audit_prev` by the program's key: whoever changes the lines up to it must forge the signature. The header
is not part of `sgcl/slog.h`, since it names the keys of [crypto](../../crypto/README.md), a module above slog; its code
is in the one library. Go has no counterpart; the scheme is that of a hash chain with signed checkpoints, as audit logs
of syslog (RFC 5848) and of databases keep.

## Rules

- A handle of one word: copies are the same file. It is made by [open](open.md) only. It declares
  `io::family::closer` and `io::family::writer`, and a value made of it (`io::writer out = f;`, a logger's `out`)
  binds the state, not the handle, as an `io::writer` of an `io::file` does: the handle may go first.
- Complete lines only: a write is split at its newlines; a part line is held until its newline comes; a line over
  1 MiB is refused ([write](write.md)). Every write form of io's writer (text, a byte, `copy_from`, their async forms)
  ends there, so every record is chained whatever wrote it.
- The part line held is one for the file: writers that share it write whole lines, as a [logger](../logger/README.md)
  does; two that write lines in pieces merge them into one record, chained and signed as one.
- A write the file refuses or takes short (no room, a file-size limit, an error of the medium) is its error, and the
  file is cut back to its last whole line, the chain with it: the next record is chained on what the file holds. A cut
  that fails leaves the file failed: every later write, checkpoint and close gives that error.
- The lines are chained in one order: the writes are serialised by the file's lock. An audit log is a log of few
  records a second (logins, grants, changes of configuration), not of every request.
- The private key is held in plain memory, never managed, and let go of, its bytes zeroed, as soon as the file has
  no more use for it: at [close](close.md), after the last checkpoint whatever that gave, and when [open](open.md) is
  refused, which closes the file it opened too. A file dropped without `close()` keeps its key, its descriptor and
  its part line until the collector takes its state.
- A [close](close.md) signs a last checkpoint and ends it: a write or a checkpoint after it is `errc::closed`, refused
  before the key is reached.

## How it works

A line written is hashed (one SHA-256 of its bytes) after its two fields are put in, and written by one `write`; the
hash is the next line's `audit_prev`. A checkpoint is a line of its own, chained as the others, its signature one
Ed25519 signature, synced to the medium with the file (`full_sync`) when `sync`. A rotation by size (the
[rotation](../rotation.md) of [audit_options](../audit_options.md), 100 MiB by default) signs a checkpoint into the old
file, renames it to `path.<its last sequence, 20 digits>`, and starts the new file with an `audit continue` line that
names the old file (`audit_file`) and carries its last hash, so the chain runs across files; rotated audit files are
never removed (`keep` 0). A rename that fails is the write's error, and the file goes on at its path, to rotate at a
later line; a new file that cannot be opened, or not begun with its `audit continue` line, leaves the file failed. An
existing file is continued: [open](open.md) reads its last line from its tail and takes the sequence and the hash on; a
last record cut short (a crash in a write) is `io::errc::unexpected_eof`, and a last line that is no audit line, or a
checkpoint whose signature the key does not verify, refuses to continue. A write runs on the calling thread under the
file's lock; [async_write](write.md) runs it on the blocking pool, the data held by its slice.

Costs: a SHA-256 of the line per record (about 1.9 µs a record with the JSON logger, Go's equivalent written by hand
2.5 µs), an Ed25519 signature and a sync per checkpoint, an `ftruncate` per write the file refused; memory: a part line
held and a write's lines gathered, never the file. Both are counted plain memory, which the collector's trigger counts
as it counts managed pages, so files let go of unclosed bring the collection that takes them; each gives its room
back past 64 KiB where a line ends and a write's lines are written, and both are given back whole at
[close](close.md) or when the file is left failed.

## Member functions

| Function | Description |
|---|---|
| [open](open.md) | opens or continues an audit file with a signing key |
| `(destructor)` | lets go of the handle; a file not closed keeps its key and its descriptor until the collector takes its state |

#### Writing

| Function | Description |
|---|---|
| [write, async_write](write.md) | writes complete JSON lines, chained; in a task, on the blocking pool |
| [checkpoint](checkpoint.md) | a signed checkpoint now |
| [close](close.md) | a last checkpoint, then closed and the key let go of |

#### Observers

| Function | Description |
|---|---|
| [path](path.md) | the path of the file |
| [sequence](sequence.md) | the sequence of the last line written |

#### From io::mixin::writer

The rest of a writer by name ([mixin::writer](../../io/mixin/writer/README.md)), over a value of the file's state,
brought back beside the file's own `write` and `async_write`: each ends in them, chained.

| Function | Description |
|---|---|
| [write, async_write](../../io/mixin/writer/write.md) | writes text or one byte |
| [copy_from, async_copy_from](../../io/mixin/writer/copy_from.md) | a reader to its end, written into the chain |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same file |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <sgcl/slog/audit.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    auto public_key = key.public_key();
    auto audit = slog::audit_file::open("audit.log", std::move(key), {.checkpoint_every = 2}).value();
    slog::logger log(slog::options{.out = audit, .json = true});
    log.info("login", "user", "ann");
    log.info("grant", "user", "ann", "role", "admin");
    log.info("logout", "user", "ann");
    audit.close().value();

    slog::audit_report report = slog::verify_audit("audit.log", public_key).value();
    println("{} {} {}", report.records, report.signed_through, report.broken.has_value());
}
```

Output:

```text
5 5 false
```

## See also

- [verify_audit](../verify_audit.md), [audit_report](../audit_report.md): the check
- [audit_options](../audit_options.md)
- [rotating_file](../rotating_file/README.md): a log that rotates, without the chain
- [crypto::ed25519](../../crypto/README.md): the keys
