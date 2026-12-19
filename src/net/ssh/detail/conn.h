//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/io/error.h>
#include <src/net/ssh/detail/cipher.h>
#include <src/net/ssh/detail/kex.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>
#include <src/net/ssh/detail/zlib.h>
#include <src/async/wake_walk.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <src/net/detail/limits.h>
#include <src/net/detail/write_idle.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// An SSH connection over a transport (RFC 4253 and RFC 4254): the version
// exchange, the binary packets, the key exchanges, the channels; either
// side, the client's and the server's particular parts in their classes
// below it (client.h, server.h).
//
// How the work is split, so that nothing waits on what waits on it:
//
//   - One reader, the connection's read loop (a task from the first key
//     exchange's end to the connection's), reads a packet, opens it and
//     acts on it without waiting: channel data goes into the channel's
//     buffer, a reply the reader owes (a channel request's answer, a
//     window, a key exchange's messages) is posted to a queue. The read
//     loop never takes the write side's lock, so a peer that writes while
//     it reads is always read.
//   - Writers take the write lock, seal and write: a task's or a thread's
//     own messages (channel data, requests) directly, and the posted ones
//     through a flusher task that the first post starts. The posts of a
//     key exchange go first; while one runs (from our KEXINIT to our
//     NEWKEYS) no other message is sealed (RFC 4253 §7.1), and the writers
//     wait for its end at a gate.
//   - A key exchange is a machine the read loop drives: the peer's KEXINIT
//     (ours posted if it is not out yet), the method's messages, NEWKEYS
//     both ways; the keys of the writing direction are installed by the
//     writer that seals our NEWKEYS, those of the reading direction by the
//     read loop when the peer's comes. A new exchange starts after 1 GB
//     either way, 2^31 packets either way or an hour (configurable), or
//     when the peer asks.
//   - What the read loop posts is counted until it is sealed (a Backlog):
//     past PostedHighWater the read loop reads nothing more until the
//     flusher has taken it down to half, so that a peer that sends and
//     does not read meets TCP's backpressure instead of growing the queue.
//     During a key exchange nothing of the queue goes out until the
//     peer's messages come, so a peer that goes past the mark then is
//     ended.
//
// Every key and every packet buffer is unmanaged (the Transport below,
// held by a unique_ptr), the keys zeroed when replaced and when the
// connection goes.
namespace sgcl::inline v1::net::ssh::detail {
    using sgcl::io::detail::fail;

    class SshConn;
    class ChannelImpl;

    inline constexpr std::string_view SoftwareVersion = "SSH-2.0-SGCL_1.0";

    // The bytes the read loop may have posted and not yet sealed before it
    // stops reading (net::detail::Backlog's default: 1 MB), and what one
    // posted message costs beside its payload (its slot of the queue, its
    // payload's block): a peer's 5-byte UNIMPLEMENTED counts as 69 bytes
    inline constexpr size_t PostedHighWater = net::detail::Backlog::DefaultHighWater;
    inline constexpr size_t PostedItemCost = 64;

    // RFC 4344 §3.1: at most 2^32 packets under one key (chacha20-poly1305's
    // nonce is the sequence number); a new exchange after 2^31 either way,
    // as OpenSSH starts one
    inline constexpr uint64_t RekeyPackets = uint64_t(1) << 31;

    // The module's own errors, op "ssh"
    inline io::error ssh_error(net::errc code, std::string_view text) noexcept {
        return io::error(net::make_error_code(code), "ssh", string(text));
    }

    // What a connection is made with (the options of the client and the
    // server, copied)
    struct ConnSettings {
        Preferences prefs = default_preferences();
        uint64_t rekey_bytes = uint64_t(1) << 30;
        duration rekey_interval = 3600 * second;
        duration keepalive_interval = duration::zero();
        int keepalive_count_max = 3;
        uint32_t window = 2 * 1024 * 1024;   // a channel's window, as OpenSSH's
        uint32_t max_packet = 32768;         // a channel's largest data packet
        uint32_t max_channels = 64;
    };

    enum class VersionScan : uint8_t {
        more,     // more bytes needed
        done,     // the peer's version line read
        failed,   // why says why
    };

    // The peer's version line out of the bytes come so far (RFC 4253 §4.2):
    // lines before it passed over on the client's side (at most 1024 of
    // them, `lines` counting across calls), none on the server's; a line at
    // most 255 bytes, CR LF or LF at its end, "SSH-2.0-" or "SSH-1.99-" in
    // front, printable ASCII. `used` is what was taken of the bytes
    SGCL_API VersionScan scan_version(const uint8_t* p, size_t n, bool client, size_t& lines, size_t& used, std::string& version, const char*& why);

    // The unmanaged state of the packets: the keys, the sequence numbers,
    // the buffers, the compression. The four buffers hold plaintext (the
    // packets are opened and sealed in place; on a server a userauth
    // password request and keyboard-interactive's answers among them): no
    // block of theirs is let go unzeroed (RULES 3.17, fix-list 991), and no
    // packet's plaintext waits in them for later traffic to overwrite it
    // (module review X2): a packet opened in rbuf (and its payload
    // decompressed in plain) is zeroed once it is acted on (wipe_packet),
    // a compressed payload in zbuf once it is sealed; wbuf holds the
    // sealed packet, ciphertext. A growth copies into a new block and
    // zeroes the old one (wiping_room, grow_buffer); the reading side's
    // (rbuf, plain, the inflater's window) are zeroed and let go when the
    // read loop ends, the writing side's (wbuf, zbuf, the deflater's
    // window and symbols) when the connection has failed and the write
    // lock is free (SshConn::_wipe_out), a compression state when a
    // NEWKEYS replaces it (new_zin, new_zout), and the destructor zeroes
    // what is left, the net for a connection that never got so far. What
    // stays while the connection lives: the compressors' windows (up to
    // 64 KiB of the payloads read and 96 KiB of those written since the
    // last NEWKEYS, after the authentication only), which their streams
    // need for the next payload. Outside the transport, a channel's data
    // waits in the channel's buffer until read, and what is read there
    // until later data overwrites it or the channel goes (ChannelImpl::in)
    struct Transport {
        Transport() = default;
        Transport(const Transport&) = delete;
        Transport& operator=(const Transport&) = delete;

        ~Transport() {
            wipe_in();
            wipe_out();
        }

        // The last packet opened, zeroed once it is acted on (its handling
        // ends: the read loop's dispatch, the first exchange's step): its
        // bytes in rbuf (the plaintext opened in place, its length, padding
        // and MAC with it) and its payload decompressed in plain. Nothing of
        // a packet waits in the reading side's buffers for later traffic to
        // overwrite it (RULES 3.17; module review X2: a password's
        // USERAUTH_REQUEST, keyboard-interactive's answers, a passphrase
        // typed into a session). The cost: one zeroing of each packet's
        // bytes after its use
        void wipe_packet() noexcept {
            if (last_n) {
                crypto::detail::secure_zero(rbuf.data() + last_at, last_n);
                last_n = 0;
            }
            if (!plain.empty()) {
                crypto::detail::secure_zero(plain.data(), plain.size());
                plain.clear();
            }
        }

        // The reading side's buffers zeroed and let go (the read loop's end)
        void wipe_in() noexcept {
            wipe_block(rbuf);
            wipe_block(plain);
            rpos = 0;
            rend = 0;
            last_n = 0;
            if (zin) {
                zin->wipe();
            }
        }

        // The compression of a direction started anew (each NEWKEYS once it
        // has started, as OpenSSH's streams do) or ended: the state it
        // replaces zeroed first, never let go with the payloads it kept
        void new_zin(bool make) {
            if (zin) {
                zin->wipe();
            }
            zin = make ? std::make_unique<ZlibIn>() : nullptr;
        }

        void new_zout(bool make) {
            if (zout) {
                zout->wipe();
            }
            zout = make ? std::make_unique<ZlibOut>() : nullptr;
        }

        // The writing side's (the write lock held, the connection failed)
        void wipe_out() noexcept {
            wipe_block(wbuf);
            wipe_block(zbuf);
            if (zout) {
                zout->wipe();
            }
            out_wiped.store(true, std::memory_order_release);
        }

        std::unique_ptr<PacketKeys> in = std::make_unique<PacketKeys>();
        std::unique_ptr<PacketKeys> out = std::make_unique<PacketKeys>();
        std::unique_ptr<PacketKeys> next_in;    // derived, installed at the peer's NEWKEYS
        std::unique_ptr<PacketKeys> next_out;   // derived, installed after our NEWKEYS
        uint32_t seq_in = 0;
        uint32_t seq_out = 0;
        uint32_t seq_out_kex = 0;               // seq_out when the writing direction's keys were last installed (under _q)
        uint64_t packets_in = 0;                // since the connection began
        std::atomic<uint64_t> in_packets{0};    // since the last key exchange (read by the writers' rekey check)
        Bytes rbuf;
        size_t rpos = 0;
        size_t rend = 0;
        size_t last_at = 0;                     // the last packet opened: its place in rbuf (wipe_packet)
        size_t last_n = 0;
        Bytes wbuf;
        Bytes zbuf;                             // a payload compressed
        Bytes plain;                            // a payload decompressed
        std::atomic<uint64_t> in_bytes{0};      // since the last key exchange (read by the writers' rekey check)
        uint64_t out_bytes = 0;
        std::unique_ptr<ZlibIn> zin;            // made when compression starts
        std::unique_ptr<ZlibOut> zout;
        std::atomic<bool> out_wiped{false};     // the writing side's zeroed (wipe_out: the tests wait for it)
    };

    // One posted message: a payload and what is done after it is sealed
    struct OutItem {
        Bytes payload;
        uint8_t action = 0;   // 1: the new keys of the writing direction installed (after NEWKEYS)
    };

    // A reply to a global request we sent (RFC 4254 §4), in order
    struct GlobalReply {
        async::detail::ChannelState<pair<bool, string>> done{1};
    };

    // A global request of the peer's waiting for its answer, which go out
    // in the order the requests came
    struct GlobalSlot {
        bool ready = false;
        bool ok = false;
        Bytes extra;   // plain: a global request's reply data, one packet's at most (DESIGN 886)
    };

    // The kex machine's step
    enum class KexStep : uint8_t {
        idle,
        await_init,      // the server: the client's KEX_INIT
        await_reply,     // the client: the server's KEX_REPLY
        await_newkeys,   // the peer's NEWKEYS
    };

    // A channel (RFC 4254 §5): its ids and windows both ways, the data
    // come in (the standard stream and the extended one, stderr) waiting
    // to be read, its ends, the replies to its requests; a session's exit
    class ChannelImpl {
    public:
        ChannelImpl(const tracked_ptr<SshConn>& conn, uint32_t local_id, std::string_view type, uint32_t window, uint32_t max_packet) noexcept
        : conn(conn)
        , local_id(local_id)
        , type(type)
        , local_window_size(window)
        , local_window(window)
        , local_max_packet(max_packet)
        , _rearm(make_tracked<async::detail::ChannelState<void>>()) {
        }

        // The data not read zeroed before its block goes (the collector's
        // sweep frees a channel; only its own plain buffers touched): the
        // net under let_go_read_locked, for data nobody read
        virtual ~ChannelImpl() {   // lint-rules-grep: ok the base of the channel kinds, whose virtual on_request and on_peer_close it already has
            wipe_block(in[0]);
            wipe_block(in[1]);
        }

        // Under m, once nothing more comes (the peer's EOF or CLOSE, the
        // connection's end): a stream whose data is all read gives its block
        // back, zeroed; one with data still to read keeps it for the reads
        // that may still come (the program may read after the end), until
        // the read that empties it (co_channel_read) or the sweep, counted
        // meanwhile (DESIGN 1402)
        void let_go_read_locked() noexcept {
            for (int s = 0; s < 2; ++s) {
                if (in_pos[s] == in[s].size()) {
                    wipe_block(in[s]);
                    in_pos[s] = 0;
                }
            }
        }

        tracked_ptr<SshConn> conn;
        const uint32_t local_id;
        uint32_t remote_id = 0;
        std::string type;   // plain: a name (the channel's type) (DESIGN 886)

