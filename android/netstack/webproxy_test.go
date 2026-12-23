package main

import (
	"bufio"
	"context"
	"crypto/tls"
	"crypto/x509"
	"io"
	"net"
	"net/http"
	"net/http/cookiejar"
	"net/http/httptest"
	"net/url"
	"strconv"
	"strings"
	"testing"
	"time"
)

func TestWebProxy(t *testing.T) {
	p := &profile{Sets: []choiceGroup{{Name: "group", Kind: "select", Options: []string{"REJECT", "DIRECT"}}}}
	p.compile([]string{"DOMAIN,fixture.test,group", "MATCH,REJECT"})
	sink := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Proxy-Authorization") != "" {
			t.Error("proxy credentials forwarded")
		}
		if r.URL.Path == "/post" {
			body, _ := io.ReadAll(r.Body)
			if r.Method != "POST" || string(body) != "v=sample%2B42" {
				t.Error("form changed")
			}
			http.SetCookie(w, &http.Cookie{Name: "test", Value: "1"})
			http.Redirect(w, r, "/after", 303)
			return
		}
		if r.URL.Path == "/after" {
			if r.Header.Get("Cookie") != "test=1" || r.Method != "GET" {
				t.Error("redirect session lost")
			}
			io.WriteString(w, "ok")
			return
		}
		w.WriteHeader(204)
	}))
	defer sink.Close()
	b, port, err := listenWeb(p, -2, map[string]string{"group": "DIRECT"})
	if err != nil {
		t.Fatal(err)
	}
	defer b.close()
	b.direct.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		if addr == "fixture.test:443" {
			a, c := net.Pipe()
			go func() { defer c.Close(); io.Copy(c, c) }()
			return a, nil
		}
		return (&net.Dialer{}).DialContext(ctx, network, sink.Listener.Addr().String())
	}
	addr := "127.0.0.1:" + strconv.Itoa(port)
	proxy, _ := url.Parse("http://" + addr)
	jar, _ := cookiejar.New(nil)
	c := http.Client{Jar: jar, Timeout: 4 * time.Second, Transport: &http.Transport{Proxy: http.ProxyURL(proxy)}}
	defer c.CloseIdleConnections()
	for _, tc := range []struct {
		method, url string
		code        int
	}{
		{"POST", "http://fixture.test/post", 200}, {"OPTIONS", "http://fixture.test/preflight", 204},
		{"PUT", "http://fixture.test/update", 204}, {"GET", "http://blocked.test/", 403}, {"GET", "http://127.0.0.1/", 403},
	} {
		req, _ := http.NewRequest(tc.method, tc.url, strings.NewReader("v=sample%2B42"))
		req.Header.Set("Proxy-Authorization", "Basic test")
		res, e := c.Do(req)
		if e != nil {
			t.Fatal(e)
		}
		res.Body.Close()
		if res.StatusCode != tc.code {
			t.Fatal(tc, res.StatusCode)
		}
	}
	conn, err := net.Dial("tcp", addr)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	conn.SetDeadline(time.Now().Add(3 * time.Second))
	io.WriteString(conn, "CONNECT fixture.test:443 HTTP/1.1\r\nHost: fixture.test:443\r\n\r\nhello")
	reader := bufio.NewReader(conn)
	res, err := http.ReadResponse(reader, &http.Request{Method: "CONNECT"})
	if err != nil || res.StatusCode != 200 {
		t.Fatal(err)
	}
	buf := make([]byte, 5)
	if _, err = io.ReadFull(reader, buf); err != nil || string(buf) != "hello" {
		t.Fatal("tunnel", err)
	}
	b.close()
	if _, err = reader.ReadByte(); err != io.EOF {
		t.Fatal("tunnel not closed", err)
	}
	if other, err := net.DialTimeout("tcp", addr, time.Second); err == nil {
		other.Close()
		t.Fatal("port still open")
	}
}

func TestWebTLSPost(t *testing.T) {
	sink := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method != "POST" || r.FormValue("msg") != "orb-test" {
			t.Error("TLS form missing")
		}
		w.WriteHeader(201)
	}))
	defer sink.Close()
	p := &profile{}
	p.compile([]string{"DOMAIN,example.com,DIRECT", "MATCH,REJECT"})
	b, port, err := listenWeb(p, -2, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer b.close()
	b.direct.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		return (&net.Dialer{}).DialContext(ctx, network, sink.Listener.Addr().String())
	}
	roots := x509.NewCertPool()
	roots.AddCert(sink.Certificate())
	proxy, _ := url.Parse("http://127.0.0.1:" + strconv.Itoa(port))
	client := http.Client{Timeout: 4 * time.Second, Transport: &http.Transport{
		Proxy: http.ProxyURL(proxy), TLSClientConfig: &tls.Config{RootCAs: roots},
	}}
	defer client.CloseIdleConnections()
	res, err := client.PostForm("https://example.com/test", url.Values{"msg": {"orb-test"}})
	if err != nil {
		t.Fatal(err)
	}
	defer res.Body.Close()
	if res.StatusCode != 201 || b.tunnels.Load() != 1 {
		t.Fatalf("response=%d tunnels=%d", res.StatusCode, b.tunnels.Load())
	}
}

