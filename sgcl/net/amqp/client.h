//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/amqp/error.h>
#include <sgcl/net/amqp/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/array.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// The client of AMQP 0-9-1 (RabbitMQ's protocol): a connection, its
// channels, the declarations of exchanges and queues, publications with
// publisher confirms, consumers, get, acknowledgements
namespace sgcl::inline v1::net::amqp {
    class client;
    class channel;
    class consumer;

    namespace detail {
        using AmqpBlock = array<std::byte, 16384>;

        struct AmqpConnState;

        struct AmqpRpc;   // src/net/amqp/client_state.h (the library's alone)

        struct AmqpConsumerState;   // src/net/amqp/client_state.h (the library's alone)

        struct AmqpChannelState;   // src/net/amqp/client_state.h (the library's alone)

        struct AmqpConnState;   // src/net/amqp/client_state.h (the library's alone)

        inline constexpr size_t AmqpOutboxLimit = size_t(4) << 20;

        SGCL_API io::error amqp_ended(AmqpConnState& s);

        // A channel's end: its waiting method, its consumers, its unconfirmed
        // publications told
        SGCL_API void amqp_channel_end(AmqpChannelState& ch, const io::error& e);

        SGCL_API void amqp_end(AmqpConnState& s, const io::error& e);

        // The rest of a write the caller began, then what came meanwhile:
        // false when the write failed (the connection ended)
        SGCL_API async::task<bool> amqp_finish(tracked_ptr<AmqpConnState> s, async::task<expected<size_t, io::error>> rest) noexcept;

        // Frames written whole, in the order of the calls. Publications and
        // acknowledgements (buffered) go to the outbox and the flusher is
        // rung, which writes everything appended meanwhile in one piece; the
        // rest (a method waited for) is written by the caller itself when no
        // write is in progress, and appended behind it otherwise. under_lock
        // runs under the lock that orders the writes (a confirm's number).
        // Past the outbox's limit, a promise the caller waits on until the
        // flusher made room. A write the socket took in part goes on in
        // *rest, which the caller awaits before its bytes go away (they are
        // not copied: the task writes from them)
        // (under_lock as a function and its object: the body in the
        // library, which alone sees the connection's state, DESIGN 571)
        using AmqpUnderLock = optional<io::error> (*)(void*);
        SGCL_API expected<tracked_ptr<async::promise<bool>>, io::error> amqp_send(const tracked_ptr<AmqpConnState>& sp, std::string_view bytes, bool buffered,
                                                                                AmqpUnderLock under_lock_fn, void* under_lock_object, optional<async::task<bool>>& rest);

        SGCL_API expected<tracked_ptr<async::promise<bool>>, io::error> amqp_send(const tracked_ptr<AmqpConnState>& sp, std::string_view bytes, bool buffered,
                                                                                optional<async::task<bool>>& rest);

        template<class F>
        SGCL_INLINE_HOT expected<tracked_ptr<async::promise<bool>>, io::error> amqp_send(const tracked_ptr<AmqpConnState>& sp, std::string_view bytes, bool buffered,
                                                                                         F&& under_lock, optional<async::task<bool>>& rest) {
            return amqp_send(sp, bytes, buffered, [](void* f) -> optional<io::error> { return (*static_cast<std::remove_reference_t<F>*>(f))(); }, &under_lock, rest);
        }

        // A frame written; its end waited for when the socket took it in
        // part. A reply of the reader's goes buffered (copied into the
        // outbox for the flusher) and never waits for room there either, so
        // that the reader never waits on a write: such replies are a few
        // bytes, one at most for each frame read
        SGCL_API async::task<expected<void, io::error>> amqp_write(tracked_ptr<AmqpConnState> s, std::string bytes, bool reply = false) noexcept;

        // The flusher: the outbox written, in one write each time it is
        // taken, until it is empty
        SGCL_API async::task<> amqp_flusher(tracked_ptr<AmqpConnState> s) noexcept;

        // A reply of the broker's close: its code and text
        SGCL_API io::error amqp_close_error(std::string_view args, const char* op);

        // A content complete: given to its consumer, its get or the returns.
        // A consumer whose queue is full is handed back with its delivery in
        // pending, for the reader to wait on (the only wait of a content)
        SGCL_API tracked_ptr<AmqpConsumerState> amqp_content_done(AmqpChannelState& ch, amqp::delivery& pending);

