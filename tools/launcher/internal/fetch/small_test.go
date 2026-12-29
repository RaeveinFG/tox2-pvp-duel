package fetch

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"io"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"strings"
	"testing"
)

func TestRedirectTargetDoesNotFollow(t *testing.T) {
	srv := useServer(t, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/releases/latest" {
			t.Errorf("%s was requested", r.URL.Path)
		}
		http.Redirect(w, r, "/releases/tag/launcher-v1.5.1", http.StatusFound)
	}))
	got, err := RedirectTarget(context.Background(), srv.URL+"/releases/latest")
	if err != nil || got != srv.URL+"/releases/tag/launcher-v1.5.1" {
		t.Errorf("got %q, %v", got, err)
	}
}

func TestRedirectTargetWithoutRedirect(t *testing.T) {
	srv := useServer(t, http.NotFoundHandler())
	if got, err := RedirectTarget(context.Background(), srv.URL); err == nil {
		t.Errorf("a page without a redirect gave %q", got)
	}
}

func TestText(t *testing.T) {
	srv := useServer(t, http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/sums" {
			http.NotFound(w, r)
			return
		}
		_, _ = w.Write([]byte("twelve bytes"))
	}))
	ctx := context.Background()
	if got, err := Text(ctx, srv.URL+"/sums", 12); err != nil || got != "twelve bytes" {
		t.Errorf("got %q, %v", got, err)
	}
	if _, err := Text(ctx, srv.URL+"/sums", 11); err == nil {
		t.Error("a text over the limit was accepted")
	}
	if _, err := Text(ctx, srv.URL+"/gone", 12); err == nil {
		t.Error("a missing file was accepted")
	}
	if _, err := Text(ctx, strings.Replace(srv.URL, "https:", "http:", 1)+"/sums", 12); err == nil {
		t.Error("a request without HTTPS was accepted")
	}
}

// Sony's update servers have no HTTPS. Only they may be read without it, and
// they may not send the launcher somewhere else.
func TestPlainHTTPOnlyFromThePlainHosts(t *testing.T) {
	other := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) { io.WriteString(w, "other") }))
	defer other.Close()
	var to string
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if to != "" {
			http.Redirect(w, r, to, http.StatusFound)
			return
		}
		io.WriteString(w, "list")
	}))
	defer srv.Close()

	if plainHost("127.0.0.1") || plainHost("ps3.update.playstation.net.example.invalid") || plainHost("example.invalid") {
		t.Error("a foreign host counts as one of Sony's")
	}
	if !plainHost("fus01.ps3.update.playstation.net") || !plainHost("DUS01.PS3.update.playstation.net") {
		t.Error("Sony's update servers are refused")
	}
	if _, err := Text(t.Context(), srv.URL, 100); err == nil {
		t.Error("plain HTTP was used for an unknown host")
	}

	old := plainHost
	defer func() { plainHost = old }()
	plainHost = func(host string) bool { return host == "127.0.0.1" }
	if got, err := Text(t.Context(), srv.URL, 100); err != nil || got != "list" {
		t.Errorf("got %q, %v", got, err)
	}
	sum := sha256.Sum256([]byte("list"))
	dest := filepath.Join(t.TempDir(), "list")
	pin := Pin{SHA256: hex.EncodeToString(sum[:]), Size: 4}
	if err := Download(t.Context(), srv.URL, dest, pin, &nopProgress{}); err != nil {
		t.Errorf("download: %v", err)
	}
	for _, to = range []string{other.URL, "https://example.invalid/"} {
		if _, err := Text(t.Context(), srv.URL, 100); !errors.Is(err, errRedirectRefused) {
			t.Errorf("redirect to %s: %v", to, err)
		}
		if err := Download(t.Context(), srv.URL, dest+"2", pin, &nopProgress{}); !errors.Is(err, errRedirectRefused) {
			t.Errorf("download with a redirect to %s: %v", to, err)
		}
	}
}
