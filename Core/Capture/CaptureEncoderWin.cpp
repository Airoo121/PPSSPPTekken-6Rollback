// Windows encoder backend for Video Capture & Instant Replay: Media Foundation.
// H.264 through the system's hardware encoder MFT (NVIDIA NVENC, AMD AMF, Intel
// Quick Sync expose themselves as MFTs) with the Microsoft software MFT as a
// fallback, and AAC through the system AAC encoder MFT. No extra dependencies.

#include "ppsspp_config.h"

#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)

#include "Common/CommonWindows.h"

#include <initguid.h>
#include <strmif.h>
#include <codecapi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <deque>
#include <mutex>

#include "Common/Data/Encoding/Utf8.h"
#include "Common/Log.h"
#include "Core/Capture/CaptureEncoder.h"
#include "Core/Capture/CaptureTypes.h"

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfuuid.lib")

using Microsoft::WRL::ComPtr;

namespace Capture {

namespace {

const char *kSoftwareName = "Microsoft H.264 (software)";

struct ComScope {
	ComScope() {
		HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		owns = SUCCEEDED(hr);
	}
	~ComScope() {
		if (owns)
			CoUninitialize();
	}
	bool owns = false;
};

struct MFScope {
	MFScope() { ok = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)); }
	~MFScope() {
		if (ok)
			MFShutdown();
	}
	bool ok = false;
};

std::string ActivateName(IMFActivate *activate) {
	WCHAR *name = nullptr;
	UINT32 len = 0;
	std::string result;
	if (SUCCEEDED(activate->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &name, &len)) && name) {
		result = ConvertWStringToUTF8(name);
		CoTaskMemFree(name);
	}
	return result;
}

// Enumerates H.264 encoder MFTs. flags: MFT_ENUM_FLAG_HARDWARE or MFT_ENUM_FLAG_SYNCMFT.
std::vector<ComPtr<IMFActivate>> EnumH264(UINT32 flags) {
	std::vector<ComPtr<IMFActivate>> result;
	MFT_REGISTER_TYPE_INFO inInfo = { MFMediaType_Video, MFVideoFormat_NV12 };
	MFT_REGISTER_TYPE_INFO outInfo = { MFMediaType_Video, MFVideoFormat_H264 };
	IMFActivate **activates = nullptr;
	UINT32 count = 0;
	HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags | MFT_ENUM_FLAG_SORTANDFILTER, &inInfo, &outInfo, &activates, &count);
	if (SUCCEEDED(hr)) {
		for (UINT32 i = 0; i < count; ++i) {
			result.emplace_back(activates[i]);
			activates[i]->Release();
		}
		CoTaskMemFree(activates);
	}
	return result;
}

void SetCodecValue(ICodecAPI *api, const GUID &key, UINT32 value) {
	if (!api)
		return;
	VARIANT v;
	VariantInit(&v);
	v.vt = VT_UI4;
	v.ulVal = value;
	api->SetValue(&key, &v);
}

void SetCodecBool(ICodecAPI *api, const GUID &key, bool value) {
	if (!api)
		return;
	VARIANT v;
	VariantInit(&v);
	v.vt = VT_BOOL;
	v.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
	api->SetValue(&key, &v);
}

class MFEncoder : public EncoderBackend {
public:
	MFEncoder() {
		// Output pulled while encoding (encoder full) is kept until the next Drain.
		stashFn_ = [this](OutputKind kind, const uint8_t *data, size_t size, int64_t ptsUs, bool keyframe) {
			stash_.push_back({ kind, std::vector<uint8_t>(data, data + size), ptsUs, keyframe });
		};
	}
	~MFEncoder() override { Close(); }

