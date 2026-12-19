//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::http: the two ways a Wire reads a head (wire.h: read_head). Over a
// socket it tries the connection and waits for its readiness in its own
// frame (ConnImpl::try_read, raw_readable); over the ends in memory, which
// cannot be tried, it reads the waiting way (fill). The same requests,
// pipelined, cut into pieces of 1 to 7 bytes (a piece a write, the socket
// without Nagle and a pause between writes, so that the reads get them as
// pieces), read and parsed on both ways: the method, the target, the fields
// and the body the same, request by request.
#include <tests/types.h>
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/http/detail/wire_state.h>

#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace hd = sgcl::net::http::detail;

    const std::string Requests =
        "GET /a?x=1 HTTP/1.1\r\nHost: h\r\nAccept: */*\r\n\r\n"
        "POST /b HTTP/1.1\r\nHost: h\r\nContent-Length: 11\r\n\r\nhello world"
        "\r\n\r\nPUT /c HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\nX-T: 1\r\n\r\n"
        "GET /d HTTP/1.1\r\nHost: h\r\nX-Long: " + std::string(12000, 'x') + "\r\n\r\n"
        "DELETE /e/f HTTP/1.0\r\nHost: h\r\nConnection: close\r\n\r\n";

    // The requests a Wire reads, each summed up in one line of text
    async::task<std::string> read_all(tracked_ptr<hd::Wire> wire) {
        std::string out;
        for (;;) {
            auto head = co_await wire->read_head(64 * 1024);
            if (!head) {
                out += "error " + std::string(head.error().message().c_str()) + "\n";
                co_return out;
            }
            if (!*head) {
                co_return out;
            }
            hd::RequestLine line;
            net::http::headers fields;
            hd::BodyFraming framing;
            string text = **head;
            int refused = hd::check_request_head(text, line, fields, framing);
            out += "refused " + std::to_string(refused) + " ";
            out += std::string(text.as_string_view().substr(line.method_at, line.method_size)) + " ";
            out += std::string(text.as_string_view().substr(line.target_at, line.target_size)) + " 1." + std::to_string(line.minor) + " |";
            for (auto f : fields) {
                out += std::string(f.first.as_string_view()) + "=" + std::to_string(f.second.size()) + ";";
            }
            if (framing.kind != hd::Framing::none) {
                tracked_ptr body = make_tracked<hd::Body>(wire, framing, 0, false);
                auto all = co_await body->read_everything();
                if (!all) {
                    out += " body error";
                    co_return out;
                }
                out += " body " + std::string(reinterpret_cast<const char*>(all->data()), all->size());
            }
            out += "\n";
        }
    }

    // The requests cut into pieces of 1 to 7 bytes, the cuts the same for
    // both ways (one seed)
    std::vector<std::string> pieces() {
        std::mt19937 rng(20260927);
        std::vector<std::string> out;
        for (size_t at = 0; at < Requests.size();) {
            size_t n = std::min<size_t>(1 + rng() % 7, Requests.size() - at);
            out.push_back(Requests.substr(at, n));
            at += n;
        }
        return out;
    }

    void send_pieces(const net::connection& c, bool pause) {
        for (auto& p : pieces()) {
            ASSERT_TRUE(c.write(string(std::string_view(p))));
            if (pause) {
                std::this_thread::sleep_for(20us);
            }
        }
        (void)c.close();
    }
}

TEST(HttpWirePaths_Tests, ASocketAndTheEndsInMemoryReadTheSameRequests) {
    std::string by_socket, in_memory;
    {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l);
        auto accepting = async::spawn(l->async_accept());
        auto client = net::tcp::connect(l->local_endpoint());
        ASSERT_TRUE(client);
        ASSERT_TRUE(client->set_no_delay(true));
        auto server = accepting.wait();
        ASSERT_TRUE(server);
        tracked_ptr wire = make_tracked<hd::Wire>(*server);
        auto reading = async::spawn(read_all(wire));
        std::thread writer([&] { send_pieces(*client, true); });
        by_socket = reading.wait();
        writer.join();
        (void)server->close();
        (void)l->close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        tracked_ptr wire = make_tracked<hd::Wire>(b);
        auto reading = async::spawn(read_all(wire));
        std::thread writer([&] { send_pieces(a, false); });
        in_memory = reading.wait();
        writer.join();
        (void)b.close();
    }
    EXPECT_EQ(std::count(by_socket.begin(), by_socket.end(), '\n'), 5);
    EXPECT_EQ(by_socket, in_memory);
    EXPECT_NE(by_socket.find("POST /b 1.1 |Host=1;Content-Length=2; body hello world"), std::string::npos) << by_socket;
    EXPECT_NE(by_socket.find("body hello world\n"), std::string::npos);
}

