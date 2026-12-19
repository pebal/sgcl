#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_sim.py (DESIGN 609, 1461, 1585).

A scratch tree of sgcl/ and src/ whose files hold, for every alternative of
the tool's pattern (the clocks, the entropy, the process id, the host name,
the user's identity, the network interfaces, the home directory, the
configuration files of the system and its secret store), a read it must
report and the same read routed, in the #else branch
of an `#if SGCL_SIMULATION`, which it must pass over; beside them the forms
that are no read (a member, another name, a comment) and the places the tool
does not read (the engine's directories, a file of the allow-list, a file
that is no .h or .cpp). A line the tool must report ends in `// FINDING`
(a comment, which the scan does not read as code). Then:

  tree         the run over the whole scratch tree: exactly the marked lines, status 1
  each         every alternative of the pattern has a reported and a routed line
  class        a finding names its class and the library's function that reads the run's
  clean        a tree of routed reads alone: 0 findings, status 0
  allowed      an allow-list entry of a file allows that file's reads (src/io/system.cpp's clocks);
               an entry with a pattern (src/io/os.cpp, src/net/imap/maildir.cpp, src/net/detail/run_hostname.cpp,
               src/io/user.cpp, src/net/interface.cpp, src/crypto/x509.cpp) allows only the reads it names:
               the host name, the accounts, the interfaces, the roots' files there pass, another read beside
               them is reported
  tip          the run over this tree: 0 findings, status 0

  tests/tools/lint_sim_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

