[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [headers](README.md)

# sgcl::net::http::headers::get

```cpp
string get(string_view name) const noexcept;
```

Returns the value of the first field named `name`, found in any ASCII case, Go's `Header.Get`. A name that is not
there gives `""`, as a field with an empty value does: [contains](contains.md) tells the two apart. The value is made
into a string of its own; the list is not changed. The name is read where it lies, a
[string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`,
a literal, a `char*` or a `const char*`, each up to its NUL; no string is made of it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the field, in any case |

## Return value

The value of the first field of the name, or `""` when there is none.

## Complexity

Linear in the number of fields, and in the size of the value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::headers h;
    h.add("Accept", "text/html").add("accept", "text/plain").add("X-Empty", "");
    println("[{}] [{}] [{}]", h.get("ACCEPT"), h.get("X-Empty"), h.get("X-Missing"));
}
```

Output:

```text
[text/html] [] []
```

## See also

- [get_all](get_all.md): every value of a name
- [contains](contains.md): whether the name is there at all
- [sgcl::net::http::headers](README.md)
