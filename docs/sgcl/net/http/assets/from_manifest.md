[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::from_manifest

```cpp
static expected<assets, io::error> from_manifest(const io::fs& built, const assets_options& o = {});
```

Reads what [build](build.md) wrote: `manifest.json`, each fingerprinted file it names and their variants, with no
hashing and no compression, so a program starts as fast as it reads its files. The manifest is checked as input: its
version, valid names, a name only once, each file's size against the manifest's, and `max_files` and `max_bytes`
before each file is read.

## Parameters

| Parameter | Description |
|---|---|
| `built` | the tree build() wrote into, or a copy of it |
| `o` | the prefix and the bounds; the pattern, the compression and the module graph were build()'s |

## Return value

The assets, or the [io::error](../../../io/error/README.md): the tree's own, `std::errc::invalid_argument` for a
manifest that is not one of version 1, an entry without a valid name, file or digest, a name twice, a file whose size
is not the manifest's, past `max_files` or `max_bytes`, and for a prefix that is not `/` ... `/`.

## Complexity

Linear in the files' bytes, plus the names' sort.

## Exceptions

`std::logic_error` when `built` is an empty fs (default-constructed), at the call.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "import './util.js';\n").value();
    tree.write_file("util.js", "export {};\n").value();
    io::fs out = io::memory_fs();
    net::http::assets::build(tree, out).value();
    auto loaded = net::http::assets::load(tree).value();
    auto read = net::http::assets::from_manifest(out).value();
    println("{} {}", read.url("app.js") == loaded.url("app.js"), read.preload("app.js")[0]);
}
```

Output:

```text
true /assets/util.8e609bb71c20.js
```

## See also

- [build](build.md)
- [assets](README.md)
