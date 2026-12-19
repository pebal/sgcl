[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::put_secondary, async_put_secondary

```cpp
expected<void, io::error> put_secondary(const string& origin, const secondary_options& o) const;                  // (1)
async::task<expected<void, io::error>> async_put_secondary(string origin, secondary_options o) const noexcept;    // (2)
```

Makes the zone of `origin` a secondary: transferred from its primaries and kept fresh. Its file read first when
`o.file` has one (the server answers from it at once), then the first transfer (IXFR of the file's serial, else AXFR,
RFC 5936, RFC 1995; over TLS for a primary `tls://…`, RFC 9103), then the SOA's timers (RFC 1034 §4.3.5): the
primaries' serial checked every REFRESH, again after RETRY when that failed, the zone SERVFAIL past EXPIRE without a
check that worked; a NOTIFY of a primary's address checks at once. A transfer is checked as a zone is; a bad one is
refused and the version kept, as is a transfer of more than a million records (an AXFR's, or an IXFR's
differences together). Each version transferred is written to the file, and told to the zone's own notify
list. A catalog (`o.catalog`, RFC 9432) makes its members secondaries of the same primaries, and erases those it no
longer lists.

1. Waits on the calling thread for the first transfer, as [task::wait](../../async/task/wait.md) is for a thread.
2. The same for a task.

The zone stays configured whatever the first transfer came to: SERVFAIL (EDE 22) until it has data. A key in `o`
that is an empty handle (a default-constructed [tsig_key](../dns-tsig_key/README.md)) is the error `EINVAL` before
anything is sent or configured, never a transfer asked unsigned.

## How it works

Each refresh is a task of the server's. A transfer is read whole before its version is built: its records, or an
IXFR's differences, in plain memory, about 300 bytes a record and at most a million of them, twice at most while the
version is built from them ([zone](../dns-zone/README.md#how-it-works) for what the version keeps). What it read is
given back when the refresh ends, whether the transfer failed, was refused, was up to date or was applied, so a
broken transfer leaves nothing behind for the collector's sweep.

## Parameters

| Parameter | Description |
|---|---|
| `origin` | the zone's origin |
| `o` | the primaries, the file, the clients, the notify list, whether it is a catalog ([secondary_options](../dns-name_server-secondary_options.md)) |

## Return value

The first transfer's result: nothing, or its error (the primaries' last), or `net::errc::invalid_address` for an origin
or a primary that does not read, or `EINVAL` for an empty key (`dns put_secondary an empty tsig key: Invalid
argument`), or the error of a field of the server that does not read, as [serve](serve.md) gives it.

## Complexity

Linear in the zone's records.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server primary;
    primary.transfer_clients = net::ip_set("127.0.0.1");
    primary.put_zone(net::dns::zone::parse("$ORIGIN example.test.\n@ SOA ns1 h 7 60 30 3600 60\nwww A 192.0.2.10\n").value());
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(primary.async_serve(l));

    net::dns::name_server secondary;
    secondary.put_secondary("example.test.", {.primaries = {l.local_endpoint().to_string()}}).value();
    println("serial {}", secondary.find_zone("example.test.")->serial());
    primary.close();
    secondary.close();
}
```

Output:

```text
serial 7
```

## See also

- [put_zone](put_zone.md): a zone of the program's
- [secondary_options](../dns-name_server-secondary_options.md)
- [sgcl::net::dns::name_server](README.md)
