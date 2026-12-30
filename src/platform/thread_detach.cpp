// SPDX-License-Identifier: GPL-3.0-only
#include "thread_detach.hpp"

#ifdef __SWITCH__
#include <switch.h>
#include <sys/iosupport.h>

#include <cstdio>

namespace {

Mutex mutex;
__pthread_t *detached[128];
size_t count = 0;

// libnx's __pthread_t begins with its Thread, and that with the handle.
bool ended(__pthread_t *thread, u64 timeout) {
    return R_SUCCEEDED(waitSingleHandle(*reinterpret_cast<const Handle *>(thread), timeout));
}

} // namespace

// pthread_detach() calls this if it exists. The thread is usually the caller,
// so it can only be freed later: here, or in joinDetachedThreads().
extern "C" int __syscall_thread_detach(__pthread_t *thread) {
    mutexLock(&mutex);
    for (size_t i = 0; i < count;) {
        if (ended(detached[i], 0)) {
            __syscall_thread_join(detached[i]);
            detached[i] = detached[--count];
        } else {
            ++i;
        }
    }
    const bool room = count < sizeof detached / sizeof *detached;
    if (room) detached[count++] = thread;
    mutexUnlock(&mutex);
    if (!room) std::fprintf(stderr, "threads: too many detached\n");
    return 0;
}

namespace pp {

void joinDetachedThreads() {
    mutexLock(&mutex);
    size_t freed = 0;
    for (size_t i = 0; i < count; ++i)
        if (ended(detached[i], 1'000'000'000)) {
            __syscall_thread_join(detached[i]);
            ++freed;
        }
    std::fprintf(stderr, "exit: freed %zu of %zu detached threads\n", freed, count);
    count = 0;
    mutexUnlock(&mutex);
}

int reportLockedMemory() {
    u64 start = 0, size = 0;
    if (R_FAILED(svcGetInfo(&start, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0)))
        return 0;
    size_t blocks = 0, bytes = 0;
    for (u64 at = start; at < start + size;) {
        MemoryInfo info{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, at)) || !info.size) break;
        if (info.type == MemType_Heap && info.perm != Perm_Rw) {
            if (++blocks <= 20)
                std::fprintf(stderr, "exit: locked memory at 0x%lx, 0x%lx bytes, perm %u attr %u\n",
                             (unsigned long)info.addr, (unsigned long)info.size, info.perm, info.attr);
            bytes += info.size;
        }
        at = info.addr + info.size;
    }
    std::fprintf(stderr, "exit: %zu locked blocks, %zu KB\n", blocks, bytes / 1024);
    return int(blocks);
}

} // namespace pp
#endif
