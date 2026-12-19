[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response](README.md)

# sgcl::net::http::response::save, async_save

```cpp
expected<uint64_t, io::error> save(const string& path) const;                         // (1)
async::task<expected<uint64_t, io::error>> async_save(string path) const noexcept;    // (2)
```

Streams the body into the file at `path`, through a temporary beside it renamed over `path` at its end, so that nothing
half-written is left: a body cut in the middle, or a write that fails, removes the temporary and leaves the file there
before untouched. The temporary is made under a name of its own with `O_EXCL` (`.<name>.tmp-<random>`), never a file, a
symbolic link or a FIFO somebody put there, and a link at `path` is replaced, never written through. Unlike
[download](../client/download.md), it saves the body of any status, a 404's page as well. The body goes in blocks of 32
KB, never whole in memory; its end gives the connection back to the client's pool. The body is read once: what is saved
is what is left of it, so a body read already saves an empty file.

1. Blocks the calling thread: the reading runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## How it works

The body is read on the scheduler, a block at a time into one buffer of 32 KB, and written to the temporary; making the
temporary, and at the end renaming it over `path` or removing it, run on the pool for blocking work, so a worker never
waits for the directory. The temporary belongs to the save, in one small managed object per save, and is kept until
the save ends, however it ends: renamed at a success; removed, with the descriptor of its directory closed, after an
error of the body or the file, and also when a save that never finishes is collected with its task.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file to write; a temporary beside it is written first |

## Return value

The number of bytes written, or the error: of the body's reading, as for [text](text.md), or of the file (creating the
temporary, writing it, closing it, renaming it).

## Complexity

Linear in the size of the body.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /license.txt", [](net::http::request, net::http::response_writer w) {
        w.write(string("Apache License, Version 2.0\n").repeat(100));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    for (string name : {"license.txt", "missing.txt"}) {
        net::http::response res = web.get(base + "/" + name);
        uint64_t saved = res.save(name);
        println("{}: {}, {} bytes saved, {} on disk", name, res.status(), saved,
                io::stat(name)->size);
    }
    srv.close();
}
```

Output:

```text
license.txt: 200, 2800 bytes saved, 2800 on disk
missing.txt: 404, 10 bytes saved, 10 on disk
```

## See also

- [download](../client/download.md): a GET whose 2xx body goes to a file
- [body](body.md): the body as a stream
- [sgcl::net::http::response](README.md)
