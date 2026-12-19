[sgcl](../../README.md) › [net](../README.md) › [ip_address](README.md)

# sgcl::net::ip_address::ip_address

```cpp
ip_address() noexcept = default;               // (1)
explicit ip_address(string_view text);         // (2)
template<size_t N>
explicit ip_address(const char (&text)[N]);    // (3)
ip_address(std::nullptr_t) = delete;           // (4)
```

Constructs an address.

1. The empty address, Go's zero `netip.Addr`: `is_valid()` is false, `is_v4()` and `is_v6()` too, and its text is
   `invalid IP`.
2. The address a literal in the program spells: what [parse](parse.md) reads, or `bad_expected_access<io::error>` with
   `parse`'s error. A text from outside the program (a setting, a request) is parsed, and its error is a value. The
   text is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one,
   a `std::string`, a `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Deleted: `net::ip_address(nullptr)` does not compile, nor does `net::ip_address(0)`, which would otherwise reach the
   text's view.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text of the address, as [parse](parse.md) reads it |

## Complexity

- (1) Constant.
- (2–3) Linear in the length of `text`.

## Exceptions

- (1) None.
- (2–3) `bad_expected_access<io::error>` when `text` is not an address; its `error()` is `parse`'s, of the code
  `net::errc::invalid_address`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ip_address none;
    net::ip_address home("127.0.0.1");
    net::ip_address scoped("fe80::1%en0");
    println("{} {} {}", none, home, scoped);

    try {
        net::ip_address wrong("127.1");
    } catch (const bad_expected_access<io::error>& e) {
        println(e.error().message());
    }
}
```

Output:

```text
invalid IP 127.0.0.1 fe80::1%en0
parse IP address 127.1: invalid address
```

## See also

- [parse](parse.md): reads a text from outside the program
- [v4](v4.md), [v6](v6.md): an address of its bytes
- [sgcl::net::ip_address](README.md)
