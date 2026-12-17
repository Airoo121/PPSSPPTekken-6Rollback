// Video Capture & Instant Replay manager. See Capture.h for the threading model.

#include "ppsspp_config.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include "Common/CommonWindows.h"
#include <shlobj.h>
#endif

#include "Common/Data/Encoding/Utf8.h"
#include "Common/Data/Text/I18n.h"
#include "Common/File/DiskFree.h"
#include "Common/File/FileUtil.h"
#include "Common/Log.h"
#include "Common/System/OSD.h"
#include "Common/System/Request.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/TimeUtil.h"
#include "Core/Capture/Capture.h"
#include "Core/Capture/CaptureEncoder.h"
#include "Core/Capture/CaptureMp4.h"
#include "Core/Capture/CaptureTypes.h"
#include "Core/Config.h"
#include "Core/ELF/ParamSFO.h"
#include "Core/HW/Display.h"
#include "Core/KeyMap.h"
#include "Core/System.h"

namespace Capture {

namespace {

enum class NoticeType { INFO, SUCCESS, WARNING, ERROR_ };

struct Notice {
	NoticeType type;
	std::string text;
	std::string path;  // Click to show in folder (desktop).
};

enum class RecState { IDLE, PENDING, ACTIVE };

struct OutputParams {
	std::vector<uint8_t> sps;
	std::vector<uint8_t> pps;
	std::vector<uint8_t> asc;
	int width = 0;
	int height = 0;
	int sampleRate = 0;
	int channels = 2;
	bool audio = false;
	uint32_t generation = 0;
};

// Writes one MP4 on its own thread so slow storage never stalls the encoder.
class RecordingWriter {
public:
	~RecordingWriter() { Stop(false); }

	bool Start(const Path &path, const OutputParams &params) {
		path_ = path;
		params_ = params;
		failed_ = false;
		finished_ = false;
		queuedBytes_ = 0;
		stop_ = false;
		thread_ = std::thread([this] { Run(); });
		return true;
	}

	// False when the writer has fallen too far behind or failed.
	bool Enqueue(const EncodedPacket &p) {
		std::lock_guard<std::mutex> guard(mutex_);
		if (failed_)
			return false;
		if (queuedBytes_ + p.Size() > kMaxQueuedBytes) {
			failed_ = true;
			error_ = "storage is too slow";
			cv_.notify_one();
			return false;
		}
		queue_.push_back(p);
		queuedBytes_ += p.Size();
		cv_.notify_one();
		return true;
	}

	// Finalizes (or abandons) the file and joins the thread.
	bool Stop(bool finish) {
		if (!thread_.joinable())
			return finished_;
		{
			std::lock_guard<std::mutex> guard(mutex_);
			stop_ = true;
			finish_ = finish;
			cv_.notify_one();
		}
		thread_.join();
		return finished_;
	}

	bool Failed() {
		std::lock_guard<std::mutex> guard(mutex_);
		return failed_;
	}
	std::string Error() {
		std::lock_guard<std::mutex> guard(mutex_);
		return error_;
	}
	const Path &GetPath() const { return path_; }

private:
	static constexpr size_t kMaxQueuedBytes = 64 * 1024 * 1024;

	void Run() {
		SetCurrentThreadName("CaptureWriter");
		FILE *f = File::OpenCFile(path_, "wb");
		Mp4Writer writer;
		bool ok = f != nullptr;
		if (ok) {
			Mp4VideoParams vp;
			vp.width = params_.width;
			vp.height = params_.height;
			vp.sps = params_.sps;
			vp.pps = params_.pps;
			Mp4AudioParams ap;
			ap.sampleRate = params_.sampleRate;
			ap.channels = params_.channels;
			ap.audioSpecificConfig = params_.asc;
			ok = writer.Open(f, vp, params_.audio ? &ap : nullptr);
			if (!ok)
				fclose(f);
		}
		if (!ok) {
			std::lock_guard<std::mutex> guard(mutex_);
			failed_ = true;
			error_ = "could not create the file";
		}

		while (true) {
			std::deque<EncodedPacket> batch;
			bool stopNow;
			bool finishNow;
			{
				std::unique_lock<std::mutex> lock(mutex_);
				cv_.wait(lock, [&] { return stop_ || !queue_.empty(); });
				batch.swap(queue_);
				queuedBytes_ = 0;
				stopNow = stop_;
				finishNow = finish_;
			}
			if (ok) {
				for (const EncodedPacket &p : batch) {
					if (p.audio)
						ok = writer.WriteAudio(p.data->data(), p.data->size(), p.ptsUs);
					else
						ok = writer.WriteVideo(p.data->data(), p.data->size(), p.ptsUs, p.keyframe);
					if (!ok)
						break;
				}
				if (!ok) {
					std::lock_guard<std::mutex> guard(mutex_);
					failed_ = true;
					error_ = "write failed (disk full?)";
				}
			}
			if (stopNow) {
				bool done = false;
				if (ok && finishNow && writer.VideoSamples() > 0) {
					done = writer.Finish();
				} else {
					writer.Abort();
				}
				if (!done)
					File::Delete(path_, true);
				std::lock_guard<std::mutex> guard(mutex_);
				finished_ = done;
				if (!done && error_.empty())
					error_ = "nothing was recorded";
				return;
			}
		}
	}

	Path path_;
	OutputParams params_;
	std::thread thread_;
	std::mutex mutex_;
	std::condition_variable cv_;
	std::deque<EncodedPacket> queue_;
	size_t queuedBytes_ = 0;
	bool stop_ = false;
	bool finish_ = true;
	bool failed_ = false;
	bool finished_ = false;
	std::string error_;
};

struct ExportJob {
	std::vector<EncodedPacket> packets;
	OutputParams params;
	Path path;
};

struct AudioBlock {
	int64_t timeUs;
	int frames;
};

struct Manager {
	std::mutex mutex;
	std::condition_variable cv;

