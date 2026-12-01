#pragma once

// Platform video/audio encoder interface for Video Capture & Instant Replay.
// Implementations: CaptureEncoderWin.cpp (Media Foundation), CaptureEncoderAndroid.cpp
// (NDK MediaCodec). All calls come from the capture encoder thread.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Capture {

struct EncoderConfig {
	int width = 1280;
	int height = 720;
	int fps = 30;
	int videoBitrateKbps = 8000;
	bool audio = true;
	int sampleRate = 48000;
	int channels = 2;
	int audioBitrateKbps = 160;
	// Empty = automatic (hardware preferred). Otherwise a name from ListPlatformEncoders().
	std::string encoderName;
};

enum class OutputKind {
	VIDEO,          // Annex B access unit.
	VIDEO_CONFIG,   // Annex B SPS/PPS.
	AUDIO,          // One raw AAC frame.
	AUDIO_CONFIG,   // AudioSpecificConfig.
};

using OutputFn = std::function<void(OutputKind kind, const uint8_t *data, size_t size, int64_t ptsUs, bool keyframe)>;

class EncoderBackend {
public:
	virtual ~EncoderBackend() {}
	virtual bool Open(const EncoderConfig &config, std::string *error) = 0;
	// rgba: top-down RGBA8888, width x height from the config.
	virtual bool EncodeVideo(const uint8_t *rgba, int stride, int64_t ptsUs, bool forceKeyframe) = 0;
	// Interleaved stereo s16. Callers pass whole AAC frames (1024 frames).
	virtual bool EncodeAudio(const int16_t *pcm, int frames, int64_t ptsUs) = 0;
	// Delivers finished output. Non-blocking.
	virtual void Drain(const OutputFn &out) = 0;
	virtual void Close() = 0;
	virtual std::string Name() const = 0;
	virtual bool IsHardware() const = 0;
	virtual bool HasAudio() const = 0;
};

// nullptr when this platform has no encoder support.
std::unique_ptr<EncoderBackend> CreatePlatformEncoder();
// Encoder names the user can pick in settings (besides Auto).
std::vector<std::string> ListPlatformEncoders();

}  // namespace Capture
