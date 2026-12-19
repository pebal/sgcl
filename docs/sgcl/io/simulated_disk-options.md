[sgcl](../README.md) › [io](README.md) › [simulated_disk](simulated_disk/README.md) › options

# sgcl::io::simulated_disk::options

```cpp
#include <sgcl/io/simulated_disk.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class simulated_disk {
    public:
        struct options {
            uint64_t seed = 1;
            uint64_t capacity = uint64_t(1) << 30;
            size_t sector = 512;
            duration latency = duration::zero();
            duration jitter = duration::zero();
            double slow = 0.0;
            duration slow_latency = 50 * millisecond;
            double read_error = 0.0;
            double write_error = 0.0;
            double sync_error = 0.0;
            double corruption = 0.0;
            double torn = 0.5;
            bool reorder = true;
            bool any_namespace_order = true;
        };
    };
}
```

`sgcl::io::simulated_disk::options` is what a [simulated disk](simulated_disk/README.md) is made with: the seed of its
draws, its size, its sector, its device time, the rates of its faults and the model of what a power loss keeps. A
plain struct, its fields set by name. The rates are shares in 0 to 1, each operation drawn on its own (keyed by the
open file and its count of operations, so one file's faults do not move another's).

## Member objects

| Member | Description |
|---|---|
| `seed` | the seed of every draw; 1 by default |
| `capacity` | the bytes the disk holds: a write past it is short, the next one `ENOSPC`; 1 GiB by default |
| `sector` | the unit a write is atomic in: a power loss keeps a longer write in whole sectors; 512 by default |
| `latency` | an operation's base time, charged under a simulation's run (the tasks a blocking job wakes run that much later); none by default |
| `jitter` | up to this added to each, uniformly; none by default |
| `slow` | the share of operations taking `slow_latency` instead; 0 by default |
| `slow_latency` | 50 ms by default |
| `read_error` | the share of reads failing with `EIO`; 0 by default |
| `write_error` | the share of writes failing with `EIO`; 0 by default |
| `sync_error` | the share of syncs failing with `EIO`, the file's pending writes lost for good; 0 by default |
| `corruption` | the share of sectors read with one bit flipped, in what the read gives (a latent sector error); 0 by default |
| `torn` | at a power loss, the share of multi-sector writes kept in part; 0.5 by default |
| `reorder` | the writes between two barriers persist in any subset (`false`: a prefix); on by default |
| `any_namespace_order` | a directory's creates, renames and removes persist in any subset closed under their dependencies (`false`: a prefix, as a journaled file system keeps them); on by default. The dependencies: the entries of one name in the order the program made them, a file's first name before its other names and its metadata, a directory's creation before what is made in it and its removal after everything done in it |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::simulated_disk disk({.capacity = 100});
    disk.install();
    auto r = io::write_file("/big", string(std::string(150, 'x')));
    println("{}", r ? "written" : r.error().message());
}
```

Output:

```text
write /big: No space left on device
```

## See also

- [simulated_disk](simulated_disk/README.md)
