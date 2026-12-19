[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::erase

```cpp
json erase(string_view key) const noexcept;                      // (1)
json erase(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

A new value: the object without the member under `key`, the others in their order. When there is no such member,
or the value is not an object, this value itself. This value stays as it was.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key of the member to leave out |

## Return value

The object without the member, or this value.

## Complexity

Linear in the number of members, which are copied as handles.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json user = encoding::json::parse(R"({"name": "Ala", "password": "x", "age": 30})");
    auto shown = user.erase("password");
    println(shown.to_string());
    println(user.to_string());
    println(shown.erase("password") == shown);
}
```

Output:

```text
{"name":"Ala","age":30}
{"name":"Ala","password":"x","age":30}
true
```

## See also

- [set](set.md): the object with a member set
- [sgcl::encoding::json](README.md)
