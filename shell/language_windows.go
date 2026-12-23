package main

import (
	"golang.org/x/sys/windows"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"sync"
)

var languageChanged = make(chan struct{}, 1)
var langLock sync.RWMutex
var choice = "auto"

func validLanguage(s string) bool { return s == "auto" || s == "zh" || s == "en" }
func uiLanguage() string {
	langLock.RLock()
	defer langLock.RUnlock()
	return choice
}
func localized(zh, en string) string {
	code := uiLanguage()
	if code == "zh" {
		return zh
	}
	if code == "auto" {
		id, _, _ := windows.NewLazySystemDLL("kernel32.dll").NewProc("GetUserDefaultUILanguage").Call()
		if id&0x3ff == 4 {
			return zh
		}
	}
	return en
}
func init() {
	if b, err := os.ReadFile(filepath.Join(dataDir(), "language.txt")); err == nil && validLanguage(string(b)) {
		choice = string(b)
	}
}
func setLanguage(host string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if r.Method != "POST" || r.Host != host || r.Header.Get("Origin") != "http://"+host {
			http.Error(w, "forbidden", 403)
			return
		}
		b, err := io.ReadAll(io.LimitReader(r.Body, 5))
		if err != nil || !validLanguage(string(b)) {
			http.Error(w, "invalid language", 400)
			return
		}
		langLock.Lock()
		err = os.WriteFile(filepath.Join(dataDir(), "language.txt"), b, 0600)
		if err == nil {
			choice = string(b)
		}
		langLock.Unlock()
		if err != nil {
			http.Error(w, "cannot save preference", 500)
			return
		}
		select {
		case languageChanged <- struct{}{}:
		default:
		}
		w.WriteHeader(204)
	}
}
