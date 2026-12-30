// Adapted from Akira's source/app/crash_report.cpp and Arisa's Switch
// exception entry. Writes with FsWriteOption_Flush so a crash cannot leave the
// useful tail of the log in devoptab/stdio buffers.
// SPDX-License-Identifier: GPL-3.0-only
#include "crash_report.hpp"

#ifdef __SWITCH__
#include <switch.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <typeinfo>

extern "C" char __start__[];

namespace {

constexpr const char *crashPath = "/switch/nxflix/crash.txt";
constexpr const char *tracePath = "/switch/nxflix/trace.txt";
constexpr const char *oldTracePath = "/switch/nxflix/trace.prev.txt"; // the run before
std::atomic_flag writing;

void writeFile(const char *path, const char *text, size_t size, bool append) noexcept {
    FsFileSystem *sdmc = fsdevGetDeviceFileSystem("sdmc");
    if (!sdmc) return;
    if (!append) {
        fsFsDeleteFile(sdmc, path);
        fsFsCreateFile(sdmc, path, 0, 0);
    }
    FsFile file{};
    if (R_FAILED(fsFsOpenFile(sdmc, path, FsOpenMode_Write | FsOpenMode_Append, &file))) return;
    s64 offset = 0;
    if (append) fsFileGetSize(&file, &offset);
    fsFileWrite(&file, offset, text, size, FsWriteOption_Flush);
    fsFileClose(&file);
}

[[noreturn]] void onTerminate() {
    if (!writing.test_and_set()) {
        char text[1024];
        int size = std::snprintf(text, sizeof text, "NXFlix std::terminate\n");
        if (const auto current = std::current_exception()) {
            try {
                std::rethrow_exception(current);
            } catch (const std::exception &e) {
                size += std::snprintf(text + size, sizeof text - size_t(size),
                                      "exception %s: %s\n", typeid(e).name(), e.what());
            } catch (...) {
                size += std::snprintf(text + size, sizeof text - size_t(size), "non-standard exception\n");
            }
        }
        size += std::snprintf(text + size, sizeof text - size_t(size), "module %p pc %p frame %p\n",
                              __start__, __builtin_return_address(0), __builtin_frame_address(0));
        writeFile(crashPath, text, size_t(size) < sizeof text ? size_t(size) : sizeof text - 1, false);
    }
    std::abort();
}

} // namespace

extern "C" void personalPlayerCrashCpu(const ThreadExceptionDump *dump) {
    char text[4096];
    int size = std::snprintf(
        text, sizeof text,
        "NXFlix CPU exception\nmodule %p text offset pc 0x%llx\n"
        "desc 0x%x pc %p lr %p sp %p fp %p far %p esr 0x%x pstate 0x%x\n",
        __start__, (unsigned long long)(dump->pc.x - (u64)__start__), dump->error_desc,
        (void *)dump->pc.x, (void *)dump->lr.x, (void *)dump->sp.x, (void *)dump->fp.x,
        (void *)dump->far.x, dump->esr, dump->pstate);
    for (int i = 0; i < 28 && size < int(sizeof text); i += 2) {
        size += std::snprintf(text + size, sizeof text - size_t(size), "x%d %p x%d %p\n", i,
                              (void *)dump->cpu_gprs[i].x, i + 1, (void *)dump->cpu_gprs[i + 1].x);
    }
    std::snprintf(text + size, sizeof text - size_t(size), "x28 %p\n", (void *)dump->cpu_gprs[28].x);
    writeFile(crashPath, text, size_t(size) < sizeof text ? size_t(size) : sizeof text - 1, false);
}

