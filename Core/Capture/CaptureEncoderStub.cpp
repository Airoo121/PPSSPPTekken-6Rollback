// Platforms without a capture encoder backend (Linux, macOS, iOS, UWP, libretro).

#include "ppsspp_config.h"

#if !(defined(_WIN32) && !PPSSPP_PLATFORM(UWP)) && !PPSSPP_PLATFORM(ANDROID)

#include "Core/Capture/CaptureEncoder.h"

namespace Capture {

std::unique_ptr<EncoderBackend> CreatePlatformEncoder() {
	return nullptr;
}

std::vector<std::string> ListPlatformEncoders() {
	return {};
}

}  // namespace Capture

#endif