	// Encoder lifecycle (UI thread decides, encoder thread runs).
	std::thread encoderThread;
	std::atomic<bool> stopEncoder{ false };
	bool encoderRunning = false;
	EncoderConfig activeConfig;
	EncoderConfig failedConfig;
	bool haveFailedConfig = false;
	uint32_t generation = 0;
	std::string encoderName;
	bool encoderHardware = false;
	std::atomic<bool> encoderReady{ false };
	std::atomic<bool> forceKeyframe{ false };

	// Frames (render thread -> encoder thread).
	std::vector<std::unique_ptr<FrameBuffer>> allFrames;
	std::vector<FrameBuffer *> freeFrames;
	std::deque<std::pair<FrameBuffer *, int64_t>> frameQueue;
	int maxQueuedFrames = 2;
	std::atomic<int> droppedFrames{ 0 };
	std::atomic<int> capturedFrames{ 0 };

	// Render thread pacing.
	std::atomic<bool> wantFrames{ false };
	std::atomic<int> captureWidth{ 0 };
	std::atomic<int> captureHeight{ 0 };
	std::atomic<int> effectiveFps{ 30 };
	// Cadence clock (render thread only). Frames are picked by emulated frame
	// (vblank) count and stamped on an even grid of the PSP's 59.94 Hz frame
	// time, which is slowly pulled toward the wall clock so audio stays in sync.
	bool cadenceValid = false;
	int64_t lastSlot = 0;
	double cadenceUs = 0.0;      // Timestamp of the last captured frame (smoothed).
	double cadencePeriodUs = 0.0;  // Current frame period estimate.
	int64_t lastPtsUs = 0;
	int cadenceFps = 0;  // Capture rate the clock runs at; a change restarts it.
	std::atomic<int> renderSupport{ -1 };  // -1 unknown, 0 no, 1 yes
	std::string renderReason;

	// Audio (audio thread -> encoder thread).
	std::atomic<bool> wantAudio{ false };
	std::atomic<int> lastAudioRate{ 0 };
	std::vector<int16_t> audioSamples;
	std::deque<AudioBlock> audioBlocks;

	// Output state (encoder thread writes, others read under the mutex).
	OutputParams params;
	ReplayBuffer replay;
	bool replayEnabled = false;

	// Recording.
	RecState recState = RecState::IDLE;
	bool recordingRequested = false;
	int64_t recStartUs = 0;
	std::unique_ptr<RecordingWriter> writer;
	Path pendingRecordingPath;

	// Replay exports.
	std::deque<ExportJob> exportQueue;
	std::thread exportThread;
	bool exportRunning = false;

	// Notifications (any thread -> UI thread).
	std::vector<Notice> notices;

	// Adaptive quality bookkeeping (UI thread).
	double lastQualityCheck = 0.0;
	int lastDropped = 0;
	int lastCaptured = 0;
	bool qualityReduced = false;
};

Manager *g_manager = nullptr;

Manager &M() {
	return *g_manager;
}

void PostNotice(NoticeType type, const std::string &text, const std::string &path = "") {
	if (!g_manager)
		return;
	std::lock_guard<std::mutex> guard(M().mutex);
	M().notices.push_back({ type, text, path });
}

std::string T(const char *key) {
	auto sy = GetI18NCategory(I18NCat::SYSTEM);
	return std::string(sy->T(key));
}

#ifdef _WIN32
Path VideosFolder() {
	PWSTR raw = nullptr;
	Path result;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &raw)) && raw) {
		result = Path(ConvertWStringToUTF8(raw));
	}
	if (raw)
		CoTaskMemFree(raw);
	return result;
}
#endif

Path BaseDirectory() {
#if PPSSPP_PLATFORM(ANDROID)
	// Written privately, then moved into the shared Movies collection by MediaStore.
	return g_Config.appCacheDirectory / "capture";
#else
	if (!g_Config.sCaptureDirectory.empty())
		return Path(g_Config.sCaptureDirectory);
#ifdef _WIN32
	Path videos = VideosFolder();
	if (!videos.empty())
		return videos / "PPSSPP";
#else
	const char *home = getenv("HOME");
	if (home)
		return Path(home) / "Videos" / "PPSSPP";
#endif
	return GetSysDirectory(DIRECTORY_SCREENSHOT) / ".." / "VIDEO";
#endif
}

const char *Subfolder(bool replay) {
	return replay ? "Instant Replay" : "Recordings";
}

// Unique, timestamped file name; never overwrites.
Path MakeOutputPath(bool replay, std::string *error) {
	Path dir = BaseDirectory() / Subfolder(replay);
	if (!File::Exists(dir) && !File::CreateFullPath(dir)) {
		*error = "cannot create folder " + dir.ToVisualString();
		return Path();
	}
	std::string prefix = g_paramSFO.GetDiscID();
	if (prefix.empty())
		prefix = "PPSSPP";
	time_t now = time(nullptr);
	struct tm local {};
#ifdef _WIN32
	localtime_s(&local, &now);
#else
	localtime_r(&now, &local);
#endif
	char stamp[64];
	strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &local);
	std::string base = prefix + "_" + (replay ? "Replay_" : "Recording_") + stamp;
	Path path = dir / (base + ".mp4");
	for (int i = 2; File::Exists(path) && i < 1000; ++i)
		path = dir / (base + "_" + std::to_string(i) + ".mp4");
	return path;
}

bool EnoughSpace(const Path &dir, int64_t needBytes) {
	int64_t space = 0;
	if (!free_disk_space(dir, space))
		return true;  // Unknown: try anyway, write errors are still reported.
	return space > needBytes;
}

