package main

import "C"

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"net"
	"net/http"
	"net/url"
	"path"
	"regexp"
	"strconv"
	"strings"
	"sync"
	"time"
)

// One loopback session per player. No arbitrary destination parameter or global proxy.
type hlsSession struct {
	p             *profile
	index         int
	picks         map[string]string
	agent, origin string
	entry         *url.URL
	headers       http.Header
	network       *mesh
	fallback      bool
	direct        *http.Transport
	server        *http.Server
	mu            sync.Mutex
	resources     map[string]string
	ring          []string
	cursor        int
}

var hlsPlayers sync.Map
var errHLS = errors.New("invalid HLS resource")

func publicMedia(u *url.URL) bool {
	if u == nil || u.User != nil || (u.Scheme != "https" && u.Scheme != "http") || len(u.String()) > 16384 {
		return false
	}
	host := strings.ToLower(strings.TrimSuffix(u.Hostname(), "."))
	if ip := net.ParseIP(host); ip != nil {
		v := ip.To4()
		return ip.IsGlobalUnicast() && !ip.IsPrivate() && !(v != nil && v[0] == 100 && v[1]&192 == 64)
	}
	return strings.Contains(host, ".") && !strings.HasSuffix(host, ".local") && !strings.HasSuffix(host, ".localhost") && strings.Trim(host, "0123456789.") != ""
}

func (s *hlsSession) register(u *url.URL, playlist bool) (string, error) {
	if !s.allowed(u) {
		return "", errHLS
	}
	u.Fragment = ""
	raw := u.String()
	ext := strings.ToLower(path.Ext(u.Path))
	switch ext {
	case ".m3u8", ".ts", ".aac", ".mp4", ".m4s", ".vtt", ".mp3", ".m4a", ".key":
	default:
		ext = ".bin"
	}
	if playlist {
		ext = ".m3u8"
	}
	key := s.origin + "/" + fmtHash(raw) + ext
	s.mu.Lock()
	defer s.mu.Unlock()
	if _, ok := s.resources[key]; !ok {
		if len(s.ring) < 32768 {
			s.ring = append(s.ring, key)
		} else {
			// Keep the entry playlist, expire older segment references on long live streams.
			s.cursor = s.cursor%(len(s.ring)-1) + 1
			delete(s.resources, s.ring[s.cursor])
			s.ring[s.cursor] = key
		}
		s.resources[key] = raw
	}
	return key, nil
}

func sameMediaOrigin(a, b *url.URL) bool {
	return a != nil && b != nil && a.Scheme == b.Scheme && strings.EqualFold(a.Host, b.Host)
}

func localMedia(u *url.URL) bool {
	if u == nil || u.User != nil || (u.Scheme != "http" && u.Scheme != "https") || len(u.String()) > 16384 {
		return false
	}
	ip := net.ParseIP(u.Hostname())
	return ip != nil && (ip.IsPrivate() || ip.IsLoopback() || ip.To4() != nil && ip.To4()[0] == 100 && ip.To4()[1]&192 == 64)
}

func (s *hlsSession) allowed(u *url.URL) bool {
	if s.network != nil {
		return localMedia(u) && s.network.routed(net.ParseIP(u.Hostname()))
	}
	if localMedia(s.entry) {
		return localMedia(u) && sameMediaOrigin(s.entry, u)
	}
	return publicMedia(u)
}
func fmtHash(raw string) string {
	sum := sha256.Sum256([]byte(raw))
	return hex.EncodeToString(sum[:16])
}

var uriAttr = regexp.MustCompile(`(?i)([:,])([ \t]*URI[ \t]*=[ \t]*)"([^"]+)"`)
var hasAttr = regexp.MustCompile(`(?i)[:,][ \t]*URI[ \t]*=`)
var variantPath = regexp.MustCompile(`^(.*/[a-f0-9]{32})-([1-9][0-9]{0,3})\.m3u8$`)

