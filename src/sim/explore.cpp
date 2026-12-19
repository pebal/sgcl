//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sim::explore, sim::init and the scenarios (DESIGN 531, 609): many seeds,
// in this process or in worker processes (the program run again with
// SGCL_SIM_WORKER=<scenario> in its environment, its seeds handed out over
// its standard input one at a time, a result line per seed on its standard
// output), the first failure replayed and shrunk (ddmin, Zeller and
// Hildebrandt, over the fault ids that fired).
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/file.h>
#include <sgcl/sim/failure.h>
#include <sgcl/sim/options.h>
#include <sgcl/sim/run.h>
#include <sgcl/sim/world.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/sim/world_state.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/os.h>
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)
#include <sgcl/core/detail/park.h>
#include <src/sim/explore_test.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <poll.h>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sgcl::inline v1::sim::detail {
    constinit std::atomic<void (*)(int)> explore_wait_test_hook = {nullptr};
    constinit std::atomic<void (*)(int)> explore_worker_test_hook = {nullptr};

    std::vector<std::string> recorded_args;

    namespace {
        constinit const scenario* registry = nullptr;

        async::task<> call_scenario(void* f, world w) {
            return (*static_cast<scenario::test_type*>(f))(w);
        }

        std::string hex_of(std::string_view s) {
            if (s.empty()) {
                return "-";
            }
            std::string out;
            out.reserve(s.size() * 2);
            static constexpr char digits[] = "0123456789abcdef";
            for (unsigned char c : s) {
                out += digits[c >> 4];
                out += digits[c & 15];
            }
            return out;
        }

        bool text_of(std::string_view hex, std::string& out) {
            out.clear();
            if (hex == "-") {
                return true;
            }
            if (hex.size() % 2) {
                return false;
            }
            auto nibble = [](char c) -> int {
                return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            };
            for (size_t i = 0; i < hex.size(); i += 2) {
                const int a = nibble(hex[i]);
                const int b = nibble(hex[i + 1]);
                if (a < 0 || b < 0) {
                    return false;
                }
                out += char(a * 16 + b);
            }
            return true;
        }

        // The test's hook before a wait for a worker (explore_test.h)
        void before_wait(int site) {
            if (auto hook = explore_wait_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(site);
            }
        }

        std::vector<std::string_view> tokens(std::string_view line) {
            std::vector<std::string_view> t;
            size_t i = 0;
            while (i < line.size()) {
                while (i < line.size() && (line[i] == ' ' || line[i] == '\n' || line[i] == '\r')) {
                    ++i;
                }
                size_t j = i;
                while (j < line.size() && line[j] != ' ' && line[j] != '\n' && line[j] != '\r') {
                    ++j;
                }
                if (j > i) {
                    t.push_back(line.substr(i, j - i));
                }
                i = j;
            }
            return t;
        }

        std::string list_hex(const std::vector<std::string>& list) {
            if (list.empty()) {
                return "-";
            }
            std::string out;
            for (size_t i = 0; i < list.size(); ++i) {
                out += (i ? "," : "");
                out += hex_of(list[i]);
            }
            return out;
        }

        bool list_of(std::string_view text, std::vector<std::string>& out) {
            out.clear();
            if (text == "-") {
                return true;
            }
            while (!text.empty()) {
                const size_t comma = text.find(',');
                std::string item;
                if (!text_of(text.substr(0, comma), item)) {
                    return false;
                }
                out.push_back(std::move(item));
                text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
            }
            return true;
        }

        uint64_t number(std::string_view t) {
            return std::strtoull(std::string(t).c_str(), nullptr, 10);
        }

        int64_t signed_number(std::string_view t) {
            return std::strtoll(std::string(t).c_str(), nullptr, 10);
        }

        double real(std::string_view t) {
            return std::strtod(std::string(t).c_str(), nullptr);
        }

        std::string real_text(double v) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%a", v);
            return buf;
        }

        // The options as a worker process reads them: one line of tokens
        std::string encode(const options& o) {
            std::string s = "O";
            auto add = [&](const std::string& t) {
                s += ' ';
                s += t;
            };
            add(std::to_string(int(o.order)));
            add(std::to_string(o.pct_depth));
            add(std::to_string(o.time_limit.nanoseconds()));
            add(std::to_string(o.step_limit));
            add(std::to_string(o.step_wall_limit.nanoseconds()));
            add(std::to_string(static_cast<uint32_t>(o.faults)));
            add(std::to_string(int(o.swarm)));
            add(real_text(o.site_activation));
            add(real_text(o.site_rate));
            std::vector<std::string> allow;
            for (auto& a : o.allow) {
                allow.push_back(std::string(a.as_string_view()));
            }
            add(list_hex(allow));
            add(std::to_string(o.link.latency.nanoseconds()));
            add(std::to_string(o.link.jitter.nanoseconds()));
            add(std::to_string(o.link.bandwidth));
            add(real_text(o.link.loss));
            add(real_text(o.link.duplicate));
            add(real_text(o.link.reorder));
            add(std::to_string(o.link.reorder_delay.nanoseconds()));
            const auto& d = o.disk;
            add(std::to_string(d.seed));
            add(std::to_string(d.capacity));
            add(std::to_string(d.sector));
            add(std::to_string(d.latency.nanoseconds()));
            add(std::to_string(d.jitter.nanoseconds()));
            add(real_text(d.slow));
            add(std::to_string(d.slow_latency.nanoseconds()));
            add(real_text(d.read_error));
            add(real_text(d.write_error));
            add(real_text(d.sync_error));
            add(real_text(d.corruption));
            add(real_text(d.torn));
            add(std::to_string(int(d.reorder)));
            add(std::to_string(int(d.any_namespace_order)));
            add(std::to_string(o.start.unix_nano()));
            add(std::to_string(o.workers));
            add(std::to_string(int(o.trace)));
            add(hex_of(o.trace_dir.as_string_view()));
            add(std::to_string(int(o.check_determinism)));
            return s;
        }

        duration ns(std::string_view t) {
            return duration(std::chrono::nanoseconds(signed_number(t)));
        }

        bool decode(std::string_view line, options& o) {
            auto t = tokens(line);
            if (t.size() != 37 || t[0] != "O") {
                return false;
            }
            size_t i = 1;
            o.order = schedule(number(t[i++]));
            o.pct_depth = unsigned(number(t[i++]));
            o.time_limit = ns(t[i++]);
            o.step_limit = number(t[i++]);
            o.step_wall_limit = ns(t[i++]);
            o.faults = fault(uint32_t(number(t[i++])));
            o.swarm = number(t[i++]) != 0;
            o.site_activation = real(t[i++]);
            o.site_rate = real(t[i++]);
            std::vector<std::string> allow;
            if (!list_of(t[i++], allow)) {
                return false;
            }
            o.allow.clear();
            for (auto& a : allow) {
                o.allow.push_back(string(a));
            }
            o.link.latency = ns(t[i++]);
            o.link.jitter = ns(t[i++]);
            o.link.bandwidth = number(t[i++]);
            o.link.loss = real(t[i++]);
            o.link.duplicate = real(t[i++]);
            o.link.reorder = real(t[i++]);
            o.link.reorder_delay = ns(t[i++]);
            auto& d = o.disk;
            d.seed = number(t[i++]);
            d.capacity = number(t[i++]);
            d.sector = size_t(number(t[i++]));
            d.latency = ns(t[i++]);
            d.jitter = ns(t[i++]);
            d.slow = real(t[i++]);
            d.slow_latency = ns(t[i++]);
            d.read_error = real(t[i++]);
            d.write_error = real(t[i++]);
            d.sync_error = real(t[i++]);
            d.corruption = real(t[i++]);
            d.torn = real(t[i++]);
            d.reorder = number(t[i++]) != 0;
            d.any_namespace_order = number(t[i++]) != 0;
            o.start = time::datetime::from_unix_nano(signed_number(t[i++]), time::zone::utc());
            o.workers = unsigned(number(t[i++]));
            o.trace = trace_level(number(t[i++]));
            std::string dir;
            if (!text_of(t[i++], dir)) {
                return false;
            }
            o.trace_dir = string(dir);
            o.check_determinism = number(t[i++]) != 0;
            return true;
        }

        std::string result_line(uint64_t seed, const RunResult& r) {
            std::string s = "R " + std::to_string(seed);
            if (r.ok) {
                s += " ok " + std::to_string(r.sum.steps) + " " + std::to_string(r.sum.elapsed.nanoseconds()) + " " + std::to_string(r.hash) + " ";
                std::vector<std::string> names;
                for (auto& [name, reached] : r.sometimes) {
                    names.push_back(name + (reached ? "\x01" : "\x02"));
                }
                s += list_hex(r.fired) + " " + list_hex(names);
            } else {
                s += std::string(" fail ") + kind_name(r.failed.kind) + " " + std::to_string(r.failed.step) + " " + std::to_string(r.failed.at) + " " + std::to_string(r.hash) + " " +
                     hex_of(r.failed.signature) + " " + list_hex(r.fired) + " " + hex_of(r.trace_path);
            }
            return s;
        }

        bool parse_result(std::string_view line, uint64_t& seed, RunResult& r) {
            auto t = tokens(line);
            if (t.size() < 4 || t[0] != "R") {
                return false;
            }
            seed = number(t[1]);
            r = RunResult();
            if (t[2] == "ok" && t.size() == 8) {
                r.ok = true;
                r.sum.steps = number(t[3]);
                r.sum.elapsed = ns(t[4]);
                r.hash = number(t[5]);
                r.sum.trace_hash = r.hash;
                if (!list_of(t[6], r.fired)) {
                    return false;
                }
                r.sum.faults = r.fired.size();
                std::vector<std::string> names;
                if (!list_of(t[7], names)) {
                    return false;
                }
                for (auto& n : names) {
                    if (n.empty()) {
                        continue;
                    }
                    const bool reached = n.back() == '\x01';
                    n.pop_back();
                    r.sometimes[n] = reached;
                    if (reached) {
                        r.sum.reached.push_back(string(n));
                    }
                }
                return true;
            }
            if (t[2] == "fail" && t.size() >= 8) {
                r.ok = false;
                r.failed.failed = true;
                if (!kind_of(t[3], r.failed.kind)) {
                    return false;
                }
                r.failed.step = number(t[4]);
                r.failed.at = signed_number(t[5]);
                r.hash = number(t[6]);
                if (!text_of(t[7], r.failed.signature)) {
                    return false;
                }
                if (t.size() > 8 && !list_of(t[8], r.fired)) {
                    return false;
                }
                if (t.size() > 9 && !text_of(t[9], r.trace_path)) {
                    return false;
                }
                return true;
            }
            return false;
        }

        // A seed's options: one in four with schedule::pct (depth 2 to 4)
        options seed_options(const explore_options& o, uint64_t seed) {
            options s = o.run;
            if (o.mix_schedules && seed % 4 == 3 && s.order == schedule::random) {
                s.order = schedule::pct;
                s.pct_depth = 2 + unsigned(mix(seed ^ 0x706374) % 3);
            }
            return s;
        }

        // What runs a seed: this process, or a worker process
        class Runner {
        public:
            virtual ~Runner() = default;
            virtual RunResult run(uint64_t seed, const options& o, const std::vector<std::string>* allow, bool keep) = 0;
            virtual Replay how() const noexcept = 0;
        };

        class InProcess final : public Runner {
        public:
            InProcess(TestCall call, void* test, const char* scenario) noexcept
            : _call(call), _test(test), _scenario(scenario) {
            }

            Replay how() const noexcept override {
                return Replay::explore;
            }

            RunResult run(uint64_t seed, const options& o, const std::vector<std::string>* allow, bool keep) override {
                return run_raw(seed, _call, _test, o, _scenario, allow, keep);
            }

        private:
            TestCall _call;
            void* _test;
            const char* _scenario;
        };

        string program_path() {
            std::string exe = recorded_args.empty() ? std::string() : recorded_args[0];
            if (auto e = io::executable()) {
                exe = e->str();
            }
            return string(exe);
        }

        vector<string> program_args() {
            vector<string> args;
            for (size_t i = 1; i < recorded_args.size(); ++i) {
                args.push_back(string(recorded_args[i]));
            }
            return args;
        }

        // A worker process: the program again, its seeds over a pipe. On a
        // stack, or a managed object (it holds handles); finish() before
        // it is let go of, which waits for the process
        class Child {
        public:
            Child(const scenario& s, const options& o)
            : _cmd(program_path(), program_args()) {
                vector<pair<string, string>> env = io::environ();
                bool hash_seed = false;
                for (auto& [k, v] : env) {
                    hash_seed = hash_seed || k.as_string_view() == "SGCL_HASH_SEED";
                }
                env.push_back(pair<string, string>(string("SGCL_SIM_WORKER"), string(s.name())));
                if (!hash_seed) {
                    env.push_back(pair<string, string>(string("SGCL_HASH_SEED"), string(WorkerHashKey)));   // the same hash key in every worker: the same iteration orders
                }
                _cmd.env = env;
                _cmd.err = io::stderr.file();
                auto in = _cmd.stdin_pipe();
                auto out = _cmd.stdout_pipe();
                if (!in || !out || !_cmd.start()) {
                    return;
                }
                _in = *in;
                _out = *out;
                _ok = write_line(encode(o));
            }

            ~Child() {
                // rules-lint: ok E7: a Child copies nothing (its stdin and stdout are pipes this side holds, its stderr a file), so command::wait spawns no task for the copies, the one rethrow on its way (DESIGN 1151)
                finish();
            }

            bool ok() const noexcept {
                return _ok;
            }

            int out_fd() const noexcept {
                return _out.fd();
            }

            bool write_line(const std::string& line) {
                std::string l = line + "\n";
                size_t done = 0;
                while (done < l.size()) {
                    const ssize_t n = ::write(_in.fd(), l.data() + done, sgcl::detail::os::io_count(l.size() - done));
                    if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
                        if (errno == EAGAIN) {
                            // the worker reads its pipe when it can: a wait for
                            // another process, parked (RULES 3.15a, DESIGN 598)
                            struct pollfd p = {_in.fd(), POLLOUT, 0};
                            before_wait(0);
                            sgcl::detail::parked([&] { (void)::poll(&p, 1, 100); });
                        }
                        continue;
                    }
                    if (n <= 0) {
                        _ok = false;
                        return false;
                    }
                    done += size_t(n);
                }
                return true;
            }

            // A line read, when there is one whole (false at the end)
            bool take_line(std::string& line) {
                for (;;) {
                    if (auto nl = _buffer.find('\n'); nl != std::string::npos) {
                        line = _buffer.substr(0, nl);
                        _buffer.erase(0, nl + 1);
                        return true;
                    }
                    char buf[4096];
                    const ssize_t n = ::read(_out.fd(), buf, sizeof buf);
                    if (n < 0 && errno == EINTR) {
                        continue;
                    }
                    if (n < 0 && errno == EAGAIN) {
                        // the worker's answer, a seed's run away: parked (RULES
                        // 3.15a, DESIGN 598)
                        struct pollfd p = {_out.fd(), POLLIN, 0};
                        before_wait(1);
                        sgcl::detail::parked([&] { (void)::poll(&p, 1, 200); });
                        continue;
                    }
                    if (n <= 0) {
                        return false;
                    }
                    _buffer.append(buf, size_t(n));
                }
            }

            RunResult run(uint64_t seed, const options& o, const std::vector<std::string>* allow, bool keep) {
                RunResult r;
                std::string line = "S " + std::to_string(seed) + " " + std::to_string(int(o.order)) + " " + std::to_string(o.pct_depth) + " " +
                                   (allow ? (allow->empty() ? std::string("*") : list_hex(*allow)) : std::string("-")) + " " + (keep ? "1" : "0") + " 1";   // a replay: once
                std::string answer;
                uint64_t got = 0;
                if (!write_line(line) || !take_line(answer) || !parse_result(answer, got, r) || got != seed) {
                    r = RunResult();
                    r.failed.failed = true;
                    r.failed.kind = failure_kind::stuck;
                    r.failed.signature = "the worker process ended without the seed's result (a signal, the watchdog)";
                    _ok = false;
                }
                return r;
            }

            void finish() {
                if (!_finished) {
                    _finished = true;
                    if (_in) {
                        (void)_in.close();
                    }
                    if (_cmd.process) {
                        if (!_ok) {
                            (void)_cmd.process.kill();
                        }
                        (void)_cmd.wait();
                    }
                }
            }

        private:
            io::command _cmd;
            io::file _in;
            io::file _out;
            std::string _buffer;   // plain: a worker process's reply read so far, a line at a time (the explorer's, the simulation variant only) (DESIGN 886)
            bool _ok = false;
            bool _finished = false;
        };

        class InChild final : public Runner {
        public:
            InChild(const scenario& s, const options& o)
            : _s(s), _o(o) {
            }

            Replay how() const noexcept override {
                return Replay::explore_processes;
            }

            RunResult run(uint64_t seed, const options& o, const std::vector<std::string>* allow, bool keep) override {
                Child c(_s, _o);   // a fresh process for each: the cross-process check of a replay
                if (!c.ok()) {
                    RunResult r;
                    r.failed.failed = true;
                    r.failed.kind = failure_kind::escape;
                    r.failed.signature = "a worker process could not be started";
                    return r;
                }
                return c.run(seed, o, allow, keep);
            }

        private:
            const scenario& _s;
            options _o;
        };

        bool same_failure(const RunResult& a, const RunResult& b) {
            return !a.ok && !b.ok && a.failed.kind == b.failed.kind && a.failed.signature == b.failed.signature;
        }

        // ddmin over the fault ids: the smallest list found, within the
        // budget of runs, that fails the same way
        std::vector<std::string> shrink(Runner& r, uint64_t seed, const options& o, const RunResult& failed, size_t budget) {
            std::vector<std::string> f = failed.fired;
            size_t runs = 0;
            auto fails = [&](const std::vector<std::string>& subset) {
                ++runs;
                RunResult t = r.run(seed, o, &subset, false);
                return same_failure(t, failed);
            };
            if (f.empty()) {
                return f;
            }
            if (fails(std::vector<std::string>())) {
                return {};
            }
            size_t n = 2;
            while (f.size() >= 2 && runs < budget) {
                const size_t chunk = (f.size() + n - 1) / n;
                bool found = false;
                for (size_t start = 0; start < f.size() && runs < budget; start += chunk) {
                    std::vector<std::string> part(f.begin() + ptrdiff_t(start), f.begin() + ptrdiff_t(std::min(f.size(), start + chunk)));
                    if (fails(part)) {
                        f = std::move(part);
                        n = 2;
                        found = true;
                        break;
                    }
                }
                if (!found && n > 2) {
                    for (size_t start = 0; start < f.size() && runs < budget; start += chunk) {
                        std::vector<std::string> rest(f.begin(), f.begin() + ptrdiff_t(start));
                        rest.insert(rest.end(), f.begin() + ptrdiff_t(std::min(f.size(), start + chunk)), f.end());
                        if (fails(rest)) {
                            f = std::move(rest);
                            n = std::max<size_t>(n - 1, 2);
                            found = true;
                            break;
                        }
                    }
                }
                if (!found) {
                    if (n >= f.size()) {
                        break;
                    }
                    n = std::min(n * 2, f.size());
                }
            }
            return f;
        }

        // A failure found: checked against its replay (in a fresh process
        // when the seeds ran in processes), shrunk, and run once more with
        // the faults it needs and its trace written
        expected<explore_summary, failure> report(Runner& replayer, uint64_t seed, const options& o, RunResult failed, const explore_options& e, const char* scenario) {
            RunResult again = replayer.run(seed, o, nullptr, false);
            if (again.hash != failed.hash && failed.hash != 0 && again.hash != 0) {
                RunResult n = failed;
                n.failed.kind = failure_kind::nondeterminism;
                char buf[128];
                std::snprintf(buf, sizeof buf, "the replay of the failed seed gave the trace hash %016" PRIx64 ", the run %016" PRIx64, again.hash, failed.hash);
                n.failed.signature = buf;
                return unexpected<failure>(make_failure(n, seed, scenario, replayer.how()));
            }
            std::vector<std::string> needed = failed.fired;
            if (e.shrink && !failed.fired.empty() && failed.failed.kind != failure_kind::stuck && failed.failed.kind != failure_kind::blocking_wait) {
                needed = shrink(replayer, seed, o, failed, e.shrink_runs);
            }
            RunResult final = replayer.run(seed, o, &needed, o.trace != trace_level::off);
            if (same_failure(final, failed)) {
                failed.trace_path = final.trace_path;
                failed.fired = needed;
                failed.failed.step = final.failed.step;
                failed.failed.at = final.failed.at;
            }
            return unexpected<failure>(make_failure(failed, seed, scenario, replayer.how()));
        }

        options with_environment(const options& given) {
            options o = given;
            if (const char* a = std::getenv("SGCL_SIM_ALLOW"); a && *a) {
                o.allow.clear();
                std::vector<std::string> ids;
                std::string_view s(a);
                while (!s.empty()) {
                    const size_t comma = s.find(',');
                    if (comma != 0) {
                        o.allow.push_back(string(s.substr(0, comma)));
                    }
                    s = comma == std::string_view::npos ? std::string_view() : s.substr(comma + 1);
                }
            }
            if (const char* t = std::getenv("SGCL_SIM_TRACE"); t && std::string_view(t) == "full") {
                o.trace = trace_level::full;
            }
            return o;
        }

        void add_up(explore_summary& sum, std::map<std::string, bool>& seen, const RunResult& r) {
            ++sum.seeds;
            sum.steps += r.sum.steps;
            sum.faults += r.fired.size();
            for (auto& [name, reached] : r.sometimes) {
                seen[name] = seen[name] || reached;
            }
        }

        void finish_summary(explore_summary& sum, const std::map<std::string, bool>& seen, std::chrono::steady_clock::time_point began) {
            for (auto& [name, reached] : seen) {
                if (!reached) {
                    sum.never_reached.push_back(string(name));
                }
            }
            sum.wall = duration(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began));
        }

        // SGCL_SIM_SEED=<n>: that seed alone, its trace written
        bool one_seed(uint64_t& seed) {
            const char* s = std::getenv("SGCL_SIM_SEED");
            if (!s || !*s) {
                return false;
            }
            seed = std::strtoull(s, nullptr, 0);
            return true;
        }

        expected<explore_summary, failure> explore_with(Runner& runner, Runner& replayer, const explore_options& given, const char* scenario) {
            explore_options e = given;
            e.run = with_environment(given.run);
            const auto began = std::chrono::steady_clock::now();
            explore_summary sum;
            std::map<std::string, bool> seen;
            if (uint64_t seed; one_seed(seed)) {
                const options o = seed_options(e, seed);
                RunResult r = runner.run(seed, o, nullptr, true);
                if (!r.ok) {
                    return unexpected<failure>(make_failure(r, seed, scenario, replayer.how()));
                }
                add_up(sum, seen, r);
                finish_summary(sum, seen, began);
                return sum;
            }
            for (size_t i = 0; i < e.seeds; ++i) {
                const uint64_t seed = e.first_seed + i;
                const options o = seed_options(e, seed);
                RunResult r = runner.run(seed, o, nullptr, o.trace == trace_level::full);
                if (r.ok && (i == 0 || i % 100 == 0 || o.check_determinism)) {
                    RunResult again = runner.run(seed, o, nullptr, false);
                    if (again.hash != r.hash) {
                        RunResult n = r;
                        n.ok = false;
                        n.failed.failed = true;
                        n.failed.kind = failure_kind::nondeterminism;
                        char buf[128];
                        std::snprintf(buf, sizeof buf, "the same seed gave the trace hashes %016" PRIx64 " and %016" PRIx64, r.hash, again.hash);
                        n.failed.signature = buf;
                        return unexpected<failure>(make_failure(n, seed, scenario, replayer.how()));
                    }
                }
                if (!r.ok) {
                    return report(replayer, seed, o, std::move(r), e, scenario);
                }
                add_up(sum, seen, r);
                if (e.wall_limit > duration::zero() && std::chrono::steady_clock::now() - began >= std::chrono::nanoseconds(e.wall_limit.nanoseconds())) {
                    break;
                }
            }
            finish_summary(sum, seen, began);
            return sum;
        }

        // The seeds over N worker processes: each takes the next seed when
        // it is done with one, so the load balances itself; the first
        // failure stops the handing out
        expected<explore_summary, failure> explore_processes(const scenario& s, const explore_options& given) {
            explore_options e = given;
            e.run = with_environment(given.run);
            InChild replayer(s, e.run);
            if (uint64_t seed; one_seed(seed)) {
                auto f = s.test();
                InProcess own(&call_scenario, &f, s.name());
                return explore_with(own, replayer, given, s.name());
            }
            const auto began = std::chrono::steady_clock::now();
            vector<tracked_ptr<Child>> children;
            struct FinishAll {
                vector<tracked_ptr<Child>>& c;
                ~FinishAll() {
                    for (auto& child : c) {
                        // rules-lint: ok E7: a Child copies nothing (its stdin and stdout are pipes this side holds, its stderr a file), so command::wait spawns no task for the copies, the one rethrow on its way (DESIGN 1151)
                        child->finish();
                    }
                }
            } finish_all{children};
            for (unsigned i = 0; i < e.workers; ++i) {
                tracked_ptr<Child> c = make_tracked<Child>(s, e.run);
                if (c->ok()) {
                    children.push_back(c);
                } else {
                    c->finish();
                }
            }
            if (children.empty()) {
                RunResult r;
                r.failed.failed = true;
                r.failed.kind = failure_kind::escape;
                r.failed.signature = "no worker process could be started";
                return unexpected<failure>(make_failure(r, e.first_seed, s.name(), Replay::explore_processes));
            }
            explore_summary sum;
            std::map<std::string, bool> seen;
            std::vector<int64_t> busy(children.size(), -1);   // the seed each child runs, -1 none
            size_t next = 0;
            bool stopped = false;
            bool have_failure = false;
            uint64_t failed_seed = 0;
            RunResult failed;
            auto hand = [&](size_t k) {
                if (stopped || next >= e.seeds) {
                    return;
                }
                if (e.wall_limit > duration::zero() && std::chrono::steady_clock::now() - began >= std::chrono::nanoseconds(e.wall_limit.nanoseconds())) {
                    stopped = true;
                    return;
                }
                const size_t i = next++;
                const uint64_t seed = e.first_seed + i;
                const options o = seed_options(e, seed);
                const bool twice = i == 0 || i % 100 == 0 || o.check_determinism;   // as in one process: the first seed, every hundredth
                std::string line = "S " + std::to_string(seed) + " " + std::to_string(int(o.order)) + " " + std::to_string(o.pct_depth) + " - " + (o.trace == trace_level::full ? "1" : "0") + (twice ? " 2" : " 1");
                if (children[k]->write_line(line)) {
                    busy[k] = int64_t(seed);
                }
            };
            for (size_t k = 0; k < children.size(); ++k) {
                hand(k);
            }
            for (;;) {
                std::vector<struct pollfd> fds;
                std::vector<size_t> who;
                for (size_t k = 0; k < children.size(); ++k) {
                    if (busy[k] >= 0) {
                        fds.push_back(pollfd{children[k]->out_fd(), POLLIN, 0});
                        who.push_back(k);
                    }
                }
                if (fds.empty()) {
                    break;
                }
                // the workers' answers: parked for the wait (RULES 3.15a,
                // DESIGN 598), the result and its errno taken inside
                int polled = 0;
                int poll_errno = 0;
                before_wait(2);
                sgcl::detail::parked([&] {
                    polled = ::poll(fds.data(), nfds_t(fds.size()), 200);
                    poll_errno = errno;
                });
                if (polled < 0 && poll_errno != EINTR) {
                    break;
                }
                for (size_t j = 0; j < fds.size(); ++j) {
                    if (!(fds[j].revents & (POLLIN | POLLHUP | POLLERR))) {
                        continue;
                    }
                    const size_t k = who[j];
                    std::string line;
                    RunResult r;
                    uint64_t seed = 0;
                    const uint64_t expected_seed = uint64_t(busy[k]);
                    busy[k] = -1;
                    if (!children[k]->take_line(line) || !parse_result(line, seed, r) || seed != expected_seed) {
                        r = RunResult();
                        r.failed.failed = true;
                        r.failed.kind = failure_kind::stuck;
                        r.failed.signature = "the worker process ended without the seed's result (a signal, the watchdog)";
                        seed = expected_seed;
                    }
                    if (!r.ok) {
                        if (!have_failure || seed < failed_seed) {
                            have_failure = true;
                            failed_seed = seed;
                            failed = std::move(r);
                        }
                        stopped = true;
                        continue;
                    }
                    add_up(sum, seen, r);
                    hand(k);
                }
            }
            for (auto& c : children) {
                c->finish();
            }
            if (have_failure) {
                if (failed.failed.kind == failure_kind::nondeterminism) {
                    return unexpected<failure>(make_failure(failed, failed_seed, s.name(), Replay::explore_processes));
                }
                return report(replayer, failed_seed, seed_options(e, failed_seed), std::move(failed), e, s.name());
            }
            finish_summary(sum, seen, began);
            return sum;
        }

        // A line of the parent's, whole at any length: the options carry the
        // allow list of a run, a seed's line that of a replay (the fault ids a
        // failure fired, hex-encoded), either past any fixed buffer. A buffer
        // of 64 KB cut them: the options were refused, and the pieces of a
        // seed's line were skipped as lines that do not read, the parent then
        // waiting for an answer that never came. Each read of the pipe waits
        // for the parent, parked (RULES 3.15a, DESIGN 598): the collector
        // reads the worker's stack only down to the pointer it publishes, so
        // what the last seed's run left lower keeps nothing while the worker
        // waits for its next line. `buf` and `got` lie in this frame, above
        // that pointer. False at the end of the input
        bool read_line(std::string& line) {
            line.clear();
            char buf[4096];
            for (;;) {
                char* got = nullptr;
                sgcl::detail::parked([&] { got = std::fgets(buf, sizeof buf, stdin); });
                if (!got) {
                    break;
                }
                line += buf;
                if (!line.empty() && line.back() == '\n') {
                    return true;
                }
            }
            return !line.empty();
        }

        // The answer to the parent: the line into the pipe, parked as the
        // read is, since a full pipe waits for the parent's read
        void write_answer(const std::string& line) {
            const char* text = line.c_str();
            sgcl::detail::parked([&] {
                std::fputs(text, stdout);
                std::fflush(stdout);
            });
        }

        // One seed's line run: its answer, or empty for a line that does not
        // read. A frame of its own below work()'s, so that the words the run
        // left (the world, its machines, its buffers) lie in the dead stack
        // clear_dead_stack zeroes before the next wait (RULES 3.15a)
        SGCL_NOINLINE std::string run_line(const std::string& buf, const options& o, scenario::test_type test, const char* name) {
            auto t = tokens(buf);
            if (t.size() != 7 || t[0] != "S") {
                return {};
            }
            const uint64_t seed = number(t[1]);
            options run = o;
            run.order = schedule(number(t[2]));
            run.pct_depth = unsigned(number(t[3]));
            std::vector<std::string> allow;
            const bool limited = t[4] != "-";
            if (limited && t[4] != "*" && !list_of(t[4], allow)) {
                return {};
            }
            worker_seed = seed;
            RunResult r = run_raw(seed, &call_scenario, &test, run, name, limited ? &allow : nullptr, t[5] == "1");
            if (r.ok && t[6] == "2") {
                // the same seed twice in this process, as explore does in one
                RunResult again = run_raw(seed, &call_scenario, &test, run, name, limited ? &allow : nullptr, false);
                if (again.hash != r.hash) {
                    char sig[128];
                    std::snprintf(sig, sizeof sig, "the same seed gave the trace hashes %016" PRIx64 " and %016" PRIx64, r.hash, again.hash);
                    r.ok = false;
                    r.failed.failed = true;
                    r.failed.kind = failure_kind::nondeterminism;
                    r.failed.signature = sig;
                }
            }
            return result_line(seed, r) + "\n";
        }

        // A worker process: its scenario's seeds, as the parent hands them out
        [[noreturn]] void work(const scenario& s) {
            worker_mode = true;
            const uintptr_t floor = async::detail::dead_stack_floor();
            std::string buf;
            options o;
            if (!read_line(buf) || !decode(buf, o)) {
                std::fprintf(stderr, "sim: a worker process got no options\n");
                std::exit(2);
            }
            const auto test = s.test();
            int answered = 0;
            for (;;) {
                if (auto hook = explore_worker_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook(answered);
                }
                async::detail::clear_dead_stack(floor);   // what the last run left below this frame
                if (!read_line(buf)) {
                    break;
                }
                const std::string line = run_line(buf, o, test, s.name());
                if (!line.empty()) {
                    write_answer(line);
                    ++answered;
                }
            }
            std::exit(0);
        }
    }

    const scenario* find_scenario(std::string_view name) noexcept {
        for (const scenario* s = registry; s; s = WorldAccess::next(*s)) {
            if (name == s->name()) {
                return s;
            }
        }
        return nullptr;
    }

    expected<explore_summary, failure> explore_in_process(TestCall call, void* test, const explore_options& o, const char* scenario) {
        InProcess here(call, test, scenario);
        return explore_with(here, here, o, scenario);
    }
}

namespace sgcl::inline v1::sim {
    scenario::scenario(const char* name, test_type test) noexcept
    : _name(name)
    , _test(test) {
        detail::WorldAccess::link(*this, detail::registry);
        detail::registry = this;
    }

    expected<explore_summary, failure> explore(const scenario& s, const explore_options& o) {
        if (o.workers <= 1) {
            auto test = s.test();
            return detail::explore_in_process(&detail::call_scenario, &test, o, s.name());
        }
        return detail::explore_processes(s, o);
    }

    void init(int argc, char** argv) {
        detail::recorded_args.clear();
        for (int i = 0; i < argc; ++i) {
            detail::recorded_args.emplace_back(argv[i] ? argv[i] : "");
        }
        if (const char* name = std::getenv("SGCL_SIM_WORKER"); name && *name) {
            const scenario* s = detail::find_scenario(name);
            if (!s) {
                std::fprintf(stderr, "sim: a worker process for the scenario \"%s\", which this program does not register\n", name);
                std::exit(2);
            }
            detail::work(*s);
        }
    }
}
