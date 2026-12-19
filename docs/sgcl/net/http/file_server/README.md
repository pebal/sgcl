[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::file_server

```cpp
#include <sgcl/net/http/serve.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class file_server;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The files of a directory or a tree as a handler of a [server](../server/README.md), Go's `http.FileServer` (with
`http.StripPrefix` in the route's wildcard): the handler [serve](../serve.md) runs, for a server of the program's that
does more than serve files, or that stops. On a route with a `{path...}` wildcard the wildcard's value is the name
under the directory (`GET /static/{path...}` serves `/static/a.css` as `a.css`); on a route without one, the URL's
path is.

A directory of the disk is read by its paths, each name through [io::path::under](../../../io/path/under.md), so
that none reaches a file outside it; a tree ([io::fs](../../../io/fs/README.md)) — a [dir_fs](../../../io/dir_fs.md),
files embedded in the program, a tree in memory — by its own names. A directory is its `index.html`, the URL of a
directory without its slash redirected to the one with it; a file is answered as [serve_file](../serve_file.md)
answers it: the validators, the conditional requests, the ranges. Beyond Go's: the precompressed variants a build
step left beside the files (`app.js.br`, `app.js.zst`, `app.js.gz`), a year of caching for fingerprinted names, and
the fallback of a single-page app, its client-side routes answered with its `index.html`
([serve_options](../serve_options.md)).

## Rules

- A handle of one word: copies share the directory or the tree, the options and what is known of the files'
  variants.
- The handler never waits: it is a plain function of the server, its reads and `stat`s done on the worker.
- A name of a tree is the tree's: one that is no valid name (`a//b`, `./a`) is 404, and `name/` is a directory's
  or nothing.
- An empty tree (a default-constructed [io::fs](../../../io/fs/README.md)) is refused at the
  [constructor](file_server.md) with `std::invalid_argument`, before it is kept.
- `Vary: Accept-Encoding` is on every file while `precompressed` is on, so a cache keeps the forms apart.

## How it works

A file of the disk's directory is opened and `fstat`ed, as before the variants. What is known of a file's variants is
kept in a table of up to 4096 names, each looked at again after a second: a hit opens the variant alone (two system
calls, as the file itself costs); a miss opens the file and then `stat`s its variants, at most three calls, only for a
file that is there, so a request for a missing name costs no `stat` of variants. A variant's ETag is the identity's
with its coding inside the quotes (`"…-br"`), and the ranges and the conditions are the variant's.

A file of a [dir_fs](../../../io/dir_fs.md) is sent by its descriptor (`sendfile`); a file of any other tree is read
into the response's blocks by `read_at`, never whole into a buffer of its own (4 KiB files of a memory_fs: 73 000
requests a second). A strong ETag of a file not on the disk reads the file whole each request. A GET of 4 KiB files
with a browser's `Accept-Encoding` serves 47 000-50 000 requests a second, Go's `http.FileServer` 39 000-45 000;
1 MiB files go as fast as Go's.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](file_server.md) | the directory or the tree, and the options |
| [operator()](operator_call.md) | the handler: a request answered with a file of the directory or the tree |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::mkdir_all("public/css");
    io::write_file("public/css/site.css", "body { margin: 0 }\n");
    net::http::server srv;
    srv.route("GET /static/{path...}", net::http::file_server("public"));
    srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("home\n"); });
    auto served = srv.serve(":8080");
    println("{}", served.error().message());
}
```

A request to it:

```text
$ curl http://localhost:8080/static/css/site.css
body { margin: 0 }
$ curl http://localhost:8080/
home
```

A precompressed variant beside its file:

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs site = io::memory_fs();
    string js(2000, ';');
    site.write_file("app.js", js).value();
    site.write_file("app.js.gz", compress::gzip::compress(js)).value();
    net::http::file_server files(site);
    for (const char* accept : {"gzip, br", "identity"}) {
        auto req = net::http::test_request("GET", "/app.js");
        req.set_header("Accept-Encoding", accept);
        net::http::response_recorder rec;
        files(req, rec.writer());
        string coding = rec.header("Content-Encoding");
        if (coding.empty()) {
            coding = "identity";
        }
        println("{:<9} {} {} | {}", accept, rec.status(), coding, rec.header("Vary"));
    }
}
```

Output:

```text
gzip, br  200 gzip | Accept-Encoding
identity  200 identity | Accept-Encoding
```

## See also

- [serve](../serve.md): the same in one call, with no server of the program's
- [serve_file](../serve_file.md): one file
- [serve_options](../serve_options.md): the ETag, the ranges, the variants, the caching, the fallback
- [assets](../assets/README.md): fingerprinted files in memory, with their import map
- [sgcl::net::http](../README.md)
