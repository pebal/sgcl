[sgcl](../../README.md) › [encoding](../README.md) › [json_path](README.md)

# sgcl::encoding::json_path::json_path

```cpp
json_path() noexcept;                       // (1)
explicit json_path(const string& query);    // (2)
```

1. The query `$`, which selects the value itself.
2. The query [parse](parse.md) compiles: for a query the program itself writes, a literal; one from outside is parsed.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `query` | a query of RFC 9535 |

## Complexity

Linear in the size of the query.

## Exceptions

- (2) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` when the text is not a query.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::json::parse(R"([10, 20, 30])").value();
    println("{} {}", encoding::json_path().select(doc).size(), encoding::json_path("$[1:]").select(doc).size());
}
```

Output:

```text
1 2
```

## See also

- [parse](parse.md)
- [sgcl::encoding::json_path](README.md)
