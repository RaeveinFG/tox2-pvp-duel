//go:build !windows

package ui

func platformPickFile(title string, filter [][2]string) (string, error) { return "", ErrNoDialog }

func platformPickFileOr(title string, filter [][2]string, take func(folder string) bool) (string, error) {
	return "", ErrNoDialog
}
