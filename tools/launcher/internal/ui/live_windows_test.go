package ui

import (
	"image"
	"image/color"
	"image/png"
	"os"
	"path/filepath"
	"testing"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

// The live tests open real windows, transparent and without taking the keyboard. Set TOX2_LIVE_WINDOW to a folder to run them; pictures of the
// windows are written there.
func liveFolder(t *testing.T) string {
	dir := os.Getenv("TOX2_LIVE_WINDOW")
	if dir == "" {
		t.Skip("set TOX2_LIVE_WINDOW to a folder for the pictures")
	}
	return dir
}

var (
	user32          = windows.NewLazySystemDLL("user32.dll")
	gdi32           = windows.NewLazySystemDLL("gdi32.dll")
	procPostMessage = user32.NewProc("PostMessageW")
)

// hide makes a window fully transparent, also for the mouse. Outside the
// screen it would not be drawn, and its picture would be empty.
func hide(hwnd uintptr) {
	const (
		exStyle            = -20
		layeredTransparent = 0x00080000 | 0x00000020
		byAlpha            = 2
	)
	index := exStyle
	style, _, _ := user32.NewProc("GetWindowLongPtrW").Call(hwnd, uintptr(index))
	user32.NewProc("SetWindowLongPtrW").Call(hwnd, uintptr(index), style|layeredTransparent)
	user32.NewProc("SetLayeredWindowAttributes").Call(hwnd, 0, 0, byAlpha)
}

// picture writes what a window shows into a PNG file.
func picture(t *testing.T, hwnd uintptr, file string) {
	var r struct{ left, top, right, bottom int32 }
	user32.NewProc("GetWindowRect").Call(hwnd, uintptr(unsafe.Pointer(&r)))
	w, h := int(r.right-r.left), int(r.bottom-r.top)
	screen, _, _ := user32.NewProc("GetDC").Call(0)
	defer user32.NewProc("ReleaseDC").Call(0, screen)
	dc, _, _ := gdi32.NewProc("CreateCompatibleDC").Call(screen)
	defer gdi32.NewProc("DeleteDC").Call(dc)
	bmp, _, _ := gdi32.NewProc("CreateCompatibleBitmap").Call(screen, uintptr(w), uintptr(h))
	defer gdi32.NewProc("DeleteObject").Call(bmp)
	gdi32.NewProc("SelectObject").Call(dc, bmp)
	// Windows keeps the finished picture of every window. PrintWindow would
	// leave out the text with links.
	from, _, _ := user32.NewProc("GetWindowDC").Call(hwnd)
	defer user32.NewProc("ReleaseDC").Call(hwnd, from)
	const srcCopy = 0x00CC0020
	gdi32.NewProc("BitBlt").Call(dc, 0, 0, uintptr(w), uintptr(h), from, 0, 0, srcCopy)
	head := struct {
		size                 uint32
		w, h                 int32
		planes, bits         uint16
		compression, imgSize uint32
		rest                 [4]uint32
	}{size: 40, w: int32(w), h: int32(-h), planes: 1, bits: 32}
	pix := make([]byte, w*h*4)
	gdi32.NewProc("GetDIBits").Call(dc, bmp, 0, uintptr(h), uintptr(unsafe.Pointer(&pix[0])), uintptr(unsafe.Pointer(&head)), 0)
	img := image.NewRGBA(image.Rect(0, 0, w, h))
	for i := range w * h {
		img.Set(i%w, i/w, color.RGBA{pix[4*i+2], pix[4*i+1], pix[4*i], 255})
	}
	out, err := os.Create(file)
	if err != nil {
		t.Error(err)
		return
	}
	defer out.Close()
	if err := png.Encode(out, img); err != nil {
		t.Error(err)
	}
}

func TestLiveWindow(t *testing.T) {
	dir := liveFolder(t)
	const clickButton = 0x0400 + 102 // TDM_CLICK_BUTTON
	old := windowCreated
	defer func() { windowCreated = old }()
	w := Window{
		Title:   "Xillia 2 Versus",
		Heading: "Found your copy. Build the game now?",
		Text: "Your copy: D:\\Games & more\\Tales of Xillia 2.iso\n\n" +
			"Licences: <a href=\"https://example.invalid/\">LunarG Vulkan SDK</a>.",
		Buttons: []string{"Accept and build", "Use another copy", "Cancel"},
	}
	for _, press := range []int{0, 1, 2, Closed} {
		windowCreated = func(hwnd uintptr) {
			hide(hwnd)
			go func() {
				time.Sleep(700 * time.Millisecond)
				if press == 0 {
					picture(t, hwnd, filepath.Join(dir, "window.png"))
				}
				id := idCancel
				if press != Closed {
					id = firstButton + press
				}
				procPostMessage.Call(hwnd, clickButton, uintptr(id), 0)
			}()
		}
		got, err := ShowWindow(w)
		if err != nil || got != press {
			t.Errorf("pressed %d: got %d, %v", press, got, err)
		}
	}
}

// typeInDialog waits for the file dialog with this title and enters each path
// as a player would: into the name field, then the button. "" cancels.
func typeInDialog(t *testing.T, title, pictureFile string, paths ...string) {
	const (
		wmSetText, wmCommand  = 0x000C, 0x0111
		idOK, idNameBox       = 1, 0x047C
		dialogClass, waitStep = "#32770", 50 * time.Millisecond
	)
	class, _ := windows.UTF16PtrFromString(dialogClass)
	name, _ := windows.UTF16PtrFromString(title)
	var hwnd uintptr
	for i := 0; hwnd == 0 && i < 100; i++ {
		time.Sleep(waitStep)
		hwnd, _, _ = user32.NewProc("FindWindowW").Call(uintptr(unsafe.Pointer(class)), uintptr(unsafe.Pointer(name)))
	}
	if hwnd == 0 {
		t.Error("the dialog did not open")
		return
	}
	hide(hwnd)
	time.Sleep(time.Second)
	if pictureFile != "" {
		picture(t, hwnd, pictureFile)
	}
	for _, p := range paths {
		if p == "" {
			procPostMessage.Call(hwnd, wmCommand, idCancel, 0)
			return
		}
		text, _ := windows.UTF16PtrFromString(p)
		box, _, _ := user32.NewProc("GetDlgItem").Call(hwnd, idNameBox)
		user32.NewProc("SendMessageW").Call(box, wmSetText, 0, uintptr(unsafe.Pointer(text)))
		procPostMessage.Call(hwnd, wmCommand, idOK, 0)
		time.Sleep(700 * time.Millisecond)
	}
}

func TestLivePickCopy(t *testing.T) {
	dir := liveFolder(t)
	tmp := t.TempDir()
	disc := filepath.Join(tmp, "\u30b2\u30fc\u30e0 & more", "disc")
	other := filepath.Join(tmp, "other")
	image := filepath.Join(other, "game.iso")
	for _, d := range []string{filepath.Join(disc, "PS3_GAME"), other} {
		if err := os.MkdirAll(d, 0o777); err != nil {
			t.Fatal(err)
		}
	}
	if err := os.WriteFile(image, []byte("iso"), 0o666); err != nil {
		t.Fatal(err)
	}
	isDisc := func(folder string) bool {
		t.Logf("opened %s", folder)
		_, err := os.Stat(filepath.Join(folder, "PS3_GAME"))
		return err == nil
	}
	const title = "Pick your copy (test)"
	for _, c := range []struct {
		name, want string
		enter      []string
	}{
		{"folder", disc, []string{filepath.Dir(disc), disc}},
		{"image", image, []string{other, image}},
		{"cancel", "", []string{other, ""}},
	} {
		t.Run(c.name, func(t *testing.T) {
			shot := ""
			if c.name == "folder" {
				shot = filepath.Join(dir, "pick.png")
			}
			done := make(chan struct{})
			go func() { defer close(done); typeInDialog(t, title, shot, c.enter...) }()
			got, err := PickCopy(title, isDisc)
			<-done
			if got != c.want || (err != nil) != (c.want == "") {
				t.Errorf("got %q, %v, want %q", got, err, c.want)
			}
		})
	}
}
