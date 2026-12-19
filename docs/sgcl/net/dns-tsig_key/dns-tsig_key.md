[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::tsig_key

```cpp
tsig_key() noexcept;                         // (1)
explicit tsig_key(fields f);                 // (2)
explicit tsig_key(string_view text);         // (3)
template<size_t N>
explicit tsig_key(const char (&text)[N]);    // (4)
tsig_key(std::nullptr_t) = delete;           // (5)
tsig_key(const tsig_key&) noexcept;          // (6), implicitly declared
```

1. An empty handle: `operator bool` is false, and every other operation but `==` throws `std::logic_error`
   ([the empty handle](README.md#rules)); a key is given to it by an assignment.
2. A key of its [fields](../dns-tsig_key-fields.md): the name, the algorithm, the secret, which is moved out of `f`.
3. `parse(text).value()`: a key of BIND's clause or `nsupdate -y`'s text that the program vouches for
   ([parse](parse.md)). The text is read where it lies and not kept, as [parse](parse.md) reads it: given as a
   [string_view](../../core/aliases.md), which every text converts to, the secret decoded from it straight into
   zeroing storage, from which the key copies it; no other copy of its text or bytes is made.
4. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (3), so an
   array never decays to a pointer read to its NUL.
5. Deleted: `net::dns::tsig_key(nullptr)` does not compile, nor does `net::dns::tsig_key(0)`, which would otherwise
   reach the text's view.
6. The same key: a copy of the handle. A move copies it too: a moved-from key is the same key.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the name, the algorithm, the secret |
| `text` | BIND's clause or `[alg:]name:secret` |

## Complexity

Linear in the size of the secret.

## Exceptions

- (2) `invalid_argument` for a name that is not a domain name (or holds a byte outside visible ASCII, `"` or `\`), an
  empty secret.
- (3–4) `bad_expected_access` of the [parse](parse.md) error for a text that does not read.
- (1, 6) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::tsig_key none;
    println("{}", bool(none));
    try {
        net::dns::tsig_key bad({.name = "update-key.", .secret = crypto::secret_bytes()});
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
false
sgcl::net::dns::tsig_key: an empty secret
```

## See also

- [parse](parse.md)
- [generate](generate.md)
- [tsig_key](README.md)
