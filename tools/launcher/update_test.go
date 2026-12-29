package main

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"
)

// playHarness is an updater whose network, windows and processes are fakes that record their calls.
type playHarness struct {
	region string
	u      *updater
	bin    string
	calls  []string
	texts  []string

	newest      string
	latestErr   error
	downloadErr error
	yes         bool
	clock       time.Time
}

func newPlayHarness(t *testing.T) *playHarness {
	t.Helper()
	tmp := t.TempDir()
	h := &playHarness{bin: filepath.Join(tmp, "bin"), newest: "1.5.2", clock: time.Date(2027, 1, 10, 20, 0, 0, 0, time.UTC)}
	if err := os.MkdirAll(h.bin, 0o777); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(h.bin, "tox2_game.exe"), []byte("MZ"), 0o666); err != nil {
		t.Fatal(err)
	}
	rec := func(call string) { h.calls = append(h.calls, call) }
	h.u = &updater{
		version: "1.5.1", releasesURL: "https://example.invalid/releases", dir: filepath.Join(tmp, "launcher"),
		latest: func(ctx context.Context) (string, error) {
			rec("latest")
			if _, ok := ctx.Deadline(); !ok {
				t.Error("the check can hold up the game for ever")
			}
			return h.newest, h.latestErr
		},
		download: func(_ context.Context, v string) (string, error) {
			rec("download " + v)
			return "new.exe", h.downloadErr
		},
		ask:  func(_, text string) bool { rec("ask"); h.texts = append(h.texts, text); return h.yes },
		tell: func(_, text string) { rec("tell"); h.texts = append(h.texts, text) },
		startGame: func(exe string) error {
			rec("game")
			if exe != filepath.Join(h.bin, "tox2_game.exe") {
				t.Errorf("started %s", exe)
			}
			return nil
		},
		handOver: func(launcher, region string) error {
			rec(strings.TrimSpace("hand over " + launcher + " " + region))
			return nil
		},
		now: func() time.Time { return h.clock },
	}
	return h
}

func (h *playHarness) play(t *testing.T, want ...string) {
	t.Helper()
	h.calls = nil
	if code := h.u.play(context.Background(), h.bin, h.region); code != exitOK {
		t.Errorf("exit code %d, want 0", code)
	}
	if !slices.Equal(h.calls, want) {
		t.Errorf("calls %q, want %q", h.calls, want)
	}
}

func TestPlayWithoutANewerVersion(t *testing.T) {
	for _, newest := range []string{"1.5.1", "1.5.0", "1.4.9", "0.9.0", "1.5.1-test", "nonsense"} {
		h := newPlayHarness(t)
		h.newest = newest
		h.play(t, "latest", "game")
	}
}

func TestPlayOffline(t *testing.T) {
	h := newPlayHarness(t)
	h.latestErr = errors.New("no network")
	h.play(t, "latest", "game")
}

func TestDevelopmentBuildDoesNotLook(t *testing.T) {
	h := newPlayHarness(t)
	h.u.version = "dev-1234567"
	h.play(t, "game")
}

func TestYesHandsOver(t *testing.T) {
	h := newPlayHarness(t)
	h.yes = true
	h.play(t, "latest", "ask", "download 1.5.2", "hand over new.exe")
	if !strings.Contains(h.texts[0], "1.5.2") || !strings.Contains(h.texts[0], "1.5.1") {
		t.Errorf("the question does not name both versions: %s", h.texts[0])
	}
}

func TestNoCountsForADay(t *testing.T) {
	h := newPlayHarness(t)
	h.play(t, "latest", "ask", "game")
	h.clock = h.clock.Add(23 * time.Hour)
	h.play(t, "latest", "game")
	h.clock = h.clock.Add(2 * time.Hour)
	h.play(t, "latest", "ask", "game")
	// A "no" is about one version only.
	h.newest = "1.6.0"
	h.play(t, "latest", "ask", "game")
}

func TestClockSetBackAsksAgain(t *testing.T) {
	h := newPlayHarness(t)
	h.play(t, "latest", "ask", "game")
	h.clock = h.clock.Add(-48 * time.Hour)
	h.play(t, "latest", "ask", "game")
}

