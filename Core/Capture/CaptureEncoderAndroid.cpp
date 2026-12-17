// Android encoder backend for Video Capture & Instant Replay: NDK MediaCodec.
// H.264 through the device's default (hardware) AVC encoder, AAC-LC through the
// platform AAC encoder. Muxing is done by the shared Mp4Writer.

#include "ppsspp_config.h"

#if PPSSPP_PLATFORM(ANDROID)

#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

#include <cstring>

#include "Common/Log.h"
#include "Core/Capture/CaptureEncoder.h"
#include "Core/Capture/CaptureTypes.h"

namespace Capture {

namespace {

const char *kSoftwareName = "Software encoder";

// Constants from android.media.MediaCodecInfo / MediaCodec.
constexpr int32_t COLOR_FormatYUV420Planar = 19;
constexpr int32_t COLOR_FormatYUV420SemiPlanar = 21;
constexpr int32_t AVCProfileBaseline = 1;
constexpr int32_t BITRATE_MODE_CBR = 2;
constexpr uint32_t BUFFER_FLAG_KEY_FRAME = 1;
constexpr uint32_t BUFFER_FLAG_CODEC_CONFIG = 2;

// Newer NDK functions, resolved at runtime (the APK targets API 21).
struct NdkExtras {
	media_status_t (*setParameters)(AMediaCodec *, const AMediaFormat *) = nullptr;  // API 26
	AMediaFormat *(*getInputFormat)(AMediaCodec *) = nullptr;  // API 28
	media_status_t (*getName)(AMediaCodec *, char **) = nullptr;  // API 28
	void (*releaseName)(AMediaCodec *, char *) = nullptr;  // API 28

	NdkExtras() {
		void *lib = dlopen("libmediandk.so", RTLD_NOW);
		if (!lib)
			return;
		setParameters = (decltype(setParameters))dlsym(lib, "AMediaCodec_setParameters");
		getInputFormat = (decltype(getInputFormat))dlsym(lib, "AMediaCodec_getInputFormat");
		getName = (decltype(getName))dlsym(lib, "AMediaCodec_getName");
		releaseName = (decltype(releaseName))dlsym(lib, "AMediaCodec_releaseName");
	}
};

const NdkExtras &Extras() {
	static NdkExtras extras;
	return extras;
}

std::string CodecName(AMediaCodec *codec) {
	const NdkExtras &x = Extras();
	if (!x.getName)
		return "";
	char *name = nullptr;
	if (x.getName(codec, &name) != AMEDIA_OK || !name)
		return "";
	std::string result = name;
	if (x.releaseName)
		x.releaseName(codec, name);
	return result;
}

bool IsSoftwareCodecName(const std::string &name) {
	return name.rfind("OMX.google.", 0) == 0 || name.rfind("c2.android.", 0) == 0;
}

class MediaCodecEncoder : public EncoderBackend {
public:
	~MediaCodecEncoder() override { Close(); }

	bool Open(const EncoderConfig &config, std::string *error) override {
		cfg_ = config;
		if (!OpenVideo(config.encoderName == kSoftwareName, error))
			return false;
		hasAudio_ = config.audio && OpenAudio();
		if (config.audio && !hasAudio_)
			WARN_LOG(Log::System, "Capture: AAC encoder unavailable for %d Hz, recording without audio", cfg_.sampleRate);
		return true;
	}

