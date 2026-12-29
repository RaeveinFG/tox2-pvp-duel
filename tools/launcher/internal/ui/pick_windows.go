package ui

import (
	"fmt"
	"runtime"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

// The dialog is IFileOpenDialog, called through its vtable with no cgo. Method
// numbers count from the start of the vtable: IUnknown takes 0 to 2, then
// IModalWindow, IFileDialog and IShellItem follow in declaration order.
const (
	vtRelease = 2

	vtShow         = 3
	vtSetFileTypes = 4
	vtAdvise       = 7
	vtUnadvise     = 8
	vtSetOptions   = 9
	vtGetOptions   = 10
	vtGetFolder    = 13
	vtSetTitle     = 17
	vtGetResult    = 20
	vtClose        = 23

	vtGetDisplayName = 5 // IShellItem

	fosForceFileSystem = 0x40
	fosPathMustExist   = 0x800
	fosFileMustExist   = 0x1000

	sigdnFileSysPath = 0x80058000

	// HRESULT_FROM_WIN32(ERROR_CANCELLED), returned by Show when the player
	// closes the dialog.
	hresultCancelled = 0x800704C7
)

var (
	clsidFileOpenDialog = windows.GUID{
		Data1: 0xDC1C5A9C, Data2: 0xE88A, Data3: 0x4DDE,
		Data4: [8]byte{0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7},
	}
	iidFileOpenDialog = windows.GUID{
		Data1: 0xD57C7288, Data2: 0xD4AD, Data3: 0x4768,
		Data4: [8]byte{0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60},
	}

	procCoCreateInstance = windows.NewLazySystemDLL("ole32.dll").NewProc("CoCreateInstance")
	procGetConsoleWindow = windows.NewLazySystemDLL("kernel32.dll").NewProc("GetConsoleWindow")
)

// comdlgFilterSpec is COMDLG_FILTERSPEC.
type comdlgFilterSpec struct {
	name, spec *uint16
}

// comObject is a pointer to a COM object, whose first word points to its
// vtable.
type comObject struct{ p unsafe.Pointer }

func (o comObject) method(i int) uintptr {
	vtable := *(*unsafe.Pointer)(o.p)
	return *(*uintptr)(unsafe.Add(vtable, i*int(unsafe.Sizeof(uintptr(0)))))
}

func (o comObject) release() {
	syscall.SyscallN(o.method(vtRelease), uintptr(o.p))
}

func hresultError(what string, hr uintptr) error {
	return fmt.Errorf("%s failed: HRESULT 0x%08X", what, uint32(hr))
}

func failed(hr uintptr) bool { return int32(hr) < 0 }

func platformPickFile(title string, filter [][2]string) (string, error) {
	return showDialog(title, filter, nil)
}

func platformPickFileOr(title string, filter [][2]string, take func(folder string) bool) (string, error) {
	return showDialog(title, filter, take)
}

// showDialog runs the dialog on its own goroutine, pinned to one OS thread.
// COM apartments belong to a thread, and a dialog must be created, shown and
// released on the same one.
//
// take, when it is not nil, sees every folder the player opens in the dialog.
// When it returns true, that folder is the answer and the dialog closes.
func showDialog(title string, filter [][2]string, take func(folder string) bool) (string, error) {
	type result struct {
		path string
		err  error
	}
	done := make(chan result, 1)
	go func() {
		runtime.LockOSThread()
		defer runtime.UnlockOSThread()
		path, err := runDialog(title, filter, take)
		done <- result{path, err}
	}()
	r := <-done
	return r.path, r.err
}

func runDialog(title string, filter [][2]string, take func(folder string) bool) (string, error) {
	titlePtr, err := windows.UTF16PtrFromString(title)
	if err != nil {
		return "", err
	}
	specs := make([]comdlgFilterSpec, len(filter))
	for i, f := range filter {
		if specs[i].name, err = windows.UTF16PtrFromString(f[0]); err != nil {
			return "", err
		}
		if specs[i].spec, err = windows.UTF16PtrFromString(f[1]); err != nil {
			return "", err
		}
	}

	// S_FALSE (1) means COM was already initialised on this thread; it still
	// needs the matching CoUninitialize.
	if err := windows.CoInitializeEx(0, windows.COINIT_APARTMENTTHREADED); err != nil && err != syscall.Errno(1) {
		return "", fmt.Errorf("CoInitializeEx: %w", err)
	}
	defer windows.CoUninitialize()

	var obj unsafe.Pointer
	hr, _, _ := procCoCreateInstance.Call(
		uintptr(unsafe.Pointer(&clsidFileOpenDialog)), 0, windows.CLSCTX_INPROC_SERVER,
		uintptr(unsafe.Pointer(&iidFileOpenDialog)), uintptr(unsafe.Pointer(&obj)))
	if failed(hr) {
		return "", hresultError("CoCreateInstance(FileOpenDialog)", hr)
	}
	dlg := comObject{obj}
	defer dlg.release()

	var opts uint32
	if hr, _, _ := syscall.SyscallN(dlg.method(vtGetOptions), uintptr(dlg.p), uintptr(unsafe.Pointer(&opts))); failed(hr) {
		return "", hresultError("GetOptions", hr)
	}
	opts |= fosForceFileSystem | fosPathMustExist | fosFileMustExist
	if hr, _, _ := syscall.SyscallN(dlg.method(vtSetOptions), uintptr(dlg.p), uintptr(opts)); failed(hr) {
		return "", hresultError("SetOptions", hr)
	}
	if hr, _, _ := syscall.SyscallN(dlg.method(vtSetTitle), uintptr(dlg.p), uintptr(unsafe.Pointer(titlePtr))); failed(hr) {
		return "", hresultError("SetTitle", hr)
	}
	if len(specs) > 0 {
		hr, _, _ := syscall.SyscallN(dlg.method(vtSetFileTypes), uintptr(dlg.p), uintptr(len(specs)),
			uintptr(unsafe.Pointer(&specs[0])))
		if failed(hr) {
			return "", hresultError("SetFileTypes", hr)
		}
	}

	watch := &folderWatch{take: take}
	if take != nil {
		stop, err := watch.start(dlg)
		if err != nil {
			return "", err
		}
		defer stop()
	}

	// Owned by the console window, so a launcher started by double-click does
	// not open the dialog behind its own console. 0 (no console) is allowed.
	owner, _, _ := procGetConsoleWindow.Call()
	hr, _, _ = syscall.SyscallN(dlg.method(vtShow), uintptr(dlg.p), owner)
	// The dialog may keep reading the filter strings while it is open.
	runtime.KeepAlive(specs)
	if watch.taken != "" {
		return watch.taken, nil
	}
	if uint32(hr) == hresultCancelled {
		return "", ErrCancelled
	}
	if failed(hr) {
		return "", hresultError("Show", hr)
	}

	var itemPtr unsafe.Pointer
	if hr, _, _ := syscall.SyscallN(dlg.method(vtGetResult), uintptr(dlg.p), uintptr(unsafe.Pointer(&itemPtr))); failed(hr) {
		return "", hresultError("GetResult", hr)
	}
	item := comObject{itemPtr}
	defer item.release()

	return itemPath(item)
}

// itemPath returns the path of an IShellItem.
func itemPath(item comObject) (string, error) {
	var name *uint16
	hr, _, _ := syscall.SyscallN(item.method(vtGetDisplayName), uintptr(item.p), sigdnFileSysPath,
		uintptr(unsafe.Pointer(&name)))
	if failed(hr) {
		return "", hresultError("GetDisplayName", hr)
	}
	defer windows.CoTaskMemFree(unsafe.Pointer(name))
	return windows.UTF16PtrToString(name), nil
}
