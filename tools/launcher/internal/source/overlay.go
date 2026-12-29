package source

import (
	"bytes"
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"strings"
)

// overlayMarker is a file in the checkout that names the overlay it has got.
const overlayMarker = ".tox2-overlay"

// DropOtherOverlay deletes the checkout in dest when it was made for another
// overlay than folder (empty: none), so that Checkout makes a clean one. Git
// would not notice the difference: the commit is the same.
func DropOtherOverlay(dest, folder string) error {
	if _, err := os.Stat(dest); errors.Is(err, fs.ErrNotExist) {
		return nil
	}
	marker, err := os.ReadFile(filepath.Join(dest, overlayMarker))
	if err != nil && !errors.Is(err, fs.ErrNotExist) {
		return fmt.Errorf("inspect the previous checkout: %w", err)
	}
	if strings.TrimSpace(string(marker)) == folder {
		return nil
	}
	if err := os.RemoveAll(dest); err != nil {
		return fmt.Errorf("delete the previous checkout: %w", err)
	}
	return nil
}

// Overlay lays the files in dest/folder over the sources in dest: the parts
// that another release of the game needs instead of the ones at the same place.
// A file that is the same already is left alone, so a repeated run does not
// compile everything again. An empty folder changes nothing.
func Overlay(dest, folder string) error {
	if folder == "" {
		return nil
	}
	from := filepath.Join(dest, folder)
	if info, err := os.Stat(from); err != nil || !info.IsDir() {
		return fmt.Errorf("the source has no folder %s with the parts for this release of the game", folder)
	}
	// First the marker: a run that stops in the middle leaves a mixed tree.
	if err := os.WriteFile(filepath.Join(dest, overlayMarker), []byte(folder+"\n"), 0o666); err != nil {
		return fmt.Errorf("mark the checkout: %w", err)
	}
	return filepath.WalkDir(from, func(path string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		rel, err := filepath.Rel(from, path)
		if err != nil {
			return err
		}
		to := filepath.Join(dest, rel)
		if d.IsDir() {
			return os.MkdirAll(to, 0o777)
		}
		if !d.Type().IsRegular() {
			return fmt.Errorf("%s is not a file", path)
		}
		data, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		if old, err := os.ReadFile(to); err == nil && bytes.Equal(old, data) {
			return nil
		}
		return os.WriteFile(to, data, 0o666)
	})
}
