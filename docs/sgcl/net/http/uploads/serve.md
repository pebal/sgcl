[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [uploads](README.md)

# sgcl::net::http::uploads::serve

```cpp
handler serve() const;
```

Returns the handler of the prefix, both protocols on one store, for a route of every method under the prefix
(`srv.route("/uploads/", up.serve())`): a creation (POST to the prefix), the offset (HEAD; the IETF's GET too), an
append (PATCH at the offset), a cancel (DELETE), tus's OPTIONS with its version, extensions, checksum algorithms, `Tus-Max-Size` and `Upload-Limit`. The
statuses are the protocols': 201 for a creation, 204 for an append, 409 at another offset, 404 for an upload that is
gone, 413 past `max_size`, 412 for a tus request without `Tus-Resumable: 1.0.0`, 460 for a tus checksum that does not
match, 503 past `max_uploads` or past the client's `max_uploads_per_client`; the IETF's errors are problem details
with its types.

## Parameters

None.

## Return value

The handler; it holds the store.

## Complexity

Logarithmic in the uploads for a lookup, plus the bytes of an append.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::uploads up(io::memory_fs());
    net::http::server srv;
    srv.route("/uploads/", up.serve());

    auto create = net::http::test_request("POST", "/uploads/", "hello");
    create.set_header("Tus-Resumable", "1.0.0");
    create.set_header("Upload-Length", "11");
    create.set_header("Content-Type", "application/offset+octet-stream");
    net::http::response_recorder made;
    made.serve(srv, create);
    string at = made.header("Location");
    println("{} offset {}", made.status(), made.header("Upload-Offset"));

    auto append = net::http::test_request("PATCH", at, " world");
    append.set_header("Tus-Resumable", "1.0.0");
    append.set_header("Upload-Offset", "5");
    append.set_header("Content-Type", "application/offset+octet-stream");
    net::http::response_recorder appended;
    appended.serve(srv, append);
    println("{} offset {}", appended.status(), appended.header("Upload-Offset"));
}
```

Output:

```text
201 offset 5
204 offset 11
```

## See also

- [upload_options](../upload_options.md)
- [uploads](README.md)
