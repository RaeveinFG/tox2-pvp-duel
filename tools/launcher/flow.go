package main

import (
	"context"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"

	"tox2-recomp/tools/launcher/internal/build"
	"tox2-recomp/tools/launcher/internal/fetch"
	"tox2-recomp/tools/launcher/internal/locate"
	"tox2-recomp/tools/launcher/internal/output"
	"tox2-recomp/tools/launcher/internal/pins"
	"tox2-recomp/tools/launcher/internal/source"
	"tox2-recomp/tools/launcher/internal/sysdeps"
	"tox2-recomp/tools/launcher/internal/toolchain"
	"tox2-recomp/tools/launcher/internal/ui"
	"tox2-recomp/tools/launcher/internal/validate"
	"tox2-recomp/tools/launcher/internal/workdir"
)

// steps are the actions of the flow that touch the network, the build tools or
// the system. The flow calls them through this table, so tests replace them and
// check the order without downloading or building anything. newSteps binds the
// real ones; the ones that exist only on Windows are bound by bindPlatform.
type steps struct {
	interactive func() bool
	findCopies  func(ctx context.Context) []locate.Copy
	downloads   func() string // the player's download folder
	pickCopy    func(title string, isDisc func(folder string) bool) (string, error)
	pickFile    func(title string, filter [][2]string) (string, error)
	window      func(w ui.Window) (int, error)
	fetchPup    func(ctx context.Context, dest string, t pins.Target, p ui.Progress) error
	hddDir      func(folder string) (string, error)
	check       func(disc validate.Disc, pup, hddDir string, r pins.Region, p ui.Progress) []validate.Problem
	resolveWork func(override string) (workdir.Dir, error)
	checkSpace  func(d workdir.Dir, gameDir string) error
	confirm     func(question string) (bool, error)
	elevated    func() bool

	detectVS        func(clangMajor int) (*toolchain.MSVC, error)
	provision       func(ctx context.Context, d workdir.Dir, tools []pins.Tool, names []string, p ui.Progress) error
	provisionXwin   func(ctx context.Context, d workdir.Dir, tools []pins.Tool, p ui.Progress) (*toolchain.MSVC, error)
	provisionVulkan func(ctx context.Context, d workdir.Dir, pin pins.Tool, p ui.Progress) (string, error)
	xwinLicenseURL  string

	checkout      func(ctx context.Context, git, repo, commit, dest string, env []string) error
	overlay       func(dest, folder string) error
	checkTarget   func(dest string, t pins.Target) error
	fetchRepoDeps func(ctx context.Context, src string, d workdir.Dir, p ui.Progress) (string, error)

	detectGameInput  func(msi string) (sysdeps.GameInputStatus, error)
	installGameInput func(msi string) (rebootNeeded bool, err error)

	defaultJobs func() (int, error)
	runBuild    func(ctx context.Context, cmds []build.Command, env []string, s *workdir.State, log io.Writer, p ui.Progress) error
	place       func(src, gameDir, folder, image, hddDir string, crtDLLs []string, p ui.Progress) ([]string, error)

	// After the build, Windows only; nil skips them (tests, other systems).
	// shortcut makes the desktop shortcut to launcher, with the game's icon, and returns its path.
	shortcut  func(name, launcher, exe string) (string, error)
	keep      func(dir string) (string, error) // puts a copy of the launcher into the game's folder and returns its path
	startGame func(exe string) error           // starts the game without waiting for it
}

func newSteps() *steps {
	s := &steps{
		interactive: ui.IsInteractive,
		findCopies:  func(ctx context.Context) []locate.Copy { return locate.Find(ctx, locate.UsualPlaces()) },
		downloads:   locate.Downloads,
		pickCopy:    ui.PickCopy,
		pickFile:    ui.PickFile,
		window:      ui.ShowWindow,
		fetchPup:    downloadPup,
		hddDir:      output.HddDir,
		check:       validate.Check,
		resolveWork: workdir.Resolve,
		checkSpace:  func(d workdir.Dir, gameDir string) error { return d.CheckFreeSpace(gameDir) },
		confirm:     ui.Confirm,
		elevated:    func() bool { return false },

		provision:     toolchain.Provision,
		checkout:      source.Checkout,
		overlay:       source.Overlay,
		checkTarget:   source.CheckTarget,
		fetchRepoDeps: build.FetchRepoDeps,

		detectGameInput:  sysdeps.DetectGameInput,
		installGameInput: sysdeps.InstallGameInput,

		defaultJobs: func() (int, error) {
			ram, err := build.PhysicalMemory()
			if err != nil {
				return 1, err
			}
			return build.DefaultJobs(runtime.NumCPU(), ram), nil
		},
		runBuild: build.Run,
		place:    output.Place,
		keep:     keepLauncher,
	}
	bindPlatform(s)
	return s
}

