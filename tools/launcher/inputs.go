package main

import (
	"cmp"
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"

	"tox2-recomp/tools/launcher/internal/english"
	"tox2-recomp/tools/launcher/internal/fetch"
	"tox2-recomp/tools/launcher/internal/firmware"
	"tox2-recomp/tools/launcher/internal/iso"
	"tox2-recomp/tools/launcher/internal/locate"
	"tox2-recomp/tools/launcher/internal/pins"
	"tox2-recomp/tools/launcher/internal/ui"
	"tox2-recomp/tools/launcher/internal/validate"
)

const (
	pupName = "PS3UPDAT.PUP"
	// baseFolder is the folder in %LOCALAPPDATA% that holds what is the same for all regions.
	baseFolder = "tox2-pvp"
	// searchTime bounds the search for copies of the game. A slow or sleeping
	// disk must not make the player wait longer than picking the copy would.
	searchTime = 8 * time.Second
)

// inputs are the player's files of one run, checked.
type inputs struct {
	disc   validate.Disc
	hddDir string // where the game keeps its saves
	pup    string // empty: it comes from Sony after the player has agreed
	usa    string // the North American copy the English text comes from; empty for the disc's own text
	dlcIn  string
	eng    *englishText
	dlc    *english.DLC
	// found is true when the launcher found the copy by itself.
	found bool

	closers []func()
}

func (in *inputs) Close() {
	for i := len(in.closers) - 1; i >= 0; i-- {
		in.closers[i]()
	}
	in.closers = nil
}

// canAsk reports whether the player can be asked with windows and dialogs.
func (f *flow) canAsk() bool { return f.s.interactive() && !f.o.noDialogs && !f.o.update }

// gather finds the player's files and checks them. The disc is the one given as
// an argument, else the one of the last run, else one that lies in a usual
// place, else the one the player picks. pick goes straight to the last. Nothing
// but the disc is ever asked for.
func (f *flow) gather(ctx context.Context, last lastInputs, pick bool) (_ *inputs, err error) {
	in := &inputs{}
	defer func() {
		if err != nil {
			in.Close()
		}
	}()

	game, usa := f.o.gameDir, f.o.usaDir
	if game == "" {
		game = last.GameDir
	}
	if usa == "" && !f.o.noEnglish {
		usa = last.USA
	}
	usaFound := false
	if pick {
		game = ""
	}
	if f.canAsk() && (game == "" || usa == "" && !f.o.noEnglish) {
		jp, na := f.search(ctx)
		if game == "" && !pick {
			// With both copies there it stays the Japanese one with the English text of the other, as it always was.
			game = cmp.Or(jp, na)
			in.found = game != ""
		}
		if usa == "" && !f.o.noEnglish && na != "" {
			usa, usaFound = na, true
		}
	}
	if game == "" {
		if !f.canAsk() {
			return nil, &ui.UsageError{Msg: "--game-dir is required when dialogs are not available"}
		}
		if game, err = f.pickGame(ctx); err != nil {
			return nil, err
		}
	}
	if game, err = discPath(game); err != nil {
		return nil, err
	}
	f.game = game
	if f.region, err = f.regionOf(game); err != nil {
		return nil, err
	}
	if in.hddDir, err = f.s.hddDir(f.region.Folder); err != nil {
		return nil, err
	}

	disc, closeDisc, err := f.openDisc(game)
	if err != nil {
		return nil, err
	}
	in.disc = disc
	in.closers = append(in.closers, closeDisc)

	if f.o.pup != "" {
		if in.pup, err = filepath.Abs(f.o.pup); err != nil {
			return nil, fmt.Errorf("resolve the path of %s: %w", pupName, err)
		}
	} else {
		in.pup, err = f.findPup(disc, last.Pup)
		if err != nil {
			return nil, err
		}
	}
	if problems := f.s.check(disc, in.pup, in.hddDir, f.region, f.p); len(problems) > 0 {
		return nil, &inputsRefusedError{problems}
	}
	if !f.region.EnglishStep {
		return in, f.gatherDLC(in, last.DLC)
	}
	return in, f.gatherEnglish(in, usa, usaFound, last.DLC)
}

