//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ssh/agent.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ssh/keys.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>

#include <sgcl/net/ssh/agent.h>
#include <sgcl/net/connection.h>
#include <src/net/ssh/keys_state.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/mutex.h>
#include <sgcl/io/os.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/detail/lent.h>
#include <string>
#include <string_view>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        // rules-lint: ok the program's request, the zeroing form, held for the call it awaits
        async::task<expected<Bytes, io::error>> co_agent_call(tracked_ptr<AgentState> s, SecretBuffer request) noexcept {
            auto g = co_await s->lock.scoped_lock();
            // the framed request sized once (no growth frees a block of it),
            // zeroed when sent and by its destructor on every other end
            // rules-lint: ok the program's request, framed, the zeroing form, held for the call it awaits
            SecretBuffer framed;
            framed.b.reserve(4 + request.b.size());
            framed.b.resize(4);
            store32(framed.b.data(), uint32_t(request.b.size()));
            framed.b.insert(framed.b.end(), request.b.begin(), request.b.end());
            wipe(request.b);
            auto w = co_await net::detail::async_lent_write(s->c, span<const byte>(reinterpret_cast<const byte*>(framed.b.data()), framed.b.size()));
            wipe(framed.b);
            if (!w) {
                co_return fail(w);
            }
            uint8_t len[4];
            auto r = co_await net::detail::async_lent_read_full(s->c, mutable_bytes_of(len, 4));
            if (!r) {
                co_return fail(r);
            }
            if (*r == 0) {
                co_return fail(agent_error(net::errc::ssh_disconnected, s->path, "the agent closed the connection"));
            }
            uint32_t n = load32(len);
            if (n == 0 || n > AgentMaxMessage) {
                co_return fail(agent_error(net::errc::ssh_protocol, s->path, "an answer of a length out of range"));
            }
            // the agent's answer (at most AgentMaxMessage), across its read:
            // counted (RULES 3.6 e: the frame's memory; DESIGN 1433), copied
            // out once whole. Grown with what arrived, never reserved by the
            // length alone (RULES 5, the group rules; DESIGN 1485): 64 KiB
            // first, then twice the bytes here, up to n (IngressReserve), so
            // an agent that declares 256 KiB and sends nothing costs 64 KiB
            const sgcl::detail::IngressReserve grow{.declared = n};
            CountedBytes reply(grow.initial());
            size_t have = 0;
            while (have < n) {
                if (have == reply.size()) {
                    reply.resize(grow.next(have));
                }
                auto b = co_await net::detail::async_lent_read_full(s->c, mutable_bytes_of(reply.data() + have, reply.size() - have));
                if (!b) {
                    co_return fail(b);
                }
                if (*b != reply.size() - have) {
                    co_return fail(agent_error(net::errc::ssh_protocol, s->path, "a truncated answer"));
                }
                have = reply.size();
            }
            co_return Bytes(reply.begin(), reply.end());
        }

        // An operation refused before any request (the key's close()): its error, as a task
        async::task<expected<void, io::error>> co_ready_error(io::error e) noexcept {
            co_return unexpected(std::move(e));
        }

        async::task<expected<void, io::error>> co_agent_simple(tracked_ptr<AgentState> s, Bytes request, const char* what) noexcept {
            return co_agent_simple_wiped(std::move(s), SecretBuffer(std::move(request)), what);
        }

        // rules-lint: ok the program's request, the zeroing form, held for the call it awaits
        async::task<expected<void, io::error>> co_agent_simple_wiped(tracked_ptr<AgentState> s, SecretBuffer request, const char* what) noexcept {
            auto r = co_await co_agent_call(s, std::move(request));
            if (!r) {
                co_return fail(r);
            }
            if (r->size() != 1 || (*r)[0] != AgentSuccess) {
                co_return fail(agent_error(net::errc::ssh_request_refused, s->path, what));
            }
            co_return expected<void, io::error>();
        }

        bool read_identities(const uint8_t* p, size_t n, vector<public_key>& out) {
            Reader rd(p, n);
            if (rd.u8() != AgentIdentitiesAnswer) {
                return false;
            }
            uint32_t count = rd.u32();
            for (uint32_t i = 0; i < count && rd.ok(); ++i) {
                Span blob = rd.string();
                Span comment = rd.string();
                if (!rd.ok()) {
                    break;
                }
                auto k = public_key::from_bytes(blob.bytes());
                if (k) {   // a kind not read here (a security key's) passed over
                    out.push_back(k->with_comment(string(printable(comment.view()))));
                }
            }
            return rd.ok();
        }

        bool read_sign_response(const uint8_t* p, size_t n, Bytes& sig) {
            Reader rd(p, n);
            if (rd.u8() != AgentSignResponse) {
                return false;
            }
            Span s = rd.string();
            if (!rd.done()) {
                return false;
            }
            sig.assign(s.p, s.p + s.n);
            return true;
        }

        async::task<expected<vector<public_key>, io::error>> co_agent_list(tracked_ptr<AgentState> s) noexcept {
            auto r = co_await co_agent_call(s, SecretBuffer(Bytes{AgentRequestIdentities}));
            if (!r) {
                co_return fail(r);
            }
            vector<public_key> out;
            if (!read_identities(r->data(), r->size(), out)) {
                co_return fail(agent_error(r->empty() || (*r)[0] != AgentIdentitiesAnswer ? net::errc::ssh_request_refused : net::errc::ssh_protocol, s->path,
                                           "the keys were not listed"));
            }
            co_return out;
        }

        async::task<expected<Bytes, io::error>> co_agent_sign(tracked_ptr<AgentState> s, string blob, span<const byte> data, uint32_t flags) noexcept {
            // rules-lint: ok the program's request, the zeroing form, held for the call it awaits
            SecretBuffer req;
            req.b.reserve(1 + 4 + blob.size() + 4 + data.size() + 4);
            Writer w(req.b);
            w.u8(AgentSignRequest).string(blob.as_string_view()).string(data.data(), data.size()).u32(flags);
            auto r = co_await co_agent_call(s, std::move(req));
            if (!r) {
                co_return fail(r);
            }
            Bytes sig;
            if (!read_sign_response(r->data(), r->size(), sig)) {
                co_return fail(agent_error(net::errc::ssh_request_refused, s->path, "the agent did not sign"));
            }
            co_return sig;
        }

        async::task<expected<tracked_ptr<AgentState>, io::error>> co_agent_connect(string path) noexcept {
            if (path.empty()) {
                auto env = io::getenv(string("SSH_AUTH_SOCK"));
                if (!env || env->empty()) {
                    co_return fail(io::error(io::errc::not_found, "ssh agent", string("SSH_AUTH_SOCK is not set")));
                }
                path = *env;
            }
            auto c = co_await net::unix_domain::async_connect(path);
            if (!c) {
                co_return fail(c);
            }
            tracked_ptr s = make_tracked<AgentState>();
            s->c = *c;
            s->path = path;
            co_return s;
        }
    }

    async::task<expected<agent, io::error>> agent::async_connect(string path) noexcept {
        auto s = co_await detail::co_agent_connect(std::move(path));
        if (!s) {
            co_return unexpected(s.error());
        }
        co_return agent(*s);
    }

    auto agent::async_add(const private_key& key, duration lifetime) const -> async::task<expected<void, io::error>> {
        // the request carries the private key: sized once from the fields'
        // lengths, written by a wiping writer, held as a secret buffer to
        // its end (module review C2). An empty agent, then an empty key:
        // their logic_error at the call
        const tracked_ptr<detail::AgentState>& s = _held();
        (void)detail::PrivateKeyAccess::key(key);   // the empty key's test (DESIGN 1100)
        const detail::PrivateKeyState& st = detail::PrivateKeyAccess::state(key);
        const crypto::detail::KeyUse<const detail::PrivateKeyState> use(st);
        if (!use) {
            return detail::co_ready_error(detail::key_closed_error("ssh agent add"));
        }
        const detail::KeyPair& k = *st.key;
        detail::SecretBuffer req;
        req.b.reserve(1 + detail::key_fields_bound(k) + 4 + k.comment.size() + 5);
        detail::Writer w(req.b, detail::wiping);
        w.u8(lifetime > duration::zero() ? detail::AgentAddIdConstrained : detail::AgentAddIdentity);
        detail::write_key_fields(w, k);
        w.string(k.comment);
        if (lifetime > duration::zero()) {
            w.u8(detail::AgentConstrainLifetime).u32(uint32_t(std::max<int64_t>(1, int64_t(lifetime.seconds()))));
        }
        return detail::co_agent_simple_wiped(s, std::move(req), "the key was not added");
    }

    auto agent::async_remove(const public_key& key) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AgentState>& s = _held();
        detail::Bytes req;
        detail::Writer w(req);
        w.u8(detail::AgentRemoveIdentity).string(detail::PublicKeyAccess::blob(key).as_string_view());
        return detail::co_agent_simple(s, std::move(req), "the key was not removed");
    }

    auto agent::close() const -> expected<void, io::error> {
        return _held()->c.close();
    }

    auto agent::_held() const -> const tracked_ptr<detail::AgentState>& {
        return io::detail::held(_s, "net::ssh::agent");
    }

    namespace detail {
        vector<byte> signature_out(const Bytes& sig) {
            vector<byte> out(sig.size());
            sgcl::detail::copy_bytes(out.data(), sig.data(), sig.size());
            return out;
        }
    }

    // The slice held by this frame to the end of the request: the data is
    // read where it lies, never copied but into the request
    auto agent::_co_sign(tracked_ptr<detail::AgentState> s, public_key key, slice<const byte> data) noexcept -> async::task<expected<vector<byte>, io::error>> {
        const uint32_t flags = key.type() == key_type::rsa ? detail::AgentRsaSha512 : 0;
        auto r = co_await detail::co_agent_sign(s, detail::PublicKeyAccess::blob(key), span<const byte>(data.data(), data.size()), flags);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return detail::signature_out(*r);
    }

    // The span lent for the call, which waits for the answer
    auto agent::_sign(const tracked_ptr<detail::AgentState>& s, const public_key& key, span<const byte> data) -> expected<vector<byte>, io::error> {
        const uint32_t flags = key.type() == key_type::rsa ? detail::AgentRsaSha512 : 0;
        auto r = detail::co_agent_sign(s, detail::PublicKeyAccess::blob(key), data, flags).wait();
        if (!r) {
            return unexpected(r.error());
        }
        return detail::signature_out(*r);
    }
}
