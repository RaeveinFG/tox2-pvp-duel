package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"

	"tox2-recomp/tools/launcher/internal/fetch"
	"tox2-recomp/tools/launcher/internal/output"
	"tox2-recomp/tools/launcher/internal/ui"
)

const (
	// launcherName is the launcher's file name on the releases page and next to the game.
	launcherName = "tox2-pvp-launcher.exe"
	tagPrefix    = "launcher-v"
	windowTitle  = "Xillia 2 Versus"
	// checkTimeout bounds the wait before the game starts when the releases page does not answer.
	checkTimeout = 3 * time.Second
	// askAgainAfter is how long a "no" to a version counts.
	askAgainAfter = 24 * time.Hour
)

// updater looks for a newer launcher release and hands over to it. The player is always asked first, because an update
// builds the game again. The fields after dir are variables so tests can replace the network, the windows and the
// processes.
type updater struct {
	version     string // of this launcher, which is also the version of the game next to it
	releasesURL string // empty for a build without an injected repository
	dir         string // holds the downloaded launcher and the player's last "no"

	latest    func(ctx context.Context) (string, error)                 // the version of the newest release
	download  func(ctx context.Context, version string) (string, error) // fetches its launcher and returns the file
	ask       func(title, text string) bool
	tell      func(title, text string)
	startGame func(exe string) error
	handOver  func(launcher, region string) error // starts the new launcher in a window of its own
	now       func() time.Time
}

func newUpdater(releasesURL string, p ui.Progress) (*updater, error) {
	hddDir, err := output.HddDir(baseFolder)
	if err != nil {
		return nil, err
	}
	u := &updater{
		version: version, releasesURL: releasesURL, dir: filepath.Join(filepath.Dir(hddDir), "launcher"),
		ask: ui.AskInWindow, tell: ui.TellInWindow, startGame: startGame, handOver: startInNewWindow, now: time.Now,
	}
	u.latest = func(ctx context.Context) (string, error) { return latestVersion(ctx, releasesURL) }
	u.download = func(ctx context.Context, v string) (string, error) {
		return downloadLauncher(ctx, releasesURL, v, u.dir, p)
	}
	return u, nil
}

// latestVersion asks the releases page which release is the newest. The page answers with a redirect to it, which
// needs no account and has no hourly limit, unlike GitHub's API.
func latestVersion(ctx context.Context, releasesURL string) (string, error) {
	to, err := fetch.RedirectTarget(ctx, releasesURL+"/latest")
	if err != nil {
		return "", err
	}
	v, ok := strings.CutPrefix(path.Base(to), tagPrefix)
	if _, valid := parseVersion(v); !ok || !valid {
		return "", fmt.Errorf("the newest release is not a launcher release (%s)", path.Base(to))
	}
	return v, nil
}

// downloadLauncher fetches the launcher of a release into dir and checks it against the release's SHA256SUMS.txt.
func downloadLauncher(ctx context.Context, releasesURL, v, dir string, p ui.Progress) (string, error) {
	base := releasesURL + "/download/" + tagPrefix + v + "/"
	sums, err := fetch.Text(ctx, base+"SHA256SUMS.txt", 64<<10)
	if err != nil {
		return "", err
	}
	sum := sumOf(sums, launcherName)
	if sum == "" {
		return "", fmt.Errorf("the release %s has no checksum for %s", v, launcherName)
	}
	file := filepath.Join(dir, strings.TrimSuffix(launcherName, ".exe")+"-"+v+".exe")
	p.Step("Downloading the launcher " + v)
	defer p.Done()
	return file, fetch.Download(ctx, base+launcherName, file, fetch.Pin{SHA256: sum}, p)
}

// sumOf finds a file's checksum in the output of sha256sum.
func sumOf(sums, name string) string {
	for line := range strings.Lines(sums) {
		if fields := strings.Fields(line); len(fields) == 2 && strings.TrimPrefix(fields[1], "*") == name {
			return fields[0]
		}
	}
	return ""
}

var versionShape = regexp.MustCompile(`^(\d{1,6})\.(\d{1,6})\.(\d{1,6})(-[0-9A-Za-z.-]+)?$`)

// parseVersion reads "1.5.1" or "1.5.1-test" as numbers that compare in order: a version with a suffix comes before
// the one without.
func parseVersion(s string) (v [4]int, ok bool) {
	m := versionShape.FindStringSubmatch(s)
	if m == nil {
		return v, false
	}
	for i := range 3 {
		v[i], _ = strconv.Atoi(m[i+1])
	}
	if m[4] == "" {
		v[3] = 1
	}
	return v, true
}

// newer returns the version of a newer release, or "" when there is none or the page cannot be read. A development
// build never looks: nothing says whether a release is newer than it.
func (u *updater) newer(ctx context.Context) string {
	own, ok := parseVersion(u.version)
	if !ok || u.releasesURL == "" {
		return ""
	}
	ctx, cancel := context.WithTimeout(ctx, checkTimeout)
	defer cancel()
	v, err := u.latest(ctx)
	if err != nil {
		return ""
	}
	other, ok := parseVersion(v)
	if !ok {
		return ""
	}
	for i := range other {
		if other[i] != own[i] {
			if other[i] > own[i] {
				return v
			}
			return ""
		}
	}
	return ""
}

// lastNo is the version the player did not want, and when that was.
type lastNo struct {
	Version string    `json:"version"`
	Time    time.Time `json:"time"`
}

func (u *updater) noFile() string { return filepath.Join(u.dir, "update-declined.json") }

