[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [public_key](README.md)

# sgcl::net::ssh::public_key::public_key

```cpp
public_key() noexcept;                         // (1)
explicit public_key(string_view text);         // (2)
template<size_t N>
explicit public_key(const char (&text)[N]);    // (3)
public_key(std::nullptr_t) = delete;           // (4)
public_key(const public_key&) = default;       // (5), implicitly declared
```

1. An empty key: `operator bool` is `false`, and it equals no key but another empty one.
2. The key of a line, as [parse](parse.md) reads it; a text that is not one is `std::invalid_argument`. The text is
   given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a `char*` or a `const char*` up to its NUL. It is read where it lies and not kept.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Deleted: `net::ssh::public_key(nullptr)` does not compile, nor does `net::ssh::public_key(0)`, which would otherwise
   reach the text's view.
5. A copy.

## Parameters

| Parameter | Description |
|---|---|
| `text` | an authorized_keys or .pub line |

## Complexity

- (1, 5) Constant.
- (2–3) Linear in the text.

## Exceptions

- (1, 5) None.
- (2–3) `std::invalid_argument` for a text that is not a key's line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::public_key none;
    net::ssh::public_key key(
        "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIO7ky0DPyKt2to+tNXhrGYihNJR5UIxJ5QQifpYnXOMl"
        " test-ed25519");
    println("{} {}", (bool)none, key.comment());
}
```

Output:

```text
false test-ed25519
```

## See also

- [parse](parse.md)
- [sgcl::net::ssh::public_key](README.md)