void PublishFinished(const Path &path, bool replay) {
#if PPSSPP_PLATFORM(ANDROID)
	// v1.0.5: a folder chosen in Video Capture settings (a content URI with a
	// persisted permission). Movies/PPSSPP stays the default and the fallback.
	std::string destination = std::string("PPSSPP/") + Subfolder(replay);
	if (!g_Config.sCaptureDirectory.empty())
		destination += "|" + g_Config.sCaptureDirectory;
	System_PublishCaptureVideo(path.ToString(), destination);
#else
	(void)path;
	(void)replay;
#endif
}

EncoderConfig BuildConfig() {
	EncoderConfig cfg;
	ResolutionSize(g_Config.iCaptureResolution, &cfg.width, &cfg.height);
	cfg.fps = g_Config.iCaptureFps >= 60 ? 60 : 30;
	cfg.videoBitrateKbps = BitrateKbps(g_Config.iCaptureResolution, g_Config.iCaptureBitrate, g_Config.iCaptureCustomBitrateKbps);
	cfg.audio = g_Config.bCaptureRecordAudio;
	int rate = M().lastAudioRate.load();
	cfg.sampleRate = rate > 0 ? rate : 44100;
	cfg.channels = 2;
	cfg.audioBitrateKbps = 160;
	cfg.encoderName = g_Config.sCaptureEncoder;
	return cfg;
}

bool SameConfig(const EncoderConfig &a, const EncoderConfig &b) {
	return a.width == b.width && a.height == b.height && a.fps == b.fps && a.videoBitrateKbps == b.videoBitrateKbps &&
		a.audio == b.audio && a.sampleRate == b.sampleRate && a.channels == b.channels && a.encoderName == b.encoderName;
}

// --- Encoder thread ------------------------------------------------------------

void Dispatch(const EncodedPacket &p) {
	Manager &m = M();
	std::unique_lock<std::mutex> lock(m.mutex);
	if (m.replayEnabled)
		m.replay.Push(p);

	if (m.recState == RecState::PENDING && !p.audio && p.keyframe && !m.params.sps.empty() && !m.params.pps.empty()) {
		m.writer.reset(new RecordingWriter());
		m.writer->Start(m.pendingRecordingPath, m.params);
		m.recState = RecState::ACTIVE;
		m.recStartUs = p.ptsUs;
		lock.unlock();
		PostNotice(NoticeType::INFO, T("Recording started"));
		lock.lock();
	}
	if (m.recState == RecState::ACTIVE && m.writer && p.generation == m.params.generation) {
		if (!m.writer->Enqueue(p)) {
			std::unique_ptr<RecordingWriter> w = std::move(m.writer);
			m.recState = RecState::IDLE;
			m.recordingRequested = false;
			lock.unlock();
			std::string err = w->Error();
			w->Stop(true);
			PostNotice(NoticeType::ERROR_, T("Recording failed") + ": " + err);
		}
	}
}

void HandleOutput(OutputKind kind, const uint8_t *data, size_t size, int64_t ptsUs, bool keyframe, uint32_t generation) {
	Manager &m = M();
	switch (kind) {
	case OutputKind::VIDEO_CONFIG: {
		std::lock_guard<std::mutex> guard(m.mutex);
		ExtractParameterSets(data, size, &m.params.sps, &m.params.pps);
		break;
	}
	case OutputKind::AUDIO_CONFIG: {
		std::lock_guard<std::mutex> guard(m.mutex);
		m.params.asc.assign(data, data + size);
		break;
	}
	case OutputKind::VIDEO: {
		const bool idr = keyframe || AnnexBHasIdr(data, size);
		if (idr) {
			std::lock_guard<std::mutex> guard(m.mutex);
			if (m.params.sps.empty() || m.params.pps.empty())
				ExtractParameterSets(data, size, &m.params.sps, &m.params.pps);
		}
		auto sample = std::make_shared<std::vector<uint8_t>>();
		if (!AnnexBToAvcSample(data, size, sample.get()))
			return;
		EncodedPacket p;
		p.data = sample;
		p.ptsUs = ptsUs;
		p.audio = false;
		p.keyframe = idr;
		p.generation = generation;
		Dispatch(p);
		break;
	}
	case OutputKind::AUDIO: {
		EncodedPacket p;
		p.data = std::make_shared<std::vector<uint8_t>>(data, data + size);
		p.ptsUs = ptsUs;
		p.audio = true;
		p.keyframe = true;
		p.generation = generation;
		Dispatch(p);
		break;
	}
	}
}

