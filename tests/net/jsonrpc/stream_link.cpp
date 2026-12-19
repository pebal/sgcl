//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::jsonrpc's stream link (peer.h: rpc_frame, RpcStreamLink) at its
// boundaries (memory survey A11, DESIGN 561): the framing's limits hold
// however the bytes came (a line's LF past max_message, a head past 64 KiB,
// found in one piece too); the search for a message's end goes on where the
// last read left it (each byte searched once); a Content-Length body that
// has not come whole is read into its own string, the next message's bytes
// behind it kept; the end inside a body is the end; a large message is
// written as it is, behind its head. The expected bytes are the framings'
// own: LSP's "Content-Length: N\r\n\r\n" and a body of N bytes; a line and
// its LF.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <sgcl/async.h>
#include <sgcl/net/jsonrpc.h>

#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace sgcl;

namespace {
    namespace rpc = sgcl::net::jsonrpc;
    namespace rd = sgcl::net::jsonrpc::detail;

    struct Frame {
        int r = 0;
        size_t from = 0, length = 0, used = 0;
        const char* why = nullptr;
    };

    Frame frame(std::string_view b, rpc::framing f, size_t max, size_t& scanned, bool bodies = false) {
        Frame x;
        x.r = rd::rpc_frame(b, f, max, x.from, x.length, x.used, x.why, scanned, bodies);
        return x;
    }

    Frame frame(std::string_view b, rpc::framing f, size_t max) {
        size_t scanned = 0;
        return frame(b, f, max, scanned);
    }

    // The messages a stream link reads (to the end) from the bytes given,
    // written in pieces of the sizes the generator gives, from a thread
    std::vector<std::string> link_read(const std::string& bytes, rpc::framing f, size_t max, std::vector<size_t> sizes, bool* failed = nullptr) {
        auto ends = net::connection::in_memory();
        const net::connection peer = ends.first;
        const net::connection near = ends.second;
        tracked_ptr<rd::RpcStreamLink> link = make_tracked<rd::RpcStreamLink>(near, f, max);
        std::thread writer([&] {
            size_t at = 0;
            for (size_t i = 0; at < bytes.size(); ++i) {
                const size_t n = std::min(sizes[i % sizes.size()], bytes.size() - at);
                if (!peer.write(sgcl::string(std::string_view(bytes).substr(at, n)))) {
                    break;
                }
                at += n;
            }
            (void)peer.close();
        });
        std::vector<std::string> out;
        async::executor ex;
        for (;;) {
            auto r = ex.run(link->read());
            if (!r) {
                if (failed) {
                    *failed = true;
                }
                break;
            }
            if (!*r) {
                break;
            }
            out.emplace_back((*r)->as_string_view());
        }
        (void)near.close();
        writer.join();
        return out;
    }

    std::string lsp(const std::string& body) {
        return "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    }

    std::string text_of(size_t n, unsigned seed) {
        std::mt19937 rng(seed);
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char('a' + rng() % 26);
        }
        return s;
    }
}

// --- rpc_frame's limits ------------------------------------------------------------------------

TEST(JsonRpcStreamLink, ALineUpToMaxIsTakenPastItRefused) {
    const size_t max = 10;
    Frame at_max = frame("0123456789\n", rpc::framing::line, max);
    EXPECT_EQ(at_max.r, 1);
    EXPECT_EQ(at_max.length, 10u);
    Frame cr = frame("0123456789\r\n", rpc::framing::line, max);   // the LF at 11: past max, though the text is 10
    EXPECT_EQ(cr.r, -1);
    Frame past = frame("0123456789a\n", rpc::framing::line, max);   // found in one piece: refused all the same
    EXPECT_EQ(past.r, -1);
    ASSERT_NE(past.why, nullptr);
    EXPECT_STREQ(past.why, "a message past max_message");
    EXPECT_EQ(frame("0123456789", rpc::framing::line, max).r, 0);    // not whole yet
    EXPECT_EQ(frame("0123456789a", rpc::framing::line, max).r, -1);  // past max without its LF
    EXPECT_EQ(frame("", rpc::framing::line, max).r, 0);
}