	bool EncodeVideo(const uint8_t *rgba, int stride, int64_t ptsUs, bool forceKeyframe) override {
		if (!video_)
			return false;
		if (forceKeyframe && Extras().setParameters) {
			AMediaFormat *params = AMediaFormat_new();
			AMediaFormat_setInt32(params, "request-sync", 0);
			Extras().setParameters(video_, params);
			AMediaFormat_delete(params);
		}
		// This runs on the capture encoder thread, so waiting here never slows the
		// game. A codec with no free input buffer is usually only waiting for its
		// output to be collected: drain it and retry for up to ~one frame instead
		// of dropping the frame (a dropped frame shows up as a hitch in the file
		// that was never visible while playing). Frames waiting meanwhile queue up
		// in the capture manager.
		ssize_t index = -1;
		for (int attempt = 0; attempt < 8; ++attempt) {
			index = AMediaCodec_dequeueInputBuffer(video_, 4000);
			if (index >= 0)
				break;
			if (out_)
				DrainCodec(video_, false, out_);
		}
		if (index < 0)
			return false;
		size_t capacity = 0;
		uint8_t *dst = AMediaCodec_getInputBuffer(video_, index, &capacity);
		const int w = cfg_.width, h = cfg_.height;
		const size_t ySize = (size_t)yStride_ * sliceHeight_;
		const size_t needed = ySize + (size_t)yStride_ * (h / 2);
		if (!dst || capacity < needed) {
			AMediaCodec_queueInputBuffer(video_, index, 0, 0, ptsUs, 0);
			return false;
		}
		if (semiPlanar_) {
			RgbaToNv12(rgba, w, h, stride, dst, yStride_, dst + ySize, yStride_);
		} else {
			const int uvStride = yStride_ / 2;
			uint8_t *u = dst + ySize;
			uint8_t *v = u + (size_t)uvStride * (sliceHeight_ / 2);
			RgbaToI420(rgba, w, h, stride, dst, yStride_, u, v, uvStride);
		}
		const size_t used = semiPlanar_ ? needed : ySize + (size_t)(yStride_ / 2) * (sliceHeight_ / 2) * 2;
		return AMediaCodec_queueInputBuffer(video_, index, 0, std::min(used, capacity), (uint64_t)ptsUs, 0) == AMEDIA_OK;
	}

	bool EncodeAudio(const int16_t *pcm, int frames, int64_t ptsUs) override {
		if (!audio_)
			return false;
		ssize_t index = AMediaCodec_dequeueInputBuffer(audio_, 2000);
		if (index < 0)
			return false;
		size_t capacity = 0;
		uint8_t *dst = AMediaCodec_getInputBuffer(audio_, index, &capacity);
		size_t bytes = (size_t)frames * cfg_.channels * sizeof(int16_t);
		if (!dst || capacity < bytes)
			bytes = dst ? capacity : 0;
		if (dst && bytes)
			memcpy(dst, pcm, bytes);
		return AMediaCodec_queueInputBuffer(audio_, index, 0, bytes, (uint64_t)ptsUs, 0) == AMEDIA_OK;
	}

	void Drain(const OutputFn &out) override {
		out_ = out;
		if (video_)
			DrainCodec(video_, false, out);
		if (audio_)
			DrainCodec(audio_, true, out);
	}

	void Close() override {
		if (video_) {
			AMediaCodec_stop(video_);
			AMediaCodec_delete(video_);
			video_ = nullptr;
		}
		if (audio_) {
			AMediaCodec_stop(audio_);
			AMediaCodec_delete(audio_);
			audio_ = nullptr;
		}
	}

	std::string Name() const override { return name_; }
	bool IsHardware() const override { return hardware_; }
	bool HasAudio() const override { return hasAudio_; }

private:
	AMediaCodec *CreateVideoCodec(bool software) {
		if (software) {
			for (const char *n : { "c2.android.avc.encoder", "OMX.google.h264.encoder" }) {
				AMediaCodec *c = AMediaCodec_createCodecByName(n);
				if (c)
					return c;
			}
			return nullptr;
		}
		return AMediaCodec_createEncoderByType("video/avc");
	}

