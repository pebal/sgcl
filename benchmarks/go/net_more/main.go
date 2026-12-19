// The net module's phase 1b counterparts in Go, the standard library alone
// (benchmarks/net/net_more.cpp has the SGCL side, the same cases and
// bytes). Prints one line, ns per operation.
//
//	proxy_header [n]      a PROXY v2 header (TCP over IPv4, ALPN and authority TLVs, CRC32C checked) and a v1
//	                      line (TCP6) read in turn by a reader by hand: per header
//	ip_set_contains [n]   a binary trie by hand over netip.Addr of 1000 IPv4 and 1000 IPv6 networks: per lookup
//	prefix_map_lookup [n] the same trie with values, the longest prefix: per lookup
//	scram_derive [n]      StoredKey and ServerKey of a password, SCRAM-SHA-256, 4096 iterations, a salt
//	                      of 16 bytes (crypto/pbkdf2, crypto/hmac, crypto/sha256): per derivation
//	scram_exchange [n]    a whole SCRAM-SHA-256 exchange of 4096 iterations by hand (crypto/pbkdf2,
//	                      crypto/hmac, crypto/sha256), the server's keys derived once: per exchange
//	bind_json [n]         json.NewDecoder(r.Body).Decode of the order into a struct, httptest's request: per request
//	bind_form [n]         r.ParseForm and strconv into the struct: per request
//	bind_query [n]        r.URL.Query() and strconv into the struct: per request
//	resp_json [n]         json.NewEncoder(w).Encode of the struct into httptest's recorder: per response
//	mw_security [n]       eight security headers set by a func(http.Handler) http.Handler: per request
//	mw_real_ip [n]        X-Forwarded-For read from the right through trusted prefixes: per request
//	mw_timeout [n]        http.TimeoutHandler of 5 s: per request
//	fwd_proxy_get [n]     GET of a 13-byte body through httputil.ReverseProxy used as a forward proxy (the
//	                      absolute-form URL kept), the origin and the proxy net/http servers on the loopback: per request
//	put_stream_64k [n]    an http.Client PUT of 64 KiB from a bytes.Reader to a net/http server on the loopback
//	                      that reads it to io.Discard and answers "ok", one kept connection: per request
//	put_stream_16m [n]    the same of 16 MiB
//	put_mem_16m [n]       the same (the sgcl side's body a string in memory; Go's the same bytes.Reader)
//	bearer_jwt [n]        an ES256 at+jwt access token checked by hand (the JWS split, ecdsa.Verify, typ, iss,
//	                      aud, exp, scope): per request
//	hdr_get_ctext [n]     http.Header.Get of four names (one missing) in a head of ten fields: per lookup (one
//	                      case for hdr_get_ctext and hdr_get_kept, a Go string being both)
//	req_ctext [n]         http.NewRequest of "GET" and a short absolute URL: per request (req_kept the same)
//	req_cookie_ctext [n]  Request.Cookie of four names (one missing) in a Cookie field of four: per lookup
//	                      (req_cookie_kept the same)
//	serve_file_kept [n]   http.ServeFile of a file of 1 MB in $TMPDIR, a Range of 1000 bytes, into httptest's
//	                      recorder: per request
package main

import (
	"bytes"
	"context"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/hmac"
	"crypto/md5"
	"crypto/pbkdf2"
	cryptorand "crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"hash/crc32"
	"io"
	"math/big"
	"math/rand/v2"
	"net"
	"net/http"
	"net/http/httptest"
	"net/http/httputil"
	"net/netip"
	"net/url"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"syscall"
	"time"
)

func cpuSeconds() float64 {
	var ru syscall.Rusage
	syscall.Getrusage(syscall.RUSAGE_SELF, &ru)
	return float64(ru.Utime.Sec) + float64(ru.Utime.Usec)*1e-6 + float64(ru.Stime.Sec) + float64(ru.Stime.Usec)*1e-6
}

