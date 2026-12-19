//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::grpc against grpc-go, both ways, over h2c on the loopback: grpc-go's
// client (go_interop/main.go) against the module's server of
// interop.TestService (testdata/interop.proto, whose stubs
// tools/sgcl_protoc.py --grpc wrote into interop.pb.h), every case of it —
// the four kinds, a large message, gzip, a status with a message to encode,
// metadata both ways, a deadline, an unknown method, health and reflection
// through grpc-go's own clients — and the module's generated client against
// grpc-go's server, with its health and reflection services. The Go side is
// built in a scratch module that holds grpc-go (never in the repository) and
// named by SGCL_GRPC_GO_INTEROP; without it the tests are skipped.
#include <tests/types.h>
#include <tests/net/helper_process.h>
#include <src/net/grpc/detail/reflection.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/net.h>
#include <tests/net/grpc/interop.pb.h>

#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <string>
#include <unistd.h>

namespace {
    using namespace std::chrono_literals;
    namespace grpc = sgcl::net::grpc;
    namespace gd = sgcl::net::grpc::detail;

    const char* go_binary() {
        const char* p = std::getenv("SGCL_GRPC_GO_INTEROP");
        return p && *p && ::access(p, X_OK) == 0 ? p : nullptr;
    }

    std::string run(const std::string& cmd) {
        std::string out = test_helpers::output_of(cmd);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
    }

    interop::Payload payload_of(int32_t n) {
        interop::Payload p;
        p.body = vector<byte>(size_t(n));
        return p;
    }

    // The module's TestService, as go_interop/main.go has it
    interop::TestService_service::handlers handlers() {
        interop::TestService_service::handlers h;
        h.unary_call = [](grpc::context ctx, interop::SimpleRequest r) -> async::task<expected<interop::SimpleResponse, grpc::error>> {
            auto x = ctx.metadata().get("x-test");
            if (x) {
                grpc::metadata head, tail;
                head.add("x-test", *x);
                tail.add("x-test-trailer", *x);
                ctx.set_header(head);
                ctx.set_trailer(tail);
            }
            if (r.sleep_ms > 0) {
                bool stopped = false;
                co_await async::select(ctx.stop().on_stop([&] { stopped = true; }),
                                       async::timeout(duration(std::chrono::milliseconds(r.sleep_ms)), [] {}));
                if (stopped) {
                    co_return unexpected(grpc::error(grpc::code::cancelled, "stopped"));
                }
            }
            if (r.status_code != 0) {
                co_return unexpected(grpc::error(grpc::code(r.status_code), r.status_message));
            }
            interop::SimpleResponse out;
            out.payload = payload_of(r.response_size);
            if (x) {
                out.peer_metadata = *x;
            }
            ctx.set_compress(true);
            co_return out;
        };
        h.streaming_output_call = [](grpc::context, interop::StreamingOutputCallRequest r,
                                     async::channel<interop::StreamingOutputCallResponse> out) -> async::task<expected<void, grpc::error>> {
            for (int32_t n : r.response_sizes) {
                interop::StreamingOutputCallResponse m;
                m.payload = payload_of(n);
                if (!co_await out.send(m)) {
                    break;
                }
            }
            co_return expected<void, grpc::error>();
        };
        h.streaming_input_call = [](grpc::context, async::channel<interop::StreamingInputCallRequest> in)
                                     -> async::task<expected<interop::StreamingInputCallResponse, grpc::error>> {
            int32_t total = 0;
            while (auto m = co_await in.receive()) {
                total += m->payload ? int32_t(m->payload->body.size()) : 0;
            }
            interop::StreamingInputCallResponse r;
            r.aggregated_payload_size = total;
            co_return r;
        };
        h.full_duplex_call = [](grpc::context, async::channel<interop::StreamingOutputCallRequest> in,
                                async::channel<interop::StreamingOutputCallResponse> out) -> async::task<expected<void, grpc::error>> {
            while (auto r = co_await in.receive()) {
                for (int32_t n : r->response_sizes) {
                    interop::StreamingOutputCallResponse m;
                    m.payload = payload_of(n);
                    if (!co_await out.send(m)) {
                        co_return expected<void, grpc::error>();
                    }
                }
            }
            co_return expected<void, grpc::error>();
        };
        return h;
    }
}

