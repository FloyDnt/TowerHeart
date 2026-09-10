// The picture reader the export tests check written files with: a test only
// dependency, so it lives here and not in a library. Compiled with warnings
// off, upstream code is kept exactly as released; only the in-memory entry
// points are built, so it opens no file of its own.

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#include <stb_image.h>
