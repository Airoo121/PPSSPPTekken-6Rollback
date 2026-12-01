#include "Core/Capture/CaptureTypes.h"

// RGBA to YUV 4:2:0, BT.601 limited range, fixed point. Runs on the capture
// encoder thread, never on the emulator or render thread.

namespace Capture {

namespace {

inline uint8_t LumaOf(const uint8_t *p) {
	// Y = 16 + (66 R + 129 G + 25 B) / 256
	return (uint8_t)(((66 * p[0] + 129 * p[1] + 25 * p[2] + 128) >> 8) + 16);
}

// Chroma from the average of a 2x2 block.
inline void ChromaOf(const uint8_t *a, const uint8_t *b, uint8_t *cb, uint8_t *cr) {
	const int r = a[0] + a[4] + b[0] + b[4];
	const int g = a[1] + a[5] + b[1] + b[5];
	const int bl = a[2] + a[6] + b[2] + b[6];
	// Sums are 4x, so shift by 10 instead of 8.
	*cb = (uint8_t)(((-38 * r - 74 * g + 112 * bl + 512) >> 10) + 128);
	*cr = (uint8_t)(((112 * r - 94 * g - 18 * bl + 512) >> 10) + 128);
}

inline void LumaRow(const uint8_t *src, uint8_t *dst, int width) {
	for (int x = 0; x < width; ++x)
		dst[x] = LumaOf(src + x * 4);
}

}  // namespace

void RgbaToNv12(const uint8_t *rgba, int width, int height, int rgbaStride,
	uint8_t *yPlane, int yStride, uint8_t *uvPlane, int uvStride) {
	for (int y = 0; y < height; y += 2) {
		const uint8_t *row0 = rgba + (size_t)y * rgbaStride;
		const uint8_t *row1 = row0 + rgbaStride;
		LumaRow(row0, yPlane + (size_t)y * yStride, width);
		LumaRow(row1, yPlane + (size_t)(y + 1) * yStride, width);
		uint8_t *uv = uvPlane + (size_t)(y / 2) * uvStride;
		for (int x = 0; x < width; x += 2) {
			ChromaOf(row0 + x * 4, row1 + x * 4, &uv[x], &uv[x + 1]);
		}
	}
}

void RgbaToI420(const uint8_t *rgba, int width, int height, int rgbaStride,
	uint8_t *yPlane, int yStride, uint8_t *uPlane, uint8_t *vPlane, int uvStride) {
	for (int y = 0; y < height; y += 2) {
		const uint8_t *row0 = rgba + (size_t)y * rgbaStride;
		const uint8_t *row1 = row0 + rgbaStride;
		LumaRow(row0, yPlane + (size_t)y * yStride, width);
		LumaRow(row1, yPlane + (size_t)(y + 1) * yStride, width);
		uint8_t *u = uPlane + (size_t)(y / 2) * uvStride;
		uint8_t *v = vPlane + (size_t)(y / 2) * uvStride;
		for (int x = 0; x < width; x += 2) {
			ChromaOf(row0 + x * 4, row1 + x * 4, &u[x / 2], &v[x / 2]);
		}
	}
}

}  // namespace Capture
