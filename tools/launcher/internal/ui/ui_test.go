package ui

import (
	"bufio"
	"bytes"
	"strings"
	"testing"
	"time"
)

func TestConfirm(t *testing.T) {
	for _, tc := range []struct {
		input string
		want  bool
	}{
		{"y\n", true},
		{"Y\n", true},
		{"yes\r\n", true},
		{" YES \n", true},
		{"n\n", false},
		{"\n", false},
		{"maybe\n", false},
		{"y", true}, // the last line may lack a newline
	} {
		oldIn, oldOut := stdin, stdout
		var out bytes.Buffer
		stdin, stdout = bufio.NewReader(strings.NewReader(tc.input)), &out
		got, err := Confirm("Continue?")
		stdin, stdout = oldIn, oldOut
		if err != nil || got != tc.want {
			t.Errorf("input %q: got (%v, %v), want %v", tc.input, got, err, tc.want)
		}
		if !strings.Contains(out.String(), "Continue?") {
			t.Errorf("input %q: question not printed: %q", tc.input, out.String())
		}
	}

	t.Run("end of input is an error", func(t *testing.T) {
		oldIn, oldOut := stdin, stdout
		defer func() { stdin, stdout = oldIn, oldOut }()
		stdin, stdout = bufio.NewReader(strings.NewReader("")), &bytes.Buffer{}
		if got, err := Confirm("Continue?"); got || err == nil {
			t.Errorf("got (%v, %v), want (false, error)", got, err)
		}
	})
}

func TestProgressPlain(t *testing.T) {
	var out bytes.Buffer
	p := newConsoleProgress(&out, false, time.Now)
	p.Step("Download")
	for done := int64(0); done <= 100; done++ {
		p.Bytes(done, 100)
	}
	p.Warn("slow")
	p.Done()

	text := out.String()
	if strings.Contains(text, "\r") {
		t.Errorf("plain output has carriage returns: %q", text)
	}
	lines := strings.Split(strings.TrimRight(text, "\n"), "\n")
	// heading, bands 0..10 (11 lines), warning, done
	if len(lines) != 14 {
		t.Fatalf("got %d lines, want 14:\n%s", len(lines), text)
	}
	if lines[0] != "Download" || !strings.HasSuffix(lines[11], "(100 %)") ||
		lines[12] != "warning: slow" || !strings.HasPrefix(lines[13], "  done in ") {
		t.Errorf("unexpected output:\n%s", text)
	}
}

func TestProgressPlainSecondTransferInSameStep(t *testing.T) {
	var out bytes.Buffer
	p := newConsoleProgress(&out, false, time.Now)
	p.Step("Hash")
	p.Bytes(0, 100)
	p.Bytes(100, 100)
	p.Bytes(0, 50)
	p.Bytes(50, 50)
	if got := strings.Count(out.String(), "(100 %)"); got != 2 {
		t.Errorf("got %d completed transfers, want 2:\n%s", got, out.String())
	}
}

func TestProgressRateIsPerTransfer(t *testing.T) {
	var out bytes.Buffer
	now := time.Unix(1000, 0)
	p := newConsoleProgress(&out, false, func() time.Time { return now })
	p.Step("Download")
	now = now.Add(10 * time.Second)
	p.Bytes(100<<20, 100<<20)
	now = now.Add(time.Second)
	p.Bytes(0, 50<<20) // a second transfer starts here
	now = now.Add(time.Second)
	p.Bytes(10<<20, 50<<20)
	if !strings.Contains(out.String(), "10.0 MiB/s") {
		t.Errorf("rate of the second transfer is not measured from its own start:\n%s", out.String())
	}
}

func TestProgressPlainUnknownTotal(t *testing.T) {
	var out bytes.Buffer
	p := newConsoleProgress(&out, false, time.Now)
	p.Step("Download")
	for done := int64(0); done <= 350<<20; done += 10 << 20 {
		p.Bytes(done, 0)
	}
	// The step name, then lines at 0, 100, 200 and 300 MiB.
	if got := strings.Count(out.String(), "\n"); got != 5 {
		t.Errorf("got %d lines, want 5:\n%s", got, out.String())
	}
}

func TestProgressConsoleUpdatesOneLine(t *testing.T) {
	var out bytes.Buffer
	now := time.Unix(1000, 0)
	p := newConsoleProgress(&out, true, func() time.Time { return now })
	p.Step("Build")
	p.Count(1, 10)
	now = now.Add(10 * time.Millisecond)
	p.Count(2, 10) // inside the redraw interval: skipped
	now = now.Add(time.Second)
	p.Count(5, 10)
	p.Count(10, 10) // the final value is always drawn
	p.Warn("careful")
	p.Done()

	text := out.String()
	if strings.Contains(text, "2/10") {
		t.Errorf("a redraw inside the interval was not skipped: %q", text)
	}
	for _, want := range []string{"\r  1/10 (10 %)", "\r  5/10 (50 %)", "\r  10/10 (100 %)\nwarning: careful\n"} {
		if !strings.Contains(text, want) {
			t.Errorf("output lacks %q: %q", want, text)
		}
	}
}

func TestProgressConsoleErasesLongerLine(t *testing.T) {
	var out bytes.Buffer
	now := time.Unix(1000, 0)
	p := newConsoleProgress(&out, true, func() time.Time { return now })
	p.Step("Download")
	p.Bytes(1024*1024, 0) // unknown total; the next line is shorter
	now = now.Add(time.Second)
	p.Bytes(0, 0)
	segments := strings.Split(out.String(), "\r")
	first, second := segments[1], segments[2]
	if len(second) < len(first) {
		t.Errorf("second line %q does not cover the first %q", second, first)
	}
}

func TestFormatSize(t *testing.T) {
	for _, tc := range []struct {
		n    int64
		want string
	}{
		{0, "0 B"},
		{1023, "1023 B"},
		{1024, "1.0 KiB"},
		{301 * 1024 * 1024, "301.0 MiB"},
		{1536 * 1024 * 1024, "1.5 GiB"},
	} {
		if got := formatSize(tc.n); got != tc.want {
			t.Errorf("formatSize(%d) = %q, want %q", tc.n, got, tc.want)
		}
	}
}