// Some proxy transports frame a zero-length Write as a control message.
type strictStream struct {
	net.Conn
	empty chan struct{}
}

func (s strictStream) Write(data []byte) (int, error) {
	if len(data) == 0 {
		close(s.empty)
		return 0, io.ErrUnexpectedEOF
	}
	return s.Conn.Write(data)
}
func TestWebConnectAfterResponse(t *testing.T) {
	p := &profile{}
	p.compile([]string{"MATCH,DIRECT"})
	b, port, err := listenWeb(p, -2, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer b.close()
	empty := make(chan struct{})
	b.direct.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		client, server := net.Pipe()
		go func() { defer server.Close(); io.Copy(server, server) }()
		return strictStream{client, empty}, nil
	}
	conn, err := net.Dial("tcp", "127.0.0.1:"+strconv.Itoa(port))
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	conn.SetDeadline(time.Now().Add(3 * time.Second))
	io.WriteString(conn, "CONNECT fixture.test:443 HTTP/1.1\r\nHost: fixture.test:443\r\n\r\n")
	reader := bufio.NewReader(conn)
	res, err := http.ReadResponse(reader, &http.Request{Method: "CONNECT"})
	if err != nil || res.StatusCode != 200 {
		t.Fatal(err)
	}
	select {
	case <-empty:
		t.Fatal("upstream received empty write before client data")
	case <-time.After(20 * time.Millisecond):
	}
	if _, err = io.WriteString(conn, "hello"); err != nil {
		t.Fatal(err)
	}
	buf := make([]byte, 5)
	if _, err = io.ReadFull(reader, buf); err != nil || string(buf) != "hello" {
		t.Fatal("echo", err)
	}
}

func TestTwoPageProxy(t *testing.T) {
	for _, scenario := range []string{"keepalive", "fresh", "eof"} {
		t.Run(scenario, func(t *testing.T) {
			posts, gets := 0, 0
			sink := httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				switch r.URL.Path {
				case "/first":
					posts++
					if r.Method != "POST" || r.FormValue("page") != "1" {
						t.Error("form")
					}
					http.SetCookie(w, &http.Cookie{Name: "fixture", Value: "1", Path: "/"})
					if scenario != "keepalive" {
						w.Header().Set("Connection", "close")
					}
					io.WriteString(w, "page1")
				case "/second/page/2/测试":
					gets++
					if r.URL.EscapedPath() != "/second/page/2/%E6%B5%8B%E8%AF%95" || r.Method != "GET" || r.Header.Get("Cookie") != "fixture=1" || r.URL.RawQuery != "page=2" {
						t.Error("pagination request")
					}
					io.WriteString(w, "page2")
				default:
					t.Error("unexpected route")
				}
			}))
			defer sink.Close()
			p := parseProfile([]byte("proxies:\n- {name: localQA, type: http, server: 127.0.0.1, port: 8001}\nrules:\n- MATCH,localQA\n"))
			b, port, err := listenWeb(p, -2, nil)
			if err != nil {
				t.Fatal(err)
			}
			defer b.close()
			pool := p.pool(0)
			pool.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
				if scenario == "eof" && b.tunnels.Load() == 1 {
					client, server := net.Pipe()
					go func() { defer server.Close(); server.Read(make([]byte, 16384)); time.Sleep(25 * time.Millisecond) }()
					return client, nil
				}
				return (&net.Dialer{}).DialContext(ctx, "tcp", sink.Listener.Addr().String())
			}
			proxy, _ := url.Parse("http://127.0.0.1:" + strconv.Itoa(port))
			roots := x509.NewCertPool()
			roots.AddCert(sink.Certificate())
			jar, _ := cookiejar.New(nil)
			c := http.Client{Timeout: 4 * time.Second, Jar: jar, Transport: &http.Transport{Proxy: http.ProxyURL(proxy), TLSClientConfig: &tls.Config{RootCAs: roots}}}
			defer c.CloseIdleConnections()
			r, e := c.PostForm("https://example.com/first", url.Values{"page": {"1"}})
			if e != nil {
				t.Fatal(e)
			}
			io.Copy(io.Discard, r.Body)
			r.Body.Close()
			target := "https://example.com/second/page/2/%E6%B5%8B%E8%AF%95?page=2"
			second, e := c.Get(target)
			if scenario == "eof" {
				if e == nil || b.metrics.eof.Load() != 1 || b.metrics.dialErrors.Load() != 0 || gets != 0 {
					t.Fatal("expected pre-response EOF", e)
				}
				if b.takeDrop("other.test:443") || b.takeDrop("example.com:8443") || !b.takeDrop("example.com:443") || b.takeDrop("example.com:443") {
					t.Fatal("wrong drop scope")
				}
				second, e = c.Get(target)
			}
			{
				if e != nil {
					t.Fatal(e)
				}
				body, _ := io.ReadAll(second.Body)
				second.Body.Close()
				if string(body) != "page2" || gets != 1 {
					t.Fatal("page2")
				}
			}
			if posts != 1 {
				t.Fatal("POST repeated")
			}
			t.Logf("posts=%d secondGets=%d tunnels=%d opened=%d dialErrors=%d eof=%d", posts, gets, b.tunnels.Load(), b.metrics.answered.Load(), b.metrics.dialErrors.Load(), b.metrics.eof.Load())
		})
	}
}