        // A method on a channel other than 0: false for one that does not
        // read or was not asked for; what to answer in reply
        SGCL_API bool amqp_channel_method(AmqpConnState& s, const tracked_ptr<AmqpChannelState>& ch, uint32_t method, std::string_view args, std::string& reply);

        // Heartbeats (0-9-1 §4.2.7): one when nothing was written for half
        // the interval the two sides agreed
        SGCL_API async::task<> amqp_heartbeats(tracked_ptr<AmqpConnState> s) noexcept;
    }

    // A consumer's deliveries (basic.consume), in the order the broker sent
    // them; receive waits for the next. A handle of two words, the
    // consumer's state and its channel's: a copy shares both, the same
    // consumer.
    class consumer {
    public:
        // No consumer: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        consumer() noexcept = default;

        // `receive()` on this thread, `co_await async_receive()` in a task
        expected<delivery, io::error> receive() const {
            return async_receive().wait();
        }

        async::task<expected<delivery, io::error>> async_receive() const {
            return _co_receive(_state());
        }

        // The next delivery when one is there, at once
        SGCL_API optional<delivery> try_receive() const;

        // The consumer's tag, the broker's when none was asked for
        SGCL_API string tag() const;

        // basic.cancel: no more deliveries; those received and not acked
        // go back to the queue when the channel closes
        // `cancel()` on this thread, `co_await async_cancel()` in a task
        expected<void, io::error> cancel() const {
            return async_cancel().wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_cancel() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const consumer& a, const consumer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend class channel;

        consumer(tracked_ptr<detail::AmqpConsumerState> s, tracked_ptr<detail::AmqpChannelState> ch) noexcept
        : _s(std::move(s)), _ch(std::move(ch)) {
        }

        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        const tracked_ptr<detail::AmqpConsumerState>& _state() const {
            return io::detail::held(_s, "net::amqp::consumer");
        }

        SGCL_API static async::task<expected<delivery, io::error>> _co_receive(tracked_ptr<detail::AmqpConsumerState> s) noexcept;

        tracked_ptr<detail::AmqpConsumerState> _s;
        tracked_ptr<detail::AmqpChannelState> _ch;
    };

    // A channel of a connection (0-9-1 §2.2.5): the declarations, the
    // publications, the consumers, the acknowledgements. A handle of one
    // word; its synchronous methods are taken one at a time. A refusal of
    // the broker's closes the channel (AMQP's rule): its error is the
    // operation's, and every later operation gets it too.
    class channel {
    public:
        // No channel: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        channel() noexcept = default;

