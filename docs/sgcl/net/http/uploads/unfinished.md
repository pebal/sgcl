[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [uploads](README.md)

# sgcl::net::http::uploads::unfinished

```cpp
size_t unfinished() const noexcept;
```

Returns how many uploads are unfinished now: created, neither complete nor cancelled nor expired. The count
`max_uploads` bounds.

## Parameters

None.

## Return value

The count.

## Complexity

Constant, under the store's lock.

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
    for (const char* length : {"100", "200"}) {
        auto req = net::http::test_request("POST", "/uploads/");
        req.set_header("Tus-Resumable", "1.0.0");
        req.set_header("Upload-Length", length);
        net::http::response_recorder rec;
        rec.serve(srv, req);
    }
    println("{}", up.unfinished());
}
```

Output:

```text
2
```

## See also

- [uploads](README.md)