// flow holds the inputs of one run and what the steps have produced so far.
type flow struct {
	o       options
	repo    string        // the repository to clone: --source-repo, else the injected one
	ref     string        // the commit to build, lower case
	regions []pins.Region // the releases this launcher builds
	region  pins.Region   // the one of this run, by the copy
	tools   []pins.Tool
	s       *steps
	out     io.Writer // progress and messages
	errOut  io.Writer // problems that end the run
	p       ui.Progress

	// launcherCommit is the commit this launcher was built from, for messages.
	launcherCommit string
	// releasesURL is the page that holds newer launcher releases. It is empty
	// for a build without an injected repository.
	releasesURL string

	// Set while the run advances.
	game     string       // the disc of this run
	work     *workdir.Dir // nil until the work directory is locked
	logPath  string       // empty until the log file is open
	warnings []string
	reboot   bool
	shortcut string // the desktop shortcut, empty until it is made
	playing  bool   // the game was started
	kept     string // what stays in the work directory, for the summary
}

// errConsentDeclined ends the run before any download.
var errConsentDeclined = errors.New("the licences were not accepted, so nothing was downloaded")

// inputsRefusedError carries the problems of the validation step.
type inputsRefusedError struct{ problems []validate.Problem }

func (e *inputsRefusedError) Error() string {
	return fmt.Sprintf("%d problem(s) with the inputs", len(e.problems))
}

// pinnedClang is the name of the pin whose major version decides which Visual
// Studio versions are usable.
const pinnedClang = "llvm"

// run executes the flow and turns its outcome into an exit code and a message.
func (f *flow) run(ctx context.Context) int {
	err := f.execute(ctx)
	switch {
	case err != nil:
		return f.report(ctx, err)
	case f.playing:
		return exitPlaying
	}
	return exitOK
}

// outdatedURL finds the URL in the error of a pinned download that is gone or
// changed. fetch puts it in the message text only.
var outdatedURL = regexp.MustCompile(`https://[^\s"]+`)

func (f *flow) report(ctx context.Context, err error) int {
	var refused *inputsRefusedError
	var usage *ui.UsageError
	switch {
	// Only the context of the signal handler counts: fetch cancels derived
	// contexts itself, for example when a transfer stalls.
	case ctx.Err() != nil:
		fmt.Fprintln(f.errOut, "\nInterrupted.")
		if f.work != nil {
			fmt.Fprintf(f.errOut, "The progress is kept in %s; run the launcher again to continue.\n", f.work.Root)
		}
		return exitInterrupted
	case errors.As(err, &refused):
		fmt.Fprintf(f.errOut, "The inputs cannot be used:\n%s", f.listProblems(refused.problems))
		return exitInputRefuse
	case errors.As(err, &usage):
		fmt.Fprintf(f.errOut, "tox2-launcher: %v\n", usage)
		return exitUsage
	case errors.Is(err, fetch.ErrOutdated):
		fmt.Fprintln(f.errOut, f.outdatedMessage(err))
		return exitFailure
	case errors.Is(err, errConsentDeclined), errors.Is(err, ui.ErrCancelled):
		fmt.Fprintf(f.errOut, "tox2-launcher: %v\n", err)
		return exitFailure
	}
	fmt.Fprintf(f.errOut, "tox2-launcher: %v\n", err)
	if f.work != nil {
		fmt.Fprintf(f.errOut, "The work directory is kept: %s\n", f.work.Root)
		if f.logPath != "" {
			fmt.Fprintf(f.errOut, "The log file is %s\n", f.logPath)
		}
	}
	return exitFailure
}

func (f *flow) listProblems(problems []validate.Problem) string {
	var b strings.Builder
	for _, p := range problems {
		if p.Path != "" {
			fmt.Fprintf(&b, "  - %s (%s)\n", p.Message, f.shown(p.Path))
		} else {
			fmt.Fprintf(&b, "  - %s\n", p.Message)
		}
	}
	return b.String()
}

