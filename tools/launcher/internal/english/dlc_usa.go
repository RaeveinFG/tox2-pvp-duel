package english

import (
	"bytes"
	"errors"
	"fmt"
	"io/fs"
	"path"
	"slices"
	"strconv"
)

// NorthAmericanTitleID is the title ID of the North American release, and the
// name of the folder it takes its DLC from.
const NorthAmericanTitleID = "BLUS31397"

// forNorthAmerica turns the DLC of the Japanese release, with its English text,
// into one the North American release reads. That release looks into the
// .SDBENG tables, which the Japanese packs have with empty texts. So their
// records point at the .SDBJPN tables with the same keys, where the English
// text is. The data files stay as they are.
func (d *DLC) forNorthAmerica() error {
	for i := 0; i+1 < len(d.Files); i++ {
		if path.Base(d.Files[i].Path) != "FILEHEADER.EDAT" {
			continue
		}
		header, err := pointEnglishAtJapanese(d.Files[i].Data, d.Files[i+1].Data)
		if err != nil {
			return fmt.Errorf("%s: %w", path.Dir(d.Files[i].Path), err)
		}
		d.Files[i].Data = header
	}
	// Both IDs have the same length, so no other field of the file moves.
	d.params = bytes.ReplaceAll(d.params, []byte(dlcTitleID), []byte(NorthAmericanTitleID))
	d.titleID = NorthAmericanTitleID
	return nil
}

func pointEnglishAtJapanese(header, data []byte) ([]byte, error) {
	h, err := parseHeader(header)
	if err != nil {
		return nil, err
	}
	keysOf := func(t table) (map[string]bool, error) {
		raw, err := read(byteReaderAt(data), int64(len(data)), t.entry)
		if err != nil {
			return nil, err
		}
		pairs, err := parseSDB(raw)
		if err != nil {
			return nil, err
		}
		keys := make(map[string]bool, len(pairs))
		for _, p := range pairs {
			keys[p.key] = true
		}
		delete(keys, "")
		return keys, nil
	}
	japanese := h.tables("SDBJPN")
	texts := make([]map[string]bool, len(japanese))
	for i, t := range japanese {
		if texts[i], err = keysOf(t); err != nil {
			return nil, err
		}
	}
	out := slices.Clone(header)
	for _, t := range h.tables("SDBENG") {
		keys, err := keysOf(t)
		if err != nil {
			return nil, err
		}
		best, shared := -1, 0
		for i := range japanese {
			n := 0
			for k := range keys {
				if texts[i][k] {
					n++
				}
			}
			if n > shared {
				best, shared = i, n
			}
		}
		if best < 0 {
			return nil, fmt.Errorf("the English table %08X has no Japanese one with the same texts", t.hash)
		}
		const place = 24 // length, stored length and offset; the name and the ending stay
		from := h.entryOffset(japanese[best].index)
		copy(out[h.entryOffset(t.index):][:place], header[from:from+place])
	}
	return out, nil
}

// openNorthAmerican takes DLC that is made for the North American release as it
// is. No list of known packs exists for it, so each one only has to be a
// decrypted archive pair.
func openNorthAmerican(fsys fs.FS, root string, d *DLC) error {
	subs, err := fs.ReadDir(fsys, path.Join(root, "USRDIR"))
	if err != nil {
		return err
	}
	for _, sub := range subs {
		if _, err := strconv.ParseUint(sub.Name(), 10, 16); err != nil || !sub.IsDir() {
			d.Ignored = append(d.Ignored, sub.Name())
			continue
		}
		dir := path.Join(root, "USRDIR", sub.Name())
		header, err := readDLCFile(fsys, path.Join(dir, "FILEHEADER.EDAT"))
		var data []byte
		if err == nil {
			data, err = readDLCFile(fsys, path.Join(dir, "TLFILE.EDAT"))
		}
		if errors.Is(err, errTooLarge) || errors.Is(err, fs.ErrNotExist) {
			d.Ignored = append(d.Ignored, sub.Name())
			continue
		}
		if err != nil {
			return err
		}
		if _, err := parseHeader(header); err != nil {
			return fmt.Errorf("USRDIR/%s: %w", sub.Name(), err)
		}
		d.addPack(sub.Name(), header, data)
	}
	return nil
}