# Every alternative of the pattern: a read it must report (the first line of
# the pair) and the same read routed (the second, in an #else branch)
READS = [
    ("system_clock", "auto t = std::chrono::system_clock::now();"),
    ("steady_clock", "auto t = std::chrono::steady_clock::now();"),
    ("high_resolution_clock", "auto t = std::chrono::high_resolution_clock::now();"),
    ("file_clock", "auto t = std::chrono::file_clock::now();"),
    ("utc_clock", "auto t = std::chrono::utc_clock::now();"),
    ("clock_gettime", "::clock_gettime(CLOCK_REALTIME, &ts);"),
    ("gettimeofday", "::gettimeofday(&tv, nullptr);"),
    ("mach_absolute_time", "uint64_t t = mach_absolute_time();"),
    ("mach_continuous_time", "uint64_t t = mach_continuous_time();"),
    ("gethrtime", "hrtime_t t = gethrtime();"),
    ("std_time", "auto t = std::time(nullptr);"),
    ("time_nullptr", "auto t = ::time(nullptr);"),
    ("time_NULL", "auto t = time(NULL);"),
    ("time_0", "auto t = time(0);"),
    ("time_address", "time(&t);"),
    ("ftime", "ftime(&tb);"),
    ("getpid", "int p = ::getpid();"),
    ("getppid", "int p = getppid();"),
    ("random_device", "std::random_device rd;"),
    ("getentropy", "getentropy(buf, 32);"),
    ("getrandom", "getrandom(buf, 32, 0);"),
    ("arc4random", "uint32_t r = arc4random_uniform(6);"),
    ("rand", "int r = std::rand();"),
    ("srand", "srand(7);"),
    ("QueryPerformanceCounter", "QueryPerformanceCounter(&c);"),
    ("GetSystemTime", "GetSystemTimeAsFileTime(&ft);"),
    ("GetTickCount", "uint64_t t = GetTickCount64();"),
    ("GetCurrentProcessId", "DWORD p = GetCurrentProcessId();"),
    ("BCryptGenRandom", "BCryptGenRandom(nullptr, buf, 32, 2);"),
    ("RtlGenRandom", "RtlGenRandom(buf, 32);"),
    # the host name (DESIGN 1461)
    ("gethostname", "::gethostname(name, sizeof name - 1);"),
    ("GetComputerName", "GetComputerNameExW(ComputerNameDnsHostname, buf, &n);"),
    ("nodename", "std::string n = u.nodename;"),
    ("KERN_HOSTNAME", "int mib[2] = {CTL_KERN, KERN_HOSTNAME};"),
    ("kern_hostname", "sysctlbyname(\"kern.hostname\", buf, &n, nullptr, 0);"),
    # the user's identity (DESIGN 1585)
    ("getuid", "uid_t u = ::getuid();"),
    ("geteuid", "uid_t u = geteuid();"),
    ("getgid", "gid_t g = ::getgid();"),
    ("getegid", "gid_t g = getegid();"),
    ("getgroups", "int n = ::getgroups(0, nullptr);"),
    ("getgrouplist", "::getgrouplist(name, gid, list, &n);"),
    ("getpwuid", "passwd* pw = ::getpwuid(u);"),
    ("getpwnam_r", "::getpwnam_r(name, &pw, buf, size, &out);"),
    ("getpwent", "passwd* e = getpwent();"),
    ("getgrgid", "group* gr = ::getgrgid(g);"),
    ("getgrnam_r", "::getgrnam_r(name, &gr, buf, size, &out);"),
    ("getgrent", "group* e = getgrent();"),
    ("getlogin", "const char* l = getlogin();"),
    ("getpeereid", "::getpeereid(fd, &u, &g);"),
    ("SO_PEERCRED", "::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &len);"),
    ("LOCAL_PEERCRED", "::getsockopt(fd, SOL_LOCAL, LOCAL_PEERCRED, &x, &len);"),
    ("GetUserName", "GetUserNameW(buf, &n);"),
    ("GetTokenInformation", "GetTokenInformation(token, TokenUser, buf, size, &n);"),
    # the network interfaces
    ("getifaddrs", "::getifaddrs(&list);"),
    ("freeifaddrs", "freeifaddrs(list);"),
    ("if_nametoindex", "unsigned i = ::if_nametoindex(name);"),
    ("if_indextoname", "::if_indextoname(i, buf);"),
    ("if_nameindex", "auto* all = if_nameindex();"),
    ("GetAdaptersAddresses", "GetAdaptersAddresses(AF_UNSPEC, 0, nullptr, list, &size);"),
    # the home directory
    ("getenv_HOME", "const char* h = ::getenv(\"HOME\");"),
    ("getenv_USER", "const char* u = std::getenv(\"USER\");"),
    ("getenv_LOGNAME", "const char* l = ::getenv(\"LOGNAME\");"),
    ("getenv_USERPROFILE", "const char* p = ::getenv( \"USERPROFILE\");"),
    ("CS_DARWIN_USER", "::confstr(_CS_DARWIN_USER_TEMP_DIR, buf, size);"),
    ("NSHomeDirectory", "id h = NSHomeDirectory();"),
    ("SHGetKnownFolderPath", "SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &path);"),
    # a configuration file of the system
    ("etc", "auto f = read_file(\"/etc/resolv.conf\");"),
    # the system's secret store (package 1592's reads)
    ("SecItemAdd", "OSStatus s = SecItemAdd(attributes, nullptr);"),
    ("SecItemCopyMatching", "SecItemCopyMatching(query, &result);"),
    ("SecItemUpdate", "SecItemUpdate(query, change);"),
    ("SecItemDelete", "SecItemDelete(query);"),
    ("sec_item_add", "auto st = sec::item_add(add, nullptr);"),
    ("sec_item_copy_matching", "auto st = sec::item_copy_matching (query, &out);"),
    ("sec_item_update", "st = sec::item_update(match, change);"),
    ("sec_item_delete", "st = sec::item_delete(query);"),
    ("CredWriteW", "k.write = load(m, \"CredWriteW\");"),
    ("CredReadW", "BOOL ok = CredReadW(name, 1, 0, &c);"),
    ("CredDeleteW", "CredDeleteW(name, 1, 0);"),
    ("SecretService_open", "auto st = SecretService::open();"),
    ("getenv_DBUS", "const char* a = std::getenv(\"DBUS_SESSION_BUS_ADDRESS\");"),
    ("getenv_XDG_RUNTIME_DIR", "const char* d = ::getenv(\"XDG_RUNTIME_DIR\");"),
    # the system's trust store (DESIGN 1585)
    ("SecTrustCopyAnchorCertificates", "OSStatus s = SecTrustCopyAnchorCertificates(&anchors);"),
    ("SecTrustSettingsCopyCertificates", "SecTrustSettingsCopyCertificates(domain, &certs);"),
    ("SecTrustSettingsCopyTrustSettings", "SecTrustSettingsCopyTrustSettings(cert, domain, &settings);"),
    ("load_keychain_roots", "done = load_keychain_roots(pool);"),
    ("CertOpenSystemStoreW", "HCERTSTORE h = CertOpenSystemStoreW(0, L\"ROOT\");"),
    ("CertOpenStore", "HCERTSTORE h = CertOpenStore(provider, 0, 0, flags, name);"),
]

