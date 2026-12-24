package fetch

import (
	"context"
	"net/http"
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
