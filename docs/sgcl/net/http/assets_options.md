[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::assets_options

```cpp
#include <sgcl/net/http/assets.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct assets_options {
        string prefix = "/assets/";
        string pattern = "**/*";
        bool compress = true;
        int brotli_level = 11;
        int zstd_level = 19;
        uint64_t max_bytes = uint64_t(256) << 20;
        size_t max_files = 10000;
        bool module_graph = true;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::assets_options` is which files an [assets](assets/README.md) takes, under which URLs, and what it
makes of them: a plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `prefix` | the path the URLs begin with, with its slashes: `/` ... `/`, no `?`, `#`, `\` or space, not `//`; another is `std::errc::invalid_argument`. `/assets/` by default |
| `pattern` | the files of the tree taken, a [glob_pattern](../../io/glob_pattern/README.md) matched with each file's name in the tree; `**/*`, every file, by default |
| `compress` | `.br`, `.zst` and `.gz` variants made once of each file of a text type (text, JavaScript, JSON, SVG, XML, WebAssembly, a manifest, `+json`, `+xml`) of at least 32 bytes, each kept when it is smaller than the file; `true` by default |
| `brotli_level` | the level of the brotli variants, 0 to 11; 11 by default: they are made once, so the costly level pays |
| `zstd_level` | the level of the zstd variants, 1 to 22; 19 by default. Past 19 the window is held to 8 MB (RFC 9659 §3), what a browser decodes |
| `max_bytes` | the bytes of the files taken in all, held in memory with their variants; 256 MiB by default. Past it: `std::errc::invalid_argument`, before the file past it is read |
| `max_files` | the files taken at most; 10 000 by default. Past it: `std::errc::invalid_argument` |
| `module_graph` | the JavaScript modules' static imports read, for [preload](assets/preload.md) and its tags and fields; `true` by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "console.log('app');\n").value();
    tree.write_file("notes.txt", "not an asset\n").value();
    net::http::assets_options o{.prefix = "/static/", .pattern = "*.js", .compress = false};
    auto files = net::http::assets::load(tree, o).value();
    println("{} {}", files.size(), files.url("app.js"));
    println("{}", net::http::assets::load(tree, {.prefix = "static"}).error().message());
}
```

Output:

```text
1 /static/app.23f4382db037.js
assets a prefix is "/" ... "/": Invalid argument
```

## See also

- [assets](assets/README.md)
- [sgcl::net::http](README.md)