        // what the peer allows us to send
        uint64_t remote_window = 0;
        uint32_t remote_max_packet = 0;
        // what we allow the peer to send
        const uint32_t local_window_size;
        uint32_t local_window;
        uint32_t consumed = 0;   // read by the program since the last adjust
        const uint32_t local_max_packet;

        std::mutex m;
        // plain: counted (DESIGN 1402): the channel's data not yet read, at most its window (2 MiB by default); what is read
        // waits in the block until later data overwrites it (DESIGN 1056: zeroing each read cost 10-20 % of a download), the
        // block zeroed and given back once read out after the peer's EOF or CLOSE or the connection's end (let_go_read_locked,
        // co_channel_read), when a waited session drops it, else at the sweep; SshDroppedPlain.AChannelsUnreadDataLeavesNoPlainMemory
        CountedBytes in[2];
        size_t in_pos[2] = {0, 0};
        bool eof_in = false;
        bool close_in = false;
        bool eof_out = false;
        bool close_out = false;
        bool conn_gone = false;   // the connection ended
        bool discard = false;     // data that comes is dropped and its window given back (a session waited for)
        bool closing = false;     // our CLOSE is on its way
        bool opened = false;      // the open confirmed
        // opened by the peer, our confirmation not sent yet (direct-tcpip's
        // connect in progress): a message of the peer's for it is a protocol
        // error (its id is not the peer's to know before the confirmation)
        std::atomic<bool> confirming{false};
        optional<io::error> open_error;
        time_point deadlines[2] = {};   // read, write

        // a session's end (RFC 4254 §6.10)
        optional<uint32_t> exit_status;
        std::string exit_signal;   // plain: a name (the exit signal) (DESIGN 886)
        bool core_dumped = false;
        std::string exit_message;   // plain: the exit message, one packet's at most (DESIGN 886)

        // our requests waiting for their replies, in order
        vector<tracked_ptr<async::detail::ChannelState<bool>>> pending;

        async::mutex write_lock;   // one write at a time, whole

        // The write's idle bound (ChannelConn::set_write_idle: an HTTP
        // server's write_idle_timeout over a connection of
        // ssh::client::listen, DESIGN 1276), under m but the two atomics: a
        // write waiting for the peer's window fails ETIMEDOUT, marked for
        // take_write_idle_cut, once it waited the bound since its first wait
        // or since the last room a window adjust gave it. Zero (no bound)
        // for every other channel
        net::detail::WriteIdle idle;
        std::atomic<duration> write_idle{duration::zero()};
        std::atomic<bool> idle_cut{false};

        // Under m, at a write's wait for the window (its deadline not
        // passed): whether the bound's point passed with no room since
        // (the cut marked), else the bound armed for the wait when it is
        // set and not yet (arm: made after the lock, idle_armed)
        SGCL_NOINLINE bool idle_look_locked(duration bound, time_point deadline, net::detail::WriteIdleArm& arm) noexcept {
            const time_point now = sgcl::clock::now();
            if (deadline != time_point() && now >= deadline) {
                idle.end = time_point();   // the deadline's end, unmarked (the write's look at it)
                return false;
            }
            if (!idle.passed(bound, [now] { return now; }, arm)) {
                return false;
            }
            idle_cut.store(true, std::memory_order_relaxed);
            return true;
        }

        // After m: the test hook told of the wait's point (tell), and the
        // timer claimed made and installed, unless another point was
        // claimed meanwhile or the channel's sending ended (then
        // cancelled). Held weakly (RULES 3.4): a channel dropped while a
        // write waits is collected
        SGCL_NOINLINE void idle_armed(const net::detail::WriteIdleArm& arm, bool tell = true) noexcept {
            tracked_ptr<async::detail::Timer> t = net::detail::WriteIdle::make(arm, tell, tracked_ptr<ChannelImpl>(this), &ChannelImpl::_idle_fired);
            if (!t) {
                return;
            }
            tracked_ptr<async::detail::Timer> drop;
            {
                std::lock_guard<std::mutex> g(m);
                drop = idle.install(arm, t, _sending_locked());
            }
            net::detail::WriteIdle::cancel(drop);
        }

        // The bound's timer taken out and cancelled (ChannelConn's close
        // and close_write)
        void idle_drop() noexcept {
            tracked_ptr<async::detail::Timer> t;
            {
                std::lock_guard<std::mutex> g(m);
                t = idle.drop();
            }
            net::detail::WriteIdle::cancel(t);
        }

        // A request of the peer's on this channel, answered (or not) here;
        // the default takes a session's exit and refuses the rest
        virtual void on_request(std::string_view name, bool want_reply, Reader& r);

        // The peer's CLOSE came (the read loop, under no lock)
        virtual void on_peer_close() {
        }

        // The data of the peer's came in (the read loop, under no lock):
        // false when it is past the window
        bool deliver(int stream, const uint8_t* p, size_t n);

        SGCL_API bool _deliver_locked(int stream, const uint8_t* p, size_t n, bool& dropped);

        // The waits on this channel woken to look at its state again
        void wake() {
            tracked_ptr<async::detail::ChannelState<void>> old;
            {
                std::lock_guard<std::mutex> g(m);
                old = _rearm;
                _rearm = make_tracked<async::detail::ChannelState<void>>();
            }
            old->close();
        }

        SGCL_INLINE_HOT tracked_ptr<async::detail::ChannelState<void>> rearm_locked() const noexcept {
            return _rearm;
        }

        string describe() const;

    private:
        tracked_ptr<async::detail::ChannelState<void>> _rearm;

        // Whether a write may still wait for the window, under m
        SGCL_INLINE_HOT bool _sending_locked() const noexcept {
            return !(conn_gone || eof_out || close_out || closing || close_in);
        }

        // The bound's timer, on the timer's thread (WriteIdle::fired): the
        // waiting write's point passed, the channel's waits woken and its
        // look fails it; the point later, the rest armed
        static void _idle_fired(void* self) {
            auto& c = *static_cast<ChannelImpl*>(self);
            net::detail::WriteIdleArm again;
            net::detail::WriteIdle::Fired f;
            {
                std::lock_guard<std::mutex> g(c.m);
                f = c.idle.fired(sgcl::clock::now(), c._sending_locked(), again);
            }
            if (f == net::detail::WriteIdle::Fired::wake) {
                c.wake();
            } else if (f == net::detail::WriteIdle::Fired::again) {
                c.idle_armed(again, false);   // the rest of the bound: no wait armed it, no hook told
            }
        }
    };

    // The connection
    class SshConn {
    public:
        SshConn(const net::connection& transport, bool client, const ConnSettings& settings) noexcept
        : transport(transport)
        , is_client(client)
        , settings(settings)
        , t(std::make_unique<Transport>())
        , auth_inbox(64)
        , ended(make_tracked<async::detail::ChannelState<void>>())
        , _gate(make_tracked<async::detail::ChannelState<void>>()) {
            // rules-lint: ok a channel just made: its close wakes nobody, so nothing is rethrown
            _gate->close();   // open: no exchange runs
        }

        virtual ~SshConn() = default;

        net::connection transport;
        const bool is_client;
        ConnSettings settings;   // plain: the connection's preferences, the program's configuration (DESIGN 886)
        std::unique_ptr<Transport> t;   // plain: the packet layer: keys (secrets their holder zeroes, RULES 3.17) and one packet's buffers, at most the packet limit (DESIGN 886)
        std::string local_version{SoftwareVersion};   // plain: a name (our version line, at most 255 bytes, RFC 4253 §4.2) (DESIGN 886)
        std::string peer_version;   // plain: a name (the peer's version line, at most 255 bytes, RFC 4253 §4.2) (DESIGN 886)
        Bytes session_id;   // plain: the session id, one hash (DESIGN 886)
        // plain: the server's host key, one key blob (DESIGN 886)
        Bytes host_key_blob;            // the server's, from the first exchange
        std::string host_key_alg;   // plain: a name (the host key's algorithm) (DESIGN 886)
        // plain: the server's signature algorithms (EXT_INFO), one packet's at most (DESIGN 886)
        std::vector<std::string> server_sig_algs;   // the client's: the server's EXT_INFO
        bool strict = false;            // strict KEX, settled by the first exchange
        std::atomic<bool> authenticated{false};
        std::atomic<bool> failed{false};
        std::atomic<bool> disconnecting{false};   // a DISCONNECT on its way: the end follows it
        optional<io::error> error;      // why the connection ended (under _q)
        async::detail::ChannelState<string> auth_inbox;   // the authentication's messages, during it
        tracked_ptr<async::detail::ChannelState<void>> ended;   // closed when the connection ends
        async::mutex write_lock;
        std::atomic<bool> zlib_pending_in{false};    // compression starts with the next packet read
        std::atomic<int64_t> last_read_ns{0};        // the clock's nanoseconds at the last packet read

        // --- what the client and the server do --------------------------------

        // The client: the server's host key and its signature over H,
        // checked (the signature, then known_hosts or the callback)
        virtual optional<io::error> check_host_key(const Bytes& blob, const AlgInfo& alg, const Bytes& h, const Span& signature) {
            (void)blob;
            (void)alg;
            (void)h;
            (void)signature;
            return ssh_error(net::errc::ssh_handshake, "no host key check");
        }

        // The server: the blob of its host key of an algorithm (a
        // certificate's for a certificate's algorithm); false when it has
        // none
        virtual bool host_key_of(const AlgInfo& alg, Bytes& blob) {
            (void)alg;
            (void)blob;
            return false;
        }

        // The server: the signature blob of H by that key; failed when it
        // cannot sign, or its RSA signature did not verify with its public
        // key (a fault in the computation: no signature leaves); closed
        // when the key's close() came first (DESIGN 1101)
        enum class HostSign : uint8_t { made, failed, closed };

        virtual HostSign sign_host(const AlgInfo& alg, const Bytes& h, Bytes& signature) {
            (void)alg;
            (void)h;
            (void)signature;
            return HostSign::failed;
        }

        // A channel the peer opens; the default refuses it
        virtual void on_channel_open(std::string_view type, uint32_t sender, uint32_t window, uint32_t max_packet, Reader& r) {
            (void)type;
            (void)window;
            (void)max_packet;
            (void)r;
            post_open_failure(sender, OpenUnknownChannelType, "unknown channel type");
        }

        // A global request of the peer's (keepalive@openssh.com and the
        // rest refused); slot is the answer's place in order, or null
        virtual void on_global_request(std::string_view name, Reader& r, const tracked_ptr<GlobalSlot>& slot) {
            (void)name;
            (void)r;
            if (slot) {
                answer_global(slot, false, Bytes());
            }
        }

        // The connection ended (the read loop's end): the client's
        // listeners and the server's sessions told
        virtual void on_closed() {
        }

        std::string describe() const {
            return transport ? std::string(transport.remote_endpoint().to_string().as_string_view()) : std::string();
        }

        // --- the version exchange and the first key exchange --------------------

        // Our line sent, the peer's read (lines before it passed over on the
        // client's side, RFC 4253 §4.2): within the transport's deadline
        static async::task<expected<void, io::error>> co_version(tracked_ptr<SshConn> self) noexcept {
            // rules-lint: ok short: a version line
            std::string line = self->local_version + "\r\n";
            auto w = co_await self->transport.async_write(string(line));
            if (!w) {
                co_return fail(w);
            }
            Transport& t = *self->t;
            size_t lines = 0;
            for (;;) {
                size_t used = 0;
                const char* why = nullptr;
                auto r = scan_version(t.rbuf.data() + t.rpos, t.rend - t.rpos, self->is_client, lines, used, self->peer_version, why);
                t.rpos += used;
                if (r == VersionScan::done) {
                    co_return expected<void, io::error>();
                }
                if (r == VersionScan::failed) {
                    co_return fail(ssh_error(net::errc::ssh_handshake, self->describe() + ": " + why));
                }
                auto f = co_await self->co_fill(t.rend - t.rpos + 1);
                if (!f) {
                    co_return fail(f);
                }
            }
        }

