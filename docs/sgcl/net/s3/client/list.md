[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::list, async_list

```cpp
expected<listing, error> list(const string& bucket, const list_options& o = {}) const;                  // (1)
async::task<expected<listing, error>> async_list(string bucket, list_options o = {}) const noexcept;    // (2)
```

The keys of a bucket (ListObjectsV2) in byte order: under a prefix, grouped at a delimiter, after a key; every page by default.

`list` waits on the calling thread; a task awaits `async_list`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `o` | the prefix, the delimiter, the marker, the page ([list_options](../list_options.md)) |

## Return value

The [listing](../listing.md); the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request a thousand keys.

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
    for (auto k : {"b", "a", "c"}) {
        s3.put("photos", k, "x").value();
    }
    auto page = s3.list("photos").value();
    for (auto& o : page.objects) {
        println("{}", o.key);
    }
}
```

Output:

```text
a
b
c
```

## See also

- [list_versions](list_versions.md), [listing](../listing.md)
- [client](README.md)
