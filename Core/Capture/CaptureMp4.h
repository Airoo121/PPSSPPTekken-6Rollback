#pragma once

// Shared MP4 (ISO BMFF) writer for Video Capture & Instant Replay.
// H.264 video (avc1) + AAC-LC audio (mp4a). Used on Windows and Android, so the
// platform encoders only have to produce elementary streams.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace Capture {

// --- H.264 helpers -------------------------------------------------------

struct NalUnit {
	const uint8_t *data;  // Starts at the NAL header byte (no start code).
	size_t size;
	int type;  // nal_unit_type (low 5 bits of the header).
};

// Splits an Annex B byte stream (00 00 01 / 00 00 00 01 start codes) into NAL units.
// Input that has no start code is treated as one NAL unit.
std::vector<NalUnit> SplitAnnexB(const uint8_t *data, size_t size);

// Converts an Annex B access unit to MP4 sample format (4-byte big endian lengths).
// SPS (7), PPS (8) and access unit delimiters (9) are dropped; they live in avcC.
// Returns false if no slice data remained.
bool AnnexBToAvcSample(const uint8_t *data, size_t size, std::vector<uint8_t> *out);

// Picks the first SPS and PPS out of an Annex B stream. Either output is left
// untouched when that NAL type is not present.
void ExtractParameterSets(const uint8_t *data, size_t size, std::vector<uint8_t> *sps, std::vector<uint8_t> *pps);

// True when the Annex B access unit contains an IDR slice (type 5).
bool AnnexBHasIdr(const uint8_t *data, size_t size);

// AAC-LC AudioSpecificConfig (2 bytes). Returns an empty vector for a sample rate
// AAC does not index.
std::vector<uint8_t> MakeAacAudioSpecificConfig(int sampleRate, int channels);

// --- MP4 writer -------------------------------------------------------------

struct Mp4VideoParams {
	int width = 0;
	int height = 0;
	std::vector<uint8_t> sps;  // Without start code.
	std::vector<uint8_t> pps;
};

struct Mp4AudioParams {
	int sampleRate = 0;
	int channels = 0;
	std::vector<uint8_t> audioSpecificConfig;
	int samplesPerFrame = 1024;
};

// Writes samples straight to disk (mdat), keeping only the small sample tables in
// memory, then writes the moov box on Finish(). Long recordings therefore do not
// accumulate video in RAM. Timestamps are microseconds on a common clock; the
// first video sample becomes time zero.
class Mp4Writer {
public:
	~Mp4Writer();

	// audio may be null for a video-only file.
	bool Open(FILE *file, const Mp4VideoParams &video, const Mp4AudioParams *audio);
	// sample is MP4 format (length prefixed), see AnnexBToAvcSample.
	bool WriteVideo(const uint8_t *sample, size_t size, int64_t ptsUs, bool keyframe);
	// One raw AAC frame (no ADTS header).
	bool WriteAudio(const uint8_t *frame, size_t size, int64_t ptsUs);
	// Writes the index and closes the file. Returns false on any write error.
	bool Finish();
	// Closes without finishing (the file is left unusable; caller deletes it).
	void Abort();

	bool Failed() const { return failed_; }
	size_t VideoSamples() const { return video_.sizes.size(); }
	size_t AudioSamples() const { return audio_.sizes.size(); }
	int64_t DurationUs() const;

private:
	struct Track {
		std::vector<uint32_t> sizes;
		std::vector<uint64_t> offsets;
		std::vector<int64_t> pts;  // In track timescale units, relative to the file start.
		std::vector<uint32_t> syncSamples;  // 1-based (video only).
	};

	bool WriteBytes(const void *data, size_t size);
	void BuildMoov(std::vector<uint8_t> *out) const;
	void BuildTrack(std::vector<uint8_t> *out, bool isVideo) const;
	uint64_t TrackDuration(const Track &t, bool isVideo, uint32_t timescale) const;

	FILE *file_ = nullptr;
	bool failed_ = false;
	bool hasAudio_ = false;
	Mp4VideoParams videoParams_;
	Mp4AudioParams audioParams_;
	Track video_;
	Track audio_;
	uint64_t mdatStart_ = 0;
	uint64_t writePos_ = 0;
	int64_t originUs_ = 0;
	bool haveOrigin_ = false;
	int64_t lastVideoPts_ = -1;
	int64_t lastAudioPts_ = -1;
};

// Microseconds <-> track ticks.
int64_t UsToTicks(int64_t us, uint32_t timescale);

constexpr uint32_t kVideoTimescale = 90000;

}  // namespace Capture