        // The first key exchange: our KEXINIT, the peer's, the method, the
        // NEWKEYS both ways, read here (the read loop has not started). With
        // strict KEX (both sides offer it) the peer's KEXINIT must be its
        // first packet and nothing but the exchange's messages may come
        // before its NEWKEYS; the sequence numbers start again after
        static async::task<expected<void, io::error>> co_first_kex(tracked_ptr<SshConn> self) noexcept {
            auto r = co_await _co_first_kex_steps(self);
            // a first exchange that failed lets its values go now (one that
            // ended let them go when its keys were installed): the ephemeral
            // private key and K are zeroed by their destructors (RULES 3.17)
            self->_exchange.reset();
            co_return r;
        }

        static async::task<expected<void, io::error>> _co_first_kex_steps(tracked_ptr<SshConn> self) noexcept {
            self->_post_kexinit(true);
            for (;;) {
                auto p = co_await self->co_read_packet();
                if (!p) {
                    co_return fail(p);
                }
                const uint8_t* data = p->p;
                const size_t n = p->n;
                if (n == 0) {
                    co_return fail(self->protocol_error("an empty packet"));
                }
                const uint8_t msg = data[0];
                if (msg == MsgDisconnect) {
                    co_return fail(self->disconnected(data, n));
                }
                if (self->_skip_guess) {   // the peer's wrong guess (RFC 4253 §7): its first kex packet dropped
                    self->_skip_guess = false;
                    if (msg >= 30 && msg <= 49) {
                        continue;
                    }
                }
                if (msg == MsgKexinit || msg == MsgNewkeys || msg == MsgKexInit || msg == MsgKexReply) {
                    if (msg == MsgKexinit && self->_peer_kexinit_count == 0 && self->t->packets_in != 1 && self->_strict_offered(data, n)) {
                        co_return fail(ssh_error(net::errc::ssh_handshake, self->describe() + ": strict KEX: the KEXINIT is not the first packet"));
                    }
                    if (auto e = self->_kex_message(data, n)) {
                        co_return fail(*e);
                    }
                    if (msg == MsgNewkeys) {
                        break;
                    }
                    continue;
                }
                if (self->_strict_known && self->strict) {
                    co_return fail(ssh_error(net::errc::ssh_handshake, self->describe() + ": strict KEX: a message during the first key exchange"));
                }
                if (msg == MsgIgnore || msg == MsgDebug || msg == MsgUnimplemented) {
                    continue;
                }
                co_return fail(self->protocol_error("an unexpected message during the key exchange"));
            }
            self->t->wipe_packet();   // the peer's NEWKEYS acted on (each packet before it by the next read)
            // our NEWKEYS sealed and its keys installed: the gate opens
            tracked_ptr<async::detail::ChannelState<void>> gate;
            {
                std::lock_guard<std::mutex> g(self->_q);
                gate = self->_gate;
            }
            co_await gate->receive();
            if (self->failed.load()) {
                co_return fail(self->current_error());
            }
            co_return expected<void, io::error>();
        }

        // The read loop, from the first key exchange's end to the
        // connection's
        static void start(const tracked_ptr<SshConn>& self) {
            self->last_read_ns.store(sgcl::clock::now().time_since_epoch().count(), std::memory_order_relaxed);
            async::go(_read_loop(self));
            if (self->settings.keepalive_interval > duration::zero()) {
                async::go(_keepalive(self));
            }
        }

        // --- reading packets ----------------------------------------------------

        // At least n unread bytes in the read buffer
        SGCL_API async::task<expected<void, io::error>> co_fill(size_t n) noexcept;

        // The next packet's payload, a view into the transport's buffers
        // valid until the next read
        async::task<expected<Span, io::error>> co_read_packet() noexcept {
            Transport& tr = *t;
            tr.wipe_packet();   // the one before, when its caller has not (a net: co_fill moves the bytes)
            const size_t head = tr.in->head_size();
            auto h = co_await co_fill(head);
            if (!h) {
                co_return fail(h);
            }
            uint32_t length;
            size_t total;
            if (tr.in->length(tr.seq_in, tr.rbuf.data() + tr.rpos, length, total) != OpenError::none) {
                co_return fail(protocol_error("a packet length out of range"));
            }
            auto f = co_await co_fill(total);
            if (!f) {
                co_return fail(f);
            }
            size_t at, size;
            tr.last_at = tr.rpos;   // opened in place: zeroed once acted on (wipe_packet)
            tr.last_n = total;
            OpenError e = tr.in->open(tr.seq_in, tr.rbuf.data() + tr.rpos, length, at, size);
            if (e != OpenError::none) {
                co_return fail(e == OpenError::mac ? ssh_error(net::errc::ssh_protocol, describe() + ": a packet's MAC does not match")
                                                   : protocol_error("a packet's padding out of range"));
            }
            const uint8_t* payload = tr.rbuf.data() + tr.rpos + at;
            tr.rpos += total;
            tr.in_bytes.fetch_add(total, std::memory_order_relaxed);
            tr.in_packets.store(tr.in_packets.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);   // the read loop is its one writer
            ++tr.packets_in;
            if (++tr.seq_in == 0 && strict && session_id.empty()) {
                co_return fail(ssh_error(net::errc::ssh_handshake, describe() + ": strict KEX: the sequence number wrapped in the first exchange"));
            }
            if (zlib_pending_in.exchange(false, std::memory_order_acq_rel)) {
                tr.new_zin(true);
            }
            if (tr.zin) {
                if (!tr.zin->decompress(payload, size, tr.plain, MaxPacketLength)) {
                    co_return fail(ssh_error(net::errc::ssh_protocol, describe() + ": a compressed payload that does not decompress"));
                }
                co_return Span{tr.plain.data(), tr.plain.size()};
            }
            co_return Span{payload, size};
        }

        // --- writing ------------------------------------------------------------

        // A message of ours: sealed and written in its turn (after the posted
        // ones), after the key exchange in progress if one is
        // rules-lint: ok a packet's payload, the program's or the connection's, across its write, held for the call it awaits
        static async::task<expected<void, io::error>> co_send(tracked_ptr<SshConn> self, Bytes payload) noexcept {
            co_return co_await co_send_parts(std::move(self), std::move(payload), nullptr, 0);
        }

        // The same with data after the message's fields, sealed from where
        // it lies (a channel's data: its slice is held by the caller's frame
        // until the write is done). `wipe`: the message holds a secret (a
        // password, keyboard-interactive's answers), zeroed here once it is
        // sealed or the send failed
        // rules-lint: ok a packet's head, across its write; the program's own, held for the call it awaits
        static async::task<expected<void, io::error>> co_send_parts(tracked_ptr<SshConn> self, Bytes head, const uint8_t* body, size_t body_size, bool wipe = false) noexcept {
            struct Wiped {
                Bytes& b;
                bool on;

                ~Wiped() {
                    if (on && !b.empty()) {
                        crypto::detail::secure_zero(b.data(), b.size());
                    }
                }
            } wiped{head, wipe};
            for (;;) {
                optional<async::mutex::guard> g;
                g.emplace(co_await self->write_lock.scoped_lock());
                if (self->failed.load(std::memory_order_acquire)) {
                    co_return fail(self->current_error());
                }
                tracked_ptr<async::detail::ChannelState<void>> gate;
                {
                    std::lock_guard<std::mutex> q(self->_q);
                    self->_seal_posted_locked(true);
                    if (self->_kex_out) {
                        gate = self->_gate;
                    } else {
                        self->_seal_posted_locked(false);
                        self->_seal(head.data(), head.size(), body, body_size);
                        self->_maybe_rekey_locked();
                        self->_seal_posted_locked(true);
                    }
                }
                auto w = co_await self->_write_out();
                if (!w) {
                    co_return fail(w);
                }
                if (!gate) {
                    co_return expected<void, io::error>();
                }
                g.reset();   // let go, wait for the exchange's end
                co_await gate->receive();
            }
        }

        // A message the read loop owes, posted: sealed by the flusher (or by
        // the next writer) in order, the key exchange's own first
        void post(Bytes payload, bool kex = false, uint8_t action = 0) {
            bool start = false;
            {
                std::lock_guard<std::mutex> g(_q);
                if (_out_ended) {
                    // the writing ended (a write refused, or the connection's
                    // end): nothing more is queued, so that nothing the peer
                    // sends meanwhile grows the queues; the end is reported
                    // through the connection's error (DESIGN 1433). A posted
                    // message carries no secret (a secret goes through
                    // co_send_parts, which zeroes it)
                    return;
                }
                _backlog.add(payload.size() + PostedItemCost);
                (kex ? _kex_q : _norm_q).push_back(OutItem{std::move(payload), action});
                if (!_flushing) {
                    _flushing = true;
                    start = true;
                }
            }
            if (start) {
                // written here when no write is in progress and the transport
                // takes the bytes at once (no task, no wake of a worker);
                // else by a flusher task. A write refused here does not end
                // the connection here: the caller may hold a channel's lock,
                // which fail_with takes (_fail_soon)
                if (write_lock.try_lock()) {
                    _flush_now(async::mutex::guard(write_lock));
                } else {
                    async::go(_flush(tracked_ptr<SshConn>(this)));
                }
            }
        }

        void post_open_failure(uint32_t recipient, uint32_t reason, std::string_view text) {
            Bytes b;
            Writer w(b);
            w.u8(MsgChannelOpenFailure).u32(recipient).u32(reason).string(text).string("");
            post(std::move(b));
        }

        // A global request of ours with want_reply: its answer (success and
        // the extra data, or failure)
        // rules-lint: ok the program's request, held for the call it awaits
        static async::task<expected<pair<bool, string>, io::error>> co_global_request(tracked_ptr<SshConn> self, Bytes payload) noexcept {
            tracked_ptr reply = make_tracked<GlobalReply>();
            bool gone = false;
            {
                std::lock_guard<std::mutex> g(self->_q);
                gone = self->failed.load();
                if (!gone) {
                    self->_global_replies.push_back(reply);
                }
            }
            if (gone) {
                co_return fail(self->current_error());   // outside _q, which current_error takes
            }
            auto s = co_await co_send(self, std::move(payload));
            if (!s) {
                co_return fail(s);
            }
            auto r = co_await reply->done.receive();
            if (!r) {
                co_return fail(self->current_error());
            }
            co_return std::move(*r);
        }

        // The answer of a peer's global request, sent when those before it
        // are
        void answer_global(const tracked_ptr<GlobalSlot>& slot, bool ok, Bytes extra) {
            std::lock_guard<std::mutex> g(_slots_m);
            slot->ready = true;
            slot->ok = ok;
            slot->extra = std::move(extra);
            while (!_slots.empty() && _slots.front()->ready) {
                tracked_ptr<GlobalSlot> s = _slots.front();
                _slots.pop_front();
                Bytes b;
                Writer w(b);
                w.u8(s->ok ? MsgRequestSuccess : MsgRequestFailure);
                w.raw(s->extra.data(), s->extra.size());
                post(std::move(b));
            }
        }

        // --- channels -----------------------------------------------------------

        // A local id for a new channel, its object made by make(id), kept in
        // the table; nullptr past max_channels
        template<class Make>
        tracked_ptr<ChannelImpl> add_channel(Make make) {
            std::lock_guard<std::mutex> g(_ch_m);
            if (failed.load()) {
                return tracked_ptr<ChannelImpl>();
            }
            size_t live = 0;
            for (auto& c : _channels) {
                live += c ? 1 : 0;
            }
            if (live >= settings.max_channels) {
                return tracked_ptr<ChannelImpl>();
            }
            size_t id = 0;
            while (id < _channels.size() && _channels[id]) {
                ++id;
            }
            if (id == _channels.size()) {
                _channels.push_back(tracked_ptr<ChannelImpl>());
            }
            tracked_ptr<ChannelImpl> c = make(uint32_t(id));
            _channels[id] = c;
            return c;
        }

        tracked_ptr<ChannelImpl> channel(uint32_t id) {
            std::lock_guard<std::mutex> g(_ch_m);
            return id < _channels.size() ? _channels[id] : tracked_ptr<ChannelImpl>();
        }

