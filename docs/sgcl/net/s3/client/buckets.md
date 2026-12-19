[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::buckets, async_buckets

```cpp
expected<vector<string>, error> buckets() const;                                // (1)
async::task<expected<vector<string>, error>> async_buckets() const noexcept;    // (2)
```

The buckets of the credentials' account (ListBuckets), by name.

`buckets` waits on the calling thread; a task awaits `async_buckets`.

## Parameters

None.

## Return value

The names; the [error](../error/README.md).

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
    s3.create_bucket("videos").value();
    auto names = s3.buckets().value();
    for (auto& b : names) {
        println("{}", b);
    }
}
```

Output:

```text
photos
videos
```

## See also

- [create_bucket](create_bucket.md)
- [client](README.md)
