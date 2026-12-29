package firmware

import (
	"strings"
	"testing"
)

// realList has the shape of Sony's list; the folder name is shortened.
const realList = "# US\r\n" +
	"Dest=84;CompatibleSystemSoftwareVersion=4.9300-;\r\n" +
	"Dest=84;IncrementalUpdateVersion=00010b72-00010b72;ImageVersion=00010b94;SystemSoftwareVersion=4.9300;" +
	"CDN=http://dus01.ps3.update.playstation.net/update/ps3/image/us/2026_0318_a2b6/PS3PATCH.PUP;CDN_Timeout=30;\r\n" +
	"Dest=84;ImageVersion=00010b94;SystemSoftwareVersion=4.9300;" +
	"CDN=http://dus01.ps3.update.playstation.net/update/ps3/image/us/2026_0318_a2b6/PS3UPDAT.PUP;CDN_Timeout=30;\r\n"

func TestParseList(t *testing.T) {
	got, err := parseList(realList)
	if err != nil {
		t.Fatal(err)
	}
	want := Release{"4.9300", "http://dus01.ps3.update.playstation.net/update/ps3/image/us/2026_0318_a2b6/PS3UPDAT.PUP"}
	if got != want {
		t.Errorf("got %+v, want %+v", got, want)
	}
}

func TestParseListRefuses(t *testing.T) {
	for name, list := range map[string]string{
		"empty":           "",
		"a web page":      "<html><body>Sign in to the hotel network</body></html>",
		"another host":    strings.ReplaceAll(realList, "ps3.update.playstation.net", "example.invalid"),
		"a similar host":  strings.ReplaceAll(realList, "dus01.ps3.update.playstation.net", "ps3.update.playstation.net.example.invalid"),
		"another scheme":  strings.ReplaceAll(realList, "CDN=http:", "CDN=file:"),
		"only the patch":  strings.ReplaceAll(realList, "PS3UPDAT.PUP", "PS3PATCH.PUP"),
		"without version": strings.ReplaceAll(realList, "SystemSoftwareVersion=4.9300", "Other=1"),
	} {
		if got, err := parseList(list); err == nil {
			t.Errorf("%s: accepted as %+v", name, got)
		}
	}
}

func TestSameVersion(t *testing.T) {
	for _, c := range []struct {
		a, b string
		want bool
	}{
		{"4.9300", "4.93", true}, {"4.9000", "4.90", true}, {"4.9400", "4.93", false},
		{"4.9310", "4.93", false}, {"", "4.93", false}, {"5.0000", "5.00", true}, {"50", "5", false},
	} {
		if got := SameVersion(c.a, c.b); got != c.want {
			t.Errorf("SameVersion(%q, %q) = %v", c.a, c.b, got)
		}
	}
}