        void remove_channel(uint32_t id) {
            std::lock_guard<std::mutex> g(_ch_m);
            if (id < _channels.size()) {
                _channels[id] = tracked_ptr<ChannelImpl>();
            }
        }

        SGCL_API size_t channel_count();

        // A channel of ours opened (RFC 4254 §5.1): the open sent, the
        // confirmation (or failure) awaited
        // rules-lint: ok the program's open data, held for the call it awaits
        static async::task<expected<void, io::error>> co_open_channel(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c, Bytes extra) noexcept {
            Bytes b;
            Writer w(b);
            w.u8(MsgChannelOpen).string(c->type).u32(c->local_id).u32(c->local_window_size).u32(c->local_max_packet);
            w.raw(extra.data(), extra.size());
            auto s = co_await co_send(self, std::move(b));
            if (!s) {
                self->remove_channel(c->local_id);
                co_return fail(s);
            }
            for (;;) {
                tracked_ptr<async::detail::ChannelState<void>> r;
                {
                    std::lock_guard<std::mutex> g(c->m);
                    if (c->opened) {
                        co_return expected<void, io::error>();
                    }
                    if (c->open_error) {
                        auto e = *c->open_error;
                        co_return fail(e);
                    }
                    if (c->conn_gone) {
                        co_return fail(self->current_error());
                    }
                    r = c->rearm_locked();
                }
                co_await r->receive();
            }
        }