func (u *updater) declined(v string) bool {
	data, err := os.ReadFile(u.noFile())
	if err != nil {
		return false
	}
	var no lastNo
	if json.Unmarshal(data, &no) != nil || no.Version != v {
		return false
	}
	// A clock that was set back must not silence the question for longer than the time of a "no".
	since := u.now().Sub(no.Time)
	return since >= 0 && since < askAgainAfter
}

func (u *updater) rememberNo(v string) {
	data, err := json.Marshal(lastNo{Version: v, Time: u.now()})
	if err == nil && os.MkdirAll(u.dir, 0o777) == nil {
		// Without the file the question only comes again on the next start.
		_ = os.WriteFile(u.noFile(), data, 0o666)
	}
}

// play is what the desktop shortcut runs: it starts the game of region in gameBin, after asking about a newer version if there
// is one. Whatever goes wrong with the update, the game starts.
func (u *updater) play(ctx context.Context, gameBin, region string) int {
	exe := filepath.Join(gameBin, "tox2_game.exe")
	if _, err := os.Stat(exe); err != nil {
		u.tell(windowTitle, "The game is not in its folder any more:\n"+exe+"\n\nRun the launcher again to put it back.")
		return exitFailure
	}
	u.removeOldDownloads()
	if v := u.newer(ctx); v != "" && !u.declined(v) {
		text := fmt.Sprintf("Version %s is out. You have %s.\n\nUpdate now? The game is built again from the same files "+
			"as last time, which takes several minutes. Your saves and settings stay.\n\nTo meet somebody online you both need the same version.",
			v, u.version)
		if !u.ask(windowTitle, text) {
			u.rememberNo(v)
		} else if err := u.update(ctx, v, region); err == nil {
			return exitOK
		} else {
			u.tell(windowTitle, fmt.Sprintf("The update did not work: %v\n\nThe game now starts as it is.", err))
		}
	}
	if err := u.startGame(exe); err != nil {
		u.tell(windowTitle, fmt.Sprintf("The game could not be started: %v", err))
		return exitFailure
	}
	return exitOK
}

func (u *updater) update(ctx context.Context, v, region string) error {
	launcher, err := u.download(ctx, v)
	if err != nil {
		return err
	}
	return u.handOver(launcher, region)
}

// offerNewer asks a player who started an old launcher by hand whether to go on with the newest one, and runs that one
// in this console with the same arguments. handled is false when this launcher has to do the work itself.
func (f *flow) offerNewer(ctx context.Context, args []string) (code int, handled bool) {
	if f.o.update || !f.s.interactive() {
		return 0, false
	}
	u, err := newUpdater(f.releasesURL, f.p)
	if err != nil {
		return 0, false
	}
	v := u.newer(ctx)
	if v == "" {
		return 0, false
	}
	yes, err := f.ask(ctx, fmt.Sprintf("Version %s is out, this launcher is %s. Get the new one and continue with it?", v, u.version))
	if err != nil || !yes {
		return 0, false
	}
	launcher, err := u.download(ctx, v)
	if err != nil {
		f.warn("The new launcher could not be fetched (%v). Continuing with this one.", err)
		return 0, false
	}
	cmd := exec.CommandContext(ctx, launcher, args...)
	cmd.Stdin, cmd.Stdout, cmd.Stderr = os.Stdin, os.Stdout, os.Stderr
	var exit *exec.ExitError
	if err := cmd.Run(); errors.As(err, &exit) {
		return exit.ExitCode(), true
	} else if err != nil {
		f.warn("The new launcher could not be started (%v). Continuing with this one.", err)
		return 0, false
	}
	// The other launcher has shown everything in this console, up to its last window.
	return exitPlaying, true
}

// removeOldDownloads deletes the launchers that earlier updates left behind. The one of an update that is just
// finishing can still be running; it goes on the next start.
func (u *updater) removeOldDownloads() {
	old, _ := filepath.Glob(filepath.Join(u.dir, strings.TrimSuffix(launcherName, ".exe")+"-*.exe"))
	for _, f := range old {
		_ = os.Remove(f)
	}
}

// keepLauncher puts a copy of this launcher into dir, the game's folder, for the shortcut and the next update, and
// returns its path.
func keepLauncher(dir string) (string, error) {
	own, err := os.Executable()
	if err != nil {
		return "", err
	}
	kept := filepath.Join(dir, launcherName)
	return kept, replaceFile(own, kept)
}

// replaceFile copies src over dst. Windows cannot overwrite a program that is running, but it can rename it.
func replaceFile(src, dst string) error {
	a, err := os.Stat(src)
	if err != nil {
		return err
	}
	b, err := os.Stat(dst)
	if err == nil && os.SameFile(a, b) {
		return nil
	}
	if err := copyWhole(src, dst+".new"); err != nil {
		os.Remove(dst + ".new")
		return err
	}
	old := dst + ".old"
	os.Remove(old)
	if err := os.Rename(dst, old); err != nil && !errors.Is(err, os.ErrNotExist) {
		os.Remove(dst + ".new")
		return err
	}
	if err := os.Rename(dst+".new", dst); err != nil {
		return errors.Join(err, os.Rename(old, dst))
	}
	os.Remove(old) // still in use when it is running; the next update removes it
	return nil
}

func copyWhole(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	out, err := os.Create(dst)
	if err != nil {
		return err
	}
	_, err = io.Copy(out, in)
	return errors.Join(err, out.Close())
}
