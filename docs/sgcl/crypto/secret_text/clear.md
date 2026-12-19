[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::clear

```cpp
void clear() noexcept;
```

Zeroes the text and frees its block, at once, on the calling thread: the block of plain memory, or the inline bytes,
zeroed with stores the compiler cannot drop ([secure_zero](../secure_zero.md)), the block freed, the secret left
empty. What a holder that outlives the use calls when its work ends — a `close()`, the end of a session, an error —
so that the secret is gone then, and not when the holder's destructor runs, which for a managed object is in the
collector's sweep, later. A view taken by [as_string_view](as_string_view.md) or [as_span](as_span.md) before it is
gone with the text. Twice is the same as once.

## Parameters

None.

## Return value

None.

## Complexity

Linear in [size](size.md).

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

struct session {
    crypto::secret_text token;

    void close() {
        token.clear();  // the secret gone when the work ends, not at the destructor
    }
};

int main() {
    session s{.token = "tok_live_51H"};
    println("{}", s.token.size());
    s.close();
    println("{} {}", s.token.empty(), s.token == crypto::secret_text());
}
```

Output:

```text
12
true true
```

## See also

- [empty](empty.md): whether there is no text
- [sgcl::crypto::secret_text](README.md)
