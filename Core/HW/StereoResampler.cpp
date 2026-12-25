// Copyright (c) 2015- PPSSPP Project and Dolphin Project.

// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 2.0 or later versions.

// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License 2.0 for more details.

// A copy of the GPL 2.0 should have been included with the program.
// If not, see http://www.gnu.org/licenses/

// Official git repository and contact information can be found at
// https://github.com/hrydgard/ppsspp and http://www.ppsspp.org/.

// Adapted from Dolphin.

// 16 bit Stereo

// These must be powers of 2.
#define MAX_BUFSIZE_DEFAULT (4096) // 2*64ms - had to double it for nVidia Shield which has huge buffers
#define MAX_BUFSIZE_EXTRA   (8192)

#define TARGET_BUFSIZE_MARGIN 512

#define TARGET_BUFSIZE_DEFAULT 1680 // 40 ms
#define TARGET_BUFSIZE_EXTRA 3360 // 80 ms

#define MAX_FREQ_SHIFT  600.0f  // how far off can we be from 44100 Hz
#define CONTROL_FACTOR  0.2f // in freq_shift per fifo size offset
#define CONTROL_AVG     32.0f

#include "ppsspp_config.h"
#include <algorithm>
#include <cstring>
#include <atomic>

#include "Common/Common.h"
#include "Common/System/System.h"
#include "Common/Log.h"
#include "Common/Math/SIMDHeaders.h"
#include "Common/Math/CrossSIMD.h"
#include "Common/TimeUtil.h"
#include "Core/Config.h"
#include "Core/ConfigValues.h"
#include "Core/HW/StereoResampler.h"
#include "Core/Util/AudioFormat.h"  // for clamp_u16
#include "Core/System.h"

StereoResampler::StereoResampler() noexcept
		: maxBufsize_(MAX_BUFSIZE_DEFAULT)
	  , targetBufsize_(TARGET_BUFSIZE_DEFAULT) {
	// Need to have space for the worst case in case it changes.
	buffer_ = new int16_t[MAX_BUFSIZE_EXTRA * 2]();

	// Some Android devices are v-synced to non-60Hz framerates. We simply timestretch audio to fit.
	// TODO: should only do this if auto frameskip is off?
	float refresh = System_GetPropertyFloat(SYSPROP_DISPLAY_REFRESH_RATE);

	// If framerate is "close"...
	if (refresh != 60.0f && refresh > 50.0f && refresh < 70.0f) {
		int input_sample_rate = (int)(44100 * (refresh / 60.0f));
		INFO_LOG(Log::Audio, "StereoResampler: Adjusting target sample rate to %dHz", input_sample_rate);
		inputSampleRateHz_ = input_sample_rate;
	}

	UpdateBufferSize();
}

StereoResampler::~StereoResampler() {
	delete[] buffer_;
	buffer_ = nullptr;
}

void StereoResampler::UpdateBufferSize() {
	if (g_Config.bExtraAudioBuffering) {
		maxBufsize_ = MAX_BUFSIZE_EXTRA;
		targetBufsize_ = TARGET_BUFSIZE_EXTRA;
	} else {
		maxBufsize_ = MAX_BUFSIZE_DEFAULT;
		targetBufsize_ = TARGET_BUFSIZE_DEFAULT;

		int systemBufsize = System_GetPropertyInt(SYSPROP_AUDIO_FRAMES_PER_BUFFER);
		if (systemBufsize > 0 && targetBufsize_ < systemBufsize + TARGET_BUFSIZE_MARGIN) {
			targetBufsize_ = std::min(4096, systemBufsize + TARGET_BUFSIZE_MARGIN);
			if (targetBufsize_ * 2 > MAX_BUFSIZE_DEFAULT)
				maxBufsize_ = MAX_BUFSIZE_EXTRA;
		}
	}
}

