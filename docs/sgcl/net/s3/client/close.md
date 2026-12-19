[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::close

```cpp
void close() noexcept;
```

Ends the client's work: the bytes of its [credentials](../../sigv4/credentials/README.md)' secret and session token
are zeroed and freed, for this handle and every copy of it. When no request is being signed, that happens at once;
when one is on another thread, its signature does it as it ends. `close()` never waits for it. A second call, from
any copy, does nothing. The [credentials](../../http/credentials.md) of the HTTP client in its
[options](../options.md) go the same way, by a request copying them on another thread as that copy ends when one does;
they never answer a 401 here, every request carrying its signature, but a client of the program that shares the pool
and holds the same credentials loses the protection space it kept for them and answers its next 401 again: one more
round trip.

After it every operation answers an [error](../error/README.md) whose transport error is `io::errc::closed` ("the
client is closed"), before any request is sent, and so do [presign_get](presign_get.md) and
[presign_put](presign_put.md). A request already sent goes on to its end: an aws-chunked body signs its chunks with
the key derived for it.

Without `close()` the secret is zeroed when the collector takes the state after the last copy goes, which may be long
after its last use: a program calls `close()` where the client's work ends.

## How it works

The client's state adds one word, the mark of its end. A signature publishes the state in its thread's block and clears
it as it ends: one atomic store each, on the signing thread, with no allocation once its thread has a block: a thread's
first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a later thread when its
thread ends; the costs as [jose::jwk](../../../crypto/jose-jwk/README.md) gives them). `close()` takes no lock and waits
for no request: it sets the mark and looks at the block of every thread that uses keys, and the secret is zeroed and
freed by the calling thread or, when a signature still runs, by the last one as it ends. It allocates nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the threads that use keys at once and in the protection spaces of the HTTP client's pool (256 at most),
and the zeroing of the secret.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::client s3("http://127.0.0.1:9000", {.credentials = {"minio", "minio123"}});
    auto copy = s3;

    s3.close();
    println("{}", copy.presign_get("photos", "a.txt").error().message());
    println("{}", copy.get("photos", "a.txt").error().message());
    copy.close();  // closed already: nothing more
}
```

Output:

```text
s3 presign_get the client is closed: stream closed
s3 the client is closed: stream closed
```

## See also

- [credentials](../../sigv4/credentials/README.md)
- [sgcl::net::s3::client](README.md)
