[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [seeker](README.md)

# sgcl::io::mixin::seeker\<D\>::stream_size

```cpp
expected<uint64_t, error> stream_size() const noexcept(/* see below */);    // (1) D's seek is const
expected<uint64_t, error> stream_size() noexcept(/* see below */);          // (2)
```

Returns the size of this stream, the position kept: three seeks, to the position (`seek(0, seek_from::current)`), to
the end (`seek(0, seek_from::end)`) and back. It is the `stream_size` of the family [seeker](../../family/seeker.md),
the name an [io::random_source](../../random_source/README.md) asks of the class: a class with a cheaper way hides it
with its own, as [io::file](../../file/stream_size.md) does by `fstat`, which asks the system without moving anything.
(1) exists where `D`'s `seek` is `const` (a handle's is), (2) on a mutable object; each is declared noexcept when
`D`'s `seek` is.

`io::buffer` keeps the provider's: the bytes it holds, which its own [size](../../buffer/size.md) gives as a plain
count.

## Parameters

None.

## Return value

The size, the position of the end, or the error of the first seek that failed, as the stream gave it; after a
failure the position may have moved.

## Complexity

Three seeks.

## Exceptions

What `D`'s `seek` throws; none when it is noexcept, as a buffer's is. A [file](../../file/README.md)'s and a
[net::sftp::file](../../../net/sftp/file/README.md)'s throw `std::logic_error` when the file is empty
(default-constructed), and so do these.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer held("0123456789");
    held.seek(4);
    println("{} {} {}", *held.stream_size(), held.size(), *held.tell());

    io::write_file("size.txt", "0123456789");
    io::file digits = *io::open("size.txt");
    digits.seek(4);
    println("{} {}", *digits.stream_size(), *digits.tell());  // the file's own, by fstat
}
```

Output:

```text
10 10 4
10 4
```

## See also

- [tell](tell.md): the position
- [io::file::stream_size](../../file/stream_size.md): the file's own, by `fstat`
- [sgcl::io::mixin::seeker\<D\>](README.md)
