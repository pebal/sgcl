[sgcl](../../README.md) › [core](../README.md) › [decision](README.md)

# sgcl::decision\<T\>::deny

```cpp
static decision deny(const string& reason, int code = 0)                    // (1)
    noexcept(std::is_nothrow_default_constructible_v<T>);
static decision<void> deny(const string& reason, int code = 0) noexcept;    // (2), decision<void>
```

The decision that refuses the subject: `verdict::deny`, with why and the protocol's code. The module whose hook it
is answers the peer with the code — an HTTP status, an SMTP reply, a DNS rcode — and, where its protocol carries
text, with the reason; 0 means the module's own refusal (a DNS server's REFUSED, an SMTP server's 550). The reason
also goes to the module's log.

The reason is kept in the decision, so it is taken as a function that keeps text takes it, `const string&`: a
`string` as it is, its object shared, one word and nothing copied; a slice of the whole of a string the same
object; a piece, a literal (read up to its first NUL or its end, never past it), a `std::string`, a pointer or a
class of the program's that is a [family::text](../family/text.md) member a string made once at the call; a
`std::string_view` only as `string(sv)`, the copy spelled at the call.

## Parameters

| Parameter | Description |
|---|---|
| `reason` | why, for the log and the peer; may be empty |
| `code` | the protocol's code; 0 for the hook's default |

## Return value

A decision of `verdict::deny` with the reason and the code, its `value` `T{}`, `rule` empty.

## Complexity

Constant: `T`'s default construction and a word. A reason that is not a string is made one at the call, linear in
its characters, one allocation (none for a slice of the whole of a string).

## Exceptions

- (1) What the default constructor of `T` throws; none when it is noexcept.
- (2) None.

A reason made a string at the call throws there, before the call: what a class's `as_string()` throws for a text
built on each call; nothing for a string, a slice, a literal, a `std::string` or a pointer.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

decision<vector<string>> recipients(const string& address) {
    if (!address.ends_with("@example.com")) {
        return decision<vector<string>>::deny("relaying denied", 554);
    }
    return decision<vector<string>>::allow();
}

int main() {
    auto d = recipients("bob@elsewhere.org");
    println("{} {}", d.code, d.reason);

    string why = "mailbox full";
    auto kept = decision<void>::deny(why, 452);  // the string's object shared
    auto piece = decision<void>::deny(why.as_slice(0, 7));  // a copy of the piece
    println("{} {} {}", kept.reason.object() == why.object(), piece.reason, piece.code);
}
```

Output:

```text
554 relaying denied
true mailbox 0
```

## See also

- [allow](allow.md): the subject let through
- [replace](replace.md): the subject replaced
- [family::text](../family/text.md): the texts a string is made of at the call
- [decision](README.md)
