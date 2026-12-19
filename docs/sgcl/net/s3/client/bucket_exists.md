[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::bucket_exists, async_bucket_exists

```cpp
expected<bool, error> bucket_exists(const string& bucket) const;                         // (1)
async::task<expected<bool, error>> async_bucket_exists(string bucket) const noexcept;    // (2)
```

Whether the bucket is there and the credentials may see it (HeadBucket).

`bucket_exists` waits on the calling thread; a task awaits `async_bucket_exists`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |

## Return value

`true` or `false`; an [error](../error/README.md) other than 404.

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    println("{} {}", *s3.bucket_exists("photos"), *s3.bucket_exists("videos"));
}
```

Output:

```text
true false
```

## See also

- [buckets](buckets.md)
- [client](README.md)
