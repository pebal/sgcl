[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::upload, async_upload

```cpp
#include <sgcl/net/http/uploads.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    expected<string, io::error> upload(const client& c, const string& url, const io::reader& body,    // (1)
                                       uint64_t size, const upload_client_options& o = {});
    async::task<expected<string, io::error>> async_upload(client c, string url, io::reader body,      // (2)
                                                          uint64_t size,
                                                          upload_client_options o = {}) noexcept;
}
```

Sends the reader's `size` bytes as a resumable upload to a creation URL, and returns the upload's URL. The IETF draft
at interop version 10 first, then 6 (tusd's), then tus 1.0 when the server is tus's
([upload_client_options](upload_client_options.md)); the bytes go in appends of `chunk` bytes. A broken connection, a
5xx, a 409 or an answer that stored nothing is retried by the options' policy: the client asks the server's offset
(HEAD) and goes on from it. An empty upload is complete at its creation (tus) or with an empty completing append (the
IETF's).

1. `upload` blocks the thread until the upload is complete: for a thread of the program, never for a worker.
2. `async_upload` is the same as a task: `co_await net::http::async_upload(...)`.

## How it works

The client reads one chunk from the reader and keeps it until the server acknowledges it, so that it can send it
again from any offset within it: one chunk of memory, never the whole upload. Every offset the server gives is
checked: one behind an offset it gave before, or past the bytes sent, is an error at once (the reader cannot go
back); one that did not move counts against the retry policy. The policy's `attempts` bound every retry, so a server
that answers 503 for ever ends the upload.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the client it goes through |
| `url` | the creation URL, the server's prefix |
| `body` | what is sent; read once, in order |
| `size` | its bytes; the reader must give them all |
| `o` | the chunk, the retries, the protocol |

## Return value

The upload's URL, or the [io::error](../../io/error/README.md): the client's own, or `std::errc::protocol_error` naming
the step (`upload create`, `upload append`, `upload offset`, `upload read`) for a status that ends the upload, an
offset outside the bytes sent, or a reader that ended before `size`.

## Complexity

Linear in `size`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs storage = io::memory_fs();
    net::http::uploads up(storage);
    net::http::server srv;
    srv.route("/uploads/", up.serve());
    net::http::test_server ts(srv);

    io::fs mine = io::memory_fs();
    mine.write_file("notes.txt", "the whole text of the notes\n").value();
    string at = ts.url() + "/uploads/";
    auto url = net::http::upload(ts.client(), at, mine.open("notes.txt").value(), 28);
    string id = url->substr(url->rfind("/") + 1);
    print("{}", storage.read_text(id).value());
    auto short_one = net::http::upload(ts.client(), at, mine.open("notes.txt").value(), 50);
    println("{}", short_one.error().message());
}
```

Output:

```text
the whole text of the notes
upload read the reader ended before its size: Protocol error
```

## See also

- [uploads](uploads/README.md): the server
- [sgcl::net::http](README.md)
