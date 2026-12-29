package pins

import (
	"errors"
	"io/fs"
	"os"
	"path/filepath"
	"testing"
)

func TestRegionsShareNothingOnThePC(t *testing.T) {
	regions, err := Regions()
	if err != nil {
		t.Fatal(err)
	}
	seen := map[string]string{}
	for _, r := range regions {
		for what, value := range map[string]string{
			"title ID": r.TitleID, "key": r.Key, "overlay": r.Overlay, "folder": r.Folder, "shortcut": r.Shortcut,
			"program": r.EbootBin.SHA256,
		} {
			if other, ok := seen[what+value]; ok {
				t.Errorf("%s and %s have the same %s: %q", r.Name, other, what, value)
			}
			seen[what+value] = r.Name
		}
		// The firmware parts are the same, so one file serves both.
		if r.Pup != regions[0].Pup || r.PupVersion != regions[0].PupVersion {
			t.Errorf("%s needs another system software", r.Name)
		}
	}
	if japan, err := LoadTarget(); err != nil || regions[0].Target != japan || regions[0].Folder != "tox2-pvp" {
		t.Errorf("the first region is not the one of the older launchers: %+v, %v", regions[0], err)
	}
}

// The pins of a region with files of its own have to be the ones in the repository.
func TestRegionTargetsMatchRepo(t *testing.T) {
	regions, err := Regions()
	if err != nil {
		t.Fatal(err)
	}
	for _, r := range regions {
		data, err := os.ReadFile(filepath.Join("..", "..", "..", "..", r.Overlay, "config", "target.json"))
		if errors.Is(err, fs.ErrNotExist) && r.Overlay != "" {
			t.Skipf("the sources of the %s release are not in this repository yet", r.Name)
		}
		if err != nil {
			t.Fatal(err)
		}
		if got, err := ParseTarget(data); err != nil || got != r.Target {
			t.Errorf("%s: the repository has %+v (%v), the launcher %+v", r.Name, got, err, r.Target)
		}
	}
}
