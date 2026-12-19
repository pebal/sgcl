[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [seeker](README.md)

# sgcl::io::mixin::seeker\<D\>::tell

```cpp
expected<uint64_t, error> tell() const noexcept(/* see below */);    // (1) D's seek is const
expected<uint64_t, error> tell() noexcept(/* see below */);          // (2)
```

Returns the position of this stream, counted from its first byte: `seek(0, seek_from::current)`, which moves nothing.
It is Go's `Seek(0, io.SeekCurrent)` and `std::istream::tellg`. (1) exists where `D`'s `seek` is `const` (a handle's
is), (2) on a mutable object; each is declared noexcept when `D`'s `seek` is.

## Parameters

None.

## Return value

The position, or the error of the seek, as the stream gave it (`errc::closed` for a closed file).

## Complexity

One seek.

## Exceptions

What `D`'s `seek` throws; none when it is noexcept, as a buffer's is. A [file](../../file/README.md)'s and a
[net::sftp::file](../../../net/sftp/file/README.md)'s throw `std::logic_error` when the file is empty
(default-constructed), and so do these.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("tell.txt", "0123456789");
    io::file digits = *io::open("tell.txt");
    println("{}", *digits.tell());

    vector<byte> four(4);
    digits.read_full(four);
    println("{}", *digits.tell());

    if (auto done = digits.close(); !done) println("{}", done.error().message());
    println("{}", digits.tell().error().message());
}
```

Output:

```text
0
4
seek tell.txt: stream closed
```

## See also

- [stream_size](stream_size.md): the size, the position kept
- [rewind](rewind.md): back to the first byte
- [sgcl::io::mixin::seeker\<D\>](README.md)