func TestFailedUpdateStillStartsTheGame(t *testing.T) {
	h := newPlayHarness(t)
	h.yes, h.downloadErr = true, errors.New("HTTP 503")
	h.play(t, "latest", "ask", "download 1.5.2", "tell", "game")
	if !strings.Contains(h.texts[1], "HTTP 503") {
		t.Errorf("the message does not say what went wrong: %s", h.texts[1])
	}
}

func TestPlayWithoutTheGame(t *testing.T) {
	h := newPlayHarness(t)
	if code := h.u.play(context.Background(), filepath.Join(h.bin, "gone"), ""); code != exitFailure {
		t.Errorf("exit code %d, want 1", code)
	}
	if !slices.Equal(h.calls, []string{"tell"}) {
		t.Errorf("calls %q", h.calls)
	}
}

func TestOldDownloadsAreRemoved(t *testing.T) {
	h := newPlayHarness(t)
	h.newest = "1.5.1"
	if err := os.MkdirAll(h.u.dir, 0o777); err != nil {
		t.Fatal(err)
	}
	old, other := filepath.Join(h.u.dir, "tox2-pvp-launcher-1.5.1.exe"), filepath.Join(h.u.dir, "notes.txt")
	for _, f := range []string{old, other} {
		if err := os.WriteFile(f, nil, 0o666); err != nil {
			t.Fatal(err)
		}
	}
	h.play(t, "latest", "game")
	if _, err := os.Stat(old); err == nil {
		t.Error("the launcher of an earlier update is still there")
	}
	if _, err := os.Stat(other); err != nil {
		t.Error("a file that is not the launcher's was deleted")
	}
}

func TestSumOf(t *testing.T) {
	sums := strings.Repeat("a", 64) + "  other.txt\n" + strings.Repeat("b", 64) + " *" + launcherName + "\n"
	if got := sumOf(sums, launcherName); got != strings.Repeat("b", 64) {
		t.Errorf("got %q", got)
	}
	if got := sumOf(strings.Repeat("c", 64)+"  not-"+launcherName, launcherName); got != "" {
		t.Errorf("the checksum of another file was used: %q", got)
	}
}

func TestReplaceFile(t *testing.T) {
	dir := t.TempDir()
	src, dst := filepath.Join(dir, "new.exe"), filepath.Join(dir, "kept.exe")
	if err := os.WriteFile(src, []byte("new"), 0o666); err != nil {
		t.Fatal(err)
	}
	for _, before := range []string{"", "old"} {
		if before != "" {
			if err := os.WriteFile(dst, []byte(before), 0o666); err != nil {
				t.Fatal(err)
			}
		}
		if err := replaceFile(src, dst); err != nil {
			t.Fatal(err)
		}
		if got, _ := os.ReadFile(dst); string(got) != "new" {
			t.Errorf("after %q: %q", before, got)
		}
	}
	// The launcher next to the game was started by hand: it is already the kept one.
	if err := replaceFile(dst, dst); err != nil {
		t.Error(err)
	}
	left, _ := filepath.Glob(filepath.Join(dir, "*"))
	if len(left) != 2 {
		t.Errorf("files left over: %q", left)
	}
}

// An update asks nothing: the files and the licences are the ones of the last run.
func TestUpdateAsksNothing(t *testing.T) {
	h := newHarness(t)
	h.noVS = true
	if code := h.run(); code != exitOK {
		t.Fatalf("first run: exit %d", code)
	}
	started := ""
	h.again()
	h.f.o = options{update: true, noDialogs: true}
	h.asks = true
	h.f.s.startGame = func(exe string) error { started = exe; return nil }
	if code := h.run(); code != exitPlaying {
		t.Fatalf("update: exit %d", code)
	}
	if h.index("confirm") >= 0 {
		t.Errorf("the update asked: %v", h.calls)
	}
	if started == "" {
		t.Error("the game was not started after the update")
	}
	// Other licences than last time have to be accepted first.
	h.again()
	h.f.s.xwinLicenseURL = "https://example.invalid/new-licence"
	if code := h.run(); code != exitPlaying || h.index("confirm") < 0 {
		t.Errorf("exit %d, the new licence was not asked about: %v", code, h.calls)
	}
}

// The shortcut of the North American game must not update the Japanese one.
func TestUpdateKeepsTheRegion(t *testing.T) {
	h := newPlayHarness(t)
	h.newest, h.yes, h.region = "1.5.2", true, "usa"
	h.play(t, "latest", "ask", "download 1.5.2", "hand over new.exe usa")
}
