//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::settings<T>: the defaults alone; a file in each format by its
// extension (JSON with comments, JSON5, YAML, TOML, INI with sections of
// sections); the layers each over the one before (file < .env < the
// environment's variables of a prefix < the command line), names in any case,
// lists, maps, enums, optionals, flags; the errors of each layer named by it
// and of the check; and the reloads with real files of this machine: a
// version published after a rename over the file, a snapshot taken before
// it unchanged, a file that does not read kept as last_error and given to
// on_error while the old version goes on, a receiver told of the change, and
// close.
#include <tests/encoding/common.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <sgcl/encoding/settings.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <thread>

#include <fcntl.h>
#include <unistd.h>

using namespace sgcl::encoding;

namespace {
    namespace io = sgcl::io;
    using namespace std::chrono_literals;

    struct tls_settings {
        bool enabled = false;
        string cert;

        void describe(field_list& f) {
            f.add("enabled", enabled);
            f.add("cert", cert);
        }
    };

    struct server_settings {
        string host = "0.0.0.0";
        int32_t port = 8080;
        sgcl::vector<string> origins;
        tls_settings tls;

        void describe(field_list& f) {
            f.add("host", host);
            f.add("port", port).min(1).max(65535);
            f.add("origins", origins);
            f.add("tls", tls);
        }
    };

    enum class mode { dev, prod };

    struct app_settings {
        server_settings server;
        bool verbose = false;
        double ratio = 0.5;
        mode run = mode::dev;
        sgcl::map<string, int32_t> limits;
        optional<int32_t> workers;
        sgcl::vector<int32_t> ports;

        void describe(field_list& f) {
            f.add("server", server);
            f.add("verbose", verbose);
            f.add("ratio", ratio).min(0).max(1);
            f.add("run", run).names({"dev", "prod"});
            f.add("limits", limits);
            f.add("workers", workers);
            f.add("ports", ports);
        }
    };

    struct needs_token {
        string token;
        int32_t n = 0;

        void describe(field_list& f) {
            f.add("token", token).required();
            f.add("n", n);
        }
    };

    using app = settings<app_settings>;

    struct Settings_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-settings-*").value().str();
        }

        void TearDown() override {
            io::remove_all(string(_dir));
        }

        string at(const std::string& name) const {
            return string(_dir + "/" + name);
        }

        string file(const std::string& name, std::string_view text) const {
            const string p = at(name);
            EXPECT_TRUE(io::write_file(p, string(text)));
            return p;
        }

        // As an editor saves: a new file renamed over the old one
        void replace(const string& path, std::string_view text) const {
            const string tmp = at(".swap");
            ASSERT_TRUE(io::write_file(tmp, string(text)));
            ASSERT_TRUE(io::rename(tmp, path));
        }
    };

    // Until f() or the hang net (30 s times the sanitizer's slowdown; 10 s before)
    template<class F>
    bool eventually(F f) {
        auto deadline = std::chrono::steady_clock::now() + test_wait::hang_net();
        while (std::chrono::steady_clock::now() < deadline) {
            if (f()) {
                return true;
            }
            std::this_thread::sleep_for(10ms);
        }
        return f();
    }

    std::string message(const error& e) {
        return std::string(e.message().as_string_view());
    }

    // The descriptors open in the process, 0 to 4095
    int open_descriptors() {
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            n += ::fcntl(fd, F_GETFD) != -1;
        }
        return n;
    }

    // n settings of the file, watched, dropped without close() in a frame
    // of their own; how many loaded
    SGCL_NOINLINE int load_and_drop(const string& path, int n) {
        int loaded = 0;
        for (int i = 0; i < n; ++i) {
            app::options o;
            o.file = path;
            auto cfg = app::load(o);
            loaded += bool(cfg) && cfg->get()->server.port == 1;
        }
        return loaded;
    }

    using receiver = sgcl::async::watch<app_settings>::receiver;

    // A settings of the file, watched, dropped in a frame of its own: what
    // the program keeps is its receiver alone
    SGCL_NOINLINE receiver subscribe_and_drop(const string& path) {
        app::options o;
        o.file = path;
        return value_of(app::load(o)).subscribe();
    }

    // A thread waiting in changed() on its own copy of a receiver: its
    // answer 1 for a change, 0 for the end of the versions, -1 while it
    // waits. The answer lives on the heap: a wait that never ends (a failure)
    // leaves the thread behind with it, detached, the test going on
    class waiter {
    public:
        explicit waiter(const receiver& r)
        : _thread([a = _answer, s = &_started, &r] {
            receiver mine = r;
            s->store(true);
            a->store(mine.changed().wait() ? 1 : 0);
        }) {
            while (!_started.load()) {
                std::this_thread::yield();
            }
            std::this_thread::sleep_for(20ms);   // into the wait, as a rule; an end before it gives the same answer
        }

        ~waiter() {
            if (_answer->load() == -1) {
                _thread.detach();
            } else {
                _thread.join();
                delete _answer;
            }
        }

        // The answer once there, poke() called between the looks; -1 when
        // the hang net passed first
        template<class F>
        int answer(F poke) {
            eventually([&] {
                poke();
                return _answer->load() != -1;
            });
            return _answer->load();
        }

    private:
        std::atomic<int>* _answer = new std::atomic<int>(-1);
        std::atomic<bool> _started = false;
        std::thread _thread;
    };
}

