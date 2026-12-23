package main

import (
	"context"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"sync/atomic"
	"testing"
)

func TestHLS(t *testing.T) {
	var proxyHits, directHits atomic.Int32
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/live/master.m3u8":
			fmt.Fprint(w, "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1000000\nsub.m3u8?auth=demo\n")
		case "/live/sub.m3u8":
			if r.URL.Query().Get("auth") != "demo" {
				t.Error("query lost")
			}
			fmt.Fprint(w, "#EXTM3U\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:3,\nhttp://cdn.test/video.ts\n")
		case "/video.ts":
			if r.Header.Get("Range") != "bytes=1-2" {
				t.Error("range lost")
			}
			w.Header().Set("Content-Range", "bytes 1-2/3")
			w.WriteHeader(206)
			fmt.Fprint(w, "ok")
		case "/denied.m3u8":
			w.WriteHeader(403)
		case "/redirect.m3u8":
			http.Redirect(w, r, "http://deny.test/x", 302)
		default:
			w.WriteHeader(404)
		}
	}))
	defer upstream.Close()
	p := parseProfile([]byte("proxies:\n  - {name: QA, type: http, server: 127.0.0.1, port: 1111}\nrules:\n  - DOMAIN,deny.test,REJECT\n  - MATCH,QA\n"))
	dial := func(ctx context.Context, network, addr string) (net.Conn, error) {
		return (&net.Dialer{}).DialContext(ctx, network, upstream.Listener.Addr().String())
	}
	p.pool(0).DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		proxyHits.Add(1)
		return dial(ctx, network, addr)
	}
	defer p.closeIdle()
	start := func(name string, fallback bool) (string, *hlsSession) {
		local, err := startHLS(p, -2, "http://stream.test/live/"+name, "QA", nil, fallback)
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() { stopHLS(local) })
		v, _ := hlsPlayers.Load(local)
		s := v.(*hlsSession)
		s.direct.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
			directHits.Add(1)
			return dial(ctx, network, addr)
		}
		return local, s
	}
	get := func(raw string, status int) string {
		req, _ := http.NewRequest("GET", raw, nil)
		if strings.HasSuffix(raw, ".ts") {
			req.Header.Set("Range", "bytes=1-2")
		}
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		if resp.StatusCode != status {
			t.Fatalf("got %d want %d", resp.StatusCode, status)
		}
		b, _ := io.ReadAll(resp.Body)
		return string(b)
	}
	local, s := start("master.m3u8", false)
	master := get(local, 200)
	sub := get(strings.Split(master, "\n")[2], 200)
	if strings.Contains(master, "auth") || strings.Contains(sub, "cdn.test") || !strings.Contains(sub, "URI=\""+s.origin) {
		t.Fatal("playlist not rewritten")
	}
	if get(strings.Split(sub, "\n")[3], 206) != "ok" {
		t.Fatal("wrong segment")
	}
	get(s.origin+"/unknown", 404)
	stopHLS(local)
	if conn, err := net.Dial("tcp", s.server.Addr); err == nil {
		conn.Close()
		t.Error("listener leaked")
	}
	for _, host := range []string{"127.0.0.1", "192.168.0.1", "[::1]", "100.96.0.3", "local.test.local"} {
		if publicMedia(&url.URL{Scheme: "http", Host: host}) {
			t.Error(host)
		}
	}
	for _, name := range []string{"../denied.m3u8", "../redirect.m3u8"} {
		link, _ := start(name, true)
		get(link, 502)
	}
	if directHits.Load() != 0 || proxyHits.Load() == 0 {
		t.Fatal("policy")
	}
	// Explicit node selection is scoped to its own session and cannot
	// inherit fallback from a concurrent rule-driven player.
	manual, err := startHLS(p, 0, "http://stream.test/live/master.m3u8", "QA", nil, false)
	if err != nil {
		t.Fatal(err)
	}
	get(manual, 200)
	stopHLS(manual)
	failed := transport(nil)
	failed.DialContext = func(context.Context, string, string) (net.Conn, error) { return nil, io.ErrUnexpectedEOF }
	p.pools.Store(0, failed)
	link, _ := start("master.m3u8", false)
	get(link, 502)
	if directHits.Load() != 0 {
		t.Fatal("default direct")
	}
	link, _ = start("master.m3u8", true)
	get(link, 200)
	manual, err = startHLS(p, 0, "http://stream.test/live/master.m3u8", "QA", nil, false)
	if err != nil {
		t.Fatal(err)
	}
	defer stopHLS(manual)
	get(manual, 502)
	if directHits.Load() != 1 {
		t.Fatal("fallback not used")
	}
}

func TestHLSLocalVariants(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Cookie") != "qa=fixture" {
			t.Error("same-origin cookie missing")
		}
		if r.URL.Path == "/master.m3u8" {
			fmt.Fprint(w, "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"sound\",NAME=\"QA\",URI=\"audio.m3u8\"\n"+
				"#EXT-X-STREAM-INF:BANDWIDTH=100,AUDIO=\"sound\"\nlow.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=200,AUDIO=\"sound\"\nhigh.m3u8\n")
		} else {
			fmt.Fprint(w, "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"key.key\"\n#EXTINF:2,\npart.ts\n#EXT-X-ENDLIST\n")
		}
	}))
	defer server.Close()
	local, err := startHLSWithContext(nil, -1, server.URL+"/master.m3u8", "QA", nil, false, false, http.Header{"Cookie": {"qa=fixture"}})
	if err != nil {
		t.Fatal(err)
	}
	defer stopHLS(local)
	get := func(link string) string {
		resp, err := http.Get(link)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		b, err := io.ReadAll(resp.Body)
		if err != nil || resp.StatusCode != 200 {
			t.Fatalf("read: %d %v", resp.StatusCode, err)
		}
		return string(b)
	}
	high := get(strings.TrimSuffix(local, ".m3u8") + "-2.m3u8")
	if strings.Contains(high, "BANDWIDTH=100") || !strings.Contains(high, "BANDWIDTH=200,AUDIO=\"sound\"") || !strings.Contains(high, "TYPE=AUDIO") {
		t.Fatal("variant selection lost rendition")
	}
	media := get(strings.Split(high, "\n")[3])
	if !strings.Contains(media, "METHOD=AES-128") || strings.Contains(media, server.URL) || strings.Contains(media, "part.ts") {
		t.Fatal("segment or key escaped relay")
	}
}
