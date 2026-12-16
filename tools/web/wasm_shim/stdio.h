// Debug printing in mbelib is compiled out in the WebAssembly build.
#pragma once
#define printf(...) ((void)0)
#define sprintf(...) ((void)0)
#define fprintf(...) ((void)0)
