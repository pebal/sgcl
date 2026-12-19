//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstdint>

// The values of AMQP 0-9-1: a field table's values, a message's
// properties, what a consumer receives, what the declarations take
namespace sgcl::inline v1::net::amqp {
    class field;

    // A field table (0-9-1 §4.2.5.5): names and values in their order, the
    // arguments of a declaration and the headers of a message
    using table = vector<pair<string, field>>;

    namespace detail {
        struct AmqpNest;
        struct AmqpCompare;
        class AmqpWriter;
    }

    // A value of a field table, of one of the types RabbitMQ writes and
    // reads: none (void), a boolean, the integers, the two floats, a
    // decimal, a string, bytes, a timestamp, an array, a table. A plain
    // value; made by its constructors (the common types) and by the named
    // ones (the exact type on the wire), read by as_*.
    class field {
    public:
        enum class kind : uint8_t { none, boolean, int8, uint8, int16, uint16, int32, uint32, int64, float32, float64, decimal, string, bytes, timestamp, array, table };

        SGCL_API field() noexcept;

        SGCL_API field(bool v) noexcept;

        SGCL_API field(int32_t v) noexcept;

        SGCL_API field(int64_t v) noexcept;

        SGCL_API field(double v) noexcept;

        SGCL_API field(const char* v);

        SGCL_API field(const string& v) noexcept;

        SGCL_API field(const vector<field>& items);
        SGCL_API field(const table& t);

        static field int8(int8_t v) noexcept {
            return field(kind::int8, v);
        }

        static field uint8(uint8_t v) noexcept {
            return field(kind::uint8, v);
        }

        static field int16(int16_t v) noexcept {
            return field(kind::int16, v);
        }

        static field uint16(uint16_t v) noexcept {
            return field(kind::uint16, v);
        }

        static field uint32(uint32_t v) noexcept {
            return field(kind::uint32, v);
        }

        SGCL_API static field float32(float v) noexcept;

        // value / 10^scale
        SGCL_API static field decimal(uint8_t scale, int32_t value) noexcept;

        // A timestamp ('T'), in whole seconds
        static field timestamp(const time::datetime& t) noexcept {
            return field(kind::timestamp, t.unix_seconds());
        }

        // Bytes ('x'), not text: of an object that gives them (family::bytes:
        // a string, a string_slice, a vector<byte>, a slice<const byte>, a
        // class of the program), the bytes as the field keeps them (a whole
        // string shared, anything else copied once); of a span or a text
        // without an owner (a literal, a std::string, a view), copied once
        static field bytes(const req::declares<sgcl::family::bytes> auto& v) noexcept(noexcept(slice<const byte>(v))) {
            return _bytes(slice<const byte>(v));
        }

        // An expected of such an object, passed whole
        // (bytes(io::read_file(p))), is taken as its value: taken as the
        // object is; without a value, bad_expected_access<E> with the error's
        // message, as bytes(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        static field bytes(const expected<B, E>& v) {
            return bytes(v.value());
        }

        SGCL_API static field bytes(span<const byte> v) noexcept;

        SGCL_API static field bytes(string_view v) noexcept;

        static field bytes(std::nullptr_t) = delete;   // no bytes: not a null C string

        kind type() const noexcept {
            return _kind;
        }

        SGCL_API optional<bool> as_bool() const noexcept;

        // Any of the integers
        SGCL_API optional<int64_t> as_int() const noexcept;

        // A float, a double, a decimal, an integer
        SGCL_API optional<double> as_double() const noexcept;

        // A string or bytes
        SGCL_API optional<string> as_string() const noexcept;

        // The bytes of a bytes field or of a string's, with the string that
        // keeps them (no copy); none for any other kind
        SGCL_API optional<slice<const byte>> as_bytes() const noexcept;

        // A timestamp, in UTC
        SGCL_API optional<time::datetime> as_timestamp() const noexcept;

        SGCL_API optional<vector<field>> as_array() const;
        SGCL_API optional<table> as_table() const;

        // A decimal's scale
        uint8_t scale() const noexcept {
            return _scale;
        }

        friend bool operator==(const field& a, const field& b) noexcept;

    private:
        friend class detail::AmqpWriter;
        friend struct detail::AmqpCompare;

        SGCL_API field(kind k, int64_t v) noexcept;

        // The bytes forms' one entry (DESIGN 1037): the slice the form made
        SGCL_API static field _bytes(const slice<const byte>& v) noexcept;