// factor is a 0.12-bit fixed point number.
template<bool multiply>
inline void ClampBufferToS16(s16 *out, const s32 *in, size_t size, int factor) {
	if (multiply) {
		// Let's SIMD later. Unfortunately for s16 operations, SSE2 is very different and odd
		// so CrossSIMD won't be very useful.
		// LLVM autovec does an okay job with this on ARM64, it turns out.
		for (size_t i = 0; i < size; i++) {
			out[i] = clamp_s16((in[i] * factor) >> 12);
		}
	} else {
#ifdef _M_SSE
		// Size will always be 16-byte aligned as the hwBlockSize is.
		while (size >= 8) {
			__m128i in1 = _mm_loadu_si128((__m128i *)in);
			__m128i in2 = _mm_loadu_si128((__m128i *)(in + 4));
			__m128i packed = _mm_packs_epi32(in1, in2);  // pack with signed saturation, perfect.
			_mm_storeu_si128((__m128i *)out, packed);
			out += 8;
			in += 8;
			size -= 8;
		}
#elif PPSSPP_ARCH(ARM_NEON)
		// Dynamic shifts can only be left, but it's signed - negate to shift right.
		while (size >= 8) {
			int32x4_t in1 = vld1q_s32(in);
			int32x4_t in2 = vld1q_s32(in + 4);
			int16x4_t packed1 = vqmovn_s32(in1);
			int16x4_t packed2 = vqmovn_s32(in2);
			vst1_s16(out, packed1);
			vst1_s16(out + 4, packed2);
			out += 8;
			in += 8;
			size -= 8;
		}
#endif
		// This does the remainder if SIMD was used, otherwise it does it all.
		for (size_t i = 0; i < size; i++) {
			out[i] = clamp_s16(in[i]);
		}
	}
}

inline void ClampBufferToS16WithVolume(s16 *out, const s32 *in, size_t size, int volume) {
	// The last parameter to ClampBufferToS16 is no longer a shift, now it's a 12-bit multiplier.
	if (volume >= 4096) {
		ClampBufferToS16<false>(out, in, size, 0);
	} else if (volume <= 0) {
		memset(out, 0, size * sizeof(s16));
	} else {
		ClampBufferToS16<true>(out, in, size, volume);
	}
}

void StereoResampler::Clear() {
	memset(buffer_, 0, maxBufsize_ * 2 * sizeof(int16_t));
}

inline int16_t MixSingleSample(int16_t s1, int16_t s2, uint16_t frac) {
	int32_t value = s1 + (((s2 - s1) * frac) >> 16);
	if (value < -32767)
		return -32767;
	else if (value > 32767)
		return 32767;
	else
		return (int16_t)value;
}