// outdatedMessage is the one message of a launcher release whose pins no longer
// work.
func (f *flow) outdatedMessage(err error) string {
	what := "a pinned download is no longer available or has changed"
	if u := strings.TrimRight(outdatedURL.FindString(err.Error()), ".,:;)"); u != "" {
		what = u + " is no longer available or has changed"
	}
	newest := "Get the newest launcher release."
	if f.releasesURL != "" {
		newest = "Get the newest launcher from " + f.releasesURL + "."
	}
	return "This launcher release is out of date: " + what + ". " + newest
}

func (f *flow) say(format string, args ...any) { fmt.Fprintf(f.out, format+"\n", args...) }

// warn shows a warning now and repeats it in the final summary.
func (f *flow) warn(format string, args ...any) {
	msg := fmt.Sprintf(format, args...)
	f.warnings = append(f.warnings, msg)
	f.p.Warn(msg)
}

// toolNames are the pins the build needs; the Microsoft ones only on the xwin
// path.
func toolNames(xwin bool) []string {
	names := []string{"mingit", "llvm", "cmake", "ninja", "python", "vulkan-sdk"}
	if xwin {
		names = append(names, "xwin", "vs-channel-manifest", "vc-crt-redist")
	}
	return names
}

// The player's wish to start over: from another copy than the one the launcher
// proposed, or from the same one after something else was put right.
var (
	errOtherCopy = errors.New("another copy")
	errSameCopy  = errors.New("the same copy")
)

func (f *flow) execute(ctx context.Context) error {
	if f.s.elevated() {
		f.p.Warn("The launcher is running with administrator rights. It does not need them; continuing.")
	}
	last, err := f.lastInputs()
	if err != nil {
		return err
	}
	for pick := false; ; {
		f.warnings = nil
		// The player's inputs, checked before anything is downloaded.
		in, err := f.gather(ctx, last, pick)
		if err == nil {
			err = f.make(ctx, in, last)
			in.Close()
		}
		var refused *inputsRefusedError
		if errors.As(err, &refused) && f.canAsk() {
			err = f.afterRefusal(ctx, refused)
		}
		switch {
		case errors.Is(err, errOtherCopy):
			pick = true
		case errors.Is(err, errSameCopy):
			f.o.gameDir, pick = f.game, false
		default:
			return err
		}
	}
}

// afterRefusal shows why the files were refused. It returns errSameCopy or
// errOtherCopy when the player goes on, else refused.
func (f *flow) afterRefusal(ctx context.Context, refused *inputsRefusedError) error {
	answer, err := f.show(ctx, ui.Window{
		Title: windowTitle, Heading: "This does not work yet",
		Text:    strings.TrimSuffix(f.listProblems(refused.problems), "\n"),
		Buttons: []string{"Try again", "Pick another copy", "Cancel"},
	})
	switch {
	case err == nil && answer == 0:
		return errSameCopy
	case err == nil && answer == 1:
		return errOtherCopy
	}
	return refused
}

