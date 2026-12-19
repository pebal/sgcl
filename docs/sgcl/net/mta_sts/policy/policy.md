[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [policy](README.md)

# sgcl::net::mta_sts::policy::policy

```cpp
policy() = default;                        // (1)
explicit policy(string_view text);         // (2)
template<size_t N>
explicit policy(const char (&text)[N]);    // (3)
policy(std::nullptr_t) = delete;           // (4)
```

1. A policy of mode `none`, no pattern, no lifetime.
2. The policy a literal spells, as [parse](parse.md) reads it; what parse refuses is thrown (DESIGN 234). The text is
   given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Deleted: `net::mta_sts::policy(nullptr)` does not compile, nor does `net::mta_sts::policy(0)`, which would otherwise
   reach the text's view.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the policy file's text |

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
    net::mta_sts::policy p("version: STSv1\nmode: enforce\nmx: mx.example.com\nmax_age: 86400\n");
    int64_t seconds = p.max_age.milliseconds() / 1000;
    println("{} {} {}", net::mta_sts::to_string(p.mode), p.mx.size(), seconds);
}
```

Output:

```text
enforce 1 86400
```

## See also

- [parse](parse.md)
- [policy](README.md)