// Executed from sound stream thread, pulling sound out of the buffer.
void StereoResampler::Mix(s16 *samples, unsigned int numSamples, bool consider_framelimit, int sample_rate) {
	if (!samples)
		return;

	if (!buffer_) {
		return;
	}

	unsigned int currentSample;

	// Cache access in non-volatile variable
	// This is the only function changing the read value, so it's safe to
	// cache it locally although it's written here.
	// The writing pointer will be modified outside, but it will only increase,
	// so we will just ignore new written data while interpolating (until it wraps...).
	// Without this cache, the compiler wouldn't be allowed to optimize the
	// interpolation loop.
	u32 indexR = indexR_.load();
	u32 indexW = indexW_.load();

	const int INDEX_MASK = (maxBufsize_ * 2 - 1);

	// This is only for debug visualization, not used for anything.
	lastBufSize_ = ((indexW - indexR) & INDEX_MASK) / 2;

	// Drift prevention mechanism.
	float numLeft = (float)(((indexW - indexR) & INDEX_MASK) / 2);
	// If we had to discard samples the last frame due to underrun,
	// apply an adjustment here. Otherwise we'll overestimate how many
	// samples we need.
	numLeft -= droppedSamples_;
	droppedSamples_ = 0;

	// numLeftI_ here becomes a lowpass filtered version of numLeft.
	numLeftI_ = (numLeft + numLeftI_ * (CONTROL_AVG - 1.0f)) / CONTROL_AVG;

	// Here we try to keep the buffer size around m_lowwatermark (which is
	// really now more like desired_buffer_size) by adjusting the speed.
	// Note that the speed of adjustment here does not take the buffer size into
	// account. Since this is called once per "output frame", the frame size
	// will affect how fast this algorithm reacts, which can't be a good thing.
	// During active online rollback, raise the target fill to ~68 ms (3000 samples, well within
	// the existing 4096-sample ring) so 25-55 ms rollback corrections do not underrun audio on Android/PC.
	const int effectiveTarget = rollbackActive_ ? std::max(targetBufsize_, 3000) : targetBufsize_;
	const int refillTarget = rollbackActive_ ? effectiveTarget + 300 : effectiveTarget;
	// A rollback match that ran dry (the opponent's inputs stopped coming and the game makes a
	// quarter of its sound) used to play every bit as it arrived, so the sound broke up during
	// the stop, and after it too, because the buffer takes seconds to fill up again while
	// playing. Go quiet once, keep only the newest sound so it stays in time with the picture,
	// and play on when the match runs again and the buffer can carry it.
	if (refilling_) {
		u32 queued = ((indexW - indexR) & INDEX_MASK) / 2;
		if (queued > (u32)refillTarget) {
			indexR += (queued - refillTarget) * 2;
			queued = refillTarget;
		}
		if ((rollbackActive_ && opponentWait_) || queued < (u32)refillTarget) {
			indexW = indexR;  // nothing to play yet
		} else {
			refilling_ = false;
			numLeftI_ = (float)queued;
		}
	}
	float offset = (numLeftI_ - (float)effectiveTarget) * CONTROL_FACTOR;
	if (offset > MAX_FREQ_SHIFT) offset = MAX_FREQ_SHIFT;
	if (offset < -MAX_FREQ_SHIFT) offset = -MAX_FREQ_SHIFT;

	outputSampleRateHz_ = (float)(inputSampleRateHz_ + offset);
	const u32 ratio = (u32)(65536.0 * outputSampleRateHz_ / (double)sample_rate);
	ratio_ = ratio;
	// TODO: consider a higher-quality resampling algorithm.
	// TODO: Add a fast path for 1:1.
	u32 frac = frac_;
	for (currentSample = 0; currentSample < numSamples * 2; currentSample += 2) {
		if (((indexW - indexR) & INDEX_MASK) <= 2) {
			// Ran out!
			// int missing = numSamples * 2 - currentSample;
			// ILOG("Resampler underrun: %d (numSamples: %d, currentSample: %d)", missing, numSamples, currentSample / 2);
			if (!refilling_) underrunCount_++;
			// Fast-forward caps the queue below the refill level: waiting for it would never end.
			if (rollbackActive_ && !PSP_CoreParameter().fastForward) refilling_ = true;
			break;
		}
		u32 indexR2 = indexR + 2; //next sample
		s16 l1 = buffer_[indexR & INDEX_MASK]; //current
		s16 r1 = buffer_[(indexR + 1) & INDEX_MASK]; //current
		s16 l2 = buffer_[indexR2 & INDEX_MASK]; //next
		s16 r2 = buffer_[(indexR2 + 1) & INDEX_MASK]; //next
		samples[currentSample] = MixSingleSample(l1, l2, (u16)frac);
		samples[currentSample + 1] = MixSingleSample(r1, r2, (u16)frac);
		frac += ratio;
		indexR += 2 * (frac >> 16);
		frac &= 0xffff;
	}
	frac_ = frac;

	// Let's not count the underrun padding here.
	outputSampleCount_ += currentSample / 2;

	constexpr int RAMP = 64;  // ~1.5 ms
	const unsigned int produced = currentSample / 2;

	// After running dry, ease from the last sample we sent into the new data
	// instead of jumping to it.
	if (rampIn_ && produced > 0) {
		const int offL = lastOut_[0] - samples[0];
		const int offR = lastOut_[1] - samples[1];
		const unsigned int n = std::min<unsigned int>(RAMP, produced);
		for (unsigned int i = 0; i < n; ++i) {
			const int w = RAMP - (int)i;
			samples[i * 2] = clamp_s16(samples[i * 2] + offL * w / RAMP);
			samples[i * 2 + 1] = clamp_s16(samples[i * 2 + 1] + offR * w / RAMP);
		}
		rampIn_ = false;
	}

	// Running dry (e.g. while a rollback correction holds the emulator): fade
	// the last sample to silence. Holding it and then jumping back clicks.
	if (currentSample < numSamples * 2) {
		const int startL = produced > 0 ? samples[(produced - 1) * 2] : lastOut_[0];
		const int startR = produced > 0 ? samples[(produced - 1) * 2 + 1] : lastOut_[1];
		int i = 0;
		for (; currentSample < numSamples * 2; currentSample += 2, ++i) {
			const int w = std::max(0, RAMP - i);
			samples[currentSample] = (s16)(startL * w / RAMP);
			samples[currentSample + 1] = (s16)(startR * w / RAMP);
		}
		rampIn_ = true;
	}
	if (numSamples > 0) {
		lastOut_[0] = samples[(numSamples - 1) * 2];
		lastOut_[1] = samples[(numSamples - 1) * 2 + 1];
	}

	// Flush cached variable
	indexR_.store(indexR);
}

