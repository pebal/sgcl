[sgcl](../../README.md) › [encoding](../README.md) › [yaml](README.md)

# sgcl::encoding::yaml::to_json

```cpp
json to_json() const noexcept;
```

The node as [json](../json/README.md): the kinds as they are, `.inf` and `.nan` null, tags dropped. A decimal
integer no `int64_t` or `uint64_t` holds keeps its exact digits (a number kept as text, as
[json::parse](../json/parse.md) keeps one); one of `0x` or `0o` past 64 bits is its nearest double (null past a
double's range, as `.inf`). A mapping's key that is not a string is its decimal when it is an integer (`0x10` is
`"16"`, as a `map<int, T>` reads it; one of `0x` or `0o` past 64 bits its value in `0x`, without leading zeros and
with lower-case digits), its flow form when it is a collection (`[a, b]`), its YAML text otherwise (`true`). Two
keys of one mapping that become one JSON key (`1` and `'1'`) leave the last; [settings](../settings/README.md)
refuses them.

## Parameters

None.

## Return value

The JSON value.

## Complexity

Linear in the size of the node.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::yaml config = encoding::yaml::parse(R"(
server:
  host: example.com
  port: 8080
  tls: true
paths: [/a, /b]
)").value();
    println(config.to_json().to_string());
}
```

Output:

```text
{"server":{"host":"example.com","port":8080,"tls":true},"paths":["/a","/b"]}
```

## See also

- [from_json](from_json.md)
- [sgcl::encoding::yaml](README.md)
