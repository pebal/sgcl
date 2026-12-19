[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::serve, async_serve

```cpp
expected<void, io::error> serve(const string& address, const string& root,          // (1)
                                const vector<s3::key>& keys,
                                async::stop_token stop = {});
async::task<expected<void, io::error>> async_serve(string address, string root,     // (2)
                                                   vector<s3::key> keys,
                                                   async::stop_token stop = {});
```

A server of a directory on an address, in one line: the [storage](storage/README.md) of the directory, a
[server](server/README.md) with the [keys](key.md) given — each with its secret, its buckets and its admin right as
the program gives them —, an [http::server](../http/server/README.md) without a bound of its bodies serving it, until
the stop is requested; then the server is closed, which zeroes its copies of the keys' secrets
([close](server/close.md)). A key with an empty secret is refused at the call.

`serve` waits on the calling thread; a task awaits `async_serve`.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where it listens, `":9000"` |
| `root` | the directory |
| `keys` | the keys: an access key, its secret, its buckets and whether it may make, remove and configure buckets ([key](key.md)) |
| `stop` | its end; none: the process's |

## Return value

Nothing when it stopped; the directory's errors, the listener's.

## Complexity

As long as it serves.

## Exceptions

- (1–2) `std::invalid_argument` ("s3::server: a key with an empty secret") for a key with an empty secret, at the
  call, before anything is made; (2) throws it before a task is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    async::stop_source stop;
    stop.request_stop();
    auto r = net::s3::serve("127.0.0.1:0", "s3-data", {{"minio", "minio123", {}, true}}, stop.token());
    println("{}", r.has_value());
}
```

Output:

```text
true
```

## See also

- [server](server/README.md), [storage](storage/README.md)
- [s3](README.md)