// Executes on the emulator thread. After a rollback, `samples` is the corrected
// audio for the newest `numSamples` already queued (the same moment in time).
// Blend the queued samples into it, from the old sound to fully corrected at the
// newest sample, so the next push continues the corrected sound with no jump.
// Nothing is added or removed: the old splice overlapped the queued tail with the
// *next* samples, so every rollback cut up to 5.8 ms out of the sound (2026-12-18
// Vivo logs). Only samples well ahead of the reader are touched; the reader only
// moves forward, so it cannot reach them while this runs.
bool StereoResampler::ReplaceRecentSamples(const s32 *samples, unsigned int numSamples, float multiplier) {
	constexpr unsigned int MAX_FADE = 256;    // ~5.8 ms
	constexpr unsigned int MIN_FADE = 16;
	constexpr unsigned int READER_MARGIN = 128;  // ~2.9 ms the reader cannot cover meanwhile
	const int INDEX_MASK = (maxBufsize_ * 2 - 1);
	const u32 indexW = indexW_.load();
	const unsigned int queued = ((indexW - indexR_.load()) & INDEX_MASK) / 2;
	unsigned int fade = std::min(numSamples, MAX_FADE);
	fade = std::min(fade, queued > READER_MARGIN ? queued - READER_MARGIN : 0u);
	if (fade < MIN_FADE || rampWrite_)
		return false;
	// The newest `fade` corrected samples line up with the newest `fade` queued.
	s16 incoming[MAX_FADE * 2];
	ClampBufferToS16WithVolume(incoming, samples + (numSamples - fade) * 2, fade * 2, (int)(multiplier * 4096.0f));
	bool changed = false;
	for (unsigned int i = 0; i < fade; ++i) {
		const u32 pos = indexW - (fade - i) * 2;
		const int w = (int)(((i + 1) << 12) / fade);  // ..4096: the newest sample is fully corrected
		for (int ch = 0; ch < 2; ++ch) {
			s16 &old = buffer_[(pos + ch) & INDEX_MASK];
			const s16 now = incoming[i * 2 + ch];
			if (old != now) {
				old = clamp_s16((old * (4096 - w) + now * w) >> 12);
				changed = true;
			}
		}
	}
	lastWritten_[0] = buffer_[(indexW - 2) & INDEX_MASK];
	lastWritten_[1] = buffer_[(indexW - 1) & INDEX_MASK];
	return changed;
}

