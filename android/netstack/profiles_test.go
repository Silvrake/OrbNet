package main

import (
	"bytes"
	"context"
	"encoding/json"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"sync/atomic"
	"testing"
)

func TestProfile(t *testing.T) {
	path := os.Getenv("ORB_TEST_PROFILE")
	if path == "" {
		t.Skip("optional local profile")
	}
	b, e := os.ReadFile(path)
	if e != nil {
		t.Fatal("read failed")
	}
	p := parseProfile(b)
	if p == nil {
		t.Fatal("parse failed")
	}
	t.Log(len(p.nodes), p.Ignored, p.Groups, p.Rules)
	if p.Ignored != 0 || len(p.nodes) == 0 {
		t.Fatal("node omitted")
	}
}

type responseSink struct{ bytes.Buffer }

func (*responseSink) Close() error { return nil }

func TestBrowserReuse(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		io.WriteString(w, "test content")
	}))
	defer server.Close()
	p := new(profile)
	defer p.closeIdle()
	if p.pool(-1) == new(profile).pool(-1) {
		t.Fatal("profile pool shared")
	}
	var dials int32
	p.pool(-1).DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		atomic.AddInt32(&dials, 1)
		return (&net.Dialer{}).DialContext(ctx, network, addr)
	}
	request, _ := json.Marshal(map[string]string{"URL": server.URL, "Method": "GET"})
	for i := 0; i < 12; i++ {
		out := new(responseSink)
		stream(p.pool(-1), string(request), out)
		if !bytes.HasSuffix(out.Bytes(), []byte("test content")) {
			t.Fatal("response")
		}
	}
	if atomic.LoadInt32(&dials) != 1 {
		t.Fatal("expected one connection")
	}
}
