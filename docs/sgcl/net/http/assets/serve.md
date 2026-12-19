[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::serve

```cpp
handler serve() const;
```

Returns the handler of the prefix, for a route such as `GET /assets/{path...}`. It answers GET and HEAD (any other
method 405 with `Allow`) of a URL under the prefix:

- a fingerprinted URL with `Cache-Control: public, max-age=31536000, immutable`, a logical one (`/assets/app.js`) with
  `no-cache`, unless a middleware set its own;
- the variant the request's `Accept-Encoding` weighs heaviest (its q-values; br, zstd, gzip at equal ones) with
  `Content-Encoding`, and `Vary: Accept-Encoding` on a file that has variants;
- a strong ETag, the file's whole SHA-256 in hex (`"<64 hex>"`, a variant's with `-br`, `-zstd` or `-gzip` inside the
  quotes), the conditional requests and the ranges, as [serve_content](../serve_content.md) answers them;
- any other name 404.

## How it works

The path is found by binary search in a sorted vector of the files' paths (keys a client chooses: no hash table), and
the body is copied from the file's bytes in memory into the response.

## Parameters

None.

## Return value

The handler; it holds the files.

## Complexity

Logarithmic in the files, plus the copy of the body.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", string(500, ';')).value();
    auto files = net::http::assets::load(tree).value();
    net::http::server srv;
    srv.route("GET /assets/{path...}", files.serve());
    for (string target : {files.url("app.js"), string("/assets/app.js")}) {
        auto req = net::http::test_request("GET", target);
        req.set_header("Accept-Encoding", "gzip, br");
        net::http::response_recorder rec;
        rec.serve(srv, req);
        println("{} {} | {} | {}", rec.status(), rec.header("Content-Encoding"),
                rec.header("Cache-Control"), rec.header("Vary"));
    }
}
```

Output:

```text
200 br | public, max-age=31536000, immutable | Accept-Encoding
200 br | no-cache | Accept-Encoding
```

## See also

- [url](url.md)
- [assets](README.md)
