[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › tsig_key

# sgcl::net::dns::tsig_key

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        class tsig_key {
        public:
            struct fields;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::tsig_key` is a TSIG key (RFC 8945): its name, its [algorithm](../dns-tsig_algorithm.md) and the
secret it shares with a server, as `tsig-keygen` makes it and `named.conf` and `nsupdate -k` hold it. It signs a
[send_update](../dns/send_update.md) and is what a [name_server](../dns-name_server/README.md) requires of the updates
and the transfers it takes (`update_keys`, `transfer_keys`) and of a secondary's transfers
([secondary_options](../dns-name_server-secondary_options.md)`::key`).

## Rules

- A handle of one word: copies share the key, and a moved-from key is the same key, a move of the word being a copy.
  The secret lives outside the managed heap and is zeroed by [close](close.md), the end of the key's work, for every
  copy; [to_string](to_string.md) writes it out, for a server's configuration, as a
  [crypto::secret_text](../../crypto/secret_text/README.md), zeroed in its turn when it goes. A key takes part in the
  atomics by its word ([atomic](../../core/atomic-handle/README.md)), compared by identity.
- **The empty handle.** A default-constructed key holds none (`!key`): `operator bool` and `==` work on it, and every
  other operation throws `std::logic_error` ("sgcl::net::dns::tsig_key: an operation on an empty handle
  (default-constructed)") at the call. A key is given to it by an assignment. Where the library keeps a key, an empty
  one is refused, never taken as no key: [send_update](../dns/send_update.md) throws `std::invalid_argument` at the
  call, and [put_secondary](../dns-name_server/put_secondary.md) and a [serve](../dns-name_server/serve.md) with one
  among `update_keys` or `transfer_keys` answer `EINVAL`, before anything is sent.
- The name is a domain name of visible ASCII, without `"` or `\`, so that BIND's clause reads it back.

## How it works

A signed message carries a TSIG record: an HMAC under the key over the request's MAC (for an answer), the message
with its original id and its record count less the TSIG, and the TSIG's variables — the key's name, the algorithm,
the time signed and a fudge of 300 s; one pass of the HMAC over the message, about 0.85 µs to sign an answer of 300
bytes and verify it. A zone transfer chains the MACs of its messages; up to 99 unsigned messages between two signed
ones are taken (RFC 8945 §5.3.1), each fed into the next signed one's MAC as it comes, nothing of it kept, the first
and the last message signed.

Every operation reaches the key through the handle's one word, its test for an empty handle one comparison of that word
with null; the throw is a call out of line. The state adds one word for [close](close.md): a use of the secret publishes
the state on its own thread and clears it as it ends, one atomic store each, with no allocation once its thread has a
block: a thread's first use of a key makes that block (336 bytes of plain memory on arm64, never freed, handed to a
later thread when its thread ends; the costs as [jose::jwk](../../crypto/jose-jwk/README.md) gives them).

## Member types

| Type | Definition |
|---|---|
| [fields](../dns-tsig_key-fields.md) | the name, the algorithm and the secret a key is made of |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](dns-tsig_key.md) | an empty handle, a key of fields or of text, or a copy that shares one |
| `operator=` | the handle of another key |
| [parse](parse.md) | a key of BIND's clause or `nsupdate -y`'s text, into an `expected` (static) |
| [generate](generate.md) | a new key of random bytes, `tsig-keygen` (static) |
| [name](name.md) | the key's name |
| [algorithm](algorithm.md) | the key's algorithm |
| [to_string](to_string.md) | BIND's clause, secret included, as a secret text |
| [close](close.md) | the end of the key's work: its secret zeroed, for every copy |
| [operator bool](operator_bool.md) | whether it is a key |
| [operator==](operator_cmp.md) | whether two handles are the same key |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tsig_key key(R"(
        key "update-key." {
            algorithm hmac-sha256;
            secret "c2VjcmV0IG9mIDMyIGJ5dGVzLCBpbiBiYXNlNjQgIQ==";
        };
    )");
    println("{} {}", key.name(), key.algorithm() == net::dns::tsig_algorithm::hmac_sha256);
}
```

Output:

```text
update-key. true
```

## See also

- [send_update, async_send_update](../dns/send_update.md)
- [name_server](../dns-name_server/README.md): `update_keys`, `transfer_keys`
- [sgcl::net::dns](../dns/README.md)
