package locate

import (
	"context"
	"os"
	"testing"
	"time"
)

// TestLiveFind looks through this PC. Set TOX2_LIVE_LOCATE=1 to run it.
func TestLiveFind(t *testing.T) {
	if os.Getenv("TOX2_LIVE_LOCATE") == "" {
		t.Skip("set TOX2_LIVE_LOCATE=1 to look through this PC")
	}
	ctx, cancel := context.WithTimeout(t.Context(), time.Minute)
	defer cancel()
	start := time.Now()
	for _, c := range Find(ctx, UsualPlaces()) {
		t.Logf("%s %s", c.TitleID, c.Path)
	}
	t.Logf("took %v", time.Since(start))
}
