[sgcl](../../README.md) › [async](../README.md) › [supervisor_error](README.md)

# sgcl::async::supervisor_error::message

```cpp
string message() const;
```

The text of the error: the child, the limit of restarts, the period, and the text of the last failure after a colon,
when it has one.

The child's name and the failure's text go in escaped: valid UTF-8 is kept as it is, and what a terminal or a log
would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text — and
bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

`"the child <child> ended more than <max_restarts> times within <within>: <error>"`.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor s({.max_restarts = 0, .on_exit = [](const async::child_exit&) {}});
    s.add("db", []() -> async::task<> { throw runtime_error("refused"); co_return; });
    println("{}", s.run().wait().error().message());
}
```

Output:

```text
the child db ended more than 0 times within 5s: refused
```

## See also

- [child](child.md), [error](error.md): its parts
- [sgcl::async::supervisor_error](README.md)
