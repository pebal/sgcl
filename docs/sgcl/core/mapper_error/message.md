[sgcl](../../README.md) › [core](../README.md) › [mapper_error](README.md)

# sgcl::mapper_error::message

```cpp
string message() const;
```

Returns the error as a text: the entry's name, `: `, and the setter's words for a refusal with words, else the
reason in English — `no such entry`, `the entry has no setter`, `the entry has no getter`, `not a value of the
entry's type`, `out of the entry's range`, `refused`, `the entry's type has no text`.

The entry's name, which may come from the input (a key, a column), and the setter's words go in escaped: valid UTF-8
is kept as it is, and what a terminal or a log would act on — the C0 controls, DEL, the C1 controls, U+2028 and
U+2029, the controls of bidirectional text — and bytes that are not UTF-8 are written as `\xHH`, each byte in two
upper-case hex digits.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the name and the words.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    int64_t id = 0;
};

int main() {
    auto view = mapper_view<user>({{"id", &user::id}});
    auto m = mapper(view, {});
    user u;
    println(m.set(u, "id", 7).error().message());
    println(m.get<uint8_t>(user{300}, "id").error().message());
}
```

Output:

```text
id: the entry has no setter
id: out of the entry's range
```

## See also

- [why](why.md), [field](field.md), [detail](detail.md)
- [sgcl::mapper_error](README.md)
