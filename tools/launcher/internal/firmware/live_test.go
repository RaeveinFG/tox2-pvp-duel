package firmware

import (
	"net/http"
	"os"
	"testing"

	"tox2-recomp/tools/launcher/internal/pins"
)

// TestLiveSony asks Sony's server and compares its file's size with the pin,
// without downloading the file. Set TOX2_LIVE_FIRMWARE=1 to run it.
func TestLiveSony(t *testing.T) {
	if os.Getenv("TOX2_LIVE_FIRMWARE") == "" {
		t.Skip("set TOX2_LIVE_FIRMWARE=1 to ask Sony's server")
	}
	target, err := pins.LoadTarget()
	if err != nil {
		t.Fatal(err)
	}
	r, err := Latest(t.Context())
	if err != nil {
		t.Fatal(err)
	}
	t.Logf("%+v", r)
	if !SameVersion(r.Version, target.PupVersion) {
		t.Fatalf("Sony offers %s, the launcher needs %s", r.Version, target.PupVersion)
	}
	resp, err := http.Head(r.URL)
	if err != nil {
		t.Fatal(err)
	}
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK || resp.ContentLength != target.Pup.Size {
		t.Errorf("HTTP %d, %d bytes, want %d", resp.StatusCode, resp.ContentLength, target.Pup.Size)
	}
}