void EncoderThread(EncoderConfig cfg, uint32_t generation) {
	SetCurrentThreadName("CaptureEncoder");
	Manager &m = M();

	std::unique_ptr<EncoderBackend> backend = CreatePlatformEncoder();
	std::string error;
	if (!backend) {
		error = "no video encoder on this platform";
	} else if (!backend->Open(cfg, &error)) {
		backend.reset();
	}
	if (!backend) {
		{
			std::lock_guard<std::mutex> guard(m.mutex);
			m.failedConfig = cfg;
			m.haveFailedConfig = true;
		}
		PostNotice(NoticeType::ERROR_, T("Recording failed") + ": " + error);
		m.encoderReady = false;
		return;
	}

	const bool audio = backend->HasAudio();
	{
		std::lock_guard<std::mutex> guard(m.mutex);
		m.encoderName = backend->Name();
		m.encoderHardware = backend->IsHardware();
		m.params.width = cfg.width;
		m.params.height = cfg.height;
		m.params.sampleRate = cfg.sampleRate;
		m.params.channels = cfg.channels;
		m.params.audio = audio;
		if (audio && m.params.asc.empty())
			m.params.asc = MakeAacAudioSpecificConfig(cfg.sampleRate, cfg.channels);
		m.audioSamples.clear();
		m.audioBlocks.clear();
	}
	m.wantAudio = audio;
	m.encoderReady = true;

	const OutputFn out = [generation](OutputKind kind, const uint8_t *data, size_t size, int64_t ptsUs, bool keyframe) {
		HandleOutput(kind, data, size, ptsUs, keyframe, generation);
	};

	AudioClock clock;
	clock.Reset(cfg.sampleRate);
	std::vector<int16_t> pending;  // Interleaved, not yet a whole AAC frame.
	int64_t emittedFrames = 0;
	std::vector<int16_t> takenSamples;
	std::deque<AudioBlock> takenBlocks;

	while (!m.stopEncoder) {
		FrameBuffer *frame = nullptr;
		int64_t framePts = 0;
		{
			std::unique_lock<std::mutex> lock(m.mutex);
			m.cv.wait_for(lock, std::chrono::milliseconds(4), [&] {
				return m.stopEncoder || !m.frameQueue.empty() || !m.audioBlocks.empty();
			});
			if (!m.frameQueue.empty()) {
				frame = m.frameQueue.front().first;
				framePts = m.frameQueue.front().second;
				m.frameQueue.pop_front();
			}
			if (audio && !m.audioBlocks.empty()) {
				takenSamples.swap(m.audioSamples);
				takenBlocks.swap(m.audioBlocks);
			}
		}

		if (frame) {
			const bool force = m.forceKeyframe.exchange(false);
			if (!backend->EncodeVideo(frame->pixels.data(), frame->width * 4, framePts, force)) {
				m.droppedFrames++;
				if (force)
					m.forceKeyframe = true;  // Ask again with the next frame.
			}
			std::lock_guard<std::mutex> guard(m.mutex);
			m.freeFrames.push_back(frame);
		}

		if (!takenBlocks.empty()) {
			size_t offset = 0;
			for (const AudioBlock &block : takenBlocks) {
				int64_t correction = clock.Adjust(block.timeUs, block.frames);
				const int16_t *src = takenSamples.data() + offset * 2;
				int frames = block.frames;
				if (correction > 0) {
					pending.insert(pending.end(), (size_t)correction * 2, 0);
				} else if (correction < 0) {
					int drop = (int)std::min<int64_t>(-correction, frames);
					src += drop * 2;
					frames -= drop;
				}
				pending.insert(pending.end(), src, src + frames * 2);
				offset += block.frames;
			}
			takenSamples.clear();
			takenBlocks.clear();
			const size_t frameSamples = 1024 * 2;
			size_t pos = 0;
			while (pending.size() - pos >= frameSamples) {
				backend->EncodeAudio(pending.data() + pos, 1024, clock.SamplesToUs(emittedFrames));
				emittedFrames += 1024;
				pos += frameSamples;
			}
			pending.erase(pending.begin(), pending.begin() + pos);
		}

		backend->Drain(out);
	}

	m.wantAudio = false;
	m.encoderReady = false;
	backend->Drain(out);
	backend->Close();
}

void ExportThread() {
	SetCurrentThreadName("CaptureExport");
	Manager &m = M();
	while (true) {
		ExportJob job;
		{
			std::lock_guard<std::mutex> guard(m.mutex);
			if (m.exportQueue.empty()) {
				m.exportRunning = false;
				return;
			}
			job = std::move(m.exportQueue.front());
			m.exportQueue.pop_front();
		}

		bool ok = false;
		std::string error = "could not create the file";
		FILE *f = File::OpenCFile(job.path, "wb");
		if (f) {
			Mp4Writer writer;
			Mp4VideoParams vp;
			vp.width = job.params.width;
			vp.height = job.params.height;
			vp.sps = job.params.sps;
			vp.pps = job.params.pps;
			Mp4AudioParams ap;
			ap.sampleRate = job.params.sampleRate;
			ap.channels = job.params.channels;
			ap.audioSpecificConfig = job.params.asc;
			if (writer.Open(f, vp, job.params.audio ? &ap : nullptr)) {
				ok = true;
				for (const EncodedPacket &p : job.packets) {
					ok = p.audio ? writer.WriteAudio(p.data->data(), p.data->size(), p.ptsUs)
						: writer.WriteVideo(p.data->data(), p.data->size(), p.ptsUs, p.keyframe);
					if (!ok)
						break;
				}
				ok = ok && writer.Finish();
				if (!ok)
					error = "write failed (disk full?)";
			} else {
				fclose(f);
			}
		}
		if (ok) {
			PublishFinished(job.path, true);
			if (g_Config.bCaptureReplayNotification)
				PostNotice(NoticeType::SUCCESS, T("Replay saved"), job.path.ToString());
		} else {
			File::Delete(job.path, true);
			PostNotice(NoticeType::ERROR_, T("Replay save failed") + ": " + error);
		}
	}
}

// --- UI thread helpers -----------------------------------------------------------

void StopRecordingLocked(std::unique_lock<std::mutex> &lock, bool showSaved) {
	Manager &m = M();
	m.recordingRequested = false;
	if (m.recState == RecState::PENDING) {
		m.recState = RecState::IDLE;
		return;
	}
	if (m.recState != RecState::ACTIVE || !m.writer) {
		m.recState = RecState::IDLE;
		return;
	}
	std::unique_ptr<RecordingWriter> w = std::move(m.writer);
	m.recState = RecState::IDLE;
	lock.unlock();
	// Finalizing writes the index; it is small, but run it here so the file is
	// complete when the notice appears. Queued data was already on disk.
	const bool ok = w->Stop(true);
	if (ok) {
		PublishFinished(w->GetPath(), false);
		if (showSaved)
			PostNotice(NoticeType::SUCCESS, T("Recording saved"), w->GetPath().ToString());
	} else {
		PostNotice(NoticeType::ERROR_, T("Recording failed") + ": " + w->Error());
	}
	lock.lock();
}

