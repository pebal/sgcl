[sgcl](../../README.md) › [slog](../README.md) › [value](README.md)

# sgcl::slog::value::value

```cpp
value() noexcept = default;                       // (1)
template<class T>
value(const T& v, const mapper_view<T>& view);    // (2)
```

1. Constructs a value of kind `null`, what an absent value reads as: `<nil>` in [text](text.md), `null` in
   [json](json.md). The values a handler reads are made by the module, views of a record.
2. A value of the program through a [view](../../core/mapper_view/README.md) of its type, given as an argument of a
   call — `log.info("saved", "user", slog::value(u, public_view))` — or read by a handler: a group of the view's
   readable entries, a computed one by its getter, every `T` the value reaches through the view too; a view of
   one value (its unnamed entry alone) gives that value's text. The value and the view are read during the call;
   a logger's attributes kept by `with` keep their copy. A getter, a value form, a `to_text` or a `describe` that
   changes the value while it is written ends it with an error text in the line
   ([the kinds of values](../README.md#the-kinds-of-values)).

## Parameters

| Parameter | Description |
|---|---|
| `v` | (2) the value of the program |
| `view` | (2) the view it is written through |

## Complexity

Constant.

## Exceptions

- (1) None.
- (2) What a getter of the view throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::value v;
    println("{} {} {}", v.type() == slog::value::kind::null, v.text(), v.json());
}
```

Output:

```text
true <nil> null
```

A value through a view, a password left out:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

struct login {
    string user;
    string password;
    int attempts = 0;

    void describe(field_list& f) {
        f.add("user", user);
        f.add("password", password);
        f.add("attempts", attempts);
    }
};

int main() {
    auto shown = mapper_view<login>({
        {"user", &login::user},
        {"tries", [](const login& l) { return l.attempts + 1; }},
    });
    login l{"ala", "secret", 2};
    slog::value v(l, shown);
    println(v.json());
    println(v.text());
}
```

Output:

```text
{"user":"ala","tries":3}
[user=ala tries=3]
```

## See also

- [type](type.md)
- [sgcl::slog::value](README.md)