TEST(JsonRpcStreamLink, AHeadUpTo64KiBIsTakenPastItRefused) {
    auto head_of = [](size_t total) {   // a head of `total` bytes with its empty line
        std::string h = "Content-Length: 2\r\nX-Fill: ";
        h += std::string(total - h.size() - 4, 'f');
        return h + "\r\n\r\n";
    };
    const std::string ok = head_of(64 * 1024) + "{}";
    Frame a = frame(ok, rpc::framing::content_length, 1 << 20);
    EXPECT_EQ(a.r, 1);
    EXPECT_EQ(a.from, size_t(64 * 1024));
    EXPECT_EQ(a.length, 2u);
    Frame b = frame(head_of(64 * 1024 + 1) + "{}", rpc::framing::content_length, 1 << 20);   // whole in one piece: refused
    EXPECT_EQ(b.r, -1);
    ASSERT_NE(b.why, nullptr);
    EXPECT_STREQ(b.why, "a head past its limit");
}

TEST(JsonRpcStreamLink, TheSearchGoesOnWhereTheLastLeftIt) {
    // the front was searched (scanned = 3): the LF there is not looked at again
    size_t scanned = 3;
    Frame a = frame("ab\ncd", rpc::framing::line, 100, scanned);
    EXPECT_EQ(a.r, 0);
    EXPECT_EQ(scanned, 5u) << "what the call searched";
    // the empty line's four bytes across the bytes searched and the new ones
    const std::string b = "Content-Length: 1\r\n\r\nx";
    size_t s2 = 19;   // "Content-Length: 1\r\n" searched before
    Frame h = frame(b, rpc::framing::content_length, 100, s2);
    EXPECT_EQ(h.r, 1);
    EXPECT_EQ(h.from, 21u);
    EXPECT_EQ(h.length, 1u);
    size_t s3 = 0;
    EXPECT_EQ(frame("Content-Length: 1\r\n", rpc::framing::content_length, 100, s3).r, 0);
    EXPECT_EQ(s3, 19u);
}

TEST(JsonRpcStreamLink, AHeadBeforeItsBodyIsToldWithBodies) {
    size_t scanned = 0;
    Frame a = frame("Content-Length: 10\r\n\r\nabc", rpc::framing::content_length, 100, scanned, true);
    EXPECT_EQ(a.r, 2);
    EXPECT_EQ(a.from, 22u);
    EXPECT_EQ(a.length, 10u);
    size_t s2 = 0;
    EXPECT_EQ(frame("Content-Length: 10\r\n\r\nabc", rpc::framing::content_length, 100, s2).r, 0) << "without bodies: not whole yet, as before";
    size_t s3 = 0;
    Frame whole = frame("Content-Length: 3\r\n\r\nabc", rpc::framing::content_length, 100, s3, true);
    EXPECT_EQ(whole.r, 1);
}

// A line of n bytes that comes in pieces of 16 KiB, framed after each
// piece as the link does (the search resumed): linear in n. Without the
// resumed search each piece searched the line from its start again,
// O(n^2 / 16 KiB) (part 1: 128 GiB of memchr for a line of 64 MiB). No
// counter of the bytes searched exists, so the time is measured (pitfall 3)
TEST(JsonRpcStreamLink, ALongLineIsSearchedOnce) {
    EXPECT_LINEAR([](size_t n) { return std::string(n, 'a') + "\n"; },
                  [](const std::string& line) {
                      std::string buf;
                      size_t scanned = 0;
                      for (size_t at = 0; at < line.size(); at += 16384) {
                          buf.append(line, at, 16384);
                          Frame f = frame(buf, rpc::framing::line, size_t(1) << 30, scanned);
                          if (f.r != 0) {
                              return f.length;
                          }
                      }
                      return size_t(0);
                  },
                  linearity::Options{.n = size_t(1) << 20});
}

