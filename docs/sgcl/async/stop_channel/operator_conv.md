[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::operator receive_channel

```cpp
explicit operator receive_channel<void>() const noexcept;
```

Converts to the generic receiving end of the same channel, a [receive_channel](../receive_channel/README.md)`<void>`,
for a function that takes one. The conversion is explicit, `static_cast<async::receive_channel<void>>(stop)`, so
that the place where the stop's waits become a channel's shows in the program: a receive or a case through the
returned handle is the generic channel's and holds nothing. A task that waits through it on a source that nothing
else holds (a source made in the task's own frame, say) may be collected together with the source by the
collector, its parent's stop never seen; the waits of the `stop_channel` itself hold the source, as
[receive](receive.md) says.

## Parameters

None.

## Return value

A [receive_channel](../receive_channel/README.md)`<void>` of the stop's channel: closed when the stop is requested.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

bool stopped_now(async::receive_channel<void> stop) {
    return stop.closed();
}

int main() {
    async::stop_source source;
    async::stop_channel stop = source.token().channel();
    source.request_stop();
    println("{}", stopped_now(static_cast<async::receive_channel<void>>(stop)));
}
```

Output:

```text
true
```

## See also

- [receive_channel](../receive_channel/README.md): the generic receiving end
- [sgcl::async::stop_channel](README.md)
