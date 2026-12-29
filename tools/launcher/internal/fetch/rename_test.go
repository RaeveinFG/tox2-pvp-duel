package fetch

import (
	"errors"
	"io/fs"
	"os"
	"path/filepath"
	"runtime"
	"testing"
	"time"
)

// heldDir returns a directory with one file in it, and that file opened.
func heldDir(t *testing.T) (string, *os.File) {
	t.Helper()
	dir := filepath.Join(t.TempDir(), "staging")
	if err := os.Mkdir(dir, 0o755); err != nil {
		t.Fatal(err)
	}
	f, err := os.Create(filepath.Join(dir, "tool.exe"))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { f.Close() })
	return dir, f
}

func setRenameWait(t *testing.T, wait time.Duration) {
	t.Helper()
	old := renameWait
	renameWait = wait
	t.Cleanup(func() { renameWait = old })
}

func TestRenameWaitsForAnOpenFile(t *testing.T) {
	dir, f := heldDir(t)
	if runtime.GOOS == "windows" {
		if err := os.Rename(dir, dir+"-x"); !heldOpen(err) {
			t.Fatalf("a plain rename with an open file: %v, want a refusal that heldOpen knows", err)
		}
	}
	time.AfterFunc(300*time.Millisecond, func() { f.Close() })
	if err := Rename(dir, dir+"-done"); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(dir+"-done", "tool.exe")); err != nil {
		t.Fatal(err)
	}
}

func TestRenameGivesUp(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("only Windows refuses to rename a directory with an open file")
	}
	setRenameWait(t, 250*time.Millisecond)
	dir, _ := heldDir(t)
	start := time.Now()
	if err := Rename(dir, dir+"-done"); !errors.Is(err, fs.ErrPermission) {
		t.Fatalf("got %v, want a refusal", err)
	}
	if took := time.Since(start); took < 250*time.Millisecond || took > 5*time.Second {
		t.Errorf("gave up after %v", took)
	}
}

func TestRenameReportsAMissingFileAtOnce(t *testing.T) {
	start := time.Now()
	err := Rename(filepath.Join(t.TempDir(), "none"), filepath.Join(t.TempDir(), "other"))
	if !errors.Is(err, fs.ErrNotExist) {
		t.Fatalf("got %v, want not found", err)
	}
	if took := time.Since(start); took > time.Second {
		t.Errorf("took %v", took)
	}
}
