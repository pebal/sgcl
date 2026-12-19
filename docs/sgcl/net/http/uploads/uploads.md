[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [uploads](README.md)

# sgcl::net::http::uploads::uploads

```cpp
explicit uploads(const io::fs& storage, const upload_options& o = {});
```

Makes the server of resumable uploads on a storage ([io::fs](../../../io/fs/README.md)): a
[dir_fs](../../../io/dir_fs.md) for a program, a [memory_fs](../../../io/memory_fs.md) in a test. The task of the
expiry is started here. The uploads already in the storage are not read here: each is found when a request names it.

## Parameters

| Parameter | Description |
|---|---|
| `storage` | where the uploads' files and records go |
| `o` | the prefix, the bounds, the protocols, the hooks, the sync |

## Complexity

Constant.

## Exceptions

`std::invalid_argument` when `storage` is empty (a default-constructed `io::fs`), before anything is kept or started:
`sgcl::net::http::uploads: an empty fs`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::uploads up(io::memory_fs(), {.prefix = "/files/", .tus = false});
    net::http::server srv;
    srv.route("/files/", up.serve());
    auto req = net::http::test_request("POST", "/files/");
    req.set_header("Tus-Resumable", "1.0.0");
    req.set_header("Upload-Length", "5");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    println("{}", rec.status());
}
```

Output:

```text
400
```

## See also

- [uploads](README.md)