# the class a finding names, by a read of each (DESIGN 1585)
CLASS_OF = [
    ("system_clock", "the clock", "sgcl::clock::now()"),
    ("getentropy", "entropy", "the run's draws"),
    ("getpid", "the process id", "sim::detail::process_id()"),
    ("gethostname", "the host name", "io::hostname()"),
    ("getuid", "the user's identity", "io::uid()"),
    ("getifaddrs", "the network interfaces", "net::interfaces()"),
    ("getenv_HOME", "the home directory", "io::home_dir()"),
    ("etc", "a configuration file of the system", "the machine's disk in a run"),
    ("CredReadW", "the system's secret store", "crypto::keyring"),
    ("load_keychain_roots", "the system's trust store", "certificate_pool::system()"),
]


def reads_file():
    """src/sim_reads/reads.cpp: each read once unrouted (reported), once in the #else (passed)."""
    lines = ["namespace sgcl::detail {", "void reads() {"]
    for _, code in READS:
        lines.append("    %s   // FINDING" % code)
        lines.append("#if SGCL_SIMULATION")
        lines.append("    run_read();")
        lines.append("#else")
        lines.append("    %s" % code)
        lines.append("#endif")
    lines += ["}", "}", ""]
    return "\n".join(lines)


FILES = {
    "src/sim_reads/reads.cpp": reads_file(),
    # what is no read of the machine
    "src/sim_reads/near.cpp": """namespace sgcl::detail {
void near() {
    auto a = c.time(nullptr);          // a member
    auto b = operand(3);               // another name ending in rand
    auto d = x.rand();                 // a member
    run_hostname(name, sizeof name);   // the routed reader, by its name
    sethostname(name, 4);              // no read
    // gethostname(name, 1) in a comment
    auto e = my_nodenames;             // another name
    auto f = std::chrono::system_clock::to_time_t(t);   // a conversion, no now()
    auto u = io::uid();                // the library's, routed
    auto v = x.getuid();               // a member
    auto h = io::getenv("HOME");       // the library's environment, the machine's in a run
    auto p = ::getenv("PATH");         // no home directory
    auto q = "/etcetera";              // no file under /etc/
    auto i = run_zone_index(name);     // the routed reader, by its name
    auto n = sim::detail::machine_user(name, out);   // the routed reader
    auto k = keyring::get(service, account);         // the library's, routed at its top
    auto x = io::getenv("XDG_RUNTIME_DIR");          // the library's environment, the machine's in a run
    auto st = sec::item_not_found;                    // a constant, no call
    apple::Status item_add(Ref a, Ref* r) __asm__("_SecItemAdd");   // a declaration, its label a string
    Status trust_copy_anchor_certificates(Ref* a) __asm__("_SecTrustCopyAnchorCertificates");   // the same
    auto st = calls.copy_anchors(anchors.out());     // through the table, inside load_keychain_roots' file
    auto pool = certificate_pool::system();          // the library's, routed at its top
}
}
""",
    # a header of sgcl/ is read as src/ is
    "sgcl/demo/clock.h": """#pragma once
inline auto now_ns() { return std::chrono::steady_clock::now(); }   // FINDING
#if !SGCL_SIMULATION
inline int pid() { return ::getpid(); }   // FINDING
#endif
""",
    # the routed branch nested in another #if
    "src/sim_reads/nested.cpp": """void f() {
#if defined(__APPLE__)
#if SGCL_SIMULATION
    run_read();
#elif 1
    ::gethostname(name, 64);
#endif
    ::gethostname(name, 64);   // FINDING
#endif
}
""",
    # the engine's directories and a file that is no .h or .cpp are not read
    "src/core/detail/collector_time.cpp": """auto t = std::chrono::steady_clock::now();
""",
    "sgcl/core/detail/engine.h": """inline int p() { return getpid(); }
""",
    "src/net/notes.txt": """::gethostname(name, 64);
""",
    # an allow-list entry of a whole file: its reads pass
    "src/io/system.cpp": """void uptime() {
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    ::gethostname(name, 64);
}
""",
    # entries with a pattern: the host name allowed, a clock beside it reported
    "src/io/os.cpp": """expected<string, error> hostname() noexcept {
#if SGCL_SIMULATION
    if (run) return machine();
#endif
    if (::gethostname(buf, sizeof buf) != 0) {
        return fail();
    }
    auto t = std::chrono::system_clock::now();   // FINDING
}
""",
    "src/net/imap/maildir.cpp": """void unique() {
#if SGCL_SIMULATION
    if (run) {
        copy(host);
    } else {
        ::gethostname(host, sizeof(host) - 1);
    }
    int p = ::getpid();   // FINDING
#else
    ::gethostname(host, sizeof(host) - 1);
#endif
}
""",
    "src/net/detail/run_hostname.cpp": """int run_hostname(char* buf, size_t size) noexcept {
    return ::gethostname(buf, size);
}
int other() { ::gethostname(buf, 4); return ::getpid(); }   // FINDING
""",
    # entries with a pattern of another class (DESIGN 1585)
    "src/io/user.cpp": """uint32_t uid() noexcept {
#if SGCL_SIMULATION
    if (in_run()) return run_user().uid;
#endif
    return ::getuid();
}
expected<user, error> lookup_user(uint32_t u) {
    passwd* pw = ::getpwuid(u);
    auto t = std::chrono::steady_clock::now();   // FINDING
}
""",
    "src/net/interface.cpp": """vector<interface> list_interfaces() {
    ifaddrs* list = nullptr;
    ::getifaddrs(&list);
    ::freeifaddrs(list);
    std::random_device rd;   // FINDING
}
""",
    "src/crypto/x509.cpp": """const char* const roots[] = {"/etc/ssl/cert.pem", "/etc/pki/tls/certs"};
uid_t u = ::getuid();   // FINDING
""",
}

