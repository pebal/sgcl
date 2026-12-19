// S3's exchanges with Go's standard library alone (it has no S3): net/http's
// server and client with AWS Signature Version 4 written by hand
// (crypto/hmac, crypto/sha256), the cases of benchmarks/net/s3.cpp. The
// server checks each request's signature and the body's SHA-256, gives the
// MD5 as the ETag, and keeps the objects in a map, or in files written to a
// temporary name, synced (File.Sync: F_FULLFSYNC on macOS) and renamed,
// with a JSON file of the object's description beside each, written the
// same way, the index in memory. Prints one line, ns per operation.
//
//	serve DIR|-            the server (key demo/demo-secret) of DIR, or of memory for "-": prints "port N"
//	s3_put_1k ADDR [n]     PUT of 1 KB: per request
//	s3_put_1m ADDR [n]     PUT of 1 MB: per request
//	s3_put_16m ADDR [n]    PUT of 16 MiB: per request
//	s3_get_1k ADDR [n]     GET of 1 KB read whole: per request
//	s3_get_1m ADDR [n]     GET of 1 MB read whole: per request
//	s3_head ADDR [n]       HEAD: per request
//	s3_list ADDR [n]       ListObjectsV2 of 100 objects, read by encoding/xml: per request
//	sigv4_sign - [n]       a GET request signed: per signature
//	sigv4_sign_token - [n] the same with a session token of 470 characters, signed with it
package main

import (
	"bytes"
	"crypto/hmac"
	"crypto/md5"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	accessKey = "demo"
	secretKey = "demo-secret"
	region    = "us-east-1"
	emptyHash = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
)

func report(what string, d time.Duration, n int) {
	fmt.Printf("s3 %s ns/op=%.1f ops/s=%.0f wall=%.2fs\n", what, float64(d.Nanoseconds())/float64(n), float64(n)/d.Seconds(), d.Seconds())
}

func count(i, def int) int {
	if len(os.Args) > i {
		if n, err := strconv.Atoi(os.Args[i]); err == nil {
			return n
		}
	}
	return def
}

// ---- SigV4

func hmacOf(key []byte, data string) []byte {
	m := hmac.New(sha256.New, key)
	m.Write([]byte(data))
	return m.Sum(nil)
}

func signingKey(secret, day string) []byte {
	k := hmacOf([]byte("AWS4"+secret), day)
	k = hmacOf(k, region)
	k = hmacOf(k, "s3")
	return hmacOf(k, "aws4_request")
}

func uriEncode(s string, keepSlash bool) string {
	var b strings.Builder
	for i := 0; i < len(s); i++ {
		c := s[i]
		if (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~' || (c == '/' && keepSlash) {
			b.WriteByte(c)
		} else {
			fmt.Fprintf(&b, "%%%02X", c)
		}
	}
	return b.String()
}

func canonicalQuery(q string) string {
	type kv struct{ k, v string }
	var pairs []kv
	for _, item := range strings.Split(q, "&") {
		if item == "" {
			continue
		}
		k, v, _ := strings.Cut(item, "=")
		dk, _ := url.PathUnescape(k)
		dv, _ := url.PathUnescape(v)
		pairs = append(pairs, kv{uriEncode(dk, false), uriEncode(dv, false)})
	}
	sort.Slice(pairs, func(i, j int) bool {
		if pairs[i].k != pairs[j].k {
			return pairs[i].k < pairs[j].k
		}
		return pairs[i].v < pairs[j].v
	})
	parts := make([]string, len(pairs))
	for i, p := range pairs {
		parts[i] = p.k + "=" + p.v
	}
	return strings.Join(parts, "&")
}

// The signature of a request whose fields are given (lower-case names)
func signature(method, path, rawQuery string, fields map[string]string, names []string, payload, amz, secret string) string {
	var c strings.Builder
	c.WriteString(method)
	c.WriteByte('\n')
	c.WriteString(uriEncode(path, true))
	c.WriteByte('\n')
	c.WriteString(canonicalQuery(rawQuery))
	c.WriteByte('\n')
	for _, n := range names {
		c.WriteString(n)
		c.WriteByte(':')
		c.WriteString(strings.TrimSpace(fields[n]))
		c.WriteByte('\n')
	}
	c.WriteByte('\n')
	c.WriteString(strings.Join(names, ";"))
	c.WriteByte('\n')
	c.WriteString(payload)
	h := sha256.Sum256([]byte(c.String()))
	day := amz[:8]
	sts := "AWS4-HMAC-SHA256\n" + amz + "\n" + day + "/" + region + "/s3/aws4_request\n" + hex.EncodeToString(h[:])
	return hex.EncodeToString(hmacOf(signingKey(secret, day), sts))
}