func selectVariant(data []byte, selected int) ([]byte, error) {
	if selected == 0 {
		return data, nil
	}
	var out strings.Builder
	variant := 0
	pending := false
	for _, line := range strings.Split(string(data), "\n") {
		if strings.HasPrefix(line, "#EXT-X-STREAM-INF:") {
			variant++
			pending = true
			if variant != selected {
				continue
			}
		} else if pending && line != "" && !strings.HasPrefix(line, "#") {
			pending = false
			if variant != selected {
				continue
			}
		}
		if !strings.HasPrefix(line, "#EXT-X-I-FRAME-STREAM-INF:") {
			out.WriteString(line)
			out.WriteByte('\n')
		}
	}
	if selected > variant {
		return nil, errHLS
	}
	return []byte(out.String()), nil
}

func (s *hlsSession) rewrite(base *url.URL, b []byte) ([]byte, error) {
	b = bytes.TrimPrefix(b, []byte{0xef, 0xbb, 0xbf})
	if !bytes.HasPrefix(b, []byte("#EXTM3U")) || bytes.IndexByte(b, 0) >= 0 {
		return nil, errHLS
	}
	resolve := func(raw string, playlist bool) (string, error) {
		target, err := base.Parse(raw)
		if err != nil || strings.Contains(raw, "{$") || strings.Contains(raw, "\\") {
			return "", errHLS
		}
		return s.register(target, playlist)
	}
	var out strings.Builder
	nextList := false
	for _, raw := range strings.Split(string(b), "\n") {
		line := strings.TrimSpace(raw)
		if strings.ContainsRune(line, '\r') || len(line) > 65536 {
			return nil, errHLS
		}
		if line == "" {
			continue
		}
		if !strings.HasPrefix(line, "#") {
			var err error
			line, err = resolve(line, nextList)
			if err != nil {
				return nil, err
			}
			nextList = false
		} else if strings.HasPrefix(line, "#EXT-X-STREAM-INF:") {
			nextList = true
		} else if strings.HasPrefix(line, "#EXT-X-CONTENT-STEERING:") || strings.HasPrefix(line, "#EXT-X-DEFINE:") {
			return nil, errHLS
		} else if strings.HasPrefix(line, "#EXT-X-") && hasAttr.MatchString(line) {
			playlist := strings.HasPrefix(line, "#EXT-X-MEDIA:") || strings.HasPrefix(line, "#EXT-X-I-FRAME-STREAM-INF:") || strings.HasPrefix(line, "#EXT-X-RENDITION-REPORT:")
			matches := uriAttr.FindAllStringSubmatchIndex(line, -1)
			if len(matches) != len(hasAttr.FindAllStringIndex(line, -1)) {
				return nil, errHLS
			}
			for i := len(matches) - 1; i >= 0; i-- {
				a, z := matches[i][6], matches[i][7]
				local, err := resolve(line[a:z], playlist)
				if err != nil {
					return nil, err
				}
				line = line[:a] + local + line[z:]
			}
		}
		out.WriteString(line)
		out.WriteByte('\n')
		if out.Len() > 8<<20 {
			return nil, errHLS
		}
	}
	return []byte(out.String()), nil
}

// Resolve direct destinations once and dial only the checked public IP.
func directHLS() *http.Transport {
	pool := transport(nil)
	pool.DialContext = func(ctx context.Context, network, addr string) (net.Conn, error) {
		host, port, err := net.SplitHostPort(addr)
		if err != nil {
			return nil, err
		}
		ctx, cancel := context.WithTimeout(ctx, 15*time.Second)
		defer cancel()
		ips, err := net.DefaultResolver.LookupIPAddr(ctx, host)
		if err != nil {
			return nil, err
		}
		for _, ip := range ips {
			destination := net.JoinHostPort(ip.IP.String(), port)
			if !publicMedia(&url.URL{Scheme: "http", Host: destination}) {
				continue
			}
			conn, err := (&net.Dialer{Timeout: 5 * time.Second}).DialContext(ctx, network, destination)
			if err == nil {
				return conn, nil
			}
		}
		return nil, errHLS
	}
	return pool
}

