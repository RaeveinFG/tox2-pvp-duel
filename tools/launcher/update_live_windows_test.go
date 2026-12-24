package main

import (
	"context"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"tox2-recomp/tools/launcher/internal/ui"
)

// TestLiveNewestRelease asks the real releases page and fetches the newest launcher from it. Set
// TOX2_LAUNCHER_LIVE_RELEASES to the page, for example https://github.com/<owner>/<repository>/releases.
func TestLiveNewestRelease(t *testing.T) {
	page := os.Getenv("TOX2_LAUNCHER_LIVE_RELEASES")
	if page == "" {
		t.Skip("TOX2_LAUNCHER_LIVE_RELEASES is not set")
	}
	ctx, cancel := context.WithTimeout(context.Background(), time.Minute)
	defer cancel()
	begin := time.Now()
	v, err := latestVersion(ctx, page)
	if err != nil {
		t.Fatal(err)
	}
	t.Logf("the newest release is %s, found in %v", v, time.Since(begin).Round(time.Millisecond))
	file, err := downloadLauncher(ctx, page, v, t.TempDir(), ui.NewConsoleProgress(t.Output()))
	if err != nil {
		t.Fatal(err)
	}
	out, err := exec.CommandContext(ctx, file, "--version").Output()
	if err != nil || !strings.Contains(string(out), v) {
		t.Errorf("the downloaded launcher answers %q, %v", out, err)
	}
}

// The shortcut has to start the launcher with --play and show the game's icon.
func TestShortcutStartsTheLauncher(t *testing.T) {
	dir := t.TempDir()
	exe, launcher := filepath.Join(dir, "bin", "tox2_game.exe"), filepath.Join(dir, launcherName)
	if err := os.MkdirAll(filepath.Dir(exe), 0o777); err != nil {
		t.Fatal(err)
	}
	for _, f := range []string{exe, launcher} {
		if err := os.WriteFile(f, []byte("MZ"), 0o666); err != nil {
			t.Fatal(err)
		}
	}
	lnk := filepath.Join(dir, "test.lnk")
	if err := writeShortcut(lnk, launcher, exe); err != nil {
		t.Fatal(err)
	}
	const show = `$l = (New-Object -ComObject WScript.Shell).CreateShortcut($env:TEST_LNK); ` +
		`[Console]::OutputEncoding = [Text.Encoding]::UTF8; $l.TargetPath; $l.Arguments; $l.WindowStyle; $l.IconLocation`
	cmd := exec.Command("powershell", "-NoProfile", "-Command", show)
	cmd.Env = append(os.Environ(), "TEST_LNK="+lnk)
	out, err := cmd.Output()
	if err != nil {
		t.Fatal(err)
	}
	got := strings.Split(strings.TrimSpace(strings.ReplaceAll(string(out), "\r\n", "\n")), "\n")
	if len(got) != 4 {
		t.Fatalf("the shortcut holds %q", got)
	}
	icon, isFirst := strings.CutSuffix(got[3], ",0")
	if !sameFile(got[0], launcher) || got[1] != "--play" || got[2] != "7" || !isFirst || !sameFile(icon, exe) {
		t.Errorf("the shortcut holds %q, want %q with --play, minimized, and the icon of %q", got, launcher, exe)
	}
}

// sameFile compares the files and not their paths: Windows writes the long name into a shortcut, while the temporary
// folder can be given with a short one, such as RUNNER~1 on GitHub.
func sameFile(a, b string) bool {
	x, errA := os.Stat(a)
	y, errB := os.Stat(b)
	return errA == nil && errB == nil && os.SameFile(x, y)
}

// The launcher's copy is running while an update replaces it.
func TestReplaceFileWhileItRuns(t *testing.T) {
	dir := t.TempDir()
	kept := filepath.Join(dir, "kept.exe")
	if err := copyWhole(filepath.Join(os.Getenv("SystemRoot"), "System32", "ping.exe"), kept); err != nil {
		t.Fatal(err)
	}
	cmd := exec.Command(kept, "-n", "30", "127.0.0.1")
	if err := cmd.Start(); err != nil {
		t.Fatal(err)
	}
	defer func() { _ = cmd.Process.Kill(); _ = cmd.Wait() }()
	src := filepath.Join(dir, "new.exe")
	if err := os.WriteFile(src, []byte("new"), 0o666); err != nil {
		t.Fatal(err)
	}
	if err := replaceFile(src, kept); err != nil {
		t.Fatal(err)
	}
	if got, _ := os.ReadFile(kept); string(got) != "new" {
		t.Error("the running launcher was not replaced")
	}
}