void StopEncoder() {
	Manager &m = M();
	if (!m.encoderRunning)
		return;
	{
		std::unique_lock<std::mutex> lock(m.mutex);
		StopRecordingLocked(lock, true);
		m.wantFrames = false;
	}
	m.stopEncoder = true;
	m.cv.notify_all();
	if (m.encoderThread.joinable())
		m.encoderThread.join();
	m.encoderRunning = false;
	std::lock_guard<std::mutex> guard(m.mutex);
	for (auto &q : m.frameQueue)
		m.freeFrames.push_back(q.first);
	m.frameQueue.clear();
	m.replay.Clear();
	m.params = OutputParams();
	m.audioSamples.clear();
	m.audioBlocks.clear();
}

void StartEncoder(const EncoderConfig &cfg) {
	Manager &m = M();
	{
		std::lock_guard<std::mutex> guard(m.mutex);
		m.generation++;
		m.params = OutputParams();
		m.params.generation = m.generation;
		m.replay.Clear();
		// Buffer a bit more than the replay length, so a full replay always
		// starts on a keyframe. Cap memory: bitrate * time, bounded.
		const int64_t seconds = std::max(15, std::min(120, g_Config.iCaptureReplaySeconds));
		const int64_t bytesPerSecond = (int64_t)(cfg.videoBitrateKbps + cfg.audioBitrateKbps) * 1000 / 8;
#if PPSSPP_PLATFORM(ANDROID)
		const size_t cap = 160u * 1024 * 1024;
#else
		const size_t cap = 320u * 1024 * 1024;
#endif
		size_t want = (size_t)(bytesPerSecond * (seconds + 3) * 3 / 2) + 4 * 1024 * 1024;
		m.replay.SetLimits((seconds + 2) * 1000000LL, std::min(want, cap));
		// Deep enough to ride out a slow encoder frame (or a GC pause in the
		// Android MediaCodec glue) without losing frames: 720p is 3.7 MB a frame.
		// "Drop capture frames first" keeps it shorter to save memory.
		m.maxQueuedFrames = g_Config.bCaptureDropCaptureFramesFirst ? 4 : 6;
		const size_t poolSize = (size_t)m.maxQueuedFrames + 2;
		if (m.allFrames.size() < poolSize) {
			while (m.allFrames.size() < poolSize) {
				m.allFrames.emplace_back(new FrameBuffer());
				m.freeFrames.push_back(m.allFrames.back().get());
			}
		}
		m.qualityReduced = false;
		m.lastDropped = m.droppedFrames;
		m.lastCaptured = m.capturedFrames;
		m.lastQualityCheck = time_now_d();
	}
	m.activeConfig = cfg;
	m.captureWidth = cfg.width;
	m.captureHeight = cfg.height;
	m.effectiveFps = cfg.fps;
	m.cadenceValid = false;
	m.stopEncoder = false;
	m.encoderRunning = true;
	m.wantFrames = true;
	m.encoderThread = std::thread(EncoderThread, cfg, m.generation);
}

void ShowNotices() {
	Manager &m = M();
	std::vector<Notice> notices;
	{
		std::lock_guard<std::mutex> guard(m.mutex);
		notices.swap(m.notices);
	}
	for (const Notice &n : notices) {
		OSDType type = OSDType::MESSAGE_INFO;
		switch (n.type) {
		case NoticeType::SUCCESS: type = OSDType::MESSAGE_SUCCESS; break;
		case NoticeType::WARNING: type = OSDType::MESSAGE_WARNING; break;
		case NoticeType::ERROR_: type = OSDType::MESSAGE_ERROR; break;
		default: break;
		}
		g_OSD.Show(type, n.text, n.type == NoticeType::ERROR_ ? 5.0f : 2.0f, "capture_notice");
#if !PPSSPP_PLATFORM(ANDROID)
		if (!n.path.empty()) {
			Path path(n.path);
			g_OSD.SetClickCallback("capture_notice", [path]() {
				System_ShowFileInFolder(path);
			});
		}
#endif
	}
}

// Lowers the capture frame rate when the encoder keeps dropping frames.
void CheckQuality() {
	Manager &m = M();
	const double now = time_now_d();
	if (now - m.lastQualityCheck < 5.0)
		return;
	const int dropped = m.droppedFrames - m.lastDropped;
	const int captured = m.capturedFrames - m.lastCaptured;
	m.lastDropped = m.droppedFrames;
	m.lastCaptured = m.capturedFrames;
	m.lastQualityCheck = now;
	if (!g_Config.bCaptureAdaptiveQuality || m.qualityReduced)
		return;
	const int total = dropped + captured;
	if (total >= 20 && dropped * 5 > total) {
		// More than 20% of capture frames dropped for 5 s: halve the capture rate.
		// Timestamps are real time, so the stream stays valid (variable frame rate).
		const int fps = std::max(15, m.effectiveFps.load() / 2);
		m.effectiveFps = fps;
		m.qualityReduced = true;
		char buf[128];
		snprintf(buf, sizeof(buf), "%s: %d FPS", T("Recording quality lowered").c_str(), fps);
		g_OSD.Show(OSDType::MESSAGE_WARNING, buf, 3.0f, "capture_quality");
	}
}

}  // namespace

int64_t NowUs() {
	return (int64_t)(time_now_d() * 1000000.0);
}

