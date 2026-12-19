//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/ssh/detail/conn.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <src/net/ssh/detail/conn.h>
#include <src/net/connection_state.h>
#include <src/net/detail/lent.h>
#include <src/net/ssh/detail/kex.h>
#include <src/net/ssh/detail/wire.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::ssh::detail {
    VersionScan scan_version(const uint8_t* p, size_t n, bool client, size_t& lines, size_t& used, std::string& version, const char*& why) {
        used = 0;
        for (;;) {
            size_t nl = SIZE_MAX;
            for (size_t i = used; i < n; ++i) {
                if (p[i] == '\n') {
                    nl = i;
                    break;
                }
            }
            if (nl == SIZE_MAX) {
                if (n - used > 255) {
                    why = "a version line longer than 255 bytes";
                    return VersionScan::failed;
                }
                return VersionScan::more;
            }
            std::string_view v(reinterpret_cast<const char*>(p + used), nl - used);
            used = nl + 1;
            if (v.size() > 255) {
                why = "a version line longer than 255 bytes";
                return VersionScan::failed;
            }
            if (!v.empty() && v.back() == '\r') {
                v.remove_suffix(1);
            }
            if (v.substr(0, 4) == "SSH-") {
                if (v.substr(0, 8) != "SSH-2.0-" && v.substr(0, 9) != "SSH-1.99-") {
                    why = "protocol version not supported";
                    return VersionScan::failed;
                }
                for (char c : v) {
                    if (uint8_t(c) < 0x20 || uint8_t(c) > 0x7E) {
                        why = "a version line with control characters";
                        return VersionScan::failed;
                    }
                }
                version.assign(v);
                return VersionScan::done;
            }
            if (!client || ++lines > 1024) {
                why = "no SSH version line";
                return VersionScan::failed;
            }
        }
    }

    auto SshConn::co_fill(size_t n) noexcept -> async::task<expected<void, io::error>> {
        Transport& tr = *t;
        while (tr.rend - tr.rpos < n) {
            if (tr.rbuf.size() - tr.rpos < n || tr.rend == tr.rbuf.size()) {
                // the unread bytes to the front
                size_t have = tr.rend - tr.rpos;
                if (tr.rpos) {
                    sgcl::detail::move_bytes(tr.rbuf.data(), tr.rbuf.data() + tr.rpos, have);
                    // The unread bytes are ciphertext but for the head of
                    // the packet at rpos, which length() decrypted in place
                    // when the cipher is CTR with a MAC over the plaintext
                    // (head_size() 16: the length, the padding length and
                    // the payload's first 11 bytes); what of the head the
                    // move did not overwrite is zeroed at its old place,
                    // never left there for later traffic (RULES 3.17;
                    // DESIGN 1056, review D2). At most 16 bytes, on a
                    // compaction alone; nothing for the other ciphers
                    if (tr.in->head_size() == 16) {
                        const size_t from = std::max(have, tr.rpos);
                        const size_t to = tr.rpos + std::min<size_t>(have, 16);
                        if (to > from) {
                            crypto::detail::secure_zero(tr.rbuf.data() + from, to - from);
                        }
                    }
                }
                tr.rpos = 0;
                tr.rend = have;
                // grown only when full, and n is what a packet's
                // length field declares: 64 KiB, then twice the bytes
                // that came, never past n (IngressReserve; a stalled
                // header declaring 256 KiB took 256 KiB, zeroed)
                if (tr.rend == tr.rbuf.size()) {
                    const size_t want = std::max<size_t>(sgcl::detail::IngressReserve{.declared = n}.next(have), 64 * 1024);
                    // exactly: the steps above are the growth. Packets are
                    // opened in place, so the block left holds plaintext:
                    // a new one, the unread bytes copied, the old zeroed
                    // whole before it goes (RULES 3.17, fix-list 991)
                    Bytes grown;
                    grown.reserve(want);
                    grown.assign(tr.rbuf.begin(), tr.rbuf.begin() + ptrdiff_t(have));
                    grown.resize(want);
                    wipe_block(tr.rbuf);
                    tr.rbuf.swap(grown);
                }
            }
            // the transport tried without a frame (ConnImpl::try_read) and
            // its readiness awaited in this frame; the waiting read when
            // it cannot be tried
            // rules-lint: ok V3: room lies in tr.rbuf, plain memory that only this reading chain changes (wipe_in at the read loop's end), and the chain awaits this read to its end
            const auto room = mutable_bytes_of(tr.rbuf.data() + tr.rend, tr.rbuf.size() - tr.rend);
            auto& impl = net::detail::ConnectionAccess::impl(transport);
            size_t got = 0;
            for (;;) {
                bool slow = false;
                auto tried = impl.try_read(room, slow);
                if (slow) {
                    auto r = co_await net::detail::async_lent_read(transport, room);
                    if (!r) {
                        co_return fail(r);
                    }
                    got = *r;
                    break;
                }
                if (!tried) {
                    co_return fail(tried);
                }
                if (*tried) {
                    got = **tried;
                    break;
                }
                if (auto ready = co_await impl.raw_readable(); !ready) {
                    co_return fail(ready);
                }
            }
            if (got == 0) {
                co_return fail(ssh_error(net::errc::ssh_disconnected, describe() + ": the connection ended"));
            }
            tr.rend += got;
        }
        co_return expected<void, io::error>();
    }

    size_t SshConn::channel_count() {
        std::lock_guard<std::mutex> g(_ch_m);
        size_t live = 0;
        for (auto& c : _channels) {
            live += c ? 1 : 0;
        }
        return live;
    }

    void SshConn::eof_soon(const tracked_ptr<ChannelImpl>& c) {
        if (c->write_lock.try_lock()) {
            // let go of on every way out: post may throw where the workers
            // cannot start (rule 5 of async: its flusher, or the task that
            // ends the connection after a refused write, queued all the
            // same), and the channel's writes would wait for the lock for
            // good (DESIGN 1433)
            async::mutex::guard held(c->write_lock);
            _post_eof(c);
            return;
        }
        async::go(_eof_task(tracked_ptr<SshConn>(this), c));
    }

    void SshConn::_post_eof(const tracked_ptr<ChannelImpl>& c) {
        {
            std::lock_guard<std::mutex> g(c->m);
            if (c->eof_out || c->close_out || c->close_in || c->conn_gone || c->closing) {
                return;
            }
            c->eof_out = true;
            Bytes b;
            Writer w(b);
            w.u8(MsgChannelEof).u32(c->remote_id);
            // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
            post(std::move(b));
        }
        c->wake();
    }

    bool SshConn::_strict_offered(const uint8_t* p, size_t n) const {
        Kexinit k;
        if (!read_kexinit(p, n, k)) {
            return false;
        }
        return contains_name(k.lists[ListKex], is_client ? StrictServer : StrictClient);
    }

    void SshConn::_post_kexinit(bool first) {
        bool start = false;
        {
            std::lock_guard<std::mutex> g(_q);
            _post_kexinit_locked(first);
            if (!_flushing) {
                _flushing = true;
                start = true;
            }
        }
        if (start) {
            async::go(_flush(tracked_ptr<SshConn>(this)));
        }
    }

    bool SshConn::_start_out(optional<async::task<expected<size_t, io::error>>>& rest, optional<io::error>* refused) {
        Transport& tr = *t;
        if (tr.wbuf.empty()) {
            return true;
        }
        auto st = net::detail::ConnectionAccess::impl(transport).start_lent_write(span<const byte>(reinterpret_cast<const byte*>(tr.wbuf.data()), tr.wbuf.size()));
        if (st.rest) {
            rest = std::move(st.rest);
            return false;
        }
        if (!st.done && refused) [[unlikely]] {
            _out_let_go();
            *refused = st.done.error();
            return true;
        }
        _out_done(st.done);
        return true;
    }

    bool ChannelImpl::_deliver_locked(int stream, const uint8_t* p, size_t n, bool& dropped) {
        {
            std::lock_guard<std::mutex> g(m);
            if (n > local_window || eof_in || close_in) {
                return false;
            }
            if (discard) {   // nobody reads: dropped, its window given back once half of it is (one adjust, not one a packet)
                dropped = true;
                local_window -= uint32_t(n);
                consumed += uint32_t(n);
                if (consumed >= local_window_size / 2 && !close_out) {
                    Bytes a;
                    Writer w(a);
                    w.u8(MsgChannelWindowAdjust).u32(remote_id).u32(consumed);
                    local_window += consumed;
                    consumed = 0;
                    // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                    conn->post(std::move(a));
                }
                return true;
            }
            local_window -= uint32_t(n);
            CountedBytes& b = in[stream];
            if (in_pos[stream] == b.size()) {
                sgcl::detail::clear_buffer(b);
                in_pos[stream] = 0;
            } else if (in_pos[stream] > 65536 && in_pos[stream] * 2 > b.size()) {
                b.erase(b.begin(), b.begin() + ptrdiff_t(in_pos[stream]));
                in_pos[stream] = 0;
            }
            b.insert(b.end(), p, p + n);
        }
        wake();
        return true;
    }
}
