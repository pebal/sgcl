[sgcl](../README.md) › [crypto](README.md) › [bcrypt](bcrypt/README.md)

# sgcl::crypto::bcrypt::limits

```cpp
#include <sgcl/crypto/bcrypt.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class bcrypt {
    public:
        struct limits {
            int max_cost = 31;
        };
    };
}
```

The most a stored hash may make [verify](bcrypt/verify.md) spend. A hash carries its own cost, and verify runs
2^cost rounds of it: a hash from a user (an import of another system's hashes, an uploaded `htpasswd` file) can ask
for cost 31, which holds a core for days. A program that verifies hashes it did not make itself sets the cost its own
hashes use; a hash that asks more is `errc::unsupported`, refused before a round is run.

The default is the format's own cap, 31: a call without limits tries every hash the format takes, as Go's
`bcrypt.CompareHashAndPassword` does.

## Member objects

| Member | Description |
|---|---|
| `max_cost` | the largest cost a hash may have; 31 by default, and below 4 nothing is verified |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a hash of cost 31: 2^31 rounds
    string greedy = "$2b$31$CCCCCCCCCCCCCCCCCCCCC.E5YPO9kmyuRGyh0XouQYb4YMJKvyOeW";
    auto r = crypto::bcrypt::verify(crypto::secret_text("U*U").as_span(), greedy, {.max_cost = 12});
    println("{}", r.error().message());
}
```

Output:

```text
sgcl::crypto::bcrypt: a cost past the limit verify was given
```

## See also

- [verify](bcrypt/verify.md): what takes them
- [bcrypt](bcrypt/README.md)