std::string GlobalShortcutConflict(int vkey) {
#if defined(_WIN32) && !PPSSPP_PLATFORM(UWP)
	std::vector<KeyMap::MultiInputMapping> mappings;
	KeyMap::InputMappingsFromPspButton(vkey, &mappings, true);
	for (const auto &m : mappings) {
		UINT mods = 0;
		UINT vk = 0;
		bool keyboardOnly = true;
		for (const auto &input : m.mappings) {
			if (input.deviceId != DEVICE_ID_KEYBOARD) {
				keyboardOnly = false;
				break;
			}
			const int code = input.keyCode;
			if (code == NKCODE_ALT_LEFT || code == NKCODE_ALT_RIGHT) {
				mods |= MOD_ALT;
			} else if (code == NKCODE_CTRL_LEFT || code == NKCODE_CTRL_RIGHT) {
				mods |= MOD_CONTROL;
			} else if (code == NKCODE_SHIFT_LEFT || code == NKCODE_SHIFT_RIGHT) {
				mods |= MOD_SHIFT;
			} else if (code >= NKCODE_F1 && code <= NKCODE_F12) {
				vk = VK_F1 + (code - NKCODE_F1);
			} else if (code >= NKCODE_A && code <= NKCODE_Z) {
				vk = 'A' + (code - NKCODE_A);
			} else if (code >= NKCODE_0 && code <= NKCODE_9) {
				vk = '0' + (code - NKCODE_0);
			}
		}
		if (!keyboardOnly || !vk || !mods)
			continue;
		// Probe only: a successful registration is released immediately.
		const int probeId = 0xBF31;
		if (RegisterHotKey(nullptr, probeId, mods | 0x4000 /* MOD_NOREPEAT */, vk)) {
			UnregisterHotKey(nullptr, probeId);
		} else if (GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED) {
			// "kbd.LAlt + kbd.F10" -> "LAlt + F10"
			std::string text = m.ToVisualString();
			for (size_t pos; (pos = text.find("kbd.")) != std::string::npos;)
				text.erase(pos, 4);
			return text;
		}
	}
#else
	(void)vkey;
#endif
	return "";
}

void ResolutionSize(int setting, int *width, int *height) {
	// 16:9 sizes in multiples of 16 where possible; hardware encoders like those.
	if (setting <= 480) {
		*width = 848;
		*height = 480;
	} else if (setting >= 1080) {
		*width = 1920;
		*height = 1080;
	} else {
		*width = 1280;
		*height = 720;
	}
}

int BitrateKbps(int resolutionSetting, int bitrateSetting, int customKbps) {
	static const int table[3][3] = {
		{ 2500, 4000, 6000 },    // 480p
		{ 4000, 8000, 12000 },   // 720p
		{ 8000, 12000, 20000 },  // 1080p
	};
	if (bitrateSetting >= 3)
		return std::max(500, std::min(50000, customKbps));
	const int row = resolutionSetting <= 480 ? 0 : (resolutionSetting >= 1080 ? 2 : 1);
	const int col = std::max(0, std::min(2, bitrateSetting));
	return table[row][col];
}

std::vector<std::string> EncoderChoices() {
	return ListPlatformEncoders();
}

std::string DefaultDirectoryDescription() {
#if PPSSPP_PLATFORM(ANDROID)
	if (!g_Config.sCaptureDirectory.empty())
		return Path(g_Config.sCaptureDirectory).ToVisualString();
	return "Movies/PPSSPP";
#else
	if (!g_manager)
		return "";
	return BaseDirectory().ToVisualString();
#endif
}

void Init() {
	if (!g_manager)
		g_manager = new Manager();
#if !PPSSPP_PLATFORM(ANDROID) && !PPSSPP_PLATFORM(IOS)
	// Existing key maps predate the capture shortcuts: add Alt+F10 / Alt+F9 once,
	// unless the user already uses F9/F10 for something.
	if (!g_Config.bCaptureKeysDefaulted) {
		g_Config.bCaptureKeysDefaulted = true;
		if (!KeyMap::PspButtonHasMappings(VIRTKEY_CAPTURE_REPLAY) && !KeyMap::PspButtonHasMappings(VIRTKEY_CAPTURE_RECORD)) {
			std::vector<int> users9, users10;
			KeyMap::InputMappingToPspButton(InputMapping(DEVICE_ID_KEYBOARD, NKCODE_F9), &users9);
			KeyMap::InputMappingToPspButton(InputMapping(DEVICE_ID_KEYBOARD, NKCODE_F10), &users10);
			if (users9.empty() && users10.empty())
				KeyMap::SetDefaultCaptureKeys(false);
		}
	}
#endif
}

void Shutdown() {
	if (!g_manager)
		return;
	StopEncoder();
	if (M().exportThread.joinable())
		M().exportThread.join();
	delete g_manager;
	g_manager = nullptr;
}

void StopAll() {
	if (!g_manager)
		return;
	StopEncoder();
	{
		std::lock_guard<std::mutex> guard(M().mutex);
		M().recordingRequested = false;
		M().recState = RecState::IDLE;
	}
	ShowNotices();
}

void SetRenderSupport(bool supported, const std::string &reason) {
	if (!g_manager)
		return;
	const int v = supported ? 1 : 0;
	if (M().renderSupport.exchange(v) != v) {
		std::lock_guard<std::mutex> guard(M().mutex);
		M().renderReason = reason;
	}
}

