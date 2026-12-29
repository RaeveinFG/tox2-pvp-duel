package ui

import (
	"runtime"
	"sync"
	"syscall"
	"unsafe"

	"golang.org/x/sys/windows"
)

// The file dialog can pick a file or a folder, but not either of them. So it
// is opened for files, and folderWatch looks at the folders the player walks
// through: opening the right one is the same as picking it.

// eventSink is a COM object with the methods of IFileDialogEvents. Windows
// calls them through the vtable that its first word points to.
type eventSink struct {
	vtable *[10]uintptr
	watch  *folderWatch
}

type folderWatch struct {
	take   func(folder string) bool
	opened bool   // the folder the dialog starts in has been seen
	taken  string // the folder that take accepted
}

var iidFileDialogEvents = windows.GUID{
	Data1: 0x973510DB, Data2: 0x7D7F, Data3: 0x452B,
	Data4: [8]byte{0x89, 0x75, 0x74, 0xA8, 0x58, 0x28, 0xD3, 0x54},
}

var iidUnknown = windows.GUID{Data4: [8]byte{0xC0, 0, 0, 0, 0, 0, 0, 0x46}}

const (
	sOK          = 0
	eNoInterface = 0x80004002
	eNotImpl     = 0x80004001
	ePointer     = 0x80004003
)

// sinkMethods is the vtable of eventSink. The memory of a callback is never
// given back, so there is one table for all dialogs.
var sinkMethods = sync.OnceValue(func() *[10]uintptr {
	// The sink lives as long as the dialog, so the count of its users is not kept.
	count := syscall.NewCallback(func(uintptr) uintptr { return 1 })
	notImplemented2 := syscall.NewCallback(func(_, _ uintptr) uintptr { return eNotImpl })
	notImplemented3 := syscall.NewCallback(func(_, _, _ uintptr) uintptr { return eNotImpl })
	notImplemented4 := syscall.NewCallback(func(_, _, _, _ uintptr) uintptr { return eNotImpl })
	return &[10]uintptr{
		syscall.NewCallback(sinkQueryInterface),
		count,                                   // AddRef
		count,                                   // Release
		notImplemented2,                         // OnFileOk
		notImplemented3,                         // OnFolderChanging
		syscall.NewCallback(sinkOnFolderChange), // OnFolderChange
		notImplemented2,                         // OnSelectionChange
		notImplemented4,                         // OnShareViolation
		notImplemented2,                         // OnTypeChange
		notImplemented4,                         // OnOverwrite
	}
})

func sinkQueryInterface(this *eventSink, iid *windows.GUID, out **eventSink) uintptr {
	if iid == nil || out == nil {
		return ePointer
	}
	if *iid != iidFileDialogEvents && *iid != iidUnknown {
		*out = nil
		return eNoInterface
	}
	*out = this
	return sOK
}

func sinkOnFolderChange(this *eventSink, dialog unsafe.Pointer) uintptr {
	w := this.watch
	if !w.opened {
		// The dialog starts where the player was last time. That is not a choice.
		w.opened = true
		return sOK
	}
	dlg := comObject{dialog}
	item := new(unsafe.Pointer)
	hr, _, _ := syscall.SyscallN(dlg.method(vtGetFolder), uintptr(dlg.p), uintptr(unsafe.Pointer(item)))
	if failed(hr) {
		return sOK
	}
	folder := comObject{*item}
	defer folder.release()
	// A place without a path, such as "This PC", cannot be the answer.
	if path, err := itemPath(folder); err == nil && w.taken == "" && w.take(path) {
		w.taken = path
		syscall.SyscallN(dlg.method(vtClose), uintptr(dlg.p), sOK)
	}
	return sOK
}

// start makes dlg tell w about the folders the player opens, until stop.
func (w *folderWatch) start(dlg comObject) (stop func(), err error) {
	sink := &eventSink{sinkMethods(), w}
	var pin runtime.Pinner
	pin.Pin(sink)
	pin.Pin(sink.vtable)
	pin.Pin(w)
	cookie := new(uint32)
	pin.Pin(cookie) // Advise calls back, which may move this goroutine's stack
	hr, _, _ := syscall.SyscallN(dlg.method(vtAdvise), uintptr(dlg.p), uintptr(unsafe.Pointer(sink)),
		uintptr(unsafe.Pointer(cookie)))
	if failed(hr) {
		pin.Unpin()
		return nil, hresultError("Advise", hr)
	}
	return func() {
		syscall.SyscallN(dlg.method(vtUnadvise), uintptr(dlg.p), uintptr(*cookie))
		pin.Unpin()
	}, nil
}
