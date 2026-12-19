//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/uuid.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/uuid.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <sgcl/txt/format.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/math/random.h>
#include <chrono>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding {
    namespace detail {
        uint64_t uuid_random() noexcept {
            struct Source {
                math::random stream;
                uint64_t generation = math::detail::fork_generation.load(std::memory_order_relaxed);
            };
            thread_local Source source;
            uint64_t now = math::detail::fork_generation.load(std::memory_order_relaxed);
            if (source.generation != now) {
                source.stream = math::random();
                source.generation = now;
            }
            return source.stream.next_uint64();
        }

        constinit std::atomic<uint64_t> uuid_v7_last{0};

#if SGCL_SIMULATION
        // A run's start and end (src/sim/world.cpp): v7's monotonic counter
        // from zero, so that a run's ids do not depend on the runs before it
        void uuid_sim_reset() noexcept {
            uuid_v7_last.store(0, std::memory_order_relaxed);
        }
#endif
    }

    uuid::uuid(string_view text)
    : uuid(parse(text).value()) {
    }

    expected<uuid, uuid::error> uuid::parse(string_view text) noexcept {
        uuid u;
        bool hex = false;
        size_t at = detail::uuid_parse(text, u._bytes, hex);
        if (at == 0) {
            return u;
        }
        if (hex) {
            return unexpected<error>(error(errc::invalid_character, at - 1, string("invalid character ") + detail::quoted_byte(uint8_t(text[at - 1])) + " in a UUID"));
        }
        if (at > text.size()) {
            return unexpected<error>(error(errc::syntax, text.size(), string("not a UUID: its length is ") + string(std::to_string(text.size()))));
        }
        return unexpected<error>(error(errc::syntax, at - 1, string("not a UUID: ") + detail::quoted_byte(uint8_t(text[at - 1])) + " out of place"));
    }

    expected<uuid, uuid::error> uuid::from_bytes(span<const byte> bytes) noexcept {
        if (bytes.size() != 16) {
            return unexpected<error>(error(errc::syntax, bytes.size() < 16 ? bytes.size() : 16, string("not a UUID: ") + string(std::to_string(bytes.size())) + " bytes, not 16"));
        }
        uuid u;
        std::memcpy(u._bytes, bytes.data(), 16);
        return u;
    }

    uuid uuid::v4() noexcept {
        uuid u;
        uint64_t a = detail::uuid_random(), b = detail::uuid_random();
        u._put(a, b);
        u._bytes[6] = uint8_t((u._bytes[6] & 0x0F) | 0x40);
        u._bytes[8] = uint8_t((u._bytes[8] & 0x3F) | 0x80);
        return u;
    }

    uuid uuid::v7() noexcept {
#if SGCL_SIMULATION
        auto ms = uint64_t(sim::detail::wall_now_ns() / 1000000);   // the run's wall clock (tools/lint_sim.py)
#else
        auto ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
#endif
        uint64_t r = detail::uuid_random();
        uint64_t now = (ms & 0xFFFFFFFFFFFFull) << 12 | (r & 0x7FF);
        uint64_t prev = detail::uuid_v7_last.load(std::memory_order_relaxed);
        uint64_t next;
        do {
            next = (now >> 12) > (prev >> 12) ? now : prev + 1;
        } while (!detail::uuid_v7_last.compare_exchange_weak(prev, next, std::memory_order_relaxed));
        uuid u;
        uint64_t high = (next >> 12) << 16 | 0x7000 | (next & 0xFFF);
        u._put(high, detail::uuid_random());
        u._bytes[8] = uint8_t((u._bytes[8] & 0x3F) | 0x80);
        return u;
    }

    auto uuid::timestamp() const noexcept -> optional<time::datetime> {
        if (variant() != variant_kind::rfc9562) {
            return nullopt;
        }
        uint64_t t;
        switch (version()) {
            case 1:
                t = uint64_t(_word(0, 4)) | uint64_t(_word(4, 2)) << 32 | uint64_t(_word(6, 2) & 0x0FFF) << 48;
                break;
            case 6:
                t = uint64_t(_word(0, 4)) << 28 | uint64_t(_word(4, 2)) << 12 | (_word(6, 2) & 0x0FFF);
                break;
            case 7:
                return time::datetime::from_unix_milli(int64_t(uint64_t(_word(0, 4)) << 16 | _word(4, 2)), time::zone::utc());
            default:
                return nullopt;
        }
        // 100 ns intervals since 1582-10-15T00:00:00Z: the days to 1970
        // are 141427
        int64_t ticks = int64_t(t) - int64_t(141427) * 86400 * 10000000;
        int64_t seconds = ticks >= 0 ? ticks / 10000000 : -((-ticks + 9999999) / 10000000);
        int64_t rest = ticks - seconds * 10000000;
        if (seconds > -9223372036 && seconds < 9223372036) {
            return time::datetime::from_unix_nano(seconds * 1000000000 + rest * 100, time::zone::utc());
        }
        return time::datetime::from_unix(seconds, time::zone::utc());
    }
}

namespace sgcl::inline v1::encoding {
    uuid::uuid(const array<uint8_t, 16>& bytes) noexcept {
        for (size_t i = 0; i < 16; ++i) {
            _bytes[i] = bytes[i];
        }
    }

    auto uuid::to_string() const noexcept -> string {
        return detail::StringAccess::filled<string>(36, [&](char* out) {
            _write(out);
        });
    }

    void format_value(txt::format_sink& out, const uuid& id, const txt::format_spec& spec) noexcept {
        char text[36];
        id._write(text);
        txt::write_padded(out, std::string_view(text, 36), spec);
    }
}
