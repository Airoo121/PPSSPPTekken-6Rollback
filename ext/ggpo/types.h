/* GGPO.net - Copyright 2009 GroundStorm Studios, LLC. MIT license: LICENSE. */
#pragma once
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <climits>
#include <stdexcept>
namespace PpssppGGPO {
using uint8 = unsigned char;
using uint16 = unsigned short;
using uint32 = unsigned int;
using byte = unsigned char;
using int8 = char;
using int16 = short;
using int32 = int;
class Error : public std::runtime_error { public: using std::runtime_error::runtime_error; };
inline void Log(const char *, ...) {}
}
#define ASSERT(x) do { if (!(x)) throw ::PpssppGGPO::Error("GGPO: " #x); } while (false)
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#ifndef MAX
#define MAX(x,y) (((x) > (y)) ? (x) : (y))
#endif
#ifndef MIN
#define MIN(x,y) (((x) < (y)) ? (x) : (y))
#endif