void Update() {
	if (!g_manager)
		return;
	Manager &m = M();

	bool requested;
	{
		std::lock_guard<std::mutex> guard(m.mutex);
		m.replayEnabled = g_Config.bCaptureInstantReplay;
		requested = m.recordingRequested;
	}
	const bool supported = m.renderSupport != 0;
	const bool desired = supported && (g_Config.bCaptureInstantReplay || requested);

	if (desired) {
		EncoderConfig cfg = BuildConfig();
		if (m.encoderRunning && !SameConfig(cfg, m.activeConfig)) {
			// Settings changed: the running streams cannot continue with new
			// parameters. Finalize a recording in progress, then restart.
			StopEncoder();
		}
		bool failedBefore;
		{
			std::lock_guard<std::mutex> guard(m.mutex);
			failedBefore = m.haveFailedConfig && SameConfig(cfg, m.failedConfig);
		}
		if (!m.encoderRunning && !failedBefore) {
			StartEncoder(cfg);
		} else if (m.encoderRunning && !m.encoderReady && m.encoderThread.joinable()) {
			// Encoder thread exited after a failed open.
			bool failed;
			{
				std::lock_guard<std::mutex> guard(m.mutex);
				failed = m.haveFailedConfig && SameConfig(m.activeConfig, m.failedConfig);
			}
			if (failed) {
				StopEncoder();
				std::lock_guard<std::mutex> guard(m.mutex);
				m.recordingRequested = false;
				m.recState = RecState::IDLE;
			}
		}
		if (failedBefore && requested) {
			std::lock_guard<std::mutex> guard(m.mutex);
			m.recordingRequested = false;
			m.recState = RecState::IDLE;
		}
	} else if (m.encoderRunning) {
		StopEncoder();
	}

	if (m.encoderRunning)
		CheckQuality();

	// Once per session: say so if another program swallows a capture shortcut.
	static bool shortcutsChecked = false;
	if (!shortcutsChecked) {
		shortcutsChecked = true;
		for (int vkey : { (int)VIRTKEY_CAPTURE_REPLAY, (int)VIRTKEY_CAPTURE_RECORD }) {
			std::string taken = GlobalShortcutConflict(vkey);
			if (!taken.empty()) {
				g_OSD.Show(OSDType::MESSAGE_WARNING, taken + ": " + T("taken by another app (NVIDIA overlay?)"),
					T("Change it in Settings > System > Video Capture"), 8.0f, "capture_keys");
				break;
			}
		}
	}
	ShowNotices();
}

bool WantFrame(int64_t nowUs, int gameFrame, int64_t *ptsUs, int *width, int *height) {
	if (!g_manager || !M().wantFrames || !M().encoderReady)
		return false;
	Manager &m = M();
	int fps = std::max(1, m.effectiveFps.load());
	if (g_Config.bCapturePerformanceProtection) {
		// While emulation runs below full speed, capture fewer frames so the GPU
		// copy and readback never deepen the slowdown.
		float vps = 0.0f, fpsEstimate = 0.0f, actualFps = 0.0f;
		__DisplayGetFPS(&vps, &fpsEstimate, &actualFps);
		if (actualFps > 1.0f && actualFps < 54.0f)
			fps = std::min(fps, 20);
	}
	if (fps != m.cadenceFps) {
		// The capture rate changed (performance protection, adaptive quality):
		// restart the clock at the new rate.
		m.cadenceFps = fps;
		m.cadenceValid = false;
	}
	// One capture per emulated frame slot: every vblank at 60 FPS, every second
	// one at 30. A host present that shows the same game frame again (120 Hz
	// screens, UI-only redraws) is never captured twice, and the choice no
	// longer depends on host present timing, which jitters on phones.
	const int64_t slot = (int64_t)gameFrame * fps / 60;
	// PSP frame time is 1001/60000 s, so 30 FPS is 29.97 and 60 is 59.94.
	const double frameUs = 1001000.0 / fps;  // 33366.7 us at 30, 16683.3 at 60
	if (m.cadenceValid && slot == m.lastSlot)
		return false;
	const int64_t step = m.cadenceValid ? slot - m.lastSlot : 0;
	double ideal;
	if (!m.cadenceValid || step < 0 || step > fps) {
		// Start, reset, or a long gap (pause, load, fast-forward): restart the clock.
		ideal = (double)nowUs;
		m.cadencePeriodUs = frameUs;
		m.cadenceValid = true;
	} else {
		// Skipped slots (emulator frameskip) advance the clock by whole frames;
		// the video holds the last frame for them rather than squeezing time.
		ideal = m.cadenceUs + (double)step * m.cadencePeriodUs;
		const double err = (double)nowUs - ideal;
		if (err > 4.0 * frameUs || err < -4.0 * frameUs) {
			// Far off (a stall): snap back to real time.
			ideal = (double)nowUs;
			m.cadencePeriodUs = frameUs;
		} else {
			// A small phase-locked loop on the wall clock: present jitter (a few
			// ms on phones) moves a timestamp by 1/16 of it, so frame spacing in
			// the file stays even, while the period term follows a sustained speed
			// change (emulation at 95%) so audio and video stay in sync.
			ideal += err / 16.0;
			m.cadencePeriodUs = std::clamp(m.cadencePeriodUs + err / 256.0, frameUs * 0.5, frameUs * 2.0);
		}
	}
	m.cadenceUs = ideal;
	m.lastSlot = slot;

	int64_t pts = (int64_t)(ideal + 0.5);
	if (pts <= m.lastPtsUs)
		pts = m.lastPtsUs + (int64_t)(frameUs / 2.0);
	m.lastPtsUs = pts;

	*ptsUs = pts;
	*width = m.captureWidth;
	*height = m.captureHeight;
	return true;
}

FrameBuffer *AcquireFrame(int width, int height) {
	if (!g_manager)
		return nullptr;
	Manager &m = M();
	std::lock_guard<std::mutex> guard(m.mutex);
	if (m.freeFrames.empty() || (int)m.frameQueue.size() >= m.maxQueuedFrames) {
		m.droppedFrames++;
		return nullptr;
	}
	FrameBuffer *f = m.freeFrames.back();
	m.freeFrames.pop_back();
	const size_t bytes = (size_t)width * height * 4;
	if (f->pixels.size() != bytes)
		f->pixels.resize(bytes);
	f->width = width;
	f->height = height;
	return f;
}

