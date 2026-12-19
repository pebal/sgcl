[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::set_versioning, async_set_versioning

```cpp
expected<void, error> set_versioning(const string& bucket, bool enabled) const;                         // (1)
async::task<expected<void, error>> async_set_versioning(string bucket, bool enabled) const noexcept;    // (2)
```

Versioning turned on, or suspended: on, every write is a new version and a removal a delete marker; suspended, the versions kept stay and new writes replace the `null` version.

`set_versioning` waits on the calling thread; a task awaits `async_set_versioning`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `enabled` | `true`: Enabled; `false`: Suspended |

## Return value

Nothing; the [error](../error/README.md).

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
    s3.set_versioning("photos", true).value();
    s3.put("photos", "a.txt", "one").value();
    s3.put("photos", "a.txt", "two").value();
    println("{}", s3.list_versions("photos")->objects.size());
}
```

Output:

```text
2
```

## See also

- [list_versions](list_versions.md)
- [client](README.md)
