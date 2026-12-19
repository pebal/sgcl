[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::audit_options

```cpp
#include <sgcl/slog/audit.h>   // not in <sgcl/slog.h>

namespace sgcl::slog {
    struct audit_options {
        uint64_t checkpoint_every = 1000;
        duration checkpoint_after = minute;
        slog::rotation rotation = {.max_size = uint64_t(100) << 20, .keep = 0};
        bool sync = true;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

How an [audit_file](audit_file/README.md) is written: how often a signed checkpoint covers the lines before it, when
the file rotates, and whether a checkpoint is synced to the medium. A plain struct, filled by designated initializers in
the order of its fields: `slog::audit_file::open(path, key, {.checkpoint_every = 100})`. A record after the last
checkpoint is chained but not yet signed: lines cut off the end of the file after it leave no trace
([audit_report](audit_report.md)`::tail_unsigned`), so the checkpoints' spacing is the loss a program accepts.

## Member objects

| Member | Description |
|---|---|
| `checkpoint_every` | the records between signed checkpoints, 1000 by default; 0: by time only |
| `checkpoint_after` | a checkpoint at the first record after this long since the last, a minute by default; 0: by count only |
| `rotation` | when the file rotates ([rotation](rotation.md)): by size, 100 MiB by default; `keep` 0, the default, never removes a rotated audit file |
| `sync` | each checkpoint and the close synced to the medium (`full_sync`); `true` by default |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <sgcl/slog/audit.h>

using namespace sgcl;

int main() {
    auto audit = slog::audit_file::open("audit.log", crypto::ed25519::private_key::generate(),
                                        {.checkpoint_every = 2, .sync = false}).value();
    for (const char* event : {"a", "b", "c", "d"}) {
        audit.write(string("{\"msg\":\"") + event + "\"}\n").value();
    }
    println("{}", audit.sequence());  // four records, two checkpoints
    audit.close().value();
}
```

Output:

```text
6
```

## See also

- [audit_file](audit_file/README.md)
- [rotation](rotation.md)
