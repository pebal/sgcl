[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::complete_multipart, async_complete_multipart

```cpp
expected<object_info, error> complete_multipart(const string& bucket, const string& key,                               // (1)
                                                const string& upload_id,
                                                const vector<pair<int, string>>& parts) const;
async::task<expected<object_info, error>> async_complete_multipart(string bucket, string key,                          // (2)
                                                                   string upload_id,
                                                                   vector<pair<int, string>> parts) const noexcept;
```

The upload completed (CompleteMultipartUpload): the object made of the parts named, by number and ETag, in ascending order; the parts not named are dropped. An error the service writes into a 200 is the error.

`complete_multipart` waits on the calling thread; a task awaits `async_complete_multipart`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `upload_id` | the upload |
| `parts` | the parts: number and ETag |

## Return value

The object's [object_info](../object_info.md), its ETag `<hex>-<parts>`; `InvalidPart`, `InvalidPartOrder`, `EntityTooSmall`, `OperationAborted` while another complete of the upload runs or one of its parts is being recorded, the [error](../error/README.md).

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
    auto id = s3.create_multipart("photos", "big.bin").value();
    auto etag = s3.upload_part("photos", "big.bin", id, 1, string("hello")).value();
    auto done = s3.complete_multipart("photos", "big.bin", id, {{1, etag}}).value();
    println("{} {}", done.etag.as_string_view().ends_with("-1"), s3.get("photos", "big.bin")->text().value());
}
```

Output:

```text
true hello
```

## See also

- [abort_multipart](abort_multipart.md)
- [client](README.md)
