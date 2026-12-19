[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [sessions](README.md)

# sgcl::net::http::sessions::in_memory

```cpp
static sessions in_memory();                    // (1)
static sessions in_memory(const options& o);    // (2)
```

Sessions whose values stay on the server, in memory, under a random id of 128 bits (base64url, 22 characters) that the
cookie carries: a session can be ended at once ([destroy](../session/destroy.md) drops it from the store), and its values
can be larger than a cookie's; it ends with the process, and every process has its own. The store holds at most
`max_sessions` ([sessions::options](../sessions-options.md), 100 000 by default): past it a new session ends the least
recently used one, so that a flood of new sessions forces logins again instead of refusing them.
[renew](../session/renew.md) moves the values to a new id and drops the old one; a save of a session that another
request of it ended or renewed meanwhile saves nothing ([session](../session/README.md#rules)).

1. The default options.
2. The options given.

## How it works

The store keeps no id: the id is a bearer secret, and its entries are keyed by the HMAC-SHA-256 of the id under a
random key of 32 bytes made for this `sessions` object, held in plain memory and zeroed when the store goes. A request
with a session cookie costs one HMAC of the cookie's 22 characters, read where they lie in the request, and a compare
of 32 bytes in fixed time. The session's copy of its id is a
[crypto::secret_text](../../../crypto/secret_text/README.md) zeroed when its request has ended
([session::id](../session/id.md)).

The sessions lie on a list in the order of their use, under the store's mutex: a load or a save makes a session the
most recently used. A save looks at the least recently used end: past `max_sessions` it ends the sessions there, and
then it drops the expired ones there until the first live one, so it costs what it drops and one look, never a walk of
the store. A session past its time also leaves when it is presented. With an `idle_timeout` the order of use is the
order of the idle deadlines, so no idle session outlives the next save; a session past `max_age` that was used since
stays until it is presented, reaches that end, or is ended by the bound. A stored session costs its values and its
entry (the 32 bytes of its key, two links of the list, two times): about 3.2 KB of managed memory with one short
value, the garbage of its request included.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the cookie and the lifetime ([sessions::options](../sessions-options.md)) |

## Return value

The middleware.

## Complexity

Constant. Each request then finds its session by the HMAC of its id in a hash map under a mutex, and copies the
values; a save adds the sessions it drops, each dropped once.

## Exceptions

`invalid_argument` for options a browser would refuse (a `__Host-` cookie that is not secure, has a domain or a path
other than `/`; `SameSite=None` without `Secure`; a name that is not a token).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    auto store = net::http::sessions::in_memory();
    net::http::server srv;
    srv.use(store);
    srv.route("POST /cart", [](net::http::request req, net::http::response_writer w) {
        net::http::session(req).set("item", req.query("add"));
        w.write("added");
    });
    srv.route("POST /logout", [](net::http::request req, net::http::response_writer w) {
        net::http::session(req).destroy();
        w.write("bye");
    });
    net::http::response_recorder add;
    add.serve(srv, net::http::test_request("POST", "/cart?add=book"));
    println("{} sessions", store.size());
    auto out = net::http::test_request("POST", "/logout");
    net::http::cookie add_cookie(add.header("Set-Cookie"));
    out.set_header("Cookie", add_cookie.name + "=" + add_cookie.value);
    net::http::response_recorder bye;
    bye.serve(srv, out);
    println("{} sessions", store.size());
}
```

Output:

```text
1 sessions
0 sessions
```

A store of two sessions, three logins: the least recently used is ended.

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    auto store = net::http::sessions::in_memory({.max_sessions = 2});
    net::http::server srv;
    srv.use(store);
    srv.route("POST /login", [](net::http::request req, net::http::response_writer w) {
        net::http::session(req).set("user", req.query("name"));
    });
    srv.route("GET /me", [](net::http::request req, net::http::response_writer w) {
        net::http::session s(req);
        w.write(s.is_new() ? string("nobody") : s.get("user"));
    });
    auto login = [&srv](const char* name) {
        net::http::response_recorder rec;
        rec.serve(srv, net::http::test_request("POST", string("/login?name=") + name));
        net::http::cookie c(rec.header("Set-Cookie"));
        return c.name + "=" + c.value;
    };
    auto who = [&srv](const string& cookie) {
        auto me = net::http::test_request("GET", "/me");
        me.set_header("Cookie", cookie);
        net::http::response_recorder rec;
        rec.serve(srv, me);
        return rec.body();
    };
    string ann = login("ann");
    string bob = login("bob");
    string cy = login("cy");
    println("{} sessions", store.size());
    println("{}", who(ann));
    println("{}", who(bob));
    println("{}", who(cy));
}
```

Output:

```text
2 sessions
nobody
bob
cy
```

## See also

- [in_cookie](in_cookie.md)
- [size](size.md)
- [sessions](README.md)
