#pragma once

// Shared types for Video Capture & Instant Replay. Pure: no platform or emulator
// dependencies, so it can be unit tested.

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>

namespace Capture {

// One encoded access unit. Video data is MP4 sample format (length prefixed);
// audio data is one raw AAC frame. Data is shared so the replay buffer, the
// recording writer and a replay export can hold it without copying.
struct EncodedPacket {
	std::shared_ptr<const std::vector<uint8_t>> data;
	int64_t ptsUs = 0;
	bool audio = false;
	bool keyframe = false;
	// Increments when the encoder restarts with new parameters. Packets from
	// different generations never go into one file.
	uint32_t generation = 0;

	size_t Size() const { return data ? data->size() : 0; }
};

// Rolling window of recent encoded packets (Instant Replay). Keeps whole GOPs:
// old data is only discarded a GOP at a time, so the oldest packet kept is
// always a video keyframe and an export can always start on one.
class ReplayBuffer {
public:
	void SetLimits(int64_t maxDurationUs, size_t maxBytes) {
		maxDurationUs_ = maxDurationUs;
		maxBytes_ = maxBytes;
		Trim();
	}

	void Clear() {
		packets_.clear();
		bytes_ = 0;
	}

	void Push(const EncodedPacket &p) {
		if (!packets_.empty() && p.generation != packets_.back().generation) {
			// Parameters changed: the old packets cannot be muxed with the new.
			Clear();
		}
		if (packets_.empty() && (p.audio || !p.keyframe)) {
			// Wait for the first keyframe.
			return;
		}
		packets_.push_back(p);
		bytes_ += p.Size();
		Trim();
	}

	// Collects the packets covering roughly the last durationUs, starting on the
	// newest keyframe at or before (newest video pts - durationUs). Audio packets
	// that start before that keyframe are skipped.
	std::vector<EncodedPacket> Extract(int64_t durationUs) const {
		std::vector<EncodedPacket> out;
		int64_t newestVideo = INT64_MIN;
		for (auto it = packets_.rbegin(); it != packets_.rend(); ++it) {
			if (!it->audio) {
				newestVideo = it->ptsUs;
				break;
			}
		}
		if (newestVideo == INT64_MIN)
			return out;
		const int64_t target = newestVideo - durationUs;
		size_t start = SIZE_MAX;
		for (size_t i = 0; i < packets_.size(); ++i) {
			const EncodedPacket &p = packets_[i];
			if (p.audio || !p.keyframe)
				continue;
			if (p.ptsUs <= target || start == SIZE_MAX)
				start = i;
			if (p.ptsUs > target)
				break;
		}
		if (start == SIZE_MAX)
			return out;
		const int64_t startPts = packets_[start].ptsUs;
		for (size_t i = start; i < packets_.size(); ++i) {
			const EncodedPacket &p = packets_[i];
			if (p.audio && p.ptsUs < startPts)
				continue;
			out.push_back(p);
		}
		return out;
	}

	size_t Bytes() const { return bytes_; }
	size_t Count() const { return packets_.size(); }
	int64_t SpanUs() const {
		if (packets_.empty())
			return 0;
		return packets_.back().ptsUs - packets_.front().ptsUs;
	}

private:
	// Index of the second video keyframe, i.e. the end of the oldest GOP.
	size_t SecondKeyframe() const {
		bool seenFirst = false;
		for (size_t i = 0; i < packets_.size(); ++i) {
			const EncodedPacket &p = packets_[i];
			if (p.audio || !p.keyframe)
				continue;
			if (seenFirst)
				return i;
			seenFirst = true;
		}
		return SIZE_MAX;
	}

	void Trim() {
		while (true) {
			size_t second = SecondKeyframe();
			if (second == SIZE_MAX)
				return;
			const int64_t newest = packets_.back().ptsUs;
			const bool tooOld = newest - packets_[second].ptsUs >= maxDurationUs_;
			const bool tooBig = maxBytes_ && bytes_ > maxBytes_;
			if (!tooOld && !tooBig)
				return;
			for (size_t i = 0; i < second; ++i) {
				bytes_ -= packets_.front().Size();
				packets_.pop_front();
			}
		}
	}

	std::deque<EncodedPacket> packets_;
	size_t bytes_ = 0;
	int64_t maxDurationUs_ = 30 * 1000000LL;
	size_t maxBytes_ = 0;
};

// RGBA8888 (top-down rows) to NV12, BT.601 limited range. width and height must
// be even. yStride/uvStride are in bytes. uvPlane points at interleaved CbCr.
void RgbaToNv12(const uint8_t *rgba, int width, int height, int rgbaStride,
	uint8_t *yPlane, int yStride, uint8_t *uvPlane, int uvStride);

// Same, to planar I420 (Y, then Cb, then Cr).
void RgbaToI420(const uint8_t *rgba, int width, int height, int rgbaStride,
	uint8_t *yPlane, int yStride, uint8_t *uPlane, uint8_t *vPlane, int uvStride);

// Keeps the audio timeline in step with the wall clock. Audio is counted in
// samples; when the audio device stalls (app in background, device change) the
// sample clock falls behind real time and is padded with silence, and when it
// runs ahead samples are dropped. Returns the number of silent frames to insert
// before 'frames' new frames (>= 0), or a negative number of frames to drop from
// the start of the new block.
class AudioClock {
public:
	void Reset(int sampleRate) {
		rate_ = sampleRate;
		started_ = false;
		samples_ = 0;
	}

	// nowUs: wall clock when the block was received.
	int64_t Adjust(int64_t nowUs, int frames) {
		if (!started_) {
			startUs_ = nowUs;
			started_ = true;
			samples_ = 0;
		}
		// Where the end of this block should be on the sample timeline.
		const int64_t expectedEnd = (nowUs - startUs_) * rate_ / 1000000;
		const int64_t actualEnd = samples_ + frames;
		const int64_t tolerance = rate_ / 10;  // 100 ms
		int64_t correction = 0;
		if (expectedEnd - actualEnd > tolerance)
			correction = expectedEnd - actualEnd;
		else if (actualEnd - expectedEnd > tolerance)
			correction = -std::min<int64_t>(actualEnd - expectedEnd, frames);
		samples_ += frames + correction;
		return correction;
	}

	int64_t SamplesToUs(int64_t samples) const { return startUs_ + samples * 1000000 / rate_; }
	int64_t StartUs() const { return startUs_; }
	int64_t Samples() const { return samples_; }

private:
	int rate_ = 48000;
	bool started_ = false;
	int64_t startUs_ = 0;
	int64_t samples_ = 0;
};

}  // namespace Capture