func (s *hlsSession) fetch(r *http.Request, raw string) (*http.Response, error) {
	for i := 0; i < 8; i++ {
		req, err := http.NewRequestWithContext(r.Context(), http.MethodGet, raw, nil)
		if err != nil || !s.allowed(req.URL) {
			return nil, errHLS
		}
		index := s.index
		if index == -2 {
			policy, _ := json.Marshal(map[string]any{"URL": raw, "Picks": s.picks})
			index = s.p.route(string(policy))
		}
		if index < -1 || index >= len(s.p.nodes) {
			return nil, errHLS
		}
		req.Header.Set("User-Agent", s.agent)
		if sameMediaOrigin(s.entry, req.URL) {
			for name, values := range s.headers {
				req.Header[name] = values
			}
		}
		if v := r.Header.Get("Range"); v != "" && !strings.HasSuffix(r.URL.Path, ".m3u8") {
			req.Header.Set("Range", v)
		}
		rangeValue := req.Header.Get("Range")
		pool := s.direct
		if index >= 0 {
			pool = s.p.pool(index)
		}
		resp, err := pool.RoundTrip(req)
		if err != nil && index >= 0 && s.fallback && r.Context().Err() == nil && browserFailure(err) != "certificate" {
			retry := req.Clone(r.Context())
			if value := rangeValue; value != "" {
				retry.Header.Set("Range", value)
			}
			resp, err = s.direct.RoundTrip(retry)
		}
		if err != nil {
			return nil, err
		}
		if resp.StatusCode == 200 || resp.StatusCode == 206 {
			return resp, nil
		}
		resp.Body.Close()
		if resp.StatusCode < 300 || resp.StatusCode >= 400 {
			return nil, errHLS
		}
		next, err := resp.Location()
		if err != nil || !s.allowed(next) || (req.URL.Scheme == "https" && next.Scheme != "https") {
			return nil, errHLS
		}
		raw = next.String()
	}
	return nil, errHLS
}

func (s *hlsSession) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if r.Host != s.server.Addr || r.URL.IsAbs() || r.URL.RawQuery != "" || r.Header.Get("Origin") != "" || (r.Method != "GET" && r.Method != "HEAD") {
		http.NotFound(w, r)
		return
	}
	resource := r.URL.Path
	variant := 0
	if match := variantPath.FindStringSubmatch(resource); match != nil {
		resource = match[1] + ".m3u8"
		variant, _ = strconv.Atoi(match[2])
	}
	s.mu.Lock()
	raw := s.resources["http://"+r.Host+resource]
	s.mu.Unlock()
	if raw == "" {
		http.NotFound(w, r)
		return
	}
	resp, err := s.fetch(r, raw)
	if err != nil {
		w.WriteHeader(502)
		return
	}
	defer resp.Body.Close()
	w.Header().Set("Cache-Control", "no-store")
	body := bufio.NewReader(resp.Body)
	prefix, _ := body.Peek(10)
	if strings.HasSuffix(r.URL.Path, ".m3u8") || strings.Contains(strings.ToLower(resp.Header.Get("Content-Type")), "mpegurl") || bytes.HasPrefix(bytes.TrimPrefix(prefix, []byte{0xef, 0xbb, 0xbf}), []byte("#EXTM3U")) {
		const limit = 4 << 20
		data, err := io.ReadAll(io.LimitReader(body, limit+1))
		if err != nil || len(data) > limit || resp.StatusCode != 200 {
			w.WriteHeader(502)
			return
		}
		data, err = s.rewrite(resp.Request.URL, data)
		if err == nil {
			data, err = selectVariant(data, variant)
		}
		if err != nil {
			w.WriteHeader(502)
			return
		}
		w.Header().Set("Content-Type", "application/vnd.apple.mpegurl")
		w.Header().Set("Content-Length", strconv.Itoa(len(data)))
		if r.Method == "GET" {
			w.Write(data)
		}
		return
	}
	for _, k := range []string{"Content-Type", "Content-Length", "Accept-Ranges", "Content-Range"} {
		if v := resp.Header.Get(k); v != "" {
			w.Header().Set(k, v)
		}
	}
	w.WriteHeader(resp.StatusCode)
	if r.Method == "GET" {
		io.Copy(w, body)
	}
}

