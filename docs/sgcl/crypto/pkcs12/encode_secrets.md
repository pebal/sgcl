[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::encode_secrets

```cpp
static vector<byte> encode_secrets(span<const secret_entry> secrets, span<const byte> password);    // (1)
static vector<byte> encode_secrets(span<const secret_entry> secrets, span<const byte> password,     // (2)
                                   const options& o);
```

A store of secret keys as Java's keytool writes one, which `KeyStore.getInstance("PKCS12")` and keytool read: each
secret a secretBag of a PrivateKeyInfo { algorithm, value } under PBES2 (PBKDF2-HMAC-SHA-256, AES-256-CBC, a random
salt and IV), with a friendlyName (the alias) and a localKeyID; a MAC of HMAC-SHA-256 over all of them.

- (1) The iterations of `options`' default, 2048.
- (2) `o.iterations` for every derivation (each secret's and the MAC's); the other fields are not used.

## How it works

Each secret's PrivateKeyInfo is written straight into plain memory and encrypted where it lies; only ciphertext and
names reach the managed bytes of the file. A derivation of `o.iterations` per secret and one for the MAC: the cost is
theirs, linear in the number of secrets.

## Parameters

| Parameter | Description |
|---|---|
| `secrets` | the entries ([secret_entry](../pkcs12-secret_entry.md)): an alias, an algorithm's OID, the key's bytes |
| `password` | the store's password, its bytes as given (Java takes its characters as UTF-8; keytool asks for six or more) |
| `o` | (2) `iterations` |

## Return value

The file.

## Complexity

`o.iterations` derivations per secret and one for the MAC, and linear in the secrets' sizes.

## Exceptions

`std::invalid_argument` for no entry, an algorithm that is not a dotted OID, or iterations of 0.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto aes = crypto::random::secret(32);
    crypto::pkcs12::secret_entry entries[] = {
        {.name = "payments", .algorithm = "2.16.840.1.101.3.4.1", .value = aes.clone()},
    };
    const crypto::secret_text password("changeit");
    auto file = crypto::pkcs12::encode_secrets(entries, password.as_span());

    auto store = crypto::pkcs12::parse(file, password.as_span());
    println("{} {} {}", store->secret_count(), store->secret_name(0), store->secret_algorithm(0));
    auto key = store->secret("payments");
    println("{}", key && *key == aes);
}
```

Output:

```text
1 payments 2.16.840.1.101.3.4.1
true
```

## See also

- [secret](secret.md): the secrets read back
- [encode](encode.md): a file of a key and its chain
- [sgcl::crypto::pkcs12](README.md)
