[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::assets

```cpp
#include <sgcl/net/http/assets.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class assets;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The static files of a web application served under content fingerprints, without a bundler: each file's URL carries
the first 12 hex characters of its SHA-256, `/assets/app.3f9a1c0b7e21.js`, so a browser caches it for good and a
change is a new URL. For ES modules an import map lets the browser resolve `app.js` and the modules' relative imports
to the fingerprinted URLs, so the JavaScript is served byte for byte as written. A module's static import graph, read by
a lexer of its import and export specifiers and never evaluated, gives `modulepreload` lists, `Link` fields for 103
Early Hints, and the Subresource Integrity (sha384) of each file. What Rails' Propshaft and importmap-rails do; Go's
standard library has none. Bundling, TypeScript and JSX stay with external tools such as esbuild, whose output this
serves.

## Rules

- **Made once, then immutable**: [load](load.md) reads a tree ([io::fs](../../../io/fs/README.md): the disk's, files
  embedded in the program, a tree in memory), [from_manifest](from_manifest.md) reads what [build](build.md) wrote
  ahead of time; neither changes afterwards. A handle of one word: copies share the files and are equal
  ([operator==](operator_cmp.md)), two loaded apart are not, two of no files are; it takes part in the atomics by its
  word ([atomic](../../../core/atomic-handle/README.md)).
- **A name** is a file's name in the tree, `lib/x.js`; its fingerprinted name puts the 12 characters before its last
  extension, `lib/x.3f9a1c0b7e21.js` (a name without one ends with them, `LICENSE.3f9a1c0b7e21`). A URL is the prefix and
  the name, percent-encoded as a browser's URL parser keeps a path (the C0 controls, space, `"`, `#`, `<`, `>`, `?`,
  `` ` ``, `{`, `}`, every byte past ASCII, and `%` itself).
- **The import map** maps each module, JSON, CSS and WebAssembly file by its logical URL (`/assets/lib/x.js`) and by
  its name (`lib/x.js`) to its fingerprinted URL, and carries the integrity of each fingerprinted URL, which the
  browser checks the static imports with too. It has no scopes: one version of each file.
- **A name the files have not** is `std::out_of_range` from [url](url.md), [integrity](integrity.md),
  [preload](preload.md) and their kin, and from a render through the template functions.
- **Served** by [serve](serve.md): a fingerprinted URL immutable for a year, a logical one `no-cache`, the variants by
  `Accept-Encoding`, a strong ETag, conditional requests and ranges.

## How it works

[load](load.md) walks the tree with a stack of its own, checks each file's size against `max_bytes` before it reads
it, and stops past `max_files` (and past 16 entries looked at per file of `max_files`, so a tree of empty directories
ends too). Each file is read once and hashed twice, SHA-256 for its name and SHA-384 for its integrity; a file of a
text type of at least 32 bytes is compressed once at each of the three codings, at the options' levels, and a variant
is kept when it is smaller. Brotli 11 compresses about 1 MB a second, so a large tree is made ahead of time by
[build](build.md) and read by [from_manifest](from_manifest.md), which hashes and compresses nothing. The compressors'
contexts are made for each file it compresses: about 770 KB allocated a file while it is compressed.

The JavaScript modules (`.js`, `.mjs`) are read by a lexer of ECMAScript's tokens deep enough to skip what can hold
the word `import` without being one — strings, comments, template literals with their `${}` nested (an explicit
stack), regular expressions (a `/` after a token that ends an expression is a division) — and to read `import "x"`,
`import … from "x"`, `export * from "x"`, `export {…} from "x"` and `import("x")`, the last a dynamic import never
preloaded. A specifier written with an escape is left out. The lexer is linear in the text and bounded: 16 MiB a file,
10 000 specifiers, nesting 256 deep (past any, it stops and keeps what it found). A specifier is resolved as the
browser resolves it against the import map: a URL-like one (`/`, `./`, `../`) against the module's URL, its dot
segments (`%2e` too) taken off, `..` stopping at the root; one with a query, a fragment, `//` or a scheme is no file of
these; a bare one only by a name's key, exactly. A misread costs a preload hint at most: the import map covers every
file.

The files are held in memory: their bytes, their variants, and about 2 KB of names a file. A URL, an integrity or a
served path is found by binary search in sorted vectors (`url()` takes about 54 ns among 1000 files); a response copies
its body from memory.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](assets.md) | none: every name unknown |
| [load](load.md) | the files of a tree, fingerprinted and compressed |
| [from_manifest](from_manifest.md) | the files that build() wrote |
| [build](build.md) | the fingerprinted files, their variants and manifest.json written ahead of time |

#### Lookup

| Function | Description |
|---|---|
| [url](url.md) | the fingerprinted URL of a name |
| [integrity](integrity.md) | the Subresource Integrity of a name |
| [import_map](import_map.md) | the import map as JSON |
| [preload](preload.md) | the URLs of a module's static imports, transitively |
| [preload_links](preload_links.md) | those as `modulepreload` tags |
| [early_hints](early_hints.md) | those as `Link` fields of a 103 Early Hints |
| [size](size.md) | the files held |

#### Serving

| Function | Description |
|---|---|
| [serve](serve.md) | the handler of the prefix |
| [add_functions](add_functions.md) | the template functions `asset`, `integrity`, `preload`, `importmap` |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same files |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir_all("lib").value();
    tree.write_file("app.js", "import { greet } from './lib/greet.js';\ngreet();\n").value();
    tree.write_file("lib/greet.js", "export function greet() { console.log('hi'); }\n").value();
    auto files = net::http::assets::load(tree).value();

    txt::stencil_functions f;
    files.add_functions(f);
    txt::html_stencil page(R"(<script type="module" src="{{ "app.js" | asset }}"></script>)", f);
    net::http::server srv;
    srv.route("GET /assets/{path...}", files.serve());
    srv.route("GET /", [page](net::http::request, net::http::response_writer w) {
        w.html(page, {});
    });

    net::http::response_recorder home;
    home.serve(srv, net::http::test_request("GET", "/"));
    println("{}", home.body());
    net::http::response_recorder js;
    js.serve(srv, net::http::test_request("GET", files.url("app.js")));
    println("{} {}", js.status(), js.header("Cache-Control"));
}
```

Output:

```text
<script type="module" src="/assets/app.051472f05284.js"></script>
200 public, max-age=31536000, immutable
```

## See also

- [assets_options](../assets_options.md)
- [file_server](../file_server/README.md): a tree's files as they are, with the same immutable caching of fingerprinted names
- [sgcl::net::http](../README.md)