// The client's side: the request signed in place
func sign(r *http.Request, payload string, now time.Time) {
	amz := now.UTC().Format("20060102T150405Z")
	r.Header.Set("X-Amz-Date", amz)
	r.Header.Set("X-Amz-Content-Sha256", payload)
	fields := map[string]string{"host": r.URL.Host, "x-amz-date": amz, "x-amz-content-sha256": payload}
	names := []string{"host"}
	for n, v := range r.Header {
		l := strings.ToLower(n)
		if l == "x-amz-date" || l == "x-amz-content-sha256" || l == "range" || l == "content-type" || l == "x-amz-security-token" {
			fields[l] = strings.Join(v, ",")
			names = append(names, l)
		}
	}
	sort.Strings(names)
	sig := signature(r.Method, r.URL.Path, r.URL.RawQuery, fields, names, payload, amz, secretKey)
	r.Header.Set("Authorization", "AWS4-HMAC-SHA256 Credential="+accessKey+"/"+amz[:8]+"/"+region+"/s3/aws4_request, SignedHeaders="+strings.Join(names, ";")+", Signature="+sig)
}

// The server's side: the signature checked
func verified(r *http.Request) bool {
	a := r.Header.Get("Authorization")
	if !strings.HasPrefix(a, "AWS4-HMAC-SHA256 ") {
		return false
	}
	var cred, signed, sig string
	for _, item := range strings.Split(a[17:], ",") {
		k, v, _ := strings.Cut(strings.TrimSpace(item), "=")
		switch k {
		case "Credential":
			cred = v
		case "SignedHeaders":
			signed = v
		case "Signature":
			sig = v
		}
	}
	if !strings.HasPrefix(cred, accessKey+"/") {
		return false
	}
	names := strings.Split(signed, ";")
	fields := map[string]string{}
	for _, n := range names {
		if n == "host" {
			fields[n] = r.Host
		} else {
			fields[n] = strings.Join(r.Header.Values(n), ",")
		}
	}
	want := signature(r.Method, r.URL.Path, r.URL.RawQuery, fields, names, r.Header.Get("X-Amz-Content-Sha256"), r.Header.Get("X-Amz-Date"), secretKey)
	return hmac.Equal([]byte(want), []byte(sig))
}

// ---- the server

type meta struct {
	Key      string `json:"key"`
	Size     int64  `json:"size"`
	ETag     string `json:"etag"`
	Modified int64  `json:"modified"`
	Type     string `json:"type"`
	File     string `json:"file"`
}

type store struct {
	sync.Mutex
	dir     string
	objects map[string]meta
	data    map[string][]byte
	seq     int
}

func writeDurably(path string, data []byte) error {
	tmp := path + ".tmp"
	f, err := os.Create(tmp)
	if err != nil {
		return err
	}
	if _, err := f.Write(data); err != nil {
		f.Close()
		return err
	}
	if err := f.Sync(); err != nil {
		f.Close()
		return err
	}
	f.Close()
	return os.Rename(tmp, path)
}

type listResult struct {
	XMLName  xml.Name `xml:"ListBucketResult"`
	Name     string   `xml:"Name"`
	Prefix   string   `xml:"Prefix"`
	KeyCount int      `xml:"KeyCount"`
	MaxKeys  int      `xml:"MaxKeys"`
	Trunc    bool     `xml:"IsTruncated"`
	Contents []struct {
		Key          string `xml:"Key"`
		LastModified string `xml:"LastModified"`
		ETag         string `xml:"ETag"`
		Size         int64  `xml:"Size"`
		StorageClass string `xml:"StorageClass"`
	} `xml:"Contents"`
}

