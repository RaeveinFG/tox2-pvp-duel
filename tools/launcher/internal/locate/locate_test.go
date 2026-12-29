package locate

import (
	"context"
	"encoding/binary"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"testing"
)

func write(t *testing.T, path string, data []byte) {
	t.Helper()
	if err := errors.Join(os.MkdirAll(filepath.Dir(path), 0o777), os.WriteFile(path, data, 0o666)); err != nil {
		t.Fatal(err)
	}
}

// disc makes a disc folder with a PARAM.SFO that holds only the title ID.
func disc(t *testing.T, dir, id string) string {
	t.Helper()
	le := binary.LittleEndian
	b := []byte("\x00PSF")
	for _, v := range []uint32{0x101, 36, 48, 1} {
		b = le.AppendUint32(b, v)
	}
	b = le.AppendUint16(b, 0)
	b = le.AppendUint16(b, 0x0204)
	for _, v := range []uint32{uint32(len(id) + 1), 16, 0} {
		b = le.AppendUint32(b, v)
	}
	b = append(b, "TITLE_ID\x00\x00\x00\x00"...)
	b = append(b, append([]byte(id), make([]byte, 16-len(id))...)...)
	write(t, filepath.Join(dir, "PS3_GAME", "PARAM.SFO"), b)
	return dir
}

func TestIdentify(t *testing.T) {
	tmp := t.TempDir()
	jp := disc(t, filepath.Join(tmp, "ゲーム", "disc"), "BLJS10188")
	inside := filepath.Join(jp, "PS3_GAME", "USRDIR", "EBOOT.BIN")
	write(t, inside, []byte("x"))
	for _, p := range []string{jp, filepath.Join(jp, "PS3_GAME"), filepath.Dir(inside), inside} {
		if got, err := Identify(p); err != nil || got != (Copy{jp, "BLJS10188"}) {
			t.Errorf("%s: got %+v, %v", p, got, err)
		}
	}
	notISO := filepath.Join(tmp, "film.iso")
	write(t, notISO, make([]byte, 100<<10))
	for _, p := range []string{tmp, filepath.Dir(jp), notISO} {
		if got, err := Identify(p); !errors.Is(err, ErrNoGame) {
			t.Errorf("%s: got %+v, %v", p, got, err)
		}
	}
	if _, err := Identify(filepath.Join(tmp, "gone")); !errors.Is(err, os.ErrNotExist) {
		t.Errorf("a missing path: %v", err)
	}
}

func paths(copies []Copy) (p []string) {
	for _, c := range copies {
		p = append(p, c.Path)
	}
	return p
}

func TestFind(t *testing.T) {
	tmp := t.TempDir()
	deep := disc(t, filepath.Join(tmp, "a", "b", "c"), "BLJS10188")
	near := disc(t, filepath.Join(tmp, "z"), "BLUS31397")
	disc(t, filepath.Join(tmp, "a", "b", "c", "d", "tooDeep"), "BLJS10188")
	disc(t, filepath.Join(tmp, "Windows", "x"), "BLJS10188")
	disc(t, filepath.Join(near, "inside"), "BLJS10188") // the disc's own files are not searched

	// A near copy comes first, whatever its name.
	if got := paths(Find(t.Context(), []Place{{tmp, 3}})); !slices.Equal(got, []string{near, deep}) {
		t.Errorf("got %q", got)
	}
	if got := paths(Find(t.Context(), []Place{{tmp, 2}})); !slices.Equal(got, []string{near}) {
		t.Errorf("two levels: got %q", got)
	}
	// A folder that is reached twice gives one answer, and the deeper way counts.
	twice := []Place{{filepath.Join(tmp, "a"), 0}, {"", 3}, {filepath.Join(tmp, "gone"), 3}, {filepath.Join(tmp, "a"), 2}, {tmp, 3}}
	if got := paths(Find(t.Context(), twice)); !slices.Equal(got, []string{near, deep}) {
		t.Errorf("two ways: got %q", got)
	}
	stopped, cancel := context.WithCancel(t.Context())
	cancel()
	if got := Find(stopped, []Place{{tmp, 3}}); len(got) != 0 {
		t.Errorf("after the time was up: got %q", got)
	}
}

func TestFindReadsTheListOfRPCS3(t *testing.T) {
	tmp, far := t.TempDir(), t.TempDir()
	game := disc(t, filepath.Join(far, "1", "2", "3", "4", "disc"), "BLJS10188")
	emulator := filepath.Join(tmp, "rpcs3")
	write(t, filepath.Join(emulator, "rpcs3.exe"), nil)
	list := "BLES00000: " + filepath.ToSlash(filepath.Join(far, "gone")) + "/\n" +
		"BLJS10188: \"" + filepath.ToSlash(game) + "/\"\nno colon\nNPUB00000: relative/path\n"
	for _, name := range []string{"games.yml", filepath.Join("config", "games.yml")} {
		file := filepath.Join(emulator, name)
		write(t, file, []byte(list))
		if got := paths(Find(t.Context(), []Place{{tmp, 1}})); !slices.Equal(got, []string{game}) {
			t.Errorf("%s: got %q, want %q", name, got, game)
		}
		os.Remove(file)
	}
}