	bool OpenVideo(bool software, std::string *error) {
		// Try NV12 then I420; with Baseline profile+level, then CBR off, then the
		// encoder's own defaults (some encoders reject one or the other).
		// ACodec refuses a profile without a level, so both are always given.
		const int32_t colorFormats[] = { COLOR_FormatYUV420SemiPlanar, COLOR_FormatYUV420Planar };
		const int32_t level = (cfg_.width >= 1920 && cfg_.fps > 30) ? 0x2000 /* 4.2 */ : 0x1000 /* 4.1 */;
		for (int32_t color : colorFormats) {
			for (int attempt = 0; attempt < 3; ++attempt) {
				const bool cbr = attempt == 0;
				const bool setProfile = attempt < 2;
				video_ = CreateVideoCodec(software);
				if (!video_) {
					*error = "no H.264 encoder on this device";
					return false;
				}
				AMediaFormat *fmt = AMediaFormat_new();
				AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "video/avc");
				AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, cfg_.width);
				AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, cfg_.height);
				AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_BIT_RATE, cfg_.videoBitrateKbps * 1000);
				AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_FRAME_RATE, cfg_.fps);
				AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 1);
				AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, color);
				// Baseline: no B-frames, so decode order is presentation order.
				if (setProfile) {
					AMediaFormat_setInt32(fmt, "profile", AVCProfileBaseline);
					AMediaFormat_setInt32(fmt, "level", level);
				}
				if (cbr)
					AMediaFormat_setInt32(fmt, "bitrate-mode", BITRATE_MODE_CBR);
				media_status_t st = AMediaCodec_configure(video_, fmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
				AMediaFormat_delete(fmt);
				if (st == AMEDIA_OK && AMediaCodec_start(video_) == AMEDIA_OK) {
					semiPlanar_ = color == COLOR_FormatYUV420SemiPlanar;
					yStride_ = cfg_.width;
					sliceHeight_ = cfg_.height;
					if (Extras().getInputFormat) {
						AMediaFormat *in = Extras().getInputFormat(video_);
						if (in) {
							int32_t v = 0;
							if (AMediaFormat_getInt32(in, "stride", &v) && v >= cfg_.width)
								yStride_ = v;
							if (AMediaFormat_getInt32(in, "slice-height", &v) && v >= cfg_.height)
								sliceHeight_ = v;
							AMediaFormat_delete(in);
						}
					}
					name_ = CodecName(video_);
					hardware_ = !name_.empty() ? !IsSoftwareCodecName(name_) : !software;
					if (name_.empty())
						name_ = software ? kSoftwareName : "MediaCodec H.264";
					INFO_LOG(Log::System, "Capture: video encoder '%s' %dx%d stride %d slice %d %s, %d fps %d kbps",
						name_.c_str(), cfg_.width, cfg_.height, yStride_, sliceHeight_, semiPlanar_ ? "NV12" : "I420", cfg_.fps, cfg_.videoBitrateKbps);
					return true;
				}
				AMediaCodec_delete(video_);
				video_ = nullptr;
			}
		}
		*error = "the H.264 encoder rejected " + std::to_string(cfg_.width) + "x" + std::to_string(cfg_.height);
		return false;
	}

	bool OpenAudio() {
		audio_ = AMediaCodec_createEncoderByType("audio/mp4a-latm");
		if (!audio_)
			return false;
		AMediaFormat *fmt = AMediaFormat_new();
		AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
		AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_AAC_PROFILE, 2);  // AAC LC
		AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_SAMPLE_RATE, cfg_.sampleRate);
		AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_CHANNEL_COUNT, cfg_.channels);
		AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_BIT_RATE, cfg_.audioBitrateKbps * 1000);
		AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, 16384);
		media_status_t st = AMediaCodec_configure(audio_, fmt, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
		AMediaFormat_delete(fmt);
		if (st != AMEDIA_OK || AMediaCodec_start(audio_) != AMEDIA_OK) {
			AMediaCodec_delete(audio_);
			audio_ = nullptr;
			return false;
		}
		return true;
	}

	void DrainCodec(AMediaCodec *codec, bool isAudio, const OutputFn &out) {
		for (int i = 0; i < 32; ++i) {
			AMediaCodecBufferInfo info{};
			ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, 0);
			if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER)
				return;
			if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED || index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED)
				continue;
			if (index < 0)
				return;
			size_t size = 0;
			uint8_t *data = AMediaCodec_getOutputBuffer(codec, index, &size);
			if (data && info.size > 0 && (size_t)(info.offset + info.size) <= size) {
				const uint8_t *p = data + info.offset;
				const bool config = (info.flags & BUFFER_FLAG_CODEC_CONFIG) != 0;
				if (isAudio) {
					out(config ? OutputKind::AUDIO_CONFIG : OutputKind::AUDIO, p, info.size, info.presentationTimeUs, true);
				} else {
					out(config ? OutputKind::VIDEO_CONFIG : OutputKind::VIDEO, p, info.size, info.presentationTimeUs,
						(info.flags & BUFFER_FLAG_KEY_FRAME) != 0);
				}
			}
			AMediaCodec_releaseOutputBuffer(codec, index, false);
		}
	}

	EncoderConfig cfg_;
	AMediaCodec *video_ = nullptr;
	OutputFn out_;  // Last output sink, so EncodeVideo can drain while it waits.
	AMediaCodec *audio_ = nullptr;
	std::string name_;
	bool hardware_ = false;
	bool hasAudio_ = false;
	bool semiPlanar_ = true;
	int yStride_ = 0;
	int sliceHeight_ = 0;
};

}  // namespace

std::unique_ptr<EncoderBackend> CreatePlatformEncoder() {
	return std::unique_ptr<EncoderBackend>(new MediaCodecEncoder());
}

std::vector<std::string> ListPlatformEncoders() {
	return { kSoftwareName };
}

}  // namespace Capture

#endif
