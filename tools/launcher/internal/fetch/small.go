package fetch

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
)

// request makes one GET request, over HTTPS except for the hosts of plainHost.
// The answer has to be closed.
func request(ctx context.Context, client *http.Client, rawURL string) (*http.Response, error) {
	u, err := url.Parse(rawURL)
	if err != nil {
		return nil, err
	}
	if !allowedURL(u) {
		return nil, fmt.Errorf("%s: only HTTPS is allowed", rawURL)
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, rawURL, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", "tox2-launcher")
	return client.Do(req)
}

// Text returns a small text file and refuses one that is longer than limit.
func Text(ctx context.Context, rawURL string, limit int64) (string, error) {
	resp, err := request(ctx, httpClient, rawURL)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return "", fmt.Errorf("%s: HTTP %d", rawURL, resp.StatusCode)
	}
	data, err := io.ReadAll(io.LimitReader(resp.Body, limit+1))
	if err != nil {
		return "", fmt.Errorf("%s: %w", rawURL, err)
	}
	if int64(len(data)) > limit {
		return "", fmt.Errorf("%s is longer than %d bytes", rawURL, limit)
	}
	return string(data), nil
}

// RedirectTarget returns the address rawURL leads to, without going there.
func RedirectTarget(ctx context.Context, rawURL string) (string, error) {
	client := *httpClient
	client.CheckRedirect = func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }
	resp, err := request(ctx, &client, rawURL)
	if err != nil {
		return "", err
	}
	defer resp.Body.Close()
	to, err := resp.Location()
	if errors.Is(err, http.ErrNoLocation) {
		return "", fmt.Errorf("%s: HTTP %d without a redirect", rawURL, resp.StatusCode)
	}
	if err != nil {
		return "", err
	}
	return to.String(), nil
}
