package main

/*
#include <stdlib.h>
*/
import "C"
import (
	"context"
	"crypto/tls"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/url"
	"os"
	"strconv"
	"strings"
	"sync"
	"time"
	"unsafe"

	"github.com/Dreamacro/clash/adapter"
	clash "github.com/Dreamacro/clash/constant"
	"gopkg.in/yaml.v3"
)

type profile struct {
	pools     sync.Map      // index -1 is the direct route in rule mode
	Sets      []choiceGroup `json:"sets"`
	Supported int           `json:"supported"`
	byName    map[string]int
	policy    []rule
	Labels    []string `json:"labels"`
	Groups    int      `json:"groups"`
	Rules     int      `json:"rules"`
	Ignored   int      `json:"ignored"`
	nodes     []clash.Proxy
}

func parseNode(p map[string]any) (out clash.Proxy) {
	defer func() {
		if recover() != nil {
			out = nil
		}
	}()
	switch p["type"] {
	case "ss", "vmess", "http", "socks5":
	default:
		return nil
	}
	if p["interface-name"] != nil || p["routing-mark"] != nil {
		return nil
	}
	x, err := adapter.ParseProxy(p)
	if err != nil {
		return nil
	}
	return x
}
func parseProfile(data []byte) (result *profile) {
	defer func() {
		if recover() != nil {
			result = nil
		}
	}()
	var doc struct {
		Proxies []map[string]any `yaml:"proxies"`
		Groups  []choiceGroup    `yaml:"proxy-groups"`
		Rules   []string         `yaml:"rules"`
	}
	if len(data) > 2000000 || yaml.Unmarshal(data, &doc) != nil {
		return nil
	}
	r := &profile{Labels: []string{}, Groups: len(doc.Groups), Rules: len(doc.Rules)}
	for _, p := range doc.Proxies {
		if len(r.nodes) >= 512 {
			r.Ignored++
			continue
		}
		node := parseNode(p)
		if node == nil {
			r.Ignored++
			continue
		}
		r.nodes = append(r.nodes, node)
		r.Labels = append(r.Labels, node.Name()+" · "+fmt.Sprint(p["type"]))
	}
	r.Sets = doc.Groups
	r.compile(doc.Rules)
	return r
}

var configLock sync.RWMutex
var activeProfile *profile

//export loadProfile
func loadProfile(buf unsafe.Pointer, size C.int) *C.char {
	p := parseProfile(C.GoBytes(buf, size))
	if p == nil {
		return C.CString("{}")
	}
	if len(p.nodes) > 0 {
		configLock.Lock()
		old := activeProfile
		activeProfile = p
		configLock.Unlock()
		if old != nil {
			old.closeIdle()
		}
	}
	b, _ := json.Marshal(p)
	return C.CString(string(b))
}

func (p *profile) pool(index int) *http.Transport {
	if cached, ok := p.pools.Load(index); ok {
		return cached.(*http.Transport)
	}
	var proxy clash.Proxy
	if index >= 0 {
		proxy = p.nodes[index]
	}
	pool, _ := p.pools.LoadOrStore(index, transport(proxy))
	return pool.(*http.Transport)
}
func (p *profile) closeIdle() {
	p.pools.Range(func(_, value any) bool {
		value.(*http.Transport).CloseIdleConnections()
		return true
	})
}
func transport(proxy clash.Proxy) *http.Transport {
	return &http.Transport{ForceAttemptHTTP2: true, MaxIdleConns: 24, MaxIdleConnsPerHost: 6, IdleConnTimeout: 45 * time.Second, TLSHandshakeTimeout: 12 * time.Second, ResponseHeaderTimeout: 25 * time.Second,
		DialContext: func(ctx context.Context, network, addr string) (net.Conn, error) {
			host, port, err := net.SplitHostPort(addr)
			if err != nil {
				return nil, err
			}
			n, err := strconv.Atoi(port)
			if err != nil {
				return nil, err
			}
			m := &clash.Metadata{NetWork: clash.TCP, Type: clash.HTTP, Host: host, DstPort: clash.Port(n)}
			if ip := net.ParseIP(host); ip != nil {
				if ip.IsLoopback() || ip.IsPrivate() || ip.IsLinkLocalUnicast() || ip.IsUnspecified() || ip.To4() != nil && ip.To4()[0] == 100 && ip.To4()[1]&192 == 64 {
					return nil, fmt.Errorf("private address")
				}
				m.Host = ""
				m.DstIP = ip
			}
			ctx, cancel := context.WithTimeout(ctx, 15*time.Second)
			defer cancel()
			if proxy == nil {
				return (&net.Dialer{}).DialContext(ctx, network, addr)
			}
			return proxy.DialContext(ctx, m)
		}}
}
func browserError(w io.Writer, reason string) {
	json.NewEncoder(w).Encode(map[string]string{"error": reason})
}

