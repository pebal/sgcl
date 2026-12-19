//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>

// What the client and the broker of MQTT share
namespace sgcl::inline v1::net::mqtt {
    // The protocol's version: 3.1.1 (OASIS 2014, its level 4) or 5.0
    enum class version : uint8_t { v3_1_1 = 4, v5 = 5 };

    // The quality of service of a delivery (MQTT 5 §4.3)
    enum class qos : uint8_t {
        at_most_once = 0,    // fire and forget
        at_least_once = 1,   // acknowledged, may come twice
        exactly_once = 2     // a handshake of four packets, once
    };

    // Whether a subscription gets the retained messages of its filter at
    // once (MQTT 5 §3.8.3.1): always, only when the subscription is new,
    // never
    enum class retain_handling : uint8_t { send = 0, send_if_new = 1, never = 2 };

    // An application message, both ways: its topic, payload, quality of
    // service and retain flag, and MQTT 5's properties (left empty, and
    // not sent, under 3.1.1)
    struct message {
        string topic;
        slice<const byte> payload;                    // bytes, with the object that keeps them (a string of their own as received)
        mqtt::qos qos = mqtt::qos::at_most_once;
        bool retain = false;
        duration expiry = {};                         // Message Expiry Interval, whole seconds; zero: none
        bool utf8 = false;                            // Payload Format Indicator: the payload is UTF-8 text
        string content_type;
        string response_topic;
        slice<const byte> correlation_data;           // bytes, as the payload; a reply echoing it shares it
        vector<pair<string, string>> user_properties;
        vector<uint32_t> subscription_ids;            // what a message received matched (MQTT 5 §3.3.2.3.8)

        message() = default;

        // The payload of an object that gives its bytes (family::bytes: a
        // string, a string_slice, a vector<byte>, a slice<const byte>, a
        // class of the program): kept with its owner, no copy, where the
        // object has an as_slice() of its own; copied once where it has
        // none (an array<byte, N>). A piece keeps its whole owner alive as
        // long as the message lives; a vector<byte> is shared, not a
        // snapshot. (The constraint starts with the cheap test of a
        // `families` line, as string's and slice's constructors do:
        // expected<message, E> probes this constructor with itself, and
        // req::declares alone derives a class from the probed type in the
        // middle of its own constraint check, a cycle; core/family.h)
        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        message(const string& topic, const B& payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) noexcept(noexcept(slice<const byte>(payload)))
        : topic(topic), payload(slice<const byte>(payload)), qos(q), retain(retain) {
        }

        // An expected of such an object, passed whole (message(t,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // message(t, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        message(const string& topic, const expected<B, E>& payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false)
        : message(topic, payload.value(), q, retain) {
        }

        // Bytes from anywhere else (a std::vector, a std::array, a buffer
        // on the stack): copied once, into a byte buffer of its size class
        // (up to about 1.55 times the bytes below 32 752 bytes, twice from there to
        // 128 KiB, the bytes and a 64 KiB granule above)
        SGCL_API message(const string& topic, span<const byte> payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) noexcept;

        // Text from anywhere else (a literal, a std::string, a view): its
        // bytes copied once, into a byte buffer as a span's
        SGCL_API message(const string& topic, string_view payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) noexcept;

        message(const string& topic, std::nullptr_t, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) = delete;   // no payload: not a null C string

        // The payload as text: the string itself when the payload is the
        // whole of one (a message received, a string published), a copy
        // otherwise
        SGCL_API string text() const;

        friend bool operator==(const message&, const message&) noexcept = default;
    };

    // A subscription: a filter ("sensors/+/temp", "jobs/#", "$share/workers/jobs/#")
    // and how its messages are delivered
    struct subscription {
        string filter;
        mqtt::qos qos = mqtt::qos::at_most_once;        // the most the subscriber takes
        bool no_local = false;                          // not its own publications (MQTT 5)
        bool retain_as_published = false;               // the retain flag kept as published (MQTT 5)
        mqtt::retain_handling retain_handling = mqtt::retain_handling::send;
        uint32_t identifier = 0;                        // the Subscription Identifier its messages carry (MQTT 5); 0: none

        friend bool operator==(const subscription&, const subscription&) noexcept = default;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::mqtt::message) == 144);
    static_assert(alignof(sgcl::net::mqtt::message) == 8);
    static_assert(sizeof(sgcl::net::mqtt::subscription) == 16);
    static_assert(alignof(sgcl::net::mqtt::subscription) == 8);
}
#endif
// ABI layout end
