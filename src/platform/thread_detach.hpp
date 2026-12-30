// libnx lacks pthread_detach(), so the threads that libmpv detaches would keep
// their stacks after the app has gone. That memory belongs to the homebrew
// menu's process, and the next app started from there crashes when it uses it.
#pragma once

namespace pp {

// Waits for all detached threads and frees them. Call after destroying mpv.
void joinDetachedThreads();
// Logs memory that the next app would be unable to use, and returns how many
// blocks there are. Call last of all.
int reportLockedMemory();

} // namespace pp
