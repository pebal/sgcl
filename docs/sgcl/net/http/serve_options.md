[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::serve_options

```cpp
#include <sgcl/net/http/serve.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct serve_options {
        etag_kind etag = etag_kind::weak;
        bool ranges = true;
        bool precompressed = true;
        bool immutable_fingerprints = true;
        string fallback;
        string cache_control;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::serve_options` is how files and content are answered by [serve](serve.md),
[file_server](file_server/README.md), [serve_file](serve_file.md) and [serve_content](serve_content.md): a plain
struct, its fields set by name (`{.etag = net::http::etag_kind::strong}`). The validators and the ranges themselves
are RFC 9110's whatever the options say; these choose what the server makes of its own. The first two are every
function's; the last four are a [file_server](file_server/README.md)'s and [serve](serve.md)'s, which serve names of a
directory or a tree.

## Member objects

| Member | Description |
|---|---|
| `etag` | the `ETag` made for a representation the handler gave none ([etag_kind](etag_kind.md)): `weak` by default, of a file's size and time, nothing read |
| `ranges` | whether `Range` is answered: 206 and `multipart/byteranges`, `Accept-Ranges: bytes`; `false` sends the whole body every time with `Accept-Ranges: none`. `true` by default |
| `precompressed` | a file's `name.br`, `name.zst` or `name.gz` beside it sent in its place to a client whose `Accept-Encoding` takes it (by its q-values; br, zstd, gzip at equal ones; `identity` named heavier wins), with `Content-Encoding` and an ETag of the variant's own; `Vary: Accept-Encoding` on every file. The ranges and the conditions are the variant's. `true` by default |
| `immutable_fingerprints` | a name with a content fingerprint, `stem.<8 to 64 of 0-9 and a-z, a digit among them>.ext` as [assets](assets/README.md) makes them, answered with `Cache-Control: public, max-age=31536000, immutable`; `true` by default |
| `fallback` | a file (`index.html`) a GET or a HEAD gets, 200, for a missing name without an extension from a client that takes `text/html`: the client-side routes of a single-page app; a missing name with an extension stays 404. Empty, the default: none |
| `cache_control` | the `Cache-Control` of every other file (`no-cache` for an app whose `index.html` must be asked again); empty, the default: none. A handler's own `Cache-Control` wins over these |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::serve_options o;
    o.ranges = false;
    auto req = net::http::test_request("GET", "/a.txt");
    req.set_header("Range", "bytes=0-1");
    net::http::response_recorder rec;
    net::http::serve_content(req, rec.writer(), "a.txt", string("abcdef"), o);
    println("{} {} {}", rec.status(), rec.header("Accept-Ranges"), rec.body());
}
```

Output:

```text
200 none abcdef
```

A single-page app from a tree, its fingerprinted assets cached for good:

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs app = io::memory_fs();
    app.write_file("index.html", "<div id=app></div>").value();
    app.write_file("app.3f9a1c0b7e21.js", "start()").value();
    net::http::server srv;
    srv.route("GET /{path...}",
              net::http::file_server(app, {.fallback = "index.html", .cache_control = "no-cache"}));
    for (const char* target : {"/orders/7", "/app.3f9a1c0b7e21.js", "/missing.css"}) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("GET", target));
        string cache = rec.header("Cache-Control");
        println("{} {} | {}", target, rec.status(), cache.empty() ? string("-") : cache);
    }
}
```

Output:

```text
/orders/7 200 | no-cache
/app.3f9a1c0b7e21.js 200 | public, max-age=31536000, immutable
/missing.css 404 | -
```

## See also

- [etag_kind](etag_kind.md): how the ETag is made
- [serve_file](serve_file.md): what a request gets
- [file_server](file_server/README.md): the variants, the caching, the fallback
- [sgcl::net::http](README.md)
