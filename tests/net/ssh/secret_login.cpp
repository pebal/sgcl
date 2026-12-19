//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The password of net::ssh's server in the read form (DESIGN 772, RULES
// 3.17): check_password takes it as the client sent it, a string_view of
// the request's bytes, with ':' and bytes outside ASCII in it and empty
// (RFC 4252 §8 allows an empty password string), through the module's
// client and through the request's packet alone; the bytes of the
// packet's copy past the method's name are zeroed once the request is
// answered, refused before the hook too, for another service as well
// (TheRequestsPasswordIsZeroed...). keyboard-interactive's answers
// (RFC 4256 §3.4: a password, a one-time code) are secrets too (DESIGN
// 974): the client's callback gives them as crypto::secret_texts, cleared
// once written into the response; the server reads them into
// secret_texts for its callback and zeroes them and the response's bytes
// once it answered (TheKeyboardInteractiveAnswers...): nothing of them
// left in managed memory after the step.
#include <tests/net/ssh/audit_helpers.h>
#include <tests/managed_scan.h>
#include <src/net/ssh/client_state.h>

#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace sgcl_ssh_audit;

namespace {
    struct Seen {
        std::mutex m;
        std::vector<std::string> passwords;
    };

    const std::string odd_password("pa:ss\xC3\xB6rd", 9);
}

TEST(SshSecretLogin, TheHookSeesThePasswordAsSentByTheClient) {
    tracked_ptr seen = make_tracked<Seen>();   // the callbacks may outlive the test's frame: a managed object they hold
    net::ssh::server srv = echo_server();
    srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
    srv.check_password = [seen](const sgcl::string& user, sgcl::string_view pw) {
        std::lock_guard g(seen->m);
        seen->passwords.push_back(text(user) + "/" + std::string(pw));
        return pw == odd_password;
    };
    LocalServer s(srv);
    auto o = client_options();
    o.keys = {};
    o.password = crypto::secret_text(sgcl::string_view(odd_password));
    auto c = net::ssh::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_TRUE(c->close());
    o.password = "pa:ss word";
    auto wrong = net::ssh::client::connect(s.address(), o);
    EXPECT_FALSE(wrong);
    std::lock_guard g(seen->m);
    EXPECT_EQ(seen->passwords, (std::vector<std::string>{"user/" + odd_password, "user/pa:ss word"}));
}

// The request's packet alone: the password string of RFC 4252 §8 as it
// stands in the packet, an empty one included
TEST(SshSecretLogin, TheHookSeesThePacketsPasswordString) {
    tracked_ptr seen = make_tracked<Seen>();
    auto cfg = server_settings();
    cfg->check_password = [seen](const sgcl::string& user, sgcl::string_view pw) {
        std::lock_guard g(seen->m);
        seen->passwords.push_back(text(user) + "/" + std::string(pw));
        return pw == odd_password;
    };
    auto ok = server_auth(cfg, {service_request(), password_request("u", odd_password)});
    EXPECT_TRUE(ok) << (ok ? std::string() : text(ok.error().message()));
    cfg->max_auth_tries = 1;
    auto empty = server_auth(cfg, {service_request(), password_request("u", "")});
    EXPECT_FALSE(empty);
    std::lock_guard g(seen->m);
    EXPECT_EQ(seen->passwords, (std::vector<std::string>{"u/" + odd_password, "u/"}));
}

namespace {
    // The server's authentication over the service request and `request`,
    // given as the read loop gives it (a string the test keeps: it shares
    // its buffer with the copy the server reads), at most one try
    expected<void, io::error> auth_keeping(const tracked_ptr<d::ServerSettings>& cfg, const sgcl::string& request) {
        auto f = feed(std::string(), false, endpoint_of("127.0.0.1"));
        tracked_ptr c = make_tracked<d::ServerConn>(as_connection(f), cfg);
        c->session_id = d::Bytes(32, 7);
        const d::Bytes sr = service_request();
        EXPECT_TRUE(c->auth_inbox.try_send(sgcl::string(std::string_view(reinterpret_cast<const char*>(sr.data()), sr.size()))));
        EXPECT_TRUE(c->auth_inbox.try_send(request));
        c->auth_inbox.close();
        auto r = d::co_server_auth(c).wait();
        c->fail_with(io::error(io::errc::closed, "test"));
        return r;
    }
}

