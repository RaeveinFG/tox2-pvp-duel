package english

import (
	"archive/zip"
	"bytes"
	"encoding/binary"
	"errors"
	"io/fs"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"testing/fstest"

	"tox2-recomp/tools/launcher/internal/validate"
)

// testPair returns an archive pair with one stored .SDBJPN table holding key.
func testPair(key, value string) (header, data []byte) {
	data = buildSDB([]pair{{key, value, true}, {"STR_NOT_DLC", "そのまま", true}})
	header = make([]byte, 0x28+entrySize)
	be := binary.BigEndian
	be.PutUint32(header[0x18:], 0x28-0x18) // the file array follows the fixed part
	be.PutUint32(header[0x1C:], 1)
	r := header[0x28:]
	be.PutUint64(r[0x00:], uint64(len(data)))
	be.PutUint64(r[0x08:], uint64(len(data)))
	copy(r[0x1C:], "SDBJPN")
	r[0x26] = 6
	return header, data
}

func TestTranslateDLCAppendsTheEnglishTable(t *testing.T) {
	const key = "STR_VALUE_ITEM_DLC_ITEM_107_NAME"
	header, data := testPair(key, "ルドガー")
	newHeader, newData, err := translateDLC(header, data)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(newData[:len(data)], data) {
		t.Fatal("the original data was changed")
	}
	h, err := parseHeader(newHeader)
	if err != nil {
		t.Fatal(err)
	}
	e := h.entry(0)
	if e.offset != uint64(len(data)) || e.length != e.compressed || int(e.offset+e.length) != len(newData) {
		t.Fatalf("entry %+v for data of %d bytes", e, len(newData))
	}
	got, err := parseSDB(newData[e.offset:])
	if err != nil {
		t.Fatal(err)
	}
	if got[0].value != dlcText[key] || got[1].value != "そのまま" {
		t.Fatalf("got %v", got)
	}
}

func TestDLCTextHasEveryKeyOnce(t *testing.T) {
	if len(dlcText) != 76 {
		t.Fatalf("%d keys, want 76", len(dlcText))
	}
	for k, v := range dlcText {
		if v == "" {
			t.Fatalf("%s has no English value", k)
		}
	}
}

func dlcSFO(category string) []byte {
	return buildSFO([]sfoParam{{"CATEGORY", category, 4}, {"TITLE_ID", dlcTitleID, 16}})
}

func TestOpenDLCRefusesEncryptedFiles(t *testing.T) {
	fsys := fstest.MapFS{
		"BLJS10188/PARAM.SFO":                  {Data: dlcSFO("GD")},
		"BLJS10188/USRDIR/107/FILEHEADER.EDAT": {Data: []byte("NPD\x00\x00\x00\x00\x04")},
		"BLJS10188/USRDIR/107/TLFILE.EDAT":     {Data: []byte("NPD\x00\x00\x00\x00\x04")},
	}
	if _, err := OpenDLC(fsys, dlcTitleID); !errors.Is(err, ErrEncrypted) {
		t.Fatalf("got %v, want ErrEncrypted", err)
	}
}

func TestOpenDLCRefusesADiscParamSFO(t *testing.T) {
	fsys := fstest.MapFS{
		"PARAM.SFO":                  {Data: dlcSFO("DG")},
		"USRDIR/107/FILEHEADER.EDAT": {Data: []byte("x")},
	}
	if _, err := OpenDLC(fsys, dlcTitleID); err == nil {
		t.Fatal("a disc PARAM.SFO was accepted")
	}
}

func TestOpenDLCRefusesAnUnknownPair(t *testing.T) {
	header, data := testPair("STR_X", "x")
	fsys := fstest.MapFS{
		"PARAM.SFO":                  {Data: dlcSFO("GD")},
		"USRDIR/107/FILEHEADER.EDAT": {Data: header},
		"USRDIR/107/TLFILE.EDAT":     {Data: data},
	}
	if _, err := OpenDLC(fsys, dlcTitleID); err == nil {
		t.Fatal("a pair with unknown hashes was accepted")
	}
}

func TestOpenDLCWithoutUSRDIR(t *testing.T) {
	if _, err := OpenDLC(fstest.MapFS{"PARAM.SFO": {Data: dlcSFO("GD")}}, dlcTitleID); err == nil {
		t.Fatal("a folder without USRDIR was accepted")
	}
}