TEST(GrpcInterop_Tests, GrpcGosClientAgainstOurServer) {
    const char* go = go_binary();
    if (!go) {
        GTEST_SKIP() << "SGCL_GRPC_GO_INTEROP names no grpc-go interop binary";
    }
    grpc::server srv({.health = true, .reflection = true});
    interop::TestService_service::add_to(srv, handlers());
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    std::string target = std::string(l.local_endpoint().to_string().as_string_view());
    for (const char* c : {"unary", "large", "gzip", "server_stream", "client_stream", "bidi", "status", "metadata",
                          "timeout", "unimplemented", "health", "reflection"}) {
        EXPECT_EQ(run(std::string("'") + go + "' client " + target + " " + c), "ok") << c;
    }
    srv.close();
}

TEST(GrpcInterop_Tests, OurClientAgainstGrpcGosServer) {
    const char* go = go_binary();
    if (!go) {
        GTEST_SKIP() << "SGCL_GRPC_GO_INTEROP names no grpc-go interop binary";
    }
    // grpc-go's server under the cap of a program that serves
    // (tests/net/capped_starts.h), stopped on every way out of the test
    test_helpers::helper_process p(std::string("'") + go + "' server", test_helpers::ServeCap);
    ASSERT_TRUE(p);
    const int port = p.read_port();
    ASSERT_GT(port, 0) << p.note();
    grpc::channel ch("http://127.0.0.1:" + to_string(port));
    interop::TestService_service::client test(ch);

    interop::SimpleRequest r;
    r.response_size = 314;
    r.payload = payload_of(271);
    auto unary = test.unary_call(r);
    ASSERT_TRUE(unary) << unary.error().message().as_string_view();
    EXPECT_EQ(unary->payload->body.size(), 314u);

    r.response_size = 1 << 20;
    r.payload = payload_of(1 << 20);
    auto large = test.unary_call(r, {.compress = true});
    ASSERT_TRUE(large) << large.error().message().as_string_view();
    EXPECT_EQ(large->payload->body.size(), size_t(1) << 20);

    interop::StreamingOutputCallRequest sizes;
    sizes.response_sizes = {31415, 9, 2653, 58979};
    auto out = test.streaming_output_call(sizes);
    vector<size_t> got;
    for (auto m : out.responses()) {
        got.push_back(m.payload->body.size());
    }
    EXPECT_TRUE(out.finish());
    ASSERT_EQ(got.size(), 4u);
    EXPECT_EQ(got[0], 31415u);
    EXPECT_EQ(got[3], 58979u);

    auto in = test.streaming_input_call();
    for (int32_t n : {27182, 8, 1828, 45904}) {
        interop::StreamingInputCallRequest m;
        m.payload = payload_of(n);
        ASSERT_TRUE(in.requests().send(m).wait());
    }
    auto sum = in.response();
    ASSERT_TRUE(sum) << sum.error().message().as_string_view();
    EXPECT_EQ(sum->aggregated_payload_size, 74922);

    auto duplex = test.full_duplex_call();
    for (int32_t n : {31415, 9, 2653, 58979}) {
        interop::StreamingOutputCallRequest q;
        q.response_sizes = {n};
        ASSERT_TRUE(duplex.requests().send(q).wait());
        auto m = duplex.responses().receive().wait();
        ASSERT_TRUE(m);
        EXPECT_EQ(m->payload->body.size(), size_t(n));
    }
    duplex.requests().close();
    EXPECT_TRUE(duplex.finish());

    interop::SimpleRequest st;
    st.status_code = 2;
    st.status_message = "test status message \t\n zażółć";
    auto failed = test.unary_call(st);
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code(), grpc::code::unknown);
    EXPECT_EQ(failed.error().description(), "test status message \t\n zażółć");

    grpc::call_options md;
    md.metadata.add("x-test", "value 1");
    interop::SimpleRequest one;
    one.response_size = 1;
    auto meta = test.unary_call(one, md);
    ASSERT_TRUE(meta);
    EXPECT_EQ(meta->peer_metadata, "value 1");

    interop::SimpleRequest slow;
    slow.sleep_ms = 5000;
    auto timed = test.unary_call(slow, {.timeout = 100ms});
    ASSERT_FALSE(timed);
    EXPECT_EQ(timed.error().code(), grpc::code::deadline_exceeded);

    auto nope = ch.call<interop::SimpleRequest, interop::SimpleResponse>("/interop.TestService/Nope", {});
    ASSERT_FALSE(nope);
    EXPECT_EQ(nope.error().code(), grpc::code::unimplemented);

    auto health = grpc::check_health(ch, "interop.TestService");
    ASSERT_TRUE(health) << health.error().message().as_string_view();
    EXPECT_EQ(*health, grpc::health_status::serving);

    auto refl = ch.bidi_stream<gd::ReflectionRequest, gd::ReflectionResponse>(gd::ReflectionV1);
    gd::ReflectionRequest list;
    list.list_services = string("*");
    ASSERT_TRUE(refl.requests().send(list).wait());
    auto services = refl.responses().receive().wait();
    ASSERT_TRUE(services && services->list_services_response);
    bool found = false;
    for (auto& s : services->list_services_response->service) {
        found = found || s.name == "interop.TestService";
    }
    EXPECT_TRUE(found);
    refl.requests().close();
    (void)refl.finish();
}

