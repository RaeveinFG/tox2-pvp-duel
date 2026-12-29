package main

import (
	"bytes"
	"os"
	"testing"
	"time"

	"tox2-recomp/tools/launcher/internal/pins"
	"tox2-recomp/tools/launcher/internal/ui"
)

// TestLiveQuestion goes with the real steps from the start of a first run up to
// the question, on the copies that lie on this PC, and then cancels. Set
// TOX2_LIVE_QUESTION=1 to run it, or to a file that gets the window's text.
func TestLiveQuestion(t *testing.T) {
	file := os.Getenv("TOX2_LIVE_QUESTION")
	if file == "" {
		t.Skip("set TOX2_LIVE_QUESTION=1 to look for copies on this PC")
	}
	// A first run: nothing remembered, and none of the player's own files used.
	t.Setenv("LOCALAPPDATA", t.TempDir())
	regions, err := pins.Regions()
	if err != nil {
		t.Fatal(err)
	}
	tools, err := pins.Tools()
	if err != nil {
		t.Fatal(err)
	}
	var out, errOut bytes.Buffer
	s := newSteps()
	s.interactive = func() bool { return true }
	start := time.Now()
	asked := false
	s.window = func(w ui.Window) (int, error) {
		asked = true
		t.Logf("asked after %v: %s %q\n%s", time.Since(start), w.Heading, w.Buttons, w.Text)
		if file != "1" {
			if err := os.WriteFile(file, []byte(w.Heading+"\n"+w.Text), 0o666); err != nil {
				t.Error(err)
			}
		}
		return ui.Closed, nil
	}
	f := &flow{ref: testRef, regions: regions, region: regions[0], tools: tools, s: s, out: &out, errOut: &errOut, p: ui.NewConsoleProgress(&out)}
	code := f.run(t.Context())
	t.Logf("exit %d\n%s%s", code, out.String(), errOut.String())
	if !asked || code != exitFailure {
		t.Errorf("asked: %v, exit code %d", asked, code)
	}
}
