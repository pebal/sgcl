//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Shared bits of the benchmarks: timing, CPU time, percentiles. Every
// benchmark takes its variant as the first argument, so one binary holds
// them all and they are built with the same flags.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/resource.h>
#endif

namespace bench {
    using Clock = std::chrono::steady_clock;

    inline double seconds_since(Clock::time_point t0) {
        return std::chrono::duration<double>(Clock::now() - t0).count();
    }

    // user + system time of the whole process: the collector's work shows
    // up here even though it runs on its own thread
    inline double cpu_seconds() {
#if defined(_WIN32)
        FILETIME c, e, k, u;
        ::GetProcessTimes(::GetCurrentProcess(), &c, &e, &k, &u);
        auto to_s = [](FILETIME t) { return ((uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime) * 1e-7; };
        return to_s(k) + to_s(u);
#else
        rusage r;
        ::getrusage(RUSAGE_SELF, &r);
        return r.ru_utime.tv_sec + r.ru_utime.tv_usec * 1e-6 + r.ru_stime.tv_sec + r.ru_stime.tv_usec * 1e-6;
#endif
    }

    inline unsigned hardware_threads() {
        auto n = std::thread::hardware_concurrency();
        return n ? n : 1;
    }

    // The end of a run that waits for an event (a message, a reply, a
    // peer): past `seconds` the run prints "<what> FAILED: no end within
    // N s" on stdout and stderr and ends with status 124, instead of
    // waiting forever (DESIGN 808). The seconds are SGCL_BENCH_DEADLINE's
    // when it is set, else 240: below compare.sh's cap of 300 s a run, so
    // that the program's own line says what it waited for. The watchdog
    // is a thread of plain data that touches nothing of the library; the
    // object's end (the run's) stops it.
    class Deadline {
    public:
        explicit Deadline(std::string what)
        : Deadline(std::move(what), default_seconds()) {
        }

        Deadline(std::string what, double seconds)
        : _what(std::move(what)), _seconds(seconds), _thread([this] { _watch(); }) {
        }

        Deadline(const Deadline&) = delete;
        Deadline& operator=(const Deadline&) = delete;

        ~Deadline() {
            {
                std::lock_guard g(_lock);
                _done = true;
            }
            _wake.notify_one();
            _thread.join();
        }

        static double default_seconds() {
            const char* e = std::getenv("SGCL_BENCH_DEADLINE");
            double s = e ? std::atof(e) : 0;
            return s > 0 ? s : 240;
        }

    private:
        void _watch() {
            std::unique_lock g(_lock);
            if (_wake.wait_for(g, std::chrono::duration<double>(_seconds), [this] { return _done; })) {
                return;
            }
            std::printf("%s FAILED: no end within %.0f s\n", _what.c_str(), _seconds);
            std::fflush(stdout);
            std::fprintf(stderr, "%s FAILED: no end within %.0f s\n", _what.c_str(), _seconds);
            std::_Exit(124);
        }

        std::string _what;
        double _seconds;
        std::mutex _lock;
        std::condition_variable _wake;
        bool _done = false;
        std::thread _thread;   // last: started once the fields it reads are made
    };

    inline bool has_variant(const char* name, std::initializer_list<const char*> known) {
        for (auto k : known) {
            if (!std::strcmp(name, k)) {
                return true;
            }
        }
        return false;
    }

    // Percentiles of a sample of nanoseconds, printed on one line.
    struct Percentiles {
        double p50, p90, p99, p999, p9999, max;
    };

    inline Percentiles percentiles(std::vector<uint32_t>& ns) {
        std::sort(ns.begin(), ns.end());
        auto at = [&](double q) { return ns.empty() ? 0.0 : double(ns[std::min(ns.size() - 1, size_t(q * ns.size()))]); };
        return {at(0.5), at(0.9), at(0.99), at(0.999), at(0.9999), ns.empty() ? 0.0 : double(ns.back())};
    }
}
