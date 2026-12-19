[sgcl](../README.md) › [io](README.md)

# sgcl::io::memory_fs_options

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct memory_fs_options {
        uint64_t max_bytes = 0;
        uint64_t max_file = 0;
        uint64_t max_nodes = 0;
    };
}
```

The limits of a tree of [memory_fs](memory_fs.md), so that a request of a few bytes — a write at a far offset, a size
set, a file or a link made after another, from a peer of a server that serves the tree by SFTP or WebDAV — cannot make
the tree hold more than they allow. Past a limit a growth is `ENOSPC` (`EFBIG` for one file past `max_file`) and
nothing is changed: never a managed allocation the heap refuses, which would end the process. A plain struct, filled by
designated initializers in the order of its fields: `io::memory_fs({.max_bytes = 64 << 20})`.

Zero is the default, taken when the tree is made from the managed heap's limit *H*
([collector::get_memory_limit](../core/collector/README.md#the-memory-limit); the machine's memory where none is set):
`max_bytes` and `max_file` *H*/4, `max_nodes` *H*/4096. With names of at most 255 bytes (longer ones are refused by every
call, see [fs](fs/README.md)), an entry costs at most about 550 bytes of the managed heap, so the defaults keep the tree
under about two thirds of *H*: the files' bytes, up to twice them while a file grows (its buffer doubles), and the
entries about *H*/7. What a reader of [fs::open](fs/open.md) still holds of a file written since is the reader's own.

## Member objects

| Member | Description |
|---|---|
| `max_bytes` | the bytes of all the files and the targets of all the links together, as [fs::space](fs/space.md) reports them used; a link's target is given back with the link, a file's bytes with its last name (or at the close of the last handle open on it). 0: *H*/4 |
| `max_file` | the bytes of one file. 0: *H*/4 |
| `max_nodes` | the entries: files, directories, links and hard links' second names, each its node and its name. 0: *H*/4096 |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs({.max_bytes = 10, .max_file = 8, .max_nodes = 3});
    println("{}", bool(tree.write_file("a", "12345678")));
    println("{}", tree.write_file("b", "123456789").error().message());
    println("{}", tree.write_file("b", "123").error().message());
    tree.write_file("b", "12").value();
    println("{}", tree.mkdir("d").error().message());
    io::disk_space space = tree.space(".").value();
    println("{} {}", space.total, space.used);
}
```

Output:

```text
true
write_file b: File too large
write_file b: No space left on device
mkdir d: No space left on device
10 10
```

## See also

- [memory_fs](memory_fs.md)
- [fs::space](fs/space.md): what is used of them
