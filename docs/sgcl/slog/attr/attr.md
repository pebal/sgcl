[sgcl](../../README.md) › [slog](../README.md) › [attr](README.md)

# sgcl::slog::attr::attr

```cpp
attr() noexcept;                            // (1)
template<class V>
attr(string_view key, const V& value);      // (2)
template<class V>
attr(std::nullptr_t, const V&) = delete;    // (3)
```

Makes an attribute of the program's: what a hook of [options](../options.md)`::replace_attr` gives back in a
`decision<slog::attr>::replace(...)`.

1. An attribute with an empty key and a null value, which writes nothing: what `decision<attr>` holds for `allow` and
   `deny`.
2. An attribute that owns a copy of its key and of its value: any value a record takes (a number, a text, a duration,
   an error, a described type made a group of its fields, …), or a group made by [slog::group](../group/README.md),
   whose name the key replaces when it is not empty. The key is given as a [string_view](../../core/aliases.md),
   which every text converts to (a string, a text slice, a literal, a `std::string`), and its characters copied. A
   value read from a record (`a.value()` of the attribute a hook is given), or a group of such values, carries the
   logger's [options](../options.md)`::redact`, and its copy is made with the list's look: a container or a document
   in it holds `[REDACTED]` where a key on the list was. A container the program builds of its own data is copied as
   it is.
3. Deleted: `slog::attr(nullptr, v)` does not compile, nor does `slog::attr(0, v)`, which would otherwise reach the
   key's view through a null pointer.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the attribute's key |
| `value` | its value, copied |

## Complexity

- (1) Constant.
- (2) Linear in the size of the key and of the value's text: one managed object, which holds a short key and value
  whole (`"user"` and `"<hidden>"`); a longer one goes on into managed blocks sized to it.

## Exceptions

- (1) None.
- (2) What the value's `to_text` or `to_string` throws, for a type that makes its text so.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::attr port("port", 8080);
    println("{} {}", port.key(), port.value().json());
    slog::attr tls("tls", slog::group("", "on", true, "version", "1.3"));
    println("{} {}", tls.key(), tls.value().json());
    println("[{}]", slog::attr().key());
}
```

Output:

```text
port 8080
tls {"on":true,"version":"1.3"}
[]
```

## See also

- [options](../options.md): `replace_attr`
- [sgcl::slog::attr](README.md)
