package locate

import (
	"os"
	"path/filepath"

	"golang.org/x/sys/windows"
)

// UsualPlaces are the folders where a copy of the game is likely to be: around
// the launcher, the player's own folders, and the top of every built-in drive.
func UsualPlaces() []Place {
	var places []Place
	if own, err := os.Executable(); err == nil {
		dir := filepath.Dir(own)
		places = append(places, Place{dir, 2}, Place{filepath.Dir(dir), 1})
	}
	for _, id := range []*windows.KNOWNFOLDERID{
		windows.FOLDERID_Downloads, windows.FOLDERID_Desktop, windows.FOLDERID_Documents,
	} {
		if dir, err := windows.KnownFolderPath(id, 0); err == nil {
			places = append(places, Place{dir, 2})
		}
	}
	if drives, err := windows.GetLogicalDrives(); err == nil {
		for i := range 26 {
			root := string(rune('A'+i)) + `:\`
			if drives&(1<<i) == 0 {
				continue
			}
			ptr, err := windows.UTF16PtrFromString(root)
			// Network drives can block for a long time, and a disc drive has to spin up.
			if err == nil && windows.GetDriveType(ptr) == windows.DRIVE_FIXED {
				places = append(places, Place{root, 3})
			}
		}
	}
	return places
}

// Downloads is the player's download folder, empty when it is not known.
func Downloads() string {
	dir, err := windows.KnownFolderPath(windows.FOLDERID_Downloads, 0)
	if err != nil {
		return ""
	}
	return dir
}
