#pragma once

// Video Capture & Instant Replay: public API.
//
// Threads:
// - Render thread: WantFrame / AcquireFrame / CommitFrame / ReleaseFrame
//   (GPU/Common/PresentationCommon.cpp). Never blocks; drops capture frames instead.
// - Audio thread: PushAudio (UI/AudioCommon.cpp). Short lock, memcpy only.
// - UI thread: Update, SaveReplay, ToggleRecording, GetStatus.
// - Capture encoder thread, recording writer thread and replay export threads are
//   owned by the manager. Nothing here runs on the emulator thread.

#include <cstdint>
#include <string>
#include <vector>

namespace Capture {

void Init();
void Shutdown();

// UI thread, once per frame. Starts/stops the encoder to match the settings and
// shows queued notifications.
void Update();
// UI thread, when leaving the game: finalizes a recording and stops encoding.
void StopAll();

// --- Render thread ---------------------------------------------------------

// Whether the presentation code should capture this frame, at what size, and
// with which timestamp. gameFrame is the emulated vblank count.
bool WantFrame(int64_t nowUs, int gameFrame, int64_t *ptsUs, int *width, int *height);

struct FrameBuffer {
	std::vector<uint8_t> pixels;  // RGBA8888, width*4 stride.
	int width = 0;
	int height = 0;
};

// Returns nullptr when the encoder is behind (the frame is dropped).
FrameBuffer *AcquireFrame(int width, int height);
void CommitFrame(FrameBuffer *frame, int64_t ptsUs);
void ReleaseFrame(FrameBuffer *frame);

// The render backend reports whether it can capture without stalling.
void SetRenderSupport(bool supported, const std::string &reason);

// --- Audio thread ----------------------------------------------------------

void PushAudio(const int16_t *stereo, int frames, int sampleRate);

// --- UI thread ---------------------------------------------------------------

void SaveReplay();
void ToggleRecording();

struct Status {
	bool replayEnabled = false;   // Setting is on.
	bool replayReady = false;     // Encoder running and buffer has data.
	bool recording = false;
	bool recordingPending = false;  // Waiting for the first keyframe.
	double recordingSeconds = 0.0;
	bool exporting = false;
	bool supported = true;
	std::string unsupportedReason;
	std::string encoderName;
	bool hardware = false;
	int droppedFrames = 0;
	int effectiveFps = 0;
};

Status GetStatus();

// Settings helpers shared by the UI.
void ResolutionSize(int setting, int *width, int *height);
int BitrateKbps(int resolutionSetting, int bitrateSetting, int customKbps);
std::vector<std::string> EncoderChoices();
// Where recordings and replays go (Windows: Videos\PPSSPP by default).
std::string DefaultDirectoryDescription();

int64_t NowUs();

// Windows: if a keyboard shortcut mapped to this action (VIRTKEY_CAPTURE_*) is
// reserved system-wide by another program (e.g. the NVIDIA overlay owns Alt+F9 and
// Alt+F10), returns that shortcut's text; Windows never delivers it to us then.
// Empty when there is no conflict or on other platforms.
std::string GlobalShortcutConflict(int vkey);

}  // namespace Capture
