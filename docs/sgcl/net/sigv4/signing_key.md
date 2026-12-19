[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::signing_key

```cpp
crypto::secret<32> signing_key(const crypto::secret_text& secret_key, const time::datetime& day,
                               string_view region, string_view service) noexcept;
```

The key derived for a day, a region and a service: HMAC-SHA256 of `aws4_request` under the chain from `AWS4` and the secret, the day (`YYYYMMDD`, UTC), the region and the service. What signs the strings of a scope beside requests: POST policies of browser uploads, event streams.

## How it works

The secret is read once, where the chain starts, through its view: `AWS4` and its text lie in a
[crypto::secret_bytes](../../crypto/secret_bytes/README.md) of the call — in the object itself, without an
allocation, for a secret of up to 60 bytes (AWS's are 40), past that in one block of plain memory — zeroed as soon
as the first HMAC has read it, before the next step. Every key between the steps is a
[crypto::secret\<32\>](../../crypto/secret/README.md), zeroed when the call returns. Nothing of the secret lands in
a string or in managed memory.

## Parameters

| Parameter | Description |
|---|---|
| `secret_key` | the secret, a [crypto::secret_text](../../crypto/secret_text/README.md) (a literal converts); read in the call and kept nowhere |
| `day` | any time of the day |
| `region` | the region |
| `service` | the service |

## Return value

The key, a [crypto::secret\<32\>](../../crypto/secret/README.md): its 32 bytes held in the object, which is
moved and never copied (a copy is asked for by name, [clone](../../crypto/secret/clone.md)), read through
[bytes](../../crypto/secret/bytes.md), and zeroed when the object goes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/s3.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto day = time::datetime::from_unix(1440892800, time::zone::utc());
    crypto::secret_text secret = "wJalrXUtnFEMI/K7MDENG+bPxRfiCYEXAMPLEKEY";
    auto k = net::sigv4::signing_key(secret, day, "us-east-1", "iam");
    println("{}", encoding::hex::encode(k.bytes()));
}
```

Output:

```text
c4afb1cc5771d871763a393e44b703571b55cc28424d1a5e86da6ed3c154a4b9
```

## See also

- [sign](sign.md)
- [sigv4](README.md)
