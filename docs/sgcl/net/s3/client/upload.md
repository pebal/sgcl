[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::upload, async_upload

```cpp
expected<object_info, error> upload(const string& bucket, const string& key, const string& path,    // (1)
                                    const put_options& o = {}) const;
async::task<expected<object_info, error>> async_upload(string bucket, string key, string path,      // (2)
                                                       put_options o = {}) const noexcept;
```

A file written as an object, as [put](put.md) writes a stream of its length: in parts when it is past `part_size`. Its
type by its extension when the options name none. The file is closed when the upload ends, whatever it answers (a
`stat` that fails, a put refused, a connection's error or a timeout ending it early): no descriptor waits for a
collection.

`upload` waits on the calling thread; a task awaits `async_upload`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `path` | the file |
| `o` | as [put](put.md) takes them |

## Return value

The [object_info](../object_info.md); the file's errors, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

Linear in the file.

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
    io::write_file("notes.md", "# notes").value();
    auto w = s3.upload("photos", "notes.md", "notes.md").value();
    println("{} {}", w.size, s3.head("photos", "notes.md")->content_type);
}
```

Output:

```text
7 text/markdown; charset=utf-8
```

## See also

- [put](put.md), [download](download.md)
- [client](README.md)
