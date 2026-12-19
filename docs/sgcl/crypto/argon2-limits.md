[sgcl](../README.md) › [crypto](README.md) › [argon2](argon2/README.md)

# sgcl::crypto::argon2::limits

```cpp
#include <sgcl/crypto/argon2.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class argon2 {
    public:
        struct limits {
            uint32_t max_memory = 256u * 1024;
            uint32_t max_iterations = 10;
            uint32_t max_parallelism = 255;
        };
    };
}
```

The most a stored PHC string may make [verify](argon2/verify.md) spend. A string carries its own costs, and verify
computes the hash with them: a string from a user (an import of another system's hashes, a tenant's own, an uploaded
file) can ask what the format allows, 4 GiB of memory and 2^16 passes, which holds a core for hours. A string that
asks more than the limits is `errc::unsupported`, the message naming the limit (`limits::max_memory`,
`limits::max_iterations`, `limits::max_parallelism`), refused before any memory is taken.

The defaults are the module's cap on a derivation that comes with data, the ones a [verify](argon2/verify.md) without
limits applies: 256 MiB of memory and 10 passes, the memory times the passes one string may make a call spend. What
[generate](argon2/generate.md) makes by default (64 MiB, 3 passes, 4 lanes) verifies under them. A program whose own
hashes ask more raises them for the strings it trusts, up to the format's own caps (4 GiB, 2^16 passes, 255 lanes),
past which no limit lets a string through; one that verifies strings from users sets the costs its own hashes use.
Go's `x/crypto/argon2` has no PHC strings and so no limits; the reference implementation has none either.

## Member objects

| Member | Description |
|---|---|
| `max_memory` | the most memory in KiB, `m`; 262144 (256 MiB) by default, at most the format's 4194304 (4 GiB) |
| `max_iterations` | the most passes over the memory, `t`; 10 by default, at most the format's 65536 |
| `max_parallelism` | the most lanes, `p`; 255 by default, the format's cap |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a string that asks 4 GiB and 65536 passes
    string greedy = "$argon2id$v=19$m=4194304,t=65536,p=1$c29tZXNhbHQ$CTFhFdXPJO1aFaMaO6Mm5c8y7cJHAph8ArZWb2GRPPc";
    crypto::argon2::limits ours{.max_memory = 65536, .max_iterations = 3, .max_parallelism = 4};
    auto r = crypto::argon2::verify(crypto::secret_text("password").as_span(), greedy, {}, ours);
    println("{}", r.error().message());
}
```

Output:

```text
sgcl::crypto::argon2: memory past limits::max_memory
```

## See also

- [verify](argon2/verify.md): what takes them
- [argon2::options](argon2-options.md): the costs a hash is made with
- [argon2](argon2/README.md)
