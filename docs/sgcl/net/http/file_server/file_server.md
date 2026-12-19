[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [file_server](README.md)

# sgcl::net::http::file_server::file_server

```cpp
explicit file_server(const string& directory, const serve_options& o = {}) noexcept;    // (1)
explicit file_server(const io::fs& tree, const serve_options& o = {});                  // (2)
```

Makes the handler of the files of a directory or a tree, answered by the options: the ETag made for each file, the
ranges, the precompressed variants, the caching of fingerprinted names and the others, the fallback of a single-page
app.

1. A directory of the disk, its files opened by their paths: a name goes through
   [io::path::under](../../../io/path/under.md), which keeps it inside the directory by its text, and a symbolic link
   inside the directory is followed, as Go's `http.Dir` follows it.
2. Any tree ([io::fs](../../../io/fs/README.md)): a [dir_fs](../../../io/dir_fs.md), whose files go by `sendfile`
   and whose links never lead out of it; the files embedded in the program ([embedded_fs](../../../io/embedded_fs.md));
   a tree in memory ([memory_fs](../../../io/memory_fs.md)); an overlay of them. A name that is no valid name of a tree
   (`a//b`, `./a`) is 404.

- (1–2) Nothing is opened here: a directory that is not there makes every request 404, as a file that is not there
  does. (2) refuses an empty tree before it keeps it.

## Parameters

| Parameter | Description |
|---|---|
| `directory` | the directory whose files are served |
| `tree` | the tree whose files are served |
| `o` | the ETag, the ranges, the variants, the caching, the fallback ([serve_options](../serve_options.md)) |

## Complexity

Constant.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` when `tree` is empty (a default-constructed `io::fs`):
  `sgcl::net::http::file_server: an empty fs`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::mkdir_all("files");
    io::write_file("files/a.txt", "the file a\n");
    net::http::file_server files("files", {.etag = net::http::etag_kind::strong});
    net::http::server srv;
    srv.route("GET /files/{path...}", files);
    auto served = srv.serve(":8080");
    println("{}", served.error().message());
}
```

A request to it:

```text
$ curl http://localhost:8080/files/a.txt
the file a
$ curl -s -o /dev/null -w '%{http_code}\n' http://localhost:8080/files/none.txt
404
```

A tree in memory:

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs site = io::memory_fs();
    site.mkdir_all("docs").value();
    site.write_file("docs/index.html", "<h1>docs</h1>").value();
    net::http::file_server files(site);
    for (const char* target : {"/docs/", "/docs", "/docs//index.html"}) {
        net::http::response_recorder rec;
        files(net::http::test_request("GET", target), rec.writer());
        string shown = rec.status() == 200   ? rec.body()
                       : rec.status() == 301 ? rec.header("Location")
                                             : string("-");
        println("{} {} {}", target, rec.status(), shown);
    }
}
```

Output:

```text
/docs/ 200 <h1>docs</h1>
/docs 301 /docs/
/docs//index.html 404 -
```

## See also

- [operator()](operator_call.md): the handler
- [file_server](README.md)