void CommitFrame(FrameBuffer *frame, int64_t ptsUs) {
	if (!g_manager || !frame)
		return;
	Manager &m = M();
	{
		std::lock_guard<std::mutex> guard(m.mutex);
		if (!m.encoderRunning || frame->width != m.activeConfig.width || frame->height != m.activeConfig.height) {
			m.freeFrames.push_back(frame);
			return;
		}
		m.frameQueue.push_back({ frame, ptsUs });
	}
	m.capturedFrames++;
	m.cv.notify_one();
}

void ReleaseFrame(FrameBuffer *frame) {
	if (!g_manager || !frame)
		return;
	std::lock_guard<std::mutex> guard(M().mutex);
	M().freeFrames.push_back(frame);
}

void PushAudio(const int16_t *stereo, int frames, int sampleRate) {
	if (!g_manager)
		return;
	Manager &m = M();
	m.lastAudioRate.store(sampleRate, std::memory_order_relaxed);
	if (!m.wantAudio.load(std::memory_order_relaxed) || frames <= 0)
		return;
	const int64_t now = NowUs();
	// Never wait on the audio thread: if the lock is busy, this block is simply
	// missing from the recording (the audio clock pads it with silence). Waiting
	// here could starve playback and crackle.
	std::unique_lock<std::mutex> guard(m.mutex, std::try_to_lock);
	if (!guard.owns_lock())
		return;
	// Bound to ~2 s in case the encoder thread stalls.
	if (m.audioSamples.size() > (size_t)sampleRate * 2 * 2)
		return;
	m.audioSamples.insert(m.audioSamples.end(), stereo, stereo + frames * 2);
	m.audioBlocks.push_back({ now, frames });
}

void SaveReplay() {
	if (!g_manager)
		return;
	Manager &m = M();
	if (!g_Config.bCaptureInstantReplay) {
		g_OSD.Show(OSDType::MESSAGE_WARNING, T("Instant Replay is off"), 2.0f, "capture_notice");
		return;
	}
	if (m.renderSupport == 0) {
		g_OSD.Show(OSDType::MESSAGE_ERROR, T("Recording not supported") + ": " + m.renderReason, 4.0f, "capture_notice");
		return;
	}
	std::string error;
	Path path = MakeOutputPath(true, &error);
	if (path.empty()) {
		g_OSD.Show(OSDType::MESSAGE_ERROR, T("Replay save failed") + ": " + error, 4.0f, "capture_notice");
		return;
	}
	ExportJob job;
	{
		std::lock_guard<std::mutex> guard(m.mutex);
		const int seconds = std::max(15, std::min(120, g_Config.iCaptureReplaySeconds));
		if (m.params.sps.empty() || m.params.pps.empty() || m.replay.Count() == 0) {
			m.notices.push_back({ NoticeType::WARNING, T("Instant Replay is not ready yet"), "" });
			return;
		}
		size_t bytes = m.replay.Bytes();
		if (!EnoughSpace(path.NavigateUp(), (int64_t)bytes + 32 * 1024 * 1024)) {
			m.notices.push_back({ NoticeType::ERROR_, T("Insufficient storage"), "" });
			return;
		}
		job.packets = m.replay.Extract(seconds * 1000000LL);
		job.params = m.params;
		job.path = path;
		if (job.packets.empty()) {
			m.notices.push_back({ NoticeType::WARNING, T("Instant Replay is not ready yet"), "" });
			return;
		}
		m.exportQueue.push_back(std::move(job));
		if (m.exportRunning)
			return;
		m.exportRunning = true;
	}
	if (m.exportThread.joinable())
		m.exportThread.join();
	m.exportThread = std::thread(ExportThread);
}

void ToggleRecording() {
	if (!g_manager)
		return;
	Manager &m = M();
	std::unique_lock<std::mutex> lock(m.mutex);
	if (m.recState != RecState::IDLE || m.recordingRequested) {
		StopRecordingLocked(lock, true);
		return;
	}
	if (m.renderSupport == 0) {
		m.notices.push_back({ NoticeType::ERROR_, T("Recording not supported") + ": " + m.renderReason, "" });
		return;
	}
	lock.unlock();
	std::string error;
	Path path = MakeOutputPath(false, &error);
	if (path.empty()) {
		PostNotice(NoticeType::ERROR_, T("Recording failed") + ": " + error);
		return;
	}
	if (!EnoughSpace(path.NavigateUp(), 256LL * 1024 * 1024)) {
		PostNotice(NoticeType::ERROR_, T("Insufficient storage"));
		return;
	}
	lock.lock();
	m.haveFailedConfig = false;  // Let a user retry after a failure.
	m.recordingRequested = true;
	m.pendingRecordingPath = path;
	m.recState = RecState::PENDING;
	// The recording must start on a keyframe; ask for one now instead of
	// waiting up to a GOP.
	m.forceKeyframe = true;
}

Status GetStatus() {
	Status s;
	if (!g_manager)
		return s;
	Manager &m = M();
	std::lock_guard<std::mutex> guard(m.mutex);
	s.replayEnabled = g_Config.bCaptureInstantReplay;
	s.replayReady = m.encoderReady && m.replay.Count() > 0;
	s.recording = m.recState == RecState::ACTIVE;
	s.recordingPending = m.recState == RecState::PENDING;
	if (s.recording)
		s.recordingSeconds = (NowUs() - m.recStartUs) / 1000000.0;
	s.exporting = m.exportRunning;
	s.supported = m.renderSupport != 0;
	s.unsupportedReason = m.renderReason;
	s.encoderName = m.encoderName;
	s.hardware = m.encoderHardware;
	s.droppedFrames = m.droppedFrames;
	s.effectiveFps = m.effectiveFps;
	return s;
}

}  // namespace Capture
