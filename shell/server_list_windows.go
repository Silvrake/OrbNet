//go:build windows

package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"golang.org/x/sys/windows"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
)

type serverFile struct {
	Name string   `json:"name"`
	TCP  []string `json:"tcpStun"`
	MQTT []string `json:"mqtt"`
}

func readServerFile(path string) (serverFile, error) {
	var out serverFile
	invalid := errors.New("invalid server list")
	if !strings.EqualFold(filepath.Ext(path), ".json") {
		return out, invalid
	}
	// Limit elevated shell reads to JSON on local disks. OpenInRoot rejects
	// links that escape the volume and Windows device names.
	path = filepath.Clean(path)
	vol := filepath.VolumeName(path)
	if !filepath.IsAbs(path) || len(vol) != 2 || strings.Contains(path[2:], ":") {
		return out, invalid
	}
	root := vol + "\\"
	drive, err := windows.UTF16PtrFromString(root)
	if err != nil {
		return out, invalid
	}
	switch windows.GetDriveType(drive) {
	case windows.DRIVE_FIXED, windows.DRIVE_REMOVABLE:
	default:
		return out, invalid
	}
	f, err := os.OpenInRoot(root, path[3:])
	if err != nil {
		return out, invalid
	}
	defer f.Close()
	st, err := f.Stat()
	if err != nil || !st.Mode().IsRegular() || st.Size() > 32768 {
		return out, invalid
	}
	b, err := io.ReadAll(io.LimitReader(f, 32769))
	if err != nil || len(b) > 32768 || json.Unmarshal(bytes.TrimPrefix(b, []byte{0xef, 0xbb, 0xbf}), &out) != nil || len(out.TCP) == 0 || len(out.MQTT) == 0 {
		return serverFile{}, invalid
	}
	if len(out.TCP)+len(out.MQTT) > 64 {
		return serverFile{}, invalid
	}
	pattern := regexp.MustCompile("^[a-zA-Z0-9.-]+:[0-9]{1,5}$")
	for i, group := range [][]string{out.TCP, out.MQTT} {
		for _, addr := range group {
			host, p, _ := strings.Cut(addr, ":")
			port, _ := strconv.Atoi(p)
			if len(addr) >= 96 || !pattern.MatchString(addr) || !strings.Contains(host, ".") || port < 1024 || port > 65535 || (i == 0 && net.ParseIP(host).To4() == nil) {
				return serverFile{}, invalid
			}
		}
	}
	out.Name = filepath.Base(path)
	return out, nil
}

func serverListByPath(host string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Cache-Control", "no-store")
		if r.Host != host || r.Header.Get("Origin") != "http://"+host || r.Header.Get("X-OrbNet-Import") != "1" {
			w.WriteHeader(403)
			return
		}
		if r.Method != http.MethodPost {
			w.WriteHeader(405)
			return
		}
		b, err := io.ReadAll(http.MaxBytesReader(w, r.Body, 8192))
		if err != nil {
			w.WriteHeader(400)
			return
		}
		path := strings.TrimSpace(string(b))
		if len(path) > 1 && path[0] == '"' && path[len(path)-1] == '"' {
			path = path[1 : len(path)-1]
		}
		out, err := readServerFile(path)
		if err != nil {
			w.WriteHeader(422)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		json.NewEncoder(w).Encode(out)
	}
}
