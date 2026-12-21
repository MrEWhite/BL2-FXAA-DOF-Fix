// A small log file next to the ASI (BL2-FXAA-DOF-Fix.log), rewritten on every launch.

#pragma once

namespace logfile {

// Opens <module path without extension>.log. Safe to call once from DllMain.
void Open(void* module);

// Writes one timestamped line. printf-style. Thread-safe.
void Write(const char* format, ...);

}  // namespace logfile