// Keep the CPU exception on a separate stack. This follows Arisa's handler and
// also preserves libnx's special BKPT handling used by the runtime.
asm(R"(
  .pushsection .text.__libnx_exception_entry, "ax", %progbits
  .global __libnx_exception_entry
  .type __libnx_exception_entry, %function
  .balign 4
__libnx_exception_entry:
  cbz x1, 2f
  ldr w2, [x1, #0x6c]
  lsr w3, w2, #26
  cmp w3, #0x3c
  b.ne 1f
  and w3, w2, #0xffff
  mov w4, #0xa15a
  cmp w3, w4
  b.ne 1f
  ldr x3, [x1, #0x58]
  add x3, x3, #4
  str x3, [x1, #0x58]
  mov x3, #1
  str x3, [x1]
  mov w0, #0
  bl svcReturnFromException
  b .
1:
  adrp x2, nxflix_crash_dump
  add x2, x2, :lo12:nxflix_crash_dump
  str w0, [x2]
  str wzr, [x2, #0x4]
  str xzr, [x2, #0x8]
  ldp x3, x4, [x1, #0x00]
  stp x3, x4, [x2, #0x10]
  ldp x3, x4, [x1, #0x10]
  stp x3, x4, [x2, #0x20]
  ldp x3, x4, [x1, #0x20]
  stp x3, x4, [x2, #0x30]
  ldp x3, x4, [x1, #0x30]
  stp x3, x4, [x2, #0x40]
  ldr x3, [x1, #0x40]
  str x3, [x2, #0x50]
  str x9, [x2, #0x58]
  stp x10, x11, [x2, #0x60]
  stp x12, x13, [x2, #0x70]
  stp x14, x15, [x2, #0x80]
  stp x16, x17, [x2, #0x90]
  stp x18, x19, [x2, #0xa0]
  stp x20, x21, [x2, #0xb0]
  stp x22, x23, [x2, #0xc0]
  stp x24, x25, [x2, #0xd0]
  stp x26, x27, [x2, #0xe0]
  str x28, [x2, #0xf0]
  str x29, [x2, #0xf8]
  ldr x3, [x1, #0x48]
  str x3, [x2, #0x100]
  ldr x3, [x1, #0x50]
  str x3, [x2, #0x108]
  ldr x3, [x1, #0x58]
  str x3, [x2, #0x110]
  str xzr, [x2, #0x118]
  add x3, x2, #0x120
  stp q0, q1, [x3, #0x000]
  stp q2, q3, [x3, #0x020]
  stp q4, q5, [x3, #0x040]
  stp q6, q7, [x3, #0x060]
  stp q8, q9, [x3, #0x080]
  stp q10, q11, [x3, #0x0a0]
  stp q12, q13, [x3, #0x0c0]
  stp q14, q15, [x3, #0x0e0]
  stp q16, q17, [x3, #0x100]
  stp q18, q19, [x3, #0x120]
  stp q20, q21, [x3, #0x140]
  stp q22, q23, [x3, #0x160]
  stp q24, q25, [x3, #0x180]
  stp q26, q27, [x3, #0x1a0]
  stp q28, q29, [x3, #0x1c0]
  stp q30, q31, [x3, #0x1e0]
  ldr w3, [x1, #0x60]
  str w3, [x2, #0x320]
  ldr w3, [x1, #0x64]
  str w3, [x2, #0x324]
  ldr w3, [x1, #0x68]
  str w3, [x2, #0x328]
  ldr w3, [x1, #0x6c]
  str w3, [x2, #0x32c]
  ldr x3, [x1, #0x70]
  str x3, [x2, #0x330]
  mov x19, sp
  adrp x3, nxflix_crash_stack
  add x3, x3, :lo12:nxflix_crash_stack
  add x3, x3, #0x10, lsl #12
  mov sp, x3
  mov x0, x2
  bl personalPlayerCrashCpu
  mov sp, x19
2:
  mov w0, #0xf801
  bl svcReturnFromException
  b .
  .size __libnx_exception_entry, . - __libnx_exception_entry
  .popsection

  .pushsection .bss.nxflix_crash_dump, "aw", %nobits
  .balign 16
  .type nxflix_crash_dump, %object
nxflix_crash_dump:
  .space 0x340
  .size nxflix_crash_dump, 0x340
  .popsection

  .pushsection .bss.nxflix_crash_stack, "aw", %nobits
  .balign 16
  .type nxflix_crash_stack, %object
nxflix_crash_stack:
  .space 0x10000
  .size nxflix_crash_stack, 0x10000
  .popsection
)");

namespace pp {

void installCrashReporting() {
    std::set_terminate(onTerminate);
    if (FsFileSystem *sdmc = fsdevGetDeviceFileSystem("sdmc")) {
        fsFsDeleteFile(sdmc, oldTracePath);
        fsFsRenameFile(sdmc, tracePath, oldTracePath);
    }
    writeFile(tracePath, "", 0, false);
    crashStage("startup");
}

void crashStage(const char *stage) noexcept {
    char line[160];
    const int size = std::snprintf(line, sizeof line, "%llu %s\n",
                                   (unsigned long long)armGetSystemTick(), stage);
    if (size > 0) writeFile(tracePath, line, size_t(size) < sizeof line ? size_t(size) : sizeof line - 1, true);
}

} // namespace pp

#else

namespace pp {
void installCrashReporting() {}
void crashStage(const char *) noexcept {}
} // namespace pp

#endif
