[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::build

```cpp
static expected<void, io::error> build(const io::fs& tree, const io::fs& out, const assets_options& o = {});
```

Makes the assets of a tree ahead of time, a build step or a subcommand of the program: [load](load.md)s them, then
writes into `out` each fingerprinted file, its `.br`, `.zst` and `.gz` variants, and `manifest.json`, which
[from_manifest](from_manifest.md) reads at the program's start without hashing or compressing anything. The manifest is
pretty JSON of version 1: each file's name, fingerprinted name, digest, integrity, size, variants and static imports.

## Parameters

| Parameter | Description |
|---|---|
| `tree` | the files |
| `out` | where they are written; its directories are made as needed |
| `o` | the options of the load |

## Return value

Nothing, or the [io::error](../../../io/error/README.md) of the load or of a write.

## Complexity

That of [load](load.md), plus the bytes written.

## Exceptions

`std::logic_error` when `tree` or `out` is an empty fs (default-constructed): an empty `tree` at the call, an empty
`out` at the first write, once the tree is loaded; nothing is written.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "export const answer = 42; // the answer to everything\n").value();
    io::fs out = io::memory_fs();
    net::http::assets::build(tree, out).value();
    auto listing = out.read_dir(".").value();
    for (auto& entry : listing) {
        println("{}", entry.name);
    }
}
```

Output:

```text
app.e77a76a768fb.js
app.e77a76a768fb.js.br
manifest.json
```

## See also

- [from_manifest](from_manifest.md)
- [assets](README.md)
