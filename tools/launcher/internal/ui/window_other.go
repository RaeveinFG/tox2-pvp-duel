//go:build !windows

package ui

// ShowWindow has no window to show on this system.
func ShowWindow(Window) (int, error) { return Closed, ErrNoWindow }
