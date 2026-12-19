[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [authentication_results](README.md)

# sgcl::net::smtp::authentication_results::authentication_results

```cpp
authentication_results() = default;                         // (1)
explicit authentication_results(string_view value);         // (2)
template<size_t N>
explicit authentication_results(const char (&value)[N]);    // (3)
authentication_results(std::nullptr_t) = delete;            // (4)
```

1. No receiver and no results.
2. The value a literal spells, as [parse](parse.md) reads it; what parse refuses is thrown (DESIGN 234). The value is
   given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a `char*` or a `const char*` up to its NUL. It is read where it lies and not kept: the fields hold
   copies of its parts.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Deleted: `net::smtp::authentication_results(nullptr)` does not compile, nor does
   `net::smtp::authentication_results(0)`, which would otherwise reach the value's view.

## Parameters

| Parameter | Description |
|---|---|
| `value` | a field's value |

## Complexity

- (1) Constant.
- (2–3) Linear in the value.

## Exceptions

- (1) None.
- (2–3) `bad_expected_access<io::error>` with [parse](parse.md)'s error.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::smtp::authentication_results ar("mx.example.org; spf=pass smtp.mailfrom=example.com");
    println("{} {}", ar.authserv_id, ar.results[0].method);
}
```

Output:

```text
mx.example.org spf
```

## See also

- [parse](parse.md)
- [authentication_results](README.md)
