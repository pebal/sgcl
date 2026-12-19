[sgcl](../../README.md) › [net](../README.md) › [ip_set](README.md)

# sgcl::net::ip_set::ip_set

```cpp
ip_set();                                               // (1)
ip_set(std::initializer_list<ip_network> networks);     // (2)
explicit ip_set(const vector<ip_network>& networks);    // (3)
explicit ip_set(string_view text);                      // (4)
template<size_t N>
explicit ip_set(const char (&text)[N]);                 // (5)
ip_set(std::nullptr_t) = delete;                        // (6)
```

1. The empty set.
- (2–3) The addresses of the networks, as [add](add.md) adds them one after another; an empty network adds none.
4. The set a literal spells, as [parse](parse.md) reads it (DESIGN 234): text the program itself wrote; input is
   parsed. The text is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a
   piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL.
5. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (4), so an
   array never decays to a pointer read to its NUL.
6. Deleted: `net::ip_set(nullptr)` does not compile, nor does `net::ip_set(0)`, which would otherwise reach the text's
   view.

## Parameters

| Parameter | Description |
|---|---|
| `networks` | the networks |
| `text` | networks and addresses parted by commas or blanks |

## Complexity

- (1) Constant.
- (2–5) Linear in the networks, each in 32 or 128 steps at most.

## Exceptions

- (1–3) None.
- (4–5) `bad_expected_access<io::error>` with [parse](parse.md)'s error.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_set private_v4 = {net::ip_network("10.0.0.0/8"), net::ip_network("172.16.0.0/12"),
                              net::ip_network("192.168.0.0/16")};
    net::ip_set same("10.0.0.0/8, 172.16.0.0/12 192.168.0.0/16");
    println("{}", private_v4 == same);
    println("{}", net::ip_set().empty());
}
```

Output:

```text
true
true
```

## See also

- [parse](parse.md)
- [add](add.md)
- [ip_set](README.md)