// RULES 3.17: the password of a USERAUTH_REQUEST (RFC 4252 §8) is zeroed in
// the request's bytes once it is answered — accepted, refused by the hook,
// and refused before it: a password change (the old and the new password),
// no check_password set, a request whose password string is cut short, a
// service other than ssh-connection (refused before the method is looked at)
TEST(SshSecretLogin, TheRequestsPasswordIsZeroedOnEveryAnswer) {
    auto request = [](bool change, const std::string& pw, const std::string& fresh, const char* service = "ssh-connection") {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgUserauthRequest).string("u").string(service).string("password").boolean(change).string(pw);
        if (change) {
            w.string(fresh);
        }
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    };
    // the password string's length says 100, 7 bytes follow
    d::Bytes cut_bytes;
    d::Writer cw(cut_bytes);
    cw.u8(d::MsgUserauthRequest).string("u").string("ssh-connection").string("password").boolean(false).u32(100);
    for (char ch : std::string("hunter2")) {
        cut_bytes.push_back(uint8_t(ch));
    }
    struct Case {
        const char* what;
        std::string request;   // the bytes (a std::vector holds no tracked word: the string is made on the stack)
        std::vector<std::string> secrets;
        bool hook;
        bool accepted;
    };
    const std::vector<Case> cases = {
        {"accepted", request(false, "hunter2", ""), {"hunter2"}, true, true},
        {"refused by the hook", request(false, "hunter3", ""), {"hunter3"}, true, false},
        {"a change asked", request(true, "hunter2", "fresh-pw9"), {"hunter2", "fresh-pw9"}, true, false},
        {"no hook", request(false, "hunter2", ""), {"hunter2"}, false, false},
        {"cut short", std::string(reinterpret_cast<const char*>(cut_bytes.data()), cut_bytes.size()), {"hunter2"}, true, false},
        {"another service", request(false, "hunter2", "", "other-service"), {"hunter2"}, true, false},
    };
    for (const auto& c : cases) {
        auto cfg = server_settings();
        cfg->max_auth_tries = 1;
        if (c.hook) {
            cfg->check_password = [](const sgcl::string&, sgcl::string_view pw) { return pw == "hunter2"; };
        } else {
            cfg->check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return false; };
        }
        const sgcl::string kept(std::string_view(c.request));   // the server's copy shares this buffer
        const std::string before = c.request;
        auto r = auth_keeping(cfg, kept);
        EXPECT_EQ(bool(r), c.accepted) << c.what;
        const std::string after(kept.as_string_view());
        for (const auto& secret : c.secrets) {
            ASSERT_NE(before.find(secret), std::string::npos) << c.what;
            EXPECT_EQ(after.find(secret), std::string::npos) << c.what << ": " << secret << " stayed in the request's bytes";
        }
        const size_t method_end = before.find("password") + 8;
        EXPECT_EQ(after.substr(0, method_end), before.substr(0, method_end)) << c.what;   // the request's head kept
        EXPECT_EQ(after.substr(method_end), std::string(before.size() - method_end, '\0')) << c.what;
    }
}

namespace {
    // Two answers of 22 and 21 bytes, within a secret_text's inline bytes,
    // so they lie in the answers vector's managed buffer; distinct from
    // every other byte the exchange writes
    const std::string kbd_first("kbd-first-Qz7Lm2Xw9Rt4");
    const std::string kbd_second("kbd-second-Hc5Vb8Np3K");

    std::vector<managed_scan::bytes_t> kbd_patterns() {
        return {managed_scan::bytes_t(kbd_first.begin(), kbd_first.end()), managed_scan::bytes_t(kbd_second.begin(), kbd_second.end())};
    }