        // A request on a channel (RFC 4254 §5.4): with want_reply, its
        // answer awaited (ssh_request_refused for a failure)
        // rules-lint: ok a request's name, the program's own, held for the call it awaits
        static async::task<expected<void, io::error>> co_channel_request(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c, std::string name, bool want_reply,
                                                                         // rules-lint: ok the program's request data, held for the call it awaits
                                                                         Bytes extra) noexcept {
            tracked_ptr<async::detail::ChannelState<bool>> reply;
            Bytes b;
            optional<async::mutex::guard> lock;
            lock.emplace(co_await c->write_lock.scoped_lock());   // never after our CLOSE, which goes out under it
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->conn_gone) {
                    co_return fail(self->current_error());
                }
                if (c->close_out || c->close_in || c->closing) {
                    co_return fail(io::error(io::errc::closed, string(name), c->describe()));
                }
                Writer w(b);
                w.u8(MsgChannelRequest).u32(c->remote_id).string(name).boolean(want_reply);
                w.raw(extra.data(), extra.size());
                if (want_reply) {
                    reply = make_tracked<async::detail::ChannelState<bool>>(1);
                    c->pending.push_back(reply);
                }
            }
            auto s = co_await co_send(self, std::move(b));
            lock.reset();
            if (!s) {
                co_return fail(s);
            }
            if (!want_reply) {
                co_return expected<void, io::error>();
            }
            auto r = co_await reply->receive();
            if (!r) {
                co_return fail(c->conn_gone ? self->current_error() : ssh_error(net::errc::ssh_request_refused, self->describe() + ": " + name + " (the channel closed)"));
            }
            if (!*r) {
                co_return fail(ssh_error(net::errc::ssh_request_refused, self->describe() + ": " + name));
            }
            co_return expected<void, io::error>();
        }

        // A request with want_reply and our EOF behind it, sent together, then
        // the request's answer awaited: what a command run in one line does,
        // a round trip the fewer than the request, its answer and the EOF in
        // turn
        // rules-lint: ok the program's request data, held for the call it awaits
        static async::task<expected<void, io::error>> co_request_then_eof(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c, std::string name, Bytes extra) noexcept {
            auto reply = co_await co_start_request_then_eof(self, c, name, std::move(extra));
            if (!reply) {
                co_return fail(reply);
            }
            auto r = co_await (*reply)->receive();
            if (!r) {
                co_return fail(c->conn_gone ? self->current_error() : ssh_error(net::errc::ssh_request_refused, self->describe() + ": " + name + " (the channel closed)"));
            }
            if (!*r) {
                co_return fail(ssh_error(net::errc::ssh_request_refused, self->describe() + ": " + name));
            }
            co_return expected<void, io::error>();
        }

        // The same sent, its answer left to the caller: the channel the
        // answer comes on (its arrival wakes the channel's waits too)
        static async::task<expected<tracked_ptr<async::detail::ChannelState<bool>>, io::error>> co_start_request_then_eof(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c,
                                                                                                                          // rules-lint: ok the
                                                                                                                          // program's request data,
                                                                                                                          // held for the call it
                                                                                                                          // awaits
                                                                                                                          std::string name, Bytes extra) noexcept {
            tracked_ptr<async::detail::ChannelState<bool>> reply = make_tracked<async::detail::ChannelState<bool>>(1);
            {
                auto lock = co_await c->write_lock.scoped_lock();
                std::lock_guard<std::mutex> g(c->m);
                if (c->conn_gone) {
                    co_return fail(self->current_error());
                }
                if (c->close_out || c->close_in || c->closing || c->eof_out) {
                    co_return fail(io::error(io::errc::closed, string(name), c->describe()));
                }
                Bytes b;
                Writer w(b);
                w.u8(MsgChannelRequest).u32(c->remote_id).string(name).boolean(true);
                w.raw(extra.data(), extra.size());
                c->pending.push_back(reply);
                // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                self->post(std::move(b));
                c->eof_out = true;
                Bytes e;
                Writer we(e);
                we.u8(MsgChannelEof).u32(c->remote_id);
                // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                self->post(std::move(e));
            }
            co_return reply;
        }

        // Up to buffer.size() bytes of a channel's stream (0: its end), the
        // read deadline holding; the window given back once half of it is read.
        // B is a slice (the stream's async form: the frame keeps the buffer's
        // owner) or a span (the connection's transport: memory the awaiting
        // caller keeps alive, DESIGN 825 pt 2, 827)
        template<class B>
        static async::task<expected<size_t, io::error>> co_channel_read(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c, int stream, B buffer) noexcept {
            if (buffer.empty()) {
                co_return size_t(0);
            }
            for (;;) {
                tracked_ptr<async::detail::ChannelState<void>> r;
                time_point deadline;
                size_t n = 0;
                uint32_t adjust = 0;
                {
                    std::lock_guard<std::mutex> g(c->m);
                    CountedBytes& b = c->in[stream];
                    size_t avail = b.size() - c->in_pos[stream];
                    if (avail) {
                        n = std::min(avail, buffer.size());
                        sgcl::detail::copy_bytes(buffer.data(), b.data() + c->in_pos[stream], n);
                        c->in_pos[stream] += n;
                        if (c->in_pos[stream] == b.size()) {
                            if (c->eof_in || c->close_in || c->conn_gone) {
                                wipe_block(b);   // read out and nothing more comes: the block zeroed and given back (DESIGN 1402)
                            } else {
                                // read out: a backlog's room (up to the window, 2 MiB) not kept while the channel idles (DESIGN 561)
                                sgcl::detail::clear_buffer(b);
                            }
                            c->in_pos[stream] = 0;
                        }
                        c->consumed += uint32_t(n);
                        if (c->consumed >= c->local_window_size / 2 && !c->close_in && !c->close_out && !c->eof_in) {
                            adjust = c->consumed;
                            c->local_window += adjust;
                            c->consumed = 0;
                            // posted under the channel's lock: never after our CLOSE
                            Bytes a;
                            Writer w(a);
                            w.u8(MsgChannelWindowAdjust).u32(c->remote_id).u32(adjust);
                            // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                            self->post(std::move(a));
                        }
                    } else if (c->eof_in || c->close_in) {
                        co_return size_t(0);
                    } else if (c->conn_gone) {
                        co_return fail(self->current_error());
                    } else if (c->close_out) {
                        co_return fail(io::error(io::errc::closed, "read", c->describe()));
                    } else {
                        r = c->rearm_locked();
                        deadline = c->deadlines[0];
                    }
                }
                if (n) {
                    (void)adjust;
                    co_return n;
                }
                if (deadline != time_point() && sgcl::clock::now() >= deadline) {
                    co_return fail(net::detail::system_error(ETIMEDOUT, "read", c->describe()));
                }
                if (deadline == time_point()) {
                    co_await r->receive();
                } else {
                    co_await sgcl::async::select(r->on_receive([] {}), sgcl::async::timeout(deadline, [] {}));
                }
            }
        }

        // A channel's synchronous write done on the calling thread (DESIGN
        // 1056): the task of co_channel_write runs on a worker, and its
        // caller waits, a hop there and back (two thread wakes, about 10 us
        // of a 64-byte write's 15). When the channel's and the connection's
        // write locks are free, no key exchange runs, nothing has ended and
        // the window and the packet size hold the whole data, the packet is
        // sealed and written here (what the transport does not take at once
        // waited for here, the locks held, as co_send_parts does): true, the
        // result in out. Otherwise false, nothing taken: the task's path
        // does the write, its errors and its waits
        static bool try_channel_write_now(const tracked_ptr<SshConn>& self, const tracked_ptr<ChannelImpl>& c, int stream, span<const byte> data, expected<size_t, io::error>& out) {
            if (data.empty() || !c->write_lock.try_lock()) {
                return false;
            }
            async::mutex::guard channel_guard(c->write_lock);
            if (!self->write_lock.try_lock()) {
                return false;
            }
            async::mutex::guard guard(self->write_lock);
            if (self->failed.load(std::memory_order_acquire)) {
                return false;
            }
            {
                std::lock_guard<std::mutex> q(self->_q);
                if (self->_kex_out) {
                    return false;
                }
            }
            uint32_t remote = 0;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->conn_gone || c->eof_out || c->close_out || c->closing || c->close_in || c->remote_window < data.size() || c->remote_max_packet < data.size()) {
                    return false;
                }
                c->remote_window -= data.size();
                remote = c->remote_id;
            }
            Bytes head;
            Writer w(head);
            if (stream == 0) {
                w.u8(MsgChannelData).u32(remote).u32(uint32_t(data.size()));
            } else {
                w.u8(MsgChannelExtendedData).u32(remote).u32(1).u32(uint32_t(data.size()));
            }
            bool sealed = false;
            {
                std::lock_guard<std::mutex> q(self->_q);
                self->_seal_posted_locked(true);
                if (!self->_kex_out) {   // an exchange the read loop began since the look above: the task's path waits for it
                    self->_seal_posted_locked(false);
                    self->_seal(head.data(), head.size(), reinterpret_cast<const uint8_t*>(data.data()), data.size());
                    self->_maybe_rekey_locked();
                    self->_seal_posted_locked(true);
                    sealed = true;
                }
            }
            if (!sealed) {
                // the window given back outside _q (c->m is taken before _q
                // elsewhere); no writer of the channel waits for it, its
                // write lock being ours
                std::lock_guard<std::mutex> g(c->m);
                c->remote_window += data.size();
                return false;
            }
            optional<async::task<expected<size_t, io::error>>> rest;
            if (!self->_start_out(rest)) {
                expected<size_t, io::error> written = rest->wait();
                self->_out_done(written);
            }
            if (self->failed.load(std::memory_order_acquire)) {
                out = fail(self->current_error());
            } else {
                out = data.size();
            }
            return true;
        }

        // All of data written to a channel's stream (0 the data, 1 the
        // extended data of stderr) within the peer's window and packet size,
        // the write deadline holding, and the idle bound where one is set
        // (ChannelImpl::idle: a wait for the window started again by the
        // room an adjust gives, never by an adjust of zero bytes or by
        // anything else the peer sends)
        // B as in co_channel_read
        template<class B>
        static async::task<expected<size_t, io::error>> co_channel_write(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c, int stream, B data) noexcept {
            auto lock = co_await c->write_lock.scoped_lock();
            size_t done = 0;
            bool waited = false;
            while (done < data.size()) {
                tracked_ptr<async::detail::ChannelState<void>> r;
                time_point deadline;
                size_t chunk = 0;
                uint32_t remote = 0;
                net::detail::WriteIdleArm arm;
                bool cut = false;
                {
                    std::lock_guard<std::mutex> g(c->m);
                    if (!waited) {
                        c->idle.end = time_point();   // a point an earlier write left (its deadline's end) is not this write's
                    }
                    if (c->conn_gone) {
                        co_return fail(self->current_error());
                    }
                    if (c->eof_out || c->close_out || c->closing) {
                        co_return fail(io::error(io::errc::closed, "write", c->describe()));
                    }
                    if (c->close_in) {
                        co_return fail(net::detail::system_error(EPIPE, "write", c->describe()));
                    }
                    if (c->remote_window > 0) {
                        chunk = size_t(std::min<uint64_t>({c->remote_window, uint64_t(c->remote_max_packet), uint64_t(data.size() - done)}));
                        c->remote_window -= chunk;
                        remote = c->remote_id;
                        c->idle.end = time_point();   // room: the bound starts again at the next wait
                    } else {
                        r = c->rearm_locked();
                        deadline = c->deadlines[1];
                        const duration bound = c->write_idle.load(std::memory_order_relaxed);
                        if (bound != duration::zero() || c->idle.end != time_point()) [[unlikely]] {
                            cut = c->idle_look_locked(bound, deadline, arm);
                        }
                    }
                }
                if (chunk) {
                    // rules-lint: ok short: a packet's head
                    Bytes head;
                    Writer w(head);
                    if (stream == 0) {
                        w.u8(MsgChannelData).u32(remote).u32(uint32_t(chunk));
                    } else {
                        w.u8(MsgChannelExtendedData).u32(remote).u32(1).u32(uint32_t(chunk));
                    }
                    auto s = co_await co_send_parts(self, std::move(head), reinterpret_cast<const uint8_t*>(data.data()) + done, chunk);
                    if (!s) {
                        co_return fail(s);
                    }
                    done += chunk;
                    continue;
                }
                if (cut) [[unlikely]] {
                    co_return fail(net::detail::system_error(ETIMEDOUT, "write", c->describe()));   // the idle bound's (marked)
                }
                if (deadline != time_point() && sgcl::clock::now() >= deadline) {
                    co_return fail(net::detail::system_error(ETIMEDOUT, "write", c->describe()));
                }
                if (arm.point != time_point()) [[unlikely]] {
                    c->idle_armed(arm);
                }
                waited = true;
                if (deadline == time_point()) {
                    co_await r->receive();
                } else {
                    co_await sgcl::async::select(r->on_receive([] {}), sgcl::async::timeout(deadline, [] {}));
                }
            }
            co_return done;
        }

        // Our EOF (RFC 4254 §5.3): the peer reads the end; once
        static async::task<expected<void, io::error>> co_channel_eof(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c) noexcept {
            auto lock = co_await c->write_lock.scoped_lock();   // after the writes in progress
            uint32_t remote;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->eof_out || c->close_out || c->close_in || c->conn_gone) {
                    co_return expected<void, io::error>();
                }
                c->eof_out = true;
                remote = c->remote_id;
            }
            c->wake();
            // rules-lint: ok short: an EOF packet
            Bytes b;
            Writer w(b);
            w.u8(MsgChannelEof).u32(remote);
            co_return co_await co_send(self, std::move(b));
        }

        // A channel ended by our side in one go, after its writes in
        // progress: a request without a reply first (a session's
        // exit-status, when `request` names one), our EOF, our CLOSE — posted
        // together, so that they leave in one write
        // rules-lint: ok the program's request data, held for the call it awaits
        static async::task<void> co_finish_channel(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c, std::string request, Bytes extra) noexcept {
            auto lock = co_await c->write_lock.scoped_lock();
            bool free_now = false;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->close_out || c->conn_gone || !c->opened) {
                    co_return;
                }
                if (!c->close_in) {
                    if (!request.empty()) {
                        Bytes b;
                        Writer w(b);
                        w.u8(MsgChannelRequest).u32(c->remote_id).string(request).boolean(false);
                        w.raw(extra.data(), extra.size());
                        // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                        self->post(std::move(b));
                    }
                    if (!c->eof_out) {
                        c->eof_out = true;
                        Bytes b;
                        Writer w(b);
                        w.u8(MsgChannelEof).u32(c->remote_id);
                        // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                        self->post(std::move(b));
                    }
                }
                c->close_out = true;
                Bytes b;
                Writer w(b);
                w.u8(MsgChannelClose).u32(c->remote_id);
                // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                self->post(std::move(b));
                free_now = c->close_in;
            }
            c->wake();
            if (free_now) {
                self->remove_channel(c->local_id);
            }
        }

        // Our EOF without waiting (a connection's close_write, which may be
        // called in a task): posted after the write in progress, if any
        SGCL_API void eof_soon(const tracked_ptr<ChannelImpl>& c);

        static async::task<void> _eof_task(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c) noexcept {
            auto lock = co_await c->write_lock.scoped_lock();
            self->_post_eof(c);
        }

        SGCL_API void _post_eof(const tracked_ptr<ChannelImpl>& c);

        // Our CLOSE: the channel ends both ways; its id is freed when the
        // peer's CLOSE comes (or now, when it came first). Never waits for
        // the write lock: posted. The wake of the channel's waits and the
        // start of the task that posts the CLOSE are one walk (DESIGN 1130,
        // 1145): a wake whose start of the workers is refused (rule 5 of
        // async) queues its task and throws, and the CLOSE's task is started
        // all the same, the first error thrown after both; it stopped at the
        // wake, and the CLOSE went out at no later close, the channel's slot
        // held until the connection ended
        void close_channel(const tracked_ptr<ChannelImpl>& c) {
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->close_out || c->conn_gone) {
                    return;
                }
                if (!c->opened) {
                    c->close_out = true;   // sent once the open is confirmed
                    return;
                }
                c->closing = true;
            }
            async::detail::WakeWalk walk;
            walk([&c] { c->wake(); });   // a write waiting for the window ends: its channel is closing
            walk([this, &c] { async::go(_close_task(tracked_ptr<SshConn>(this), c)); });
            walk.rethrow();
        }

        // Our CLOSE, after the channel's writes in progress (their data must
        // not follow it: RFC 4254 §5.3), posted under the channel's lock so
        // that no window adjust follows it either; the id freed once both
        // CLOSEs are through
        static async::task<void> _close_task(tracked_ptr<SshConn> self, tracked_ptr<ChannelImpl> c) noexcept {
            auto lock = co_await c->write_lock.scoped_lock();
            bool free_now = false;
            {
                std::lock_guard<std::mutex> g(c->m);
                if (c->close_out || c->conn_gone) {
                    co_return;
                }
                c->close_out = true;
                Bytes b;
                Writer w(b);
                w.u8(MsgChannelClose).u32(c->remote_id);
                // rules-lint: ok no run takes post's way to the channel's lock: its inline flush passes `refused` to _start_out, where a refused write returns before _out_done and a taken one gives _out_done no error, so fail_with runs only in _fail_soon's task, which holds no channel's lock (DESIGN 1433)
                self->post(std::move(b));
                free_now = c->close_in;
            }
            c->wake();
            if (free_now) {
                self->remove_channel(c->local_id);
            }
        }

        // --- the end ------------------------------------------------------------

        // The connection ended with an error (the first one kept): the
        // transport closed, every wait woken
        void fail_with(const io::error& e) {
            {
                std::lock_guard<std::mutex> g(_q);
                if (!error) {
                    error = e;
                }
                _out_ended = true;
            }
            if (failed.exchange(true)) {
                return;
            }
            (void)transport.close();
            // Every wait woken and the end run, then the first error
            // rethrown (DESIGN 1119, 1130): a wake that cannot start the
            // workers (client::close or server::close on a program thread)
            // has queued its task, and the waits after it are taken off the
            // connection, so they are woken here or never
            async::detail::WakeWalk walk;
            walk([this] { async::go(_wipe_out(tracked_ptr<SshConn>(this))); });
            walk([this] { _gate->close(); });
            walk([this] { _backlog.close(); });   // the read loop waiting for the flusher ends
            walk([this] { auth_inbox.close(); });
            walk([this] { ended->close(); });
            vector<tracked_ptr<ChannelImpl>> all;
            {
                std::lock_guard<std::mutex> g(_ch_m);
                for (auto& c : _channels) {
                    if (c) {
                        all.push_back(c);
                    }
                }
            }
            for (auto& c : all) {
                vector<tracked_ptr<async::detail::ChannelState<bool>>> pend;
                {
                    std::lock_guard<std::mutex> g(c->m);
                    c->conn_gone = true;
                    c->let_go_read_locked();
                    pend = c->pending;
                    c->pending.clear();
                }
                for (auto& p : pend) {
                    walk([&p] { p->close(); });
                }
                walk([&c] { c->wake(); });
            }
            vector<tracked_ptr<GlobalReply>> replies;
            {
                std::lock_guard<std::mutex> g(_q);
                while (!_global_replies.empty()) {
                    replies.push_back(_global_replies.front());
                    _global_replies.pop_front();
                }
            }
            for (auto& r : replies) {
                walk([&r] { r->done.close(); });
            }
            walk([this] { on_closed(); });
            walk.rethrow();
        }

        // A DISCONNECT sent (best effort, a second at most), then the end
        void disconnect(uint32_t reason, std::string_view text, const io::error& e) {
            if (failed.load() || disconnecting.exchange(true)) {
                return;
            }
            Bytes b;
            Writer w(b);
            w.u8(MsgDisconnect).u32(reason).string(text).string("");
            async::go(_disconnect(tracked_ptr<SshConn>(this), std::move(b), e));
        }

        io::error current_error() {
            std::lock_guard<std::mutex> g(_q);
            return error ? *error : ssh_error(net::errc::ssh_disconnected, describe() + ": the connection ended");
        }

        io::error protocol_error(std::string_view what) const {
            return ssh_error(net::errc::ssh_protocol, describe() + ": " + std::string(what));
        }

        // The peer's DISCONNECT as an error: its reason and text
        io::error disconnected(const uint8_t* p, size_t n) const {
            Reader r(p + 1, n - 1);
            uint32_t reason = r.u32();
            Span text = r.string();
            std::string m = describe() + ": disconnected by the peer: " + disconnect_reason(reason);
            if (text.n) {
                m += " (" + printable(text.view()) + ")";
            }
            return ssh_error(reason == DisconnectNoMoreAuthMethods ? net::errc::ssh_auth_failed : net::errc::ssh_disconnected, m);
        }

        // Compression of our writing direction from the next packet sealed
        // (zlib@openssh.com, after the authentication), when negotiated
        void start_compression_out() {
            std::lock_guard<std::mutex> g(_q);
            _comp_out = true;
            if (_zlib_out_wanted && !t->zout) {
                t->new_zout(true);
            }
        }

        void start_compression_in() {
            bool want;
            {
                std::lock_guard<std::mutex> g(_q);
                want = _zlib_in_wanted;
            }
            _comp_in.store(true);
            if (want) {
                zlib_pending_in.store(true, std::memory_order_release);
            }
        }

        // The server's host key changed in a later exchange: refused
        bool same_host_key(const Bytes& blob) const noexcept {
            return host_key_blob == blob;
        }

        // One packet acted on as the read loop acts on it (what the fuzz
        // harnesses drive): an error ends the connection there
        SGCL_INLINE_HOT optional<io::error> dispatch(const uint8_t* p, size_t n) {
            return _dispatch(p, n);
        }

        // A packet written for the tests: the sealing and the write as any
        // other message, the key exchange's gate passed by (a message
        // injected where the protocol forbids it)
        // rules-lint: ok a packet's payload, across its write; the program's own, held for the call it awaits
        static async::task<expected<void, io::error>> co_send_raw(tracked_ptr<SshConn> self, Bytes payload) noexcept {
            auto g = co_await self->write_lock.scoped_lock();
            {
                std::lock_guard<std::mutex> q(self->_q);
                self->_seal(payload.data(), payload.size(), nullptr, 0);
            }
            co_return co_await self->_write_out();
        }

        // Whether a key exchange's values are held (its ephemeral private
        // key, K), for tests: none between exchanges
        SGCL_INLINE_HOT bool holds_exchange() const noexcept {
            return _exchange != nullptr;
        }

        // The key exchanges completed (the first one included), for tests
        SGCL_INLINE_HOT uint64_t kex_count() const noexcept {
            return _kex_count.load(std::memory_order_relaxed);
        }

        // The bytes posted and not sealed yet, as the read loop's mark
        // counts them, for tests
        SGCL_INLINE_HOT size_t posted_bytes() const noexcept {
            return _backlog.size();
        }

    protected:
        // --- the read loop --------------------------------------------------------

        static async::task<void> _read_loop(tracked_ptr<SshConn> self) noexcept {
            // a callable of the program's that throws on a message (a net:
            // the client's host_key_callback, asked at the first key
            // exchange only, and the server's forwarding hooks are caught
            // where they are called, DESIGN 1244): the connection ends, so
            // that what waits for its
            // end (the channels, a server's connection task) does not wait
            // for good, and the exception goes on to on_unhandled (DESIGN
            // 1144). One try around the loop, not one a packet: nothing is
            // added to a packet's path
            std::exception_ptr thrown;
            try {
                for (;;) {
                    if (self->_backlog.over()) {
                        // the peer does not read its answers: nothing more read
                        // until the flusher has written half of them. During a key
                        // exchange the queue waits for the peer's messages, which
                        // are not read meanwhile: the connection ends instead
                        bool kex;
                        {
                            std::lock_guard<std::mutex> g(self->_q);
                            kex = self->_kex_out;
                        }
                        if (kex) {
                            self->fail_with(self->protocol_error("the peer does not read its answers during a key exchange"));
                            break;
                        }
                        if (!co_await self->_backlog.wait()) {
                            break;   // the connection ended
                        }
                        continue;
                    }
                    auto p = co_await self->co_read_packet();
                    if (!p) {
                        self->fail_with(p.error());
                        break;
                    }
                    self->last_read_ns.store(sgcl::clock::now().time_since_epoch().count(), std::memory_order_relaxed);
                    auto e = self->_dispatch(p->p, p->n);
                    self->t->wipe_packet();   // acted on: what the packet carried is copied where it goes (a channel, the inbox) or dropped
                    if (e) {
                        if (e->code() == net::errc::ssh_protocol || e->code() == net::errc::ssh_handshake) {
                            self->disconnect(DisconnectProtocolError, e->path().as_string_view(), *e);
                        } else {
                            self->fail_with(*e);
                        }
                        break;
                    }
                    self->_check_rekey_in();
                }
            } catch (...) {
                thrown = std::current_exception();
                self->t->wipe_packet();   // the packet the hook threw on, zeroed as one acted on
                if (!self->failed.load()) {
                    self->fail_with(ssh_error(net::errc::ssh_disconnected, self->describe() + ": a hook of the program's threw"));
                }
            }
            // nothing reads the packets' buffers any more: their plaintext
            // zeroed now, not at the collection; nor an exchange the
            // connection's end broke off, its ephemeral key and K zeroed by
            // their destructors (the reader alone touches it)
            self->t->wipe_in();
            self->_exchange.reset();
            if (thrown) {
                std::rethrow_exception(thrown);
            }
        }

        // One packet acted on, never waiting; an error ends the connection
        optional<io::error> _dispatch(const uint8_t* p, size_t n) {
            if (n == 0) {
                return protocol_error("an empty packet");
            }
            const uint8_t msg = p[0];
            if (_skip_guess) {   // the peer's wrong guess (RFC 4253 §7)
                _skip_guess = false;
                if (msg >= 30 && msg <= 49) {
                    return nullopt;
                }
            }
            switch (msg) {
                case MsgDisconnect:
                    return disconnected(p, n);
                case MsgIgnore:
                case MsgDebug:
                case MsgUnimplemented:
                    return nullopt;
                case MsgKexinit:
                case MsgNewkeys:
                case MsgKexInit:
                case MsgKexReply:
                    return _kex_message(p, n);
                case MsgExtInfo:
                    // RFC 8308 §2.4: after the first NEWKEYS or just before
                    // USERAUTH_SUCCESS; one after the authentication is passed
                    // over (the algorithms it names serve the authentication)
                    if (!authenticated.load()) {
                        _ext_info(p, n);
                    }
                    return nullopt;
                default:
                    break;
            }
            if (_step != KexStep::idle && msg >= 50) {
                return protocol_error("a message during the key exchange");
            }
            if (msg == MsgServiceRequest || msg == MsgServiceAccept || (msg >= 50 && msg <= 79)) {
                if (authenticated.load()) {
                    return nullopt;   // a late banner, an extra answer: passed over
                }
                if (is_client && msg == MsgUserauthSuccess) {
                    // compression starts with the next packet, both ways, and
                    // the server's connection messages may follow at once
                    // (OpenSSH's hostkeys-00@openssh.com)
                    start_compression_in();
                    start_compression_out();
                    authenticated.store(true);
                }
                if (!auth_inbox.try_send(string(std::string_view(reinterpret_cast<const char*>(p), n)))) {
                    return protocol_error("too many authentication messages");
                }
                return nullopt;
            }
            if (msg >= 80 && msg <= 127) {
                if (!authenticated.load()) {
                    return protocol_error("a connection message before the authentication");
                }
                return _connection_message(p, n);
            }
            // a message number of no layer here: unimplemented (RFC 4253 §11.4)
            Bytes b;
            Writer w(b);
            w.u8(MsgUnimplemented).u32(t->seq_in - 1);
            post(std::move(b));
            return nullopt;
        }

        optional<io::error> _connection_message(const uint8_t* p, size_t n) {
            Reader r(p + 1, n - 1);
            const uint8_t msg = p[0];
            switch (msg) {
                case MsgGlobalRequest: {
                    Span name = r.string();
                    bool want = r.boolean();
                    if (!r.ok()) {
                        return protocol_error("a malformed global request");
                    }
                    tracked_ptr<GlobalSlot> slot;
                    if (want) {
                        slot = make_tracked<GlobalSlot>();
                        std::lock_guard<std::mutex> g(_slots_m);
                        _slots.push_back(slot);
                    }
                    on_global_request(name.view(), r, slot);
                    return nullopt;
                }
                case MsgRequestSuccess:
                case MsgRequestFailure: {
                    tracked_ptr<GlobalReply> reply;
                    {
                        std::lock_guard<std::mutex> g(_q);
                        if (_global_replies.empty()) {
                            return protocol_error("a global reply with no request");
                        }
                        reply = _global_replies.front();
                        _global_replies.pop_front();
                    }
                    Span rest = r.rest();
                    reply->done.try_send(pair<bool, string>(msg == MsgRequestSuccess, string(rest.view())));
                    return nullopt;
                }
                case MsgChannelOpen: {
                    Span type = r.string();
                    uint32_t sender = r.u32();
                    uint32_t window = r.u32();
                    uint32_t max_packet = r.u32();
                    if (!r.ok()) {
                        return protocol_error("a malformed channel open");
                    }
                    on_channel_open(type.view(), sender, window, max_packet, r);
                    return nullopt;
                }
                default:
                    break;
            }
            uint32_t id = r.u32();
            if (!r.ok()) {
                return protocol_error("a malformed channel message");
            }
            tracked_ptr<ChannelImpl> c = channel(id);
            if (!c || c->confirming.load(std::memory_order_acquire)) {
                return protocol_error("a message for a channel that is not open");
            }
            switch (msg) {
                case MsgChannelOpenConfirmation: {
                    uint32_t sender = r.u32();
                    uint32_t window = r.u32();
                    uint32_t max_packet = r.u32();
                    if (!r.ok()) {
                        return protocol_error("a malformed open confirmation");
                    }
                    bool close_now = false;
                    {
                        std::lock_guard<std::mutex> g(c->m);
                        if (c->opened || c->open_error) {
                            return protocol_error("a second open confirmation");
                        }
                        c->remote_id = sender;
                        c->remote_window = window;
                        c->remote_max_packet = std::max<uint32_t>(1, std::min<uint32_t>(max_packet, 256 * 1024 - 1024));
                        c->opened = true;
                        close_now = c->close_out;   // closed by the program while it opened
                        c->close_out = false;
                    }
                    c->wake();
                    if (close_now) {
                        close_channel(c);
                    }
                    return nullopt;
                }
                case MsgChannelOpenFailure: {
                    uint32_t reason = r.u32();
                    Span text = r.string();
                    {
                        std::lock_guard<std::mutex> g(c->m);
                        if (c->opened || c->open_error) {
                            return protocol_error("an open failure for an open channel");
                        }
                        std::string m = describe() + ": " + c->type + ": ";
                        switch (reason) {
                            case OpenAdministrativelyProhibited: m += "administratively prohibited"; break;
                            case OpenConnectFailed: m += "connect failed"; break;
                            case OpenUnknownChannelType: m += "unknown channel type"; break;
                            case OpenResourceShortage: m += "resource shortage"; break;
                            default: m += "refused"; break;
                        }
                        if (text.n) {
                            m += " (" + printable(text.view()) + ")";
                        }
                        c->open_error = ssh_error(net::errc::ssh_channel_refused, m);
                    }
                    remove_channel(id);
                    c->wake();
                    return nullopt;
                }
                case MsgChannelWindowAdjust: {
                    uint32_t add = r.u32();
                    if (!r.ok()) {
                        return protocol_error("a malformed window adjust");
                    }
                    {
                        std::lock_guard<std::mutex> g(c->m);
                        // a window past 2^32 - 1 is held there (RFC 4254 §5.2)
                        c->remote_window = std::min<uint64_t>(c->remote_window + add, 0xFFFFFFFFu);
                    }
                    c->wake();
                    return nullopt;
                }
                case MsgChannelData:
                case MsgChannelExtendedData: {
                    int stream = 0;
                    if (msg == MsgChannelExtendedData) {
                        uint32_t code = r.u32();
                        if (code != 1) {   // only SSH_EXTENDED_DATA_STDERR is defined
                            Span skip = r.string();
                            (void)skip;
                            return r.ok() ? nullopt : optional<io::error>(protocol_error("malformed extended data"));
                        }
                        stream = 1;
                    }
                    Span data = r.string();
                    if (!r.done()) {
                        return protocol_error("malformed channel data");
                    }
                    if (data.n > c->local_max_packet + 1024 || !c->deliver(stream, data.p, data.n)) {
                        return protocol_error("channel data past the window or after the end");
                    }
                    return nullopt;
                }
                case MsgChannelEof: {
                    {
                        std::lock_guard<std::mutex> g(c->m);
                        c->eof_in = true;
                        c->let_go_read_locked();
                    }
                    c->wake();
                    return nullopt;
                }
                case MsgChannelClose: {
                    bool free_now = false;
                    vector<tracked_ptr<async::detail::ChannelState<bool>>> pend;
                    {
                        std::lock_guard<std::mutex> g(c->m);
                        if (c->close_in) {
                            return protocol_error("a second channel close");
                        }
                        c->close_in = true;
                        c->let_go_read_locked();
                        free_now = c->close_out;
                        pend = c->pending;
                        c->pending.clear();
                    }
                    for (auto& x : pend) {
                        x->close();
                    }
                    c->wake();
                    c->on_peer_close();
                    if (free_now) {
                        remove_channel(id);
                    } else {
                        close_channel(c);   // ours in answer, after the writes in progress
                    }
                    return nullopt;
                }
                case MsgChannelRequest: {
                    Span name = r.string();
                    bool want = r.boolean();
                    if (!r.ok()) {
                        return protocol_error("a malformed channel request");
                    }
                    c->on_request(name.view(), want, r);
                    return nullopt;
                }
                case MsgChannelSuccess:
                case MsgChannelFailure: {
                    tracked_ptr<async::detail::ChannelState<bool>> reply;
                    {
                        std::lock_guard<std::mutex> g(c->m);
                        if (c->pending.empty()) {
                            return protocol_error("a channel reply with no request");
                        }
                        reply = c->pending.front();
                        c->pending.erase(c->pending.begin());
                    }
                    reply->try_send(msg == MsgChannelSuccess);
                    c->wake();   // a wait that watches the answer beside the data (client::run)
                    return nullopt;
                }
                default:
                    return protocol_error("an unknown connection message");
            }
        }

        // RFC 8308: the server's algorithms of user signatures
        void _ext_info(const uint8_t* p, size_t n) {
            Reader r(p + 1, n - 1);
            uint32_t count = r.u32();
            for (uint32_t i = 0; i < count && r.ok(); ++i) {
                Span name = r.string();
                Span value = r.string();
                if (r.ok() && name.view() == "server-sig-algs" && is_client) {
                    server_sig_algs.clear();
                    Bytes b;
                    Writer w(b);
                    w.string(value);
                    Reader lr(b.data(), b.size());
                    for (auto a : lr.name_list()) {
                        server_sig_algs.emplace_back(a);
                    }
                }
            }
        }

        // --- the key exchange machine ----------------------------------------------

        // Whether a KEXINIT payload offers the peer's strict-KEX marker
        SGCL_API bool _strict_offered(const uint8_t* p, size_t n) const;

        // Our KEXINIT queued when it is not out yet (under _q): the gate shut
        void _post_kexinit_locked(bool first) {
            if (_kex_out) {
                return;
            }
            _our_kexinit = make_kexinit(settings.prefs, is_client, first);
            _backlog.add(_our_kexinit.size() + PostedItemCost);
            _kex_q.push_back(OutItem{_our_kexinit, 0});
            _kex_out = true;
            _gate = make_tracked<async::detail::ChannelState<void>>();
        }

        SGCL_API void _post_kexinit(bool first);

        optional<io::error> _kex_message(const uint8_t* p, size_t n) {
            const uint8_t msg = p[0];
            if (msg == MsgKexinit) {
                if (_step != KexStep::idle) {
                    return protocol_error("a KEXINIT during a key exchange");
                }
                Kexinit peer;
                if (!read_kexinit(p, n, peer)) {
                    return protocol_error("a malformed KEXINIT");
                }
                Bytes ours;
                {
                    std::lock_guard<std::mutex> g(_q);
                    _post_kexinit_locked(session_id.empty());
                    ours = _our_kexinit;
                }
                _flush_soon();
                _peer_kexinit.assign(p, p + n);
                Kexinit mine;
                read_kexinit(ours.data(), ours.size(), mine);
                Negotiated neg;
                const char* e = is_client ? negotiate(mine, peer, true, neg) : negotiate(peer, mine, false, neg);
                if (e) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": " + e);
                }
                if (session_id.empty()) {
                    strict = neg.strict;
                    _strict_known = true;
                    if (strict && _peer_kexinit_count == 0 && t->packets_in != 1) {
                        return ssh_error(net::errc::ssh_handshake, describe() + ": strict KEX: the KEXINIT is not the first packet");
                    }
                    _peer_ext_info = neg.ext_info;
                }
                {
                    // the compression of this exchange's keys (zlib@openssh.com
                    // starts anew at each NEWKEYS once it has started, as
                    // OpenSSH's streams do)
                    std::lock_guard<std::mutex> g(_q);
                    _zlib_out_wanted = neg.zlib[is_client ? 0 : 1];
                    _zlib_in_wanted = neg.zlib[is_client ? 1 : 0];
                }
                ++_peer_kexinit_count;
                _neg = neg;
                _skip_guess = neg.guess_wrong;
                _exchange = std::make_unique<KexExchange>(*neg.kex);
                if (is_client) {
                    post(_exchange->client_init(), true);
                    _step = KexStep::await_reply;
                } else {
                    _step = KexStep::await_init;
                }
                return nullopt;
            }
            if (msg == MsgKexReply && is_client && _step == KexStep::await_reply) {
                Span host_key, signature;
                HashInputs in{local_version, peer_version, &_our_kexinit, &_peer_kexinit};
                if (const char* e = _exchange->client_reply(p, n, in, host_key, signature)) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": " + e);
                }
                Bytes blob(host_key.p, host_key.p + host_key.n);
                if (session_id.empty()) {
                    if (auto e = check_host_key(blob, *_neg.host_key, _exchange->h(), signature)) {
                        return e;
                    }
                    host_key_blob = blob;
                    host_key_alg.assign(_neg.host_key->name);
                } else {
                    ParsedKey pk;
                    if (!same_host_key(blob) || !parse_key(blob.data(), blob.size(), pk) ||
                        !verify(pk.key, _neg.host_key->signature, _exchange->h().data(), _exchange->h().size(), signature.p, signature.n)) {
                        return ssh_error(net::errc::ssh_handshake, describe() + ": the host key changed or its signature failed in a later key exchange");
                    }
                }
                _keys_ready();
                return nullopt;
            }
            if (msg == MsgKexInit && !is_client && _step == KexStep::await_init) {
                Bytes blob, sig;
                if (!host_key_of(*_neg.host_key, blob)) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": no host key of the algorithm negotiated");
                }
                HashInputs in{peer_version, local_version, &_peer_kexinit, &_our_kexinit};
                Bytes reply;
                if (const char* e = _exchange->server_init(p, n, in, blob, reply)) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": " + e);
                }
                const HostSign signed_by = sign_host(*_neg.host_key, _exchange->h(), sig);
                if (signed_by == HostSign::closed) {
                    return io::error(io::errc::closed, "ssh", string(describe() + ": the host key is closed"));
                }
                if (signed_by != HostSign::made) {
                    return ssh_error(net::errc::ssh_handshake, describe() + ": the host key did not sign (a fault in its RSA computation, or no key of the algorithm)");
                }
                Writer w(reply);
                w.string(sig);
                post(std::move(reply), true);
                _keys_ready();
                return nullopt;
            }
            if (msg == MsgNewkeys && _step == KexStep::await_newkeys && n == 1) {
                // the reading direction's new keys from the next packet on
                t->in = std::move(t->next_in);
                if (strict) {
                    t->seq_in = 0;
                }
                if (_comp_in.load()) {
                    bool want;
                    {
                        std::lock_guard<std::mutex> g(_q);
                        want = _zlib_in_wanted;
                    }
                    zlib_pending_in.store(false);
                    t->new_zin(want);
                }
                t->in_bytes.store(0, std::memory_order_relaxed);
                t->in_packets.store(0, std::memory_order_relaxed);
                _step = KexStep::idle;
                return nullopt;
            }
            return protocol_error("an unexpected key exchange message");
        }

        // K and H known: the session id kept (the first H), the keys of both
        // directions derived, our NEWKEYS posted (its keys installed after it
        // is sealed), and an EXT_INFO after it when the server offers one
        void _keys_ready() {
            const bool first = session_id.empty();
            if (first) {
                session_id = _exchange->h();
                _have_session.store(true, std::memory_order_release);
            }
            const int out_dir = is_client ? 0 : 1;
            t->next_out = std::make_unique<PacketKeys>();
            t->next_in = std::make_unique<PacketKeys>();
            install_keys(*t->next_out, _neg, out_dir, *_exchange, session_id);
            install_keys(*t->next_in, _neg, 1 - out_dir, *_exchange, session_id);
            // the exchange's work ends with its keys derived: its ephemeral
            // private key and K let go now, zeroed by their destructors, not
            // kept for the connection's life (RULES 3.17)
            _exchange.reset();
            Bytes nk{MsgNewkeys};
            post(std::move(nk), true, 1);
            if (first && !is_client && _peer_ext_info) {
                Bytes b;
                Writer w(b);
                w.u8(MsgExtInfo).u32(1).string("server-sig-algs");
                std::vector<std::string_view> algs = {"ssh-ed25519", "ecdsa-sha2-nistp256", "ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521", "rsa-sha2-512", "rsa-sha2-256"};
                w.name_list(algs);
                post(std::move(b), true);
            }
            _step = KexStep::await_newkeys;
        }

        // A key exchange from our side after the byte, packet or time limit,
        // when none runs (under _q). The packets written since the keys were
        // installed are the sequence numbers' distance, which never wraps:
        // the exchange starts at 2^31 of them
        void _maybe_rekey_locked() {
            if (_kex_out || !_have_session.load(std::memory_order_acquire) || _step.load(std::memory_order_acquire) != KexStep::idle) {
                return;
            }
            const bool due = t->out_bytes >= settings.rekey_bytes || t->in_bytes.load(std::memory_order_relaxed) >= settings.rekey_bytes ||
                             uint32_t(t->seq_out - t->seq_out_kex) >= RekeyPackets || t->in_packets.load(std::memory_order_relaxed) >= RekeyPackets ||
                             (settings.rekey_interval > duration::zero() && sgcl::clock::now() - _kex_time >= settings.rekey_interval);
            if (due) {
                _post_kexinit_locked(false);
            }
        }

        void _check_rekey_in() {
            bool start = false;
            {
                std::lock_guard<std::mutex> g(_q);
                bool was = _kex_out;
                _maybe_rekey_locked();
                if (!was && _kex_out && !_flushing) {
                    _flushing = true;
                    start = true;
                }
            }
            if (start) {
                async::go(_flush(tracked_ptr<SshConn>(this)));
            }
        }

        void _flush_soon() {
            bool start = false;
            {
                std::lock_guard<std::mutex> g(_q);
                if (!_flushing && (!_kex_q.empty() || (!_kex_out && !_norm_q.empty()))) {
                    _flushing = true;
                    start = true;
                }
            }
            if (start) {
                async::go(_flush(tracked_ptr<SshConn>(this)));
            }
        }

        // --- sealing (under the write lock and _q) -----------------------------------

        void _seal(const uint8_t* head, size_t head_size, const uint8_t* body, size_t body_size) {
            Transport& tr = *t;
            const size_t before = tr.wbuf.size();
            if (tr.zout) {
                SecretBuffer joined;   // a payload in the clear: zeroed when it goes
                const uint8_t* p = head;
                size_t n = head_size;
                if (body_size) {
                    joined.b.reserve(head_size + body_size);
                    joined.b.insert(joined.b.end(), head, head + head_size);
                    joined.b.insert(joined.b.end(), body, body + body_size);
                    p = joined.b.data();
                    n = joined.b.size();
                }
                // room for DEFLATE's worst case grown by a wiping growth
                // first, so that the compressor never grows the buffer
                // itself (it would free the old block unzeroed)
                tr.zbuf.clear();
                wiping_room(tr.zbuf, ZlibOut::bound(n));
                tr.zout->compress(p, n, tr.zbuf);
                wiping_room(tr.wbuf, tr.zbuf.size() + tr.out->overhead());
                tr.out->seal(tr.seq_out, tr.zbuf.data(), tr.zbuf.size(), tr.wbuf);
                // the compressed payload is the payload: zeroed once sealed
                crypto::detail::secure_zero(tr.zbuf.data(), tr.zbuf.size());
                tr.zbuf.clear();
            } else {
                wiping_room(tr.wbuf, head_size + body_size + tr.out->overhead());
                tr.out->seal(tr.seq_out, head, head_size, body, body_size, tr.wbuf);
            }
            ++tr.seq_out;
            tr.out_bytes += tr.wbuf.size() - before;
        }

        // The posted messages sealed: the key exchange's, or (kex false) the
        // rest, which wait while an exchange runs
        void _seal_posted_locked(bool kex) {
            auto& q = kex ? _kex_q : _norm_q;
            while (!q.empty()) {
                if (!kex && _kex_out) {
                    return;
                }
                OutItem item = std::move(q.front());
                q.pop_front();
                _seal(item.payload.data(), item.payload.size(), nullptr, 0);
                // The read loop waiting for the backlog's room and the
                // writers at the gate woken quietly (DESIGN 1130): the
                // sealing goes on to its end and the new keys are installed
                // whatever a wake meets; where the workers cannot start (a
                // channel's write on a program's thread, try_channel_write_now)
                // the woken tasks are queued for their next start. A throw
                // here left _kex_out set and every writer waiting for good.
                // Only when a posted message is sealed: a write with none
                // pays nothing
                async::detail::QuietWakes quiet;
                _backlog.remove(item.payload.size() + PostedItemCost);
                if (item.action == 1) {
                    _install_out_locked();
                }
            }
        }

        // After our NEWKEYS: the writing direction's new keys, the sequence
        // number from 0 with strict KEX, the gate opened when the reading
        // direction is done too or later (the writers may go on as soon as
        // our NEWKEYS is out: RFC 4253 §7.3)
        void _install_out_locked() {
            Transport& tr = *t;
            tr.out = std::move(tr.next_out);
            if (strict) {
                tr.seq_out = 0;
            }
            tr.seq_out_kex = tr.seq_out;
            if (_comp_out) {
                tr.new_zout(_zlib_out_wanted);
            }
            tr.out_bytes = 0;
            _kex_out = false;
            _kex_time = sgcl::clock::now();
            _gate->close();
            _kex_count.fetch_add(1, std::memory_order_relaxed);
        }

        // The sealed bytes written (under the write lock, outside _q)
        // The sealed bytes begun on the transport without a frame
        // (ConnImpl::start_write): true when they are all written (or the
        // write failed, which ends the connection), false when a task writes
        // the rest (`rest`; the buffer is held until it ends)
        // `refused`, when given: a write the transport refuses at once is
        // put there, the connection's failure left to the caller (post's
        // inline flush, _fail_soon), not run here
        SGCL_API bool _start_out(optional<async::task<expected<size_t, io::error>>>& rest, optional<io::error>* refused = nullptr);

        void _out_done(const expected<size_t, io::error>& w) {
            _out_let_go();
            if (!w) {
                fail_with(w.error());
            }
        }

        void _out_let_go() noexcept {
            Transport& tr = *t;
            tr.wbuf.clear();
            if (tr.wbuf.capacity() > 1024 * 1024) {
                wipe_block(tr.wbuf);
            }
        }

        // A write of post's inline flush that the transport refused at once
        // (the peer gone): the connection's failure run by a task of its
        // own, never here, where post's caller may hold a channel's lock
        // that fail_with takes, with every channel's (DESIGN 1433: our
        // CLOSE, an EOF, a window adjust are posted under it). The error
        // is recorded first, so that it stays the first one kept; nothing
        // more is queued from here on (post), and the flush ends. Until
        // the task runs, a writer that comes seals and writes, finds the
        // transport refusing too and ends the connection itself (it holds
        // no channel's lock); a close ends it whole, and the task's
        // fail_with then returns at once
        void _fail_soon(const io::error& e) {
            {
                std::lock_guard<std::mutex> q(_q);
                if (!error) {
                    error = e;
                }
                _out_ended = true;
                _flushing = false;
            }
            async::go(_fail_task(tracked_ptr<SshConn>(this), e));
        }

        // Not noexcept: a wake of the end's walk whose start of the workers
        // is refused (rule 5 of async) is rethrown after it and goes, as the
        // read loop's, to async::on_unhandled
        static async::task<void> _fail_task(tracked_ptr<SshConn> self, io::error e) {
            self->fail_with(e);
            co_return;   // a coroutine: without it a plain function falling off its end
        }

        // The writing side's buffers zeroed once the connection has failed:
        // under the write lock, after the write in progress (whose bytes the
        // transport may still be reading), and every later writer sees the
        // failure before it seals
        static async::task<void> _wipe_out(tracked_ptr<SshConn> self) noexcept {
            auto g = co_await self->write_lock.scoped_lock();
            self->t->wipe_out();
        }

        // The sealed bytes written (under the write lock, outside _q)
        async::task<expected<void, io::error>> _write_out() noexcept {
            optional<async::task<expected<size_t, io::error>>> rest;
            if (!_start_out(rest)) {
                auto w = co_await std::move(*rest);
                _out_done(w);
            }
            if (failed.load(std::memory_order_acquire)) {
                co_return fail(current_error());
            }
            co_return expected<void, io::error>();
        }

        // The posted messages sealed and written here, the write lock held
        // (taken by post's try): a write the transport does not take whole
        // goes on in a task, which flushes what comes meanwhile
        void _flush_now(async::mutex::guard g) {
            for (;;) {
                {
                    std::lock_guard<std::mutex> q(_q);
                    if (failed.load() || _out_ended) {
                        _flushing = false;
                        return;
                    }
                    _seal_posted_locked(true);
                    _seal_posted_locked(false);
                    _seal_posted_locked(true);
                    if (t->wbuf.empty()) {
                        _flushing = false;
                        return;
                    }
                }
                optional<async::task<expected<size_t, io::error>>> rest;
                optional<io::error> refused;
                if (!_start_out(rest, &refused)) {
                    async::go(_flush_rest(tracked_ptr<SshConn>(this), std::move(*rest), std::move(g)));
                    return;
                }
                if (refused) [[unlikely]] {
                    _fail_soon(*refused);   // rules-lint: ok once a call: the loop returns at this one wake, nothing after it left unwoken; a refused start is thrown after the record, the task queued for the workers' next start
                    return;
                }
            }
        }

        static async::task<void> _flush_rest(tracked_ptr<SshConn> self, async::task<expected<size_t, io::error>> rest, async::mutex::guard g) noexcept {
            auto w = co_await std::move(rest);
            self->_out_done(w);
            co_await _flush_locked(self);
        }

        static async::task<void> _flush(tracked_ptr<SshConn> self) noexcept {
            auto g = co_await self->write_lock.scoped_lock();
            co_await _flush_locked(self);
        }

        // The flusher's loop, the write lock held by the caller
        static async::task<void> _flush_locked(tracked_ptr<SshConn> self) noexcept {
            for (;;) {
                {
                    std::lock_guard<std::mutex> q(self->_q);
                    if (self->failed.load() || self->_out_ended) {
                        self->_flushing = false;
                        co_return;
                    }
                    self->_seal_posted_locked(true);
                    self->_seal_posted_locked(false);
                    self->_seal_posted_locked(true);
                    if (self->t->wbuf.empty()) {
                        self->_flushing = false;
                        co_return;
                    }
                }
                auto w = co_await self->_write_out();
                if (!w) {
                    std::lock_guard<std::mutex> q(self->_q);
                    self->_flushing = false;
                    co_return;
                }
            }
        }

        // rules-lint: ok short: a DISCONNECT payload
        static async::task<void> _disconnect(tracked_ptr<SshConn> self, Bytes payload, io::error e) noexcept {
            self->transport.set_write_deadline(sgcl::clock::now() + second);
            {
                std::lock_guard<std::mutex> q(self->_q);
                if (!self->error) {
                    self->error = e;
                }
            }
            (void)co_await co_send_raw(self, std::move(payload));
            self->fail_with(e);
        }

        // keepalive@openssh.com with want_reply while the peer is silent;
        // count_max unanswered in a row end the connection
        static async::task<void> _keepalive(tracked_ptr<SshConn> self) noexcept {
            const duration every = self->settings.keepalive_interval;
            int missed = 0;
            bool probing = false;
            int64_t probed_at = 0;
            while (!self->failed.load()) {
                co_await async::sleep(every);
                if (self->failed.load()) {
                    break;
                }
                const int64_t last = self->last_read_ns.load(std::memory_order_relaxed);
                const int64_t now = sgcl::clock::now().time_since_epoch().count();
                if (probing && last >= probed_at) {   // something came since the last probe
                    probing = false;
                    missed = 0;
                }
                if (now - last < every.nanoseconds()) {
                    continue;
                }
                if (probing && ++missed >= self->settings.keepalive_count_max) {
                    self->fail_with(ssh_error(net::errc::ssh_disconnected, self->describe() + ": the peer stopped answering keepalives"));
                    break;
                }
                probing = true;
                probed_at = now;
                Bytes b;
                Writer w(b);
                w.u8(MsgGlobalRequest).string("keepalive@openssh.com").boolean(true);
                async::go(_keepalive_one(self, std::move(b)));
            }
        }

        // rules-lint: ok short: a keepalive
        static async::task<void> _keepalive_one(tracked_ptr<SshConn> self, Bytes b) noexcept {
            (void)co_await co_global_request(self, std::move(b));
        }

        std::mutex _q;                       // the queues, the kex flags, the error
        std::deque<OutItem> _kex_q;   // plain: packets waiting for the writer, at most PostedHighWater bytes with the other queue (Backlog) (DESIGN 886)
        std::deque<OutItem> _norm_q;   // plain: packets waiting for the writer, at most PostedHighWater bytes with the other queue (Backlog) (DESIGN 886)
        net::detail::Backlog _backlog{PostedHighWater};   // the queues' bytes (added and removed under _q)
        bool _flushing = false;
        bool _out_ended = false;             // a write refused or the connection ended: post queues nothing more (DESIGN 1433)
        bool _kex_out = false;               // our KEXINIT queued or sent, our NEWKEYS not yet sealed
        tracked_ptr<async::detail::ChannelState<void>> _gate;   // closed when no exchange shuts the writers out
        Bytes _our_kexinit;   // plain: our KEXINIT, one packet, kept for the exchange hash (DESIGN 886)
        Bytes _peer_kexinit;   // plain: the peer's KEXINIT, one packet, kept for the exchange hash (DESIGN 886)
        std::atomic<KexStep> _step{KexStep::idle};   // the read loop's; read by the writers' rekey check
        std::atomic<bool> _have_session{false};      // the first exchange's H kept
        Negotiated _neg;
        // rules-lint: ok let go when the exchange's keys are installed (_keys_ready), when a first exchange fails
        // (co_first_kex) or at the reader's end, which client::close() brings; none held between exchanges
        // (SshFreedSecrets.AKeyExchangeLetsItsSecretsGoWhenItsKeysAreInstalled)
        std::unique_ptr<KexExchange> _exchange;   // plain: one key exchange's values (secrets their holder zeroes, RULES 3.17), let go of when its keys are installed, or at the reader's end (DESIGN 886; the test SshFreedSecrets.AKeyExchangeLetsItsSecretsGoWhenItsKeysAreInstalled)
        bool _skip_guess = false;
        bool _strict_known = false;
        bool _peer_ext_info = false;
        bool _zlib_out_wanted = false;       // under _q
        bool _zlib_in_wanted = false;        // under _q
        bool _comp_out = false;              // delayed compression began (under _q)
        std::atomic<bool> _comp_in{false};
        uint64_t _peer_kexinit_count = 0;
        time_point _kex_time = sgcl::clock::now();
        std::atomic<uint64_t> _kex_count{0};
        deque<tracked_ptr<GlobalReply>> _global_replies;   // under _q
        std::mutex _slots_m;
        deque<tracked_ptr<GlobalSlot>> _slots;
        std::mutex _ch_m;
        vector<tracked_ptr<ChannelImpl>> _channels;
    };

    inline string ChannelImpl::describe() const {
        return string("ssh " + conn->describe() + " channel " + std::to_string(local_id));
    }



    inline bool ChannelImpl::deliver(int stream, const uint8_t* p, size_t n) {
        bool dropped = false;
        return _deliver_locked(stream, p, n, dropped);
    }

    // A session's end as the peer reports it (RFC 4254 §6.10); everything
    // else refused when a reply is wanted
    inline void ChannelImpl::on_request(std::string_view name, bool want_reply, Reader& r) {
        bool ok = false;
        if (name == "exit-status") {
            uint32_t code = r.u32();
            if (r.ok()) {
                std::lock_guard<std::mutex> g(m);
                exit_status = code;
                ok = true;
            }
        } else if (name == "exit-signal") {
            Span sig = r.string();
            bool core = r.boolean();
            Span msg = r.string();
            (void)r.string();
            if (r.ok()) {
                std::lock_guard<std::mutex> g(m);
                exit_signal.assign(printable(sig.view()));
                core_dumped = core;
                exit_message.assign(printable(msg.view()));
                ok = true;
            }
        }
        if (ok) {
            wake();
        }
        if (want_reply) {
            Bytes b;
            Writer w(b);
            w.u8(ok ? MsgChannelSuccess : MsgChannelFailure).u32(remote_id);
            conn->post(std::move(b));
        }
    }
}

