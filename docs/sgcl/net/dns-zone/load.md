[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::load, async_load

```cpp
static expected<zone, io::error> load(string_view path, string_view origin = {},             // (1)
                                      const options& o = {});
static async::task<expected<zone, io::error>> async_load(string path, string origin = {},    // (2)
                                                         options o = {}) noexcept;
```

Reads a zone of a master file on disk, as [parse](parse.md) reads its text, with `$INCLUDE file [origin]`
too: the file's path relative to the including file's directory, eight levels at most, 1024 files and 64 MB of their
text in all, the origin restored after it; `$GENERATE` makes at most `o.max_generated` records and new names above their owners
(65536 by default) in the file and its `$INCLUDE`s together.

1. Reads on the calling thread.
2. The same on the blocking pool, for a task.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the master file |
| `origin` | the zone's origin; empty: from the file |
| `o` | the [options](../dns-zone-options.md): the records `$GENERATE` may make, 65536 by default |

## Return value

The zone, or the file's error, or `net::errc::malformed_zone` with the file, the line and the reason.

## Complexity

O(n log n) in the records.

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
    io::write_file("db.example", "$ORIGIN example.test.\n@ SOA ns h 1 2 3 4 5\n$INCLUDE hosts.inc\n");
    io::write_file("hosts.inc", "www A 192.0.2.10\nmail A 192.0.2.25\n");
    auto z = net::dns::zone::load("db.example");
    println("{} records", z->size());
    println("{}", net::dns::zone::load("missing.zone").error().is_not_found());
}
```

Output:

```text
3 records
true
```

## See also

- [parse](parse.md): from a text
- [options](../dns-zone-options.md)
- [sgcl::net::dns::zone](README.md)
