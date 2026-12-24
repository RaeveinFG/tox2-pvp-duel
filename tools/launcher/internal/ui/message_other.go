//go:build !windows

package ui

// AskInWindow has no window to ask in on this system, which counts as a no.
func AskInWindow(title, text string) bool { return false }

// TellInWindow has no window to show the message in on this system.
func TellInWindow(title, text string) {}
