package main

import (
	"context"
	"errors"
	"fmt"
	"path/filepath"
	"slices"
	"strings"

	"tox2-recomp/tools/launcher/internal/firmware"
	"tox2-recomp/tools/launcher/internal/pins"
	"tox2-recomp/tools/launcher/internal/ui"
	"tox2-recomp/tools/launcher/internal/workdir"
)

// buildSeconds is the processor time of one build, as measured for the README.
const buildSeconds = 950

// Downloads whose sizes are only known later, rounded up from one run: FFmpeg,
// GameInput and the source, and the packages xwin gets from Microsoft.
const (
	sourceDownload    = 150 << 20
	microsoftDownload = 300 << 20
)

// englishSize is about what the English text adds to the save location.
const englishSize = 28 << 30 / 10

// plan is what a run is going to do, for the one question the player answers.
type plan struct {
	work workdir.Dir
	in   *inputs
	xwin bool // the Microsoft toolchain is downloaded
	jobs int
}

// licence is something the player accepts. name stays the same over releases,
// because it is remembered.
type licence struct{ name, label, url string }

func (p plan) licences(xwinURL string) []licence {
	all := []licence{{"LunarG Vulkan SDK", "LunarG Vulkan SDK", "https://vulkan.lunarg.com/license/"}}
	if p.xwin {
		all = append(all, licence{"Microsoft " + xwinURL, "Microsoft C++ runtime and Windows SDK", xwinURL})
	}
	if p.in.pup == "" {
		all = append(all, licence{"Sony PS3 system software", "Sony PS3 system software", firmware.LicenceURL})
	}
	return all
}

const licenceSeparator = "; "

// acceptedBefore reports whether remembered names every one of the licences.
func acceptedBefore(remembered string, all []licence) bool {
	known := strings.Split(remembered, licenceSeparator)
	return !slices.ContainsFunc(all, func(l licence) bool { return !slices.Contains(known, l.name) })
}

// rememberLicences adds the licences to the remembered ones.
func rememberLicences(remembered string, all []licence) string {
	var names []string
	if remembered != "" {
		names = strings.Split(remembered, licenceSeparator)
	}
	for _, l := range all {
		if !slices.Contains(names, l.name) {
			names = append(names, l.name)
		}
	}
	return strings.Join(names, licenceSeparator)
}

// buildTime estimates how long the build takes. The processor time is known,
// how fast the player's processor works through it is not.
func (p plan) buildTime() string {
	least := max(buildSeconds/max(p.jobs, 1)/60, 1)
	return fmt.Sprintf("usually %d to %d minutes on this PC", least, 3*least+1)
}

