// Switch crash diagnostics, adapted from Akira's crash reporting approach.
#pragma once

namespace pp {

// Installs the terminate and CPU-exception reporters. No-op off Switch.
void installCrashReporting();
// Writes a small, immediately flushed breadcrumb to the SD card on Switch.
void crashStage(const char *stage) noexcept;

// Names a step of the shutdown once everything declared after it is destroyed.
struct ShutdownStep {
    const char *name;
    ~ShutdownStep() { crashStage(name); }
};

} // namespace pp