        kind _kind = kind::none;
        uint8_t _scale = 0;
        union {
            int64_t _i = 0;
            double _d;
        };
        string _s;
        tracked_ptr<detail::AmqpNest> _nest;   // an array's or a table's items
    };

    namespace detail {
        struct AmqpNest {
            vector<field> items;
            table entries;
        };
    }









    namespace detail {
        // The work of operator==: a frame for each pair of arrays or tables
        // open on the way down (a cursor, its next item), so that it holds as
        // many frames as the values are deep, not their width; the first 16
        // in the object. The values hold their items for the whole walk and
        // nothing changes them, so the frames are plain pointers
        struct AmqpCompare {
            struct Frame {
                const AmqpNest* a;
                const AmqpNest* b;
                size_t next;   // the item to compare next
                bool table;
            };

            sgcl::detail::SmallVector<Frame, 16> frames;

            // Two fields of one kind that hold no fields
            SGCL_API static bool scalar_equal(const field& x, const field& y) noexcept;

            // Whether a and b are equal, depth first, the items in order (a
            // table's name, then its value), as vector's and pair's == went
            SGCL_API bool equal(const field& a, const field& b);

        private:
            // A pair of fields: compared at once when they hold no fields, a
            // frame opened for an array's or a table's pair
            SGCL_API bool _child(const field& x, const field& y);
        };
    }

    // A loop over the arrays and tables open, not a call a level: a table
    // the program builds nests as deep as it likes (DESIGN 545). Two fields
    // that hold no fields are compared at once, without the frames
    SGCL_API bool operator==(const field& a, const field& b) noexcept;

    // The value of a name in a table; none when the table lacks it
    SGCL_API optional<field> find(const table& t, string_view name);

    // How a broker keeps a message: in memory or on disk too
    enum class delivery_mode : uint8_t { none = 0, transient = 1, persistent = 2 };

    // The properties of a message (0-9-1 §4.2.6, the basic class's): what
    // it carries beside its body; empty, zero and none are not sent
    struct properties {
        string content_type;                    // "application/json"
        string content_encoding;                // "gzip"
        table headers;                          // the application's own; the headers exchange matches them
        amqp::delivery_mode delivery_mode = amqp::delivery_mode::none;
        uint8_t priority = 0;                   // 0..9
        string correlation_id;                  // of a reply: the request's message_id
        string reply_to;                        // the queue a reply goes to
        string expiration;                      // milliseconds as text, RabbitMQ's per-message TTL
        string message_id;
        optional<time::datetime> timestamp;     // in whole seconds
        string type;
        string user_id;                         // checked against the connection's user by RabbitMQ
        string app_id;

        friend bool operator==(const properties&, const properties&) noexcept = default;
    };

    // A message as a consumer or get receives it
    struct delivery {
        slice<const byte> body;                 // the message's bytes, with the object that keeps them (a string of their own as received)
        amqp::properties properties;
        string consumer_tag;                    // empty for get
        uint64_t delivery_tag = 0;              // what ack, nack and reject take
        bool redelivered = false;               // delivered before and not acked
        string exchange;
        string routing_key;
        uint32_t message_count = 0;             // get: the messages left in the queue

        // The body as text: the string itself when the body is the whole of
        // one (a delivery received), a copy otherwise
        SGCL_API string text() const;
    };

    // A publication the broker gave back (basic.return): mandatory with no
    // queue to route it to
    struct returned {
        slice<const byte> body;                 // as delivery's
        amqp::properties properties;
        int reply_code = 0;                     // 312 no route
        string reply_text;
        string exchange;
        string routing_key;

        // The body as text, as delivery's text()
        SGCL_API string text() const;
    };

    // What declare_exchange takes
    struct exchange_options {
        string type = string("direct");         // "direct", "fanout", "topic", "headers", a plugin's
        bool passive = false;                   // only checked that it exists: not_found when it does not
        bool durable = false;                   // kept over a restart of the broker
        bool auto_delete = false;               // deleted when its last binding goes
        bool internal = false;                  // no publications of clients
        table arguments;                        // "alternate-exchange" and the like
    };

    // What declare_queue takes
    struct queue_options {
        bool passive = false;                   // only checked that it exists
        bool durable = false;                   // kept over a restart of the broker
        bool exclusive = false;                 // this connection's alone, deleted at its end
        bool auto_delete = false;               // deleted when its last consumer goes
        table arguments;                        // "x-message-ttl", "x-max-length", "x-queue-type"...
    };

    // What declare_queue gives: the name (the broker's for a queue declared
    // without one), the messages and the consumers it has
    struct queue_info {
        string name;
        uint32_t messages = 0;
        uint32_t consumers = 0;
    };

    // What consume takes
    struct consume_options {
        string tag;                             // empty: the broker names it
        bool no_ack = false;                    // acked by the broker as it sends
        bool exclusive = false;                 // the queue's only consumer
        table arguments;
    };

    // What publish takes beside the message
    struct publish_options {
        bool mandatory = false;                 // given back (receive_returned) when no queue takes it
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::amqp::field) == 32);
    static_assert(alignof(sgcl::net::amqp::field) == 8);
    static_assert(sizeof(sgcl::net::amqp::properties) == 128);
    static_assert(alignof(sgcl::net::amqp::properties) == 8);
    static_assert(sizeof(sgcl::net::amqp::delivery) == 200);
    static_assert(alignof(sgcl::net::amqp::delivery) == 8);
    static_assert(sizeof(sgcl::net::amqp::returned) == 184);
    static_assert(alignof(sgcl::net::amqp::returned) == 8);
    static_assert(sizeof(sgcl::net::amqp::exchange_options) == 40);
    static_assert(alignof(sgcl::net::amqp::exchange_options) == 8);
    static_assert(sizeof(sgcl::net::amqp::queue_options) == 32);
    static_assert(alignof(sgcl::net::amqp::queue_options) == 8);
    static_assert(sizeof(sgcl::net::amqp::queue_info) == 16);
    static_assert(alignof(sgcl::net::amqp::queue_info) == 8);
    static_assert(sizeof(sgcl::net::amqp::consume_options) == 40);
    static_assert(alignof(sgcl::net::amqp::consume_options) == 8);
    static_assert(sizeof(sgcl::net::amqp::publish_options) == 1);
    static_assert(alignof(sgcl::net::amqp::publish_options) == 1);
    static_assert(sizeof(sgcl::net::amqp::detail::AmqpNest) == 48);
    static_assert(alignof(sgcl::net::amqp::detail::AmqpNest) == 8);
    static_assert(offsetof(sgcl::net::amqp::detail::AmqpNest, items) == 0);
    static_assert(offsetof(sgcl::net::amqp::detail::AmqpNest, entries) == 24);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