// make builds the game from in and places it.
func (f *flow) make(ctx context.Context, in *inputs, last lastInputs) error {
	s, p := f.s, f.p
	disc, hddDir := in.disc, in.hddDir
	// The game gets a folder of its own in gameDir: in the disc folder, or next to the disc image.
	gameDir := disc.Root
	placed := filepath.Join(gameDir, f.region.Folder)

	// The work directory.
	d, err := s.resolveWork(f.o.workDir)
	if err != nil {
		return err
	}
	unlock, err := d.Lock()
	if err != nil {
		return err
	}
	// The lock file cannot be deleted while it is open, and Remove needs it gone.
	defer unlock()
	f.work = &d
	if err := s.checkSpace(d, gameDir); err != nil {
		return err
	}
	if err := d.Prepare(); err != nil {
		return err
	}
	// O_APPEND because other code (the xwin step) opens the same file by itself.
	logFile, err := os.OpenFile(d.LogFile(), os.O_WRONLY|os.O_APPEND|os.O_CREATE, 0o666)
	if err != nil {
		return fmt.Errorf("open the log file: %w", err)
	}
	defer logFile.Close()
	f.logPath = d.LogFile()
	fmt.Fprintf(logFile, "# tox2-launcher %s, building commit %s\n", version, f.ref)

	// The plan and the consents.
	llvm, err := pins.Find(f.tools, pinnedClang)
	if err != nil {
		return err
	}
	clangMajor, err := strconv.Atoi(strings.SplitN(llvm.Version, ".", 2)[0])
	if err != nil {
		return fmt.Errorf("tool pin %s: the version %q has no major number", llvm.Name, llvm.Version)
	}
	var msvc *toolchain.MSVC
	if !f.o.forceXwin {
		if msvc, err = s.detectVS(clangMajor); err != nil {
			// A broken Visual Studio installation must not stop a player who can
			// build with the downloaded toolchain.
			f.warn("Visual Studio could not be checked (%v); the Microsoft toolchain is downloaded instead.", err)
			msvc = nil
		}
	}
	xwin := msvc == nil
	// The toolchain is part of the state key: a build tree configured for
	// Visual Studio must not be reused by a later run on the xwin path, or the
	// other way round. A changed key resets the steps but keeps the downloads.
	toolchainKind := "vs"
	if xwin {
		toolchainKind = "xwin"
	}
	state, err := d.LoadState(f.ref+"+"+toolchainKind, f.region.EbootBin.SHA256)
	if err != nil {
		return err
	}
	jobs := f.o.jobs
	if jobs <= 0 {
		var jerr error
		if jobs, jerr = s.defaultJobs(); jerr != nil {
			f.warn("The amount of memory is unknown (%v); building with one job.", jerr)
		}
	}
	plan := plan{work: d, in: in, xwin: xwin, jobs: jobs}
	if err := f.consent(ctx, plan, last.Licences); err != nil {
		return err
	}

	// What Sony and the player have to give comes first, while the player is
	// still here: a file that is missing or that changed after the checks is
	// found now, not after the downloads.
	licences := rememberLicences(last.Licences, plan.licences(s.xwinLicenseURL))
	first := "Getting the game's source code"
	if in.pup == "" {
		first += " and the PS3 system software"
	}
	f.stage(1, first, "")
	if in.pup == "" {
		if in.pup, err = f.fetchPup(ctx); err != nil {
			return err
		}
	}
	remember := lastInputs{GameDir: disc.Path, Pup: in.pup, USA: in.usa, DLC: in.dlcIn, Licences: licences}
	if err := saveLastInputs(hddDir, remember); err != nil {
		f.warn("The chosen files could not be remembered for the next update (%v).", err)
	}
	if err := f.copyInputs(d, disc, in.pup, state); err != nil {
		return err
	}

	// The source and what its pins name.
	paths := toolchain.Paths(d)
	gitEnv := toolchain.ChildEnv(d, paths, nil)
	if err := s.provision(ctx, d, f.tools, []string{"mingit"}, p); err != nil {
		return err
	}
	p.Step("Fetching the source")
	src := d.Src()
	if err := source.DropOtherOverlay(src, f.region.Overlay); err != nil {
		return err
	}
	if err := s.checkout(ctx, paths.Git, f.repo, f.ref, src, gitEnv); err != nil {
		return err
	}
	if err := s.overlay(src, f.region.Overlay); err != nil {
		return err
	}
	if err := s.checkTarget(src, f.region.Target); err != nil {
		return fmt.Errorf("the source checked out at commit %s does not match this launcher (built from commit %s): %w",
			f.ref, orNone(f.launcherCommit), err)
	}
	p.Done()
	msi, err := s.fetchRepoDeps(ctx, src, d, p)
	if err != nil {
		return err
	}
	if !f.o.skipGameInput {
		f.gameInput(msi)
	}

	// The remaining tools.
	f.stage(2, "Getting the build tools", "")
	if err := s.provision(ctx, d, f.tools, []string{"llvm", "cmake", "ninja", "python"}, p); err != nil {
		return err
	}
	vulkan, err := pins.Find(f.tools, "vulkan-sdk")
	if err != nil {
		return err
	}
	sdk, err := s.provisionVulkan(ctx, d, vulkan, p)
	if err != nil {
		return err
	}
	if xwin {
		if msvc, err = s.provisionXwin(ctx, d, f.tools, p); err != nil {
			return err
		}
	}

	// The build.
	f.stage(3, "Building the game", plan.buildTime()+". You can do something else meanwhile")
	cfg := build.Config{Work: d, Src: src, Tools: paths, MSVC: msvc, VulkanSDK: sdk, Jobs: jobs}
	cfg.Env = build.Environment(cfg)
	if err := s.runBuild(ctx, build.Plan(cfg), cfg.Env, state, logFile, p); err != nil {
		return err
	}

	// The output.
	f.stage(4, "Putting everything in place", "")
	image := ""
	if disc.Image {
		image = filepath.Base(disc.Path)
	}
	placeWarnings, err := s.place(src, gameDir, f.region.Folder, image, hddDir, msvc.CRTDLLs, p)
	if err != nil {
		return err
	}
	for _, w := range placeWarnings {
		f.warn("%s", w)
	}
	if in.eng != nil {
		if err := f.installEnglish(ctx, hddDir, in.eng); err != nil {
			return err
		}
	}
	if in.dlc != nil {
		if err := f.installDLC(hddDir, in.dlc); err != nil {
			return err
		}
	}
	// The PvP build keeps its own saves, started as a copy of the normal build's. That one is Japanese, and the game
	// looks for saves under the name of its own region.
	if f.region.TitleID == f.regions[0].TitleID {
		if msg, err := output.CopySaves(hddDir); err != nil {
			f.warn("%v. The PvP build starts without saves; copy them into %s by hand.", err, hddDir)
		} else if msg != "" {
			f.say("%s", msg)
		}
	}

	// Cleanup and summary. The log and the lock are released first,
	// because Windows cannot delete an open file.
	logFile.Close()
	unlock()
	if f.o.keepWork {
		f.say("The work directory is kept: %s", d.Root)
	} else if err := d.Clear(); err != nil {
		f.warn("The work directory %s could not be cleared (%v). It can be deleted by hand.", d.Root, err)
	} else if size := d.DownloadSize(); size > 0 {
		f.kept = fmt.Sprintf("Kept for the next update: %s of build tools in %s. You can delete them.", formatMiB(size), f.shown(d.Downloads()))
	}
	exe := filepath.Join(placed, "bin", "tox2_game.exe")
	launcher, err := s.keep(placed)
	if err != nil {
		f.warn("The launcher could not be copied next to the game (%v), so the shortcut cannot look for updates.", err)
		launcher = ""
	}
	if s.shortcut != nil {
		if lnk, err := s.shortcut(f.region.Shortcut, launcher, exe); err != nil {
			f.warn("The desktop shortcut could not be made (%v). Start the game from %s.", err, exe)
		} else {
			f.shortcut = lnk
		}
	}
	f.summary(exe, hddDir)
	f.offerStart(ctx, exe)
	return nil
}