// gatherDLC prepares the DLC for a game that is English anyway: the one the player gives, else the one of the last run,
// else the one the other game was built with. The last is the launcher's own idea, so it must not stop the run.
func (f *flow) gatherDLC(in *inputs, last string) error {
	dlc := cmp.Or(f.o.dlcDir, last)
	own := dlc == ""
	if own {
		for _, r := range f.regions {
			hddDir, err := f.s.hddDir(r.Folder)
			if err != nil {
				return err
			}
			if other, ok := loadLastInputs(hddDir); ok {
				dlc = cmp.Or(dlc, other.DLC)
			}
		}
	}
	if dlc == "" {
		return nil
	}
	dlc, err := filepath.Abs(dlc)
	if err != nil {
		return err
	}
	ready, err := f.prepareDLC(dlc)
	var refused *inputsRefusedError
	if own && errors.As(err, &refused) {
		f.warn("%s", refused.problems[0].Message)
		return nil
	}
	if err != nil {
		return err
	}
	in.dlc, in.dlcIn = ready, dlc
	return nil
}

// regionOf tells by the disc which game is built. A disc that cannot be read counts as the Japanese one, and the check
// that follows says what is wrong with it.
func (f *flow) regionOf(game string) (pins.Region, error) {
	c, err := locate.Identify(game)
	if err != nil {
		return f.regions[0], nil
	}
	for _, r := range f.regions {
		if r.TitleID == c.TitleID {
			return r, nil
		}
	}
	return pins.Region{}, &inputsRefusedError{[]validate.Problem{{Path: game, Message: f.wrongRegion(c.TitleID)}}}
}

// gatherEnglish prepares the English text and DLC. A North American copy that
// the player did not name must not stop the run when it cannot be used.
func (f *flow) gatherEnglish(in *inputs, usa string, usaFound bool, lastDLC string) error {
	dlc := f.o.dlcDir
	if dlc == "" {
		dlc = lastDLC
	}
	if usa == "" {
		if dlc != "" {
			f.warn("The English DLC needs the English text, which needs your North American copy; the DLC is not installed.")
		}
		return nil
	}
	usa, err := discPath(usa)
	if err != nil {
		return err
	}
	eng, closeEnglish, err := f.prepareEnglish(in.disc, usa)
	var refused *inputsRefusedError
	if usaFound && errors.As(err, &refused) {
		f.warn("The North American copy in %s cannot be used for the English text: %s The game text stays Japanese.",
			f.shown(usa), refused.problems[0].Message)
		return nil
	}
	if err != nil {
		return err
	}
	in.usa, in.eng = usa, eng
	in.closers = append(in.closers, closeEnglish)
	if dlc != "" {
		if dlc, err = filepath.Abs(dlc); err != nil {
			return err
		}
		if in.dlc, err = f.prepareDLC(dlc); err != nil {
			return err
		}
		in.dlcIn = dlc
	}
	return nil
}

// discPath makes path absolute, and turns PS3_GAME into the folder it is in.
func discPath(path string) (string, error) {
	path, err := filepath.Abs(path)
	if err != nil {
		return "", fmt.Errorf("resolve the path of the disc: %w", err)
	}
	if strings.EqualFold(filepath.Base(path), "PS3_GAME") {
		path = filepath.Dir(path)
	}
	return path, nil
}

// search looks for the Japanese and the North American copy in the usual
// places. Either result is empty when there is none.
func (f *flow) search(ctx context.Context) (jp, na string) {
	f.say("Looking for your copy of Tales of Xillia 2...")
	ctx, cancel := context.WithTimeout(ctx, searchTime)
	defer cancel()
	for _, c := range f.s.findCopies(ctx) {
		switch {
		case c.TitleID == f.regions[0].TitleID && jp == "":
			jp = c.Path
		case c.TitleID == naTitleID && na == "":
			na = c.Path
		}
	}
	return jp, na
}