func (s *store) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if !verified(r) {
		http.Error(w, "<Error><Code>SignatureDoesNotMatch</Code></Error>", 403)
		return
	}
	bucket, key, _ := strings.Cut(strings.TrimPrefix(r.URL.Path, "/"), "/")
	switch {
	case r.Method == "PUT" && key == "":
		w.WriteHeader(200)
	case r.Method == "PUT":
		body, err := io.ReadAll(r.Body)
		if err != nil {
			http.Error(w, "", 400)
			return
		}
		h := sha256.Sum256(body)
		if r.Header.Get("X-Amz-Content-Sha256") != hex.EncodeToString(h[:]) {
			http.Error(w, "<Error><Code>XAmzContentSHA256Mismatch</Code></Error>", 400)
			return
		}
		sum := md5.Sum(body)
		m := meta{Key: key, Size: int64(len(body)), ETag: hex.EncodeToString(sum[:]), Modified: time.Now().Unix(), Type: r.Header.Get("Content-Type")}
		id := bucket + "/" + key
		if s.dir != "" {
			s.Lock()
			s.seq++
			m.File = "blob-" + strconv.Itoa(s.seq)
			s.Unlock()
			if writeDurably(filepath.Join(s.dir, m.File), body) != nil {
				http.Error(w, "", 500)
				return
			}
			j, _ := json.Marshal(m)
			if writeDurably(filepath.Join(s.dir, m.File+".meta"), j) != nil {
				http.Error(w, "", 500)
				return
			}
		}
		s.Lock()
		old, had := s.objects[id]
		s.objects[id] = m
		if s.dir == "" {
			s.data[id] = body
		}
		s.Unlock()
		if had && s.dir != "" {
			os.Remove(filepath.Join(s.dir, old.File))
			os.Remove(filepath.Join(s.dir, old.File+".meta"))
		}
		w.Header().Set("ETag", "\""+m.ETag+"\"")
		w.WriteHeader(200)
	case (r.Method == "GET" || r.Method == "HEAD") && key != "":
		s.Lock()
		m, ok := s.objects[bucket+"/"+key]
		data := s.data[bucket+"/"+key]
		s.Unlock()
		if !ok {
			http.Error(w, "<Error><Code>NoSuchKey</Code></Error>", 404)
			return
		}
		w.Header().Set("ETag", "\""+m.ETag+"\"")
		w.Header().Set("Last-Modified", time.Unix(m.Modified, 0).UTC().Format(http.TimeFormat))
		w.Header().Set("Content-Length", strconv.FormatInt(m.Size, 10))
		if m.Type != "" {
			w.Header().Set("Content-Type", m.Type)
		}
		if r.Method == "HEAD" {
			return
		}
		if s.dir == "" {
			w.Write(data)
			return
		}
		f, err := os.Open(filepath.Join(s.dir, m.File))
		if err != nil {
			return
		}
		io.Copy(w, f)
		f.Close()
	case r.Method == "GET":
		prefix := r.URL.Query().Get("prefix")
		var res listResult
		res.Name, res.Prefix, res.MaxKeys = bucket, prefix, 1000
		s.Lock()
		var keys []string
		for id := range s.objects {
			if strings.HasPrefix(id, bucket+"/"+prefix) {
				keys = append(keys, id)
			}
		}
		sort.Strings(keys)
		for _, id := range keys {
			m := s.objects[id]
			res.Contents = append(res.Contents, struct {
				Key          string `xml:"Key"`
				LastModified string `xml:"LastModified"`
				ETag         string `xml:"ETag"`
				Size         int64  `xml:"Size"`
				StorageClass string `xml:"StorageClass"`
			}{m.Key, time.Unix(m.Modified, 0).UTC().Format("2006-01-02T15:04:05.000Z"), "\"" + m.ETag + "\"", m.Size, "STANDARD"})
		}
		s.Unlock()
		res.KeyCount = len(res.Contents)
		out, _ := xml.Marshal(res)
		w.Header().Set("Content-Type", "application/xml")
		w.Write([]byte(xml.Header))
		w.Write(out)
	default:
		http.Error(w, "", 501)
	}
}

func serve(dir string) {
	s := &store{objects: map[string]meta{}, data: map[string][]byte{}}
	if dir != "-" {
		s.dir = dir
	}
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		panic(err)
	}
	fmt.Printf("port %d\n", l.Addr().(*net.TCPAddr).Port)
	os.Stdout.Sync()
	http.Serve(l, s)
}

// ---- the client

type client struct {
	c    *http.Client
	base string
}

func (c *client) do(method, path, query string, body []byte) (*http.Response, error) {
	u := c.base + path
	if query != "" {
		u += "?" + query
	}
	r, err := http.NewRequest(method, u, bytes.NewReader(body))
	if err != nil {
		return nil, err
	}
	payload := emptyHash
	if body != nil {
		h := sha256.Sum256(body)
		payload = hex.EncodeToString(h[:])
	} else {
		r.Body = nil
	}
	sign(r, payload, time.Now())
	return c.c.Do(r)
}