// --- the input's room (DESIGN 561 (2), memory survey A4) ---------------------------------------
// A head past io's block (8 KiB) grows the input by doubling, never past the
// head's limit; trim() (where a server's connection waits for its next
// request, and where a client's goes back to the pool) gives the room back
// to 8 KiB when what is buffered fits it, the buffered bytes kept.

namespace {
    // A head of exactly `bytes` bytes (>= 64)
    std::string wire_head(size_t bytes) {
        std::string h = "GET / HTTP/1.1\r\nHost: h\r\nX-Fill: ";
        h += std::string(bytes - h.size() - 4, 'f');
        return h + "\r\n\r\n";
    }

    // The head read through the ends in memory, its bytes written from a thread
    expected<optional<string>, io::error> wire_read(const tracked_ptr<hd::Wire>& wire, const net::connection& peer, const std::string& bytes, size_t max) {
        std::thread writer([&] { (void)peer.write(string(std::string_view(bytes))); });
        auto r = async::spawn(wire->read_head(max)).wait();
        writer.join();
        return r;
    }
}

TEST(HttpWirePaths_Tests, AHeadPastTheBlockGrowsTheInputByDoubling) {
    auto [a, b] = net::connection::in_memory();
    tracked_ptr wire = make_tracked<hd::Wire>(b);
    EXPECT_EQ(wire->capacity(), config::io_buffer_size);
    auto r = wire_read(wire, a, wire_head(9000), 32 * 1024);
    ASSERT_TRUE(r && *r);
    EXPECT_EQ((*r)->size(), 9000u);
    EXPECT_EQ(wire->capacity(), 2 * config::io_buffer_size) << "8 KiB doubled once for 9000 bytes (the old growth: four times, 32 KiB)";
    (void)a.close();
    (void)b.close();
}

TEST(HttpWirePaths_Tests, TheInputsGrowthStopsAtTheHeadsLimit) {
    auto [a, b] = net::connection::in_memory();
    tracked_ptr wire = make_tracked<hd::Wire>(b);
    const size_t max = 20000;   // 8 KiB -> 16 KiB -> 20000, not 32 KiB
    auto r = wire_read(wire, a, wire_head(19000), max);
    ASSERT_TRUE(r && *r);
    EXPECT_EQ(wire->capacity(), max);
    (void)a.close();
    (void)b.close();
}

TEST(HttpWirePaths_Tests, TrimGivesTheRoomOfALargeHeadBack) {
    auto [a, b] = net::connection::in_memory();
    tracked_ptr wire = make_tracked<hd::Wire>(b);
    auto r = wire_read(wire, a, wire_head(9000), 32 * 1024);
    ASSERT_TRUE(r && *r);
    ASSERT_GT(wire->capacity(), config::io_buffer_size);
    ASSERT_EQ(wire->buffered(), 0u);
    wire->trim();
    EXPECT_EQ(wire->capacity(), config::io_buffer_size);
    // the next request read as before
    auto again = wire_read(wire, a, wire_head(100), 32 * 1024);
    ASSERT_TRUE(again && *again);
    EXPECT_EQ((*again)->size(), 100u);
    (void)a.close();
    (void)b.close();
}

TEST(HttpWirePaths_Tests, TrimKeepsWhatIsBuffered) {
    tracked_ptr wire = make_tracked<hd::Wire>(net::connection());
    const std::string first = wire_head(6000);
    const std::string rest = "GET /next HTTP/1.1\r\nHost: h\r\n\r\n" + std::string(4000, 'b');
    wire->preload(first + rest);   // grows the input to exactly what came
    const size_t grown = wire->capacity();
    ASSERT_GT(grown, config::io_buffer_size);
    wire->trim();   // 10 KB buffered: more than the block, nothing given back
    EXPECT_EQ(wire->capacity(), grown);
    EXPECT_EQ(wire->view(), first + rest);
    auto r = async::spawn(wire->read_head(32 * 1024)).wait();
    ASSERT_TRUE(r && *r);
    EXPECT_EQ((*r)->as_string_view(), first);
    wire->trim();   // the rest fits the block: the room back to 8 KiB, the rest kept
    EXPECT_EQ(wire->capacity(), config::io_buffer_size);
    EXPECT_EQ(wire->view(), rest);
}

TEST(HttpWirePaths_Tests, TrimOfAnUngrownInputChangesNothing) {
    tracked_ptr wire = make_tracked<hd::Wire>(net::connection());
    wire->trim();
    EXPECT_EQ(wire->capacity(), config::io_buffer_size);
    wire->preload("GET / HTTP/1.1\r\n");
    wire->trim();
    EXPECT_EQ(wire->capacity(), config::io_buffer_size);
    EXPECT_EQ(wire->view(), "GET / HTTP/1.1\r\n");
    wire->out.assign(size_t(100) << 10, 'o');
    wire->out.clear();
    wire->trim();   // out past 64 KiB: given back as trim_out does
    EXPECT_LE(wire->out.capacity(), size_t(64) << 10);
}
