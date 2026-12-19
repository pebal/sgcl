[sgcl](../README.md) › [slog](README.md) › [audit_report](audit_report.md)

# sgcl::slog::audit_report::break_point

```cpp
#include <sgcl/slog/audit.h>   // not in <sgcl/slog.h>

namespace sgcl::slog {
    struct audit_report {
        struct break_point {
            string file;
            uint64_t line = 0;
            uint64_t seq = 0;
            string reason;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

Where [verify_audit](verify_audit.md) found the chain of an [audit_file](audit_file/README.md) broken: the file, the
line in it, the sequence the line carries, and why, in words a person reads. The records before it are whole
([audit_report](audit_report.md)`::records`); nothing after it is looked at.

## Member objects

| Member | Description |
|---|---|
| `file` | the file of the line, as it was given |
| `line` | the line in its file, from 1; 0 for a fault of the whole file (an empty file) |
| `seq` | the `audit_seq` the line carries; 0 where it carries none that could be read |
| `reason` | why: `the hash of line 2 does not match audit_prev of line 3`, `the signature of line 4 does not verify`, `line 3 has the sequence 5, 3 expected`, `the chain starts in an earlier file (…), not given`, `line 2 is cut short` |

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
    audit.write(string("{\"msg\":\"pay 10\"}\n{\"msg\":\"done\"}\n")).value();
    audit.close().value();

    string text = io::read_text("audit.log").value();
    text = text.replace("pay 10", "pay 99");  // changed after it was written
    io::write_file("audit.log", text).value();

    auto report = slog::verify_audit("audit.log", public_key).value();
    println("{} {}", report.broken->line, report.broken->reason);
}
```

Output:

```text
2 the hash of line 1 does not match audit_prev of line 2
```

## See also

- [audit_report](audit_report.md), [verify_audit](verify_audit.md)