func TestInstallDLCKeepsOtherFiles(t *testing.T) {
	hdd := t.TempDir()
	d := &DLC{titleID: dlcTitleID, Files: []DLCFile{{"USRDIR/107/TLFILE.EDAT", []byte("data")}}, params: dlcSFO("GD")}
	dir := d.Dir(hdd)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		t.Fatal(err)
	}
	other := filepath.Join(dir, "OTHER.DAT")
	if err := os.WriteFile(other, []byte("keep"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := InstallDLC(hdd, d); err != nil {
		t.Fatal(err)
	}
	for name, want := range map[string]string{"OTHER.DAT": "keep", "USRDIR/107/TLFILE.EDAT": "data"} {
		got, err := os.ReadFile(filepath.Join(dir, filepath.FromSlash(name)))
		if err != nil || string(got) != want {
			t.Fatalf("%s: %q %v", name, got, err)
		}
	}
	if _, err := os.Stat(filepath.Join(dir, "PARAM.SFO")); err != nil {
		t.Fatal(err)
	}
}

// twoTables returns a pair with a Japanese and an English table of the same keys, behind another Japanese one. Like in the
// real packs the English one has no texts.
func twoTables() (header, data []byte) {
	tables := []struct {
		ext   string
		pairs []pair
	}{
		{"SDBJPN", []pair{{"STR_OTHER_NAME", "x", true}}},
		{"SDBJPN", []pair{{"STR_A_NAME", "Costume", true}, {"STR_A_EXPL", "An outfit.", true}}},
		{"SDBENG", []pair{{"STR_A_NAME", "", true}, {"STR_A_EXPL", "", true}}},
	}
	const hashes = 0x28
	be := binary.BigEndian
	files := hashes + 8*len(tables)
	header = make([]byte, files+entrySize*len(tables))
	be.PutUint32(header[0x08:], hashes-0x08)
	be.PutUint32(header[0x0C:], uint32(len(tables)))
	be.PutUint32(header[0x18:], uint32(files-0x18))
	be.PutUint32(header[0x1C:], uint32(len(tables)))
	for i, t := range tables {
		be.PutUint32(header[hashes+8*i:], uint32(i+1))
		be.PutUint32(header[hashes+8*i+4:], uint32(i))
		table := buildSDB(t.pairs)
		r := header[files+entrySize*i:]
		be.PutUint64(r[0x00:], uint64(len(table)))
		be.PutUint64(r[0x08:], uint64(len(table)))
		be.PutUint64(r[0x10:], uint64(len(data)))
		copy(r[0x1C:], t.ext)
		r[0x26] = 6
		data = append(data, table...)
	}
	return header, data
}

func TestNorthAmericanGameReadsTheTextsOfTheJapaneseTables(t *testing.T) {
	header, data := twoTables()
	before := bytes.Clone(header)
	d := &DLC{titleID: dlcTitleID, params: dlcSFO("GD")}
	d.addPack("107", header, data)
	if err := d.forNorthAmerica(); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(header, before) {
		t.Error("the header the player gave was changed")
	}
	h, err := parseHeader(d.Files[0].Data)
	if err != nil {
		t.Fatal(err)
	}
	e := h.entry(2)
	raw, err := read(byteReaderAt(d.Files[1].Data), int64(len(d.Files[1].Data)), e)
	if err != nil {
		t.Fatal(err)
	}
	got, err := parseSDB(raw)
	if err != nil || len(got) != 2 || got[0].value != "Costume" || got[1].value != "An outfit." || e.ext != "SDBENG" {
		t.Errorf("the English table holds %v (%v), ending %s", got, err, e.ext)
	}
	if !bytes.Equal(d.Files[1].Data, data) {
		t.Error("the data file was changed")
	}
	hdd := t.TempDir()
	if err := InstallDLC(hdd, d); err != nil {
		t.Fatal(err)
	}
	sfo, err := os.ReadFile(filepath.Join(hdd, "dev_hdd0", "game", NorthAmericanTitleID, "PARAM.SFO"))
	if err != nil {
		t.Fatal(err)
	}
	if strs, err := validate.SFOStrings(sfo); err != nil || strs["TITLE_ID"] != NorthAmericanTitleID || strs["CATEGORY"] != "GD" {
		t.Errorf("PARAM.SFO says %v (%v)", strs, err)
	}
}

// DLC of the North American release is taken as it is, but only for that release.
func TestNorthAmericanDLC(t *testing.T) {
	header, data := twoTables()
	sfo := bytes.ReplaceAll(dlcSFO("GD"), []byte(dlcTitleID), []byte(NorthAmericanTitleID))
	fsys := fstest.MapFS{
		"BLUS31397/PARAM.SFO":                  {Data: sfo},
		"BLUS31397/USRDIR/115/FILEHEADER.EDAT": {Data: header},
		"BLUS31397/USRDIR/115/TLFILE.EDAT":     {Data: data},
		"BLUS31397/USRDIR/116/other":           {Data: []byte("x")},
		"BLUS31397/USRDIR/notes/x":             {Data: []byte("x")},
	}
	d, err := OpenDLC(fsys, NorthAmericanTitleID)
	if err != nil {
		t.Fatal(err)
	}
	if !slices.Equal(d.Packs, []string{"115"}) || !slices.Equal(d.Ignored, []string{"116", "notes"}) || d.Translated != 0 {
		t.Errorf("packs %v, ignored %v, translated %d", d.Packs, d.Ignored, d.Translated)
	}
	if !bytes.Equal(d.Files[0].Data, header) || !bytes.Equal(d.Files[1].Data, data) || !bytes.Equal(d.params, sfo) {
		t.Error("the pack was changed")
	}
	if _, err := OpenDLC(fsys, dlcTitleID); err == nil {
		t.Error("the Japanese game took North American DLC")
	}
	fsys["BLUS31397/USRDIR/115/TLFILE.EDAT"].Data = []byte("NPD\x00\x00\x00\x00\x04")
	if _, err := OpenDLC(fsys, NorthAmericanTitleID); !errors.Is(err, ErrEncrypted) {
		t.Errorf("an encrypted pack: %v", err)
	}
}

// TestRealDLC checks the DLC against real files: TOX2_DLC_ORIG names a folder
// with the decrypted original pairs (USRDIR/<number>/...) and TOX2_DLC_ZIP the
// DLC English patch's zip, whose PARAM.SFO, ICON0.PNG and PS3LOGO.DAT the
// original folder borrows.
func TestRealDLC(t *testing.T) {
	origDir, zipPath := os.Getenv("TOX2_DLC_ORIG"), os.Getenv("TOX2_DLC_ZIP")
	if origDir == "" || zipPath == "" {
		t.Skip("TOX2_DLC_ORIG and TOX2_DLC_ZIP are not set")
	}
	zr, err := zip.OpenReader(zipPath)
	if err != nil {
		t.Fatal(err)
	}
	defer zr.Close()
	fromZip, err := OpenDLC(zr, dlcTitleID)
	if err != nil {
		t.Fatal(err)
	}
	if len(fromZip.Packs) != len(dlcPairs) || fromZip.Translated != 0 {
		t.Fatalf("zip: %d packs, %d translated", len(fromZip.Packs), fromZip.Translated)
	}

	// The same for the North American game: only the headers and PARAM.SFO are different.
	forUSA, err := OpenDLC(zr, NorthAmericanTitleID)
	if err != nil {
		t.Fatal(err)
	}
	if len(forUSA.Files) != len(fromZip.Files) {
		t.Fatalf("%d files for the North American game, %d for the Japanese one", len(forUSA.Files), len(fromZip.Files))
	}
	for i, f := range forUSA.Files {
		if same := bytes.Equal(f.Data, fromZip.Files[i].Data); same == strings.HasSuffix(f.Path, "FILEHEADER.EDAT") {
			t.Errorf("%s: same as in the Japanese DLC: %v", f.Path, same)
		}
		// A folder that somebody made by hand the same way, to compare with.
		if made := os.Getenv("TOX2_DLC_USA"); made != "" {
			if want, err := os.ReadFile(filepath.Join(made, filepath.FromSlash(f.Path))); err != nil || !bytes.Equal(f.Data, want) {
				t.Errorf("%s differs from the one in TOX2_DLC_USA (%v)", f.Path, err)
			}
		}
	}

	orig := fstest.MapFS{}
	err = fs.WalkDir(os.DirFS(origDir), ".", func(p string, de fs.DirEntry, err error) error {
		if err != nil || de.IsDir() {
			return err
		}
		data, err := os.ReadFile(filepath.Join(origDir, filepath.FromSlash(p)))
		orig[p] = &fstest.MapFile{Data: data}
		return err
	})
	if err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"PARAM.SFO", "ICON0.PNG", "PS3LOGO.DAT"} {
		data, err := readDLCFile(zr, "BLJS10188/"+name)
		if err != nil {
			t.Fatal(err)
		}
		orig[name] = &fstest.MapFile{Data: data}
	}
	fromOrig, err := OpenDLC(orig, dlcTitleID)
	if err != nil {
		t.Fatal(err)
	}
	if fromOrig.Translated != len(dlcPairs) {
		t.Fatalf("%d of %d pairs translated", fromOrig.Translated, len(dlcPairs))
	}
	if len(fromOrig.Files) != len(fromZip.Files) {
		t.Fatalf("%d files, zip has %d", len(fromOrig.Files), len(fromZip.Files))
	}
	for i := range fromOrig.Files {
		a, b := fromOrig.Files[i], fromZip.Files[i]
		if a.Path != b.Path || !bytes.Equal(a.Data, b.Data) {
			t.Fatalf("%s differs from the zip's %s", a.Path, b.Path)
		}
	}
}
