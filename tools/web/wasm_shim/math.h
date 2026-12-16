// Minimal math.h for the freestanding WebAssembly build of the decoder.
// Square root, floor and abs map to native wasm instructions; the
// transcendental functions are imported from the browser's Math object.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#define M_PI 3.14159265358979323846
#define M_E 2.7182818284590452354
#define M_SQRT2 1.41421356237309504880

#define WASM_IMPORT(name) __attribute__((import_module("env"), import_name(name)))

WASM_IMPORT("cosf") float cosf(float);
WASM_IMPORT("sinf") float sinf(float);
WASM_IMPORT("expf") float expf(float);
WASM_IMPORT("powf") float powf(float, float);
WASM_IMPORT("logf") float logf(float);
WASM_IMPORT("log2f") float log2f(float);

static inline float sqrtf(float x) { return __builtin_sqrtf(x); }
static inline float floorf(float x) { return __builtin_floorf(x); }
static inline float fabsf(float x) { return __builtin_fabsf(x); }
static inline long lrintf(float x) { return (long)__builtin_rintf(x); }

#ifdef __cplusplus
}
#endif
