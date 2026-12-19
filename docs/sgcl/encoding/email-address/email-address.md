[sgcl](../../README.md) › [encoding](../README.md) › [email](../email/README.md) › [address](README.md)

# sgcl::encoding::email::address::address

```cpp
address() noexcept;                                          // (1)
explicit address(string_view text);                          // (2)
template<size_t N>
explicit address(const char (&text)[N]);                     // (3)
address(std::nullptr_t) = delete;                            // (4)
address(const string& name, const string& addr) noexcept;    // (5)
```

1. An empty address: no name, no addr-spec.
2. The address read from text, as [parse](parse.md) reads it: `"Alice <alice@example.com>"`, `"alice@example.com"`.
   The text is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of
   one, a `std::string`, a `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so
   an array never decays to a pointer read to its NUL.
4. Deleted: `email::address(nullptr)` does not compile, nor does `email::address(0)`, which would otherwise reach the
   text's view.
5. The name (any text, empty for none) and the addr-spec as given, unchecked.

## Parameters

| Parameter | Description |
|---|---|
| `text` | an address as RFC 5322 writes one |
| `name` | the display name |
| `addr` | the addr-spec |

## Complexity

Linear in the size of the text.

## Exceptions

- (1), (5) None.
- (2–3) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` when `text` is not one
  address; its `error()` is the one [parse](parse.md) returns for the text.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::email::address a("Bob <bob@example.org>");
    encoding::email::address b("Bob", "bob@example.org");
    println("{} {}", a == b, encoding::email::address().addr().empty());
    try {
        encoding::email::address bad("Bob <bob@");
    } catch (const bad_expected_access<encoding::error>& e) {
        println(e.error().message());
    }
}
```

Output:

```text
true true
offset 9: invalid address
```

## See also

- [parse](parse.md)
- [address](README.md)
