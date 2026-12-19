[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::as_string_view

```cpp
string_view as_string_view() const noexcept;
```

Returns the text as a view over the secret's own bytes, its inline bytes or its block: the form the library reads
text in, a `string_view` parameter — a comparison, a parse, a value written into a request — where it is used.
Nothing is copied. The view lives as long as the secret and dies at [clear](clear.md), at a move out of the secret,
at an assignment to it and at its destruction; it is never kept — not a field, not a capture of a call that runs
later, not a value returned past the secret. A string is made of it only by a line that says so,
`string(s.as_string_view())`, and what that string holds is the program's to clear. For a comparison with a text,
[equals](equals.md) reads in constant time, which `==` on the view does not.

## Parameters

None.

## Return value

A view of [size](size.md) bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text password = "hunter2";
    string_view view = password.as_string_view();
    println("{} {} {}", view.size(), view.starts_with("hun"), view.ends_with("2"));
    password.clear();  // the view is gone with the text
    println("{}", password.as_string_view().empty());
}
```

Output:

```text
7 true true
true
```

## See also

- [as_span](as_span.md): the same bytes, as a span
- [bytes](bytes.md): the `secret_bytes`, for a function that takes a secret's bytes
- [equals](equals.md): a comparison with a text in constant time
- [sgcl::crypto::secret_text](README.md)
