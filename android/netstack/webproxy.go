package main

import "C"

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"net/http/httputil"
	"net/url"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"golang.org/x/net/netutil"
)

// Each WebView proxy owns a loopback listener and a snapshot of the selected policy.
// Chromium owns TLS, cookies, redirects and streaming request bodies.
type webMetrics struct {
	direct, proxied, dialErrors, answered, earlyClose, slow, clientGone, reset, eof, other atomic.Int64
	dialMax, replyMax                                                                      atomic.Int64
}

func peak(max *atomic.Int64, ms int64) {
	for previous := max.Load(); ms > previous; previous = max.Load() {
		if max.CompareAndSwap(previous, ms) {
			break
		}
	}
}

// Record only the destination of an unanswered proxied tunnel, never its contents.
// Only WebView knows whether the corresponding navigation was a GET.
type webDrop struct {
	authority string
	at        time.Time
}
type webProxy struct {
	dropMu                                               sync.Mutex
	drops                                                [32]webDrop
	nextDrop                                             int
	metrics                                              webMetrics
	profile                                              *profile
	index                                                int
	picks                                                map[string]string
	direct                                               *http.Transport
	server                                               *http.Server
	cancel                                               context.CancelFunc
	ctx                                                  context.Context
	requests, tunnels, failures, noReply, received, sent atomic.Int64
}

var browsers sync.Map

func listenWeb(p *profile, index int, picks map[string]string) (*webProxy, int, error) {
	if p == nil || index < -2 || index == -1 || index >= len(p.nodes) {
		return nil, 0, net.ErrClosed
	}
	l, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return nil, 0, err
	}
	ctx, cancel := context.WithCancel(context.Background())
	b := &webProxy{profile: p, index: index, picks: picks, direct: directHLS(), ctx: ctx, cancel: cancel}
	b.direct.DisableCompression = true
	b.server = &http.Server{Handler: b, BaseContext: func(net.Listener) context.Context { return ctx },
		ReadHeaderTimeout: 12 * time.Second, IdleTimeout: 45 * time.Second, MaxHeaderBytes: 65536,
		ErrorLog: log.New(io.Discard, "", 0)}
	go b.server.Serve(netutil.LimitListener(l, 96))
	return b, l.Addr().(*net.TCPAddr).Port, nil
}
func (b *webProxy) close() {
	b.cancel()
	b.server.Close()
	b.direct.CloseIdleConnections()
}
func (b *webProxy) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	connect := r.Method == http.MethodConnect
	u := r.URL
	if connect {
		host, port, err := net.SplitHostPort(r.Host)
		n, e := strconv.Atoi(port)
		if err != nil || e != nil || n < 1 || n > 65535 || host == "" || strings.ContainsAny(host, "/@?#\\%") {
			w.WriteHeader(400)
			return
		}
		u = &url.URL{Scheme: "https", Host: r.Host}
	} else if u.Scheme != "http" || !u.IsAbs() || !strings.EqualFold(u.Host, r.Host) {
		w.WriteHeader(400)
		return
	}
	if !publicMedia(u) {
		w.WriteHeader(403)
		return
	}
	index := b.index
	if index == -2 {
		rule, _ := json.Marshal(struct {
			URL   string
			Picks map[string]string
		}{u.String(), b.picks})
		index = b.profile.route(string(rule))
	}
	if index < -1 || index >= len(b.profile.nodes) {
		b.failures.Add(1)
		w.WriteHeader(403)
		return
	}
	pool := b.direct
	if index >= 0 {
		pool = b.profile.pool(index)
	}
	if connect {
		if index < 0 {
			b.metrics.direct.Add(1)
		} else {
			b.metrics.proxied.Add(1)
		}
		b.tunnel(w, r, pool, index >= 0)
		return
	}
	b.requests.Add(1)
	proxy := httputil.ReverseProxy{
		Transport: pool,
		Rewrite: func(pr *httputil.ProxyRequest) {
			pr.Out.Header.Del("Proxy-Authorization")
			pr.Out.Header.Del("Proxy-Connection")
			pr.Out.URL.RawQuery = pr.In.URL.RawQuery
		},
		ErrorHandler: func(w http.ResponseWriter, _ *http.Request, _ error) { b.failures.Add(1); w.WriteHeader(502) },
		ErrorLog:     b.server.ErrorLog,
	}
	proxy.ServeHTTP(w, r)
}
func (b *webProxy) tunnel(w http.ResponseWriter, r *http.Request, pool *http.Transport, proxied bool) {
	started := time.Now()
	ctx, cancel := context.WithTimeout(r.Context(), 8*time.Second)
	upstream, err := pool.DialContext(ctx, "tcp", r.Host)
	cancel()
	peak(&b.metrics.dialMax, time.Since(started).Milliseconds())
	if err != nil {
		b.metrics.dialErrors.Add(1)
		b.failures.Add(1)
		w.WriteHeader(502)
		return
	}
	defer upstream.Close()
	client, buf, err := w.(http.Hijacker).Hijack()
	if err != nil {
		return
	}
	defer client.Close()
	// Server.Close does not own hijacked connections.
	stop := context.AfterFunc(b.ctx, func() { client.Close(); upstream.Close() })
	defer stop()
	if _, err = io.WriteString(client, "HTTP/1.1 200 Connection Established\r\n\r\n"); err != nil {
		return
	}
	b.tunnels.Add(1)
	var clientDone atomic.Bool
	var written atomic.Int64
	// Start counting reply latency only when a client actually uses a tunnel.
	// A speculative connection can be idle before the first request.
	first := make(chan time.Time, 1)
	go func() {
		defer upstream.Close()
		// Do not use bufio.Reader.WriteTo: it can issue an empty first write.
		block := make([]byte, 32*1024)
		for {
			nr, readErr := buf.Reader.Read(block)
			if nr > 0 {
				if written.Load() == 0 {
					first <- time.Now()
					upstream.SetReadDeadline(time.Now().Add(9 * time.Second))
				}
				nw, writeErr := upstream.Write(block[:nr])
				b.sent.Add(int64(nw))
				written.Add(int64(nw))
				if writeErr != nil || nw != nr {
					return
				}
			}
			if readErr != nil {
				clientDone.Store(true)
				return
			}
		}
	}()
	block := make([]byte, 32*1024)
	n, readErr := upstream.Read(block)
	upstream.SetReadDeadline(time.Time{})
	var delay int64
	select {
	case sent := <-first:
		delay = time.Since(sent).Milliseconds()
	default:
	}
	if n > 0 {
		b.metrics.answered.Add(1)
		peak(&b.metrics.replyMax, delay)
		b.received.Add(int64(n))
		if _, err = client.Write(block[:n]); err != nil {
			return
		}
		if readErr == nil {
			more, _ := io.Copy(client, upstream)
			b.received.Add(more)
		}
	} else if b.ctx.Err() == nil {
		if written.Load() == 0 || clientDone.Load() {
			b.metrics.clientGone.Add(1)
			return
		}
		if proxied && readErr != nil {
			b.dropMu.Lock()
			b.drops[b.nextDrop] = webDrop{r.Host, time.Now()}
			b.nextDrop = (b.nextDrop + 1) % len(b.drops)
			b.dropMu.Unlock()
		}
		b.noReply.Add(1)
		if delay < 1000 {
			b.metrics.earlyClose.Add(1)
		}
		var ne net.Error
		switch {
		case errors.As(readErr, &ne) && ne.Timeout():
			b.metrics.slow.Add(1)
		case errors.Is(readErr, io.EOF) || errors.Is(readErr, io.ErrUnexpectedEOF):
			b.metrics.eof.Add(1)
		case readErr != nil && strings.Contains(readErr.Error(), "reset by peer"):
			b.metrics.reset.Add(1)
		default:
			b.metrics.other.Add(1)
		}
	}
}

