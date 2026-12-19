[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [message_body](README.md)

# sgcl::net::mixin::message_body\<D\>::bytes

```cpp
template<class S = D>
auto bytes() const -> std::remove_cvref_t<decltype(std::declval<const S&>().async_bytes().wait())>;
```

Reads the whole body as bytes on the calling thread: `D`'s `async_bytes()` waited for, its result worked out at the
call (`S` is `D`, never written). The reading runs on the scheduler and the thread waits for it, so it is for a
thread of the program's, never a worker: a handler of a server runs on one and writes `co_await req.async_bytes()`.
How the body is read — its bound, what ends it, what happens to the connection — is the member's:
[http::request::bytes](../../http/request/bytes.md), [http::response::bytes](../../http/response/bytes.md),
[s3::object::bytes](../../s3/object/bytes.md).

## Parameters

None.

## Return value

What `async_bytes()` gives: `expected<vector<byte>, E>`, the body, or the error of its reading, `E` the error of the
member's module ([io::error](../../../io/error/README.md) for HTTP, [s3::error](../../s3/error/README.md) for S3).

## Complexity

Linear in the size of the body.

## Exceptions

`std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /data", [](net::http::request, net::http::response_writer w) {
        w.write(vector<byte>{byte(1), byte(2), byte(3)});
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::http::client web;
    net::http::response res = web.get("http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/data");
    vector<byte> data = res.bytes().value();
    println("{} {}", data.size(), int(data[2]));
    srv.shutdown();
}
```

Output:

```text
3 3
```

## See also

- [text](text.md): the body as text
- [sgcl::net::mixin::message_body](README.md)
