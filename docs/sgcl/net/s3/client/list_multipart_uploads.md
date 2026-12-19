[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::list_multipart_uploads, async_list_multipart_uploads

```cpp
expected<vector<upload_info>, error> list_multipart_uploads(const string& bucket,                                     // (1)
                                                            const string& prefix = {}) const;
async::task<expected<vector<upload_info>, error>> async_list_multipart_uploads(string bucket,                         // (2)
                                                                               string prefix = {}) const noexcept;
```

The uploads in progress of a bucket (ListMultipartUploads), under a prefix, every page.

`list_multipart_uploads` waits on the calling thread; a task awaits `async_list_multipart_uploads`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `prefix` | only the keys under it |

## Return value

The [uploads](../upload_info.md); the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request a thousand uploads.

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
    s3.create_multipart("photos", "a.bin").value();
    s3.create_multipart("photos", "b.bin").value();
    println("{}", s3.list_multipart_uploads("photos")->size());
}
```

Output:

```text
2
```

## See also

- [upload_info](../upload_info.md)
- [client](README.md)