    // An INFO_RESPONSE (RFC 4256 §3.4) with the answers given
    std::string info_response(const std::vector<std::string>& answers) {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgUserauthInfoResponse).u32(uint32_t(answers.size()));
        for (const auto& a : answers) {
            w.string(a);
        }
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    std::string as_text(const d::Bytes& b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // What the client's callback returns, made of the test's texts: the
    // answers as the client's options take them
    using KbdAnswers = std::invoke_result_t<const decltype(d::ClientAuth::keyboard_interactive)&, const sgcl::string&, const sgcl::string&,
                                            const vector<net::ssh::prompt>&>;
}

// RULES 3.17: the server's keyboard-interactive answers (RFC 4256 §3.4)
// reach the callback as the client sent them and are zeroed once it
// answered — accepted and refused by it — and when the response is refused
// before it (a count that is not the prompts'): the response's bytes past
// its type zero, and neither answer anywhere in managed memory (the
// callback's vector cleared, the response's copy zeroed)
TEST(SshSecretLogin, TheKeyboardInteractiveAnswersAreZeroedOnEveryAnswer) {
    struct Case {
        const char* what;
        std::vector<std::string> answers;
        bool accepted;
        bool asked;
    };
    const std::vector<Case> cases = {
        {"accepted", {kbd_first, kbd_second}, true, true},
        {"refused by the hook", {kbd_second, kbd_first}, false, true},
        {"a count not the prompts'", {kbd_first}, false, false},
    };
    for (const auto& c : cases) {
        tracked_ptr seen = make_tracked<Seen>();
        auto cfg = server_settings();
        cfg->max_auth_tries = 1;
        cfg->prompts = {net::ssh::prompt{sgcl::string("One: "), false}, net::ssh::prompt{sgcl::string("Two: "), false}};
        cfg->check_keyboard_interactive = [seen](const sgcl::string&, const auto& answers) {
            std::lock_guard g(seen->m);
            std::string all;
            for (const auto& a : answers) {
                all += std::string(a.as_string_view()) + ";";
            }
            seen->passwords.push_back(all);
            return answers.size() == 2 && answers[0].as_string_view() == kbd_first && answers[1].as_string_view() == kbd_second;
        };
        const std::string before = info_response(c.answers);
        std::string after;
        bool accepted = false;
        auto patterns = kbd_patterns();
        const size_t found = managed_scan::found_after(patterns, [&] {
            auto f = feed(std::string(), false, endpoint_of("127.0.0.1"));
            tracked_ptr conn = make_tracked<d::ServerConn>(as_connection(f), cfg);
            conn->session_id = d::Bytes(32, 7);
            const sgcl::string kept{std::string_view(before)};   // the server's copy shares this buffer
            EXPECT_TRUE(conn->auth_inbox.try_send(sgcl::string(std::string_view(as_text(service_request())))));
            EXPECT_TRUE(conn->auth_inbox.try_send(sgcl::string(std::string_view(as_text(kbd_request("u"))))));
            EXPECT_TRUE(conn->auth_inbox.try_send(kept));
            conn->auth_inbox.close();
            accepted = bool(d::co_server_auth(conn).wait());
            conn->fail_with(io::error(io::errc::closed, "test"));
            after = std::string(kept.as_string_view());
        });
        EXPECT_EQ(accepted, c.accepted) << c.what;
        {
            std::lock_guard g(seen->m);
            EXPECT_EQ(seen->passwords.size(), c.asked ? 1u : 0u) << c.what;
            if (c.asked && !seen->passwords.empty()) {
                EXPECT_EQ(seen->passwords[0], c.answers[0] + ";" + c.answers[1] + ";") << c.what;
            }
        }
        EXPECT_EQ(after.substr(0, 1), before.substr(0, 1)) << c.what;   // the type kept
        EXPECT_EQ(after.substr(1), std::string(before.size() - 1, '\0')) << c.what << ": the answers stayed in the response's bytes";
        EXPECT_EQ(found, 0u) << c.what << ": an answer in managed memory after the step";
    }
}

// The client's side: the callback's answers are written into the response
// and cleared before it is sent, the response zeroed once sealed — the
// server refusing them, neither answer is left in managed memory (the
// sent bytes, plain memory of the test's connection, still hold them: the
// response went out)
TEST(SshSecretLogin, TheKeyboardInteractiveAnswersAreZeroedOnceSent) {
    auto failure = [] {
        d::Bytes b;
        d::Writer w(b);
        w.u8(d::MsgUserauthFailure).string("keyboard-interactive").boolean(false);
        return as_text(b);
    };
    d::Bytes accept;
    d::Writer aw(accept);
    aw.u8(d::MsgServiceAccept).string("ssh-userauth");
    d::Bytes info;
    d::Writer iw(info);
    iw.u8(d::MsgUserauth60).string("").string("").string("").u32(2).string("One: ").boolean(false).string("Two: ").boolean(false);
    const std::vector<std::string> inbox = {as_text(accept), failure(), as_text(info), failure()};
    tracked_ptr seen = make_tracked<Seen>();
    bool accepted = true;
    std::string written;
    auto patterns = kbd_patterns();
    const size_t found = managed_scan::found_after(patterns, [&] {
        auto f = feed(std::string(), false, endpoint_of("127.0.0.1"));
        tracked_ptr c = make_tracked<d::ClientConn>(as_connection(f), d::ConnSettings());
        c->session_id = d::Bytes(32, 7);
        for (const auto& m : inbox) {
            EXPECT_TRUE(c->auth_inbox.try_send(sgcl::string(std::string_view(m))));
        }
        c->auth_inbox.close();
        d::ClientAuth a;
        a.user = "u";
        a.keyboard_interactive = [seen](const sgcl::string&, const sgcl::string&, const vector<net::ssh::prompt>& prompts) {
            std::lock_guard g(seen->m);
            seen->passwords.push_back(std::to_string(prompts.size()));
            KbdAnswers out;
            out.reserve(2);
            out.push_back(typename KbdAnswers::value_type(std::string_view(kbd_first)));
            out.push_back(typename KbdAnswers::value_type(std::string_view(kbd_second)));
            return out;
        };
        accepted = bool(d::co_client_auth(c, std::move(a)).wait());
        c->fail_with(io::error(io::errc::closed, "test"));
        written = f->written();
    });
    EXPECT_FALSE(accepted);
    {
        std::lock_guard g(seen->m);
        EXPECT_EQ(seen->passwords, std::vector<std::string>{"2"});
    }
    EXPECT_NE(written.find(kbd_first), std::string::npos) << "the response was not sent";
    EXPECT_NE(written.find(kbd_second), std::string::npos) << "the response was not sent";
    EXPECT_EQ(found, 0u) << "an answer in managed memory after the step";
}

// The answers' vector (DESIGN 974): sgcl::vector takes a secret_text
// through its move (a growth moves each answer, the source left zeroed by
// secret_text's own move), and a copy of the vector copies each answer into
// storage of its own (secret_text's explicit copy, direct-initialized by
// the vector), which outlives the original's clearing
TEST(SshSecretLogin, TheAnswersVectorMovesAndCopiesSecrets) {
    static_assert(std::is_same_v<KbdAnswers, vector<crypto::secret_text>>);
    static_assert(std::is_nothrow_move_constructible_v<vector<crypto::secret_text>>);
    static_assert(std::is_copy_constructible_v<vector<crypto::secret_text>> && !std::is_convertible_v<const crypto::secret_text&, crypto::secret_text>);
    vector<crypto::secret_text> answers;
    for (int i = 0; i < 20; ++i) {   // past every capacity a first allocation gives: growths move the answers
        answers.push_back(crypto::secret_text(std::string_view(i % 2 ? kbd_first : kbd_second)));
    }
    const vector<crypto::secret_text> copy(answers);
    vector<crypto::secret_text> moved(std::move(answers));
    for (size_t i = 0; i < moved.size(); ++i) {
        EXPECT_EQ(moved[i].as_string_view(), i % 2 ? kbd_first : kbd_second) << i;
        EXPECT_NE(moved[i].as_string_view().data(), copy[i].as_string_view().data()) << i;
        moved[i].clear();
    }
    for (size_t i = 0; i < copy.size(); ++i) {
        EXPECT_EQ(copy[i].as_string_view(), i % 2 ? kbd_first : kbd_second) << i;
    }
}