	bool Open(const EncoderConfig &config, std::string *error) override {
		com_.reset(new ComScope());
		mf_.reset(new MFScope());
		if (!mf_->ok) {
			*error = "Media Foundation is not available (Windows N edition without the Media Feature Pack?)";
			return false;
		}
		cfg_ = config;

		bool opened = false;
		const bool wantSoftware = config.encoderName == kSoftwareName;
		if (!wantSoftware) {
			for (auto &activate : EnumH264(MFT_ENUM_FLAG_HARDWARE)) {
				std::string name = ActivateName(activate.Get());
				if (!config.encoderName.empty() && name != config.encoderName)
					continue;
				if (OpenVideo(activate.Get(), true)) {
					name_ = name;
					hardware_ = true;
					opened = true;
					break;
				}
				CloseVideo();
			}
		}
		if (!opened) {
			for (auto &activate : EnumH264(MFT_ENUM_FLAG_SYNCMFT)) {
				if (OpenVideo(activate.Get(), false)) {
					name_ = kSoftwareName;
					hardware_ = false;
					opened = true;
					break;
				}
				CloseVideo();
			}
		}
		if (!opened) {
			*error = "no H.264 encoder could be opened";
			return false;
		}
		INFO_LOG(Log::System, "Capture: video encoder '%s' (%s), %dx%d %d fps %d kbps", name_.c_str(),
			hardware_ ? "hardware" : "software", cfg_.width, cfg_.height, cfg_.fps, cfg_.videoBitrateKbps);

		hasAudio_ = config.audio && OpenAudio();
		if (config.audio && !hasAudio_)
			WARN_LOG(Log::System, "Capture: AAC encoder unavailable for %d Hz, recording without audio", cfg_.sampleRate);
		nv12_.resize((size_t)cfg_.width * cfg_.height * 3 / 2);
		return true;
	}

	bool EncodeVideo(const uint8_t *rgba, int stride, int64_t ptsUs, bool forceKeyframe) override {
		if (!video_)
			return false;
		const int w = cfg_.width, h = cfg_.height;
		const DWORD size = (DWORD)(w * h * 3 / 2);
		ComPtr<IMFMediaBuffer> buffer;
		if (FAILED(MFCreateMemoryBuffer(size, &buffer)))
			return false;
		BYTE *dst = nullptr;
		if (FAILED(buffer->Lock(&dst, nullptr, nullptr)))
			return false;
		RgbaToNv12(rgba, w, h, stride, dst, w, dst + w * h, w);
		buffer->Unlock();
		buffer->SetCurrentLength(size);

		ComPtr<IMFSample> sample;
		if (FAILED(MFCreateSample(&sample)))
			return false;
		sample->AddBuffer(buffer.Get());
		sample->SetSampleTime(ptsUs * 10);
		sample->SetSampleDuration(10000000LL / std::max(1, cfg_.fps));

		if (forceKeyframe)
			SetCodecValue(videoCodec_.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1);

		if (videoAsync_) {
			// Input is only accepted after METransformNeedInput. Keep at most two
			// waiting; beyond that the encoder is behind and the frame is dropped.
			if (pendingVideo_.size() >= 2)
				pendingVideo_.pop_front();
			pendingVideo_.push_back(sample);
			PumpVideoEvents(&stashFn_);
			return true;
		}
		HRESULT hr = video_->ProcessInput(videoInId_, sample.Get(), 0);
		if (hr == MF_E_NOTACCEPTING) {
			DrainVideoSync(&stashFn_);
			hr = video_->ProcessInput(videoInId_, sample.Get(), 0);
		}
		return SUCCEEDED(hr);
	}

	bool EncodeAudio(const int16_t *pcm, int frames, int64_t ptsUs) override {
		if (!audio_)
			return false;
		const DWORD size = (DWORD)(frames * cfg_.channels * sizeof(int16_t));
		ComPtr<IMFMediaBuffer> buffer;
		if (FAILED(MFCreateMemoryBuffer(size, &buffer)))
			return false;
		BYTE *dst = nullptr;
		if (FAILED(buffer->Lock(&dst, nullptr, nullptr)))
			return false;
		memcpy(dst, pcm, size);
		buffer->Unlock();
		buffer->SetCurrentLength(size);
		ComPtr<IMFSample> sample;
		if (FAILED(MFCreateSample(&sample)))
			return false;
		sample->AddBuffer(buffer.Get());
		sample->SetSampleTime(ptsUs * 10);
		sample->SetSampleDuration((LONGLONG)frames * 10000000LL / cfg_.sampleRate);
		HRESULT hr = audio_->ProcessInput(0, sample.Get(), 0);
		if (hr == MF_E_NOTACCEPTING) {
			DrainAudio(stashFn_);
			hr = audio_->ProcessInput(0, sample.Get(), 0);
		}
		return SUCCEEDED(hr);
	}

	void Drain(const OutputFn &out) override {
		if (video_) {
			if (videoAsync_)
				PumpVideoEvents(&stashFn_);
			else
				DrainVideoSync(&stashFn_);
		}
		if (audio_)
			DrainAudio(stashFn_);
		for (const Stashed &s : stash_)
			out(s.kind, s.data.data(), s.data.size(), s.ptsUs, s.keyframe);
		stash_.clear();
	}

