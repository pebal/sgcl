[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::part

```cpp
optional<structured_append> part() const;
```

The symbol's place in a structured append: a message too long for one symbol spread over up to 16, each read on its
own. The [structured_append](../structured_append.md) says its position from 0, the count of the sequence and the
parity byte that ties the sequence together, in decimal. A program joins a sequence itself: the symbols of one id
in the order of their index, their [data](data.md) one after another. [encode](encode.md) writes no structured
append.

## Parameters

None.

## Return value

The structured append, or `nullopt` for a symbol not in a sequence.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

// the message of a sequence: its symbols in the order of their index
string joined(const vector<codec::qr>& symbols) {
    string out;
    for (uint32_t index = 0;; ++index) {
        bool found = false;
        for (const codec::qr& s : symbols) {
            optional<codec::structured_append> p = s.part();
            if (p && p->index == index) {
                out = out + s.text();
                found = true;
            }
        }
        if (!found) {
            return out;
        }
    }
}

int main() {
    vector<codec::qr> symbols = codec::qr::read_all(codec::qr::encode("one symbol")->to_image());
    println("{}", symbols[0].part().has_value());
    println("[{}]", joined(symbols));
}
```

Output:

```text
false
[]
```

## See also

- [structured_append](../structured_append.md)
- [sgcl::codec::qr](README.md)