TEST_F(Settings_Tests, TheDefaultsAlone) {
    auto cfg = app::load({});
    ASSERT_TRUE(cfg) << cfg.error().message();
    auto now = cfg->get();
    ASSERT_TRUE(now);
    EXPECT_EQ(now->server.host, "0.0.0.0");
    EXPECT_EQ(now->server.port, 8080);
    EXPECT_FALSE(now->verbose);
    EXPECT_FALSE(now->workers);
    EXPECT_FALSE(cfg->last_error());
    // no file: nothing to watch, close harmless, twice
    cfg->close();
    cfg->close();
    // a copy is the same settings
    app copy = *cfg;
    EXPECT_EQ(copy.get(), cfg->get());
    app moved = std::move(copy);
    EXPECT_EQ(moved.get(), cfg->get());
}

TEST_F(Settings_Tests, AFileInEachFormat) {
    struct Case {
        const char* name;
        const char* text;
    };
    for (const Case& c : {Case{"a.json", "{\n  // a comment\n  \"server\": {\"port\": 9000, \"tls\": {\"enabled\": true},},\n  \"verbose\": true,\n}\n"},
                          Case{"a.jsonc", "/* c */ {\"server\": {\"port\": 9000, \"tls\": {\"enabled\": true}}, \"verbose\": true}"},
                          Case{"a.json5", "{server: {port: 9000, tls: {enabled: true}}, verbose: true, /* c */}"},
                          Case{"a.yaml", "server:\n  port: 9000\n  tls:\n    enabled: true\nverbose: true\n"},
                          Case{"a.YML", "server: {port: 9000, tls: {enabled: true}}\nverbose: true\n"},
                          Case{"a.toml", "verbose = true\n[server]\nport = 9000\n[server.tls]\nenabled = true\n"},
                          Case{"a.ini", "verbose = on\n[server]\nport = 9000\n[server.tls]\nenabled = yes\n"},
                          Case{"a.cfg", "verbose = 1\n[SERVER]\nPort = 9000\n[server.TLS]\nenabled = true\n"},
                          Case{"a.conf", "verbose = TRUE\n[server]\nport = 9000\n[server.tls]\nenabled = On\n"}}) {
        app::options o;
        o.file = file(c.name, c.text);
        o.watch = false;
        auto cfg = app::load(o);
        ASSERT_TRUE(cfg) << c.name << ": " << cfg.error().message();
        auto now = cfg->get();
        EXPECT_EQ(now->server.port, 9000) << c.name;
        EXPECT_TRUE(now->server.tls.enabled) << c.name;
        EXPECT_TRUE(now->verbose) << c.name;
        EXPECT_EQ(now->server.host, "0.0.0.0") << c.name;   // a default the file leaves
    }
}

