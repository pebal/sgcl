[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::default_redact

```cpp
#include <sgcl/slog/logger.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    vector<string> default_redact();
}
```

Returns the keys whose values a logger writes as `[REDACTED]` by default ([options](options.md)`::redact`): the secrets
of OWASP's Logging Cheat Sheet — `password`, `passwd`, `secret`, `token`, `api_key`, `apikey`, `authorization`,
`cookie`, `set-cookie`, `private_key`, `client_secret`, `access_token`, `refresh_token`. A list of the program's that
adds its own keys starts from it.

## Parameters

None.

## Return value

The keys, in the order above.

## Complexity

Constant: thirteen strings made.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    vector<string> keys = slog::default_redact();
    keys.push_back("card_number");
    slog::logger log(slog::options{.out = io::stdout, .json = true, .redact = keys});
    log.info("paid", "card_number", "4111", "token", "t0k", "amount", 20);
}
```

Output:

```text
{"time":"2026-09-28T14:05:01.123456+02:00","level":"INFO","msg":"paid","card_number":"[REDACTED]","token":"[REDACTED]","amount":20}
```

## See also

- [options](options.md)
- [sgcl::slog](README.md)
