//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the LDAP part of B17. The
// client's read buffer (LdapClientState::buf, one per connection) is erased
// from the front after each message and never shrunk, so it keeps the
// largest message's capacity (up to the 64 MiB a message may have) for the
// connection's life. Two operations are run by hand (detail::ldap_exchange,
// the client's own path) over a transport fed from strings in pieces (a
// read never crosses a piece's end): a search answered by an entry of 8 MiB,
// then a small one; the buffer's capacity is read on the test thread after
// both. Fixed by close-net (the buffer given back when read out).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/ldap.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/ldap/client_state.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    using encoding::asn1;
    namespace ld = sgcl::net::ldap::detail;

    // A transport whose reads are the pieces given, in order (a read never
    // crosses a piece's end), then the end; writes taken and dropped
    class LdapSurveyFeed final : public net::detail::ConnImpl {
    public:
        using families = sgcl::families<io::family::closer>;

    public:
        explicit LdapSurveyFeed(std::vector<std::string> pieces)
        : _pieces(std::move(pieces)) {
        }

        expected<size_t, io::error> raw_read(span<byte> buffer) override {
            return _read(buffer);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> buffer) noexcept override {
            co_return _read(buffer);
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            return data.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            co_return data.size();
        }

        expected<void, io::error> close() noexcept override {
            _closed.store(true);
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed.load();
        }

        expected<void, io::error> close_write() override {
            return {};
        }

        void set_deadline(int, time_point) noexcept override {
        }

        time_point deadline(int) const noexcept override {
            return time_point();
        }

        net::endpoint remote_endpoint() const noexcept override {
            return net::endpoint();
        }

        sgcl::string describe() const noexcept override {
            return sgcl::string("feed");
        }

    private:
        size_t _read(span<byte> buffer) {
            if (_piece >= _pieces.size()) {
                return 0;
            }
            const std::string& p = _pieces[_piece];
            const size_t n = std::min(buffer.size(), p.size() - _at);
            std::copy(p.data() + _at, p.data() + _at + n, reinterpret_cast<char*>(buffer.data()));
            _at += n;
            if (_at == p.size()) {
                ++_piece;
                _at = 0;
            }
            return n;
        }

        std::vector<std::string> _pieces;
        size_t _piece = 0;
        size_t _at = 0;
        std::atomic<bool> _closed{false};
    };

    std::string ldap_survey_bytes(int32_t id, const asn1& op) {
        auto v = ld::ldap_message(id, op);
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    // searchResultDone / any result of code 0 (RFC 4511 §4.1.9)
    asn1 ldap_survey_done(uint32_t tag) {
        return ld::ldap_app(tag, vector<asn1>{asn1::enumerated(0), ld::ldap_str(""), ld::ldap_str("")});
    }

    // A compare request: what the client sends does not matter to the feed
    asn1 ldap_survey_request() {
        return ld::ldap_app(ld::op::compare_request, vector<asn1>{ld::ldap_str("cn=survey"), asn1::sequence({ld::ldap_str("cn"), ld::ldap_str("survey")})});
    }

    // A search's request (an entry may answer it; an operation answered by
    // one message, the compare above, ends the session at one: DESIGN 1017);
    // its fields matter not, the feed's answers are canned
    asn1 ldap_survey_search() {
        return ld::ldap_app(ld::op::search_request, vector<asn1>{ld::ldap_str("cn=survey")});
    }
}

// memory survey B17: measured 8.4 MB read buffer kept after one 8 MiB message on 675b0e0e2; fixed by close-net
// Operation 1 is answered by a searchResultEntry with one value of 8 MiB
// and its searchResultDone; operation 2 (read from the next piece, after
// the buffer was read out) by a result of 14 bytes. The buffer grew by
// 16 KiB appends (LdapBlock) to >= 8 MiB and keeps it. The fix swaps it for
// an empty one when it is read out and its capacity is past 1 MiB, so after
// operation 2 the connection holds at most 1 MiB. Counted: s->buf.capacity(),
// the connection's unmanaged buffer, read on the test thread (the
// operations ran on the scheduler's threads).
TEST(LdapMemorySurvey, B17_TheReadBufferKeepsTheLargestMessage) {
    constexpr size_t N = size_t(8) << 20;
    const std::string value(N, 'v');
    const asn1 entry = ld::ldap_app(ld::op::search_entry,
                                    vector<asn1>{ld::ldap_str("cn=big"), asn1::sequence({asn1::sequence({ld::ldap_str("data"), ld::ldap_cons(asn1::tag_class::universal, 17, vector<asn1>{ld::ldap_str(value)})})})});
    const std::string first = ldap_survey_bytes(1, entry) + ldap_survey_bytes(1, ldap_survey_done(ld::op::search_done));
    const std::string second = ldap_survey_bytes(2, ldap_survey_done(ld::op::compare_response));
    tracked_ptr f = make_tracked<LdapSurveyFeed>(std::vector<std::string>{first, second});
    tracked_ptr s = make_tracked<ld::LdapClientState>();
    s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(f));
    s->server = sgcl::string("feed");
    auto r1 = ld::ldap_exchange(s, ldap_survey_search(), {}).wait();
    ASSERT_TRUE(r1) << std::string(r1.error().message().as_string_view());
    ASSERT_EQ((*r1)->messages.size(), 2u);   // the entry and the done
    const size_t after_big = s->buf.capacity();
    auto r2 = ld::ldap_exchange(s, ldap_survey_request(), {}).wait();
    ASSERT_TRUE(r2) << std::string(r2.error().message().as_string_view());
    const size_t retained = s->buf.capacity();
    std::printf("memory-survey B17 ldap: input=%zu message=%zu capacity_after_big=%zu retained=%zu bound=%d\n", first.size() + second.size(), first.size(), after_big, retained,
                1 << 20);
    (void)s->conn.close();
    EXPECT_LE(retained, size_t(1) << 20);
}
