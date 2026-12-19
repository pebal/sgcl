[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::message_body

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct message_body;  // body() -> io::reader, async_bytes() -> task<expected<vector<byte>, E>>,
                          // async_text() -> task<expected<string, E>>, one E answering message()
}
```

The family of the messages received with a body: whatever gives its body as a stream, `body()`, and whole for a
task, `async_bytes()` and `async_text()`, and declares the family in one line. Its members are an
[http::request](../http/request/README.md) as a handler gets it, an [http::response](../http/response/README.md) as
a client gets it, and an [s3::object](../s3/object/README.md) as a bucket gives it. The error of a read is the
member's module's — `io::error` for HTTP, `s3::error` for S3 — one type for both forms, which answers `message()`: a
function over any message passes it on as `auto`, or asks only for its `message()`. The family is static: a function
over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<net::family::message_body> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `body()` | `io::reader body() const`; anything convertible to [io::reader](../../io/reader/README.md) | the body as a stream, read as it arrives | required | no read: the stream is read by its caller |
| `async_bytes()` | `async::task<expected<vector<byte>, E>> async_bytes() const`, `E` the member's error type, answering `message()` | the whole body read by a task, as bytes; or the error of the read | required | the body read once, held whole |
| `async_text()` | `async::task<expected<string, E>> async_text() const`, the same `E` | the whole body as text | required | the same |

The contract asks for no `noexcept`.

## Implications

`message_body` implies nothing and is implied by nothing: a message is not a [reader](../../io/family/reader.md) of
io; its body is one.

## Provider

[mixin::message_body\<D\>](../mixin/message_body/README.md) gives the forms for a thread,
[bytes](../mixin/message_body/bytes.md) and [text](../mixin/message_body/text.md), each the class's `async_` form
waited for, its result the class's.

## Value

None. A message is read where it arrives.

## The form of a function

- A function over any message takes the full class, `const req::declares<net::family::message_body> auto& m`, and
  calls `m.body()`, `m.text()`; a task takes the message by value,
  `req::declares<net::family::message_body> auto m`, a copy of the handle, and calls `co_await m.async_bytes()`. The
  class's own members run, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, net::family::message_body>)`, and its negation for
  a type outside the family: an [smtp::message](../smtp/message/README.md), an [io::reader](../../io/reader/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::message_body>;`, and the three members of
the contract's shape; it derives [mixin::message_body](../mixin/message_body/README.md) for `bytes()` and `text()`.

## Satisfied by

- [http::request](../http/request/README.md), [http::response](../http/response/README.md),
  [s3::object](../s3/object/README.md);
- a class with the line and the three members.

Not by an [smtp::message](../smtp/message/README.md), read as a stream with no body of its own, nor by an
[io::reader](../../io/reader/README.md), nor by a class with the same methods and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
#include <sgcl/net.h>

using namespace sgcl;

// The size of the body of any message, read whole by a task, which takes the message by value
async::task<size_t> body_size(req::declares<net::family::message_body> auto m) {
    auto all = co_await m.async_bytes();
    co_return all ? all->size() : 0;
}

int main() {
    net::http::server srv;
    srv.route("POST /upload", [](net::http::request req,
                                 net::http::response_writer w) -> async::task<> {
        w.write(to_string(co_await body_size(req)) + " bytes\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::http::client web;
    auto url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/upload";
    net::http::response res = web.post(url, "text/plain", "twelve bytes");
    print("{}", res.text().value());

    println("{} {}", req::declares<net::http::request, net::family::message_body>,
            req::declares<net::s3::object, net::family::message_body>);
    println("{}", req::declares<io::reader, net::family::message_body>);
    srv.shutdown();
}
```

Output:

```text
12 bytes
true true
false
```

## See also

- [The families of net](README.md)
- [mixin::message_body](../mixin/message_body/README.md): `bytes()` and `text()` for a thread
- [io::reader](../../io/reader/README.md): what `body()` gives
- [req::declares](../../core/req/declares.md)
