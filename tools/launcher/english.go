package main

import (
	"archive/zip"
	"context"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"os"
	"path/filepath"
	"strings"

	"tox2-recomp/tools/launcher/internal/english"
	"tox2-recomp/tools/launcher/internal/validate"
)

// naTitleID is the North American disc, the source of the English text.
const naTitleID = "BLUS31397"

// englishText is the English text built for this run, written after the game
// is placed. It is nil when the player gave no North American copy.
type englishText struct {
	jp, na *english.Disc
	patch  *english.Patch
}

func (e *englishText) Close() {
	if e != nil {
		e.jp.Close()
		e.na.Close()
	}
}

// prepareEnglish checks both discs' archives and builds the English text, so
// a wrong copy is refused before anything is downloaded.
func (f *flow) prepareEnglish(jpDisc validate.Disc, usa string) (*englishText, func(), error) {
	naDisc, closeNA, err := f.openDiscOf(usa, naTitleID, func(got string) string {
		return fmt.Sprintf("The disc image is %s. The English text needs the North American disc (%s).", got, naTitleID)
	})
	if err != nil {
		return nil, nil, err
	}
	refuse := func(path, format string, args ...any) error {
		closeNA()
		return &inputsRefusedError{[]validate.Problem{{Path: path, Message: fmt.Sprintf(format, args...)}}}
	}
	if !naDisc.Image {
		if msg := folderTitleProblem(naDisc); msg != "" {
			return nil, nil, refuse(usa, "%s", msg)
		}
	}
	opener := func(d validate.Disc) english.Opener {
		return func(rel string) (english.ReadAtCloser, int64, error) { return d.OpenAt(rel) }
	}
	jp, err := english.OpenJapanese(opener(jpDisc))
	if err != nil {
		return nil, nil, refuse(jpDisc.Path, "The Japanese disc's text archive cannot be used: %v.", err)
	}
	na, err := english.OpenNorthAmerican(opener(naDisc))
	if err != nil {
		jp.Close()
		return nil, nil, refuse(usa, "The North American disc's text archive cannot be used: %v. "+
			"The English text needs an unmodified decrypted copy of %s.", err, naTitleID)
	}
	f.p.Step("Building the English text")
	patch, err := english.Build(jp, na, func(done, total int) { f.p.Count(done, total) })
	if err != nil {
		jp.Close()
		na.Close()
		closeNA()
		return nil, nil, fmt.Errorf("build the English text: %w", err)
	}
	f.p.Done()
	st := patch.Stats
	f.say("English text: %d text tables, %.1f %% of the text in English (the rest has no English counterpart)",
		st.Tables, 100*float64(st.FromTwin+st.FromGlobal)/float64(st.FromTwin+st.FromGlobal+st.KeptJP))
	e := &englishText{jp: jp, na: na, patch: patch}
	return e, func() { e.Close(); closeNA() }, nil
}

// folderTitleProblem checks the title ID of a disc folder.
func folderTitleProblem(d validate.Disc) string {
	r, size, err := d.Open("PS3_GAME/PARAM.SFO")
	if errors.Is(err, fs.ErrNotExist) {
		return "The folder has no PS3_GAME/PARAM.SFO. Select the folder that contains PS3_GAME."
	}
	if err != nil {
		return fmt.Sprintf("PS3_GAME/PARAM.SFO cannot be read: %v", err)
	}
	defer r.Close()
	if size > maxImageSFOSize {
		return "PS3_GAME/PARAM.SFO is too large to be a PARAM.SFO."
	}
	data := make([]byte, size)
	if _, err := io.ReadFull(r, data); err != nil {
		return fmt.Sprintf("PS3_GAME/PARAM.SFO cannot be read: %v", err)
	}
	got, err := validate.TitleID(data)
	if err != nil {
		return fmt.Sprintf("PS3_GAME/PARAM.SFO is not valid (%v).", err)
	}
	if got != naTitleID {
		return fmt.Sprintf("The folder is %s. The English text needs the North American disc (%s).", got, naTitleID)
	}
	return ""
}

// installEnglish writes the game's install folder with the English text into
// the save location, unless it is there already.
func (f *flow) installEnglish(_ context.Context, hddDir string, e *englishText) error {
	if english.Installed(hddDir) {
		f.say("English text: already installed in %s", f.shown(english.InstallDir(hddDir)))
		return nil
	}
	f.p.Step("Writing the game's install data with the English text")
	if err := english.Install(hddDir, e.jp, e.patch, f.p.Bytes); err != nil {
		return fmt.Errorf("write the English install data into %s: %w", english.InstallDir(hddDir), err)
	}
	f.p.Done()
	return nil
}

// existing returns a remembered path when it still exists.
func existing(path string) string {
	if path == "" {
		return ""
	}
	if _, err := os.Stat(path); err != nil {
		return ""
	}
	return path
}

// prepareDLC checks the player's DLC (a folder or a zip) and builds its
// English text, before anything is downloaded.
func (f *flow) prepareDLC(in string) (*english.DLC, error) {
	refuse := func(err error) error {
		return &inputsRefusedError{[]validate.Problem{{Path: in, Message: fmt.Sprintf(
			"The DLC cannot be used: %v. The launcher needs the DLC already decrypted; it does not decrypt anything.", err)}}}
	}
	var fsys fs.FS
	if strings.EqualFold(filepath.Ext(in), ".zip") {
		zr, err := zip.OpenReader(in)
		if err != nil {
			return nil, refuse(err)
		}
		defer zr.Close()
		fsys = zr
	} else {
		fsys = os.DirFS(in)
	}
	dlc, err := english.OpenDLC(fsys, f.region.TitleID)
	if err != nil {
		return nil, refuse(err)
	}
	f.say("DLC in English: %d packs found (%s), %d translated here",
		len(dlc.Packs), strings.Join(dlc.Packs, ", "), dlc.Translated)
	if len(dlc.Ignored) > 0 {
		f.warn("These USRDIR folders are not DLC of this game and are not installed: %s.", strings.Join(dlc.Ignored, ", "))
	}
	return dlc, nil
}

// installDLC writes the English DLC into the save location.
func (f *flow) installDLC(hddDir string, dlc *english.DLC) error {
	if err := english.InstallDLC(hddDir, dlc); err != nil {
		return fmt.Errorf("write the English DLC into %s: %w", dlc.Dir(hddDir), err)
	}
	f.say("English DLC: written to %s", f.shown(dlc.Dir(hddDir)))
	return nil
}