// pickGame lets the player pick the disc until it is one the launcher can build.
func (f *flow) pickGame(ctx context.Context) (string, error) {
	isDisc := func(folder string) bool {
		_, err := locate.Identify(folder)
		return err == nil
	}
	for {
		picked, err := f.s.pickCopy("Pick your copy of Tales of Xillia 2: open its folder or choose its .iso", isDisc)
		if errors.Is(err, ui.ErrNoDialog) {
			return "", &ui.UsageError{Msg: fmt.Sprintf("--game-dir is required: %v", err)}
		}
		if err != nil {
			return "", err
		}
		c, err := locate.Identify(picked)
		var text string
		switch {
		case err == nil:
			if _, err := f.regionOf(c.Path); err == nil {
				return c.Path, nil
			}
			text = f.wrongRegion(c.TitleID)
		case errors.Is(err, locate.ErrNoGame):
			text = "There is no PS3 game here. Please pick the folder that has PS3_GAME in it, or the .iso file."
		case errors.Is(err, iso.ErrEncrypted):
			text = "This .iso is still encrypted, as it comes from a disc drive. The launcher needs a decrypted copy. " +
				"A game folder that runs in RPCS3 is one."
		default:
			text = fmt.Sprintf("This copy cannot be read: %v", err)
		}
		if again, err := f.show(ctx, ui.Window{
			Title: windowTitle, Heading: "Not quite the right copy", Text: text, Buttons: []string{"Pick again", "Cancel"},
		}); err != nil || again != 0 {
			return "", errors.Join(ui.ErrCancelled, err)
		}
	}
}

// keptPup is where the launcher keeps the system software it got from Sony, for
// the next update of the game. Sony only offers the newest version, so it may
// be gone from there by then. It is the same file for every region.
func (f *flow) keptPup() (string, error) {
	hddDir, err := f.s.hddDir(baseFolder)
	return filepath.Join(filepath.Dir(hddDir), pupName), err
}

// findPup returns the system software when the player already has it: from the
// last run, next to the game, next to the launcher or in the downloads.
func (f *flow) findPup(disc validate.Disc, last string) (string, error) {
	kept, err := f.keptPup()
	if err != nil {
		return "", err
	}
	places := []string{last, kept, filepath.Join(disc.Root, pupName)}
	if !disc.Image {
		places = append(places, filepath.Join(disc.Path, "PS3_UPDATE", pupName))
	}
	if own, err := os.Executable(); err == nil {
		places = append(places, filepath.Join(filepath.Dir(own), pupName))
	}
	if d := f.s.downloads(); d != "" {
		places = append(places, filepath.Join(d, pupName))
	}
	for _, p := range places {
		if p != "" && validate.IsPinned(p, pupName, f.region.Pup, quietProgress{}) {
			return p, nil
		}
	}
	return "", nil
}

// quietProgress hides a check that is only a look for the right file. The one
// that counts is shown afterwards.
type quietProgress struct{}

func (quietProgress) Step(string)        {}
func (quietProgress) Bytes(int64, int64) {}
func (quietProgress) Count(int, int)     {}
func (quietProgress) Warn(string)        {}
func (quietProgress) Done()              {}

// fetchPup gets the system software from Sony's update server. When Sony has
// moved on to another version, or cannot be reached, the player can still give
// the file.
func (f *flow) fetchPup(ctx context.Context) (string, error) {
	kept, err := f.keptPup()
	if err != nil {
		return "", err
	}
	f.p.Step(fmt.Sprintf("Downloading the PS3 system software %s from Sony", f.region.PupVersion))
	err = f.s.fetchPup(ctx, kept, f.region.Target, f.p)
	f.p.Done()
	if err == nil {
		return kept, nil
	}
	if ctx.Err() != nil {
		return "", ctx.Err()
	}
	why := fmt.Sprintf("The PS3 system software could not be downloaded from Sony (%v).", err)
	var newer *newerPupError
	if errors.As(err, &newer) {
		why = fmt.Sprintf("Sony now offers version %s of the PS3 system software, and the game needs %s.",
			newer.version, f.region.PupVersion)
	}
	if !f.canAsk() {
		return "", fmt.Errorf("%s Pass the file %s %s with --pup", why, pupName, f.region.PupVersion)
	}
	for {
		answer, err := f.show(ctx, ui.Window{
			Title: windowTitle, Heading: "One file is missing",
			Text:    why + fmt.Sprintf("\n\nIf you have %s of version %s, please pick it.", pupName, f.region.PupVersion),
			Buttons: []string{"Pick the file", "Cancel"},
		})
		if err != nil || answer != 0 {
			return "", errors.Join(ui.ErrCancelled, err)
		}
		picked, err := f.s.pickFile("Pick "+pupName+" "+f.region.PupVersion, [][2]string{{pupName, pupName}, {"All files", "*.*"}})
		if errors.Is(err, ui.ErrCancelled) {
			continue
		}
		if err != nil {
			return "", err
		}
		if validate.IsPinned(picked, pupName, f.region.Pup, f.p) {
			return picked, nil
		}
		why = "This is not the file the game needs."
	}
}