        // exchange.declare
        // `declare_exchange(...)` on this thread, `co_await async_declare_exchange(...)` in a task
        expected<void, io::error> declare_exchange(const string& name, const exchange_options& o = {}) const {
            return async_declare_exchange(name, o).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_declare_exchange(string name, exchange_options o = {}) const;

        // exchange.delete
        // `delete_exchange(...)` on this thread, `co_await async_delete_exchange(...)` in a task
        expected<void, io::error> delete_exchange(const string& name, bool if_unused = false) const {
            return async_delete_exchange(name, if_unused).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_delete_exchange(string name, bool if_unused = false) const;

        // queue.declare: a queue of the name, the broker's own name for an
        // empty one (exclusive then, as a reply queue is)
        // `declare_queue(...)` on this thread, `co_await async_declare_queue(...)` in a task
        expected<queue_info, io::error> declare_queue(const string& name = {}, const queue_options& o = {}) const {
            return async_declare_queue(name, o).wait();
        }

        SGCL_API async::task<expected<queue_info, io::error>> async_declare_queue(string name = {}, queue_options o = {}) const;

        // queue.bind: the exchange's messages of the routing key (a topic's
        // pattern, a headers exchange's arguments) to the queue
        // `bind_queue(...)` on this thread, `co_await async_bind_queue(...)` in a task
        expected<void, io::error> bind_queue(const string& queue, const string& exchange, const string& routing_key, const table& arguments = {}) const {
            return async_bind_queue(queue, exchange, routing_key, arguments).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_bind_queue(string queue, string exchange, string routing_key, table arguments = {}) const;

        // queue.unbind
        // `unbind_queue(...)` on this thread, `co_await async_unbind_queue(...)` in a task
        expected<void, io::error> unbind_queue(const string& queue, const string& exchange, const string& routing_key, const table& arguments = {}) const {
            return async_unbind_queue(queue, exchange, routing_key, arguments).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_unbind_queue(string queue, string exchange, string routing_key, table arguments = {}) const;

        // queue.purge: the queue's ready messages dropped; how many
        // `purge_queue(...)` on this thread, `co_await async_purge_queue(...)` in a task
        expected<uint32_t, io::error> purge_queue(const string& queue) const {
            return async_purge_queue(queue).wait();
        }

        SGCL_API async::task<expected<uint32_t, io::error>> async_purge_queue(string queue) const;

        // queue.delete: the queue and its messages; how many it held
        // `delete_queue(...)` on this thread, `co_await async_delete_queue(...)` in a task
        expected<uint32_t, io::error> delete_queue(const string& queue, bool if_unused = false, bool if_empty = false) const {
            return async_delete_queue(queue, if_unused, if_empty).wait();
        }

        SGCL_API async::task<expected<uint32_t, io::error>> async_delete_queue(string queue, bool if_unused = false, bool if_empty = false) const;

        // basic.qos: how many unacked deliveries the broker sends this
        // channel's consumers (each of them; all together with global)
        // `qos(...)` on this thread, `co_await async_qos(...)` in a task
        expected<void, io::error> qos(uint16_t prefetch_count, bool global = false) const {
            return async_qos(prefetch_count, global).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_qos(uint16_t prefetch_count, bool global = false) const;

        // confirm.select: from now on every publication waits for the
        // broker's ack (errc::nacked for a nack)
        // `confirm()` on this thread, `co_await async_confirm()` in a task
        expected<void, io::error> confirm() const {
            return async_confirm().wait();
        }

        async::task<expected<void, io::error>> async_confirm() const {
            return _co_confirm(_state());
        }

        // basic.publish: the message to the exchange with the routing key
        // ("" is the default exchange, whose routing key is a queue's name).
        // Written and gone, or with confirms on, waited for until the broker
        // acked it. A mandatory message no queue takes comes back to
        // receive_returned. A body past the client's options::max_body is
        // refused with errc::content_too_large before anything is written:
        // a body this client would not read back (DESIGN 1017). The body is
        // bytes: of an object that gives them (family::bytes: a string, a
        // string_slice, a vector<byte>, a slice<const byte>, a class of the
        // program), kept with its owner, no copy; of a span or a text
        // without an owner (a literal, a std::string, a view), copied once.
        // An asynchronous form shares a vector<byte> until it ends: not a
        // snapshot.
        // `publish(...)` on this thread, `co_await async_publish(...)` in a task
        expected<void, io::error> publish(const string& exchange, const string& routing_key, const req::declares<sgcl::family::bytes> auto& body,
                                          const properties& p = {}, const publish_options& o = {}) const {
            return publish(exchange, routing_key, span<const byte>(body.as_span()), p, o);   // lent: no slice, no copy but the frames'
        }

        // An expected of such an object, passed whole (publish(x, k,
        // io::read_file(p))), is taken as its value: read as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // publish(x, k, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        expected<void, io::error> publish(const string& exchange, const string& routing_key, const expected<B, E>& body, const properties& p = {},
                                          const publish_options& o = {}) const {
            return publish(exchange, routing_key, body.value(), p, o);
        }

        SGCL_API expected<void, io::error> publish(const string& exchange, const string& routing_key, span<const byte> body, const properties& p = {},
                                                   const publish_options& o = {}) const;

        SGCL_API expected<void, io::error> publish(const string& exchange, const string& routing_key, string_view body, const properties& p = {},
                                                   const publish_options& o = {}) const;

        expected<void, io::error> publish(const string& exchange, const string& routing_key, std::nullptr_t, const properties& p = {},
                                          const publish_options& o = {}) const = delete;

        async::task<expected<void, io::error>> async_publish(const string& exchange, const string& routing_key, const req::declares<sgcl::family::bytes> auto& body,
                                                             const properties& p = {}, const publish_options& o = {}) const {
            return _async_publish(exchange, routing_key, slice<const byte>(body), p, o);
        }

        // An expected of such an object, passed whole (async_publish(x, k,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // async_publish(x, k, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        async::task<expected<void, io::error>> async_publish(const string& exchange, const string& routing_key, const expected<B, E>& body,
                                                             const properties& p = {}, const publish_options& o = {}) const {
            return async_publish(exchange, routing_key, body.value(), p, o);
        }

        SGCL_API async::task<expected<void, io::error>> async_publish(const string& exchange, const string& routing_key, span<const byte> body,
                                                                      const properties& p = {}, const publish_options& o = {}) const;

        SGCL_API async::task<expected<void, io::error>> async_publish(const string& exchange, const string& routing_key, string_view body,
                                                                      const properties& p = {}, const publish_options& o = {}) const;

        async::task<expected<void, io::error>> async_publish(const string& exchange, const string& routing_key, std::nullptr_t, const properties& p = {},
                                                             const publish_options& o = {}) const = delete;

        // basic.consume: the queue's messages, as they come, to a consumer
        // `consume(...)` on this thread, `co_await async_consume(...)` in a task
        expected<consumer, io::error> consume(const string& queue, const consume_options& o = {}) const {
            return async_consume(queue, o).wait();
        }

        async::task<expected<consumer, io::error>> async_consume(string queue, consume_options o = {}) const {
            return _co_consume(_state(), std::move(queue), std::move(o));
        }

        // basic.get: the queue's next message, none when it is empty
        // `get(...)` on this thread, `co_await async_get(...)` in a task
        expected<optional<delivery>, io::error> get(const string& queue, bool no_ack = false) const {
            return async_get(queue, no_ack).wait();
        }

        SGCL_API async::task<expected<optional<delivery>, io::error>> async_get(string queue, bool no_ack = false) const;

        // basic.ack: the delivery (and every one before it, multiple) done
        // `ack(...)` on this thread, `co_await async_ack(...)` in a task
        expected<void, io::error> ack(uint64_t delivery_tag, bool multiple = false) const {
            return async_ack(delivery_tag, multiple).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_ack(uint64_t delivery_tag, bool multiple = false) const;

        // basic.nack (RabbitMQ): the delivery refused, back to the queue
        // or dropped (dead-lettered where the queue says)
        // `nack(...)` on this thread, `co_await async_nack(...)` in a task
        expected<void, io::error> nack(uint64_t delivery_tag, bool multiple = false, bool requeue = true) const {
            return async_nack(delivery_tag, multiple, requeue).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_nack(uint64_t delivery_tag, bool multiple = false, bool requeue = true) const;

        // basic.reject: one delivery refused
        // `reject(...)` on this thread, `co_await async_reject(...)` in a task
        expected<void, io::error> reject(uint64_t delivery_tag, bool requeue = true) const {
            return async_reject(delivery_tag, requeue).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_reject(uint64_t delivery_tag, bool requeue = true) const;

        // The next publication the broker gave back (basic.return)
        // `receive_returned()` on this thread, `co_await async_receive_returned()` in a task
        expected<returned, io::error> receive_returned() const {
            return async_receive_returned().wait();
        }

        async::task<expected<returned, io::error>> async_receive_returned() const {
            return _co_returned(_state());
        }

        SGCL_API optional<returned> try_receive_returned() const;

        // channel.close: the channel ended, its unacked deliveries back to
        // their queues
        // `close()` on this thread, `co_await async_close()` in a task
        expected<void, io::error> close() const {
            return async_close().wait();
        }

        async::task<expected<void, io::error>> async_close() const {
            return _co_close(_state());
        }

        // The channel's number on its connection
        SGCL_API uint16_t id() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const channel& a, const channel& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend class client;
        friend class consumer;

        explicit channel(tracked_ptr<detail::AmqpChannelState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        const tracked_ptr<detail::AmqpChannelState>& _state() const {
            return io::detail::held(_s, "net::amqp::channel");
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT channel(sgcl::detail::FromWord, const tracked_ptr<detail::AmqpChannelState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::AmqpChannelState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::AmqpChannelState>& _handle_word() const noexcept {
            return _s;
        }

        // A name, a routing key, a table's field name or a property past
        // the 255 bytes of a shortstr: refused before anything is sent
        static io::error _too_long(const char* op) {
            return detail::amqp_error(errc::syntax_error, op, string("a name, a key or a property past 255 bytes"));
        }

        // A frame past the negotiated frame_max (an arguments or a headers
        // table too large): refused here, as the broker would end the whole
        // connection for it (501 frame_error)
        static io::error _too_big(const char* op) {
            return detail::amqp_error(errc::frame_error, op, string("a frame past frame_max (an arguments or headers table too large)"));
        }

        // Why a method's frame [at, out's end) is not to be sent: a
        // shortstr cut, or the frame past frame_max; none when it may go
        SGCL_API static optional<io::error> _refusal(const detail::AmqpChannelState& ch, const detail::AmqpWriter& w, const std::string& out, size_t at, const char* op);

        template<class T>
        static async::task<expected<T, io::error>> _refused(io::error e) noexcept {
            co_return unexpected(std::move(e));
        }

        SGCL_API static io::error _ended(detail::AmqpChannelState& ch);

        // A synchronous method: written, its reply waited for
        SGCL_API static async::task<expected<tracked_ptr<detail::AmqpRpc>, io::error>> _rpc(tracked_ptr<detail::AmqpChannelState> ch, std::string out, uint32_t want,
                                                                                   uint32_t also = 0,
                                                                                   tracked_ptr<detail::AmqpConsumerState> consumer = {}) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_void(tracked_ptr<detail::AmqpChannelState> ch, std::string out, uint32_t want, const char*) noexcept;

        SGCL_API static async::task<expected<uint32_t, io::error>> _co_count(tracked_ptr<detail::AmqpChannelState> ch, std::string out, uint32_t want, const char*) noexcept;

        SGCL_API static async::task<expected<queue_info, io::error>> _co_declare_queue(tracked_ptr<detail::AmqpChannelState> ch, std::string out) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_confirm(tracked_ptr<detail::AmqpChannelState> ch) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_send(tracked_ptr<detail::AmqpChannelState> ch, std::string out) noexcept;

        // basic.publish's frames of the body, after the checks (max_body, a
        // shortstr, frame_max), appended to `out`; the refusal otherwise
        SGCL_API static optional<io::error> _publish_frame(const detail::AmqpChannelState& ch, const string& exchange, const string& routing_key, span<const byte> body,
                                                           const properties& p, const publish_options& o, std::string& out);

        // A publication: its frames made of the arguments, or `frames` when
        // a synchronous publication made them already of the caller's bytes
        SGCL_API static async::task<expected<void, io::error>> _co_publish(tracked_ptr<detail::AmqpChannelState> ch, string exchange, string routing_key,
                                                                           slice<const byte> body, properties p, publish_options o, std::string frames = {}) noexcept;

        // A synchronous publication: the caller's bytes, which its frame
        // holds until the call returns, lent to the frames made at the call,
        // no copy of the body but theirs (DESIGN 1037 Q2: measured, the cheaper form)
        SGCL_API expected<void, io::error> _publish_lent(const string& exchange, const string& routing_key, span<const byte> body, const properties& p,
                                                         const publish_options& o) const;

        // The entry of the asynchronous family form (DESIGN 1037): the body
        // as the slice the form made, its bytes and their owner. The
        // synchronous publish reads the member's as_span() through the span
        // form instead (DESIGN 1022)
        SGCL_API async::task<expected<void, io::error>> _async_publish(const string& exchange, const string& routing_key, const slice<const byte>& body,
                                                                       const properties& p, const publish_options& o) const;

        SGCL_API static async::task<expected<consumer, io::error>> _co_consume(tracked_ptr<detail::AmqpChannelState> ch, string queue, consume_options o) noexcept;

        SGCL_API static async::task<expected<optional<delivery>, io::error>> _co_get(tracked_ptr<detail::AmqpChannelState> ch, std::string out) noexcept;

        SGCL_API static async::task<expected<returned, io::error>> _co_returned(tracked_ptr<detail::AmqpChannelState> ch) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_close(tracked_ptr<detail::AmqpChannelState> ch) noexcept;

        tracked_ptr<detail::AmqpChannelState> _s;
    };



    // A connection to an AMQP 0-9-1 broker (RabbitMQ, LavinMQ, Qpid):
    // connect makes it, open_channel opens its channels. A handle of one
    // word: a copy is the same connection.
    //
    //     auto c = net::amqp::client::connect("amqp://guest:guest@localhost/").value();
    //     auto ch = c.open_channel().value();
    //     ch.declare_queue("tasks");
    //     ch.publish("", "tasks", "hello");
    class client {
    public:
        struct options {
            net::tls::config tls;                               // amqps://; the server's name the URL's host when none is set
            duration heartbeat = std::chrono::seconds(60);      // asked for; the lower of both sides'; zero: none
            uint32_t frame_max = 131072;                        // the largest frame asked for; the lower of both sides'
            uint16_t channel_max = 2047;                        // channels at most; the lower of both sides'
            duration timeout = std::chrono::seconds(30);        // the dial, TLS and the handshake, then each method's wait; zero: none
            string name;                                        // the connection's name the broker shows
            size_t queue = 1000;                                // deliveries kept per consumer until received; past it the reader waits
            async::stop_token stop;                             // the connect cancelled
            string user;                                        // the login's user; empty: the URL's, else guest
            crypto::secret_text password;                       // the login's password; empty: the URL's, else guest's (no user given either); zeroed once the login is written
            size_t max_body = 128 * 1024 * 1024;                // the largest delivery body taken (RabbitMQ's own limit); past it the connection ends with content_too_large; 0: no limit but 4 GB
        };

        // No connection: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        client() noexcept = default;

        // A connection to the broker of the URL: amqp://user:password@host[:5672]/vhost
        // or amqps://...:5671; the options' user and password when they have
        // them, else the URL's, guest:guest when neither has a user; the vhost
        // "/" when the URL has none
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& url) {
            return async_connect(url, options()).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string url) noexcept {
            return _co_connect(std::move(url), net::connection(), options());
        }

        static expected<client, io::error> connect(const string& url, const options& o) {
            return async_connect(url, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept {
            return _co_connect(std::move(url), net::connection(), std::move(o));
        }

        // The same over a connection there is: the URL then gives only the
        // credentials (beside the options') and the vhost
        static expected<client, io::error> connect(const net::connection& transport, const string& url, const options& o) {
            return async_connect(transport, url, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(net::connection transport, string url, options o) {
            return _co_connect(std::move(url), io::detail::checked(transport), std::move(o));   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        }

        // channel.open: a channel of its own number
        // `open_channel()` on this thread, `co_await async_open_channel()` in a task
        [[nodiscard]] expected<amqp::channel, io::error> open_channel() const {
            return async_open_channel().wait();
        }

        async::task<expected<amqp::channel, io::error>> async_open_channel() const {
            return _co_open_channel(_state());
        }

        // Whether the broker said it stops reading publications
        // (connection.blocked, RabbitMQ's alarm of memory or disk)
        SGCL_API bool blocked() const;

        // connection.close: every channel ended, the connection closed
        // `close()` on this thread, `co_await async_close()` in a task
        expected<void, io::error> close() const {
            return async_close().wait();
        }

        async::task<expected<void, io::error>> async_close() const {
            return _co_close(_state());
        }

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        explicit client(tracked_ptr<detail::AmqpConnState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        const tracked_ptr<detail::AmqpConnState>& _state() const {
            return io::detail::held(_s, "net::amqp::client");
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::AmqpConnState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::AmqpConnState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::AmqpConnState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<void> _link_stop(async::stop_token from, async::stop_source to) noexcept;

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string url, net::connection transport, options o) noexcept;

        SGCL_API static async::task<expected<amqp::channel, io::error>> _co_open_channel(tracked_ptr<detail::AmqpConnState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_close(tracked_ptr<detail::AmqpConnState> s) noexcept;

        tracked_ptr<detail::AmqpConnState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::amqp::consumer) == 16);
    static_assert(alignof(sgcl::net::amqp::consumer) == 8);
    static_assert(sizeof(sgcl::net::amqp::channel) == 8);
    static_assert(alignof(sgcl::net::amqp::channel) == 8);
    static_assert(sizeof(sgcl::net::amqp::client) == 8);
    static_assert(alignof(sgcl::net::amqp::client) == 8);
    static_assert(sizeof(sgcl::net::amqp::client::options) == 704);
    static_assert(alignof(sgcl::net::amqp::client::options) == 8);
}
#endif
// ABI layout end
