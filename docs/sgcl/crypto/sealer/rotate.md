[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::rotate

```cpp
sealer rotate() const;
```

Returns a new set whose primary is a new random key, made now, with an id this set does not hold, and whose other keys
are this set's, the old primary first: what was sealed before still opens, what is sealed from now on is under the new
key. This set is left as it is. A set of keys that are no longer needed sheds them with [retire](retire.md), once
nothing sealed under them is kept.

## Parameters

None.

## Return value

The new set.

## Complexity

Linear in the keys: they are copied into the new set's state.

## Exceptions

- `length_error` when the set holds 1024 keys already: retire some.
- `logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    auto old = keys.seal(string("before").as_span(), "notes");
    auto next = keys.rotate();
    auto fresh = next.seal(string("after").as_span(), "notes");

    println("{}", string(next.open(old, "notes").value()));
    println("{}", keys.open(fresh, "notes").error().message());
    println("{}", next.keys()[1].id == keys.keys()[0].id);
}
```

Output:

```text
before
sgcl::crypto::sealer::open: the data does not open (another key, purpose or data)
true
```

## See also

- [retire](retire.md): a key taken out
- [rewrap](rewrap.md): a stream moved to the new primary
- [sgcl::crypto::sealer](README.md)
