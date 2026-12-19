[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response_writer](README.md)

# sgcl::net::http::response_writer::write

```cpp
expected<size_t, io::error> write(string_view text) const noexcept;         // (1)
expected<size_t, io::error> write(span<const byte> data) const noexcept;    // (2)
expected<size_t, io::error> write(const io::file& f) const;                 // (3)
```

Adds to the body, Go's `Write`. It never waits: the bytes go to a buffer in memory, sent with the head when the
handler returns (a body sent whole, with an exact Content-Length) or at the next [flush](flush.md) (chunked from the
first flush on). It is the `write` of a writer of io ([io::family::writer](../../../io/family/writer.md)): all of the bytes
are taken, and their number returned, so [io::write](../../../io/write.md), [io::copy](../../../io/copy.md) and
[copy_from](../../../io/mixin/writer/copy_from.md) write into the body. A writer is a handle: `write` is `const`, as on
every copy of it.

1. The characters of `text`, read where they lie and copied into the body's buffer, as (2) copies bytes. The text is
   a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. An array of `char` is read to its NUL
   too, as a view reads one: an array filled to the brim, with no NUL, is the program's error. A text built per
   call, a document's node, gives its `.as_string()` at the call. No text converts to the bytes of (2), so the two
   never tie.
2. The bytes of `data`, copied into the body's buffer from the caller's memory, of which nothing is kept once it
   returns.
3. The file `f` from its position to its end; the position is moved to the end. When the file is all of the body
   (HTTP/1.1, nothing written before or after it, no flush), its length is the Content-Length and it goes after the
   head by `sendfile`: the file's pages go to the socket without a copy through the process, and over TLS it is read
   in blocks that are sealed where they lie. In any other case (bytes around it, a flush, HTTP/2) its bytes are taken
   into the body as (2) takes them. It writes the body only: Content-Type and the other fields stay the handler's. A
   file served whole is one line, `w.write(io::open(path))`.

After the response has ended (a writer a task kept past its handler, once the server has sent the response), a write
takes nothing and returns `io::errc::closed`. Before that, the writes of a response that was
[hijacked](hijack.md) are taken and never sent. Once the writer holds an error (a [flush](flush.md) that failed, a
file of (3) that could not be read, a field that cannot be sent), every write takes nothing and returns that first
error, so `io::copy` into the writer stops at it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the characters to add |
| `data` | the bytes to add: any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice) |
| `f` | the file whose rest is the body or a part of it |

## Return value

The number of bytes taken into the body: the size of `text` or `data` (0 for an empty one, which adds nothing), for
(3) the bytes of the file from its position to its end. `io::errc::closed` after the response has ended; the writer's
first error once it has one. For (3), the error of a read of the file that fails.

## Complexity

- (1–2) Linear in the size of what is added, amortized.
- (3) Constant when the file is sent by `sendfile`, else linear in the rest of the file.

## Exceptions

- (1–2) None.
- (3) `std::logic_error` when `f` is empty (default-constructed), at the call, the writer untouched; nothing else. A
  read of the file that fails is returned, and is the writer's first error as well, as a field that cannot be sent
  is: the flushes return it, and the server answers 500 when nothing was sent yet.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::write_file("page.html", "<p>a page</p>\n");
    net::http::server srv;
    srv.route("GET /page", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/html");
        w.write(io::open("page.html"));
    });
    srv.route("GET /parts", [](net::http::request, net::http::response_writer w) {
        w.write("text, ");
        w.write(vector<byte>{byte('b'), byte('y')});
        w.write("tes\n");
    });
    net::listener incoming = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(incoming));
    auto base = "http://127.0.0.1:" + to_string(incoming.local_endpoint().port());

    net::http::client web;
    for (auto path : {"/page", "/parts"}) {
        net::http::response res = web.get(base + path);
        string text = res.text();
        print("{} {}", res.content_length().value_or(0), text);
    }
    srv.shutdown();
}
```

Output:

```text
14 <p>a page</p>
12 text, bytes
```

What a write returns: the bytes taken, and `closed` for a writer kept past its response:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    net::http::server srv;
    async::channel<net::http::response_writer> kept(1);
    srv.route("GET /", [&kept](net::http::request, net::http::response_writer w) {
        println("{} {}", w.write("hello\n").value(), w.write("").value());
        kept.try_send(w);
    });
    net::listener incoming = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(incoming));

    net::http::client web;
    net::http::response res = web.get("http://127.0.0.1:" + to_string(incoming.local_endpoint().port()) + "/");
    print("{}", res.text().value());
    net::http::response_writer late = kept.receive().wait().value();
    println("{}", late.write("too late").error().is_closed());
    srv.shutdown();
}
```

Output:

```text
6 0
hello
true
```

## See also

- [flush, async_flush](flush.md): sends what is buffered
- [copy_from](../../../io/mixin/writer/copy_from.md): any reader into the body
- [sgcl::net::http::response_writer](README.md)
