//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/sftp/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/os.h>   // SGCL_NOINLINE
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/error.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <sgcl/net/ssh/client.h>
#include <src/net/ssh/detail/wire.h>

#include <sgcl/net/sftp/client.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/async/wake_walk.h>
#include <src/net/sftp/client_state.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::sftp {
    namespace detail {
        // The request an answer is for, taken out of the pending map: in a
        // plain function of its own, so that the map's iterator (a raw
        // pointer to its node) lies in this call's stack frame and never in
        // read_loop's coroutine frame, which an unoptimized build gives it a
        // slot in and which lives as long as the session: there it kept the
        // last answer's erased node (DESIGN 1664)
        SGCL_NOINLINE tracked_ptr<Reply> take_pending(SftpConn& c, uint32_t id) noexcept {
            std::lock_guard<std::mutex> g(c.m);
            auto it = c.pending.find(id);
            if (it == c.pending.end()) {
                return {};
            }
            tracked_ptr<Reply> r = it->second;
            c.pending.erase(it);
            return r;
        }

        async::task<void> read_loop(tracked_ptr<SftpConn> c) noexcept {
            // the reads are given slices with their owner (DESIGN 825): the
            // reader may run them past this frame (on the pool); the block
            // grows to the longest answer and is reused, each answer copied
            // out of it into the reply's bytes
            vector<byte> len(4);
            vector<byte> block;
            for (;;) {
                auto h = co_await c->out.async_read_full(len.as_slice());
                if (!h || *h == 0) {
                    c->fail_with(h ? io::error(io::errc::closed, "sftp", string("the server ended the session")) : h.error());
                    co_return;
                }
                const uint32_t n = load32(reinterpret_cast<const uint8_t*>(len.data()));
                if (n < 5 || n > MaxPacket + 1024) {
                    c->fail_with(protocol_error("an answer of a length out of range"));
                    co_return;
                }
                if (block.size() < n) {
                    sgcl::detail::VectorOverwrite::resize(block, n);   // only the n bytes read are copied out
                }
                auto b = co_await c->out.async_read_full(block.as_slice(0, n));
                if (!b || *b != n) {
                    c->fail_with(b ? io::error(io::errc::unexpected_eof, "sftp") : b.error());
                    co_return;
                }
                const auto* got = reinterpret_cast<const uint8_t*>(block.data());
                Bytes p(got, got + n);
                const uint32_t id = load32(p.data() + 1);
                tracked_ptr<Reply> r = take_pending(*c, id);
                if (!r) {
                    c->fail_with(protocol_error("an answer to no request"));
                    co_return;
                }
                r->try_send(std::move(p));
            }
        }

        // rules-lint: ok the program's request fields, held for the call it awaits
        async::task<expected<tracked_ptr<Reply>, io::error>> co_send(tracked_ptr<SftpConn> c, uint8_t type, Bytes fields) noexcept {
            tracked_ptr reply = make_tracked<Reply>(1);
            uint32_t id;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->failed.load()) {
                    auto e = c->error ? *c->error : io::error(io::errc::closed, "sftp");
                    co_return unexpected(e);
                }
                id = c->next_id++;
                c->pending[id] = reply;
            }
            // rules-lint: ok the program's packet, held for the call it awaits
            Bytes p;
            Writer w(p);
            size_t at = begin_packet(w, type);
            w.u32(id);
            w.raw(fields.data(), fields.size());
            end_packet(w, at);
            auto s = co_await c->in.async_write(io::detail::copied_bytes(ssh::detail::bytes_of(p)));   // kept by the write: a managed copy (DESIGN 825)
            if (!s) {
                c->fail_with(s.error());
                co_return unexpected(s.error());
            }
            co_return reply;
        }

        async::task<expected<Bytes, io::error>> co_await_reply(tracked_ptr<SftpConn> c, tracked_ptr<Reply> r) noexcept {
            auto got = co_await r->receive();
            if (!got) {
                co_return unexpected(c->current_error());
            }
            co_return std::move(*got);
        }

        // rules-lint: ok the program's request fields, held for the call it awaits
        async::task<expected<Bytes, io::error>> co_call(tracked_ptr<SftpConn> c, uint8_t type, Bytes fields) noexcept {
            auto r = co_await co_send(c, type, std::move(fields));
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return co_await co_await_reply(c, *r);
        }

        optional<io::error> status_of(const Bytes& reply, const char* op, std::string_view path) {
            Reader r(reply.data() + 5, reply.size() - 5);
            uint32_t code = r.u32();
            Span msg = r.string();
            if (!r.ok()) {
                return protocol_error("a malformed status");
            }
            if (code == FxOk) {
                return nullopt;
            }
            std::string where(path);
            if (status_error(code) == net::errc::sftp_failure && msg.n) {
                where += " (" + ssh::detail::printable(msg.view()) + ")";
            }
            return io::error(status_error(code), op, string(where));
        }

        expected<void, io::error> expect_ok(const expected<Bytes, io::error>& reply, const char* op, std::string_view path) {
            if (!reply) {
                return unexpected(reply.error());
            }
            if ((*reply)[0] != FxpStatus) {
                return unexpected(protocol_error("an unexpected answer"));
            }
            if (auto e = status_of(*reply, op, path)) {
                return unexpected(*e);
            }
            return {};
        }

        expected<Reader, io::error> expect(const expected<Bytes, io::error>& reply, uint8_t type, const char* op, std::string_view path) {
            if (!reply) {
                return unexpected(reply.error());
            }
            const uint8_t t = (*reply)[0];
            if (t == FxpStatus) {
                auto e = status_of(*reply, op, path);
                return unexpected(e ? *e : protocol_error("a status where an answer was expected"));
            }
            if (t != type) {
                return unexpected(protocol_error("an unexpected answer"));
            }
            return Reader(reply->data() + 5, reply->size() - 5);
        }

        Bytes path_fields(std::string_view p) {
            Bytes b;
            Writer w(b);
            w.string(p);
            return b;
        }

        expected<string, io::error> one_name(const expected<Bytes, io::error>& reply, const char* op, std::string_view path) {
            auto r = expect(reply, FxpName, op, path);
            if (!r) {
                return unexpected(r.error());
            }
            uint32_t count = r->u32();
            Span name = r->string();
            if (!r->ok() || count != 1) {
                return unexpected(protocol_error("a NAME answer of no one entry"));
            }
            return string(name.view());
        }
    }

    auto file::seek(int64_t offset, io::seek_from from) const -> expected<uint64_t, io::error> {
        (void)_get();   // an empty file: the logic_error first
        int64_t base = 0;
        if (from == io::seek_from::current) {
            base = int64_t(_s->pos.load());
        } else if (from == io::seek_from::end) {
            auto st = stat();
            if (!st) {
                return unexpected(st.error());
            }
            base = int64_t(st->size);
        }
        if (base + offset < 0) {
            return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "seek", _s->path));
        }
        _s->pos.store(uint64_t(base + offset));
        return uint64_t(base + offset);
    }

    auto file::stream_size() const -> expected<uint64_t, io::error> {
        auto st = stat();
        if (!st) {
            return unexpected(st.error());
        }
        return st->size;
    }

    bool file::is_closed() const {
        return _get()->closed.load();
    }

    auto file::path() const -> const string& {
        return _get()->path;
    }

    auto file::_handle_fields(const detail::FileState& s) -> detail::Bytes {
        detail::Bytes b;
        detail::Writer w(b);
        w.string(s.handle);
        return b;
    }

    auto file::_closed_error(const detail::FileState& s, const char* op) noexcept -> io::error {
        return io::error(io::errc::closed, op, s.path);
    }

    template<class B>
    auto file::_co_read_into(tracked_ptr<detail::FileState> s, B buffer, bool at_pos, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        if (buffer.empty()) {
            co_return size_t(0);
        }
        if (s->closed.load()) {
            co_return unexpected(_closed_error(*s, "read"));
        }
        const uint64_t at = at_pos ? s->pos.load() : offset;
        const uint32_t n = uint32_t(std::min<size_t>(buffer.size(), s->conn->max_read));
        // rules-lint: ok short: a handle's fields
        detail::Bytes f = _handle_fields(*s);
        detail::Writer w(f);
        w.u64(at).u32(n);
        auto reply = co_await detail::co_call(s->conn, detail::FxpRead, std::move(f));
        if (reply && !reply->empty() && (*reply)[0] == detail::FxpStatus) {
            detail::Reader sr(reply->data() + 5, reply->size() - 5);
            if (sr.u32() == detail::FxEof) {
                co_return size_t(0);
            }
        }
        auto r = detail::expect(reply, detail::FxpData, "read", s->path.as_string_view());
        if (!r) {
            co_return unexpected(r.error());
        }
        detail::Span data = r->string();
        if (!r->ok() || data.n > n) {
            co_return unexpected(detail::protocol_error("a DATA answer longer than asked for"));
        }
        sgcl::detail::copy_bytes(buffer.data(), data.p, data.n);
        if (at_pos) {
            s->pos.store(at + data.n);
        }
        co_return data.n;
    }

    auto file::_co_read(tracked_ptr<detail::FileState> s, slice<byte> buffer, bool at_pos, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        return _co_read_into(std::move(s), std::move(buffer), at_pos, offset);
    }

    auto file::_co_read_lent(tracked_ptr<detail::FileState> s, span<byte> buffer, bool at_pos, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        return _co_read_into(std::move(s), buffer, at_pos, offset);
    }

    template<class B>
    auto file::_co_write_from(tracked_ptr<detail::FileState> s, B data, bool at_pos, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        if (s->closed.load()) {
            co_return unexpected(_closed_error(*s, "write"));
        }
        const uint64_t start = at_pos ? s->pos.load() : offset;
        deque<tracked_ptr<detail::Reply>> flight;
        size_t done = 0;
        optional<io::error> err;
        const size_t chunk = s->conn->max_write;
        while (done < data.size() || !flight.empty()) {
            while (done < data.size() && flight.size() < 64 && !err) {
                const size_t n = std::min(chunk, data.size() - done);
                // rules-lint: ok short: a handle's fields
                detail::Bytes f = _handle_fields(*s);
                detail::Writer w(f);
                w.u64(start + done).string(data.data() + done, n);
                auto r = co_await detail::co_send(s->conn, detail::FxpWrite, std::move(f));
                if (!r) {
                    err = r.error();
                    break;
                }
                flight.push_back(*r);
                done += n;
            }
            if (flight.empty()) {
                break;
            }
            auto reply = co_await detail::co_await_reply(s->conn, flight.front());
            flight.pop_front();
            auto ok = detail::expect_ok(reply, "write", s->path.as_string_view());
            if (!ok && !err) {
                err = ok.error();
            }
            if (err && done < data.size()) {
                done = data.size();   // nothing more sent; the answers in flight drained
            }
        }
        if (err) {
            co_return unexpected(*err);
        }
        if (at_pos) {
            s->pos.store(start + data.size());
        }
        co_return data.size();
    }

    auto file::_co_write(tracked_ptr<detail::FileState> s, slice<const byte> data, bool at_pos, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        return _co_write_from(std::move(s), std::move(data), at_pos, offset);
    }

    auto file::_co_write_lent(tracked_ptr<detail::FileState> s, span<const byte> data, bool at_pos, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        return _co_write_from(std::move(s), data, at_pos, offset);
    }

    auto file::_co_stat(tracked_ptr<detail::FileState> s) noexcept -> async::task<expected<file_info, io::error>> {
        if (s->closed.load()) {
            co_return unexpected(_closed_error(*s, "stat"));
        }
        auto reply = co_await detail::co_call(s->conn, detail::FxpFstat, _handle_fields(*s));
        auto r = detail::expect(reply, detail::FxpAttrs, "stat", s->path.as_string_view());
        if (!r) {
            co_return unexpected(r.error());
        }
        detail::Attrs a;
        if (!detail::read_attrs(*r, a)) {
            co_return unexpected(detail::protocol_error("malformed attributes"));
        }
        co_return detail::info_of(a, io::path::base(s->path).as_string_view());
    }

    auto file::_co_set_stat(tracked_ptr<detail::FileState> s, attributes at) noexcept -> async::task<expected<void, io::error>> {
        if (s->closed.load()) {
            co_return unexpected(_closed_error(*s, "set_stat"));
        }
        optional<file_info> cur;
        if (bool(at.accessed) != bool(at.modified) || bool(at.uid) != bool(at.gid)) {
            auto st = co_await _co_stat(s);
            if (!st) {
                co_return unexpected(st.error());
            }
            cur = *st;
        }
        // rules-lint: ok short: a handle's fields
        detail::Bytes f = _handle_fields(*s);
        detail::Writer w(f);
        detail::write_attrs(w, detail::attrs_of(at, cur ? &*cur : nullptr));
        co_return detail::expect_ok(co_await detail::co_call(s->conn, detail::FxpFsetstat, std::move(f)), "set_stat", s->path.as_string_view());
    }

    auto file::_co_sync(tracked_ptr<detail::FileState> s) noexcept -> async::task<expected<void, io::error>> {
        if (s->closed.load()) {
            co_return unexpected(_closed_error(*s, "sync"));
        }
        if (!s->conn->has("fsync@openssh.com")) {
            co_return unexpected(io::error(std::make_error_code(std::errc::not_supported), "sync", s->path));
        }
        // rules-lint: ok short: a handle's fields
        detail::Bytes f;
        detail::Writer w(f);
        w.string("fsync@openssh.com").string(s->handle);
        co_return detail::expect_ok(co_await detail::co_call(s->conn, detail::FxpExtended, std::move(f)), "sync", s->path.as_string_view());
    }

    auto file::_co_close(tracked_ptr<detail::FileState> s) noexcept -> async::task<expected<void, io::error>> {
        if (s->closed.exchange(true)) {
            co_return expected<void, io::error>();
        }
        co_return detail::expect_ok(co_await detail::co_call(s->conn, detail::FxpClose, _handle_fields(*s)), "close", s->path.as_string_view());
    }

    auto client::limits() const -> sftp::limits {
        return _get()->lim;
    }

    bool client::has_extension(string_view name) const {
        return _get()->has(name);
    }

    auto client::close() const -> expected<void, io::error> {
        (void)_get();
        // the session and the connection closed after a failed wake too, its
        // error thrown after them (DESIGN 1130): rule 5 of async, the close
        // done all the same
        async::detail::WakeWalk walk;
        walk([this] { _c->fail_with(io::error(io::errc::closed, "sftp")); });
        walk([this] { (void)_c->session.close(); });   // the channel's CLOSE posted by a task: async::go may throw where the workers cannot start
        if (_c->owns_ssh) {
            walk([this] { (void)_c->ssh.close(); });
        }
        walk.rethrow();
        return {};
    }

    bool client::is_closed() const {
        return _get()->failed.load();
    }

    async::task<expected<client, io::error>> client::_co_connect_address(string address, ssh::client::options o) noexcept {
        auto s = co_await ssh::client::async_connect(address, o);
        if (!s) {
            co_return unexpected(s.error());
        }
        auto c = co_await _co_connect(*s, true);
        if (!c) {
            (void)s->close();
        }
        co_return c;
    }

    async::task<expected<client, io::error>> client::_co_connect(ssh::client ssh, bool owns) noexcept {
        auto sess = co_await ssh.async_open_session();
        if (!sess) {
            co_return unexpected(sess.error());
        }
        auto sub = co_await sess->async_subsystem(string("sftp"));
        if (!sub) {
            (void)sess->close();
            co_return unexpected(sub.error());
        }
        tracked_ptr c = make_tracked<detail::SftpConn>();
        c->ssh = ssh;
        c->owns_ssh = owns;
        c->session = *sess;
        c->out = sess->output();
        c->in = sess->input();
        // INIT and the VERSION before the read loop: the one answer with
        // no id
        // rules-lint: ok short: an INIT packet
        detail::Bytes init;
        detail::Writer w(init);
        size_t at = detail::begin_packet(w, detail::FxpInit);
        w.u32(detail::Version);
        detail::end_packet(w, at);
        auto sent = co_await c->in.async_write(io::detail::copied_bytes(ssh::detail::bytes_of(init)));   // kept by the write: a managed copy (DESIGN 825)
        if (!sent) {
            (void)sess->close();
            co_return unexpected(sent.error());
        }
        // a server that never answers (no SFTP behind the subsystem's
        // name) ends the wait after 30 s
        ssh::detail::SessionAccess::set_read_deadline(*sess, sgcl::clock::now() + 30 * second);
        vector<byte> len(4);   // managed: the read is given a slice with its owner (DESIGN 825)
        auto h = co_await c->out.async_read_full(len.as_slice());
        const uint32_t n = h && *h == 4 ? detail::load32(reinterpret_cast<const uint8_t*>(len.data())) : 0;
        if (n < 5 || n > 65536) {
            (void)sess->close();
            co_return unexpected(h ? detail::protocol_error("no VERSION from the server") : h.error());
        }
        vector<byte> v(n);
        auto b = co_await c->out.async_read_full(v.as_slice());
        if (!b || *b != n || uint8_t(v[0]) != detail::FxpVersion) {
            (void)sess->close();
            co_return unexpected(b ? detail::protocol_error("no VERSION from the server") : b.error());
        }
        detail::Reader r(reinterpret_cast<const uint8_t*>(v.data()) + 1, n - 1);
        const uint32_t version = r.u32();
        while (r.ok() && r.left()) {
            detail::Span name = r.string();
            detail::Span data = r.string();
            if (r.ok()) {
                c->extensions.push_back(std::string(name.view()) + "=" + std::string(data.view()));
            }
        }
        if (!r.ok() || version != detail::Version) {
            (void)sess->close();
            co_return unexpected(detail::protocol_error(version != detail::Version ? "a server of another SFTP version than 3" : "a malformed VERSION"));
        }
        ssh::detail::SessionAccess::set_read_deadline(*sess, time_point());
        async::go(detail::read_loop(c));
        if (c->has("limits@openssh.com")) {
            // rules-lint: ok short: fields
            detail::Bytes f;
            detail::Writer fw(f);
            fw.string("limits@openssh.com");
            auto reply = co_await detail::co_call(c, detail::FxpExtended, std::move(f));
            auto lr = detail::expect(reply, detail::FxpExtendedReply, "limits", "");
            if (lr) {
                c->lim.max_packet_length = lr->u64();
                c->lim.max_read_length = lr->u64();
                c->lim.max_write_length = lr->u64();
                c->lim.max_open_handles = lr->u64();
                if (lr->ok()) {
                    // a read or write within what the server takes and what this side reads
                    auto pick = [](uint64_t v) { return uint32_t(v ? std::min<uint64_t>(v, detail::MaxData) : 32768); };
                    c->max_read = pick(c->lim.max_read_length);
                    c->max_write = pick(c->lim.max_write_length);
                } else {
                    c->lim = sftp::limits{};
                }
            }
        }
        co_return client(c);
    }

    auto client::_co_open(C c, string path, uint32_t pflags, io::permissions p) noexcept -> async::task<expected<file, io::error>> {
        // rules-lint: ok the program's path and attributes, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string(path.as_string_view()).u32(pflags);
        detail::Attrs a;
        if (pflags & detail::FxfCreat) {
            a.flags = detail::AttrPermissions;
            a.permissions = uint32_t(p) & 07777;
        }
        detail::write_attrs(w, a);
        auto reply = co_await detail::co_call(c, detail::FxpOpen, std::move(f));
        auto r = detail::expect(reply, detail::FxpHandle, "open", path.as_string_view());
        if (!r) {
            co_return unexpected(r.error());
        }
        detail::Span h = r->string();
        if (!r->ok() || h.n == 0 || h.n > 256) {
            co_return unexpected(detail::protocol_error("a malformed HANDLE"));
        }
        tracked_ptr s = make_tracked<detail::FileState>();
        s->conn = c;
        s->handle.assign(h.view());
        s->path = path;
        co_return detail::FileAccess::make(s);
    }

    auto client::_co_stat(C c, string path, uint8_t type) noexcept -> async::task<expected<file_info, io::error>> {
        auto reply = co_await detail::co_call(c, type, detail::path_fields(path.as_string_view()));
        auto r = detail::expect(reply, detail::FxpAttrs, type == detail::FxpStat ? "stat" : "lstat", path.as_string_view());
        if (!r) {
            co_return unexpected(r.error());
        }
        detail::Attrs a;
        if (!detail::read_attrs(*r, a)) {
            co_return unexpected(detail::protocol_error("malformed attributes"));
        }
        co_return detail::info_of(a, io::path::base(path).as_string_view());
    }

    auto client::_co_exists(C c, string path) noexcept -> async::task<expected<bool, io::error>> {
        auto st = co_await _co_stat(c, path, detail::FxpStat);
        if (st) {
            co_return true;
        }
        if (st.error().is_not_found()) {
            co_return false;
        }
        co_return unexpected(st.error());
    }

    auto client::_co_set_stat(C c, string path, attributes at) noexcept -> async::task<expected<void, io::error>> {
        optional<file_info> cur;
        if (bool(at.accessed) != bool(at.modified) || bool(at.uid) != bool(at.gid)) {
            auto st = co_await _co_stat(c, path, detail::FxpStat);
            if (!st) {
                co_return unexpected(st.error());
            }
            cur = *st;
        }
        // rules-lint: ok the program's path and attributes, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string(path.as_string_view());
        detail::write_attrs(w, detail::attrs_of(at, cur ? &*cur : nullptr));
        co_return detail::expect_ok(co_await detail::co_call(c, detail::FxpSetstat, std::move(f)), "set_stat", path.as_string_view());
    }

    auto client::_co_read_dir(C c, string path) noexcept -> async::task<expected<vector<file_info>, io::error>> {
        // rules-lint: ok a handle of at most 256 bytes (the protocol's limit, checked below as open checks it)
        std::string handle;
        {
            // the server's HANDLE packet (up to MaxPacket and its slack), in a
            // scope that ends once the handle is copied out of it: never held
            // across the READDIRs and the CLOSE (RULES 3.6 e, DESIGN 1433)
            auto reply = co_await detail::co_call(c, detail::FxpOpendir, detail::path_fields(path.as_string_view()));
            auto r = detail::expect(reply, detail::FxpHandle, "read_dir", path.as_string_view());
            if (!r) {
                co_return unexpected(r.error());
            }
            detail::Span hs = r->string();
            if (!r->ok() || hs.n == 0 || hs.n > 256) {   // an empty handle or one past 256 bytes (the protocol's limit) refused, as open refuses it
                co_return unexpected(detail::protocol_error("a malformed HANDLE"));
            }
            handle.assign(hs.view());
        }
        vector<file_info> out;
        optional<io::error> err;
        for (;;) {
            auto d = co_await detail::co_call(c, detail::FxpReaddir, detail::path_fields(handle));
            if (d && !d->empty() && (*d)[0] == detail::FxpStatus) {
                detail::Reader sr(d->data() + 5, d->size() - 5);
                if (sr.u32() == detail::FxEof) {
                    break;
                }
            }
            auto nr = detail::expect(d, detail::FxpName, "read_dir", path.as_string_view());
            if (!nr) {
                err = nr.error();
                break;
            }
            uint32_t count = nr->u32();
            for (uint32_t i = 0; i < count && nr->ok(); ++i) {
                detail::Span name = nr->string();
                (void)nr->string();
                detail::Attrs a;
                if (!detail::read_attrs(*nr, a)) {
                    break;
                }
                if (name.view() != "." && name.view() != "..") {
                    out.push_back(detail::info_of(a, name.view()));
                }
            }
            if (!nr->ok()) {
                err = detail::protocol_error("a malformed NAME");
                break;
            }
        }
        auto closed = co_await detail::co_call(c, detail::FxpClose, detail::path_fields(handle));
        if (err) {
            co_return unexpected(*err);
        }
        if (auto ok = detail::expect_ok(closed, "read_dir", path.as_string_view()); !ok) {
            co_return unexpected(ok.error());
        }
        co_return out;
    }

    auto client::_co_mkdir(C c, string path, io::permissions p) noexcept -> async::task<expected<void, io::error>> {
        // rules-lint: ok the program's path, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string(path.as_string_view());
        detail::Attrs a;
        a.flags = detail::AttrPermissions;
        a.permissions = uint32_t(p) & 07777;
        detail::write_attrs(w, a);
        co_return detail::expect_ok(co_await detail::co_call(c, detail::FxpMkdir, std::move(f)), "mkdir", path.as_string_view());
    }

    auto client::_co_mkdir_all(C c, string path, io::permissions p) noexcept -> async::task<expected<void, io::error>> {
        // the parents from the top, each one there or made
        // rules-lint: ok the program's path, held for the call it awaits
        std::vector<std::string> parts;
        std::string_view v = path.as_string_view();
        // rules-lint: ok the program's path, held for the call it awaits
        std::string prefix = !v.empty() && v[0] == '/' ? "/" : "";
        size_t from = 0;
        while (from <= v.size()) {
            size_t slash = v.find('/', from);
            std::string_view part = v.substr(from, slash == std::string_view::npos ? std::string_view::npos : slash - from);
            if (!part.empty() && part != ".") {
                parts.emplace_back(part);
            }
            if (slash == std::string_view::npos) {
                break;
            }
            from = slash + 1;
        }
        // rules-lint: ok the program's path, held for the call it awaits
        std::string at = prefix;
        for (size_t i = 0; i < parts.size(); ++i) {
            if (!at.empty() && at.back() != '/') {
                at += '/';
            }
            at += parts[i];
            auto st = co_await _co_stat(c, string(at), detail::FxpStat);
            if (st) {
                if (!st->is_directory()) {
                    co_return unexpected(io::error(std::make_error_code(std::errc::not_a_directory), "mkdir_all", string(at)));
                }
                continue;
            }
            if (!st.error().is_not_found()) {
                co_return unexpected(st.error());
            }
            auto m = co_await _co_mkdir(c, string(at), p);
            if (!m) {
                // made meanwhile by another: a directory there now is fine
                auto again = co_await _co_stat(c, string(at), detail::FxpStat);
                if (!again || !again->is_directory()) {
                    co_return unexpected(m.error());
                }
            }
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_remove(C c, string path) noexcept -> async::task<expected<void, io::error>> {
        auto r = co_await _co_path_op(c, detail::FxpRemove, path, "remove");
        if (r) {
            co_return r;
        }
        auto st = co_await _co_stat(c, path, detail::FxpLstat);
        if (st && st->is_directory()) {
            co_return co_await _co_path_op(c, detail::FxpRmdir, path, "remove");
        }
        co_return r;
    }

    // A tree removed, 256 directories deep below path past depth (a
    // server's directories nest as deep as it lists them): a loop over the
    // directories open, not a call a level (DESIGN 545, 1213); a frame is a
    // directory's path, its entries as listed and the next of them, kept in
    // the coroutine's frame
    auto client::_co_remove_all(C c, string path, int depth) noexcept -> async::task<expected<void, io::error>> {
        struct Open {
            string path;
            vector<file_info> entries;
            size_t next = 0;
        };
        vector<Open> open;
        string at = path;   // the entry to remove next
        for (;;) {
            auto st = co_await _co_stat(c, at, detail::FxpLstat);
            if (!st) {
                if (!st.error().is_not_found()) {
                    co_return unexpected(st.error());
                }
            } else if (st->is_directory()) {
                if (depth + int(open.size()) > 256) {
                    co_return unexpected(io::error(std::make_error_code(std::errc::too_many_symbolic_link_levels), "remove_all", at));
                }
                auto entries = co_await _co_read_dir(c, at);
                if (!entries) {
                    co_return unexpected(entries.error());
                }
                open.push_back(Open{at, std::move(*entries), 0});
            } else {
                auto r = co_await _co_path_op(c, detail::FxpRemove, at, "remove_all");
                if (!r) {
                    co_return r;
                }
            }
            // the next entry of the innermost directory open; a directory
            // emptied is removed
            for (;;) {
                if (open.empty()) {
                    co_return expected<void, io::error>();
                }
                Open& o = open.back();
                if (o.next < o.entries.size()) {
                    at = io::path::join(o.path, o.entries[o.next++].name);
                    break;
                }
                const string done = o.path;
                open.pop_back();
                auto r = co_await _co_path_op(c, detail::FxpRmdir, done, "remove_all");
                if (!r) {
                    co_return r;
                }
            }
        }
    }

    auto client::_co_rename(C c, string from, string to) noexcept -> async::task<expected<void, io::error>> {
        if (c->has("posix-rename@openssh.com")) {
            co_return co_await _co_two_paths_ext(c, "posix-rename@openssh.com", from, to, "rename");
        }
        // rules-lint: ok the program's paths, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string(from.as_string_view()).string(to.as_string_view());
        co_return detail::expect_ok(co_await detail::co_call(c, detail::FxpRename, std::move(f)), "rename", from.as_string_view());
    }

    auto client::_co_symlink(C c, string target, string link) noexcept -> async::task<expected<void, io::error>> {
        // OpenSSH's order: the target first, the link second
        // rules-lint: ok the program's paths, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string(target.as_string_view()).string(link.as_string_view());
        co_return detail::expect_ok(co_await detail::co_call(c, detail::FxpSymlink, std::move(f)), "symlink", link.as_string_view());
    }

    auto client::_co_two_paths_ext(C c, const char* name, string a, string b, const char* op) noexcept -> async::task<expected<void, io::error>> {
        if (!c->has(name)) {
            co_return unexpected(io::error(std::make_error_code(std::errc::not_supported), op, a));
        }
        // rules-lint: ok the program's paths, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string(name).string(a.as_string_view()).string(b.as_string_view());
        co_return detail::expect_ok(co_await detail::co_call(c, detail::FxpExtended, std::move(f)), op, a.as_string_view());
    }

    auto client::_co_home(C c) noexcept -> async::task<expected<string, io::error>> {
        if (c->has("home-directory")) {
            // rules-lint: ok short: fields
            detail::Bytes f;
            detail::Writer w(f);
            w.string("home-directory").string("");
            auto r = detail::one_name(co_await detail::co_call(c, detail::FxpExtended, std::move(f)), "home_dir", "");
            if (r) {
                co_return r;
            }
        }
        co_return co_await _co_name(c, detail::FxpRealpath, string("."), "home_dir");
    }

    auto client::_co_stat_fs(C c, string path) noexcept -> async::task<expected<file_system_info, io::error>> {
        if (!c->has("statvfs@openssh.com")) {
            co_return unexpected(io::error(std::make_error_code(std::errc::not_supported), "stat_fs", path));
        }
        // rules-lint: ok the program's path, held for the call it awaits
        detail::Bytes f;
        detail::Writer w(f);
        w.string("statvfs@openssh.com").string(path.as_string_view());
        auto reply = co_await detail::co_call(c, detail::FxpExtended, std::move(f));
        auto r = detail::expect(reply, detail::FxpExtendedReply, "stat_fs", path.as_string_view());
        if (!r) {
            co_return unexpected(r.error());
        }
        file_system_info v;
        v.block_size = r->u64();
        v.fragment_size = r->u64();
        v.blocks = r->u64();
        v.blocks_free = r->u64();
        v.blocks_available = r->u64();
        v.files = r->u64();
        v.files_free = r->u64();
        v.files_available = r->u64();
        v.id = r->u64();
        v.flags = r->u64();
        v.max_name_length = r->u64();
        if (!r->ok()) {
            co_return unexpected(detail::protocol_error("a malformed statvfs answer"));
        }
        co_return v;
    }

    auto client::_co_pull(C c, string path, function<async::task<optional<io::error>>(uint64_t offset, const uint8_t* p, size_t n)> sink) noexcept -> async::task<expected<uint64_t, io::error>> {
        auto f = co_await _co_open(c, path, detail::FxfRead, io::permissions(0));
        if (!f) {
            co_return unexpected(f.error());
        }
        const tracked_ptr<detail::FileState> s = detail::FileAccess::make_state(*f);
        const uint32_t chunk = c->max_read;
        const size_t window = detail::window_of(chunk);
        struct Ask {
            uint64_t offset;
            uint32_t length;
            tracked_ptr<detail::Reply> reply;
        };
        deque<Ask> flight;
        uint64_t next = 0, end = 0;
        bool eof = false;
        optional<io::error> err;
        // rules-lint: ok the program's file's ranges, held for the call it awaits
        std::vector<std::pair<uint64_t, uint32_t>> again;
        auto ask = [&](uint64_t offset, uint32_t length) -> async::task<bool> {
            // rules-lint: ok short: a handle's fields
            detail::Bytes fl;
            detail::Writer w(fl);
            w.string(s->handle).u64(offset).u32(length);
            auto r = co_await detail::co_send(c, detail::FxpRead, std::move(fl));
            if (!r) {
                err = r.error();
                co_return false;
            }
            flight.push_back(Ask{offset, length, *r});
            co_return true;
        };
        for (;;) {
            while (!err && flight.size() < window && (!again.empty() || !eof)) {
                if (!again.empty()) {
                    auto [o, l] = again.back();
                    again.pop_back();
                    if (!co_await ask(o, l)) {
                        break;
                    }
                } else {
                    if (!co_await ask(next, chunk)) {
                        break;
                    }
                    next += chunk;
                }
            }
            if (flight.empty()) {
                break;
            }
            Ask a = std::move(flight.front());
            flight.pop_front();
            auto reply = co_await detail::co_await_reply(c, a.reply);
            if (err) {
                continue;   // the rest drained
            }
            if (reply && !reply->empty() && (*reply)[0] == detail::FxpStatus) {
                detail::Reader sr(reply->data() + 5, reply->size() - 5);
                if (sr.u32() == detail::FxEof) {
                    eof = true;
                    continue;
                }
            }
            auto r = detail::expect(reply, detail::FxpData, "read", path.as_string_view());
            if (!r) {
                err = r.error();
                continue;
            }
            detail::Span data = r->string();
            if (!r->ok() || data.n > a.length) {
                err = detail::protocol_error("a DATA answer longer than asked for");
                continue;
            }
            if (data.n) {
                if (auto e = co_await sink(a.offset, data.p, data.n)) {
                    err = *e;
                    continue;
                }
                end = std::max(end, a.offset + data.n);
            }
            if (data.n < a.length && data.n) {
                again.emplace_back(a.offset + data.n, uint32_t(a.length - data.n));
            } else if (data.n == 0) {
                eof = true;
            }
        }
        auto closed = co_await f->async_close();
        if (err) {
            co_return unexpected(*err);
        }
        if (!closed) {
            co_return unexpected(closed.error());
        }
        co_return end;
    }

    auto client::_co_read_file(C c, string path) noexcept -> async::task<expected<vector<byte>, io::error>> {
        auto st = co_await _co_stat(c, path, detail::FxpStat);
        vector<byte> buf;
        // the size STAT gives is the server's word: 64 KiB set aside
        // first, then twice what came up to that size (IngressReserve;
        // a STAT of 256 MiB for a file of 10 bytes took 256 MiB)
        const uint64_t declared = st && st->size > 0 && st->size < (uint64_t(1) << 32) ? st->size : 0;
        const sgcl::detail::IngressReserve r{.declared = declared};
        if (declared) {
            buf.reserve(r.initial());
        }
        auto got = co_await _co_pull(c, path, [&buf, &r, declared](uint64_t offset, const uint8_t* p, size_t n) -> async::task<optional<io::error>> {
            if (buf.size() < offset + n) {
                const size_t need = size_t(offset + n);
                if (need > buf.capacity()) {
                    buf.reserve(std::max(need, need <= declared ? r.next(buf.capacity()) : buf.capacity() * 2));
                }
                buf.resize(need);
            }
            sgcl::detail::copy_bytes(buf.data() + offset, p, n);
            co_return nullopt;
        });
        if (!got) {
            co_return unexpected(got.error());
        }
        buf.resize(size_t(*got));
        co_return buf;
    }

    auto client::_co_read_text(C c, string path) noexcept -> async::task<expected<string, io::error>> {
        auto b = co_await _co_read_file(c, path);
        if (!b) {
            co_return unexpected(b.error());
        }
        co_return string(std::string_view(reinterpret_cast<const char*>(b->data()), b->size()));
    }

    auto client::_co_write_file(C c, string path, slice<const byte> data, io::permissions p) noexcept -> async::task<expected<void, io::error>> {
        auto f = co_await _co_open(c, path, detail::FxfWrite | detail::FxfCreat | detail::FxfTrunc, p);
        if (!f) {
            co_return unexpected(f.error());
        }
        auto w = co_await f->async_write_at(data, 0);
        auto closed = co_await f->async_close();
        if (!w) {
            co_return unexpected(w.error());
        }
        co_return closed;
    }

    // The span read where it lies: the caller waits for this task, so its
    // memory outlives every write (no copy, no slice without an owner)
    auto client::_co_write_file_lent(C c, string path, span<const byte> data, io::permissions p) noexcept -> async::task<expected<void, io::error>> {
        auto f = co_await _co_open(c, path, detail::FxfWrite | detail::FxfCreat | detail::FxfTrunc, p);
        if (!f) {
            co_return unexpected(f.error());
        }
        auto w = co_await detail::FileAccess::write_lent(*f, data, 0);
        auto closed = co_await f->async_close();
        if (!w) {
            co_return unexpected(w.error());
        }
        co_return closed;
    }

    namespace detail {
        void check_times(const attributes& a, const char* who) {
            auto fits = [](const optional<io::file_time>& t) {
                if (!t) {
                    return true;
                }
                const int64_t s = std::chrono::floor<std::chrono::seconds>(t->time_since_epoch()).count();
                return s >= 0 && s <= int64_t(UINT32_MAX);
            };
            if (!fits(a.accessed) || !fits(a.modified)) {
                throw invalid_argument(std::string(who) + ": a time outside what SFTP version 3 carries (1970-01-01 to 2106-02-07T06:28:15Z)");
            }
        }
    }

    auto client::_co_upload(C c, string local, string remote) noexcept -> async::task<expected<uint64_t, io::error>> {
        auto src = co_await io::async_open(local);
        if (!src) {
            co_return unexpected(src.error());
        }
        auto f = co_await _co_open(c, remote, detail::FxfWrite | detail::FxfCreat | detail::FxfTrunc, io::permissions(0666));
        if (!f) {
            (void)src->close();
            co_return unexpected(f.error());
        }
        const tracked_ptr<detail::FileState> s = detail::FileAccess::make_state(*f);
        const size_t chunk = c->max_write;
        const size_t window = detail::window_of(chunk);
        deque<tracked_ptr<detail::Reply>> flight;
        uint64_t sent = 0;
        bool end = false;
        optional<io::error> err;
        vector<byte> block;   // managed: the file's read runs on the pool and is given a slice with its owner (DESIGN 825)
        sgcl::detail::VectorOverwrite::resize(block, chunk);   // only the bytes a read wrote are sent
        while (!end || !flight.empty()) {
            while (!end && !err && flight.size() < window) {
                auto n = co_await src->async_read_at(block.as_slice(), sent);
                if (!n) {
                    err = n.error();
                    break;
                }
                if (*n == 0) {
                    end = true;
                    break;
                }
                // rules-lint: ok short: a handle's fields
                detail::Bytes fl;
                detail::Writer w(fl);
                w.string(s->handle).u64(sent).string(block.data(), *n);
                auto r = co_await detail::co_send(c, detail::FxpWrite, std::move(fl));
                if (!r) {
                    err = r.error();
                    break;
                }
                flight.push_back(*r);
                sent += *n;
            }
            if (err) {
                end = true;
            }
            if (flight.empty()) {
                break;
            }
            auto reply = co_await detail::co_await_reply(c, flight.front());
            flight.pop_front();
            auto ok = detail::expect_ok(reply, "upload", remote.as_string_view());
            if (!ok && !err) {
                err = ok.error();
                end = true;
            }
        }
        (void)src->close();
        auto closed = co_await f->async_close();
        if (err) {
            co_return unexpected(*err);
        }
        if (!closed) {
            co_return unexpected(closed.error());
        }
        co_return sent;
    }

    auto client::_co_download(C c, string remote, string local) noexcept -> async::task<expected<uint64_t, io::error>> {
        auto dst = co_await io::async_open(local, io::open_flags::write | io::open_flags::create | io::open_flags::truncate, io::permissions(0666));
        if (!dst) {
            co_return unexpected(dst.error());
        }
        io::file out = *dst;
        auto got = co_await _co_pull(c, remote, [out](uint64_t offset, const uint8_t* p, size_t n) -> async::task<optional<io::error>> {
            auto w = co_await out.async_write_at(io::detail::copied_bytes(ssh::detail::bytes_of(p, n)), offset);   // kept by the write (the pool): a managed copy (DESIGN 825)
            if (!w) {
                co_return w.error();
            }
            co_return nullopt;
        });
        auto closed = out.close();
        if (!got) {
            co_return unexpected(got.error());
        }
        if (!closed) {
            co_return unexpected(closed.error());
        }
        co_return *got;
    }
}

namespace sgcl::inline v1::net::sftp::detail {
    auto FileState::read(span<byte> buffer) -> expected<size_t, io::error> {
        return FileAccess::make(tracked_ptr<FileState>(this)).read(buffer);
    }

    auto FileState::async_read(slice<byte> buffer) noexcept -> async::task<expected<size_t, io::error>> {
        return FileAccess::make(tracked_ptr<FileState>(this)).async_read(buffer);
    }

    auto FileState::write(span<const byte> data) -> expected<size_t, io::error> {
        return FileAccess::make(tracked_ptr<FileState>(this)).write(data);
    }

    auto FileState::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
        return FileAccess::make(tracked_ptr<FileState>(this)).async_write(data);
    }

    auto FileState::close() -> expected<void, io::error> {
        return FileAccess::make(tracked_ptr<FileState>(this)).close();
    }

    auto FileState::async_close() noexcept -> async::task<expected<void, io::error>> {
        return FileAccess::make(tracked_ptr<FileState>(this)).async_close();
    }

    auto FileState::read_at(span<byte> buffer, uint64_t offset) -> expected<size_t, io::error> {
        return FileAccess::make(tracked_ptr<FileState>(this)).read_at(buffer, offset);
    }

    auto FileState::async_read_at(slice<byte> buffer, uint64_t offset) noexcept -> async::task<expected<size_t, io::error>> {
        return FileAccess::make(tracked_ptr<FileState>(this)).async_read_at(buffer, offset);
    }

    auto FileState::seek(int64_t offset, io::seek_from from) -> expected<uint64_t, io::error> {
        return FileAccess::make(tracked_ptr<FileState>(this)).seek(offset, from);
    }

    auto FileState::stream_size() -> expected<uint64_t, io::error> {
        return FileAccess::make(tracked_ptr<FileState>(this)).stream_size();
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const ReaderTable& reader_table<net::sftp::detail::FileState>() noexcept {
        return make_reader_table<net::sftp::detail::FileState>();
    }

    template<>
    const WriterTable& writer_table<net::sftp::detail::FileState>() noexcept {
        return make_writer_table<net::sftp::detail::FileState>();
    }

    template<>
    const RandomTable& random_table<net::sftp::detail::FileState>() noexcept {
        return make_random_table<net::sftp::detail::FileState>();
    }
}

namespace sgcl::inline v1::net::sftp {
    auto file::async_truncate(uint64_t size) const -> async::task<expected<void, io::error>> {
        attributes a;
        a.size = size;
        return _co_set_stat(_get(), a);
    }

    auto client::async_open(const string& path, io::open_flags flags,
                                                      io::permissions p) const -> async::task<expected<file, io::error>> {
        return _co_open(_get(), path, detail::pflags_of(flags), p);
    }

    auto client::async_chmod(const string& path, io::permissions p) const -> async::task<expected<void, io::error>> {
        attributes a;
        a.mode = p;
        return _co_set_stat(_get(), path, a);
    }

    // The times checked before the task is made: a time SFTP version 3
    // cannot carry is the caller's mistake (module review D2)
    auto file::async_set_stat(const attributes& a) const -> async::task<expected<void, io::error>> {
        detail::check_times(a, "sftp::file::set_stat");
        return _co_set_stat(_get(), a);
    }

    auto client::async_set_stat(const string& path, const attributes& a) const -> async::task<expected<void, io::error>> {
        detail::check_times(a, "sftp::client::set_stat");
        return _co_set_stat(_get(), path, a);
    }

    auto client::async_set_modified(const string& path, io::file_time t) const -> async::task<expected<void, io::error>> {
        attributes a;
        a.modified = t;
        detail::check_times(a, "sftp::client::set_modified");
        return _co_set_stat(_get(), path, a);
    }

    auto client::write_file(const string& path, string_view text, io::permissions p) const -> expected<void, io::error> {
        return async_write_file(path, text, p).wait();
    }

    // The view copied into a string here, before the task starts: the task
    // keeps the text until it ends (RULES pitfall 22)
    auto client::async_write_file(const string& path, string_view text, io::permissions p) const -> async::task<expected<void, io::error>> {
        return _co_write_file(_get(), path, slice<const byte>(string(text)), p);
    }
}

namespace sgcl::inline v1::net::sftp {
    auto client::_co_path_op(C c, uint8_t type, string path, const char* op) noexcept -> async::task<expected<void, io::error>> {
        co_return detail::expect_ok(co_await detail::co_call(c, type, detail::path_fields(path.as_string_view())), op, path.as_string_view());
    }

    auto client::_co_name(C c, uint8_t type, string path, const char* op) noexcept -> async::task<expected<string, io::error>> {
        co_return detail::one_name(co_await detail::co_call(c, type, detail::path_fields(path.as_string_view())), op, path.as_string_view());
    }
}

namespace sgcl::inline v1::net::sftp {
    auto client::async_connect(ssh::client c) -> async::task<expected<client, io::error>> {
        io::detail::held(c, "net::ssh::client");   // an empty client: its logic_error at the call, before a task (DESIGN 1100)
        return _co_connect(std::move(c), false);
    }

    auto client::async_connect(string address, ssh::client::options o) -> async::task<expected<client, io::error>> {
        for (const auto& k : o.keys) {
            io::detail::held(k, "net::ssh::private_key");   // an empty key: its logic_error at the call, before a task (DESIGN 1100)
        }
        return _co_connect_address(std::move(address), std::move(o));
    }
}
