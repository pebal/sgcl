//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/handle_word.h>

#include <cstdint>
#include <utility>
#include <vector>

// The client of an SSH agent (draft-miller-ssh-agent), ssh-agent's own
// protocol over a unix socket: the keys it holds listed, a signature by
// one of them asked for, keys added (for a time or for good) and removed.
// The private keys stay in the agent; what comes back are public keys and
// signatures. A client's authentication uses the agent at $SSH_AUTH_SOCK
// by itself (client::options::agent).
namespace sgcl::inline v1::net::ssh {
    namespace detail {
        using Bytes = std::vector<uint8_t>;   // the wire's bytes (src/net/ssh/detail/wire.h names them so too)

        enum : uint8_t {
            AgentFailure = 5,
            AgentSuccess = 6,
            AgentRequestIdentities = 11,
            AgentIdentitiesAnswer = 12,
            AgentSignRequest = 13,
            AgentSignResponse = 14,
            AgentAddIdentity = 17,
            AgentRemoveIdentity = 18,
            AgentRemoveAllIdentities = 19,
            AgentAddIdConstrained = 25,
        };

        struct AgentState;   // src/net/ssh/agent_state.h (the library's alone)

        // The answer of a request with no data back: success, or the
        // agent's refusal (ssh_request_refused)
        SGCL_API async::task<expected<void, io::error>> co_agent_simple(tracked_ptr<AgentState> s, Bytes request, const char* what) noexcept;

        // The agent's keys: their blobs with their comments
        SGCL_API async::task<expected<vector<public_key>, io::error>> co_agent_list(tracked_ptr<AgentState> s) noexcept;

        struct AgentAccess;
    }

    // A connection to an SSH agent: a handle of one word, its copies the
    // same connection, a request and its answer at a time
    class agent {
    public:
        agent() noexcept = default;

        // The agent at a unix socket's path; empty: $SSH_AUTH_SOCK's
        // (io::errc::not_found when it is not set)
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<agent, io::error> connect(const string& path = {}) {
            return async_connect(path).wait();
        }

        SGCL_API static async::task<expected<agent, io::error>> async_connect(string path = {}) noexcept;

        // The keys the agent holds, each with its comment
        // `list(...)` on this thread, `co_await async_list(...)` in a task
        expected<vector<public_key>, io::error> list() const {
            return detail::co_agent_list(_held()).wait();
        }

        async::task<expected<vector<public_key>, io::error>> async_list() const {
            return detail::co_agent_list(_held());
        }

        // The signature blob of data by the agent's key (an RSA key's by
        // rsa-sha2-512). The data is read where it lies, copied only into
        // the request: the synchronous form reads the span during the call,
        // the task holds the slice (its owner) until it ends
        // `sign(...)` on this thread, `co_await async_sign(...)` in a task
        expected<vector<byte>, io::error> sign(const public_key& key, span<const byte> data) const {
            return _sign(_held(), key, data);
        }

        async::task<expected<vector<byte>, io::error>> async_sign(const public_key& key, slice<const byte> data) const {
            return _co_sign(_held(), key, std::move(data));
        }

        // The key added with its comment, held for `lifetime` (zero: until
        // removed or the agent ends)
        // `add(...)` on this thread, `co_await async_add(...)` in a task
        expected<void, io::error> add(const private_key& key, duration lifetime = duration::zero()) const {
            return async_add(key, lifetime).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_add(const private_key& key, duration lifetime = duration::zero()) const;

        // The key taken out of the agent
        // `remove(...)` on this thread, `co_await async_remove(...)` in a task
        expected<void, io::error> remove(const public_key& key) const {
            return async_remove(key).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_remove(const public_key& key) const;

        // Every key taken out of the agent
        // `remove_all(...)` on this thread, `co_await async_remove_all(...)` in a task
        expected<void, io::error> remove_all() const {
            return async_remove_all().wait();
        }

        async::task<expected<void, io::error>> async_remove_all() const {
            return detail::co_agent_simple(_held(), detail::Bytes{detail::AgentRemoveAllIdentities}, "the keys were not removed");
        }

        // The connection to the agent closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

    private:
        friend struct detail::AgentAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit agent(tracked_ptr<detail::AgentState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT agent(sgcl::detail::FromWord, const tracked_ptr<detail::AgentState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::AgentState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::AgentState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<expected<vector<byte>, io::error>> _co_sign(tracked_ptr<detail::AgentState> s, public_key key, slice<const byte> data) noexcept;

        SGCL_API static expected<vector<byte>, io::error> _sign(const tracked_ptr<detail::AgentState>& s, const public_key& key, span<const byte> data);

        // The word, or the logic_error of an empty handle: the one test of
        // every operation, before a task is made (DESIGN 1100)
        SGCL_API const tracked_ptr<detail::AgentState>& _held() const;

        tracked_ptr<detail::AgentState> _s;
    };

    namespace detail {
        struct AgentAccess {
            SGCL_INLINE_HOT static const tracked_ptr<AgentState>& state(const agent& a) noexcept {
                return a._s;
            }

            SGCL_INLINE_HOT static agent make(const tracked_ptr<AgentState>& s) noexcept {
                return agent(s);
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ssh::agent) == 8);
    static_assert(alignof(sgcl::net::ssh::agent) == 8);
}
#endif
// ABI layout end