// newerPupError means that Sony's server offers another version than the game
// needs.
type newerPupError struct{ version string }

func (e *newerPupError) Error() string { return "Sony offers version " + e.version }

// downloadPup fetches the system software into dest and checks it against the
// pin.
func downloadPup(ctx context.Context, dest string, t pins.Target, p ui.Progress) error {
	r, err := firmware.Latest(ctx)
	if err != nil {
		return err
	}
	if !firmware.SameVersion(r.Version, t.PupVersion) {
		return &newerPupError{r.Version}
	}
	return fetch.Download(ctx, r.URL, dest, fetch.Pin{SHA256: t.Pup.SHA256, Size: t.Pup.Size}, p)
}

// sortDropped gives the files and folders that were dropped on the launcher, or
// passed without an option, their meaning.
//
// A North American copy alone is the game. Next to a Japanese one it gives the English text.
func (o *options) sortDropped(paths []string) error {
	usa := ""
	set := func(field *string, path, what string) error {
		if *field != "" {
			return fmt.Errorf("%s was given twice (%q)", what, path)
		}
		*field = path
		return nil
	}
	for _, path := range paths {
		info, err := os.Stat(path)
		if err != nil {
			return fmt.Errorf("unexpected argument %q", path)
		}
		c, idErr := locate.Identify(path)
		switch {
		case strings.EqualFold(filepath.Ext(path), ".pup"):
			err = set(&o.pup, path, pupName)
		case strings.EqualFold(filepath.Ext(path), ".zip"), info.IsDir() && errors.Is(idErr, locate.ErrNoGame) && isDir(filepath.Join(path, "USRDIR")):
			err = set(&o.dlcDir, path, "the DLC")
		case idErr == nil && c.TitleID == naTitleID:
			err = set(&usa, c.Path, "the North American copy")
		case idErr == nil || errors.Is(idErr, iso.ErrEncrypted):
			// Another region or an encrypted image is refused later, with the reason.
			if idErr != nil {
				c.Path = path
			}
			err = set(&o.gameDir, c.Path, "the copy of the game")
		default:
			err = fmt.Errorf("%q is not a copy of the game", path)
		}
		if err != nil {
			return err
		}
	}
	switch {
	case usa == "":
	case o.gameDir == "":
		o.gameDir = usa
	default:
		return set(&o.usaDir, usa, "the North American copy")
	}
	return nil
}

func isDir(path string) bool {
	info, err := os.Stat(path)
	return err == nil && info.IsDir()
}

// shown is path as it appears on the screen. The player's own folder holds the
// name of their Windows account, which people who stream do not want to show.
// Explorer understands the short form.
func (f *flow) shown(path string) string {
	home, err := os.UserHomeDir()
	if err != nil || home == "" {
		return path
	}
	if rest, ok := cutPrefixFold(path, home+string(filepath.Separator)); ok {
		return filepath.Join("%USERPROFILE%", rest)
	}
	return path
}

func cutPrefixFold(s, prefix string) (string, bool) {
	if len(s) < len(prefix) || !strings.EqualFold(s[:len(prefix)], prefix) {
		return s, false
	}
	return s[len(prefix):], true
}

// regionByKey returns the region of --region, or nil.
func regionByKey(key string) *pins.Region {
	return findRegion(func(r pins.Region) string { return r.Key }, key)
}

// regionOfFolder returns the key of the region whose game lies in a folder of that name. The Japanese one, and a
// folder the player has renamed, give an empty key, which every launcher understands.
func regionOfFolder(name string) string {
	r := findRegion(func(r pins.Region) string { return strings.ToLower(r.Folder) }, strings.ToLower(name))
	if r == nil || r.Folder == baseFolder {
		return ""
	}
	return r.Key
}

func findRegion(field func(pins.Region) string, value string) *pins.Region {
	regions, err := pins.Regions()
	if err != nil {
		return nil
	}
	for _, r := range regions {
		if field(r) == value {
			return &r
		}
	}
	return nil
}
