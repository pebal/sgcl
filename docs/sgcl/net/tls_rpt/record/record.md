[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md) › [record](README.md)

# sgcl::net::tls_rpt::record::record

```cpp
record() = default;                        // (1)
explicit record(string_view text);         // (2)
template<size_t N>
explicit record(const char (&text)[N]);    // (3)
record(std::nullptr_t) = delete;           // (4)
```

1. A record of no destination.
2. The record a literal spells, as [parse](parse.md) reads it; what parse refuses is thrown (DESIGN 234). The text is
   given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a `char*` or a `const char*` up to its NUL. It is read where it lies and not kept: the fields hold
   copies of its parts.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Deleted: `net::tls_rpt::record(nullptr)` does not compile, nor does `net::tls_rpt::record(0)`, which would
   otherwise reach the text's view.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the record's text |

## Complexity

- (1) Constant.
- (2–3) Linear in the text.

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
    net::tls_rpt::record r("v=TLSRPTv1;rua=mailto:r@example.com");
    println("{}", r.rua[0]);
}
```

Output:

```text
mailto:r@example.com
```

## See also

- [parse](parse.md)
- [record](README.md)
