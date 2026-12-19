[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [policy](README.md)

# sgcl::net::mta_sts::policy::to_string

```cpp
string to_string() const;
```

The policy file's text to publish: `version: STSv1`, `mode:`, an `mx:` per pattern and `max_age:` in whole seconds,
each line ending in CRLF. `domain`, `id` and `fetched` are not in the file.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the patterns.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::mta_sts::policy p("version: STSv1\nmode: none\nmax_age: 0\n");
    print("{}", p.to_string().replace("\r\n", "\n"));
}
```

Output:

```text
version: STSv1
mode: none
max_age: 0
```

## See also

- [parse](parse.md), [serve](../serve.md)
- [policy](README.md)