TEST_F(Settings_Tests, TheLayersEachOverTheOneBefore) {
    app::options o;
    o.file = file("app.toml", "ratio = 0.25\n[server]\nport = 1000\nhost = \"file\"\n");
    o.dotenv = file("app.env", "SGCLSETT_SERVER__PORT=2000\nSGCLSETT_RUN=prod\nOTHER_X=1\n");
    o.env_prefix = "SGCLSETT_";
    o.watch = false;
    ::setenv("SGCLSETT_server__Port", "3000", 1);
    ::setenv("SGCLSETT_SERVER__ORIGINS", "a.com, b.com,c.com", 1);
    o.arguments = {"--server.port=4000", "--verbose", "--limits.rps", "50", "--workers=4", "--ports=1,2"};
    auto all = app::load(o);
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(all->get()->server.port, 4000);
    EXPECT_EQ(all->get()->server.host, "file");
    EXPECT_EQ(all->get()->ratio, 0.25);
    EXPECT_EQ(all->get()->run, mode::prod);
    EXPECT_TRUE(all->get()->verbose);
    ASSERT_EQ(all->get()->server.origins.size(), 3u);
    EXPECT_EQ(all->get()->server.origins[1], "b.com");
    EXPECT_EQ(all->get()->server.origins[2], "c.com");
    ASSERT_TRUE(all->get()->limits.contains(string("rps")));
    EXPECT_EQ(all->get()->limits.at(string("rps")), 50);
    EXPECT_EQ(all->get()->workers, 4);
    ASSERT_EQ(all->get()->ports.size(), 2u);
    EXPECT_EQ(all->get()->ports[1], 2);
    // without the command line: the environment's
    o.arguments = {};
    EXPECT_EQ(app::load(o)->get()->server.port, 3000);
    // without the environment: the .env file's
    ::unsetenv("SGCLSETT_server__Port");
    ::unsetenv("SGCLSETT_SERVER__ORIGINS");
    EXPECT_EQ(app::load(o)->get()->server.port, 2000);
    // without a prefix: no variable read, neither of .env
    o.env_prefix = "";
    ::setenv("SERVER__PORT", "5000", 1);
    auto bare = app::load(o);
    ::unsetenv("SERVER__PORT");
    ASSERT_FALSE(bare);   // the .env's keys are names now, SGCLSETT_SERVER of no field
    EXPECT_EQ(bare.error().code(), errc::unknown_field);
    o.dotenv = "";
    EXPECT_EQ(app::load(o)->get()->server.port, 1000);
}

TEST_F(Settings_Tests, TheCommandLine) {
    app::options o;
    // a flag alone, before another and at the end; a boolean given a value; - as _
    o.arguments = {"--verbose", "--server.port", "81"};
    EXPECT_TRUE(app::load(o)->get()->verbose);
    EXPECT_EQ(app::load(o)->get()->server.port, 81);
    o.arguments = {"--server.port=82", "--verbose"};
    EXPECT_TRUE(app::load(o)->get()->verbose);
    o.arguments = {"--verbose", "false", "--server.tls.enabled", "no"};
    EXPECT_FALSE(app::load(o)->get()->verbose);
    EXPECT_FALSE(app::load(o)->get()->server.tls.enabled);
    o.arguments = {"--server.tls.enabled="};
    EXPECT_FALSE(app::load(o)->get()->server.tls.enabled);   // the empty text a false
    o.arguments = {"--SERVER.HOST=h", "--run", "prod"};
    EXPECT_EQ(app::load(o)->get()->server.host, "h");
    EXPECT_EQ(app::load(o)->get()->run, mode::prod);
    // a value with '=' in it, the last of a name winning
    o.arguments = {"--server.host=a=b", "--server.port=1", "--server.port=2"};
    EXPECT_EQ(app::load(o)->get()->server.host, "a=b");
    EXPECT_EQ(app::load(o)->get()->server.port, 2);
    // an empty list
    o.arguments = {"--ports="};
    auto empty = app::load(o);
    ASSERT_TRUE(empty) << empty.error().message();
}

