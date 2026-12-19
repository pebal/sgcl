[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::crash

```cpp
void crash(crash_kind k = crash_kind::power);
```

Crashes the disk as the [kind](../crash_kind.md) says. A process crash keeps every completed write (the
page cache is the kernel's) and closes the open files. A power loss keeps what was durable and a draw of the pending
changes: in each barrier epoch any subset closed under their dependencies (a prefix when the options say so), a write
of several sectors in whole sectors only; an epoch not kept whole ends what persists. Either way a file opened before
fails with `EIO` from then on and every lock is gone.

## Parameters

| Parameter | Description |
|---|---|
| `k` | `process` or `power` |

## Return value

None.

## Complexity

A process crash linear in the files; a power loss linear in the pending changes and the durable tree.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    int kept = 0;
    for (int i : range(100)) {
        io::simulated_disk disk({.seed = uint64_t(i + 1)});
        disk.install();
        io::write_file("/unsynced", "x");
        disk.crash(io::crash_kind::power);
        kept += io::exists("/unsynced");
    }
    println("kept in some losses, lost in others: {}", kept > 0 && kept < 100);
}
```

Output:

```text
kept in some losses, lost in others: true
```

## See also

- [sgcl::io::simulated_disk](README.md)
