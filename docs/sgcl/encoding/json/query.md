[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::query

```cpp
expected<vector<json>, error> query(const string& path) const noexcept;
```

The values a JSONPath query ([RFC 9535](https://www.rfc-editor.org/rfc/rfc9535)) selects in this value, in the
query's order: `$.store.book[?@.price < 10].title`. The query is compiled at each call; one that runs over many values
is compiled once as a [json_path](../json_path/README.md), whose [nodes](../json_path/select.md) also give the
normalized path of each value.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the query, `$` and its segments |

## Return value

The values, none when nothing matches, or the [error](../error/README.md) of a query that is not one, at its offset in
the query ([json_path::parse](../json_path/parse.md)).

## Complexity

Linear in the size of the query, and for each segment in the nodes it selects; a filter runs its expression for each
child.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::json::parse(R"({"store": {"book": [
        {"title": "Sayings of the Century", "price": 8.95},
        {"title": "Sword of Honour", "price": 12.99},
        {"title": "Moby Dick", "price": 8.99}]}})").value();
    auto titles = doc.query("$.store.book[?@.price < 10].title").value();
    for (const auto& title : titles) {
        println(title.to_string());
    }
    println(doc.query("$.store.book[?@.price <]").error().message());
}
```

Output:

```text
"Sayings of the Century"
"Moby Dick"
offset 23: expected a literal, a query or a function
```

## See also

- [json_path](../json_path/README.md): a query compiled once
- [at_path](at_path.md): one value at a JSON Pointer
- [sgcl::encoding::json](README.md)
