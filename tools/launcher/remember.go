package main

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// lastInputs are the disc folder and the PUP of the last run whose inputs passed the checks. A later
// launcher release offers them again, so an update does not open the dialogs.
type lastInputs struct {
	GameDir string `json:"game_dir"`
	Pup     string `json:"pup"`
	// USA is the North American copy the English text came from; empty for
	// the Japanese text.
	USA string `json:"usa_dir,omitempty"`
	// DLC is the decrypted DLC folder or zip the English DLC came from.
	DLC string `json:"dlc_dir,omitempty"`
	// Licences names the licences the player accepted, so that an update does not ask for the same ones again.
	Licences string `json:"licences,omitempty"`

	when time.Time // of the run
}

// lastInputsPath keeps the file next to the region's saves (%LOCALAPPDATA%\tox2-pvp), which outlives the
// work directory and the game folder's build.
func lastInputsPath(hddDir string) string {
	return filepath.Join(filepath.Dir(hddDir), "launcher-inputs.json")
}

// loadLastInputs returns the remembered inputs when the file can be read and the disc is still there. Anything else
// counts as nothing remembered, as on a first run. The other files are dropped one by one when they are gone.
func loadLastInputs(hddDir string) (lastInputs, bool) {
	data, err := os.ReadFile(lastInputsPath(hddDir))
	if err != nil {
		return lastInputs{}, false
	}
	var in lastInputs
	if err := json.Unmarshal(data, &in); err != nil || in.GameDir == "" {
		return lastInputs{}, false
	}
	// The disc is a folder or a disc image (.iso).
	if info, err := os.Stat(in.GameDir); err != nil ||
		!(info.IsDir() || info.Mode().IsRegular() && strings.EqualFold(filepath.Ext(in.GameDir), ".iso")) {
		return lastInputs{}, false
	}
	in.Pup, in.USA, in.DLC = existing(in.Pup), existing(in.USA), existing(in.DLC)
	if info, err := os.Stat(lastInputsPath(hddDir)); err == nil {
		in.when = info.ModTime()
	}
	return in, true
}

// saveLastInputs writes the inputs through a temporary file, so an interrupted write leaves the old file.
func saveLastInputs(hddDir string, in lastInputs) error {
	path := lastInputsPath(hddDir)
	if err := os.MkdirAll(filepath.Dir(path), 0o777); err != nil {
		return err
	}
	data, err := json.MarshalIndent(in, "", "  ")
	if err != nil {
		return err
	}
	tmp := path + ".tmp"
	if err := os.WriteFile(tmp, append(data, '\n'), 0o666); err != nil {
		return err
	}
	if err := os.Rename(tmp, path); err != nil {
		os.Remove(tmp)
		return fmt.Errorf("replace %s: %w", path, err)
	}
	return nil
}