TEST(GrpcInterop_Tests, TheGeneratedStubsOverTheModule) {
    // the stubs against the module's own server: no Go needed
    grpc::server srv;
    interop::TestService_service::add_to(srv, handlers());
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    grpc::channel ch("http://" + l.local_endpoint().to_string());
    interop::TestService_service::client test(ch);
    interop::SimpleRequest r;
    r.response_size = 10;
    auto a = test.unary_call(r);
    ASSERT_TRUE(a);
    EXPECT_EQ(a->payload->body.size(), 10u);
    auto b = async::spawn(test.async_unary_call(r)).wait();
    ASSERT_TRUE(b);
    EXPECT_EQ(std::string(interop::TestService_service::UnaryCall), "/interop.TestService/UnaryCall");
    EXPECT_EQ(std::string(interop::TestService_service::name), "interop.TestService");
    // a handlers struct with a method left empty: unimplemented
    interop::TestService_service::handlers partial;
    partial.unary_call = handlers().unary_call;
    grpc::server srv2;
    interop::TestService_service::add_to(srv2, partial);
    net::listener l2 = *net::tcp::listen("127.0.0.1:0");
    auto serving2 = async::spawn(srv2.async_serve(l2));
    grpc::channel ch2("http://" + l2.local_endpoint().to_string());
    interop::TestService_service::client test2(ch2);
    auto in = test2.streaming_input_call();
    auto end = in.response();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), grpc::code::unimplemented);
    srv.close();
    srv2.close();
}

TEST(GrpcInterop_Tests, TheGeneratedStubsAddTheirDescriptor) {
    // add_to registers the descriptor of interop.proto as the generator took it from protoc
    // (add_descriptors, a span of its static array), and the reflection service answers it:
    // the names below are those of testdata/interop.proto
    grpc::server srv({.reflection = true});
    interop::TestService_service::add_to(srv, handlers());
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto refl = ch.bidi_stream<gd::ReflectionRequest, gd::ReflectionResponse>(gd::ReflectionV1);
    gd::ReflectionRequest by_name;
    by_name.file_by_filename = string("interop.proto");
    ASSERT_TRUE(refl.requests().send(by_name).wait());
    auto named = refl.responses().receive().wait();
    ASSERT_TRUE(named && named->file_descriptor_response);
    ASSERT_EQ(named->file_descriptor_response->file_descriptor_proto.size(), 1u);
    auto file = encoding::protobuf::decode<gd::DescFile>(named->file_descriptor_response->file_descriptor_proto[0]);
    ASSERT_TRUE(file);
    EXPECT_EQ(file->name, "interop.proto");
    EXPECT_EQ(file->package, "interop");
    EXPECT_EQ(file->message_type.size(), 7u);
    ASSERT_EQ(file->service.size(), 1u);
    EXPECT_EQ(file->service[0].name, "TestService");
    ASSERT_EQ(file->service[0].method.size(), 4u);
    EXPECT_EQ(file->service[0].method[0].name, "UnaryCall");
    EXPECT_EQ(file->service[0].method[3].name, "FullDuplexCall");
    gd::ReflectionRequest symbol;
    symbol.file_containing_symbol = string("interop.TestService");
    ASSERT_TRUE(refl.requests().send(symbol).wait());
    auto by_symbol = refl.responses().receive().wait();
    ASSERT_TRUE(by_symbol && by_symbol->file_descriptor_response);
    EXPECT_EQ(by_symbol->file_descriptor_response->file_descriptor_proto.size(), 1u);
    refl.requests().close();
    EXPECT_TRUE(refl.finish());
    srv.close();
}
