[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::load

```cpp
static expected<assets, io::error> load(const io::fs& tree, const assets_options& o = {});
```

Reads the files of a tree that match the options' pattern and makes them assets: each fingerprinted by its SHA-256,
its integrity the SHA-384, the files of text types compressed once (brotli, zstd, gzip at the options' levels), the
modules' static imports read. What a program does at its start for a small tree; a large one is made ahead of time by
[build](build.md), since brotli 11 compresses about 1 MB a second (a 200 MB tree takes minutes).

## How it works

The tree is walked with a stack of its own, each file's size checked against `max_bytes` before it is read, each file
read once; the section [How it works](README.md#how-it-works) of the class has the costs.

## Parameters

| Parameter | Description |
|---|---|
| `tree` | the files: [dir_fs](../../../io/dir_fs.md), [embedded_fs](../../../io/embedded_fs.md), [memory_fs](../../../io/memory_fs.md) or any other |
| `o` | the prefix, the pattern, the compression, the bounds, the module graph |

## Return value

The assets, or the [io::error](../../../io/error/README.md): the tree's own, `std::errc::invalid_argument` for a prefix
that is not `/` ... `/` or a pattern that does not parse, and past `max_files` or `max_bytes`.

## Complexity

Linear in the files' bytes, times the cost of the compressions.

## Exceptions

`std::logic_error` when `tree` is an empty fs (default-constructed), at the call.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("site.css", "body { margin: 0; font-family: system-ui; }\n").value();
    tree.write_file("logo.svg", "<svg/>").value();
    auto files = net::http::assets::load(tree).value();
    println("{} {} {}", files.size(), files.url("site.css"), files.url("logo.svg"));
    println("{}", net::http::assets::load(tree, {.max_files = 1}).error().message());
}
```

Output:

```text
2 /assets/site.d4bcb557db52.css /assets/logo.d4dc56669143.svg
assets more files than max_files: Invalid argument
```

## See also

- [from_manifest](from_manifest.md): what build() wrote, without hashing
- [assets](README.md)
