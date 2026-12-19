[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::remove_bucket, async_remove_bucket

```cpp
expected<void, error> remove_bucket(const string& bucket) const;                         // (1)
async::task<expected<void, error>> async_remove_bucket(string bucket) const noexcept;    // (2)
```

An empty bucket removed: no object, no version, no upload in progress.

`remove_bucket` waits on the calling thread; a task awaits `async_remove_bucket`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |

## Return value

Nothing; `BucketNotEmpty`, `NoSuchBucket`, the [error](../error/README.md).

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
    s3.put("photos", "a.txt", "x").value();
    println("{}", s3.remove_bucket("photos").error().code());
    s3.remove("photos", "a.txt").value();
    println("{}", s3.remove_bucket("photos").has_value());
}
```

Output:

```text
BucketNotEmpty
true
```

## See also

- [create_bucket](create_bucket.md)
- [client](README.md)
