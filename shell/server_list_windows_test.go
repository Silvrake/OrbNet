package main

import (
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestServerListPath(t *testing.T) {
	dir := t.TempDir()
	file := filepath.Join(dir, "服务器 清单.json")
	if err := os.WriteFile(file, []byte("\xef\xbb\xbf"+`{"tcpStun":["192.0.2.1:3478"],"mqtt":["broker.example:1883"],"other":"private"}`), 0600); err != nil {
		t.Fatal(err)
	}
	const host = "127.0.0.1:41650"
	for _, tc := range []struct {
		path, origin string
		status       int
	}{
		{file, "http://" + host, 200}, {" \"" + file + "\" ", "http://" + host, 200},
		{file, "https://invalid.example", 403}, {"relative.json", "http://" + host, 422},
		{"\\\\server\\share\\path.json", "http://" + host, 422}, {file + ":alt.json", "http://" + host, 422},
	} {
		r := httptest.NewRequest("POST", "http://"+host+"/native/server-list", strings.NewReader(tc.path))
		r.Header.Set("Origin", tc.origin)
		r.Header.Set("X-OrbNet-Import", "1")
		w := httptest.NewRecorder()
		serverListByPath(host)(w, r)
		if w.Code != tc.status || strings.Contains(w.Body.String(), "private") || strings.Contains(w.Body.String(), dir) {
			t.Fatalf("status %d expected %d", w.Code, tc.status)
		}
	}
	for _, bad := range []string{"{}", `{"tcpStun":["192.0.2.1:3478"],"mqtt":["user@broker.example:1883"]}`, strings.Repeat(" ", 32769)} {
		if err := os.WriteFile(file, []byte(bad), 0600); err != nil {
			t.Fatal(err)
		}
		if _, err := readServerFile(file); err == nil {
			t.Error("accepted invalid file")
		}
	}
}