// Executes on the emulator thread, pushing sound into the buffer.
void StereoResampler::PushSamples(const s32 *samples, unsigned int numSamples, float multiplier) {
	inputSampleCount_ += numSamples;

	UpdateBufferSize();
	const int INDEX_MASK = (maxBufsize_ * 2 - 1);
	// Cache access in non-volatile variable
	// indexR isn't allowed to cache in the audio throttling loop as it
	// needs to get updates to not deadlock.
	u32 indexW = indexW_.load();

	u32 cap = maxBufsize_ * 2;
	// If fast-forwarding, no need to fill up the entire buffer, just screws up timing after releasing the fast-forward button.
	if (PSP_CoreParameter().fastForward) {
		cap = targetBufsize_ * 2;
	}

	// Check if we have enough free space
	// indexW == indexR_ results in empty buffer, so indexR must always be smaller than indexW
	if (numSamples * 2 + ((indexW - indexR_.load()) & INDEX_MASK) >= cap) {
		if (!PSP_CoreParameter().fastForward) {
			overrunCount_++;
		}
		// TODO: "Timestretch" by doing a windowed overlap with existing buffer content?
		// The next block written must not jump from what is already queued.
		rampWrite_ = true;
		return;
	}

	// 12-bit volume.
	int volume = (int)(multiplier * 4096.0f);

	// Check if we need to roll over to the start of the buffer during the copy.
	unsigned int indexW_left_samples = maxBufsize_ * 2 - (indexW & INDEX_MASK);
	if (numSamples * 2 > indexW_left_samples) {
		ClampBufferToS16WithVolume(&buffer_[indexW & INDEX_MASK], samples, indexW_left_samples, volume);
		ClampBufferToS16WithVolume(&buffer_[0], samples + indexW_left_samples, numSamples * 2 - indexW_left_samples, volume);
	} else {
		ClampBufferToS16WithVolume(&buffer_[indexW & INDEX_MASK], samples, numSamples * 2, volume);
	}

	// A block was dropped (buffer full): ease the new block in from the last
	// queued sample so the gap is not a click.
	if (rampWrite_ && numSamples > 0) {
		constexpr unsigned int RAMP = 64;
		const int offL = lastWritten_[0] - buffer_[indexW & INDEX_MASK];
		const int offR = lastWritten_[1] - buffer_[(indexW + 1) & INDEX_MASK];
		const unsigned int n = std::min(RAMP, numSamples);
		for (unsigned int i = 0; i < n; ++i) {
			const int w = (int)(RAMP - i);
			int16_t &l = buffer_[(indexW + i * 2) & INDEX_MASK];
			int16_t &r = buffer_[(indexW + i * 2 + 1) & INDEX_MASK];
			l = clamp_s16(l + offL * w / (int)RAMP);
			r = clamp_s16(r + offR * w / (int)RAMP);
		}
		rampWrite_ = false;
	}
	if (numSamples > 0) {
		lastWritten_[0] = buffer_[(indexW + (numSamples - 1) * 2) & INDEX_MASK];
		lastWritten_[1] = buffer_[(indexW + (numSamples - 1) * 2 + 1) & INDEX_MASK];
	}

	indexW_ += numSamples * 2;
	lastPushSize_ = numSamples;
}

void StereoResampler::GetAudioDebugStats(char *buf, size_t bufSize) {
	double elapsed = time_now_d() - startTime_;

	double effective_input_sample_rate = (double)inputSampleCount_ / elapsed;
	double effective_output_sample_rate = (double)outputSampleCount_ / elapsed;

	double bufferLatencyMs = 1000.0 * (double)lastBufSize_ / (double)inputSampleRateHz_;
	snprintf(buf, bufSize,
		"Audio buffer: %d/%d (%0.1fms, target: %d)\n"
		"Filtered: %0.2f\n"
		"Underruns: %d\n"
		"Overruns: %d\n"
		"Sample rate: %d (input: %d)\n"
		"Effective input sample rate: %0.2f\n"
		"Effective output sample rate: %0.2f\n"
		"Push size: %d\n"
		"Ratio: %0.6f\n",
		lastBufSize_,
		maxBufsize_,
		bufferLatencyMs,
		targetBufsize_,
		numLeftI_,
		underrunCountTotal_,
		overrunCountTotal_,
		(int)outputSampleRateHz_,
		inputSampleRateHz_,
		effective_input_sample_rate,
		effective_output_sample_rate,
		lastPushSize_,
		(float)ratio_ / 65536.0f);
	underrunCountTotal_ += underrunCount_;
	overrunCountTotal_ += overrunCount_;
	underrunCount_ = 0;
	overrunCount_ = 0;

	// Use this to remove the bias from the startup.
	// if (elapsed > 3.0) {
		//ResetStatCounters();
	// }
}

void StereoResampler::ResetStatCounters() {
	underrunCount_ = 0;
	overrunCount_ = 0;
	underrunCountTotal_ = 0;
	overrunCountTotal_ = 0;
	inputSampleCount_ = 0;
	outputSampleCount_ = 0;
	startTime_ = time_now_d();
}
