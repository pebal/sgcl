[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::flush_cache

```cpp
void flush_cache() const;                    // (1)
void flush_cache(string_view name) const;    // (2)
```

1. Forgets every answer of the resolver's cache.
2. Forgets the answers of `name` and of every name under it kept before now: answers kept after are fresh. A name that
   does not read flushes nothing.

## How it works

(2) removes nothing from the cache: the server remembers the flush, the newest of each name, and a cached answer kept
before the flush of its name or of one of its ancestors is not served, but asked again. The answer given stale when
the upstreams fail (`serve_stale`) is checked the same way: a flushed answer is never given stale, and a failure takes
its place in the cache. Each name flushed takes one entry, whatever the number of its flushes: a flush of a name
replaces its own earlier one and the entries of every name under it, which it covers.

A flush is kept 48 hours, then dropped by a later flush; the time of the newest flush dropped stays as a floor, and
every answer kept at or before it counts as flushed, whatever its name. So a cache that keeps answers longer than 48
hours (a `max_ttl` above it, or `serve_stale`'s window) never gives a flushed answer back: it asks those old answers
again once, the ones no flush covered among them.

While no name has ever been flushed, a cached answer costs the check two atomic loads. After flushes, it looks up its
name and each of its ancestors among the names flushed, under a lock of the flushes: `O(labels × log n)` for `n` names
flushed, about 0.5 µs on an Apple M-series core with 10 000 of them. (1) empties the cache at once and keeps the names
flushed.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the subtree |

## Return value

None.

## Complexity

- (1) Linear in the cache.
- (2) Logarithmic in the names flushed in the last 48 hours, plus the entries of the names under `name` it replaces.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server authority;
    authority.put_zone(net::dns::zone("example.test.", {
        {.name = "www", .type = net::dns::type::a, .ttl = 300, .data = "192.0.2.10"},
    }));
    net::udp::socket a = net::udp::bind("127.0.0.1:0");
    async::go(authority.async_serve(a));
    net::dns::name_server ns;
    ns.forward = net::dns::options{.servers = {a.local_endpoint().to_string()}};
    ns.local_zones = false;  // test. is a local zone: here its names go upstream
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    net::dns::lookup_txt("www.example.test.", o);
    net::dns::lookup_txt("www.example.test.", o);
    ns.flush_cache("example.test.");
    net::dns::lookup_txt("www.example.test.", o);
    println("forwarded {}", ns.stats().forwarded);
    ns.close();
    authority.close();
}
```

Output:

```text
forwarded 2
```

## See also

- [stats](stats.md)
- [sgcl::net::dns::name_server](README.md)
