[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [object](README.md)

# sgcl::net::s3::object::body

```cpp
io::reader body() const noexcept;
```

The body as a stream, read as it comes from the connection: of a range, the range's bytes. Read to its end, the
connection goes back to the client's pool. Got with [get_options](../get_options.md)`::verify_checksum`, the read
that reaches the end is an error (`EBADMSG`) when the bytes do not have the [checksum](../checksum.md) the object
was written with.

## Parameters

None.

## Return value

The reader.

## Complexity

Constant.

## Exceptions

None.

## Notes

With `verify_checksum` the stream is the body's own, summed on the way: a read goes on into the body's read with the
reader's own memory — the caller's, on the calling thread, or a task's slice — and the sum is taken over what it gave
there, with no copy. Only a read that asked for bytes and got 0 ends the body and checks the sum; a read into an
empty buffer reads nothing and does not end the check. Whether a read on the calling thread goes through io's
[bounce](../../../io/reader/read.md#how-it-works) is the body's own answer, so the reads io derives (`read_all`,
`read_full`, `copy_to`) cost what they cost over the body unchecked.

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
    auto o = s3.get("photos", "a.txt").value();
    println("{}", o.body().read_all_text().value());
}
```

Output:

```text
hello
```

## See also

- [object](README.md)
