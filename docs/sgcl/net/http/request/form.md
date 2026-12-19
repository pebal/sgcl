[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::form, async_form

```cpp
expected<net::query_params, io::error> form() const;                                // (1)
async::task<expected<net::query_params, io::error>> async_form() const noexcept;    // (2)
template<class T>
expected<T, io::error> form() const;                                                // (3)
template<class T>
async::task<expected<T, io::error>> async_form() const noexcept;                    // (4)
template<class T>
expected<T, io::error> form(const mapper<T>& m) const;                              // (5)
template<class T>
async::task<expected<T, io::error>> async_form(mapper<T> m) const noexcept;         // (6)
```

The fields of a form a received request's body holds, as name and value pairs in their order
([query_params](../../query_params/README.md)), Go's `r.ParseForm` and `r.ParseMultipartForm` with `r.PostForm`:

- of `application/x-www-form-urlencoded`, the body read and its pairs parsed;
- of `multipart/form-data`, every part with a name and no file name, its content the value; a file's part is read past
  (its bytes are [multipart](multipart.md)'s to read);
- of another `Content-Type`, or none, no pair, and the body left unread.

The values together are at most 10 MB, as Go keeps them in memory (`net::errc::body_too_large` past it), within the
server's `max_body_bytes`. A urlencoded body is read no further than those 10 MB, as Go's: a Content-Length past them
fails before a byte is read, and the server answers 413 when the handler writes nothing. The URL's query is not among
them: [query](query.md) reads it.

1. Blocks the calling thread: the reading runs on the scheduler and the thread waits for it. For a thread of the
   program, never a handler.
2. Returns a task that does the same: a handler writes `co_await req.async_form()`.
- (3–4) The same fields into a `T` of the program's through its `describe`, Gin's `ShouldBind` of a form: each field
  from the pair of its name, a sequence or a set from every value of the name, a field whose name is absent left as
  it is (an error when it is `required()`), a text set as [query](query.md)'s (2) sets it, with the same limit of a type's own `from_text`.
- (5–6) The same through a [mapper](../../../core/mapper/README.md) of `T`: its writable entries from the pairs of
  their names, through their setters (a refusal is `invalid_value`); a pair of anything else is passed over.

## Parameters

| Parameter | Description |
|---|---|
| `m` | (5–6) the mapper the fields are read through |

## Return value

The pairs (1–2), the `T` (3–4); or the [io::error](../../../io/error/README.md) of the body's reading, of a
multipart body ([next](../multipart_reader/next.md)'s), `net::errc::body_too_large` past 10 MB of values; (3–4) the
error of the field that could not be set, its path the field's name (`decode form /age: "x" is not an integer`).

## Complexity

Linear in the size of the body.

## Exceptions

- (1), (3) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.
- (3–4) What the construction of `T` and the assignment of its fields throw.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("POST /signup", [](net::http::request req, net::http::response_writer w)
                                  -> async::task<> {
        net::query_params fields = (co_await req.async_form()).value();
        w.write(fields.get("user") + " " + fields.get("plan") + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/signup";

    net::http::client web;
    auto urlencoded = web.post(url, "application/x-www-form-urlencoded", "user=ann&plan=free");
    print("{}", urlencoded->text().value());
    print("{}", web.post(url, net::http::form{{"user", "bob"}, {"plan", "pro"}})->text().value());
    srv.close();
}
```

Output:

```text
ann free
bob pro
```

A form into a struct:

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

struct signup {
    string email;
    int age = 0;
    bool newsletter = false;

    void describe(field_list& f) {
        f.add("email", email).required();
        f.add("age", age);
        f.add("newsletter", newsletter);
    }
};

int main() {
    net::http::server srv;
    srv.route("POST /signup", [](net::http::request req,
                                 net::http::response_writer w) -> async::task<> {
        auto s = co_await req.async_form<signup>();
        if (!s) {
            w.error(400, s.error().message());
            co_return;
        }
        w.write(s->email + " " + to_string(s->age) + " " + (s->newsletter ? "yes" : "no") + "\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    auto r = web.post(base + "/signup", "application/x-www-form-urlencoded",
                      "email=ann%40example.com&age=31&newsletter=true");
    print("{}", r->text().value());
    srv.close();
}
```

Output:

```text
ann@example.com 31 yes
```

## See also

- [multipart](multipart.md): the parts as they come, files among them
- [query_params](../../query_params/README.md): the pairs
- [sgcl::net::http::request](README.md)
