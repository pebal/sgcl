//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/bind.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/bind.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/url.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        async::task<expected<string, io::error>> body_within(request r, uint64_t max) noexcept {
            if (auto n = r.content_length()) {
                if (*n > max) {
                    co_return unexpected(net::detail::net_error(net::errc::body_too_large, "read body", string(std::to_string(*n) + " bytes, past " + std::to_string(max))));
                }
                co_return co_await r.async_text();   // its length known: read straight into a string of its size
            }
            io::reader in = r.body();
            // a peer's body of unknown length (at most `max`), across its
            // reads: counted (RULES 3.6 e, DESIGN 1429)
            sgcl::detail::CountedString out;
            tracked_ptr<array<std::byte, 16384>> block = make_tracked<array<std::byte, 16384>>();
            for (;;) {
                auto got = co_await in.async_read(slice<byte>(block, block->data(), block->size()));   // the block its owner (DESIGN 827)
                if (!got) {
                    co_return unexpected(got.error());
                }
                if (*got == 0) {
                    break;
                }
                if (out.size() + *got > max) {
                    co_return unexpected(net::detail::net_error(net::errc::body_too_large, "read body", string("past " + std::to_string(max) + " bytes")));
                }
                out.append(reinterpret_cast<const char*>(block->data()), *got);
            }
            co_return string(std::string_view(out));
        }
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        void BindValues::skip() noexcept {
            while (at != end && at->first != *name) {
                ++at;
            }
        }

        int bind_value(void* p, const sgcl::detail::ValueOps* ops, const net::query_params& params, const string& name, const pair<string, string>* found,
                       const pair<string, string>* last, const sgcl::detail::MapperTable& list, const sgcl::detail::MapperEntry& f,
                       const sgcl::detail::MapperTable* view, const pair<string, string>*& bad) {
            using namespace sgcl::detail;
            if (ops->kind == ValueKind::sequence || ops->kind == ValueKind::set) {
                BindValues ctx{&params, &name, found, last, nullptr, &list, &f, ops->inner(), view};
                const bool ok = ops->read_elements(p, &ctx,
                    [](void* c) {
                        auto& x = *static_cast<BindValues*>(c);
                        return x.at != x.end;
                    },
                    [](void* c, void* element) {
                        auto& x = *static_cast<BindValues*>(c);
                        x.last = x.at;
                        x.failed = set_value_text(element, x.element, x.list, x.field, x.at->second.as_string_view(), x.view);
                        ++x.at;
                        x.skip();
                        return x.failed == 0;
                    }, nullptr /* no test: the container is a member of the binding's own local result (or the scratch value a setter is given), which no code of the program reaches while the binding runs, so no place of it is taken away across the program's calls (DESIGN 1568) */);
                if (!ok) {
                    bad = ctx.last ? ctx.last : found;
                    return ctx.failed ? ctx.failed : 1;
                }
                return 0;
            }
            bad = found;
            return set_value_text(p, ops, &list, &f, found->second.as_string_view(), view);
        }
    }
}