func startHLS(p *profile, index int, raw, agent string, picks map[string]string, fallback bool) (string, error) {
	return startHLSWithContext(p, index, raw, agent, picks, fallback, false, nil)
}

func startHLSWithContext(p *profile, index int, raw, agent string, picks map[string]string, fallback, useMesh bool, headers http.Header) (string, error) {
	u, err := url.Parse(raw)
	var network *mesh
	if useMesh {
		mu.RLock()
		network = current
		mu.RUnlock()
		if network == nil {
			return "", errHLS
		}
		index = -1
	}
	if index == -1 && p == nil {
		p = &profile{}
	}
	if err != nil || p == nil || index < -2 || index >= len(p.nodes) || (!publicMedia(u) && (index != -1 || !localMedia(u))) {
		return "", errHLS
	}
	ln, err := net.Listen("tcp4", "127.0.0.1:0")
	if err != nil {
		return "", err
	}
	var token [24]byte
	if _, err := rand.Read(token[:]); err != nil {
		ln.Close()
		return "", err
	}
	direct := directHLS()
	if network != nil {
		direct.DialContext = func(ctx context.Context, proto, addr string) (net.Conn, error) {
			host, port, err := net.SplitHostPort(addr)
			if err != nil {
				return nil, err
			}
			n, err := strconv.Atoi(port)
			if err != nil {
				return nil, err
			}
			return network.dial(net.ParseIP(host), n)
		}
	} else if localMedia(u) {
		direct.DialContext = (&net.Dialer{Timeout: 10 * time.Second}).DialContext
	}
	s := &hlsSession{fallback: fallback, direct: direct, p: p, index: index, picks: picks, agent: agent, entry: u, network: network, headers: headers, resources: make(map[string]string), origin: "http://" + ln.Addr().String() + "/" + hex.EncodeToString(token[:])}
	s.server = &http.Server{Addr: ln.Addr().String(), Handler: s, ReadHeaderTimeout: 5 * time.Second, IdleTimeout: 30 * time.Second, WriteTimeout: 2 * time.Minute, MaxHeaderBytes: 16384}
	local, err := s.register(u, true)
	if err != nil {
		ln.Close()
		return "", err
	}
	hlsPlayers.Store(local, s)
	go s.server.Serve(ln)
	return local, nil
}
func stopHLS(local string) {
	if v, ok := hlsPlayers.LoadAndDelete(local); ok {
		session := v.(*hlsSession)
		session.server.Close()
		session.direct.CloseIdleConnections()
	}
}

//export hlsOpen
func hlsOpen(index C.int, raw *C.char) *C.char {
	var in struct {
		URL, Agent, Cookie, Referer, RequestOrigin, Authorization string
		Fallback, Mesh                                            bool
		Picks                                                     map[string]string
	}
	if json.Unmarshal([]byte(C.GoString(raw)), &in) != nil {
		return nil
	}
	configLock.RLock()
	p := activeProfile
	configLock.RUnlock()
	headers := make(http.Header)
	for name, value := range map[string]string{"Cookie": in.Cookie, "Referer": in.Referer, "Origin": in.RequestOrigin, "Authorization": in.Authorization} {
		if value != "" && len(value) <= 16384 && !strings.ContainsAny(value, "\r\n\x00") {
			headers.Set(name, value)
		}
	}
	local, err := startHLSWithContext(p, int(index), in.URL, in.Agent, in.Picks, false, in.Mesh, headers)
	if err != nil {
		return nil
	}
	return C.CString(local)
}

//export hlsClose
func hlsClose(local *C.char) { stopHLS(C.GoString(local)) }