func (b *webProxy) takeDrop(authority string) bool {
	b.dropMu.Lock()
	defer b.dropMu.Unlock()
	found := false
	for i, d := range b.drops {
		if d.authority != "" && strings.EqualFold(authority, d.authority) {
			if time.Since(d.at) < 2*time.Second {
				found = true
			}
			b.drops[i] = webDrop{}
		}
	}
	return found
}

//export webTakeDrop
func webTakeDrop(port C.int, host *C.char, dst C.int) C.int {
	if v, ok := browsers.Load(int(port)); ok && v.(*webProxy).takeDrop(net.JoinHostPort(C.GoString(host), strconv.Itoa(int(dst)))) {
		return 1
	}
	return 0
}

//export webMetricsSnapshot
func webMetricsSnapshot(port C.int) *C.char {
	if v, ok := browsers.Load(int(port)); ok {
		m := &v.(*webProxy).metrics
		return C.CString(fmt.Sprintf("proxy=%d direct=%d dialErr=%d maxDialMs=%d replies=%d maxReplyMs=%d early=%d timeout=%d eof=%d reset=%d other=%d idle=%d", m.proxied.Load(), m.direct.Load(), m.dialErrors.Load(), m.dialMax.Load(), m.answered.Load(), m.replyMax.Load(), m.earlyClose.Load(), m.slow.Load(), m.eof.Load(), m.reset.Load(), m.other.Load(), m.clientGone.Load()))
	}
	return nil
}

//export webListen
func webListen(index C.int, raw *C.char) C.int {
	var picks map[string]string
	if json.Unmarshal([]byte(C.GoString(raw)), &picks) != nil {
		return 0
	}
	configLock.RLock()
	p := activeProfile
	configLock.RUnlock()
	b, port, err := listenWeb(p, int(index), picks)
	if err != nil {
		return 0
	}
	browsers.Store(port, b)
	return C.int(port)
}

//export webClose
func webClose(port C.int) *C.char {
	if v, ok := browsers.LoadAndDelete(int(port)); ok {
		b := v.(*webProxy)
		b.close()
		return C.CString("http=" + strconv.FormatInt(b.requests.Load(), 10) + " tunnels=" + strconv.FormatInt(b.tunnels.Load(), 10) + " failed=" + strconv.FormatInt(b.failures.Load(), 10) + " empty=" + strconv.FormatInt(b.noReply.Load(), 10) + " sent=" + strconv.FormatInt(b.sent.Load(), 10) + " received=" + strconv.FormatInt(b.received.Load(), 10))
	}
	return nil
}
