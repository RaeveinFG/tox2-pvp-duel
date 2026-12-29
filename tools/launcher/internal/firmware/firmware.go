// Package firmware finds the PS3 system software on Sony's own update server.
// It is the server a PS3 asks, and the only address the launcher uses for it.
package firmware

import (
	"context"
	"errors"
	"fmt"
	"net/url"
	"path"
	"strings"

	"tox2-recomp/tools/launcher/internal/fetch"
)

const (
	// listURL is the list a PS3 reads to look for an update.
	listURL = "http://fus01.ps3.update.playstation.net/update/ps3/list/us/ps3-updatelist.txt"
	// LicenceURL is Sony's licence agreement for the system software.
	LicenceURL = "https://doc.dl.playstation.net/doc/ps3-eula/"

	updateHosts = ".ps3.update.playstation.net"
	fileName    = "PS3UPDAT.PUP"
	maxListSize = 64 << 10
)

// Release is the system software Sony offers now.
type Release struct {
	Version string // as in the list, such as "4.9300"
	URL     string
}

// Latest reads Sony's list. Only the newest version is ever in it.
func Latest(ctx context.Context) (Release, error) {
	text, err := fetch.Text(ctx, listURL, maxListSize)
	if err != nil {
		return Release{}, err
	}
	return parseList(text)
}

// parseList takes the entry of the complete update file from the list. Each
// line holds "name=value" fields that end with ";". The entries of partial
// updates name another file (PS3PATCH.PUP) and are skipped.
func parseList(text string) (Release, error) {
	for line := range strings.Lines(text) {
		fields := map[string]string{}
		for field := range strings.SplitSeq(strings.TrimSpace(line), ";") {
			if name, value, ok := strings.Cut(field, "="); ok {
				fields[name] = value
			}
		}
		u, err := url.Parse(fields["CDN"])
		if err != nil || path.Base(u.Path) != fileName {
			continue
		}
		// The list comes over plain HTTP, so an address outside Sony's update
		// servers is not followed.
		if u.Scheme != "http" && u.Scheme != "https" || !strings.HasSuffix(strings.ToLower(u.Hostname()), updateHosts) {
			return Release{}, fmt.Errorf("Sony's update list names an unexpected address (%s)", u.Hostname())
		}
		if fields["SystemSoftwareVersion"] == "" {
			return Release{}, errors.New("Sony's update list has no version")
		}
		return Release{Version: fields["SystemSoftwareVersion"], URL: u.String()}, nil
	}
	return Release{}, errors.New("Sony's update list has no complete system software")
}

// SameVersion compares versions of different length: the list writes "4.9300"
// for the version that is called 4.93.
func SameVersion(a, b string) bool {
	return trimZeros(a) == trimZeros(b)
}

func trimZeros(v string) string {
	if !strings.Contains(v, ".") {
		return v
	}
	return strings.TrimRight(strings.TrimRight(v, "0"), ".")
}
