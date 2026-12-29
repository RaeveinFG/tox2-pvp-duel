package pins

import (
	_ "embed"
	"fmt"
)

// Region is one release of the game the launcher builds. Everything a build
// leaves on the PC has the region's own name, so the games of two regions do
// not touch each other, also when both discs lie in one folder.
type Region struct {
	Target
	Name string // for the player: "Japanese"
	Key  string // for --region
	// Overlay is the folder in the repository with the files that this region
	// needs instead of the ones at the same place at the top, among them its
	// config/target.json. It is empty for the region the top is made for.
	Overlay string
	// Folder is the name of the game's folder next to the disc and of the folder
	// with the saves in %LOCALAPPDATA%.
	Folder   string
	Shortcut string // the name of the desktop shortcut, without .lnk
	// EnglishStep is true when the disc has Japanese text only, so that the
	// English text can come from a North American copy.
	EnglishStep bool
}

//go:embed target-usa.json
var targetUSAJSON []byte

// Regions returns the releases the launcher can build. The Japanese one is the
// first: it is what a launcher that knew no regions has built.
func Regions() ([]Region, error) {
	regions := []Region{
		{Name: "Japanese", Key: "japan", Folder: "tox2-pvp", Shortcut: "Tales of Xillia 2 PvP", EnglishStep: true},
		{Name: "North American", Key: "usa", Overlay: "usa", Folder: "tox2-pvp-usa", Shortcut: "Tales of Xillia 2 PvP (American)"},
	}
	for i, data := range [][]byte{targetJSON, targetUSAJSON} {
		t, err := ParseTarget(data)
		if err != nil {
			return nil, fmt.Errorf("%s release: %w", regions[i].Name, err)
		}
		regions[i].Target = t
	}
	return regions, nil
}
