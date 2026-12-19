[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::verify_audit

```cpp
#include <sgcl/slog/audit.h>   // not in <sgcl/slog.h>

namespace sgcl::slog {
    expected<audit_report, io::error> verify_audit(const vector<string>& files,                // (1)
                                                   const crypto::ed25519::public_key& key);
    expected<audit_report, io::error> verify_audit(const string& file,                         // (2)
                                                   const crypto::ed25519::public_key& key);
}
```

Checks the chain of an [audit_file](audit_file/README.md): every line's `audit_prev` against the hash of the line
before, every `audit_seq` against the count, every checkpoint's signature against the public key, and across files
every `audit continue` line against the file before it. A change, an insertion or a removal of any line up to the last
valid checkpoint is a break, reported with its place ([audit_report](audit_report.md)); lines after that checkpoint
may have been cut without trace (`tail_unsigned`). A last record without its newline at the end of the last file, what
a crash in a write leaves, is `tail_cut`, not a break and not counted; in an earlier file it is a break, since a
rotated file ends whole.

1. The files of a rotated log in order, the oldest first: each one's first line must continue the one before.
2. One file.

What the files alone cannot show is the newest whole files removed: a rotated file ends in a checkpoint, so the files
left verify whole and `tail_unsigned` is false. A program that must see that keeps the last sequence elsewhere
([audit_file::sequence](audit_file/sequence.md), sent to another host or log at each checkpoint) and compares
`signed_through` and `records` with it. The oldest files of a set must be there: a chain whose first file continues
one not given is reported as starting in an earlier file.

## How it works

The files are read a block at a time and the lines taken one at a time: each line is hashed whole, and its three
fields are read by a scan from its end (they are the last fields of an audit line), with no JSON tree made. Memory is
one line (at most 1 MiB) and a hash, whatever the files' length; the work is one SHA-256 of each line and one Ed25519
verification of each checkpoint: about 0.32 µs a line of the JSON logger, as Go's written by hand.

## Parameters

| Parameter | Description |
|---|---|
| `files` | the files of the log, the oldest first |
| `file` | the one file |
| `key` | the public half of the key the file was signed with |

## Return value

The report — a broken chain is a report, not an error — or the [io::error](../io/error/README.md) of a file that cannot
be read.

## Complexity

Linear in the bytes of the files.

## Exceptions

None.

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
    auto audit = slog::audit_file::open("audit.log", std::move(key)).value();
    slog::logger log(slog::options{.out = audit, .json = true});
    log.info("login", "user", "ann");
    log.info("logout", "user", "ann");
    audit.close().value();

    auto report = slog::verify_audit("audit.log", public_key).value();
    println("{} {} {}", report.records, report.signed_through, report.broken.has_value());

    string text = io::read_text("audit.log").value();
    io::write_file("audit.log", text.substr(text.find('\n') + 1)).value();  // the first line removed
    report = slog::verify_audit("audit.log", public_key).value();
    println("{}", report.broken->reason);
}
```

Output:

```text
3 3 false
line 1 has the sequence 2, 1 expected
```

## See also

- [audit_file](audit_file/README.md), [audit_report](audit_report.md)
