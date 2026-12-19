[sgcl](../../README.md) › [async](../README.md) › [stop_token](README.md)

# sgcl::async::stop_token::channel

```cpp
stop_channel channel() const noexcept;
```

Returns the receiving end of the channel the stop closes, a [stop_channel](../stop_channel/README.md): a handle to the
stop's state, which it keeps alive, with the operations of a
[receive_channel](../receive_channel/README.md)`<void>`. A receive on it ends, `false`, when the stop is requested;
`on_receive(f)` is a case of a [select](../select.md). Its waits hold the source in its parent while they wait, as
[stopped](stopped.md) and [on_stop](on_stop.md), which are its receive and its case under names of their own. A
function that takes a [receive_channel](../receive_channel/README.md)`<void>` is given it by an explicit conversion,
whose waits hold nothing ([operator receive_channel](../stop_channel/operator_conv.md)).

The token must have a source (an assertion in debug builds): [stop_possible](stop_possible.md) says.

## How it works

The handle is the token's word, the stop's state: making it copies one tracked word and allocates nothing. A wait
through it in a task counts itself on the state before it registers on the stop's channel and counts itself off
when it ends; the first wait makes the source's entry on its parent's list strong and the last one weak again
([stop_source](../stop_source/README.md)): a task waiting on the channel, held by nothing but the channel, is woken
by the stop of any source above. A wait costs two atomic counts on the state and, when it is the only one, a store
into the entry at each end; it allocates nothing for the hold.

## Parameters

None.

## Return value

The receiving end of the stop's channel, a [stop_channel](../stop_channel/README.md): closed when the stop is
requested, never sent on by the library.

## Complexity

Constant.

## Exceptions

None.

## Notes

The channel is the stop's own, and the handle has no `close()` and no `send()`: a close of it would read as a stop
that stopped neither the children of the source nor its deadline, and a send would wake a task in
[stopped](stopped.md) with no stop requested. The stop is requested through the [stop_source](../stop_source/README.md).

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a source that dies in the
same sweep, `channel()` gives a channel closed for good, as the stop closes this one, the state's word not copied:
nothing of its state is read ([the rules of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::stop_source source;
    async::stop_channel stop = source.token().channel();
    println("{}", stop.closed());
    source.request_stop();
    println("{}", stop.closed());
    println("{}", stop.receive().wait());  // closed: at once, with nothing
}
```

Output:

```text
false
true
false
```

## See also

- [on_stop](on_stop.md): the case of a select on this channel
- [stopped](stopped.md): the wait for the stop
- [stop_channel](../stop_channel/README.md): what is returned
- [sgcl::async::stop_token](README.md)