CLEAN = {
    "src/clean/routed.cpp": """void f() {
#if SGCL_SIMULATION
    run_read();
#else
    ::gethostname(name, 64);
    auto t = std::chrono::steady_clock::now();
#endif
}
""",
    "sgcl/clean/empty.h": "#pragma once\n",
}

REPORTED = re.compile(r"^(\S+):(\d+): ", re.M)
SUMMARY = re.compile(r"^lint_sim: (\d+) findings?$", re.M)


def write_tree(d, files):
    for rel, text in files.items():
        path = os.path.join(d, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(text)


def expected(files):
    out = set()
    for rel, text in files.items():
        if not rel.endswith((".h", ".cpp")):
            continue
        for n, line in enumerate(text.split("\n"), 1):
            if line.rstrip().endswith("// FINDING"):
                out.add((rel, n))
    return out


def run(tool, root):
    p = subprocess.run([sys.executable, "-I", tool, "--root", root], capture_output=True, text=True, timeout=300)
    return p.returncode, p.stdout + p.stderr


def reported(out):
    return {(m.group(1), int(m.group(2))) for m in REPORTED.finditer(out) if not m.group(1).startswith("lint_sim")}


def main(argv):
    tool = os.path.join(TREE, "tools", "lint_sim.py")
    keep = None
    i = 0
    while i < len(argv):
        if argv[i] == "--tool" and i + 1 < len(argv):
            tool = os.path.abspath(argv[i + 1])
            i += 2
        elif argv[i] == "--keep" and i + 1 < len(argv):
            keep = os.path.abspath(argv[i + 1])
            i += 2
        else:
            print("usage: lint_sim_test.py [--tool PATH] [--keep DIR]", file=sys.stderr)
            return 2
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail and not ok else ""))
        if not ok:
            failures.append(name)

    base = keep or tempfile.mkdtemp(prefix="lint_sim_test.")
    try:
        tree = os.path.join(base, "tree")
        write_tree(tree, FILES)
        status, out = run(tool, tree)
        want, got = expected(FILES), reported(out)
        check("tree", status == 1 and got == want,
              "status %d, missed %s, extra %s" % (status, sorted(want - got), sorted(got - want)))
        summary = SUMMARY.search(out)
        check("tree_summary", bool(summary) and int(summary.group(1)) == len(want), out.strip().split("\n")[-1])

        # each alternative: its unrouted line reported, its routed line not
        text = FILES["src/sim_reads/reads.cpp"].split("\n")
        for name, code in READS:
            lines = [n for n, line in enumerate(text, 1) if line.strip().startswith(code)]
            report_line, routed_line = lines[0], lines[1]
            check("reported_" + name, ("src/sim_reads/reads.cpp", report_line) in got)
            check("routed_" + name, ("src/sim_reads/reads.cpp", routed_line) not in got)

        # each class: its finding names it and the library's reader of the run's
        for name, what, reader in CLASS_OF:
            code = dict(READS)[name]
            line = [n for n, line in enumerate(text, 1) if line.strip().startswith(code)][0]
            row = [r for r in out.split("\n") if r.startswith("src/sim_reads/reads.cpp:%d: " % line)]
            check("class_" + name, len(row) == 1 and ("a read of %s:" % what) in row[0] and reader in row[0],
                  row[0] if row else "no row")

        check("allowed_whole_file", not any(rel == "src/io/system.cpp" for rel, _ in got))
        allowed = [("src/io/os.cpp", "gethostname"), ("src/net/imap/maildir.cpp", "gethostname"),
                   ("src/net/detail/run_hostname.cpp", "gethostname"), ("src/io/user.cpp", "::get"),
                   ("src/net/interface.cpp", "ifaddrs"), ("src/crypto/x509.cpp", '"/etc/')]
        for rel, token in allowed:
            lines = FILES[rel].split("\n")
            reads = {n for n, line in enumerate(lines, 1) if token in line and not line.rstrip().endswith("// FINDING")}
            check("allowed_reads_" + rel, bool(reads) and not any((rel, n) in got for n in reads))
            check("allowed_pattern_only_" + rel, any(r == rel for r, _ in got))

        clean = os.path.join(base, "clean")
        write_tree(clean, CLEAN)
        status, out = run(tool, clean)
        check("clean", status == 0 and not reported(out) and "lint_sim: 0 findings" in out, out.strip())

        status, out = run(tool, TREE)
        check("tip", status == 0 and "lint_sim: 0 findings" in out, out.strip()[-2000:])
    finally:
        if not keep:
            shutil.rmtree(base, ignore_errors=True)
    if failures:
        print("%d case%s failed: %s" % (len(failures), "" if len(failures) == 1 else "s", ", ".join(failures)))
        return 1
    print("all cases passed")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