TEST_F(Settings_Tests, TheErrorsOfEachLayer) {
    struct Case {
        std::vector<const char*> arguments;
        errc code;
        const char* text;
    };
    for (const Case& c : {Case{{"-v"}, errc::syntax, "-v: expected --name=value"},
                          Case{{"--"}, errc::syntax, "--: expected --name=value"},
                          Case{{"server.port=1"}, errc::syntax, "server.port=1: expected --name=value"},
                          Case{{"--server.port"}, errc::syntax, "--server.port: a setting without its value"},
                          Case{{"--server.prot=1"}, errc::unknown_field, "--server.prot: no setting of that name"},
                          Case{{"--verbose.x=1"}, errc::unknown_field, "--verbose.x: no setting of that name"},
                          Case{{"--server.port=abc"}, errc::type_mismatch, "--server.port: expected a number, found \"abc\""},
                          Case{{"--verbose=maybe"}, errc::type_mismatch, "--verbose: expected a boolean, found \"maybe\""},
                          Case{{"--server=x"}, errc::type_mismatch, nullptr},
                          Case{{"--ports=1,x"}, errc::type_mismatch, nullptr},
                          Case{{"--server.port=70000"}, errc::invalid_value, nullptr},
                          Case{{"--ratio=2"}, errc::invalid_value, nullptr},
                          Case{{"--run=fast"}, errc::type_mismatch, nullptr},
                          Case{{"--run=1"}, errc::type_mismatch, nullptr}}) {
        app::options o;
        for (const char* a : c.arguments) {
            o.arguments.push_back(string(a));
        }
        auto r = app::load(o);
        ASSERT_FALSE(r) << c.arguments[0];
        EXPECT_EQ(r.error().code(), c.code) << c.arguments[0] << ": " << r.error().message();
        if (c.text) {
            EXPECT_EQ(message(r.error()), c.text);
        }
    }
    // the file's layer
    app::options f;
    f.file = at("none.json");
    auto missing = app::load(f);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), errc::io);
    EXPECT_EQ(message(missing.error()).find(std::string(at("none.json").as_string_view())), 0u);
    f.file = file("a.xml", "<a/>");
    EXPECT_EQ(app::load(f).error().code(), errc::unsupported_encoding);
    f.file = file("noext", "{}");
    EXPECT_EQ(app::load(f).error().code(), errc::unsupported_encoding);
    f.file = file("bad.json", "{\"server\": }");
    auto bad = app::load(f);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::syntax);
    EXPECT_EQ(message(bad.error()).find(std::string(f.file.as_string_view())), 0u);
    f.file = file("t.json", "{\"server\": {\"port\": \"x\"}}");
    EXPECT_EQ(app::load(f).error().code(), errc::type_mismatch);
    f.file = file("u.ini", "[server]\nprot = 1\n");
    auto ini = app::load(f);
    ASSERT_FALSE(ini);
    EXPECT_EQ(ini.error().code(), errc::unknown_field);
    EXPECT_EQ(message(ini.error()), std::string(f.file.as_string_view()) + " server.prot: no setting of that name");
    f.file = file("v.ini", "[server]\nport = x\n");
    EXPECT_EQ(app::load(f).error().code(), errc::type_mismatch);
    f.file = file("w.yaml", "server: [1, 2\n");
    EXPECT_FALSE(app::load(f));
    // the .env layer and the environment's
    app::options d;
    d.dotenv = at("none.env");
    EXPECT_EQ(app::load(d).error().code(), errc::io);
    d.env_prefix = "SGCLSETX_";
    d.dotenv = file("x.env", "SGCLSETX_NOPE=1\n");
    auto nope = app::load(d);
    ASSERT_FALSE(nope);
    EXPECT_EQ(nope.error().code(), errc::unknown_field);
    EXPECT_EQ(message(nope.error()), std::string(d.dotenv.as_string_view()) + " SGCLSETX_NOPE: no setting of that name");
    d.dotenv = "";
    ::setenv("SGCLSETX_SERVER__PORT", "many", 1);
    auto env = app::load(d);
    ::unsetenv("SGCLSETX_SERVER__PORT");
    ASSERT_FALSE(env);
    EXPECT_EQ(env.error().code(), errc::type_mismatch);
    EXPECT_EQ(message(env.error()), "env SGCLSETX_SERVER__PORT: expected a number, found \"many\"");
    // a map of records set by a file alone
    struct rec_map {
        sgcl::map<string, tls_settings> m;
        void describe(field_list& l) {
            l.add("m", m);
        }
    };
    settings<rec_map>::options rm;
    rm.arguments = {"--m.a.enabled=1"};
    EXPECT_EQ(settings<rec_map>::load(rm).error().code(), errc::type_mismatch);
    // the check: a required field no layer gives
    settings<needs_token>::options n;
    n.arguments = {"--n=1"};
    EXPECT_EQ(settings<needs_token>::load(n).error().code(), errc::missing_field);
    n.arguments = {"--token=t"};
    EXPECT_TRUE(settings<needs_token>::load(n));
}