// consent prints what the run will download and use, and asks the one question
// of a run: it covers the copy, the downloads and the licences. Nothing has been
// downloaded when the player declines. An update does not ask again for licences
// the player accepted in an earlier run.
func (f *flow) consent(ctx context.Context, p plan, remembered string) error {
	var total int64
	f.say("")
	f.say("The launcher downloads the build tools into %s and builds the game from them.", f.shown(p.work.Root))
	f.say("Downloads:")
	for _, name := range toolNames(p.xwin) {
		t, err := pins.Find(f.tools, name)
		if err != nil {
			return err
		}
		total += t.Size
		f.say("  %s %s (%s)", t.Name, t.Version, formatMiB(t.Size))
	}
	if p.in.pup == "" {
		total += f.region.Pup.Size
		f.say("  PS3 system software %s, from Sony's own update server (%s)", f.region.PupVersion, formatMiB(f.region.Pup.Size))
	}
	f.say("  FFmpeg and the GameInput package, as pinned by the source (sizes are known after the source download)")
	f.say("Total of the listed files: %s", formatMiB(total))
	total += sourceDownload
	if p.xwin {
		total += microsoftDownload
	}
	if p.xwin {
		f.say("C++ toolchain: downloaded from Microsoft")
	} else {
		f.say("C++ toolchain: the installed Visual Studio")
	}
	space := workdir.WorkPeak + workdir.WorkPeak/10
	f.say("Disk space: %s in the work directory, %s in %s", formatGiB(space),
		formatGiB(workdir.OutputSize+workdir.OutputSize/10), f.shown(p.in.disc.Root))
	f.say("Build jobs: %d", p.jobs)
	if f.o.skipGameInput {
		f.say("GameInput runtime: skipped")
	} else {
		f.say("GameInput runtime: checked after the source download; a UAC prompt may follow")
	}

	licences := p.licences(f.s.xwinLicenseURL)
	f.say("Licences that apply:")
	links := make([]string, len(licences))
	for i, l := range licences {
		f.say("  %s: %s", l.label, l.url)
		links[i] = fmt.Sprintf(`<a href="%s">%s</a>`, l.url, l.label)
	}
	if f.o.acceptLicenses {
		f.say("Accepted with --accept-licenses.")
		return nil
	}
	if f.o.update && acceptedBefore(remembered, licences) {
		f.say("You accepted them in an earlier run.")
		return nil
	}

	if f.canAsk() {
		answer, err := f.show(ctx, ui.Window{
			Title: windowTitle, Heading: heading(p.in), Text: f.planText(p, total, space, links),
			Buttons: []string{"Accept and build", "Use another copy", "Cancel"},
		})
		switch {
		case errors.Is(err, ui.ErrNoWindow): // the console asks instead
		case err != nil:
			return err
		case answer == 0:
			return nil
		case answer == 1:
			return errOtherCopy
		default:
			return errConsentDeclined
		}
	}
	ok, err := f.ask(ctx, "Do you accept these licences and want to continue?")
	if err != nil {
		return fmt.Errorf("the answer could not be read (%w); use --accept-licenses to run without a prompt", err)
	}
	if !ok {
		return errConsentDeclined
	}
	return nil
}

func heading(in *inputs) string {
	if in.found {
		return "Found your copy. Build the game now?"
	}
	return "Your copy is fine. Build the game now?"
}

// planText is the short form of the plan, for the window.
func (f *flow) planText(p plan, download, space int64, licenceLinks []string) string {
	text := "Your copy: " + f.shown(p.in.disc.Path) + " (" + f.region.Name + ")\n" +
		"The game goes into: " + f.shown(filepath.Join(p.in.disc.Root, f.region.Folder)) + "\n"
	switch {
	case !f.region.EnglishStep:
		text += "Text: English\n"
	case p.in.eng != nil:
		text += "Text: English, from " + f.shown(p.in.usa) + "\n"
	case f.o.noEnglish:
		text += "Text: Japanese\n"
	default:
		text += "Text: Japanese. With a North American copy on this PC it would be English.\n"
	}
	if p.in.dlc != nil {
		text += fmt.Sprintf("DLC packs: %d, from %s\n", len(p.in.dlc.Packs), f.shown(p.in.dlcIn))
	}
	text += fmt.Sprintf("\nThe launcher downloads about %s", formatGiB(download))
	if p.in.pup == "" {
		text += fmt.Sprintf(", with the PS3 system software %s from Sony's own server", f.region.PupVersion)
	}
	text += fmt.Sprintf(", and needs %s of free space while it builds", formatGiB(space))
	if p.in.eng != nil {
		text += fmt.Sprintf(" and %s more for the English text", formatGiB(englishSize))
	}
	text += fmt.Sprintf(". The build takes %s. After this it goes on by itself.", strings.TrimPrefix(p.buildTime(), "usually "))
	if !f.o.skipGameInput {
		text += " Windows may ask once for administrator rights, for the controller support."
	}
	return text + "\n\nWith \"Accept and build\" you accept the licences of: " + strings.Join(licenceLinks, ", ") + "."
}

// show puts w on the screen. Like ask, it ends at once on Ctrl+C.
func (f *flow) show(ctx context.Context, w ui.Window) (int, error) {
	type answer struct {
		button int
		err    error
	}
	c := make(chan answer, 1)
	go func() {
		button, err := f.s.window(w)
		c <- answer{button, err}
	}()
	select {
	case a := <-c:
		return a.button, a.err
	case <-ctx.Done():
		return ui.Closed, ctx.Err()
	}
}