// --- the link ----------------------------------------------------------------------------------

TEST(JsonRpcStreamLink, BodiesReadInPiecesAreTheMessages) {
    const std::string a = text_of(200000, 1), b = text_of(3, 2), c = text_of(70000, 3);
    const std::string bytes = lsp(a) + lsp(b) + lsp(c);
    for (std::vector<size_t> sizes : {std::vector<size_t>{1, 7, 4096}, std::vector<size_t>{16384}, std::vector<size_t>{100000}, std::vector<size_t>{bytes.size()}}) {
        SCOPED_TRACE(sizes[0]);
        auto got = link_read(bytes, rpc::framing::content_length, size_t(1) << 20, sizes);
        ASSERT_EQ(got.size(), 3u);
        EXPECT_EQ(got[0], a);
        EXPECT_EQ(got[1], b);
        EXPECT_EQ(got[2], c);
    }
}

TEST(JsonRpcStreamLink, LinesReadInPiecesAreTheMessages) {
    const std::string a = text_of(100000, 4), b = text_of(5, 5);
    const std::string bytes = a + "\r\n\n" + b + "\n";   // an empty line between: passed over
    for (std::vector<size_t> sizes : {std::vector<size_t>{1, 3, 5000}, std::vector<size_t>{16384}, std::vector<size_t>{bytes.size()}}) {
        auto got = link_read(bytes, rpc::framing::line, size_t(1) << 20, sizes);
        ASSERT_EQ(got.size(), 2u);
        EXPECT_EQ(got[0], a);
        EXPECT_EQ(got[1], b);
    }
}

TEST(JsonRpcStreamLink, TheEndInsideABodyIsTheEnd) {
    const std::string bytes = lsp("{}") + "Content-Length: 100000\r\n\r\n" + std::string(50000, 'x');
    bool failed = false;
    auto got = link_read(bytes, rpc::framing::content_length, size_t(1) << 20, {16384}, &failed);
    EXPECT_FALSE(failed);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0], "{}");
}

TEST(JsonRpcStreamLink, ABodyPastMaxIsRefused) {
    bool failed = false;
    auto got = link_read("Content-Length: 101\r\n\r\n" + std::string(101, 'x'), rpc::framing::content_length, 100, {16384}, &failed);
    EXPECT_TRUE(failed);
    EXPECT_TRUE(got.empty());
}

TEST(JsonRpcStreamLink, ALargeMessageIsWrittenWhole) {
    for (rpc::framing f : {rpc::framing::content_length, rpc::framing::line}) {
        for (size_t n : {size_t(100), size_t(64) << 10, (size_t(64) << 10) + 1, size_t(300000)}) {
            SCOPED_TRACE(n);
            const std::string text = text_of(n, unsigned(n));
            const std::string want = f == rpc::framing::line ? text + "\n" : lsp(text);
            auto ends = net::connection::in_memory();
            const net::connection peer = ends.first;
            const net::connection near = ends.second;
            tracked_ptr<rd::RpcStreamLink> link = make_tracked<rd::RpcStreamLink>(near, f, size_t(1) << 20);
            std::string got;
            std::thread reader([&] {
                std::vector<char> buf(65536);
                while (got.size() < want.size()) {
                    auto r = peer.read(span<byte>(reinterpret_cast<byte*>(buf.data()), buf.size()));
                    if (!r || *r == 0) {
                        break;
                    }
                    got.append(buf.data(), *r);
                }
            });
            auto w = async::spawn(link->write(sgcl::string(std::string_view(text)))).wait();
            reader.join();
            EXPECT_TRUE(w);
            EXPECT_EQ(got.size(), want.size());
            EXPECT_TRUE(got == want);
            (void)peer.close();
            (void)near.close();
        }
    }
}
