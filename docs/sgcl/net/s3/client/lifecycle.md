[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::lifecycle, async_lifecycle

```cpp
expected<vector<lifecycle_rule>, error> lifecycle(const string& bucket) const;                         // (1)
async::task<expected<vector<lifecycle_rule>, error>> async_lifecycle(string bucket) const noexcept;    // (2)
```

A bucket's lifecycle rules (GetBucketLifecycleConfiguration); none for a bucket without a configuration. Rules of what the type does not hold (transitions, tags) make `NotImplemented`.

`lifecycle` waits on the calling thread; a task awaits `async_lifecycle`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |

## Return value

The rules; the [error](../error/README.md).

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
    println("{}", s3.lifecycle("photos")->size());
}
```

Output:

```text
0
```

## See also

- [set_lifecycle](set_lifecycle.md)
- [client](README.md)