const sessionToken = "IQoJb3JpZ2luX2VjEOn//////////wEaCXVzLWVhc3QtMSJHMEUCIQDcZ3bT7ZxXvQ0P8LkJQ9ZGv6x2mW0m4m5d0yJvC2N1gAIgS5L8wq3yW0QmH0lC0O4lQ0d3uJ0sD9Q8n0F5pR8r2fEq+gIIqv//////////ARAAGgw2MDk4ODI1NjMyNzMiDP8h0n1s0C3l8U1s0yqZAp3O8Yf6qK2j9mS0dR8xZ3qX0kV1a9N5w2p0Ls1b4k3uY7z8T0fH2m6G1d9xP4cQ5rV0kE3nW8j2yA7tL1sB6oF9iM4hU0gZ5qC3vX8eD2wR7aT1yN6pK0bJ9cS4fO3lH5mG8uI2zE1xQ7dV0rA6nW9tY3kL4jP5sB8oM2cF1hU7gZ0qC6vX3eD9wR4aT8yN1pK5bJ2cS7fO0lH3mG6uI9zE4xQ1dV8rA3nW6tY0kL7jP2sB5oM9cF4hU1gZ7qC3vX0eD6wR9aT"

func main() {
	if len(os.Args) < 3 {
		fmt.Fprintln(os.Stderr, "usage: s3 serve DIR|- | s3 <case> ADDR [n]")
		os.Exit(2)
	}
	what := os.Args[1]
	if what == "serve" {
		serve(os.Args[2])
		return
	}
	if what == "sigv4_sign" || what == "sigv4_sign_token" {
		n := count(3, 200000)
		start := time.Now()
		now := time.Unix(1369353600, 0)
		ok := true
		for i := 0; i < n; i++ {
			r, _ := http.NewRequest("GET", "https://examplebucket.s3.amazonaws.com/test.txt?list-type=2&prefix=photos%2F", nil)
			r.Header.Set("Range", "bytes=0-9")
			if what == "sigv4_sign_token" {
				r.Header.Set("X-Amz-Security-Token", sessionToken)
			}
			sign(r, emptyHash, now)
			ok = ok && r.Header.Get("Authorization") != ""
		}
		report(what, time.Since(start), n)
		if !ok {
			os.Exit(1)
		}
		return
	}
	c := &client{c: &http.Client{Transport: &http.Transport{MaxIdleConnsPerHost: 1}}, base: "http://" + os.Args[2]}
	drain := func(r *http.Response, err error) (int, bool) {
		if err != nil {
			return 0, false
		}
		b, err := io.ReadAll(r.Body)
		r.Body.Close()
		return len(b), err == nil && r.StatusCode == 200
	}
	_, _ = drain(c.do("PUT", "/bench", "", nil))
	kb := bytes.Repeat([]byte("k"), 1024)
	mb := bytes.Repeat([]byte("m"), 1<<20)
	ok := true
	switch what {
	case "s3_put_1k", "s3_put_1m", "s3_put_16m":
		body, n := kb, count(3, 2000)
		if what == "s3_put_1m" {
			body, n = mb, count(3, 300)
		}
		if what == "s3_put_16m" {
			body, n = bytes.Repeat([]byte("m"), 16<<20), count(3, 20)
		}
		start := time.Now()
		for i := 0; i < n; i++ {
			_, good := drain(c.do("PUT", "/bench/put.bin", "", body))
			ok = ok && good
		}
		report(what, time.Since(start), n)
	case "s3_get_1k", "s3_get_1m", "s3_head":
		body, n := kb, count(3, 20000)
		if what == "s3_get_1m" {
			body, n = mb, count(3, 2000)
		}
		_, good := drain(c.do("PUT", "/bench/get.bin", "", body))
		ok = good
		method := "GET"
		if what == "s3_head" {
			method = "HEAD"
		}
		start := time.Now()
		for i := 0; i < n; i++ {
			size, good := drain(c.do(method, "/bench/get.bin", "", nil))
			ok = ok && good && (method == "HEAD" || size == len(body))
		}
		report(what, time.Since(start), n)
	case "s3_list":
		n := count(3, 5000)
		for i := 0; i < 100; i++ {
			_, good := drain(c.do("PUT", "/bench/many/object-"+strconv.Itoa(i), "", []byte("x")))
			ok = ok && good
		}
		start := time.Now()
		for i := 0; i < n; i++ {
			r, err := c.do("GET", "/bench", "list-type=2&prefix=many%2F", nil)
			if err != nil {
				ok = false
				continue
			}
			var res listResult
			err = xml.NewDecoder(r.Body).Decode(&res)
			r.Body.Close()
			ok = ok && err == nil && len(res.Contents) == 100
		}
		report("s3_list", time.Since(start), n)
	default:
		os.Exit(2)
	}
	if !ok {
		os.Exit(1)
	}
}
