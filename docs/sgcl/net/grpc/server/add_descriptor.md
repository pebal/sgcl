[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::server::add_descriptor

```cpp
void add_descriptor(const string& file, span<const byte> descriptor) const;
```

Adds the descriptor of a `.proto` file, its `FileDescriptorProto` in the wire format, for the reflection service
([options](../server-options.md) `reflection`): what grpcurl and Postman ask to learn a service's methods and
messages. The stubs `tools/sgcl_protoc.py --grpc` writes add every file of their descriptor set from their
`add_to`; a program adds one by hand only for a service it registers itself. A file added twice is kept once. The
bytes are read during the call and copied, so any contiguous memory passes.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file's name as the descriptors name it, `helloworld.proto` |
| `descriptor` | its `FileDescriptorProto` |

## Return value

None.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

// the FileDescriptorProto of `package demo; service Ping {}` in demo.proto, as protoc writes it
struct desc_file {
    string name;
    string package;

    void describe(field_list& f) {
        f.add("name", name).number(1);
        f.add("package", package).number(2);
    }
};

int main() {
    net::grpc::server srv({.reflection = true});
    srv.add_descriptor("demo.proto", encoding::protobuf::encode(desc_file{"demo.proto", "demo"}));
    srv.add_descriptor("demo.proto", encoding::protobuf::encode(desc_file{"demo.proto", "demo"}));
    println("added");
}
```

Output:

```text
added
```

## See also

- [server::options](../server-options.md)
- [sgcl::net::grpc::server](README.md)
