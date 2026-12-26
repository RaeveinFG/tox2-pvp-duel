#pragma once

namespace tox2 {

// Starts the program once more with the same command line and ends this run. The new one waits for the end of this one
// before it opens a file. Comes back, with false, only when the new one could not be started; then nothing has changed.
bool restartProgram();

// First thing in main(): waits for the run that started this one through restartProgram(), if there is one.
void waitForEarlierRun();

}  // namespace tox2
