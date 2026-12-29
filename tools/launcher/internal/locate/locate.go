// Package locate finds the player's copies of the game, so that they do not
// have to be picked by hand.
package locate

import (
	"context"
	"errors"
	"io/fs"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"

	"tox2-recomp/tools/launcher/internal/iso"
	"tox2-recomp/tools/launcher/internal/validate"
)

const (
	discFolder = "PS3_GAME"
	sfoRel     = discFolder + "/PARAM.SFO"
	maxSFOSize = 1 << 20
	// minImageSize keeps small images, such as driver discs, from being opened.
	// The game's disc has more than ten times as much.
	minImageSize = 1 << 30
)

// ErrNoGame means that a path holds no PS3 disc. An image that is still
// encrypted gives iso.ErrEncrypted instead.
var ErrNoGame = errors.New("no PS3 game here")

// Copy is a game disc on the player's PC.
type Copy struct {
	Path    string // the folder that contains PS3_GAME, or the .iso file
	TitleID string
}

// Identify names the disc at path. path may be the disc folder, an .iso, or
// anything inside a disc folder, such as PS3_GAME or a file in it.
func Identify(path string) (Copy, error) {
	info, err := os.Stat(path)
	if err != nil {
		return Copy{}, err
	}
	if !info.IsDir() {
		if strings.EqualFold(filepath.Ext(path), ".iso") {
			return identifyImage(path)
		}
		path = filepath.Dir(path)
	}
	// Nothing on a PS3 disc lies deeper than this below the disc folder.
	for range 8 {
		if c, err := identifyFolder(path); !errors.Is(err, ErrNoGame) {
			return c, err
		}
		up := filepath.Dir(path)
		if up == path {
			break
		}
		path = up
	}
	return Copy{}, ErrNoGame
}

func identifyFolder(dir string) (Copy, error) {
	file := filepath.Join(dir, filepath.FromSlash(sfoRel))
	info, err := os.Stat(file)
	if errors.Is(err, fs.ErrNotExist) || err == nil && !info.Mode().IsRegular() {
		return Copy{}, ErrNoGame
	}
	if err != nil {
		return Copy{}, err
	}
	if info.Size() > maxSFOSize {
		return Copy{}, ErrNoGame
	}
	data, err := os.ReadFile(file)
	if err != nil {
		return Copy{}, err
	}
	id, err := validate.TitleID(data)
	if err != nil {
		return Copy{}, err
	}
	return Copy{dir, id}, nil
}

func identifyImage(path string) (Copy, error) {
	img, file, err := iso.OpenFile(path)
	if errors.Is(err, iso.ErrNotISO) {
		return Copy{}, ErrNoGame
	}
	if err != nil {
		return Copy{}, err
	}
	defer file.Close()
	if err := iso.CheckPS3(img); errors.Is(err, iso.ErrNotPS3Disc) {
		return Copy{}, ErrNoGame
	} else if err != nil {
		return Copy{}, err
	}
	sfo, _ := img.Find(sfoRel)
	if sfo.Size > maxSFOSize {
		return Copy{}, ErrNoGame
	}
	data, err := img.ReadHead(sfo, int(sfo.Size))
	if err != nil {
		return Copy{}, err
	}
	id, err := validate.TitleID(data)
	if err != nil {
		return Copy{}, err
	}
	return Copy{path, id}, nil
}

// Place is a folder to look in, and how many levels below it.
type Place struct {
	Dir   string
	Depth int
}

// skipped are folders that hold no game copies but many files.
var skipped = map[string]bool{
	"windows": true, "program files": true, "program files (x86)": true, "programdata": true, "users": true,
	"appdata": true, "$recycle.bin": true, "system volume information": true, "recovery": true, "windowsapps": true,
	"node_modules": true, ".git": true, "steamapps": true,
}

// readers is how many folders are read at the same time. A search over all
// drives waits for the disks, not for the processor.
const readers = 8

// folder is one folder to look into, and how many levels below it are left.
type folder struct {
	dir  string
	left int
}

// Find looks through places for discs. It goes level by level, so a copy near
// the top of any place is found before the depths of another one, and stops
// when ctx ends: what it has found by then is the answer. Folders it cannot
// read are passed over.
func Find(ctx context.Context, places []Place) []Copy {
	var found []Copy
	known, seen := map[string]bool{}, map[string]int{}
	var level []folder
	for _, p := range places {
		if p.Dir != "" {
			level = append(level, folder{filepath.Clean(p.Dir), p.Depth})
		}
	}
	for len(level) > 0 && ctx.Err() == nil {
		// A folder that is reached in two ways is read once, unless the later way
		// may go deeper.
		todo := level[:0]
		for _, f := range level {
			if left, ok := seen[pathKey(f.dir)]; !ok || left < f.left {
				seen[pathKey(f.dir)] = f.left
				todo = append(todo, f)
			}
		}
		copies, below := make([][]Copy, len(todo)), make([][]folder, len(todo))
		var next atomic.Int64
		var wg sync.WaitGroup
		for range min(readers, len(todo)) {
			wg.Go(func() {
				for i := int(next.Add(1)) - 1; i < len(todo) && ctx.Err() == nil; i = int(next.Add(1)) - 1 {
					copies[i], below[i] = look(todo[i])
				}
			})
		}
		wg.Wait()
		for _, c := range slices.Concat(copies...) {
			if key := pathKey(c.Path); !known[key] {
				known[key] = true
				found = append(found, c)
			}
		}
		level = slices.Concat(below...)
	}
	return found
}

// look reads one folder. It returns the discs in it and the folders below it
// that are still to be looked into.
func look(f folder) (found []Copy, below []folder) {
	entries, err := os.ReadDir(f.dir)
	if err != nil {
		return nil, nil
	}
	if slices.ContainsFunc(entries, func(e os.DirEntry) bool { return strings.EqualFold(e.Name(), discFolder) }) {
		if c, err := identifyFolder(f.dir); err == nil {
			return []Copy{c}, nil // nothing else lies inside a disc
		}
	}
	add := func(c Copy, err error) {
		if err == nil {
			found = append(found, c)
		}
	}
	for _, e := range entries {
		name := e.Name()
		full := filepath.Join(f.dir, name)
		switch {
		case strings.EqualFold(name, "rpcs3.exe"):
			for _, game := range rpcs3Games(f.dir) {
				add(Identify(game))
			}
		case strings.EqualFold(filepath.Ext(name), ".iso"):
			if info, err := os.Stat(full); err == nil && info.Mode().IsRegular() && info.Size() >= minImageSize {
				add(identifyImage(full))
			}
		case e.IsDir() && f.left > 0 && !skipped[strings.ToLower(name)]:
			below = append(below, folder{full, f.left - 1})
		}
	}
	return found, below
}

func pathKey(p string) string { return strings.ToLower(filepath.Clean(p)) }

// rpcs3Games returns the discs in the game list of an RPCS3 in dir. The list
// has one 'TITLEID: path' line per game.
func rpcs3Games(dir string) []string {
	var games []string
	for _, rel := range []string{"config/games.yml", "games.yml"} {
		data, err := os.ReadFile(filepath.Join(dir, filepath.FromSlash(rel)))
		if err != nil {
			continue
		}
		for line := range strings.Lines(string(data)) {
			_, game, ok := strings.Cut(strings.TrimSpace(line), ": ")
			if game = strings.Trim(strings.TrimSpace(game), `"'`); ok && filepath.IsAbs(game) {
				games = append(games, filepath.Clean(game))
			}
		}
	}
	return games
}