// lastInputs returns the files of the last run, or nothing when the player names a disc. An update by a launcher that
// knew no regions names none and means the Japanese game.
func (f *flow) lastInputs() (lastInputs, error) {
	var newest lastInputs
	if f.o.gameDir != "" {
		return newest, nil
	}
	only := f.o.region
	if only == "" && f.o.update {
		only = f.regions[0].Key
	}
	for _, r := range f.regions {
		if only != "" && r.Key != only {
			continue
		}
		hddDir, err := f.s.hddDir(r.Folder)
		if err != nil {
			return newest, err
		}
		if last, ok := loadLastInputs(hddDir); ok && (newest.GameDir == "" || last.when.After(newest.when)) {
			newest = last
		}
	}
	if newest.GameDir != "" {
		f.say("Using the files from the last run.")
	}
	return newest, nil
}

// offerStart shows the one button that is left: Play. An update starts the game without it. A failed start is shown
// and does not change the outcome of the run.
func (f *flow) offerStart(ctx context.Context, exe string) {
	if f.s.startGame == nil || !f.s.interactive() {
		return
	}
	if f.canAsk() {
		text := "Next time, start it with the shortcut on your desktop."
		if f.shortcut == "" {
			text = "Next time, start it from " + f.shown(exe) + "."
		}
		if f.reboot {
			text += "\n\nIf your controller does not work, restart Windows once."
		}
		for _, w := range f.warnings {
			text += "\n\n" + w
		}
		answer, err := f.show(ctx, ui.Window{
			Title: windowTitle, Heading: "Xillia 2 Versus is ready", Text: text, Buttons: []string{"Play"},
		})
		if err != nil || answer != 0 {
			return
		}
	} else if !f.o.update {
		return
	}
	if err := f.s.startGame(exe); err != nil {
		f.say("The game could not be started (%v). Start it from %s.", err, f.shown(exe))
		return
	}
	f.playing = true
}

