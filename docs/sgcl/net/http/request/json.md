[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::json, async_json

```cpp
template<class T>
expected<T, io::error> json(uint64_t max_bytes = uint64_t(1) << 20) const;                                // (1)
template<class T>
async::task<expected<T, io::error>> async_json(uint64_t max_bytes = uint64_t(1) << 20) const noexcept;    // (2)
template<class T>
expected<T, io::error> json(const mapper<T>& m, uint64_t max_bytes = uint64_t(1) << 20) const;            // (3)
template<class T>
async::task<expected<T, io::error>> async_json(mapper<T> m,                                               // (4)
                                               uint64_t max_bytes = uint64_t(1) << 20) const noexcept;
```

The body of a received request as JSON into a `T` of the program's through its `describe`
([field_list](../../../core/field_list/README.md)), Gin's `ShouldBindJSON`, FastAPI's model: the body read to its
end, at most `max_bytes` (1 MB by default), then parsed by [json::parse](../../../encoding/json/parse.md)`<T>`. A
`Content-Length` past the limit is refused before a byte is read. `T` may be `encoding::json` for the value
untyped. The Content-Type is not looked at.

1. Blocks the calling thread: the reading runs on the scheduler and the thread waits for it. For a thread of the
   program, never a handler.
2. Returns a task that does the same: a handler writes `co_await req.async_json<T>()`.
3. The body read through a [mapper](../../../core/mapper/README.md) of `T`, by
   [json::parse](../../../encoding/json/parse.md)`(text, m)`: only the mapper's writable entries are set, through their
   setters — a key of anything else is passed over, so a request cannot set what the mapper does not write (mass
   assignment) — and a setter's refusal is the error, `invalid_value` with the entry's path.
4. (3) in a task, which holds its own `m`.

## Parameters

| Parameter | Description |
|---|---|
| `max_bytes` | the most the body may have |
| `m` | (3–4) the mapper the body is read through |

## Return value

The `T`. Or the [io::error](../../../io/error/README.md): `net::errc::body_too_large` past `max_bytes` (or the
server's `max_body_bytes`); of the body's reading; of the JSON, its path where it failed (`decode json /age: type
mismatch`): `encoding::errc::syntax`, `type_mismatch`, `missing_field` of a field `required()`, `out_of_range`.

## Complexity

Linear in the size of the body.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (1–2) What the construction of `T` and the assignment of its fields throw.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

struct order {
    string item;
    int quantity = 0;

    void describe(field_list& f) {
        f.add("item", item).required();
        f.add("quantity", quantity);
    }
};

int main() {
    net::http::server srv;
    srv.route("POST /orders", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        auto o = co_await req.async_json<order>(1024);
        if (!o) {
            w.error(o.error().code() == net::errc::body_too_large ? 413 : 400, o.error().message());
            co_return;
        }
        w.write(to_string(o->quantity) + " x " + o->item + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/orders";

    net::http::client web;
    print("{}", web.post(base, "application/json", R"({"item":"tea","quantity":3})")->text().value());
    print("{}", web.post(base, "application/json", R"({"item":"tea","quantity":"three"})")->text().value());
    auto big = web.post(base, "application/json", string(2000, ' '));
    println("{}", big->status());
    srv.close();
}
```

Output:

```text
3 x tea
decode json /quantity: type mismatch
413
```

## See also

- [form, async_form](form.md): a form into a struct
- [query](query.md): the URL's query into a struct
- [response_writer::json](../response_writer/json.md): the other way
- [response::json](../response/json.md): the client's
- [sgcl::net::http::request](README.md)
