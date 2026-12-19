[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [session](README.md)

# sgcl::net::http::session::id

```cpp
crypto::secret_text id() const noexcept;
```

The id of the session in an [in_memory](../sessions/in_memory.md) store: 128 random bits, base64url, 22 characters,
the value of its cookie; empty for a session not yet saved (a new one gets its id as it is saved), and for
[in_cookie](../sessions/in_cookie.md), which has none.

The id is a bearer secret: whoever shows it is the session. It comes as a copy in a
[crypto::secret_text](../../../crypto/secret_text/README.md), read where it is used through
[as_string_view](../../../crypto/secret_text/as_string_view.md) and compared in constant time by
[equals](../../../crypto/secret_text/equals.md), and its holder clears it: a `secret_text` zeroes its bytes when it
goes, at [clear](../../../crypto/secret_text/clear.md) or at the end of its scope. A string is made of it only by a
line that says so, `string(id.as_string_view())`, and what that string holds is the program's. The session's own copy
is zeroed when the session ends ([destroy](destroy.md)), when it is renewed ([renew](renew.md), the old id at once)
and when its request has ended (a hijacked one's, a [WebSocket](../websocket/README.md)'s accept, once its handler's
task has ended; a [response_recorder](../response_recorder/README.md)'s also when its handler throws); the store keeps
no id, only an HMAC of it ([in_memory](../sessions/in_memory.md)).

## Parameters

None.

## Return value

A copy of the id, or an empty `secret_text`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::sessions::in_memory());
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        net::http::session s(req);
        crypto::secret_text id = s.id();
        if (id.empty()) {
            w.write("none yet");
        } else {
            w.write(to_string(id.size()) + " characters, ");
            w.write(id.equals(req.cookie("__Host-session")) ? "the cookie's value" : "another");
        }
        s.set("a", "1");
    });
    net::http::response_recorder first;
    first.serve(srv, net::http::test_request("GET", "/"));
    net::http::cookie saved(first.header("Set-Cookie"));
    auto again = net::http::test_request("GET", "/");
    again.set_header("Cookie", saved.name + "=" + saved.value);
    net::http::response_recorder second;
    second.serve(srv, again);
    println("{} | {}", first.body(), second.body());
}
```

Output:

```text
none yet | 22 characters, the cookie's value
```

## See also

- [crypto::secret_text](../../../crypto/secret_text/README.md): the form of a secret that is text
- [renew](renew.md), [destroy](destroy.md): a new id, the session ended
- [session](README.md)
