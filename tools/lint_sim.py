#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The library's clocks, sources of chance, process id, host name, accounts,
network interfaces, home directory and configuration files of the system,
held to the simulation's rule (DESIGN 531, 609, 1461, 1585; RULES 5,
"Platform headers").

A run of sgcl::sim owns the time and the chance: what the library reads of the
machine's clock or entropy during a run makes the same seed give another run.
So every read of the system's clock (the std::chrono clocks' now(),
clock_gettime, gettimeofday, time(), mach_absolute_time and Windows' own),
of its entropy (std::random_device, getentropy, getrandom, arc4random, rand,
BCryptGenRandom), of the process's id (getpid: a name made of it differs
from process to process) and of the host name (gethostname, Windows'
GetComputerName*, utsname's nodename, which uname fills, and the sysctl
name kern.hostname: a name the program sends differs from machine to
machine, so a recorded run replayed on another one differs), of the user's
identity (getuid and its kin, the account and group databases, getlogin, a
socket's peer credentials, Windows' GetUserName and token), of the network
interfaces (getifaddrs, if_nametoindex, if_indextoname, if_nameindex,
GetAdaptersAddresses), of the home directory (the environment's HOME, USER,
LOGNAME and USERPROFILE read by the system's getenv, Darwin's per-user
directories, NSHomeDirectory, SHGetKnownFolderPath), of a configuration
file of the system (a literal path under /etc/) and of the system's secret
store (the Keychain's SecItem calls and their asm-labelled sec::item_*
forms, Credential Manager's CredWriteW, CredReadW and CredDeleteW, the
Secret Service's open and its getenv of DBUS_SESSION_BUS_ADDRESS and
XDG_RUNTIME_DIR) in sgcl/ and src/ is either

  - in the #else branch of an `#if SGCL_SIMULATION` whose other branch reads
    the run's (sgcl::clock, sim::detail::wall_now_ns, the run's draws), or
  - in a file of the allow-list below, with the reason it cannot change a
    run (the clocks themselves, the collector's timing, the waits of threads
    outside the world, the sources the world itself replaces at their root);
    an entry that is a pair (reason, pattern) allows only the reads its
    pattern matches in that file, so a reader routed at its function's top
    (a run's return before the system's call, which no #else holds) is
    allowed for that read alone and a clock read beside it is still found.

    tools/lint_sim.py [--root DIR]

Exit status 1, with each read named, when one is neither: the finding names
the class of the read and the library's function that reads the run's.
"""
import os
import re
import sys

# The classes of reads: each its pattern and what a finding points to, the
# library's function that reads the run's in a run
CLASSES = [
    ('the clock',
     r'system_clock::now|steady_clock::now|high_resolution_clock::now|file_clock::now|utc_clock::now'
     r'|\bclock_gettime\b|\bgettimeofday\b|\bmach_absolute_time\b|\bmach_continuous_time\b|\bgethrtime\b'
     r'|\bstd::time\(|(?<![\w.>])(?:::)?time\(\s*(?:nullptr|NULL|0|&\s*\w+)\s*\)|\bftime\('
     r'|\bQueryPerformanceCounter\b|\bGetSystemTime\w*\b|\bGetTickCount\w*\b',
     'sgcl::clock::now(), time::now(), sim::detail::wall_now_ns()'),
    ('entropy',
     r'random_device|\bgetentropy\b|\bgetrandom\b|\barc4random|(?<![\w.>:])(?:std::)?s?rand\('
     r'|\bBCryptGenRandom\b|\bRtlGenRandom\b',
     'the run\'s draws (sim::detail::draw, draw_bytes), crypto::random, math::random()'),
    ('the process id',
     r'\bgetpid\(|\bgetppid\(|\bGetCurrentProcessId\b',
     'sim::detail::process_id()'),
    ('the host name',
     r'\bgethostname\b|\bGetComputerName\w*|\bnodename\b|\bKERN_HOSTNAME\b|kern\.hostname',
     'io::hostname(), net::detail::run_hostname()'),
    # DESIGN 1585: the user's identity, the interfaces, the home directory and
    # the system's configuration files (RULES 5, DESIGN 1586)
    ('the user\'s identity',
     r'(?<![\w.>])(?:::)?get(?:e)?[ug]id\(|\bgetgroups\b|\bgetgrouplist\b|\bgetpw(?:uid|nam|ent)(?:_r)?\b'
     r'|\bgetgr(?:gid|nam|ent)(?:_r)?\b|\bgetlogin(?:_r)?\b|\bgetpeereid\b|\bSO_PEERCRED\b|\bLOCAL_PEERCRED\b'
     r'|\bGetUserName\w*|\bGetTokenInformation\b',
     'io::uid(), euid(), gid(), egid(), current_user(), lookup_user(), lookup_group(), group_ids()'),
    ('the network interfaces',
     r'\bgetifaddrs\b|\bfreeifaddrs\b|\bif_nametoindex\b|\bif_indextoname\b|\bif_nameindex\b|\bGetAdaptersAddresses\b',
     'net::interfaces(), interface_by_name(), interface_by_index()'),
    ('the home directory',
     r'(?:(?<![\w:])::|\bstd::)getenv\(\s*"(?:HOME|USER|LOGNAME|USERPROFILE)"|\b_CS_DARWIN_USER_\w+|\bNSHomeDirectory\b'
     r'|\bSHGetKnownFolderPath\b',
     'io::home_dir(), io::getenv(), io::runtime_dir()'),
    ('a configuration file of the system',
     r'"/etc/',
     'io\'s file functions, the machine\'s disk in a run (resolv.conf: ResolvConfCache\'s read_machine_file)'),
    # package 1592's: the store of secrets of the account that runs the program
    ('the system\'s secret store',
     r'\bSecItem(?:Add|CopyMatching|Update|Delete)\b|\bsec::item_(?:add|copy_matching|update|delete)\s*\('
     r'|\bCred(?:Write|Read|Delete)W\b|\bSecretService::open\b'
     r'|(?:(?<![\w:])::|\bstd::)getenv\(\s*"(?:DBUS_SESSION_BUS_ADDRESS|XDG_RUNTIME_DIR)"',
     'crypto::keyring, which answers errc::unsupported on the run\'s thread'),
    # DESIGN 1585: the roots the account running the program trusts (the
    # Keychain's anchors and the trust settings of the administrator and
    # the user on macOS; the system's certificate stores on Windows)
    ('the system\'s trust store',
     r'\bSecTrust(?:CopyAnchorCertificates|SettingsCopyCertificates|SettingsCopyTrustSettings)\b|\bload_keychain_roots\s*\('
     r'|\bCertOpen(?:System)?Store\w*\b',
     'crypto::x509::certificate_pool::system() and certificate::verify, which read the run\'s machine\'s files on the '
     'run\'s thread'),
]

READS = re.compile('|'.join('(?:%s)' % pattern for _, pattern, _ in CLASSES))


def class_of(code):
    """The first class whose pattern the line matches: its name and its alternative."""
    for name, pattern, alternative in CLASSES:
        if re.search(pattern, code):
            return name, alternative
    return 'a read', ''


HOST_NAME = r'\bgethostname\b'   # the allow-list's pattern of a routed reader of the host name
# ... of the other classes, by their names (DESIGN 1585)
_PATTERNS = {name: pattern for name, pattern, _ in CLASSES}
IDENTITY = _PATTERNS['the user\'s identity']
INTERFACES = _PATTERNS['the network interfaces']
HOME = _PATTERNS['the home directory']
CONFIGURATION = _PATTERNS['a configuration file of the system']
SECRET_STORE = _PATTERNS['the system\'s secret store']
TRUST_STORE = _PATTERNS['the system\'s trust store']

# file -> why its reads cannot change a run
ALLOWED = {
    'sgcl/core/clock.h': 'the clock itself: clock::now() reads the run\'s while a run has the manual clock installed',
    'sgcl/time/datetime.h': 'time::now(): the run\'s wall clock while a run has the manual clock installed',
    'sgcl/crypto/detail/drbg.h': 'the reseed by time, which a run turns off (drbg.cpp, sim::detail::running)',
    'src/crypto/detail/drbg.cpp': 'getentropy and BCryptGenRandom: system_random, which a run serves from its draws at its top; '
                                  'GetTickCount64: the reseed by time on Windows, which a run turns off (sim::detail::running)',
    'src/crypto/detail/win_entropy.h': 'the declarations of BCryptGenRandom and GetTickCount64, which drbg.cpp alone calls (its entry)',
    'src/math/random.cpp': 'random_device: fresh_key\'s system seed, which a run replaces at its top',
    'src/async/timer.cpp': 'manual_clock::install reads the real clocks once, outside every run (a run installs none)',
    'src/async/blocking.cpp': 'the idle time of a pool thread, which a run never starts',
    'src/io/system.cpp': 'the system\'s uptime and boot time: what the machine is, not the run\'s time',
    'src/io/progress.cpp': 'a progress bar on a terminal: its speed for a person, nothing the program decides on',
    'src/io/progress_state.h': 'the same',
    'src/io/detail/beneath.cpp': 'the temporary names of a real atomic write and its check of the owner (geteuid), which a simulated '
                                 'disk replaces (sim_replace_file)',
    'src/io/file.cpp': 'temp_name\'s generator: a run draws the names from the seed instead',
    'src/encoding/detail/mail_text.cpp': 'MIME boundaries: a run draws them from the seed instead',
    'src/async/retry.cpp': 'retry_uniform\'s generator: a run draws its jitter from the seed instead (at the function\'s top)',
    'sgcl/io/os.h': 'io::pid(): the process\'s id, an inline function of a public header, which cannot take a macro: '
                    'reported (DESIGN 609), a run\'s program that names things after it differs between processes',
    'sgcl/io/virtual_fs.h': 'the default modification time of a virtual file: an inline read of a public header, '
                            'which cannot take a macro (a hook would be a layout or a code path of the header): '
                            'reported (DESIGN 609), the run\'s programs set their files\' times',
    'sgcl/hash/maphash.h': 'a comment',
    'sgcl/math/random.h': 'a comment',
    'sgcl/crypto/random.h': 'a comment',
    'sgcl/encoding/detail/mail_text.h': 'a comment',
    'sgcl/core/duration.h': 'a comment',
    'src/io/simulated_disk.cpp': 'a standalone disk\'s file times: the manual clock first, which every run installs',
    'src/sim/explore.cpp': 'explore\'s wall-clock limit and summary, between runs',
    'src/sim/world.cpp': 'the watchdog\'s real time (a thread outside the world), and the system\'s time and chance outside a run',
    'src/io/lock.cpp': 'lock_within\'s wait on a real descriptor\'s lock: sgcl::clock in a simulation build (a run uses the simulated disk\'s locks)',
    'src/io/os.cpp': ('io::hostname: the run\'s machine\'s name on the run\'s thread, returned at the function\'s top '
                      '(sim::detail::machine_hostname) before the system\'s call, which serves the other threads; '
                      'home_joined\'s HOME and runtime_dir\'s per-user directory the same: the run\'s machine\'s home and '
                      'XDG_RUNTIME_DIR returned first (DESIGN 1585)', HOST_NAME + '|' + HOME),
    'src/io/user.cpp': ('io\'s accounts: every function returns the run\'s machine\'s accounts at its top on the run\'s '
                        'thread (sim::detail::machine_user, machine_group, machine_current_user) before the system\'s '
                        'database and the process\'s ids, which serve the other threads (DESIGN 1585)', IDENTITY + '|' + HOME),
    'src/net/interface.cpp': ('net\'s interfaces: the run\'s machine\'s on the run\'s thread, returned at list_interfaces\' top '
                              '(machine_interfaces) before getifaddrs, which serves the other threads (DESIGN 1579)', INTERFACES),
    'src/net/detail/sockaddr.h': ('scope_of: a zone\'s index among the run\'s machine\'s interfaces returned first on the run\'s '
                                  'thread (run_zone_index, DESIGN 1585); from_sockaddr: the zone of a system\'s socket address, '
                                  'which a run\'s simulated network never gives', INTERFACES),
    'src/net/connection_state.h': ('a unix socket\'s peer credentials: a run\'s network has no unix sockets, and a real one waits '
                                   'on the reactor, which fails the run (escape) first', IDENTITY),
    'src/io/shared_memory.cpp': ('the owner of a real shared memory object: io::shared_memory fails a run (escape) at its call; '
                                 'it is not simulated', IDENTITY),
    'src/io/desktop.cpp': ('the real file system\'s trash: move_to_trash is refused on a simulated disk and fails a run '
                           '(escape) before any call of the system (DESIGN 1585)', IDENTITY),
    'src/crypto/detail/dbus.cpp': ('D-Bus\'s AUTH EXTERNAL: the bus checks the socket\'s process, so the id sent is the '
                                   'process\'s by the protocol; the bus is the keyring\'s alone, which crypto::keyring '
                                   'never reaches on a run\'s thread (errc::unsupported at its top, DESIGN 1592)', IDENTITY),
    'src/crypto/detail/keyring_platform.cpp': ('the system\'s secret store: reached only through crypto::keyring::set, '
                                               'get and remove, which answer errc::unsupported at their top on a run\'s '
                                               'thread before any of it (src/crypto/keyring.cpp, DESIGN 1592)', SECRET_STORE),
    'src/crypto/detail/keyring_platform.h': ('the same: the Keychain\'s calls of the keyring\'s platform layer, behind '
                                             'crypto::keyring\'s run test (DESIGN 1592)', SECRET_STORE),
    'src/crypto/x509.cpp': ('the system\'s roots: on the run\'s thread certificate_pool::system and certificate::verify read the '
                            'run\'s machine\'s files through io at each call (machine_roots), at their top, before the process\'s '
                            'load (system_roots: the Keychain\'s trust settings on macOS, the files elsewhere, kept for the '
                            'process), which a run never reaches (DESIGN 1585)', CONFIGURATION + '|' + TRUST_STORE),
    'src/crypto/x509_state.h': ('the declaration of load_keychain_roots, which load_system_roots alone calls (x509.cpp\'s '
                                'entry)', TRUST_STORE),
    'src/net/detail/resolv_conf.h': ('the resolver\'s configuration: in a run on its thread the machine\'s file '
                                     '(ResolvConfCache::_run_get, read_machine_file; DESIGN 1579)', CONFIGURATION),
    'src/time/zone.cpp': ('the local zone (/etc/localtime, /etc/zoneinfo): the host\'s in a run, reported (DESIGN 1585): '
                          'a machine has no zone yet, the coordinator\'s later list', CONFIGURATION),
    'src/net/detail/run_hostname.cpp': ('net\'s reads of the host name: the run\'s machine\'s name on the run\'s thread, '
                                        'returned at the function\'s top before the system\'s call (DESIGN 1461)', HOST_NAME),
    'src/net/imap/maildir.cpp': ('the unique names of deliveries: the run\'s machine\'s name on the run\'s thread; the '
                                 'system\'s call in the simulation\'s branch serves a thread outside the run (DESIGN 909)', HOST_NAME),
}

ENGINE = ('sgcl/core/detail/', 'src/core/detail/')   # the collector's timing: the owner's, outside every run's order


def lint(root):
    found = []
    for top in ('sgcl', 'src'):
        for dirpath, _, files in os.walk(os.path.join(root, top)):
            for name in sorted(files):
                if not name.endswith(('.h', '.cpp')):
                    continue
                path = os.path.join(dirpath, name)
                rel = os.path.relpath(path, root)
                allowed = ALLOWED.get(rel)
                if rel.startswith(ENGINE) or isinstance(allowed, str):
                    continue
                only = re.compile(allowed[1]) if allowed else None   # the reads this file's entry allows
                stack = []   # per #if: 'sim' (the simulation's branch), 'other' (its #else), or None
                for n, line in enumerate(open(path, errors='replace'), 1):
                    s = line.strip()
                    if s.startswith('#if'):
                        stack.append('sim' if 'SGCL_SIMULATION' in s and '!' not in s else None)
                        continue
                    if s.startswith('#else') or s.startswith('#elif'):
                        if stack and stack[-1] == 'sim':
                            stack[-1] = 'other'
                        continue
                    if s.startswith('#endif'):
                        if stack:
                            stack.pop()
                        continue
                    code = s.split('//', 1)[0]
                    if not READS.search(code):
                        continue
                    if 'other' in stack:
                        continue   # the system's read, the run's in the simulation's branch
                    if only and not READS.search(only.sub(' ', code)):
                        continue   # every read on the line is one the file's entry allows
                    what, alternative = class_of(only.sub(' ', code) if only else code)
                    found.append('%s:%d: %s  (a read of %s: in a run the library reads it through %s; route it under '
                                 '#if SGCL_SIMULATION, or allow it with its reason)' % (rel, n, s, what, alternative))
    return found


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    args = sys.argv[1:]
    if '--root' in args:
        root = os.path.abspath(args[args.index('--root') + 1])
    found = lint(root)
    for f in found:
        print(f)
    print('lint_sim: %d finding%s' % (len(found), '' if len(found) == 1 else 's'))
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
