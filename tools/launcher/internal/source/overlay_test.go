package source

import (
	"os"
	"path/filepath"
	"testing"
	"time"
)

func TestOverlay(t *testing.T) {
	src := filepath.Join(t.TempDir(), "src")
	write := func(rel, text string) string {
		t.Helper()
		path := filepath.Join(src, filepath.FromSlash(rel))
		if err := os.MkdirAll(filepath.Dir(path), 0o777); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, []byte(text), 0o666); err != nil {
			t.Fatal(err)
		}
		return path
	}
	is := func(path, want string) {
		t.Helper()
		if got, err := os.ReadFile(path); err != nil || string(got) != want {
			t.Errorf("%s holds %q (%v), want %q", path, got, err, want)
		}
	}
	code, same, own := write("runtime/a.cpp", "japan"), write("runtime/b.cpp", "both"), write("cmake/c.cmake", "japan only")
	write("usa/runtime/a.cpp", "usa")
	write("usa/runtime/b.cpp", "both")
	write("usa/tools/new/list.json", "usa only")

	if err := Overlay(src, ""); err != nil {
		t.Fatal(err)
	}
	is(code, "japan")

	long := time.Now().Add(-time.Hour)
	if err := os.Chtimes(same, long, long); err != nil {
		t.Fatal(err)
	}
	for range 2 { // a repeated run changes nothing more
		if err := Overlay(src, "usa"); err != nil {
			t.Fatal(err)
		}
		is(code, "usa")
		is(own, "japan only")
		is(filepath.Join(src, "tools", "new", "list.json"), "usa only")
		if info, err := os.Stat(same); err != nil || info.ModTime().After(long.Add(time.Minute)) {
			t.Error("a file that is the same was written again")
		}
		if err := os.Chtimes(code, long, long); err != nil {
			t.Fatal(err)
		}
	}
	if info, err := os.Stat(code); err != nil || info.ModTime().After(long.Add(time.Minute)) {
		t.Error("the second run wrote a file again")
	}

	// The same region goes on with this tree, the other one gets a clean one.
	if err := DropOtherOverlay(src, "usa"); err != nil {
		t.Fatal(err)
	}
	is(code, "usa")
	if err := DropOtherOverlay(src, ""); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(src); !os.IsNotExist(err) {
		t.Errorf("the tree of the other region is still there: %v", err)
	}
	// Nothing there, and a tree without an overlay for a run without one.
	if err := DropOtherOverlay(src, "usa"); err != nil {
		t.Error(err)
	}
	code = write("runtime/a.cpp", "japan")
	if err := DropOtherOverlay(src, ""); err != nil {
		t.Error(err)
	}
	is(code, "japan")
	if err := Overlay(src, "usa"); err == nil {
		t.Error("a source without the region's folder was accepted")
	}
}
