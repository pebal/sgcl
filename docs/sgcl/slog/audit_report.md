[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::audit_report

```cpp
#include <sgcl/slog/audit.h>   // not in <sgcl/slog.h>

namespace sgcl::slog {
    struct audit_report {
        uint64_t records = 0;
        uint64_t signed_through = 0;
        struct break_point;
        optional<break_point> broken;
        bool tail_unsigned = false;
        bool tail_cut = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [verify_audit](verify_audit.md) found in the files of an [audit_file](audit_file/README.md): how many lines are
whole, how far the signatures cover them, where the chain broke if it did, and whether records stand after the last
checkpoint. A chain whole to the end has `broken` empty; it is trusted up to `signed_through`, and what follows it may
have been cut without trace. A record cut in its middle at the very end, by a crash in a write, is told apart from a
change: `tail_cut`, not a break.

## Member objects

| Member | Description |
|---|---|
| `records` | the lines verified, checkpoints and continue lines included, up to the break if there is one |
| `signed_through` | the last sequence covered by a valid checkpoint; 0 for none |
| `broken` | where the chain broke ([break_point](audit_report-break_point.md)): a line changed, inserted or removed, a sequence out of order, a signature that does not verify, a file that does not continue the one before; `nullopt` when the chain is whole to the end |
| `tail_unsigned` | records after the last checkpoint: they may have been cut |
| `tail_cut` | the last file ends in a record cut short (no newline after it: a crash in a write, or a write the file refused and could not be cut back after); the record is not counted in `records` and is no break. In an earlier file such a record is a break: a rotated file ends whole. [audit_file::open](audit_file/open.md) refuses to continue such a file until it is cut back to its last newline |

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
    for (const char* event : {"a", "b", "c"}) {
        audit.write(string("{\"msg\":\"") + event + "\"}\n").value();
    }
    slog::audit_report report = slog::verify_audit("audit.log", public_key).value();
    println("{} {} {}", report.records, report.signed_through, report.tail_unsigned);
    audit.close().value();

    io::append_file("audit.log", "{\"msg\":\"d").value();  // a crash in a write
    report = slog::verify_audit("audit.log", public_key).value();
    println("{} {} {}", report.records, report.tail_cut, report.broken.has_value());
}
```

Output:

```text
4 3 true
5 true false
```

## See also

- [verify_audit](verify_audit.md)
- [audit_report::break_point](audit_report-break_point.md)
