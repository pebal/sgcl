[sgcl](../../README.md) › [net](../README.md) › [query_params](README.md)

# sgcl::net::query_params::query_params

```cpp
query_params() noexcept = default;               // (1)
explicit query_params(string_view text);         // (2)
template<size_t N>
explicit query_params(const char (&text)[N]);    // (3)
query_params(std::nullptr_t) = delete;           // (4)
query_params(const query_params& other);         // (5)
query_params(query_params&& other) noexcept;     // (6)
```

Constructs a list of pairs.

1. An empty list.
2. The pairs a literal in the program spells: what [parse](parse.md) reads, or `bad_expected_access<io::error>` with
   `parse`'s error. `parse` stays for a text from outside the program. The text is given as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Deleted: `net::query_params(nullptr)` does not compile, nor does `net::query_params(0)`, which would otherwise reach
   the text's view.
5. A copy of the pairs of `other`, a list of its own.
6. The pairs of `other`, which is left empty, as a [vector](../../core/vector/README.md) moved from is; the assignments copy
   and move the same way.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the query or the form body, with a leading `?` or without it |
| `other` | the list to copy or move from |

## Complexity

- (1) Constant.
- (2–3) Linear in the length of `text`.
- (5) Linear in the length of the pairs.
- (6) Constant.

## Exceptions

- (1), (5), (6) None.
- (2–3) `bad_expected_access<io::error>` when `text` is past [the limit](README.md#rules) of 512 MiB, or its
  pairs would be written past it; its `error()` is `parse`'s, of the code `net::errc::invalid_url`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::query_params none;
    net::query_params defaults("lang=pl&page=1");
    println("{} {}", none.size(), defaults.to_string());
}
```

Output:

```text
0 lang=pl&page=1
```

## See also

- [parse](parse.md): reads a text from outside the program
- [sgcl::net::query_params](README.md)
