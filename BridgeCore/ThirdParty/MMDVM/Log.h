// DV-Bridge shim: MMDVMHost's logging is not used here; the vendored code only logs impossible cases.
#pragma once

inline void LogError(const char*, ...) {}
inline void LogMessage(const char*, ...) {}
inline void LogWarning(const char*, ...) {}
inline void LogInfo(const char*, ...) {}
inline void LogDebug(const char*, ...) {}
