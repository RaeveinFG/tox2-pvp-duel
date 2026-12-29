package ui

import (
	"encoding/binary"
	"fmt"
	"os"
	"runtime"
	"strings"
	"sync"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

// The window is a task dialog. It only exists in version 6 of the common
// controls, which a program gets by naming it in a manifest. A manifest inside
// the program would need a resource compiler in every build, so it is given to
// Windows at run time, for the thread that shows the window.
const commonControls6 = `<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
<dependency><dependentAssembly>
<assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0"
 processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
</dependentAssembly></dependency>
</assembly>
`

const (
	tdfEnableHyperlinks  = 0x0001
	tdfAllowCancellation = 0x0008
	tdfSizeToContent     = 0x01000000

	tdnCreated          = 0
	tdnHyperlinkClicked = 3

	idCancel    = 2
	firstButton = 100 // above the numbers of the standard buttons

	taskDialogConfigSize = 160 // TASKDIALOGCONFIG has no padding
	taskDialogButtonSize = 12  // TASKDIALOG_BUTTON neither
)

var (
	kernel32                = windows.NewLazySystemDLL("kernel32.dll")
	procCreateActCtx        = kernel32.NewProc("CreateActCtxW")
	procActivateActCtx      = kernel32.NewProc("ActivateActCtx")
	procDeactivateActCtx    = kernel32.NewProc("DeactivateActCtx")
	procReleaseActCtx       = kernel32.NewProc("ReleaseActCtx")
	procSetForegroundWindow = windows.NewLazySystemDLL("user32.dll").NewProc("SetForegroundWindow")

	// windowCreated is called with the handle of each new window. Tests replace
	// it to look at the window and to press its buttons.
	windowCreated = func(hwnd uintptr) { procSetForegroundWindow.Call(hwnd) }

	taskDialogCallback = sync.OnceValue(func() uintptr { return syscall.NewCallback(onTaskDialog) })
)

// actCtx is ACTCTXW.
type actCtx struct {
	size, flags       uint32
	source            *uint16
	arch, lang        uint16
	assemblyDir, name *uint16
	application       *uint16
	module            uintptr
}

func onTaskDialog(hwnd, msg, _, lparam, _ uintptr) uintptr {
	switch msg {
	case tdnCreated:
		windowCreated(hwnd)
	case tdnHyperlinkClicked:
		openLink(lparam)
	}
	return 0
}

// openLink opens the address a clicked link holds in the player's browser.
func openLink(address uintptr) {
	// lparam is a pointer Windows owns for the length of the call.
	link := *(**uint16)(unsafe.Pointer(&address))
	if !strings.HasPrefix(windows.UTF16PtrToString(link), "https://") {
		return
	}
	open, err := windows.UTF16PtrFromString("open")
	if err == nil {
		_ = windows.ShellExecute(0, open, link, nil, nil, windows.SW_SHOWNORMAL)
	}
}

// ShowWindow shows w until the player has answered it, and returns the number
// of the button that was pressed, or Closed.
func ShowWindow(w Window) (int, error) {
	type result struct {
		button int
		err    error
	}
	done := make(chan result, 1)
	go func() {
		// The manifest and the window belong to one thread.
		runtime.LockOSThread()
		defer runtime.UnlockOSThread()
		button, err := showTaskDialog(w)
		done <- result{button, err}
	}()
	r := <-done
	return r.button, r.err
}

func showTaskDialog(w Window) (int, error) {
	unavailable := func(what string, err error) (int, error) {
		return Closed, fmt.Errorf("%w: %s: %w", ErrNoWindow, what, err)
	}
	leave, err := enterCommonControls6()
	if err != nil {
		return unavailable("manifest", err)
	}
	defer leave()
	dll, err := windows.LoadLibraryEx("comctl32.dll", 0, 0)
	if err != nil {
		return unavailable("comctl32.dll", err)
	}
	defer windows.FreeLibrary(dll)
	proc, err := windows.GetProcAddress(dll, "TaskDialogIndirect")
	if err != nil {
		return unavailable("TaskDialogIndirect", err)
	}

	var pin runtime.Pinner
	defer pin.Unpin()
	text := func(s string) (uint64, error) {
		p, err := windows.UTF16PtrFromString(s)
		if err != nil {
			return 0, err
		}
		pin.Pin(p)
		return uint64(uintptr(unsafe.Pointer(p))), nil
	}
	buttons := make([]byte, 0, len(w.Buttons)*taskDialogButtonSize+1)
	for i, label := range w.Buttons {
		p, err := text(label)
		if err != nil {
			return Closed, err
		}
		buttons = binary.LittleEndian.AppendUint32(buttons, uint32(firstButton+i))
		buttons = binary.LittleEndian.AppendUint64(buttons, p)
	}
	title, err1 := text(w.Title)
	heading, err2 := text(w.Heading)
	content, err3 := text(escapeAmpersands(w.Text))
	for _, err := range []error{err1, err2, err3} {
		if err != nil {
			return Closed, err
		}
	}
	buttonsPtr := unsafe.SliceData(buttons[:cap(buttons)])
	pin.Pin(buttonsPtr)

	c := make([]byte, 0, taskDialogConfigSize)
	u32 := func(v uint32) { c = binary.LittleEndian.AppendUint32(c, v) }
	u64 := func(v uint64) { c = binary.LittleEndian.AppendUint64(c, v) }
	u32(taskDialogConfigSize)
	u64(0) // owner: none, because a console window cannot be disabled by its dialogs
	u64(0) // module
	u32(tdfEnableHyperlinks | tdfAllowCancellation | tdfSizeToContent)
	u32(0) // standard buttons
	u64(title)
	u64(0) // icon
	u64(heading)
	u64(content)
	u32(uint32(len(w.Buttons)))
	u64(uint64(uintptr(unsafe.Pointer(buttonsPtr))))
	u32(firstButton)
	u32(0) // radio buttons
	u64(0)
	u32(0)
	for range 6 { // check box, expanded part and footer
		u64(0)
	}
	u64(uint64(taskDialogCallback()))
	u64(0)
	u32(0) // width: chosen by Windows
	if len(c) != taskDialogConfigSize {
		return Closed, fmt.Errorf("TASKDIALOGCONFIG has %d bytes", len(c))
	}

	// The callback runs Go code, which may move this goroutine's stack while
	// Windows still holds the pointers. Pinned memory stays where it is.
	pressed := new(int32)
	pin.Pin(pressed)
	pin.Pin(&c[0])
	hr, _, _ := syscall.SyscallN(proc, uintptr(unsafe.Pointer(&c[0])), uintptr(unsafe.Pointer(pressed)), 0, 0)
	if failed(hr) {
		return unavailable("", hresultError("TaskDialogIndirect", hr))
	}
	if i := int(*pressed) - firstButton; i >= 0 && i < len(w.Buttons) {
		return i, nil
	}
	return Closed, nil
}

// escapeAmpersands keeps an "&" in a folder's name visible. The control that
// shows text with links would underline the letter after it instead.
func escapeAmpersands(text string) string {
	if !strings.Contains(text, "<a ") {
		return text
	}
	return strings.ReplaceAll(text, "&", "&&")
}

// enterCommonControls6 makes the calling thread load version 6 of the common
// controls until the returned function runs.
func enterCommonControls6() (leave func(), err error) {
	f, err := os.CreateTemp("", "tox2-*.manifest")
	if err != nil {
		return nil, err
	}
	// Windows has read the file when CreateActCtx returns.
	defer os.Remove(f.Name())
	_, err = f.WriteString(commonControls6)
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return nil, err
	}
	source, err := windows.UTF16PtrFromString(f.Name())
	if err != nil {
		return nil, err
	}
	ctx := actCtx{source: source}
	ctx.size = uint32(unsafe.Sizeof(ctx))
	handle, _, callErr := procCreateActCtx.Call(uintptr(unsafe.Pointer(&ctx)))
	if handle == ^uintptr(0) {
		return nil, fmt.Errorf("CreateActCtx: %w", callErr)
	}
	var cookie uintptr
	if ok, _, callErr := procActivateActCtx.Call(handle, uintptr(unsafe.Pointer(&cookie))); ok == 0 {
		procReleaseActCtx.Call(handle)
		return nil, fmt.Errorf("ActivateActCtx: %w", callErr)
	}
	return func() {
		procDeactivateActCtx.Call(0, cookie)
		procReleaseActCtx.Call(handle)
	}, nil
}
