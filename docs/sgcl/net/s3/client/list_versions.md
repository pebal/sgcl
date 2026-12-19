[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::list_versions, async_list_versions

```cpp
expected<listing, error> list_versions(const string& bucket, const list_options& o = {}) const;    // (1)
async::task<expected<listing, error>> async_list_versions(string bucket,                           // (2)
                                                          list_options o = {}) const noexcept;
```

The versions and the delete markers of a bucket (ListObjectVersions), by key, each key's newest first.

`list_versions` waits on the calling thread; a task awaits `async_list_versions`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `o` | the prefix, the delimiter, the markers, the page |

## Return value

The [listing](../listing.md): `version_id`, `is_latest` and `delete_marker` of each; the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request a thousand versions.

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
    s3.remove("photos", "a.txt").value();
    auto page = s3.list_versions("photos").value();
    for (auto& v : page.objects) {
        println("{} {} {}", v.key, v.delete_marker, v.is_latest);
    }
}
```

Output:

```text
a.txt true true
a.txt false false
```

## See also

- [set_versioning](set_versioning.md)
- [client](README.md)