func browserFailure(err error) string {
	var certificate *tls.CertificateVerificationError
	var dns *net.DNSError
	var network net.Error
	switch {
	case errors.As(err, &certificate):
		return "certificate"
	case errors.As(err, &dns):
		return "dns"
	case errors.As(err, &network) && network.Timeout():
		return "timeout"
	}
	return "connection"
}

func browserRedirect(r *http.Request, via []*http.Request) error {
	if len(via) >= 8 {
		return http.ErrUseLastResponse
	}
	first := via[0].URL
	if r.URL.User != nil || first.Scheme != r.URL.Scheme || !strings.EqualFold(first.Host, r.URL.Host) {
		return http.ErrUseLastResponse
	}
	return nil
}

func stream(pool *http.Transport, raw string, w io.WriteCloser) {
	defer w.Close()
	defer func() { recover() }()
	var in struct {
		URL, Method string
		MainFrame   bool
		Headers     map[string]string
	}
	if json.Unmarshal([]byte(raw), &in) != nil || in.Method != "GET" && in.Method != "HEAD" {
		browserError(w, "method")
		return
	}
	u, e := url.Parse(in.URL)
	if e != nil || u.User != nil || u.Scheme != "https" && u.Scheme != "http" {
		return
	}
	req, e := http.NewRequest(in.Method, in.URL, nil)
	if e != nil {
		return
	}
	for k, v := range in.Headers {
		switch strings.ToLower(k) {
		case "connection", "proxy-authorization", "host", "accept-encoding", "transfer-encoding", "content-length":
			continue
		}
		req.Header.Set(k, v)
	}
	client := http.Client{Transport: pool, Timeout: 90 * time.Second, CheckRedirect: browserRedirect}
	// Main-frame navigation must go through WebView to use the new origin and policy.
	if in.MainFrame {
		client.CheckRedirect = func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }
	}
	resp, e := client.Do(req)
	if e != nil {
		browserError(w, browserFailure(e))
		return
	}
	defer resp.Body.Close()
	switch resp.StatusCode {
	case 301, 302, 303, 307, 308:
		next, err := resp.Location()
		if err != nil || next.User != nil || !in.MainFrame || next.Hostname() == "" ||
			(next.Scheme != "https" && next.Scheme != "http") || (u.Scheme == "https" && next.Scheme != "https") {
			browserError(w, "redirect")
			return
		}
		json.NewEncoder(w).Encode(map[string]any{"redirect": next.String(), "cookies": resp.Header.Values("Set-Cookie")})
		return
	}
	h := map[string]string{}
	for k := range resp.Header {
		h[k] = resp.Header.Get(k)
	}
	if json.NewEncoder(w).Encode(map[string]any{"code": resp.StatusCode, "headers": h}) != nil {
		return
	}
	io.Copy(w, resp.Body)
}

//export browseVia
func browseVia(index C.int, raw *C.char, fd C.int) {
	file := os.NewFile(uintptr(fd), "private-browser")
	configLock.RLock()
	p := activeProfile
	configLock.RUnlock()
	if p != nil && index == -2 {
		request := C.GoString(raw)
		go func() {
			i := p.route(request)
			if i == -1 {
				stream(p.pool(-1), request, file)
			} else if i >= 0 {
				stream(p.pool(i), request, file)
			} else {
				browserError(file, "policy")
				file.Close()
			}
		}()
		return
	}
	if p == nil || index < 0 || int(index) >= len(p.nodes) {
		browserError(file, "profile")
		file.Close()
		return
	}
	go stream(p.pool(int(index)), C.GoString(raw), file)
}
