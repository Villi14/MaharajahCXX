#pragma once

// CMake defines MAHARAJAH_VERSION as a string literal. The Flutter build hook
// can't: on Windows it runs cl.exe through cmd.exe, which mangles the command
// line when an argument carries quotes. It passes the bare MAHARAJAH_VERSION_NUMBER
// instead, and the string is made here.
#if !defined(MAHARAJAH_VERSION) && defined(MAHARAJAH_VERSION_NUMBER)
#  define MAHARAJAH_STRINGIFY_(x) #x
#  define MAHARAJAH_STRINGIFY(x) MAHARAJAH_STRINGIFY_(x)
#  define MAHARAJAH_VERSION MAHARAJAH_STRINGIFY(MAHARAJAH_VERSION_NUMBER)
#endif
