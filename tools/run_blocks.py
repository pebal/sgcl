#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""The examples of the docs, compiled and run (DESIGN 318).

Every ```cpp block of a page that holds `int main(` is a program, and the
programs of a page are numbered from 0 in their order (page_N in what the
check prints). Each is compiled (clang++ -std=c++20 -O1 -Wall
-Wno-unused-variable, the last because the examples count with
`for (int i : range(N))`; a warning counts as a failure), linked with the
library (DESIGN 570: <root>/build-docs/libsgcl.a and the archive of the
optional headers' units beside it, libsgcl_tables.a (DESIGN 931), built as
the programs are, -O1 without NDEBUG, by CMake before the first program, or
the archives of the build directory --build names; the command in
SGCL_BUILD_WRAPPER, when set, runs the build, e.g. a build slot) and
run, its standard input empty. A program followed by an answer block (its label
right after the program, or after one line of text, a sentence the reader
needs about it) has what it gives compared with the page, or only run:

  Output:            what the program writes, stdout and stderr in the
                     order written, after it ends
  Sample output:     what one run wrote, of a program whose output varies
                     from run to run with data that is not the reader's
                     (the time, ids, how threads interleave, random bytes,
                     core counts): compiled and run as a program with no
                     answer block is, not compared, counted as checked
  A request to it:   a server that runs until it is stopped: started, and
                     each `$ curl ...` line of the block run in turn (curl
                     itself, no shell; the first retried until the port
                     answers), its stdout compared with the lines under it,
                     the program killed. The port of the page (the one in
                     the first curl's URL) is replaced by a free one in the
                     program and in every request. When the block is
                     followed by `Its output:`, what the program wrote,
                     stdout and stderr, is compared with that block

A program with no answer block after it (the page shows no output: what it
prints may be the reader's own data, a directory listing, a path) is compiled
and run, and what it writes is not compared: a warning, a failed compile or
an exit status other than zero is a bad block, and the program counts as
checked. A program followed by an answer block under another label, of any
length (`The output:`, `Output (macOS):`), is not checked: each is named
with an UNCHECKED line, and the summary counts them apart, `unchecked N`
beside `bad N` (which counts only the programs checked), so a page with
blocks the checker passed over never reads as clean.

The time of a log line is the run's own: `time=<RFC 3339>` and
`"time":"<RFC 3339>"` are masked on both sides, and so are what an access
log line holds of the run (`duration=`, the client's port in `remote=`,
curl's version in `user_agent=`). A program that fetches from
the network is given a local server instead: `--serve URL=FILE` (repeated)
replaces URL in the program by a local address that answers with the
file's bytes, so a page may show a real URL and the check needs no network.
`--echo URL` (repeated) does the same for an echo service such as
httpbin.org/post: a POST there is answered with JSON whose "data" is the
body it carried, as httpbin answers. `--tls HOST:PORT` (repeated) replaces
HOST:PORT by localhost and a local TLS 1.3 server of the tree's test
certificate (tests/net/tls_testdata, a leaf for localhost), which answers
any request with `HTTP/1.1 200 OK` and closes, "h2" chosen by ALPN when
offered; `--tls HOST:PORT=TEXT` writes TEXT (with \n) at once instead, for
a client that sends nothing. The program is run with SSL_CERT_FILE naming
the test CA, so the system's roots trust it. `--socks5 HOST:PORT` (or
`HOST:PORT=USER:PASSWORD`, which it then requires) replaces HOST:PORT by
127.0.0.1 and the port of a local SOCKS5 server (RFC 1928, CONNECT to any
address type, the target dialed from here); `--proxy HOST:PORT` (or
`HOST:PORT=USER:PASSWORD`, then required as Basic Proxy-Authorization, 407
without it) the same for an HTTP proxy that forwards absolute-form
requests and tunnels CONNECT. `--slapd HOST:PORT` replaces HOST:PORT by
127.0.0.1 and the port of OpenLDAP's slapd (/usr/libexec/slapd on macOS,
/usr/sbin/slapd on Debian) started for the page over a fresh copy of the
directory in tools/run_blocks_ldap.ldif (loaded by ldapadd), the root DN
cn=admin,dc=example,dc=com with the password "secret", no TLS. `--amqp
HOST:PORT` and `--nats HOST:PORT` do the same with the tests' minimal AMQP
0-9-1 broker and NATS server (tools/run_blocks_servers.cpp, compiled once
a run), guest:guest on the vhost "/" and no authentication. `--ntp HOST`
replaces HOST (a name such as pool.ntp.org) by 127.0.0.1 and the port of
an SNTP server here (RFC 4330's answer, this machine's clock, stratum 2).
`--pkcs11 PATH` replaces the PKCS #11 module path PATH (a SoftHSM library
named by the page) by the tests' token (tests/crypto/pkcs11_token, over
OpenSSL's libcrypto, compiled once a run): the token "signing", PIN 1234.

What a page's programs need (local servers, a fresh directory) is listed
in tools/run_blocks.pages, one line per page — its path from the root,
then the options — so that the check of any page needs no arguments and
no network, and the page itself carries nothing:

  docs/sgcl/net/http/client/README.md --tmp --serve https://example.com/a.txt=LICENSE --echo https://httpbin.org/post

  tools/run_blocks.py docs/sgcl/slog/README.md ...  [--root DIR] [--tmp]
                      [--fill] [--serve URL=FILE ...] [--echo URL ...]
                      [--tls HOST:PORT ...] [--socks5 HOST:PORT[=U:P] ...]
                      [--proxy HOST:PORT[=U:P] ...] [--slapd HOST:PORT ...]
                      [--amqp HOST:PORT ...] [--nats HOST:PORT ...] [--ntp HOST ...]
                      [--pkcs11 PATH ...] [--skip N ...] [--sim] [--strict] [--changed] [-j N]
                      [--build DIR] [--cap SECONDS]

--sim compiles a page's programs for the library's simulation variant
(sgcl::sim, DESIGN 609: -DSGCL_SIMULATION=1, linked with
build-docs-sim/libsgcl_sim.a and libsgcl_sim_tables.a), as CMake's sgcl_sim
target gives them.
--build DIR (on the command line, not in run_blocks.pages) names the build
directory whose archives the programs link instead of <root>/build-docs: a
directory configured before (its CMakeCache.txt), such as a worktree's
build-rel of `cmake --preset agent-release`, whose `sgcl` target is
brought up to date there as build-docs' is, in that directory's own
configuration (the programs are still compiled -O1 without NDEBUG; no
layout of a public header depends on NDEBUG), so that a tree with a build
of its own compiles the library once; a relative DIR is read from the
current directory; a DIR with no CMakeCache.txt is refused (exit status
2), never configured here. The library of --sim stays build-docs-sim's.
--root is the tree the programs include from and run in (the repository by
default: this script's parent); --tmp runs each in a fresh directory
instead, with `tests` there a link to the tree's, for a program that reads
its test data; --fill writes what a program printed into an answer block
that holds {{OUTPUT}}; --strict fails the run (exit status 1) when any
program went unchecked, as a bad block does. --changed compiles and runs only the programs
whose text or answer differs from the page in git HEAD (a change of prose, a
title or a label costs no compilation). --skip N (repeated, one per
program; meant for a page's line in run_blocks.pages) names the program N
of the page that is not compiled at all: a fragment around
an `int main` (no includes, names the page leaves out), a server that runs
until it is stopped with no request block, a program that needs arguments;
it counts neither as checked nor as unchecked. -j N compiles N programs at
once (4 by default; the programs still run one at a time, in page order): the
programs of all the pages are compiled before the first runs, but for those
of a page with local servers and those answered by requests, whose text
takes a port known only when their page's turn comes.
--cap SECONDS (300 by default; also on a page's line in run_blocks.pages)
is the time each program may run: a program still running then is a bad
block, named by its page, the line of its block and its number on the page
(`docs/x.md:41: program 2 (x_2) TIMEOUT ...`), killed with every process of
its group (each program runs in a process group of its own, killed as it
ends, so no child or grandchild that stays in that group outlives it; a
child that starts a session or a group of its own, setsid() or setpgid(),
as io::exec with set_pgid and pty::start do, is out of the group's reach
and outlives it: no portable call reaches it once the program has ended
and it was reparented); a server answered by requests is held to
the same time for all its requests. The library is built only when a
program is to be compiled: a run whose pages hold none, or only programs
--skip, --changed or another label leave out, builds nothing and says so
(DESIGN 1149); the plain library is not built for pages of --sim alone.
"""
import base64
import concurrent.futures
import http.server
import json
import os
import shlex
import re
import socket
import socketserver
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import atexit
import shutil
import signal

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGES = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'run_blocks.pages')


def page_name(path):
    """The name of a page's programs: the file's, or for a class's page, vector/README.md, its directory's"""
    name = os.path.basename(path)[:-3]
    return os.path.basename(os.path.dirname(path)) if name == 'README' else name


def page_options(root, path):
    """The options listed for a page in run_blocks.pages, as a list of words"""
    rel = os.path.relpath(path, root)
    if not os.path.exists(PAGES):
        return []
    for line in open(PAGES):
        line = line.strip()
        if not line or line.startswith('#'):
            continue
        name, _, rest = line.partition(' ')
        if name == rel:
            return shlex.split(rest)
    return []
# a program: every ```cpp block that holds `int main(`
PROGRAM = re.compile(r'```cpp\n((?:(?!```).)*int main\((?:(?!```).)*)```', re.S)
# a program and its answer, the label right after it or after one line of text
BLOCK = re.compile(r'```cpp\n((?:(?!```).)*int main\((?:(?!```).)*)```\n\n(?:(?!```)[^\n]+\n\n)?(Output|Sample output|A request to it):\n\n```text\n(.*?)```', re.S)
# a program followed by an answer block under any label (not the next program
# after a line that ends in a colon): the ones BLOCK does not take are unchecked
LABELLED = re.compile(r'```cpp\n(?:(?!```).)*int main\((?:(?!```).)*```\n\n((?!```)[^\n]+):\n\n```(?!cpp)', re.S)
TIMES = [re.compile(r'time=\d{4}-\d\d-\d\dT[0-9:.]+(?:Z|[+-]\d\d:\d\d)'),
         re.compile(r'"time":"\d{4}-\d\d-\d\dT[0-9:.]+(?:Z|[+-]\d\d:\d\d)"')]
# what a server's log line holds of the run: the time taken, the client's port, curl's version
RUN = [(re.compile(r'duration=[0-9.]+[a-zµ]+'), 'duration=D'),
       (re.compile(r'remote=(127\.0\.0\.1|\[::1\]):\d+'), r'remote=\1:P'),
       (re.compile(r'user_agent=curl/[0-9.]+'), 'user_agent=curl/V')]
ITS_OUTPUT = re.compile(r'\A\n\nIts output:\n\n```text\n(.*?)```', re.S)


def masked(text):
    # a CRLF is a line end: a page cannot show a carriage return, and a text
    # whose format ends its lines so (iCalendar, vCard, HTTP's head) is
    # printed as the format writes it (package 1274)
    text = text.replace('\r\n', '\n')
    text = TIMES[0].sub('time=T', text)
    text = TIMES[1].sub('"time":"T"', text)
    for pattern, by in RUN:
        text = pattern.sub(by, text)
    return text


def requests_of(block):
    """The `$ curl ...` lines of a block and the expected stdout of each"""
    out = []
    for line in block.splitlines(keepends=True):
        if line.startswith('$ '):
            out.append([shlex.split(line[2:]), ''])
        elif out:
            out[-1][1] += line
    return out


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


def serve_files(mapping, echoes):
    """A local server answering each path with its file: {path: bytes}; a
    POST to a path of echoes with its body as httpbin's data field"""
    class Handler(http.server.BaseHTTPRequestHandler):
        def do_POST(self):
            data = self.rfile.read(int(self.headers.get('Content-Length', '0')))
            if self.path not in echoes:
                self.send_response(404)
                self.end_headers()
                return
            body = json.dumps({'data': data.decode('utf-8', 'replace')}).encode()
            self.send_response(200)
            self.send_header('Content-Type', 'application/json')
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            body = mapping.get(self.path)
            if body is None:
                self.send_response(404)
                self.end_headers()
                return
            self.send_response(200)
            self.send_header('Content-Length', str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *args):
            pass

    server = socketserver.ThreadingTCPServer(('127.0.0.1', 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def serve_tls(root, hello=None):
    """A local TLS server of the tree's test certificate: any request is
    answered with a 200 and the connection closed; with hello, those bytes
    written at once"""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.set_alpn_protocols(['h2', 'http/1.1'])
    data = os.path.join(root, 'tests', 'net', 'tls_testdata')
    ctx.load_cert_chain(os.path.join(data, 'ecdsa.pem'), os.path.join(data, 'ecdsa.key'))

    class Handler(socketserver.BaseRequestHandler):
        def handle(self):
            try:
                conn = ctx.wrap_socket(self.request, server_side=True)
                if hello is not None:
                    conn.sendall(hello)
                    conn.close()
                    return
                got = b''
                while b'\r\n\r\n' not in got:
                    part = conn.recv(4096)
                    if not part:
                        break
                    got += part
                conn.sendall(b'HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
                conn.close()
            except (OSError, ssl.SSLError):
                pass

    server = socketserver.ThreadingTCPServer(('127.0.0.1', 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def relay(a, b):
    """Bytes both ways between two sockets until both directions end"""
    def pump(src, dst):
        try:
            while True:
                data = src.recv(65536)
                if not data:
                    break
                dst.sendall(data)
        except OSError:
            pass
        try:
            dst.shutdown(socket.SHUT_WR)
        except OSError:
            pass
    t = threading.Thread(target=pump, args=(b, a), daemon=True)
    t.start()
    pump(a, b)
    t.join()
    a.close()
    b.close()


def read_exactly(sock, n):
    data = b''
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            raise OSError('closed')
        data += part
    return data


def serve_socks5(credentials=None):
    """A local SOCKS5 server (RFC 1928, RFC 1929 when credentials are
    given): CONNECT to an IPv4 or IPv6 address or a name, dialed from here"""
    class Handler(socketserver.BaseRequestHandler):
        def handle(self):
            c = self.request
            try:
                ver, n = read_exactly(c, 2)
                methods = read_exactly(c, n)
                want = 2 if credentials else 0
                if ver != 5 or want not in methods:
                    c.sendall(bytes([5, 0xFF]))
                    return
                c.sendall(bytes([5, want]))
                if want == 2:
                    _, ulen = read_exactly(c, 2)
                    user = read_exactly(c, ulen).decode('latin-1')
                    plen = read_exactly(c, 1)[0]
                    password = read_exactly(c, plen).decode('latin-1')
                    ok = user + ':' + password == credentials
                    c.sendall(bytes([1, 0 if ok else 1]))
                    if not ok:
                        return
                _, cmd, _, atyp = read_exactly(c, 4)
                if atyp == 1:
                    host = socket.inet_ntop(socket.AF_INET, read_exactly(c, 4))
                elif atyp == 4:
                    host = socket.inet_ntop(socket.AF_INET6, read_exactly(c, 16))
                elif atyp == 3:
                    host = read_exactly(c, read_exactly(c, 1)[0]).decode('latin-1')
                else:
                    c.sendall(bytes([5, 8, 0, 1, 0, 0, 0, 0, 0, 0]))
                    return
                port = int.from_bytes(read_exactly(c, 2), 'big')
                if cmd != 1:
                    c.sendall(bytes([5, 7, 0, 1, 0, 0, 0, 0, 0, 0]))
                    return
                try:
                    t = socket.create_connection((host, port), timeout=5)
                    t.settimeout(None)
                except ConnectionRefusedError:
                    c.sendall(bytes([5, 5, 0, 1, 0, 0, 0, 0, 0, 0]))
                    return
                except OSError:
                    c.sendall(bytes([5, 4, 0, 1, 0, 0, 0, 0, 0, 0]))
                    return
                c.sendall(bytes([5, 0, 0, 1, 127, 0, 0, 1, 0, 0]))
                relay(c, t)
            except OSError:
                pass

    server = socketserver.ThreadingTCPServer(('127.0.0.1', 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def serve_proxy(credentials=None):
    """A local HTTP proxy: an absolute-form request forwarded to its origin
    (one request a connection there, the answer relayed), CONNECT tunnelled;
    with credentials, Basic Proxy-Authorization required (407 without)"""
    class Handler(socketserver.BaseRequestHandler):
        def handle(self):
            c = self.request
            buf = b''
            try:
                while True:
                    while b'\r\n\r\n' not in buf:
                        part = c.recv(65536)
                        if not part:
                            return
                        buf += part
                    head, _, buf = buf.partition(b'\r\n\r\n')
                    lines = head.decode('latin-1').split('\r\n')
                    method, target, version = lines[0].split(' ')
                    fields = []
                    for line in lines[1:]:
                        name, _, value = line.partition(':')
                        fields.append((name.strip(), value.strip()))
                    lower = {n.lower(): v for n, v in fields}
                    if credentials:
                        got = lower.get('proxy-authorization', '')
                        if got != 'Basic ' + base64.b64encode(credentials.encode()).decode():
                            c.sendall(b'HTTP/1.1 407 Proxy Authentication Required\r\n'
                                      b'Proxy-Authenticate: Basic realm="run_blocks"\r\nContent-Length: 0\r\n\r\n')
                            continue
                    if method == 'CONNECT':
                        host, _, port = target.rpartition(':')
                        try:
                            t = socket.create_connection((host.strip('[]'), int(port)), timeout=5)
                            t.settimeout(None)
                        except OSError:
                            c.sendall(b'HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n')
                            continue
                        c.sendall(b'HTTP/1.1 200 Connection established\r\n\r\n')
                        if buf:
                            t.sendall(buf)
                        relay(c, t)
                        return
                    if not target.startswith('http://'):
                        c.sendall(b'HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n')
                        continue
                    rest = target[len('http://'):]
                    authority, slash, path = rest.partition('/')
                    host, _, port = authority.rpartition(':') if ':' in authority.split(']')[-1] else (authority, '', '80')
                    length = int(lower.get('content-length', '0'))
                    while len(buf) < length:
                        part = c.recv(65536)
                        if not part:
                            return
                        buf += part
                    body, buf = buf[:length], buf[length:]
                    out = '%s /%s HTTP/1.1\r\n' % (method, path)
                    for n, v in fields:
                        if n.lower() not in ('proxy-authorization', 'proxy-connection', 'connection'):
                            out += '%s: %s\r\n' % (n, v)
                    out += 'Connection: close\r\n\r\n'
                    try:
                        t = socket.create_connection((host.strip('[]'), int(port)), timeout=5)
                    except OSError:
                        c.sendall(b'HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n')
                        continue
                    t.sendall(out.encode('latin-1') + body)
                    answer = b''
                    while True:
                        part = t.recv(65536)
                        if not part:
                            break
                        answer += part
                    t.close()
                    # the origin's answer read to its close: written back with
                    # its length, the connection kept
                    ahead, _, abody = answer.partition(b'\r\n\r\n')
                    alines = [l for l in ahead.decode('latin-1').split('\r\n')
                              if not l.lower().startswith(('content-length:', 'transfer-encoding:', 'connection:'))]
                    if any(l.lower().startswith('transfer-encoding:') for l in ahead.decode('latin-1').split('\r\n')):
                        decoded, rest_ = b'', abody
                        while True:
                            size_line, _, rest_ = rest_.partition(b'\r\n')
                            size = int(size_line.split(b';')[0], 16)
                            if size == 0:
                                break
                            decoded += rest_[:size]
                            rest_ = rest_[size + 2:]
                        abody = decoded
                    c.sendall(('\r\n'.join(alines) + '\r\nContent-Length: %d\r\n\r\n' % len(abody)).encode('latin-1') + abody)
            except (OSError, ValueError):
                pass

    server = socketserver.ThreadingTCPServer(('127.0.0.1', 0), Handler)
    server.daemon_threads = True
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


SLAPDS = []   # the server processes started (slapd, the AMQP broker, the NATS server), stopped before the next page and at the end


def stop_slapds():
    while SLAPDS:
        proc, directory = SLAPDS.pop()
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        shutil.rmtree(directory, ignore_errors=True)


atexit.register(stop_slapds)


def serve_slapd(root):
    """OpenLDAP's slapd on a free port of the loopback, over a fresh copy of
    tools/run_blocks_ldap.ldif: the port"""
    binary = next((p for p in ('/usr/libexec/slapd', '/usr/sbin/slapd') if os.path.exists(p)), None)
    schema = next((p for p in ('/etc/openldap/schema', '/etc/ldap/schema') if os.path.exists(os.path.join(p, 'inetorgperson.schema'))), None)
    if not binary or not schema or not shutil.which('ldapadd'):
        raise OSError('--slapd: no slapd, its schema or ldapadd here')
    directory = tempfile.mkdtemp(prefix='run_blocks-slapd-')
    os.mkdir(os.path.join(directory, 'db'))
    secret = '{SSHA}r8pO/3FjAPRxOr45AY8gLXKnCQ3Kvlvn'
    with open(os.path.join(directory, 'slapd.conf'), 'w') as f:
        f.write(''.join('include %s/%s.schema\n' % (schema, n) for n in ('core', 'cosine', 'inetorgperson')))
        f.write('pidfile %s/slapd.pid\nargsfile %s/slapd.args\n' % (directory, directory))
        f.write('access to attrs=userPassword by self write by anonymous auth by * none\naccess to * by * read\n')
        f.write('database ldif\nsuffix "dc=example,dc=com"\nrootdn "cn=admin,dc=example,dc=com"\n')
        f.write('rootpw %s\ndirectory %s/db\n' % (secret, directory))
    port = free_port()
    url = 'ldap://127.0.0.1:%d/' % port
    log = open(os.path.join(directory, 'slapd.log'), 'w')
    proc = subprocess.Popen([binary, '-f', os.path.join(directory, 'slapd.conf'), '-h', url, '-d', '0'], stdout=log, stderr=subprocess.STDOUT)
    SLAPDS.append((proc, directory))
    deadline = time.time() + 10
    while True:
        try:
            socket.create_connection(('127.0.0.1', port), timeout=1).close()
            break
        except OSError:
            if time.time() > deadline or proc.poll() is not None:
                raise OSError('--slapd: slapd did not start (%s)' % os.path.join(directory, 'slapd.log'))
            time.sleep(0.05)
    r = subprocess.run(['ldapadd', '-x', '-H', url, '-D', 'cn=admin,dc=example,dc=com', '-w', 'secret',
                        '-f', os.path.join(root, 'tools', 'run_blocks_ldap.ldif')], capture_output=True, text=True)
    if r.returncode != 0:
        raise OSError('--slapd: ldapadd failed: ' + r.stderr)
    return port


SERVERS = {}   # the compiled run_blocks_servers, by root
LIBRARIES = {}   # the library the programs link, by root


def sgcl_library(root, jobs=4, sim=False, build=None):
    """The archives the programs link, a list (DESIGN 570, 931): the archive
    of the optional headers' units, libsgcl_tables.a, where the directory has
    one (a build of the tree before DESIGN 931 has none), then the library,
    <root>/build-docs/libsgcl.a,
    configured and built by CMake as the programs are compiled (clang++,
    -O1, NDEBUG not defined), brought up to date once per run; for a page of
    sgcl::sim (--sim, DESIGN 609) the simulation's variant,
    <root>/build-docs-sim/libsgcl_sim.a (and libsgcl_sim_tables.a), built the
    same way. The units come first, so that a linker that reads an archive
    once (GNU ld) finds what they call in the library after them. `build` (--build)
    names a configured directory whose archives are linked instead, brought up
    to date in its own configuration; it is never configured here"""
    lib = LIBRARIES.get((root, sim))
    if lib:
        return lib
    if build and not sim:
        if not os.path.exists(os.path.join(build, 'CMakeCache.txt')):
            raise OSError('--build %s: not a configured build directory (no CMakeCache.txt); configure it first, '
                          'e.g. cmake --preset agent-release' % build)
    else:
        build = os.path.join(root, 'build-docs-sim' if sim else 'build-docs')
    if not os.path.exists(os.path.join(build, 'CMakeCache.txt')):
        c = subprocess.run(['cmake', '-S', root, '-B', build, '-DCMAKE_BUILD_TYPE=', '-DCMAKE_CXX_COMPILER=clang++',
                            '-DCMAKE_CXX_FLAGS=-O1', '-DSGCL_BUILD_TESTS=OFF', '-DSGCL_BUILD_BENCHMARKS=OFF']
                           + (['-DSGCL_BUILD_SIMULATION=ON'] if sim else []),
                           capture_output=True, text=True)
        if c.returncode != 0:
            raise OSError('the library did not configure: %s' % c.stderr[:2000])
    wrapper = shlex.split(os.environ.get('SGCL_BUILD_WRAPPER', ''))
    name = 'sgcl_sim' if sim else 'sgcl'
    c = subprocess.run(wrapper + ['cmake', '--build', build, '-j', str(jobs), '--target', name, name + '_tables'],
                       capture_output=True, text=True)
    if c.returncode != 0:
        raise OSError('the library did not build: %s' % (c.stdout[-2000:] + c.stderr[-2000:]))
    tables = os.path.join(build, 'lib%s_tables.a' % name)
    lib = ([tables] if os.path.exists(tables) else []) + [os.path.join(build, 'lib%s.a' % name)]
    LIBRARIES[(root, sim)] = lib
    return lib


SYSTEM_LIBRARIES = (['-framework', 'ImageIO', '-framework', 'CoreGraphics', '-framework', 'CoreFoundation',
                     '-framework', 'Accelerate', '-framework', 'Security', '-framework', 'CoreServices', '-framework', 'Foundation']
                    if sys.platform == 'darwin' else ['-lpthread'])


def page_flags(base, root, o, flags):
    """What a page's programs are linked with: the library's flags, or for a
    page of sgcl::sim (--sim) its variant's and SGCL_SIMULATION=1, as the
    library's CMake target gives them to a program"""
    if not o.get('sim'):
        return flags
    return sgcl_library(root, base['jobs'], True) + ['-DSGCL_SIMULATION=1'] + SYSTEM_LIBRARIES


def serve_tool(root, kind):
    """The tests' AMQP broker or NATS server on a free port of the loopback,
    from tools/run_blocks_servers.cpp: the port"""
    exe = SERVERS.get(root)
    if exe is None:
        exe = os.path.join(tempfile.mkdtemp(prefix='run_blocks-servers-'), 'run_blocks_servers')
        flags = sgcl_library(root) + (['-framework', 'ImageIO', '-framework', 'CoreGraphics', '-framework', 'CoreFoundation', '-framework', 'Accelerate',
                                         '-framework', 'Security', '-framework', 'CoreServices', '-framework', 'Foundation'] if sys.platform == 'darwin' else ['-lpthread'])
        c = subprocess.run(['clang++', '-std=c++20', '-O1', '-I' + root, os.path.join(root, 'tools', 'run_blocks_servers.cpp'), '-o', exe] + flags,
                           capture_output=True, text=True)
        if c.returncode != 0:
            raise OSError('--%s: run_blocks_servers did not compile: %s' % (kind, c.stderr[:2000]))
        SERVERS[root] = exe
    proc = subprocess.Popen([exe, kind], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    SLAPDS.append((proc, tempfile.mkdtemp(prefix='run_blocks-%s-' % kind)))
    line = proc.stdout.readline()
    m = re.match(r'port (\d+)', line)
    if not m:
        raise OSError('--%s: the server did not start: %s' % (kind, line))
    return int(m.group(1))


def serve_ntp():
    """An SNTP server on a free port of the loopback, in a thread: the port"""
    import struct
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(('127.0.0.1', 0))

    def ntp(t):
        t += 2208988800
        return (int(t) << 32) | int((t - int(t)) * (1 << 32))

    def loop():
        while True:
            try:
                data, addr = sock.recvfrom(512)
            except OSError:
                return
            if len(data) < 48:
                continue
            now = time.time()
            reply = struct.pack('!BBbbII4sQ8sQQ', (4 << 3) | 4, 2, 6, -20, 0, 0, bytes([127, 0, 0, 1]), ntp(now - 64), data[40:48], ntp(now), ntp(time.time()))
            sock.sendto(reply, addr)

    threading.Thread(target=loop, daemon=True).start()
    return sock.getsockname()[1]


def options(args, into):
    """The options of a command line or of a page's directive, into a dict"""
    i = 0
    while i < len(args):
        a = args[i]
        if a == '--root':
            into['root'] = os.path.abspath(args[i + 1])
            i += 1
        elif a == '--build':
            into['build'] = os.path.abspath(args[i + 1])
            i += 1
        elif a == '--tmp':
            into['tmp'] = True
        elif a == '--sim':
            into['sim'] = True
        elif a == '--fill':
            into['fill'] = True
        elif a == '--strict':
            into['strict'] = True
        elif a == '--changed':
            into['changed'] = True
        elif a == '--serve':
            url, path = args[i + 1].split('=', 1)
            into['serve'].append((url, path))
            i += 1
        elif a == '--echo':
            into['echo'].append(args[i + 1])
            i += 1
        elif a == '--tls':
            into['tls'].append(args[i + 1])
            i += 1
        elif a == '--socks5':
            into['socks5'].append(args[i + 1])
            i += 1
        elif a == '--proxy':
            into['proxy'].append(args[i + 1])
            i += 1
        elif a == '--slapd':
            into['slapd'].append(args[i + 1])
            i += 1
        elif a == '--ntp':
            into['ntp'].append(args[i + 1])
            i += 1
        elif a == '--pkcs11':
            into['pkcs11'].append(args[i + 1])
            i += 1
        elif a in ('--amqp', '--nats'):
            into[a[2:]].append(args[i + 1])
            i += 1
        elif a == '-j':
            into['jobs'] = max(1, int(args[i + 1]))
            i += 1
        elif a == '--cap':
            into['cap'] = float(args[i + 1])
            if not into['cap'] > 0:
                raise SystemExit('run_blocks: --cap %s: a number of seconds above 0' % args[i + 1])
            i += 1
        elif a == '--skip':
            into['skip'].add(int(args[i + 1]))
            i += 1
        else:
            into['pages'].append(a)
        i += 1
    return into


def local_servers(o, root):
    """The rewrites of the URLs the options name to the local servers
    started for them, and the environment the programs run in"""
    rewrites, env = [], dict(os.environ)
    if o['serve'] or o['echo']:
        files, echoes = {}, set()
        for n, (url, path) in enumerate(o['serve']):
            local = '/%d/%s' % (n, url.rstrip('/').rsplit('/', 1)[-1])
            files[local] = open(path if os.path.isabs(path) else os.path.join(root, path), 'rb').read()
            rewrites.append((url, local))
        for n, url in enumerate(o['echo']):
            local = '/echo%d/%s' % (n, url.rstrip('/').rsplit('/', 1)[-1])
            echoes.add(local)
            rewrites.append((url, local))
        server = serve_files(files, echoes)
        port = server.server_address[1]
        rewrites = [(url, 'http://127.0.0.1:%d%s' % (port, local)) for url, local in rewrites]
    if o['tls']:
        for spec in o['tls']:
            address, _, hello = spec.partition('=')
            server = serve_tls(root, hello.replace('\\n', '\n').encode() if hello else None)
            rewrites.append((address, 'localhost:%d' % server.server_address[1]))
        env['SSL_CERT_FILE'] = os.path.join(root, 'tests', 'net', 'tls_testdata', 'ca.pem')
    for spec in o['socks5']:
        address, _, credentials = spec.partition('=')
        server = serve_socks5(credentials or None)
        rewrites.append((address, '127.0.0.1:%d' % server.server_address[1]))
    for spec in o['proxy']:
        address, _, credentials = spec.partition('=')
        server = serve_proxy(credentials or None)
        rewrites.append((address, '127.0.0.1:%d' % server.server_address[1]))
    stop_slapds()   # the previous page's
    for address in o['slapd']:
        rewrites.append((address, '127.0.0.1:%d' % serve_slapd(root)))
    for host in o['ntp']:
        rewrites.append((host, '127.0.0.1:%d' % serve_ntp()))
    for kind in ('amqp', 'nats'):
        for address in o[kind]:
            rewrites.append((address, '127.0.0.1:%d' % serve_tool(root, kind)))
    for path in o['pkcs11']:
        rewrites.append((path, pkcs11_token(root)))
    return rewrites, env


TOKENS = {}   # the compiled PKCS #11 test token, by root


def pkcs11_token(root):
    """The tests' PKCS #11 token (tests/crypto/pkcs11_token/token.cpp, over
    OpenSSL's libcrypto: SGCL_OPENSSL_ROOT, else Homebrew's openssl@3), a
    module compiled once per run: its path, which replaces the module path a
    page's program names (--pkcs11 PATH). Each program is a process of its
    own, so each finds the token fresh: the token "signing", PIN 1234"""
    lib = TOKENS.get(root)
    if lib is None:
        ssl = os.environ.get('SGCL_OPENSSL_ROOT', '/opt/homebrew/opt/openssl@3')
        lib = os.path.join(tempfile.mkdtemp(prefix='run_blocks-pkcs11-'), 'libsgcl_test_token.so')
        c = subprocess.run(['clang++', '-std=c++20', '-O1', '-shared', '-fPIC', '-I' + root, '-I' + os.path.join(ssl, 'include'),
                            os.path.join(root, 'tests', 'crypto', 'pkcs11_token', 'token.cpp'), '-o', lib, '-L' + os.path.join(ssl, 'lib'), '-lcrypto'],
                           capture_output=True, text=True)
        if c.returncode != 0:
            raise OSError('--pkcs11: the test token did not compile: %s' % c.stderr[:2000])
        TOKENS[root] = lib
    return lib


SERVER_OPTIONS = ('serve', 'echo', 'tls', 'socks5', 'proxy', 'slapd', 'amqp', 'nats', 'ntp', 'pkcs11')


def compile_command(root, src, exe, flags):
    return ['clang++', '-std=c++20', '-O1', '-Wall', '-Wno-unused-variable', '-I' + root, src, '-o', exe] + flags


def page_settings(base, root, path):
    """The options of a page: the command line's, then its line in run_blocks.pages"""
    o = {'tmp': base['tmp'], 'sim': base.get('sim', False), 'skip': set(base['skip']), 'pages': []}
    for k in SERVER_OPTIONS:
        o[k] = list(base[k])
    options(page_options(root, path), o)
    return o


def as_in_head(root, path):
    """The programs of the page in git HEAD, (code, label, answer) each"""
    found = set()
    rel = os.path.relpath(path, root)
    h = subprocess.run(['git', '-C', root, 'show', 'HEAD:' + rel], capture_output=True, text=True)
    if h.returncode == 0:
        head_answered = {m.start(): m for m in BLOCK.finditer(h.stdout)}
        for hp in PROGRAM.finditer(h.stdout):
            hm = head_answered.get(hp.start())
            found.add((hp.group(1), hm.group(2) if hm else None, hm.group(3) if hm else None))
    return found


def to_compile(base, root, pages):
    """The programs of the pages a run compiles, (path, k, sim) each: all but
    those --skip names, those under another label (UNCHECKED) and, with
    --changed, those as in HEAD. None: the library is not built (DESIGN 1149)"""
    found = []
    for page in pages:
        path = page if os.path.isabs(page) else os.path.join(root, page)
        o = page_settings(base, root, path)
        text = open(path).read()
        answered = {m.start(): m for m in BLOCK.finditer(text)}
        labelled = {m.start(): m for m in LABELLED.finditer(text)}
        head = as_in_head(root, path) if base['changed'] else set()
        for k, p in enumerate(PROGRAM.finditer(text)):
            m = answered.get(p.start())
            if k in o['skip'] or (m is None and p.start() in labelled):
                continue
            if base['changed'] and ((p.group(1), None, None) if m is None else (m.group(1), m.group(2), m.group(3))) in head:
                continue
            found.append((path, k, bool(o.get('sim'))))
    return found


def run_capped(argv, cap, **kw):
    """A program run in a process group of its own, its stdout and stderr
    into one file: (exit status, what it wrote), or (None, what it wrote) when
    it did not end within `cap` seconds. The group is killed then, and on any
    way out of here (a SIGTERM of the run too), so a child the program started
    in its group does not outlive it; one that left the group (a session or a
    group of its own) does (DESIGN 1149, fix round 1)"""
    out = tempfile.NamedTemporaryFile(mode='w+b', suffix='.out', delete=False)
    proc = subprocess.Popen(argv, stdout=out, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL,
                            start_new_session=True, **kw)
    try:
        try:
            status = proc.wait(timeout=cap)
        except subprocess.TimeoutExpired:
            status = None
    finally:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass
        proc.wait()
    out.seek(0)
    written = out.read().decode('utf-8', 'replace')
    out.close()
    os.remove(out.name)
    return status, written


def block_name(root, path, text, start, k):
    """A program named in a failure: its page's path, the line of its block and its number on the page"""
    return '%s:%d: program %d' % (os.path.relpath(path, root), text.count('\n', 0, start) + 1, k)


def precompile(base, root, pages, work, flags):
    """Every program whose text does not wait for its page's servers, compiled
    base['jobs'] at a time: (path, k) -> (code, exe, the compiler's result)"""
    tasks = []
    for page in pages:
        path = page if os.path.isabs(page) else os.path.join(root, page)
        o = page_settings(base, root, path)
        if any(o[k] for k in SERVER_OPTIONS):
            continue
        text = open(path).read()
        answered = {m.start(): m for m in BLOCK.finditer(text)}
        labelled = {m.start(): m for m in LABELLED.finditer(text)}
        head = as_in_head(root, path) if base['changed'] else set()
        for k, p in enumerate(PROGRAM.finditer(text)):
            m = answered.get(p.start())
            if k in o['skip'] or (m is None and p.start() in labelled):
                continue
            code, kind, expected = (p.group(1), None, None) if m is None else (m.group(1), m.group(2), m.group(3))
            if kind == 'A request to it' or (base['changed'] and (code, kind, expected) in head):
                continue
            d = os.path.join(work, 'pre%d' % len(tasks))
            os.mkdir(d)
            name = page_name(path) + '_%d' % k
            src, exe = os.path.join(d, name + '.cpp'), os.path.join(d, name)
            open(src, 'w').write(code)
            tasks.append(((path, k), code, src, exe, page_flags(base, root, o, flags)))
    done = {}
    if len(tasks) < 2 or base['jobs'] < 2:
        return done
    # A run ended meanwhile (SIGTERM, Ctrl-C: an exception here) cancels the
    # compiles still queued and kills the running ones before it goes on to
    # its exit: a pool left to finish ran every queued compile first, the
    # work tree kept for minutes (and left, when a time limit killed it then)
    children, lock, stopping = set(), threading.Lock(), [False]

    def compile_one(command):
        with lock:
            if stopping[0]:
                raise RuntimeError('the run is ending')
            proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            children.add(proc)
        try:
            out, err = proc.communicate()
        finally:
            with lock:
                children.discard(proc)
        return subprocess.CompletedProcess(command, proc.returncode, out, err)

    pool = concurrent.futures.ThreadPoolExecutor(base['jobs'])
    try:
        running = {pool.submit(compile_one, compile_command(root, src, exe, page_flags_of)): (key, code, exe)
                   for key, code, src, exe, page_flags_of in tasks}
        for f in concurrent.futures.as_completed(running):
            key, code, exe = running[f]
            done[key] = (code, exe, f.result())
    except BaseException:
        pool.shutdown(wait=False, cancel_futures=True)
        with lock:
            stopping[0] = True
            for proc in children:
                proc.kill()
        pool.shutdown(wait=True)
        raise
    pool.shutdown(wait=True)
    return done


def main():
    args = sys.argv[1:]
    if not args or '--help' in args or '-h' in args:
        print(__doc__.strip())
        return 0
    base = options(args, {'root': ROOT, 'tmp': False, 'fill': False, 'strict': False, 'changed': False, 'serve': [], 'echo': [], 'tls': [], 'socks5': [], 'proxy': [], 'slapd': [], 'amqp': [], 'nats': [], 'ntp': [], 'pkcs11': [], 'skip': set(), 'pages': [], 'jobs': 4, 'build': None, 'cap': 300.0})
    root, fill, pages = base['root'], base['fill'], base['pages']

    work = tempfile.mkdtemp(prefix='run_blocks-')
    # Everything a run makes lies in `work` and goes with it: the programs,
    # objects and logs (~40 MB each), the servers' directories and the
    # compiled run_blocks_servers (tempfile's default directory from here
    # on), and what the compilers and the programs write to the temporary
    # directory (TMPDIR, inherited by every child). The servers stop first, so
    # nothing writes into the tree as it is removed; SIGTERM and SIGHUP end
    # the run through the same exit (a run killed by a time limit used to
    # leave its tree). SGCL_RUN_BLOCKS_KEEP=1 keeps it.
    tempfile.tempdir = work
    os.environ['TMPDIR'] = work
    if os.environ.get('SGCL_RUN_BLOCKS_KEEP') != '1':
        def clean():
            stop_slapds()
            shutil.rmtree(work, ignore_errors=True)
        atexit.register(clean)
        for sig in (signal.SIGTERM, signal.SIGHUP):
            signal.signal(sig, lambda number, frame: sys.exit(128 + number))
    if base['build'] and not os.path.exists(os.path.join(base['build'], 'CMakeCache.txt')):
        print('run_blocks: --build %s: not a configured build directory (no CMakeCache.txt); configure it first, '
              'e.g. cmake --preset agent-release' % base['build'], file=sys.stderr)
        return 2
    # the library is built only for a program to compile, and the plain one
    # only when a program of a page without --sim is among them
    wanted = to_compile(base, root, pages)
    if not wanted:
        print('run_blocks: no program of the pages given is compiled: the library is not built')
    library = []
    if any(not sim for _, _, sim in wanted):
        try:
            library = sgcl_library(root, base['jobs'], build=base['build'])
        except OSError as e:
            if not base['build']:
                raise
            print('run_blocks: %s' % e, file=sys.stderr)
            return 2
    flags = library + SYSTEM_LIBRARIES
    compiled = precompile(base, root, pages, work, flags)
    bad = 0
    unchecked = 0
    for page in pages:
        path = page if os.path.isabs(page) else os.path.join(root, page)
        text = open(path).read()
        o = {'tmp': base['tmp'], 'sim': base.get('sim', False), 'serve': list(base['serve']), 'echo': list(base['echo']), 'tls': list(base['tls']), 'socks5': list(base['socks5']), 'proxy': list(base['proxy']), 'slapd': list(base['slapd']), 'amqp': list(base['amqp']), 'nats': list(base['nats']), 'ntp': list(base['ntp']), 'pkcs11': list(base['pkcs11']), 'skip': set(base['skip']), 'pages': []}
        options(page_options(root, path), o)
        tmp = o['tmp']
        cap = o.get('cap', base['cap'])   # a page's line in run_blocks.pages may give its own
        rewrites, env = local_servers(o, root)
        answered = {m.start(): m for m in BLOCK.finditer(text)}
        labelled = {m.start(): m for m in LABELLED.finditer(text)}
        # --changed: a program whose text and answer are as in HEAD is not compiled again
        as_in_head = set()
        if base['changed']:
            rel = os.path.relpath(path, root)
            h = subprocess.run(['git', '-C', root, 'show', 'HEAD:' + rel], capture_output=True, text=True)
            if h.returncode == 0:
                head_answered = {m.start(): m for m in BLOCK.finditer(h.stdout)}
                for hp in PROGRAM.finditer(h.stdout):
                    hm = head_answered.get(hp.start())
                    as_in_head.add((hp.group(1), hm.group(2) if hm else None, hm.group(3) if hm else None))
        for k, p in enumerate(PROGRAM.finditer(text)):
            name = page_name(path) + '_%d' % k
            if k in o['skip']:
                print(name, 'skipped')
                continue
            m = answered.get(p.start())
            if m is None and p.start() in labelled:
                line = text.count('\n', 0, p.start()) + 1
                print('%s:%d UNCHECKED: the answer of a program under "%s:", which the checker does not read (it reads "Output:" with a ```text block)' % (os.path.relpath(path, root), line, labelled[p.start()].group(1)))
                unchecked += 1
                continue
            if m is None:
                code, kind, expected = p.group(1), None, None   # no answer block: run, not compared
            else:
                code, kind, expected = m.group(1), m.group(2), m.group(3)
            if base['changed'] and (code, kind, expected) in as_in_head:
                print(name, 'as in HEAD, not compiled')
                continue
            request = None
            its_output = None
            if kind == 'A request to it':
                request = requests_of(expected)
                page_port = None
                for argv, _ in request:
                    for a in argv:
                        u = re.match(r'https?://(?:localhost|127\.0\.0\.1):(\d+)', a)
                        if u and page_port is None:
                            page_port = u.group(1)
                if not request or any(argv[0] != 'curl' for argv, _ in request) or page_port is None:
                    print(name, 'BLOCK: lines `$ curl ... http://localhost:<port>/...`, curl only')
                    bad += 1
                    continue
                port = str(free_port())
                code = code.replace(':' + page_port, ':' + port)
                request = [([a.replace(':' + page_port, ':' + port) for a in argv], want) for argv, want in request]
                m_out = ITS_OUTPUT.match(text, m.end())
                its_output = m_out.group(1) if m_out else None
            for url, local in rewrites:
                code = code.replace(url, local)
            src = os.path.join(work, name + '.cpp')
            exe = os.path.join(work, name)
            ready = compiled.get((path, k))
            if ready and ready[0] == code:
                exe, c = ready[1], ready[2]
            else:
                open(src, 'w').write(code)
                c = subprocess.run(compile_command(root, src, exe, page_flags(base, root, o, flags)), capture_output=True, text=True)
            if c.returncode != 0 or c.stderr.strip():
                print(name, 'COMPILE', c.stderr[:3000])
                bad += 1
                if c.returncode != 0:
                    continue
            cwd = root
            if tmp:
                cwd = tempfile.mkdtemp(dir=work)
                os.symlink(os.path.join(root, 'tests'), os.path.join(cwd, 'tests'))
            if request:
                log = open(os.path.join(work, name + '.log'), 'w+')
                proc = subprocess.Popen([exe], cwd=cwd, stdout=log, stderr=subprocess.STDOUT, env=env,
                                        start_new_session=True)
                got, failed = [], None
                ends = time.time() + cap
                try:   # the page's server stopped however the requests end (a SIGTERM too), before its tree goes
                    for n, (argv, want) in enumerate(request):
                        if time.time() > ends:
                            failed = 'TIMEOUT: the requests did not end within %g s (--cap)' % cap
                            break
                        deadline = time.time() + 20
                        while True:
                            r = subprocess.run(argv[:1] + ['--max-time', '10'] + argv[1:], cwd=root, capture_output=True, text=True)
                            # 7: nothing listens yet; the first request waits for the server
                            if r.returncode != 7 or n or time.time() > deadline or proc.poll() is not None:
                                break
                            time.sleep(0.05)
                        if r.returncode != 0:
                            failed = ' '.join(argv) + ': curl exit %d %s' % (r.returncode, r.stderr[:300])
                            break
                        got.append((want, r.stdout))
                    time.sleep(0.3)   # what the server writes after its answer (a log line)
                finally:
                    try:   # the server and every child it started in its group
                        os.killpg(proc.pid, signal.SIGKILL)
                    except (ProcessLookupError, PermissionError):
                        pass
                    proc.wait()
                log.seek(0)
                written = log.read()
                if failed:
                    print('%s (%s) NO ANSWER' % (block_name(root, path, text, p.start(), k), name), failed, written[:500])
                    bad += 1
                    continue
                differs = [(w, g) for w, g in got if masked(w) != masked(g)]
                if its_output is not None and masked(its_output) != masked(written):
                    differs.append((its_output, written))
                if differs:
                    for w, g in differs:
                        print(name, 'DIFFERS\n--- page\n' + w + '--- program\n' + g)
                    bad += 1
                else:
                    print(name, 'ok')
                continue
            else:
                # stdout and stderr in one stream, in the order written: a
                # log line on io::stderr is part of what the page shows
                status, out = run_capped([exe], cap, cwd=cwd, env=env)
                if status is None:
                    print('%s (%s) TIMEOUT: still running after %g s (--cap), killed with every process of its group'
                          % (block_name(root, path, text, p.start(), k), name, cap))
                    if out:
                        print(out[:1000])
                    bad += 1
                    continue
                if status != 0:
                    print(name, 'EXIT', status, out[:1000])
                    bad += 1
                    continue
            if kind is None:
                # no answer block: run to its end, not compared
                print(name, 'ok (run only, not compared)')
                continue
            if '{{' in expected:
                if fill and not request:
                    out = out.replace('\r\n', '\n')   # a page holds plain line ends (masked)
                    text = text.replace(m.group(0), m.group(0).replace('```text\n' + expected, '```text\n' + out))
                    open(path, 'w').write(text)
                    print(name, 'FILLED:\n' + out)
                else:
                    print(name, 'OUTPUT (placeholder):\n' + out)
            elif kind == 'Sample output':
                # one run's output: run to its end, not compared
                print(name, 'ok (sample output, not compared)')
            elif masked(out) != masked(expected):
                print(name, 'DIFFERS\n--- page\n' + expected + '--- program\n' + out)
                bad += 1
            else:
                print(name, 'ok')
    print('bad', bad)
    if unchecked:
        print('unchecked', unchecked)
    return 1 if bad or (base['strict'] and unchecked) else 0


if __name__ == '__main__':
    sys.exit(main())
