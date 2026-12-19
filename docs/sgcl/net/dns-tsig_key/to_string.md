[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::to_string

```cpp
crypto::secret_text to_string() const;
```

BIND's clause of the key, its secret in base64: what `tsig-keygen` prints, for `named.conf`, `nsupdate -k` or
[parse](parse.md). Anyone with the text holds the key, so it comes back as a
[crypto::secret_text](../../crypto/secret_text/README.md), not a string: the clause is written straight into the
secret's own storage, sized once to the clause's length, and no other buffer, plain or managed, holds it on the way;
that storage is zeroed when the result goes. A program reads it where it uses it, through
[as_string_view](../../crypto/secret_text/as_string_view.md) (to write it to a file or hand it to
[parse](parse.md)); printed with `{}`, it is `[REDACTED]`. A string made of it, `string(text.as_string_view())`, is
the program's, and nothing zeroes it.

## Parameters

None.

## Return value

The clause.

## Complexity

Linear in the size of the secret: one allocation of the clause's size, no other copy.

## Exceptions

`std::logic_error` when the key is an empty handle (default-constructed), or after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tsig_key key({.name = "update-key.", .secret = crypto::secret_bytes(32)});
    print("{}", key.to_string().as_string_view());
}
```

Output:

```text
key "update-key." {
	algorithm hmac-sha256;
	secret "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=";
};
```

## See also

- [parse](parse.md): the other way
- [tsig_key](README.md)
