[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::idempotency

```cpp
#include <sgcl/net/http/idempotency.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class idempotency;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The `Idempotency-Key` request field of draft-ietf-httpapi-idempotency-key-header-07, a
[middleware](../middleware.md): a POST that a client repeats after a broken connection, with the key of its first try,
gets the response of the first run and is not run again — a payment charged once however often the client retries. A
repeat while the first still runs is 409 Conflict, and the same key with another payload 422. Go's standard library has
none; Stripe's API is the model the draft follows.

## Rules

- **A key** is an sf-String, `Idempotency-Key: "8e03978e-40d5-43e8-bc93-6894a57f9324"`: 1 to 255 printable ASCII
  characters, `\"` and `\\` its escapes, its parameters ignored. Anything else, a bare token too, is 400.
- **Keys are per client and per operation**: two clients' equal keys never meet (the scope), and a key used on another
  method or request-target is another key. The payload's fingerprint is its SHA-256; a repeat with another payload is
  422.
- **The first request runs**: its body is read whole, within the route's limit, and handed to the handler as it came.
  Its response is kept for `keep`: the status, the fields but `Set-Cookie`, `Date` and `Content-Length` (and
  `Content-Encoding` when a coding middleware outside it codes the response again on the replay), the body. A repeat
  gets it with `Idempotent-Replayed: true`, the handler not run; a repeat while the first runs gets 409 with
  `Retry-After: 1`. The answers are [problems](../problem/README.md) with the draft's titles.
- **Not kept**, the key let go of so that a retry runs again: a 5xx (the draft asks for an error replayed too; a 5xx is
  most often what a retry should get past), a 401 or a 403 (a retry with credentials runs, and refused requests take no
  room), a streamed (flushed) or hijacked response, one past `max_response`.
- **After authentication**: the middleware belongs after the program's authentication, as a `wrap` inside it or a
  later `use`, so that a refused request never reaches the store and the `scope` is the authenticated user.
- **Behind a reverse proxy a `scope` is required**: without one, every client that sends no `Authorization` is the
  proxy's address, one client with one share.
- **The per-client share protects only a client with a stable identity**: one that changes its `Authorization` value
  (or its address) is a new client each time. It cannot push out another client's keys through the share, but many
  clients together share the store's least recently used.
- A route whose body streams without a bound (an upload) does not use it: the body is read into memory.
- A handle of one word: copies share the store, which is in memory, one per middleware value, and are equal
  ([operator==](operator_cmp.md)), two made apart are not; it takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md)).

## How it works

The middleware reads the body once (`async_bytes`, within the route's limit), hashes it, and looks the key up under one
lock: a key that runs is in a table of its own, never given up to a bound, as many as requests run; an answered key is
in a weighted [concurrent::cache](../../../concurrent/cache/README.md), keyed with a keyed hash (the keys are the
clients'). When the handler's response is about to go, it is copied into the entry (one copy of the body and the
fields) and the key moves from the running table to the store. A hit costs the body's hash and the copy of the kept
response into the writer, about 1-2 µs over the plain request; a miss the same plus the copy into the store.

The store bounds what the answered keys weigh: an entry weighs its response's bytes, body and fields, plus `max_bytes /
max_keys`, so `max_bytes` holds and `max_keys` is the count of keys with small responses, fewer with large ones; the
least recently used goes first (approximately: sampled), and an entry past `keep` is gone. Each client (scope) also has
an account of its answered keys in the order they were kept, which holds no response — a key and two numbers a key —
and gives up the client's own oldest key past `max_keys_per_client` keys or that share of `max_bytes`, the newest always
kept. The accounts are compacted as the store gives entries up: past 2 x `max_keys` + 64 records, or past twice the
bytes of the live ones plus `max_bytes / 8` (at least 64 KiB), amortised O(1) a key.

`max_bytes` counts the bytes of the responses, not the blocks allocated for them, and not what a key costs beside its
response (its node in the store, its key, its fields' strings, its account record: about 600-700 bytes). So the memory
held can reach several times `max_bytes`:

- while `max_bytes / max_keys` covers what a key costs it stays near `max_bytes`: 1.12 times measured at the defaults
  (2684 bytes a key) with 512 KiB answers, 1.15 times with 60 KiB answers, `max_bytes` 4 MB and `max_keys` 1000;
- a body just past an allocator's size class takes up to twice its bytes (a 64 KiB body a 128 KiB block: 2000 clients
  of 64 KiB answers with `max_bytes` 4 MB and `max_keys` 1000 keep 8.1 MB, 2.06 times);
- for small responses, when `max_bytes / max_keys` is under about 600 bytes, the per-key cost dominates: 2.56 times
  `max_bytes` measured with empty answers, `max_bytes` 8 MB and `max_keys` 100 000, and 4.55 times with `max_keys`
  10^8.

A program that keeps many small answers sets `max_keys` so that `max_bytes / max_keys` is at least about 700 bytes, or
counts with these factors.

## Member types

| Type | Definition |
|---|---|
| [idempotency_options](../idempotency_options.md) | the methods, the lifetime, the bounds, the scope, the documentation |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](idempotency.md) | the middleware of the options |
| [keys](keys.md) | the keys kept now, running or answered |
| [wrap](wrap.md) | the middleware around one handler |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same store of keys |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    int runs = 0;
    net::http::idempotency once;
    net::http::server srv;
    auto pay = [&runs](net::http::request, net::http::response_writer w) {
        ++runs;
        w.set_status(net::http::status::created);
        w.write("charged");
    };
    srv.route("POST /payments", once.wrap(pay));
    for (const char* body : {"amount=10", "amount=10", "amount=99"}) {
        auto req = net::http::test_request("POST", "/payments", body);
        req.set_header("Idempotency-Key", "\"8e03978e-40d5-43e8-bc93-6894a57f9324\"");
        net::http::response_recorder rec;
        rec.serve(srv, req);
        string replayed = rec.header("Idempotent-Replayed").empty() ? "" : " (replayed)";
        string answer = rec.status() == 422 ? string("another payload") : rec.body();
        println("{} {}{}", rec.status(), answer, replayed);
    }
    println("runs {}", runs);
}
```

Output:

```text
201 charged
201 charged (replayed)
422 another payload
runs 1
```

## See also

- [idempotency_options](../idempotency_options.md)
- [problem](../problem/README.md): the answers
- [middleware](../middleware.md)
- [sgcl::net::http](../README.md)
