[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::copy, async_copy

```cpp
expected<object_info, error> copy(const string& from_bucket, const string& from_key,         // (1)
                                  const string& to_bucket, const string& to_key,
                                  const put_options& o = {}) const;
async::task<expected<object_info, error>> async_copy(string from_bucket, string from_key,    // (2)
                                                     string to_bucket, string to_key,
                                                     put_options o = {}) const noexcept;
```

An object copied on the service's side (CopyObject), its bytes never through the client: its metadata kept, or replaced by the options' type, metadata and content fields when they give any; past 5 GB in parts (UploadPartCopy).

`copy` waits on the calling thread; a task awaits `async_copy`.

## Parameters

| Parameter | Description |
|---|---|
| `from_bucket` | the source's bucket |
| `from_key` | the source's key |
| `to_bucket` | the copy's bucket |
| `to_key` | the copy's key |
| `o` | the fields of the copy, its encryption, the source's SSE-C key |

## Return value

The copy's [object_info](../object_info.md); `NoSuchKey`, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

A request, and a HEAD of the source; past 5 GB a request each 512 MB.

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
    s3.put("photos", "a.txt", "hello").value();
    auto c = s3.copy("photos", "a.txt", "photos", "b.txt").value();
    println("{} {}", c.etag, s3.get("photos", "b.txt")->text().value());
}
```

Output:

```text
5d41402abc4b2a76b9719d911017c592 hello
```

## See also

- [put](put.md)
- [client](README.md)
