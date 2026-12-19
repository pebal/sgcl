[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::upload_client_options

```cpp
#include <sgcl/net/http/uploads.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct upload_client_options {
        size_t chunk = size_t(8) << 20;
        async::retry_policy retry;
        bool prefer_tus = false;
    };
}
```

`sgcl::net::http::upload_client_options` is how [upload](upload.md) sends: the bytes of one append, the retries, the
protocol. A plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `chunk` | the bytes of one append, kept in memory until the server has acknowledged them, so that a cut append is sent again from the server's offset; within the server's body limit. 8 MiB by default |
| `retry` | the retries ([async::retry_policy](../../async/retry_policy.md)) of a broken connection, a 5xx, a 409, or an answer that stored nothing; its `attempts` bound them all; 5 attempts, from 100 ms, by default |
| `prefer_tus` | tus 1.0 at once; `false` by default: the IETF draft at interop version 10, then 6 when the server answers 10 as tus does, then tus when the server answers with its `Tus-Version` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::uploads up(io::memory_fs(), {.ietf = false});
    net::http::server srv;
    srv.route("/uploads/", up.serve());
    net::http::test_server ts(srv);
    io::fs mine = io::memory_fs();
    mine.write_file("a.bin", string(1000, 'a')).value();
    auto url = net::http::upload(ts.client(), ts.url() + "/uploads/", mine.open("a.bin").value(),
                                 1000, {.chunk = 300, .prefer_tus = true});
    println("{}", url.has_value());
}
```

Output:

```text
true
```

## See also

- [upload, async_upload](upload.md)
- [sgcl::net::http](README.md)
