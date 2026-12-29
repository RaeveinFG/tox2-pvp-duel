package fetch

import (
	"errors"
	"io/fs"
	"os"
	"runtime"
	"syscall"
	"time"
)

// How long Rename waits for another program to let go of a file, and how long it pauses between two tries.
var (
	renameWait  = 15 * time.Second
	renamePause = 100 * time.Millisecond
)

// Rename is os.Rename with patience. Windows refuses to rename a directory while any program has a file in it open,
// and a virus scanner opens files right after they are written. That lasts moments, so the rename is tried again
// until renameWait is over. Any other error is returned at once.
func Rename(from, to string) error {
	for end := time.Now().Add(renameWait); ; time.Sleep(renamePause) {
		err := os.Rename(from, to)
		if err == nil || !heldOpen(err) || time.Now().After(end) {
			return err
		}
	}
}

// heldOpen reports whether a rename failed in the way it does while somebody else has a file open.
func heldOpen(err error) bool {
	const sharingViolation = syscall.Errno(32) // ERROR_SHARING_VIOLATION; the number means something else elsewhere
	return runtime.GOOS == "windows" && (errors.Is(err, fs.ErrPermission) || errors.Is(err, sharingViolation))
}