TEST_F(Settings_Tests, Reloads) {
    const string path = file("app.json", "{\"server\": {\"port\": 1}}");
    std::atomic<int> failures{0};
    app::options o;
    o.file = path;
    o.on_error = [&failures](const error&) { failures.fetch_add(1); };
    auto cfg = app::load(o);
    ASSERT_TRUE(cfg) << cfg.error().message();
    auto first = cfg->get();
    EXPECT_EQ(first->server.port, 1);
    auto r = cfg->subscribe();
    EXPECT_EQ(r.load()->server.port, 1);
    EXPECT_FALSE(r.has_changed());
    // a new version, renamed over the file: renamed again until it is seen,
    // since the system's side of the watch (FSEvents) may begin to report a
    // moment after the load (a sleep of 200 ms for it before, which a loaded
    // machine could outlast, the change then missed for good)
    ASSERT_TRUE(eventually([&] {
        replace(path, "{\"server\": {\"port\": 2}}");
        return cfg->get()->server.port == 2;
    })) << cfg->get()->server.port;
    EXPECT_EQ(first->server.port, 1);   // a snapshot taken before: unchanged
    EXPECT_TRUE(r.has_changed());
    EXPECT_EQ(r.load()->server.port, 2);
    EXPECT_FALSE(cfg->last_error());
    // a version that does not read: kept as the failure, the old one goes on
    replace(path, "{\"server\": {\"port\": 0}}");
    ASSERT_TRUE(eventually([&] { return bool(cfg->last_error()); }));
    EXPECT_EQ(cfg->last_error()->code(), errc::invalid_value);
    EXPECT_GE(failures.load(), 1);
    EXPECT_EQ(cfg->get()->server.port, 2);
    replace(path, "{\"server\": ");
    ASSERT_TRUE(eventually([&] { return cfg->last_error() && cfg->last_error()->code() == errc::unexpected_end; }));
    EXPECT_EQ(cfg->get()->server.port, 2);
    // written in place, not renamed
    ASSERT_TRUE(io::write_file(path, string("{\"server\": {\"port\": 3}}")));
    ASSERT_TRUE(eventually([&] { return cfg->get()->server.port == 3; }));
    EXPECT_TRUE(eventually([&] { return !cfg->last_error(); }));
    // another file of the directory: no new version
    const uint64_t seen = r.version();
    (void)r.load();
    file("other.json", "{}");
    std::this_thread::sleep_for(300ms);
    EXPECT_FALSE(r.has_changed());
    EXPECT_GE(r.version(), seen);
    // closed: no more versions
    cfg->close();
    std::this_thread::sleep_for(200ms);
    replace(path, "{\"server\": {\"port\": 4}}");
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(cfg->get()->server.port, 3);
}

TEST_F(Settings_Tests, NotWatchedWhenAskedSo) {
    const string path = file("app.yaml", "server:\n  port: 7\n");
    app::options o;
    o.file = path;
    o.watch = false;
    auto cfg = app::load(o).value();
    std::this_thread::sleep_for(100ms);
    replace(path, "server:\n  port: 8\n");
    std::this_thread::sleep_for(500ms);
    EXPECT_EQ(cfg.get()->server.port, 7);
}

// A settings dropped without close() ends its watch: the reload task holds the
// state by a weak pointer, the state's end stops the watch, and the watch's
// descriptors are closed. On 7348e34ea the task held the state for good:
// every dropped settings kept its watch (about 14 descriptors on macOS, p17
// of the module review: 50 dropped, 4 -> 705) and went on reloading
TEST_F(Settings_Tests, ADroppedSettingsEndsItsWatch) {
    const string path = file("app.json", "{\"server\": {\"port\": 1}}");
    // the reactor, the timers and the pool started by a first one, stopped
    {
        app::options o;
        o.file = path;
        auto cfg = app::load(o);
        ASSERT_TRUE(cfg) << cfg.error().message();
        cfg->close();
    }
    ASSERT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        const int a = open_descriptors();
        std::this_thread::sleep_for(50ms);
        return open_descriptors() == a;
    }));
    const int before = open_descriptors();
    constexpr int N = 20;
    ASSERT_EQ(load_and_drop(path, N), N);
    // each dropped one's watch ends after a collection finds its state gone;
    // the bound is one descriptor of slack against a thread of the pool
    // opening one meanwhile, far below one watch's dozen
    int now = 0;
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        now = open_descriptors();
        return now <= before + 1;
    })) << "before " << before << ", after " << now;
    // and a change of the file finds no one reloading it: nothing to see but
    // that nothing breaks
    replace(path, "{\"server\": {\"port\": 2}}");
    std::this_thread::sleep_for(200ms);
    sgcl::collector::force_collect(true);
    EXPECT_LE(open_descriptors(), before + 1);
}