func report(what string, wall float64, ops float64) {
	fmt.Printf("net %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall*1e9/ops, ops/wall, wall, cpuSeconds())
}

// --- PROXY protocol ------------------------------------------------------------------------------

var v2sig = []byte("\r\n\r\n\x00\r\nQUIT\n")
var castagnoli = crc32.MakeTable(crc32.Castagnoli)

type ppHeader struct {
	src, dst netip.AddrPort
	tlvs     [][2][]byte
}

func v2Bytes() []byte {
	var b bytes.Buffer
	b.Write(v2sig)
	b.WriteByte(0x21)
	b.WriteByte(0x11)
	var body bytes.Buffer
	body.Write([]byte{198, 51, 100, 22, 203, 0, 113, 7})
	binary.Write(&body, binary.BigEndian, uint16(35646))
	binary.Write(&body, binary.BigEndian, uint16(443))
	for _, t := range []struct {
		k byte
		v string
	}{{1, "h2"}, {2, "api.example.com"}} {
		body.WriteByte(t.k)
		binary.Write(&body, binary.BigEndian, uint16(len(t.v)))
		body.WriteString(t.v)
	}
	body.Write([]byte{3, 0, 4, 0, 0, 0, 0})
	binary.Write(&b, binary.BigEndian, uint16(body.Len()))
	b.Write(body.Bytes())
	out := b.Bytes()
	sum := crc32.Checksum(out, castagnoli)
	binary.BigEndian.PutUint32(out[len(out)-4:], sum)
	return out
}

func parseV2(p []byte) (ppHeader, int, bool) {
	var h ppHeader
	if len(p) < 16 || !bytes.Equal(p[:12], v2sig) || p[12]>>4 != 2 {
		return h, 0, false
	}
	n := 16 + int(binary.BigEndian.Uint16(p[14:16]))
	if len(p) < n || p[13] != 0x11 || n < 28 {
		return h, 0, false
	}
	a := p[16:n]
	h.src = netip.AddrPortFrom(netip.AddrFrom4([4]byte(a[0:4])), binary.BigEndian.Uint16(a[8:10]))
	h.dst = netip.AddrPortFrom(netip.AddrFrom4([4]byte(a[4:8])), binary.BigEndian.Uint16(a[10:12]))
	rest := a[12:]
	for len(rest) > 0 {
		if len(rest) < 3 {
			return h, 0, false
		}
		k := rest[0]
		l := int(binary.BigEndian.Uint16(rest[1:3]))
		if len(rest) < 3+l {
			return h, 0, false
		}
		v := rest[3 : 3+l]
		if k == 3 {
			if l != 4 {
				return h, 0, false
			}
			want := binary.BigEndian.Uint32(v)
			c := crc32.Update(0, castagnoli, p[:n-len(rest)+3])
			c = crc32.Update(c, castagnoli, []byte{0, 0, 0, 0})
			c = crc32.Update(c, castagnoli, rest[3+l:])
			if c != want {
				return h, 0, false
			}
		} else if k != 4 {
			h.tlvs = append(h.tlvs, [2][]byte{{k}, append([]byte(nil), v...)})
		}
		rest = rest[3+l:]
	}
	return h, n, true
}

func parseV1(p []byte) (ppHeader, int, bool) {
	var h ppHeader
	end := bytes.Index(p, []byte("\r\n"))
	if end < 0 || end > 105 || !bytes.HasPrefix(p, []byte("PROXY ")) {
		return h, 0, false
	}
	f := strings.Split(string(p[6:end]), " ")
	if len(f) != 5 || (f[0] != "TCP4" && f[0] != "TCP6") {
		return h, 0, false
	}
	s, err1 := netip.ParseAddr(f[1])
	d, err2 := netip.ParseAddr(f[2])
	sp, err3 := strconv.ParseUint(f[3], 10, 16)
	dp, err4 := strconv.ParseUint(f[4], 10, 16)
	if err1 != nil || err2 != nil || err3 != nil || err4 != nil {
		return h, 0, false
	}
	h.src = netip.AddrPortFrom(s, uint16(sp))
	h.dst = netip.AddrPortFrom(d, uint16(dp))
	return h, end + 2, true
}

// --- the trie of prefixes ------------------------------------------------------------------------

type trieNode struct {
	child [2]int32
	value int32 // 0: none
}

type trie struct {
	nodes []trieNode
	roots [2]int32
}

func newTrie() *trie {
	t := &trie{nodes: make([]trieNode, 1, 1<<16)}
	t.roots[0] = t.node()
	t.roots[1] = t.node()
	return t
}

func (t *trie) node() int32 {
	t.nodes = append(t.nodes, trieNode{})
	return int32(len(t.nodes) - 1)
}

func (t *trie) insert(p netip.Prefix, v int32) {
	a := p.Addr().AsSlice()
	at := t.roots[0]
	if len(a) == 16 {
		at = t.roots[1]
	}
	for i := 0; i < p.Bits(); i++ {
		bit := (a[i/8] >> (7 - i%8)) & 1
		if t.nodes[at].child[bit] == 0 {
			n := t.node()
			t.nodes[at].child[bit] = n
		}
		at = t.nodes[at].child[bit]
	}
	t.nodes[at].value = v
}

// the value of the longest prefix holding a, 0 for none
func (t *trie) lookup(a netip.Addr) int32 {
	b := a.As16()
	at := t.roots[1]
	from := 0
	bits := 128
	if a.Is4() {
		at = t.roots[0]
		from = 12
		bits = 32
	}
	best := t.nodes[at].value
	for i := 0; i < bits; i++ {
		bit := (b[from+i/8] >> (7 - i%8)) & 1
		at = t.nodes[at].child[bit]
		if at == 0 {
			break
		}
		if v := t.nodes[at].value; v != 0 {
			best = v
		}
	}
	return best
}

// the same networks and probes as the C++ side's shape (counts and lengths; its own random numbers)
func networksAndProbes() ([]netip.Prefix, []netip.Addr) {
	r := rand.New(rand.NewPCG(1520, 1520))
	var nets []netip.Prefix
	var v4, v6 [][16]byte
	for i := 0; i < 1000; i++ {
		var b [16]byte
		x := r.Uint64()
		for k := 0; k < 4; k++ {
			b[k] = byte(x >> (8 * k))
		}
		v4 = append(v4, b)
		nets = append(nets, netip.PrefixFrom(netip.AddrFrom4([4]byte(b[:4])), 8+int(r.Uint64()%25)).Masked())
		var c [16]byte
		c[0], c[1] = 0x20, 0x01
		y := r.Uint64()
		for k := 2; k < 8; k++ {
			c[k] = byte(y >> (8 * k))
		}
		v6 = append(v6, c)
		nets = append(nets, netip.PrefixFrom(netip.AddrFrom16(c), 16+int(r.Uint64()%49)).Masked())
	}
	var probes []netip.Addr
	for i := 0; i < 4096; i++ {
		four := i&1 != 0
		inside := i&2 != 0
		x := r.Uint64()
		if four {
			var b [16]byte
			if inside {
				b = v4[x%1000]
				b[3] ^= byte(x>>32) & 1
			} else {
				for k := 0; k < 4; k++ {
					b[k] = byte(x >> (8*k + 16))
				}
			}
			probes = append(probes, netip.AddrFrom4([4]byte(b[:4])))
		} else {
			b := [16]byte{0x20, 0x01}
			if inside {
				b = v6[x%1000]
			}
			for k := 8; k < 16; k++ {
				b[k] = byte(x >> (8 * (k - 8)))
			}
			if !inside {
				b[5] ^= byte(x >> 40)
			}
			probes = append(probes, netip.AddrFrom16(b))
		}
	}
	return nets, probes
}

// --- SCRAM ---------------------------------------------------------------------------------------

func hmacOf(key, data []byte) []byte {
	m := hmac.New(sha256.New, key)
	m.Write(data)
	return m.Sum(nil)
}

func attr(msg string, name byte) string {
	for _, p := range strings.Split(msg, ",") {
		if len(p) >= 2 && p[0] == name && p[1] == '=' {
			return p[2:]
		}
	}
	return ""
}

func nonce() string {
	b := make([]byte, 24)
	cryptorand.Read(b)
	return base64.StdEncoding.EncodeToString(b)
}

type scramCreds struct {
	salt                 []byte
	iterations           int
	storedKey, serverKey []byte
}

func scramDerive(password string, salt []byte, it int) scramCreds {
	sp, _ := pbkdf2.Key(sha256.New, password, salt, it, 32)
	ck := hmacOf(sp, []byte("Client Key"))
	sk := sha256.Sum256(ck)
	return scramCreds{salt, it, sk[:], hmacOf(sp, []byte("Server Key"))}
}

func scramExchange(c scramCreds, user, password string) bool {
	// client-first
	cnonce := nonce()
	bare := "n=" + user + ",r=" + cnonce
	clientFirst := "n,," + bare
	// server-first
	sbare := clientFirst[3:]
	r := attr(sbare, 'r') + nonce()
	serverFirst := "r=" + r + ",s=" + base64.StdEncoding.EncodeToString(c.salt) + ",i=" + strconv.Itoa(c.iterations)
	// client-final
	salt, _ := base64.StdEncoding.DecodeString(attr(serverFirst, 's'))
	it, _ := strconv.Atoi(attr(serverFirst, 'i'))
	sp, _ := pbkdf2.Key(sha256.New, password, salt, it, 32)
	ck := hmacOf(sp, []byte("Client Key"))
	stored := sha256.Sum256(ck)
	without := "c=biws,r=" + attr(serverFirst, 'r')
	auth := bare + "," + serverFirst + "," + without
	csig := hmacOf(stored[:], []byte(auth))
	proof := make([]byte, len(ck))
	for i := range ck {
		proof[i] = ck[i] ^ csig[i]
	}
	serverSig := hmacOf(hmacOf(sp, []byte("Server Key")), []byte(auth))
	clientFinal := without + ",p=" + base64.StdEncoding.EncodeToString(proof)
	// server-final
	if attr(clientFinal, 'r') != r {
		return false
	}
	got, _ := base64.StdEncoding.DecodeString(attr(clientFinal, 'p'))
	sauth := sbare + "," + serverFirst + "," + clientFinal[:strings.LastIndex(clientFinal, ",p=")]
	ssig := hmacOf(c.storedKey, []byte(sauth))
	if len(got) != len(ssig) {
		return false
	}
	key := make([]byte, len(got))
	for i := range got {
		key[i] = got[i] ^ ssig[i]
	}
	h := sha256.Sum256(key)
	if !hmac.Equal(h[:], c.storedKey) {
		return false
	}
	serverFinal := "v=" + base64.StdEncoding.EncodeToString(hmacOf(c.serverKey, []byte(sauth)))
	// the client checks the signature
	v, _ := base64.StdEncoding.DecodeString(attr(serverFinal, 'v'))
	return hmac.Equal(v, serverSig)
}

// --- binding -------------------------------------------------------------------------------------

type order struct {
	Item     string   `json:"item"`
	Quantity int      `json:"quantity"`
	Price    float64  `json:"price"`
	Tags     []string `json:"tags"`
	Gift     bool     `json:"gift"`
	Size     string   `json:"size"`
	Customer int64    `json:"customer"`
}

const orderJSON = `{"item":"fountain pen, blue ink","quantity":3,"price":129.95,"tags":["gift","office","pen"],"gift":true,"size":"large","customer":918273645512}`
const orderForm = "item=fountain+pen%2C+blue+ink&quantity=3&price=129.95&tags=gift&tags=office&tags=pen&gift=true&size=large&customer=918273645512"

func orderOf(v map[string][]string) (order, bool) {
	var o order
	if len(v["item"]) == 0 {
		return o, false
	}
	o.Item = v["item"][0]
	var err error
	if q := v["quantity"]; len(q) > 0 {
		if o.Quantity, err = strconv.Atoi(q[0]); err != nil {
			return o, false
		}
	}
	if p := v["price"]; len(p) > 0 {
		if o.Price, err = strconv.ParseFloat(p[0], 64); err != nil {
			return o, false
		}
	}
	o.Tags = v["tags"]
	if g := v["gift"]; len(g) > 0 {
		if o.Gift, err = strconv.ParseBool(g[0]); err != nil {
			return o, false
		}
	}
	if s := v["size"]; len(s) > 0 {
		if s[0] != "small" && s[0] != "large" {
			return o, false
		}
		o.Size = s[0]
	}
	if c := v["customer"]; len(c) > 0 {
		if o.Customer, err = strconv.ParseInt(c[0], 10, 64); err != nil {
			return o, false
		}
	}
	return o, true
}

func orderOK(o order) bool {
	return o.Quantity == 3 && len(o.Tags) == 3 && o.Gift && o.Size == "large" && o.Customer == 918273645512
}

// --- the access token ----------------------------------------------------------------------------

func verifyAccessToken(token string, pub *ecdsa.PublicKey) bool {
	parts := strings.Split(token, ".")
	if len(parts) != 3 {
		return false
	}
	hb, err := base64.RawURLEncoding.DecodeString(parts[0])
	if err != nil {
		return false
	}
	var head struct {
		Alg string `json:"alg"`
		Kid string `json:"kid"`
		Typ string `json:"typ"`
	}
	if json.Unmarshal(hb, &head) != nil || head.Alg != "ES256" || head.Kid != "k1" || strings.ToLower(head.Typ) != "at+jwt" {
		return false
	}
	sig, err := base64.RawURLEncoding.DecodeString(parts[2])
	if err != nil || len(sig) != 64 {
		return false
	}
	h := sha256.Sum256([]byte(parts[0] + "." + parts[1]))
	if !ecdsa.Verify(pub, h[:], new(big.Int).SetBytes(sig[:32]), new(big.Int).SetBytes(sig[32:])) {
		return false
	}
	cb, err := base64.RawURLEncoding.DecodeString(parts[1])
	if err != nil {
		return false
	}
	var c struct {
		Iss      string `json:"iss"`
		Sub      string `json:"sub"`
		Aud      any    `json:"aud"`
		Exp      int64  `json:"exp"`
		Scope    string `json:"scope"`
		ClientID string `json:"client_id"`
	}
	if json.Unmarshal(cb, &c) != nil || c.Iss != "https://login.example" || c.Exp < time.Now().Unix()-60 {
		return false
	}
	aud := false
	switch a := c.Aud.(type) {
	case string:
		aud = a == "https://api.example"
	case []any:
		for _, x := range a {
			aud = aud || x == "https://api.example"
		}
	}
	if !aud {
		return false
	}
	for _, s := range strings.Fields(c.Scope) {
		if s == "orders:read" {
			return true
		}
	}
	return false
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: net_more <proxy_header|srv_routes|srv_serve_close|fwd_proxy_get|put_stream_64k|put_stream_16m|put_mem_16m|ip_set_contains|prefix_map_lookup|scram_derive|scram_exchange|bind_json|bind_form|bind_query|resp_json|mw_security|mw_real_ip|mw_timeout|bearer_jwt|hdr_get_ctext|hdr_get_kept|req_ctext|req_kept|req_cookie_ctext|req_cookie_kept|basic_encode|basic_decode|auth_line|auth_decode|auth_decode_2k|scram_parse|sse_c_key|digest_md5|digest_sha256> [n]")
		os.Exit(2)
	}
	what := os.Args[1]
	var n int64
	if len(os.Args) > 2 {
		n, _ = strconv.ParseInt(os.Args[2], 10, 64)
	}
	def := func(d int64) {
		if n == 0 {
			n = d
		}
	}
	ok := true
	hello := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { io.WriteString(w, "hello") })
	serve := func(h http.Handler, prepare func(r *http.Request)) int {
		check := 0
		for i := int64(0); i < n; i++ {
			r := httptest.NewRequest("GET", "/hello", nil)
			prepare(r)
			rec := httptest.NewRecorder()
			h.ServeHTTP(rec, r)
			if rec.Code == 200 {
				check++
			}
		}
		return check
	}
	switch what {
	case "srv_routes":
		// the same 40 patterns on a ServeMux of its own per server
		def(600000)
		n -= n % 40
		mk := func(servers int64) int64 {
			made := int64(0)
			for i := int64(0); i < servers; i++ {
				mux := http.NewServeMux()
				for r := 0; r < 40; r++ {
					mux.HandleFunc(fmt.Sprintf("GET /r%d/{name}", r), func(w http.ResponseWriter, r *http.Request) { io.WriteString(w, "hello, world\n") })
					made++
				}
			}
			return made
		}
		mk(100)
		t0 := time.Now()
		ok = mk(n/40) == n
		report(what, time.Since(t0).Seconds(), float64(n))
	case "srv_serve_close":
		// a server serving a listener of a unix socket, one GET over a new
		// connection, Close: a unix socket as the sgcl side's, which leaves
		// no ports in TIME_WAIT (DESIGN 1479)
		def(2000)
		dir, err := os.MkdirTemp("", "go_bench_srvc_")
		if err != nil {
			fmt.Fprintln(os.Stderr, err)
			os.Exit(1)
		}
		path := filepath.Join(dir, "s")
		dial := func(ctx context.Context, _, _ string) (net.Conn, error) {
			var d net.Dialer
			return d.DialContext(ctx, "unix", path)
		}
		cycle := func(count int64) int {
			got := 0
			for i := int64(0); i < count; i++ {
				l, err := net.Listen("unix", path)
				if err != nil {
					fmt.Fprintln(os.Stderr, "SRVFAIL listen:", err)
					return 0
				}
				mux := http.NewServeMux()
				mux.HandleFunc("GET /hello", func(w http.ResponseWriter, r *http.Request) { io.WriteString(w, "hello, world\n") })
				srv := &http.Server{Handler: mux}
				done := make(chan struct{})
				go func() { srv.Serve(l); close(done) }()
				c := &http.Client{Transport: &http.Transport{DisableKeepAlives: true, DialContext: dial}}
				res, err := c.Get("http://localhost/hello")
				if err == nil {
					b, _ := io.ReadAll(res.Body)
					res.Body.Close()
					got += len(b)
				} else {
					fmt.Fprintln(os.Stderr, "SRVFAIL get:", err)
				}
				srv.Close()
				<-done
			}
			return got
		}
		cycle(100)
		t0 := time.Now()
		ok = cycle(n) == int(n)*13
		report(what, time.Since(t0).Seconds(), float64(n))
		os.RemoveAll(dir)
	case "proxy_header":
		def(5000000)
		v2 := v2Bytes()
		v1 := []byte("PROXY TCP6 2001:db8::22 2001:db8::7 35646 443\r\n")
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			var h ppHeader
			var used int
			var good bool
			b := v2
			if i&1 != 0 {
				b = v1
				h, used, good = parseV1(b)
			} else {
				h, used, good = parseV2(b)
			}
			if good && used == len(b) && h.src.Port() == 35646 {
				check++
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n
	case "ip_set_contains", "prefix_map_lookup":
		def(20000000)
		nets, probes := networksAndProbes()
		t := newTrie()
		for i, p := range nets {
			t.insert(p, int32(i+1))
		}
		mask := len(probes) - 1
		hits := int64(0)
		t0 := time.Now()
		if what == "ip_set_contains" {
			for i := int64(0); i < n; i++ {
				if t.lookup(probes[int(i)&mask]) != 0 {
					hits++
				}
			}
		} else {
			for i := int64(0); i < n; i++ {
				if v := t.lookup(probes[int(i)&mask]); v != 0 {
					hits += int64(v&1) + 1
				}
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		fmt.Printf("check %d\n", hits)
		ok = hits > 0
	case "scram_derive":
		def(2000)
		salt := bytes.Repeat([]byte{0x5A}, 16)
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			c := scramDerive("pencil-of-a-length", salt, 4096)
			check += int64(len(c.storedKey) + len(c.serverKey))
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n*64
	case "basic_encode":
		def(5000000)
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			v := "Basic " + base64.StdEncoding.EncodeToString([]byte("aladdin"+":"+"open-sesame-of-24-chars!"))
			check += int64(len(v))
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n*50
	case "basic_decode":
		def(5000000)
		r := &http.Request{Header: http.Header{"Authorization": {"Basic YWxhZGRpbjpvcGVuLXNlc2FtZS1vZi0yNC1jaGFycyE="}}}
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			u, p, good := r.BasicAuth()
			if good {
				check += int64(len(u) + len(p))
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n*31
	case "auth_line":
		def(5000000)
		resp := []byte("\x00user@example.com\x00open-sesame-of-24-chars!")
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			k := base64.StdEncoding.EncodedLen(len(resp))
			line := make([]byte, 11+k+2)
			copy(line, "AUTH PLAIN ")
			base64.StdEncoding.Encode(line[11:], resp)
			copy(line[11+k:], "\r\n")
			check += int64(len(line))
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n*69
	case "auth_decode", "auth_decode_2k":
		text := "AHVzZXJAZXhhbXBsZS5jb20Ab3Blbi1zZXNhbWUtb2YtMjQtY2hhcnMh"
		want := int64(42)
		if what == "auth_decode" {
			def(5000000)
		} else {
			def(200000)
			raw := make([]byte, 2048)
			for i := range raw {
				raw[i] = byte((i*131 + 7) & 0xFF)
			}
			text = base64.StdEncoding.EncodeToString(raw)
			want = 2048
		}
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			b, err := base64.StdEncoding.DecodeString(text)
			if err == nil {
				check += int64(len(b))
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n*want
	case "scram_parse":
		def(2000000)
		salt := bytes.Repeat([]byte{0x5A}, 16)
		c := scramDerive("pencil-of-a-length", salt, 4096)
		b64 := base64.StdEncoding.EncodeToString
		text := "SCRAM-SHA-256$4096:" + b64(salt) + "$" + b64(c.storedKey) + ":" + b64(c.serverKey)
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			mech, rest, _ := strings.Cut(text, "$")
			params, keys, _ := strings.Cut(rest, "$")
			it, saltText, _ := strings.Cut(params, ":")
			storedText, serverText, _ := strings.Cut(keys, ":")
			iters, err := strconv.ParseUint(it, 10, 32)
			s, err1 := base64.StdEncoding.DecodeString(saltText)
			sk, err2 := base64.StdEncoding.DecodeString(storedText)
			vk, err3 := base64.StdEncoding.DecodeString(serverText)
			if mech == "SCRAM-SHA-256" && err == nil && iters > 0 && err1 == nil && len(s) > 0 && err2 == nil && err3 == nil && len(sk) == 32 && len(vk) == 32 {
				check += int64(len(sk) + len(vk))
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n*64
	case "sse_c_key":
		def(2000000)
		h := http.Header{}
		h.Set("X-Amz-Server-Side-Encryption-Customer-Algorithm", "AES256")
		h.Set("X-Amz-Server-Side-Encryption-Customer-Key", "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=")
		h.Set("X-Amz-Server-Side-Encryption-Customer-Key-MD5", "tP/LI3N87DFaSk0aoqYgzg==")
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if h.Get("X-Amz-Server-Side-Encryption-Customer-Algorithm") != "AES256" {
				continue
			}
			k, err := base64.StdEncoding.DecodeString(h.Get("X-Amz-Server-Side-Encryption-Customer-Key"))
			m, err2 := base64.StdEncoding.DecodeString(h.Get("X-Amz-Server-Side-Encryption-Customer-Key-MD5"))
			if err != nil || err2 != nil || len(k) != 32 || len(m) != 16 {
				continue
			}
			sum := md5.Sum(k)
			if bytes.Equal(sum[:], m) {
				check++
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n
	case "digest_md5", "digest_sha256":
		def(2000000)
		h := func(s string) string {
			if what == "digest_md5" {
				sum := md5.Sum([]byte(s))
				return hex.EncodeToString(sum[:])
			}
			sum := sha256.Sum256([]byte(s))
			return hex.EncodeToString(sum[:])
		}
		response := func() string {
			ha1 := h("Mufasa" + ":" + "testrealm@host.com" + ":" + "Circle Of Life")
			ha2 := h("GET" + ":" + "/dir/index.html")
			return h(ha1 + ":" + "dcd98b7102dd2f0e8b11d0f600bfb0c093" + ":" + "00000001" + ":" + "0a4f113b" + ":" + "auth" + ":" + ha2)
		}
		want := int64(64)
		if what == "digest_md5" {
			want = 32
		}
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			check += int64(len(response()))
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		// RFC 2617 section 3.5's response, the MD5 form's known answer
		ok = check == n*want && (what != "digest_md5" || response() == "6629fae49393a05397450978507c4ef1")
	case "scram_exchange":
		def(2000)
		salt := []byte("0123456789abcdef")
		creds := scramDerive("pencil-of-a-length", salt, 4096)
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if scramExchange(creds, "user", "pencil-of-a-length") {
				check++
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n
	case "bind_json", "bind_form", "bind_query":
		def(500000)
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			var o order
			good := false
			switch what {
			case "bind_json":
				r := httptest.NewRequest("POST", "/orders", strings.NewReader(orderJSON))
				dec := json.NewDecoder(io.LimitReader(r.Body, 1<<20))
				good = dec.Decode(&o) == nil && o.Item != ""
			case "bind_form":
				r := httptest.NewRequest("POST", "/orders", strings.NewReader(orderForm))
				r.Header.Set("Content-Type", "application/x-www-form-urlencoded")
				if r.ParseForm() == nil {
					o, good = orderOf(r.PostForm)
				}
			default:
				r := httptest.NewRequest("GET", "/orders?"+orderForm, nil)
				o, good = orderOf(r.URL.Query())
			}
			if good && orderOK(o) {
				check++
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n
	case "resp_json":
		def(1000000)
		var o order
		json.Unmarshal([]byte(orderJSON), &o)
		check := int64(0)
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			rec := httptest.NewRecorder()
			rec.Header().Set("Content-Type", "application/json")
			rec.WriteHeader(200)
			if json.NewEncoder(rec).Encode(o) == nil && rec.Body.Len() > 100 {
				check++
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == n
	case "mw_security":
		def(1000000)
		h := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			hd := w.Header()
			hd.Set("Content-Security-Policy", "default-src 'self'; base-uri 'self'; frame-ancestors 'none'; object-src 'none'")
			hd.Set("X-Frame-Options", "DENY")
			hd.Set("X-Content-Type-Options", "nosniff")
			hd.Set("Referrer-Policy", "strict-origin-when-cross-origin")
			hd.Set("Cross-Origin-Opener-Policy", "same-origin")
			hd.Set("Cross-Origin-Resource-Policy", "same-origin")
			if r.TLS != nil {
				hd.Set("Strict-Transport-Security", "max-age=31536000; includeSubDomains")
			}
			hello.ServeHTTP(w, r)
		})
		t0 := time.Now()
		check := serve(h, func(*http.Request) {})
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n)
	case "mw_real_ip":
		def(1000000)
		trusted := []netip.Prefix{netip.MustParsePrefix("192.0.2.0/24"), netip.MustParsePrefix("10.0.0.0/8")}
		isTrusted := func(a netip.Addr) bool {
			for _, p := range trusted {
				if p.Contains(a) {
					return true
				}
			}
			return false
		}
		h := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			peer, err := netip.ParseAddrPort(r.RemoteAddr)
			if err == nil && isTrusted(peer.Addr()) {
				var chain []string
				for _, f := range r.Header.Values("X-Forwarded-For") {
					for _, x := range strings.Split(f, ",") {
						if x = strings.TrimSpace(x); x != "" {
							chain = append(chain, x)
						}
					}
				}
				var last netip.Addr
				for k := len(chain) - 1; k >= 0; k-- {
					a, err := netip.ParseAddr(chain[k])
					if err != nil {
						break
					}
					last = a.Unmap()
					if !isTrusted(last) {
						break
					}
				}
				if last.IsValid() {
					r.RemoteAddr = netip.AddrPortFrom(last, 0).String()
				}
			}
			if !strings.HasSuffix(r.RemoteAddr, ":0") {
				w.WriteHeader(500)
			}
			hello.ServeHTTP(w, r)
		})
		t0 := time.Now()
		check := serve(h, func(r *http.Request) {
			r.RemoteAddr = "192.0.2.1:1234"
			r.Header.Set("X-Forwarded-For", "198.51.100.17, 203.0.113.5, 10.1.2.3")
		})
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n)
	case "mw_timeout":
		def(300000)
		h := http.TimeoutHandler(hello, 5*time.Second, "Service Unavailable")
		t0 := time.Now()
		check := serve(h, func(*http.Request) {})
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n)
	case "fwd_proxy_get":
		// the standard library's forward proxy: httputil.ReverseProxy taking the
		// absolute-form request as it came (its Rewrite keeps the URL), the
		// same full HTTP handling as the module's forward_proxy
		def(50000)
		l, _ := net.Listen("tcp", "127.0.0.1:0")
		mux := http.NewServeMux()
		mux.HandleFunc("GET /hello", func(w http.ResponseWriter, r *http.Request) { io.WriteString(w, "hello, world\n") })
		srv := &http.Server{Handler: mux}
		go srv.Serve(l)
		pl, _ := net.Listen("tcp", "127.0.0.1:0")
		rp := &httputil.ReverseProxy{Rewrite: func(pr *httputil.ProxyRequest) { pr.Out.URL = pr.In.URL; pr.Out.Host = pr.In.Host }}
		ps := &http.Server{Handler: rp}
		go ps.Serve(pl)
		pu, _ := url.Parse("http://" + pl.Addr().String())
		target := "http://" + l.Addr().String() + "/hello"
		c := &http.Client{Transport: &http.Transport{Proxy: http.ProxyURL(pu)}}
		get := func(count int64) int {
			got := 0
			for i := int64(0); i < count; i++ {
				res, err := c.Get(target)
				if err == nil {
					b, _ := io.ReadAll(res.Body)
					res.Body.Close()
					got += len(b)
				}
			}
			return got
		}
		get(1000) // warm, as the C++ side
		t0 := time.Now()
		check := get(n)
		report(what, time.Since(t0).Seconds(), float64(n))
		ps.Close()
		srv.Close()
		ok = check == int(n)*13
	case "put_stream_64k", "put_stream_16m", "put_mem_16m":
		// a PUT of a body from a reader of a known length (a bytes.Reader:
		// the transport sends it as it reads), the server reading it to
		// io.Discard and answering "ok", one kept connection
		size := 64 << 10
		def(20000)
		if what == "put_stream_16m" || what == "put_mem_16m" {
			size = 16 << 20
			def(200)
		}
		l, _ := net.Listen("tcp", "127.0.0.1:0")
		mux := http.NewServeMux()
		mux.HandleFunc("PUT /up", func(w http.ResponseWriter, r *http.Request) {
			if _, err := io.Copy(io.Discard, r.Body); err == nil {
				io.WriteString(w, "ok")
			} else {
				io.WriteString(w, "no")
			}
		})
		srv := &http.Server{Handler: mux}
		go srv.Serve(l)
		target := "http://" + l.Addr().String() + "/up"
		body := bytes.Repeat([]byte{'p'}, size)
		c := &http.Client{}
		put := func(count int64) int {
			got := 0
			for i := int64(0); i < count; i++ {
				req, _ := http.NewRequest("PUT", target, bytes.NewReader(body))
				res, err := c.Do(req)
				if err == nil {
					b, _ := io.ReadAll(res.Body)
					res.Body.Close()
					if string(b) == "ok" {
						got++
					}
				}
			}
			return got
		}
		put(n/10 + 1) // warm, as the C++ side
		t0 := time.Now()
		check := put(n)
		report(what, time.Since(t0).Seconds(), float64(n))
		srv.Close()
		ok = check == int(n)
	case "bearer_jwt":
		def(20000)
		key, _ := ecdsa.GenerateKey(elliptic.P256(), cryptorand.Reader)
		now := time.Now().Unix()
		head := base64.RawURLEncoding.EncodeToString([]byte(`{"alg":"ES256","kid":"k1","typ":"at+jwt"}`))
		body, _ := json.Marshal(map[string]any{"iss": "https://login.example", "sub": "ann", "aud": "https://api.example", "client_id": "web",
			"scope": "orders:read orders:write", "exp": now + 3600, "iat": now, "jti": "j-1"})
		signing := head + "." + base64.RawURLEncoding.EncodeToString(body)
		hs := sha256.Sum256([]byte(signing))
		r, s, _ := ecdsa.Sign(cryptorand.Reader, key, hs[:])
		sig := make([]byte, 64)
		r.FillBytes(sig[:32])
		s.FillBytes(sig[32:])
		token := "Bearer " + signing + "." + base64.RawURLEncoding.EncodeToString(sig)
		h := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			a := r.Header.Get("Authorization")
			if len(a) < 7 || !strings.EqualFold(a[:7], "bearer ") || !verifyAccessToken(strings.TrimSpace(a[7:]), &key.PublicKey) {
				w.Header().Set("WWW-Authenticate", `Bearer error="invalid_token"`)
				http.Error(w, "Unauthorized", http.StatusUnauthorized)
				return
			}
			hello.ServeHTTP(w, r)
		})
		t0 := time.Now()
		check := serve(h, func(r *http.Request) { r.Header.Set("Authorization", token) })
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n)
	case "hdr_get_ctext", "hdr_get_kept":
		// hdr_get_ctext and hdr_get_kept of the C++ side (DESIGN 973): one Go case, a Go string being both
		def(20000000)
		h := http.Header{}
		fields := [][2]string{{"Host", "api.example.com"}, {"User-Agent", "bench/1.0"}, {"Accept", "application/json"},
			{"Accept-Encoding", "gzip, br"}, {"Accept-Language", "en-GB,en;q=0.9"}, {"Content-Type", "application/json"},
			{"Content-Length", "128"}, {"Cookie", "session=abc123; theme=dark"}, {"X-Request-Id", "7f3e2a10"},
			{"Connection", "keep-alive"}}
		for _, f := range fields {
			h.Add(f[0], f[1])
		}
		names := []string{"Content-Type", "Accept", "X-Request-Id", "If-None-Match"}
		check := 0
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			check += len(h.Get(names[i%int64(len(names))]))
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n/4)*40+[]int{0, 16, 32, 40}[n%4]
	case "req_ctext", "req_kept":
		def(2000000)
		check := 0
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			r, _ := http.NewRequest("GET", "https://api.example.com/v1/users?limit=50", nil)
			check += len(r.Method)
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n)*3
	case "req_cookie_ctext", "req_cookie_kept":
		def(10000000)
		r, _ := http.NewRequest("GET", "https://example.com/", nil)
		r.Header.Set("Cookie", "a=1; session=abc123; theme=dark; lang=en")
		names := []string{"session", "theme", "lang", "zz"}
		check := 0
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			if c, err := r.Cookie(names[i%int64(len(names))]); err == nil {
				check += len(c.Value)
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n/4)*12+[]int{0, 6, 10, 12}[n%4]
	case "serve_file_kept":
		def(30000)
		dir, _ := os.MkdirTemp("", "sgcl_bench_servef_")
		defer os.RemoveAll(dir)
		data := make([]byte, 1<<20)
		for i := range data {
			data[i] = byte('a' + i%26)
		}
		path := filepath.Join(dir, "f.bin")
		os.WriteFile(path, data, 0644)
		check := 0
		t0 := time.Now()
		for i := int64(0); i < n; i++ {
			r := httptest.NewRequest("GET", "/f.bin", nil)
			r.Header.Set("Range", "bytes=1000-1999")
			rec := httptest.NewRecorder()
			http.ServeFile(rec, r, path)
			if rec.Code == 206 && rec.Body.Len() == 1000 {
				check++
			}
		}
		report(what, time.Since(t0).Seconds(), float64(n))
		ok = check == int(n)
	default:
		fmt.Fprintf(os.Stderr, "unknown case %s\n", what)
		os.Exit(2)
	}
	if !ok {
		os.Exit(1)
	}
}
