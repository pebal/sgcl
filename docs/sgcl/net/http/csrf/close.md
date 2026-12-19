[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [csrf](README.md)

# sgcl::net::http::csrf::close

```cpp
void close() noexcept;
```

Ends the middleware's work: its key, the one double-submit cookies are signed under, is zeroed and freed, for this
handle and every copy of it, the servers it wraps among them. When no check runs, that happens at once; when one runs
on another thread, the check does it as it ends. `close()` never waits for it. A second call, from any copy, does
nothing.

After it the middleware fails closed, whatever its kind of tokens: every unsafe request is refused as a failed check is
(the options' `deny`, or 403), the origin check passed or not; a safe one (GET, HEAD, OPTIONS) passes, [token](token.md)
answers `""` and no cookie is set.

Without `close()` the key is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program calls `close()` where the middleware's work ends.

## How it works

The middleware's state adds one word, the mark of its end. A check publishes the state in its thread's block and clears
it as it ends: one atomic store each, on the request's thread, with no allocation once its thread has a block: a
thread's first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a later thread
when its thread ends; the costs as [jose::jwk](../../../crypto/jose-jwk/README.md) gives them). `close()` takes no lock
and waits for no request: it sets the mark and looks at the block of every thread that uses keys, and the key is zeroed
and freed by the calling thread or, when a check still runs, by the last one as it ends. It allocates nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the threads that use keys at once, and the zeroing of the key.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::csrf guard;
    net::http::server srv;
    srv.use(guard);
    srv.route("GET /transfer", [](net::http::request, net::http::response_writer w) { w.write("form\n"); });
    srv.route("POST /transfer", [](net::http::request, net::http::response_writer w) { w.write("sent\n"); });

    guard.close();
    for (const char* method : {"GET", "POST"}) {
        auto req = net::http::test_request(method, "/transfer");
        req.set_header("Sec-Fetch-Site", "same-origin");
        net::http::response_recorder rec;
        rec.serve(srv, req);
        print("{}: {} {}", method, rec.status(), rec.body());
    }
}
```

Output:

```text
GET: 200 form
POST: 403 Forbidden
```

## See also

- [csrf::options](../csrf-options.md): `deny`, the refusal
- [sgcl::net::http::csrf](README.md)