// close() lets go of the watch at the call (RULES 3.13): while the program
// still holds the settings, the watch's task ends and its descriptors are
// closed. A moved-from settings is the same settings (a move copies the
// word): closing it closes the one the move gave, and a second close does
// nothing (DESIGN 1036, stop() renamed close())
TEST_F(Settings_Tests, CloseLetsGoOfTheWatchWhileACopyIsHeld) {
    const string path = file("app.json", "{\"server\": {\"port\": 1}}");
    {
        app::options o;
        o.file = path;
        auto cfg = app::load(o);
        ASSERT_TRUE(cfg) << cfg.error().message();
        cfg->close();
    }
    ASSERT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        const int a = open_descriptors();
        std::this_thread::sleep_for(50ms);
        return open_descriptors() == a;
    }));
    const int before = open_descriptors();
    app::options o;
    o.file = path;
    auto cfg = app::load(o);
    ASSERT_TRUE(cfg) << cfg.error().message();
    ASSERT_TRUE(eventually([&] { return open_descriptors() > before; }));   // the watch opened its descriptors
    auto moved = std::move(*cfg);
    receiver r = moved.subscribe();
    cfg->close();   // the moved-from one: the same settings
    int now = 0;
    EXPECT_TRUE(eventually([&] {
        now = open_descriptors();
        return now <= before + 1;
    })) << "before " << before << ", after " << now;   // no collection asked: close() let go, the copies held
    EXPECT_TRUE(r.closed());
    EXPECT_EQ(moved.get()->server.port, 1);
    moved.close();   // a second close: nothing
    EXPECT_TRUE(moved.subscribe().closed());
    EXPECT_EQ(cfg->get()->server.port, 1);
}

// A receiver does not keep the settings: once the program lets go of every
// copy and a collection finds the state gone, the versions end; a receiver
// kept alone sees closed(), a changed() waiting on another thread returns
// false, and the last version stays readable
TEST_F(Settings_Tests, AReceiverKeptAloneSeesTheSettingsEnd) {
    const string path = file("app.json", "{\"server\": {\"port\": 1}}");
    receiver r = subscribe_and_drop(path);
    waiter w(r);
    ASSERT_EQ(w.answer([] { sgcl::collector::force_collect(true); }), 0);
    EXPECT_TRUE(r.closed());
    ASSERT_TRUE(r.load());
    EXPECT_EQ(r.load()->server.port, 1);
    EXPECT_FALSE(r.changed().wait());   // closed: at once
}

// close() ends the versions too: a waiting changed() returns false, get()
// still answers the last snapshot, last_error() is unchanged, and a second
// close() does nothing
TEST_F(Settings_Tests, CloseEndsTheVersions) {
    const string path = file("app.json", "{\"server\": {\"port\": 1}}");
    app::options o;
    o.file = path;
    auto cfg = app::load(o);
    ASSERT_TRUE(cfg) << cfg.error().message();
    receiver r = cfg->subscribe();
    const auto before = cfg->get();
    {
        waiter w(r);
        cfg->close();
        ASSERT_EQ(w.answer([] {}), 0);
    }
    EXPECT_TRUE(r.closed());
    EXPECT_FALSE(r.changed().wait());   // closed: at once
    EXPECT_EQ(cfg->get(), before);      // the last snapshot, the same object
    EXPECT_EQ(cfg->get()->server.port, 1);
    EXPECT_FALSE(cfg->last_error());
    cfg->close();
    EXPECT_TRUE(r.closed());
    EXPECT_EQ(cfg->get(), before);
    // a receiver subscribed after the close: closed, the last value read
    receiver late = cfg->subscribe();
    EXPECT_TRUE(late.closed());
    EXPECT_EQ(late.load()->server.port, 1);
}
