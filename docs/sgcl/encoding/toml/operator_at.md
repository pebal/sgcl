[sgcl](../../README.md) › [encoding](../README.md) › [toml](README.md)

# sgcl::encoding::toml::operator[]

```cpp
toml operator[](size_t index) const noexcept;       // (1)
toml operator[](string_view key) const noexcept;    // (2)
template<class N>
requires std::same_as<N, std::nullptr_t>
toml operator[](N) const = delete;                  // (3)
```

A value inside, a copy of the handle; an empty table when there is none (and for a value of another kind), so
lookups chain: `t["server"]["port"]`.

1. An array's element at the index; an empty table past the end. A literal `0` is the index.
2. A table's value of the key, given as a [string_view](../../core/aliases.md), which every text converts to: a
   string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*` up to its NUL. A value of a
   document has no view: its text is given as its `as_string()`, `t[name.as_string()]`.
3. Deleted: `t[nullptr]` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `index` | the place |
| `key` | the key |

## Return value

The value, or an empty table.

## Complexity

Linear in the members of a table; constant for an array.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::toml config = encoding::toml::parse(R"(
title = "app"

[server]
host = "example.com"
port = 8080
started = 2026-10-06T09:30:00+02:00

[[route]]
path = "/a"

[[route]]
path = "/b"
)").value();
    println(config["server"]["port"].as_int(0));
    println(config["route"][1]["path"].as_string());
    println(config["missing"]["deeper"].empty());
}
```

Output:

```text
8080
/b
true
```

## See also

- [contains](contains.md)
- [sgcl::encoding::toml](README.md)