	void Close() override {
		if (video_) {
			video_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
			video_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
		}
		CloseVideo();
		audio_.Reset();
		mf_.reset();
		com_.reset();
	}

	std::string Name() const override { return name_; }
	bool IsHardware() const override { return hardware_; }
	bool HasAudio() const override { return hasAudio_; }

private:
	bool OpenVideo(IMFActivate *activate, bool hardware) {
		activate_ = activate;
		if (FAILED(activate->ActivateObject(IID_PPV_ARGS(&video_))))
			return false;

		videoAsync_ = false;
		ComPtr<IMFAttributes> attrs;
		if (SUCCEEDED(video_->GetAttributes(&attrs)) && attrs) {
			UINT32 isAsync = 0;
			if (SUCCEEDED(attrs->GetUINT32(MF_TRANSFORM_ASYNC, &isAsync)) && isAsync) {
				attrs->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
				videoAsync_ = true;
			}
		}
		if (videoAsync_ && FAILED(video_.As(&videoEvents_)))
			return false;

		DWORD inIds[1] = {}, outIds[1] = {};
		if (SUCCEEDED(video_->GetStreamIDs(1, inIds, 1, outIds))) {
			videoInId_ = inIds[0];
			videoOutId_ = outIds[0];
		} else {
			videoInId_ = 0;
			videoOutId_ = 0;
		}

		video_.As(&videoCodec_);
		if (videoCodec_) {
			SetCodecValue(videoCodec_.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
			SetCodecValue(videoCodec_.Get(), CODECAPI_AVEncCommonMeanBitRate, (UINT32)cfg_.videoBitrateKbps * 1000);
			SetCodecValue(videoCodec_.Get(), CODECAPI_AVEncMPVGOPSize, (UINT32)cfg_.fps);  // 1 s keyframe interval
			SetCodecValue(videoCodec_.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
			SetCodecBool(videoCodec_.Get(), CODECAPI_AVLowLatencyMode, true);
		}

		// Baseline has no B-frames, so decode order is presentation order. Fall back
		// to Main (with B-frames off) for encoders that refuse Baseline.
		bool typesSet = false;
		for (UINT32 profile : { (UINT32)eAVEncH264VProfile_Base, (UINT32)eAVEncH264VProfile_Main }) {
			ComPtr<IMFMediaType> outType;
			MFCreateMediaType(&outType);
			outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			outType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
			outType->SetUINT32(MF_MT_AVG_BITRATE, (UINT32)cfg_.videoBitrateKbps * 1000);
			MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, cfg_.width, cfg_.height);
			MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, cfg_.fps, 1);
			MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
			outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
			outType->SetUINT32(MF_MT_MPEG2_PROFILE, profile);
			if (FAILED(video_->SetOutputType(videoOutId_, outType.Get(), 0)))
				continue;

			ComPtr<IMFMediaType> inType;
			MFCreateMediaType(&inType);
			inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
			MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, cfg_.width, cfg_.height);
			MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, cfg_.fps, 1);
			MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
			inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
			if (FAILED(video_->SetInputType(videoInId_, inType.Get(), 0)))
				continue;
			typesSet = true;
			break;
		}
		if (!typesSet)
			return false;

		MFT_OUTPUT_STREAM_INFO info{};
		if (SUCCEEDED(video_->GetOutputStreamInfo(videoOutId_, &info))) {
			videoProvidesSamples_ = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
			videoOutSize_ = std::max<DWORD>(info.cbSize, (DWORD)(cfg_.width * cfg_.height * 3 / 2));
		}

		if (FAILED(video_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0)) ||
			FAILED(video_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0)) ||
			FAILED(video_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0))) {
			return false;
		}
		sentConfig_ = false;
		needInput_ = 0;
		(void)hardware;
		return true;
	}

	void CloseVideo() {
		pendingVideo_.clear();
		videoEvents_.Reset();
		videoCodec_.Reset();
		video_.Reset();
		if (activate_) {
			activate_->ShutdownObject();
			activate_.Reset();
		}
	}

	bool OpenAudio() {
		if (cfg_.sampleRate != 44100 && cfg_.sampleRate != 48000)
			return false;
		MFT_REGISTER_TYPE_INFO inInfo = { MFMediaType_Audio, MFAudioFormat_PCM };
		MFT_REGISTER_TYPE_INFO outInfo = { MFMediaType_Audio, MFAudioFormat_AAC };
		IMFActivate **activates = nullptr;
		UINT32 count = 0;
		if (FAILED(MFTEnumEx(MFT_CATEGORY_AUDIO_ENCODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &inInfo, &outInfo, &activates, &count)) || count == 0)
			return false;
		HRESULT hr = activates[0]->ActivateObject(IID_PPV_ARGS(&audio_));
		for (UINT32 i = 0; i < count; ++i)
			activates[i]->Release();
		CoTaskMemFree(activates);
		if (FAILED(hr))
			return false;

		ComPtr<IMFMediaType> outType;
		MFCreateMediaType(&outType);
		outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
		outType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
		outType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
		outType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, cfg_.sampleRate);
		outType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, cfg_.channels);
		outType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 20000);  // 160 kbps
		outType->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);  // raw AAC
		outType->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);

		ComPtr<IMFMediaType> inType;
		MFCreateMediaType(&inType);
		inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
		inType->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
		inType->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
		inType->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, cfg_.sampleRate);
		inType->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, cfg_.channels);
		inType->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, cfg_.channels * 2);
		inType->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, cfg_.sampleRate * cfg_.channels * 2);

		bool ok = SUCCEEDED(audio_->SetOutputType(0, outType.Get(), 0)) && SUCCEEDED(audio_->SetInputType(0, inType.Get(), 0));
		if (!ok) {
			// Some versions want the input type first.
			ok = SUCCEEDED(audio_->SetInputType(0, inType.Get(), 0)) && SUCCEEDED(audio_->SetOutputType(0, outType.Get(), 0));
		}
		if (!ok) {
			audio_.Reset();
			return false;
		}
		MFT_OUTPUT_STREAM_INFO info{};
		audio_->GetOutputStreamInfo(0, &info);
		audioOutSize_ = std::max<DWORD>(info.cbSize, 8192);
		audio_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
		audio_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
		return true;
	}

	void EmitVideoSample(IMFSample *sample, const OutputFn *out) {
		if (!sample || !out)
			return;
		if (!sentConfig_) {
			// Some encoders only publish SPS/PPS on the output type.
			ComPtr<IMFMediaType> type;
			if (SUCCEEDED(video_->GetOutputCurrentType(videoOutId_, &type))) {
				UINT32 blobSize = 0;
				if (SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &blobSize)) && blobSize > 0) {
					std::vector<uint8_t> blob(blobSize);
					if (SUCCEEDED(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, blob.data(), blobSize, nullptr)))
						(*out)(OutputKind::VIDEO_CONFIG, blob.data(), blob.size(), 0, false);
				}
			}
			sentConfig_ = true;
		}
		ComPtr<IMFMediaBuffer> buffer;
		if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
			return;
		BYTE *data = nullptr;
		DWORD len = 0;
		if (FAILED(buffer->Lock(&data, nullptr, &len)))
			return;
		LONGLONG time = 0;
		sample->GetSampleTime(&time);
		UINT32 clean = 0;
		sample->GetUINT32(MFSampleExtension_CleanPoint, &clean);
		(*out)(OutputKind::VIDEO, data, len, time / 10, clean != 0);
		buffer->Unlock();
	}

	// Returns false when the encoder needs more input (or failed).
	bool ProcessVideoOutput(const OutputFn *out) {
		MFT_OUTPUT_DATA_BUFFER output{};
		output.dwStreamID = videoOutId_;
		ComPtr<IMFSample> ownSample;
		if (!videoProvidesSamples_) {
			ComPtr<IMFMediaBuffer> buffer;
			if (FAILED(MFCreateMemoryBuffer(videoOutSize_, &buffer)) || FAILED(MFCreateSample(&ownSample)))
				return false;
			ownSample->AddBuffer(buffer.Get());
			output.pSample = ownSample.Get();
		}
		DWORD status = 0;
		HRESULT hr = video_->ProcessOutput(0, 1, &output, &status);
		if (output.pEvents)
			output.pEvents->Release();
		if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
			ComPtr<IMFMediaType> type;
			if (SUCCEEDED(video_->GetOutputAvailableType(videoOutId_, 0, &type)))
				video_->SetOutputType(videoOutId_, type.Get(), 0);
			sentConfig_ = false;
			if (videoProvidesSamples_ && output.pSample)
				output.pSample->Release();
			return true;
		}
		if (FAILED(hr)) {
			if (videoProvidesSamples_ && output.pSample)
				output.pSample->Release();
			return false;
		}
		EmitVideoSample(output.pSample, out);
		if (videoProvidesSamples_ && output.pSample)
			output.pSample->Release();
		return true;
	}

	void DrainVideoSync(const OutputFn *out) {
		for (int i = 0; i < 16; ++i) {
			if (!ProcessVideoOutput(out))
				break;
		}
	}

	void PumpVideoEvents(const OutputFn *out) {
		for (int i = 0; i < 32; ++i) {
			ComPtr<IMFMediaEvent> event;
			if (videoEvents_->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event) != S_OK || !event)
				break;
			MediaEventType type = MEUnknown;
			event->GetType(&type);
			if (type == METransformNeedInput) {
				needInput_++;
			} else if (type == METransformHaveOutput) {
				ProcessVideoOutput(out);
			}
		}
		while (needInput_ > 0 && !pendingVideo_.empty()) {
			ComPtr<IMFSample> sample = pendingVideo_.front();
			pendingVideo_.pop_front();
			if (SUCCEEDED(video_->ProcessInput(videoInId_, sample.Get(), 0)))
				needInput_--;
		}
	}

	void DrainAudio(const OutputFn &out) {
		for (int i = 0; i < 16; ++i) {
			ComPtr<IMFMediaBuffer> buffer;
			ComPtr<IMFSample> sample;
			if (FAILED(MFCreateMemoryBuffer(audioOutSize_, &buffer)) || FAILED(MFCreateSample(&sample)))
				return;
			sample->AddBuffer(buffer.Get());
			MFT_OUTPUT_DATA_BUFFER output{};
			output.dwStreamID = 0;
			output.pSample = sample.Get();
			DWORD status = 0;
			HRESULT hr = audio_->ProcessOutput(0, 1, &output, &status);
			if (output.pEvents)
				output.pEvents->Release();
			if (FAILED(hr))
				break;
			ComPtr<IMFMediaBuffer> contiguous;
			if (FAILED(sample->ConvertToContiguousBuffer(&contiguous)))
				continue;
			BYTE *data = nullptr;
			DWORD len = 0;
			if (SUCCEEDED(contiguous->Lock(&data, nullptr, &len))) {
				LONGLONG time = 0;
				sample->GetSampleTime(&time);
				if (len > 0)
					out(OutputKind::AUDIO, data, len, time / 10, true);
				contiguous->Unlock();
			}
		}
	}

	EncoderConfig cfg_;
	std::unique_ptr<ComScope> com_;
	std::unique_ptr<MFScope> mf_;
	std::string name_;
	bool hardware_ = false;
	bool hasAudio_ = false;

	ComPtr<IMFActivate> activate_;
	ComPtr<IMFTransform> video_;
	ComPtr<IMFMediaEventGenerator> videoEvents_;
	ComPtr<ICodecAPI> videoCodec_;
	DWORD videoInId_ = 0;
	DWORD videoOutId_ = 0;
	bool videoAsync_ = false;
	bool videoProvidesSamples_ = false;
	DWORD videoOutSize_ = 0;
	int needInput_ = 0;
	bool sentConfig_ = false;
	std::deque<ComPtr<IMFSample>> pendingVideo_;

	ComPtr<IMFTransform> audio_;
	DWORD audioOutSize_ = 8192;
	struct Stashed {
		OutputKind kind;
		std::vector<uint8_t> data;
		int64_t ptsUs;
		bool keyframe;
	};
	std::vector<Stashed> stash_;
	OutputFn stashFn_;

	std::vector<uint8_t> nv12_;
};

}  // namespace

std::unique_ptr<EncoderBackend> CreatePlatformEncoder() {
	return std::unique_ptr<EncoderBackend>(new MFEncoder());
}

std::vector<std::string> ListPlatformEncoders() {
	static std::mutex mutex;
	static std::vector<std::string> cached;
	static bool listed = false;
	std::lock_guard<std::mutex> guard(mutex);
	if (!listed) {
		ComScope com;
		MFScope mf;
		if (mf.ok) {
			for (auto &activate : EnumH264(MFT_ENUM_FLAG_HARDWARE)) {
				std::string name = ActivateName(activate.Get());
				if (!name.empty())
					cached.push_back(name);
			}
		}
		cached.push_back(kSoftwareName);
		listed = true;
	}
	return cached;
}

}  // namespace Capture

#endif
