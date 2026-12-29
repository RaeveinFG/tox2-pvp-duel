//go:build !windows

package locate

// UsualPlaces has no places on a system the launcher does not build on yet.
func UsualPlaces() []Place { return nil }

// Downloads is not known on this system.
func Downloads() string { return "" }
