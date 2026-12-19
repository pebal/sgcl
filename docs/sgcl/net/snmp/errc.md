[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::errc

```cpp
#include <sgcl/net/snmp.h>

namespace sgcl::net::snmp {
    enum class errc {
        too_big = 1,
        no_such_name,
        bad_value,
        read_only,
        gen_err,
        no_access,
        wrong_type,
        wrong_length,
        wrong_encoding,
        wrong_value,
        no_creation,
        inconsistent_value,
        resource_unavailable,
        commit_failed,
        undo_failed,
        authorization_error,
        not_writable,
        inconsistent_name,
        unknown_user = 100,
        wrong_digest,
        not_in_time_window,
        decryption_error,
        unsupported_security_level,
        unknown_engine_id,
        unknown_context,
        malformed,
        not_increasing,
        v2c_read_only,
        weak_password
    };
}
```

The codes of the category `"snmp"` ([category](category.md)): an agent's error-status by its number (RFC 3416 §3),
the reports of USM and of the message processing (RFC 3414 §5, RFC 3412), and the module's own.

| Value | Description |
|---|---|
| `too_big` | 1, tooBig: the answer would not fit in a message |
| `no_such_name` | 2, noSuchName (SNMPv1's) |
| `bad_value` | 3, badValue |
| `read_only` | 4, readOnly |
| `gen_err` | 5, genErr: the agent failed (an agent of the module past its work budget too) |
| `no_access` | 6, noAccess: the user may not reach the name |
| `wrong_type` | 7, wrongType |
| `wrong_length` | 8, wrongLength |
| `wrong_encoding` | 9, wrongEncoding |
| `wrong_value` | 10, wrongValue |
| `no_creation` | 11, noCreation: no such variable, nor can it be made |
| `inconsistent_value` | 12, inconsistentValue |
| `resource_unavailable` | 13, resourceUnavailable |
| `commit_failed` | 14, commitFailed |
| `undo_failed` | 15, undoFailed |
| `authorization_error` | 16, authorizationError |
| `not_writable` | 17, notWritable |
| `inconsistent_name` | 18, inconsistentName |
| `unknown_user` | usmStatsUnknownUserNames: the agent does not know the user |
| `wrong_digest` | usmStatsWrongDigests: the message's authentication failed, a wrong password or protocol |
| `not_in_time_window` | usmStatsNotInTimeWindows, after one resynchronisation |
| `decryption_error` | usmStatsDecryptionErrors: a wrong privacy password or protocol |
| `unsupported_security_level` | usmStatsUnsupportedSecLevels: the user does not have this security level (also an agent of the module's answer below a user's level) |
| `unknown_engine_id` | usmStatsUnknownEngineIDs, after discovery |
| `unknown_context` | snmpUnknownContexts |
| `malformed` | a message that does not read |
| `not_increasing` | a walk's agent answered a name not after the one asked (a loop) |
| `v2c_read_only` | SET over SNMPv2c: refused here, never sent |
| `weak_password` | a password of fewer than 8 characters (RFC 3414 §11.2) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    error_code e = net::snmp::errc::not_writable;
    println("{}: {}", e.category().name(), e.message());
}
```

Output:

```text
snmp: notWritable
```

## See also

- [category](category.md)
- [snmp](README.md)
