package ui

import "golang.org/x/sys/windows"

func message(title, text string, flags uint32) int32 {
	t, err := windows.UTF16PtrFromString(title)
	if err != nil {
		return 0
	}
	m, err := windows.UTF16PtrFromString(text)
	if err != nil {
		return 0
	}
	answer, _ := windows.MessageBox(0, m, t, flags|windows.MB_SETFOREGROUND)
	return answer
}

// AskInWindow puts a yes/no question in a window of its own, for a run whose console the player does not see.
func AskInWindow(title, text string) bool {
	const idYes = 6
	return message(title, text, windows.MB_YESNO|windows.MB_ICONQUESTION) == idYes
}

// TellInWindow shows a message in a window of its own and waits until it is closed.
func TellInWindow(title, text string) { message(title, text, windows.MB_OK|windows.MB_ICONINFORMATION) }