// stages is the number of parts a run is told to the player in.
const stages = 4

// stage starts one of these parts. The steps inside it print their own lines.
func (f *flow) stage(n int, what, more string) {
	if more != "" {
		more = " (" + more + ")"
	}
	f.say("\n[%d/%d] %s%s", n, stages, what, more)
}

// ask puts a yes/no question to the player. A read of stdin cannot be
// interrupted, so it runs beside the context: Ctrl+C then ends the run at once.
func (f *flow) ask(ctx context.Context, question string) (bool, error) {
	type answer struct {
		ok  bool
		err error
	}
	c := make(chan answer, 1)
	go func() {
		ok, err := f.s.confirm(question)
		c <- answer{ok, err}
	}()
	select {
	case a := <-c:
		return a.ok, a.err
	case <-ctx.Done():
		return false, ctx.Err()
	}
}

// copyInputs copies EBOOT.BIN and the PUP into the work directory unless an
// earlier run of this state has done it and both copies are still there.
func (f *flow) copyInputs(d workdir.Dir, disc validate.Disc, pup string, state *workdir.State) error {
	const step = "copy-inputs"
	copies := []string{filepath.Join(d.Inputs(), "EBOOT.BIN"), filepath.Join(d.Inputs(), "PS3UPDAT.PUP")}
	if state.Done(step) {
		complete := true
		for _, c := range copies {
			if info, err := os.Stat(c); err != nil || !info.Mode().IsRegular() {
				complete = false
			}
		}
		if complete {
			return nil
		}
	}
	eboot := func() (io.ReadCloser, int64, error) { return disc.Open("PS3_GAME/USRDIR/EBOOT.BIN") }
	if err := d.CopyInputs(eboot, pup, f.region.Target, f.p); err != nil {
		return err
	}
	return state.MarkDone(step)
}

// gameInput checks the GameInput runtime and offers to install it. Every
// failure is a warning: the game starts without it, only the gamepads are off.
func (f *flow) gameInput(msi string) {
	const without = "Gamepads stay disabled until the GameInput runtime is installed. " +
		"Run the launcher again to retry, or install the Microsoft GameInput redistributable yourself."
	status, err := f.s.detectGameInput(msi)
	if err != nil {
		f.warn("The GameInput runtime could not be checked (%v). %s", err, without)
		return
	}
	if status.Installed {
		f.say("GameInput runtime: installed (%s)", status.Version)
		return
	}
	f.say("Administrator rights are needed to install the GameInput runtime. A UAC prompt follows.")
	reboot, err := f.s.installGameInput(msi)
	switch {
	case errors.Is(err, sysdeps.ErrDeclined):
		f.warn("The GameInput runtime was not installed. %s", without)
		return
	case err != nil:
		f.warn("The GameInput runtime could not be installed (%v). %s", err, without)
		return
	}
	if reboot {
		f.reboot = true
	}
	if status, err := f.s.detectGameInput(msi); err != nil || !status.Installed {
		f.warn("The GameInput runtime is still not registered after the install. %s", without)
	}
}

func (f *flow) summary(exe, hddDir string) {
	f.say("")
	f.say("Done. Start the game with %s", f.shown(exe))
	if f.shortcut != "" {
		f.say("Desktop shortcut: %s", f.shown(f.shortcut))
	}
	f.say("Save data: %s", f.shown(hddDir))
	if f.kept != "" {
		f.say("%s", f.kept)
	}
	if f.reboot {
		f.say("Restarting Windows is recommended to finish the GameInput runtime install.")
	}
	for _, w := range f.warnings {
		f.say("Warning: %s", w)
	}
}

func formatMiB(n int64) string { return fmt.Sprintf("%.0f MiB", float64(n)/(1<<20)) }

func formatGiB(n int64) string { return fmt.Sprintf("%.1f GiB", float64(n)/(1<<30)) }

// fullCommit is the shape source.Checkout accepts: a complete SHA-1 or SHA-256
// object name.
var fullCommit = regexp.MustCompile(`^(?:[0-9a-fA-F]{40}|[0-9a-fA-F]{64})$`)
