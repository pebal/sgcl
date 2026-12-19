[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md)

# sgcl::io::mixin::seeker\<D\>

```cpp
#include <sgcl/io/mixin/seeker.h>   // or <sgcl/io.h>

namespace sgcl::io::mixin {
    template<class D>
    class seeker;
}
```

`mixin::seeker<D>` gives a class with `seek(offset, from)`, which returns the position after the seek, the
questions asked of a position, as members over that `seek`: where the stream is (`tell`), how long it is
(`stream_size`), and back to the start (`rewind`). Each is one or three seeks: `tell()` is
`seek(0, seek_from::current)`, `stream_size()` seeks to the end and back, `rewind()` is `seek(0, seek_from::begin)`.
It is the provider of [family::seeker](../../family/seeker.md), whose contract asks for `seek` and `stream_size`:
a class that derives it meets the contract with the provider's `stream_size`, or hides it with a cheaper one of its
own, as [io::file](../../file/README.md) does by `fstat`.

Go has `Seek` alone, and `Seek(0, io.SeekCurrent)` is how a Go program asks for the position; `std::fstream` has
`tellg` and `seekg`. Here the three are members of every stream that seeks: a `file`, a `buffer`, a
`net::sftp::file`, and a class of your own that derives the provider.

## Rules

- `D` names itself as the argument (`class file : public mixin::seeker<file>`), declares
  [family::seeker](../../family/seeker.md) in its own line and has `seek(int64_t, seek_from)` of the contract's
  shape; the provider declares nothing.
- Each member comes in two forms and takes the constness of `D`'s `seek`: the `const` form exists on a handle
  (its `seek` is `const`: it moves the state, not the handle) and on a plain class whose `seek` is `const`; the
  non-`const` form on every mutable object. A `const` plain object whose `seek` is not `const` has none of the
  members, as for [reader](../reader/README.md) and [writer](../writer/README.md).
- A class's own `stream_size` hides the provider's, and so does any member of the same name; `size()` is each
  class's own, in its own form (`io::file`'s `expected`, `io::buffer`'s count of the bytes held), not the family's.
- A member is noexcept when `D`'s `seek` is.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The class that derives the provider and names itself as the argument. It declares `family::seeker` and has `seek(int64_t, seek_from)`, `const` or not, returning the position after the seek. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Position

| Function | Description |
|---|---|
| [tell](tell.md) | the position |
| [stream_size](stream_size.md) | the size of the stream, the position kept |
| [rewind](rewind.md) | back to the first byte |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A seeker of its own: a position over a device of 1000 bytes, seek alone,
// as a plain class writes it (not const): the provider's members take its
// constness, so they exist on a mutable device
class device : public io::mixin::seeker<device> {
public:
    using families = sgcl::families<io::family::seeker>;

    expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) {
        int64_t base = 0;
        if (from == io::seek_from::current) {
            base = _at;
        } else if (from == io::seek_from::end) {
            base = 1000;
        }
        _at = base + offset;
        return uint64_t(_at);
    }

private:
    int64_t _at = 0;
};

int main() {
    device d;
    d.seek(300, io::seek_from::begin);
    println("{} {}", *d.tell(), *d.stream_size());
    d.rewind();
    println("{}", *d.tell());
}
```

Output:

```text
300 1000
0
```

## See also

- [family::seeker](../../family/seeker.md): what `D` declares and has
- [seek_from](../../seek_from.md): where an offset counts from
- [io::random_source](../../random_source/README.md): a seeker read at positions, as a value
- [the mixins of io](../README.md)
