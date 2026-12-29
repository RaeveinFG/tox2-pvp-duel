package ui

import "errors"

// ErrNoWindow is returned when the system cannot show a window with buttons.
// The caller asks on the console instead.
var ErrNoWindow = errors.New("no window can be shown")

// Window is a question or a message in a window of its own.
type Window struct {
	Title   string // the window's title bar
	Heading string // one short sentence, in large letters
	// Text may hold links as <a href="https://...">words</a>. They open in the
	// player's browser.
	Text    string
	Buttons []string // from left to right; the first one is the default
}

// Closed is what ShowWindow returns when the player closes the window without
// pressing one of its buttons.
const Closed = -1
