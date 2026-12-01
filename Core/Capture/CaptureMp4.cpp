#include "Core/Capture/CaptureMp4.h"

#include <algorithm>
#include <cstring>

namespace Capture {

namespace {

// Small big-endian box builder.
class Box {
public:
	explicit Box(std::vector<uint8_t> *out) : out_(out) {}

	void U8(uint32_t v) { out_->push_back((uint8_t)v); }
	void U16(uint32_t v) { U8(v >> 8); U8(v); }
	void U24(uint32_t v) { U8(v >> 16); U8(v >> 8); U8(v); }
	void U32(uint32_t v) { U8(v >> 24); U8(v >> 16); U8(v >> 8); U8(v); }
	void U64(uint64_t v) { U32((uint32_t)(v >> 32)); U32((uint32_t)v); }
	void Tag(const char *t) { out_->insert(out_->end(), t, t + 4); }
	void Bytes(const uint8_t *p, size_t n) { out_->insert(out_->end(), p, p + n); }
	void Zeros(size_t n) { out_->insert(out_->end(), n, 0); }

	size_t Begin(const char *type) {
		size_t pos = out_->size();
		U32(0);
		Tag(type);
		return pos;
	}
	size_t BeginFull(const char *type, uint8_t version, uint32_t flags) {
		size_t pos = Begin(type);
		U8(version);
		U24(flags);
		return pos;
	}
	void End(size_t pos) {
		uint32_t size = (uint32_t)(out_->size() - pos);
		(*out_)[pos + 0] = (uint8_t)(size >> 24);
		(*out_)[pos + 1] = (uint8_t)(size >> 16);
		(*out_)[pos + 2] = (uint8_t)(size >> 8);
		(*out_)[pos + 3] = (uint8_t)size;
	}

	void Matrix() {
		static const uint32_t m[9] = { 0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000 };
		for (uint32_t v : m)
			U32(v);
	}

private:
	std::vector<uint8_t> *out_;
};

bool Seek64(FILE *f, uint64_t pos) {
#ifdef _WIN32
	return _fseeki64(f, (__int64)pos, SEEK_SET) == 0;
#else
	return fseeko(f, (off_t)pos, SEEK_SET) == 0;
#endif
}

constexpr uint32_t kMovieTimescale = 1000;

}  // namespace

std::vector<NalUnit> SplitAnnexB(const uint8_t *data, size_t size) {
	std::vector<NalUnit> nals;
	if (!data || size == 0)
		return nals;

	// Find start codes.
	auto findStart = [&](size_t from, size_t *codeLen) -> size_t {
		for (size_t i = from; i + 3 <= size; ++i) {
			if (data[i] == 0 && data[i + 1] == 0) {
				if (data[i + 2] == 1) {
					*codeLen = 3;
					return i;
				}
				if (i + 4 <= size && data[i + 2] == 0 && data[i + 3] == 1) {
					*codeLen = 4;
					return i;
				}
			}
		}
		return size;
	};

	size_t codeLen = 0;
	size_t start = findStart(0, &codeLen);
	if (start == size) {
		NalUnit nal{ data, size, data[0] & 0x1F };
		nals.push_back(nal);
		return nals;
	}
	while (start < size) {
		size_t nalStart = start + codeLen;
		size_t nextLen = 0;
		size_t next = findStart(nalStart, &nextLen);
		size_t nalEnd = next;
		// Trailing zero bytes belong to the next start code (00 00 00 01) or are padding.
		while (nalEnd > nalStart && data[nalEnd - 1] == 0)
			nalEnd--;
		if (nalEnd > nalStart) {
			NalUnit nal{ data + nalStart, nalEnd - nalStart, data[nalStart] & 0x1F };
			nals.push_back(nal);
		}
		start = next;
		codeLen = nextLen;
	}
	return nals;
}

bool AnnexBToAvcSample(const uint8_t *data, size_t size, std::vector<uint8_t> *out) {
	out->clear();
	bool haveSlice = false;
	for (const NalUnit &nal : SplitAnnexB(data, size)) {
		if (nal.type == 7 || nal.type == 8 || nal.type == 9)
			continue;
		uint32_t len = (uint32_t)nal.size;
		out->push_back((uint8_t)(len >> 24));
		out->push_back((uint8_t)(len >> 16));
		out->push_back((uint8_t)(len >> 8));
		out->push_back((uint8_t)len);
		out->insert(out->end(), nal.data, nal.data + nal.size);
		if (nal.type >= 1 && nal.type <= 5)
			haveSlice = true;
	}
	return haveSlice;
}

void ExtractParameterSets(const uint8_t *data, size_t size, std::vector<uint8_t> *sps, std::vector<uint8_t> *pps) {
	bool gotSps = false, gotPps = false;
	for (const NalUnit &nal : SplitAnnexB(data, size)) {
		if (nal.type == 7 && !gotSps && nal.size >= 4) {
			sps->assign(nal.data, nal.data + nal.size);
			gotSps = true;
		} else if (nal.type == 8 && !gotPps) {
			pps->assign(nal.data, nal.data + nal.size);
			gotPps = true;
		}
	}
}

bool AnnexBHasIdr(const uint8_t *data, size_t size) {
	for (const NalUnit &nal : SplitAnnexB(data, size)) {
		if (nal.type == 5)
			return true;
	}
	return false;
}

std::vector<uint8_t> MakeAacAudioSpecificConfig(int sampleRate, int channels) {
	static const int rates[] = { 96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350 };
	int index = -1;
	for (int i = 0; i < (int)(sizeof(rates) / sizeof(rates[0])); ++i) {
		if (rates[i] == sampleRate) {
			index = i;
			break;
		}
	}
	if (index < 0 || channels < 1 || channels > 7)
		return {};
	const int objectType = 2;  // AAC LC
	uint16_t v = (uint16_t)((objectType << 11) | (index << 7) | (channels << 3));
	return { (uint8_t)(v >> 8), (uint8_t)v };
}

int64_t UsToTicks(int64_t us, uint32_t timescale) {
	// Round to nearest; us can be large (hours), so split to avoid overflow.
	int64_t whole = us / 1000000;
	int64_t frac = us % 1000000;
	return whole * timescale + (frac * timescale + 500000) / 1000000;
}

Mp4Writer::~Mp4Writer() {
	if (file_)
		Abort();
}

bool Mp4Writer::WriteBytes(const void *data, size_t size) {
	if (failed_ || !file_)
		return false;
	if (size && fwrite(data, 1, size, file_) != size) {
		failed_ = true;
		return false;
	}
	writePos_ += size;
	return true;
}

bool Mp4Writer::Open(FILE *file, const Mp4VideoParams &video, const Mp4AudioParams *audio) {
	if (!file || video.width <= 0 || video.height <= 0 || video.sps.size() < 4 || video.pps.empty())
		return false;
	file_ = file;
	failed_ = false;
	videoParams_ = video;
	hasAudio_ = audio && audio->sampleRate > 0 && !audio->audioSpecificConfig.empty();
	if (hasAudio_)
		audioParams_ = *audio;
	writePos_ = 0;

	std::vector<uint8_t> head;
	Box b(&head);
	size_t ftyp = b.Begin("ftyp");
	b.Tag("isom");
	b.U32(0x200);
	b.Tag("isom");
	b.Tag("iso2");
	b.Tag("avc1");
	b.Tag("mp41");
	b.End(ftyp);
	// mdat with a 64-bit size, patched in Finish().
	mdatStart_ = head.size();
	b.U32(1);
	b.Tag("mdat");
	b.U64(0);
	return WriteBytes(head.data(), head.size());
}

bool Mp4Writer::WriteVideo(const uint8_t *sample, size_t size, int64_t ptsUs, bool keyframe) {
	if (failed_ || !file_ || size == 0)
		return false;
	if (!haveOrigin_) {
		// A file must start with a keyframe.
		if (!keyframe)
			return true;
		originUs_ = ptsUs;
		haveOrigin_ = true;
	}
	int64_t ticks = UsToTicks(ptsUs - originUs_, kVideoTimescale);
	if (lastVideoPts_ >= 0 && ticks <= lastVideoPts_)
		ticks = lastVideoPts_ + 1;
	uint64_t offset = writePos_;
	if (!WriteBytes(sample, size))
		return false;
	video_.sizes.push_back((uint32_t)size);
	video_.offsets.push_back(offset);
	video_.pts.push_back(ticks);
	if (keyframe)
		video_.syncSamples.push_back((uint32_t)video_.sizes.size());
	lastVideoPts_ = ticks;
	return true;
}

bool Mp4Writer::WriteAudio(const uint8_t *frame, size_t size, int64_t ptsUs) {
	if (failed_ || !file_ || !hasAudio_ || size == 0)
		return false;
	// Audio before the first video keyframe has nothing to sync with.
	if (!haveOrigin_ || ptsUs < originUs_)
		return true;
	int64_t ticks = UsToTicks(ptsUs - originUs_, (uint32_t)audioParams_.sampleRate);
	uint64_t offset = writePos_;
	if (!WriteBytes(frame, size))
		return false;
	audio_.sizes.push_back((uint32_t)size);
	audio_.offsets.push_back(offset);
	audio_.pts.push_back(ticks);
	lastAudioPts_ = ticks;
	return true;
}

uint64_t Mp4Writer::TrackDuration(const Track &t, bool isVideo, uint32_t timescale) const {
	if (t.pts.empty())
		return 0;
	if (isVideo) {
		uint64_t lastDelta = t.pts.size() >= 2 ? (uint64_t)(t.pts.back() - t.pts[t.pts.size() - 2]) : timescale / 30;
		return (uint64_t)(t.pts.back() - t.pts.front()) + lastDelta;
	}
	return (uint64_t)t.pts.size() * (uint64_t)audioParams_.samplesPerFrame;
}

int64_t Mp4Writer::DurationUs() const {
	uint64_t v = TrackDuration(video_, true, kVideoTimescale);
	return (int64_t)(v * 1000000ULL / kVideoTimescale);
}

void Mp4Writer::BuildTrack(std::vector<uint8_t> *out, bool isVideo) const {
	Box b(out);
	const Track &t = isVideo ? video_ : audio_;
	const uint32_t timescale = isVideo ? kVideoTimescale : (uint32_t)audioParams_.sampleRate;
	const uint64_t mediaDuration = TrackDuration(t, isVideo, timescale);
	const uint64_t movieDuration = mediaDuration * kMovieTimescale / timescale;
	// Audio may start a little after the first video frame.
	const int64_t startOffsetTicks = (!isVideo && !t.pts.empty()) ? t.pts.front() : 0;
	const uint64_t startOffsetMovie = (uint64_t)startOffsetTicks * kMovieTimescale / timescale;

	size_t trak = b.Begin("trak");

	size_t tkhd = b.BeginFull("tkhd", 0, 3);
	b.U32(0);  // creation
	b.U32(0);  // modification
	b.U32(isVideo ? 1 : 2);
	b.U32(0);
	b.U32((uint32_t)(movieDuration + startOffsetMovie));
	b.Zeros(8);
	b.U16(0);  // layer
	b.U16(isVideo ? 0 : 1);  // alternate group
	b.U16(isVideo ? 0 : 0x0100);  // volume
	b.U16(0);
	b.Matrix();
	b.U32(isVideo ? ((uint32_t)videoParams_.width << 16) : 0);
	b.U32(isVideo ? ((uint32_t)videoParams_.height << 16) : 0);
	b.End(tkhd);

	if (startOffsetMovie > 0) {
		size_t edts = b.Begin("edts");
		size_t elst = b.BeginFull("elst", 0, 0);
		b.U32(2);
		b.U32((uint32_t)startOffsetMovie);
		b.U32(0xFFFFFFFF);  // empty edit
		b.U32(0x00010000);
		b.U32((uint32_t)movieDuration);
		b.U32(0);
		b.U32(0x00010000);
		b.End(elst);
		b.End(edts);
	}

	size_t mdia = b.Begin("mdia");
	size_t mdhd = b.BeginFull("mdhd", 0, 0);
	b.U32(0);
	b.U32(0);
	b.U32(timescale);
	b.U32((uint32_t)mediaDuration);
	b.U16(0x55C4);  // 'und'
	b.U16(0);
	b.End(mdhd);

	size_t hdlr = b.BeginFull("hdlr", 0, 0);
	b.U32(0);
	b.Tag(isVideo ? "vide" : "soun");
	b.Zeros(12);
	const char *name = isVideo ? "VideoHandler" : "SoundHandler";
	b.Bytes((const uint8_t *)name, strlen(name) + 1);
	b.End(hdlr);

	size_t minf = b.Begin("minf");
	if (isVideo) {
		size_t vmhd = b.BeginFull("vmhd", 0, 1);
		b.Zeros(8);
		b.End(vmhd);
	} else {
		size_t smhd = b.BeginFull("smhd", 0, 0);
		b.Zeros(4);
		b.End(smhd);
	}
	size_t dinf = b.Begin("dinf");
	size_t dref = b.BeginFull("dref", 0, 0);
	b.U32(1);
	size_t url = b.BeginFull("url ", 0, 1);
	b.End(url);
	b.End(dref);
	b.End(dinf);

	size_t stbl = b.Begin("stbl");
	size_t stsd = b.BeginFull("stsd", 0, 0);
	b.U32(1);
	if (isVideo) {
		size_t avc1 = b.Begin("avc1");
		b.Zeros(6);
		b.U16(1);
		b.Zeros(16);
		b.U16((uint32_t)videoParams_.width);
		b.U16((uint32_t)videoParams_.height);
		b.U32(0x00480000);
		b.U32(0x00480000);
		b.U32(0);
		b.U16(1);
		b.Zeros(32);
		b.U16(0x0018);
		b.U16(0xFFFF);
		size_t avcC = b.Begin("avcC");
		const std::vector<uint8_t> &sps = videoParams_.sps;
		const std::vector<uint8_t> &pps = videoParams_.pps;
		b.U8(1);
		b.U8(sps[1]);
		b.U8(sps[2]);
		b.U8(sps[3]);
		b.U8(0xFF);  // 4-byte NAL lengths
		b.U8(0xE1);  // one SPS
		b.U16((uint32_t)sps.size());
		b.Bytes(sps.data(), sps.size());
		b.U8(1);
		b.U16((uint32_t)pps.size());
		b.Bytes(pps.data(), pps.size());
		b.End(avcC);
		b.End(avc1);
	} else {
		size_t mp4a = b.Begin("mp4a");
		b.Zeros(6);
		b.U16(1);
		b.Zeros(8);
		b.U16((uint32_t)audioParams_.channels);
		b.U16(16);
		b.U16(0);
		b.U16(0);
		b.U32((uint32_t)audioParams_.sampleRate << 16);
		size_t esds = b.BeginFull("esds", 0, 0);
		const std::vector<uint8_t> &asc = audioParams_.audioSpecificConfig;
		const uint32_t dsiLen = (uint32_t)asc.size();
		const uint32_t dcdLen = 13 + 2 + dsiLen;
		const uint32_t esLen = 3 + 2 + dcdLen + 3;
		b.U8(0x03);
		b.U8(esLen);
		b.U16(2);  // ES_ID
		b.U8(0);
		b.U8(0x04);
		b.U8(dcdLen);
		b.U8(0x40);  // MPEG-4 audio
		b.U8(0x15);  // audio stream
		b.U24(0);
		b.U32(0);
		b.U32(0);
		b.U8(0x05);
		b.U8(dsiLen);
		b.Bytes(asc.data(), asc.size());
		b.U8(0x06);
		b.U8(1);
		b.U8(0x02);
		b.End(esds);
		b.End(mp4a);
	}
	b.End(stsd);

	// stts: run-length durations.
	{
		std::vector<std::pair<uint32_t, uint32_t>> runs;
		for (size_t i = 0; i < t.pts.size(); ++i) {
			uint32_t d;
			if (!isVideo) {
				d = (uint32_t)audioParams_.samplesPerFrame;
			} else if (i + 1 < t.pts.size()) {
				d = (uint32_t)(t.pts[i + 1] - t.pts[i]);
			} else {
				d = t.pts.size() >= 2 ? (uint32_t)(t.pts[i] - t.pts[i - 1]) : timescale / 30;
			}
			if (!runs.empty() && runs.back().second == d)
				runs.back().first++;
			else
				runs.push_back({ 1, d });
		}
		size_t stts = b.BeginFull("stts", 0, 0);
		b.U32((uint32_t)runs.size());
		for (auto &r : runs) {
			b.U32(r.first);
			b.U32(r.second);
		}
		b.End(stts);
	}

	if (isVideo) {
		size_t stss = b.BeginFull("stss", 0, 0);
		b.U32((uint32_t)t.syncSamples.size());
		for (uint32_t s : t.syncSamples)
			b.U32(s);
		b.End(stss);
	}

	size_t stsc = b.BeginFull("stsc", 0, 0);
	b.U32(1);
	b.U32(1);
	b.U32(1);
	b.U32(1);
	b.End(stsc);

	size_t stsz = b.BeginFull("stsz", 0, 0);
	b.U32(0);
	b.U32((uint32_t)t.sizes.size());
	for (uint32_t s : t.sizes)
		b.U32(s);
	b.End(stsz);

	size_t co64 = b.BeginFull("co64", 0, 0);
	b.U32((uint32_t)t.offsets.size());
	for (uint64_t o : t.offsets)
		b.U64(o);
	b.End(co64);

	b.End(stbl);
	b.End(minf);
	b.End(mdia);
	b.End(trak);
}

void Mp4Writer::BuildMoov(std::vector<uint8_t> *out) const {
	Box b(out);
	uint64_t videoMovie = TrackDuration(video_, true, kVideoTimescale) * kMovieTimescale / kVideoTimescale;
	uint64_t audioMovie = 0;
	const bool writeAudio = hasAudio_ && !audio_.sizes.empty();
	if (writeAudio) {
		uint32_t ts = (uint32_t)audioParams_.sampleRate;
		audioMovie = (TrackDuration(audio_, false, ts) + (uint64_t)audio_.pts.front()) * kMovieTimescale / ts;
	}

	size_t moov = b.Begin("moov");
	size_t mvhd = b.BeginFull("mvhd", 0, 0);
	b.U32(0);
	b.U32(0);
	b.U32(kMovieTimescale);
	b.U32((uint32_t)std::max(videoMovie, audioMovie));
	b.U32(0x00010000);  // rate
	b.U16(0x0100);  // volume
	b.Zeros(10);
	b.Matrix();
	b.Zeros(24);
	b.U32(writeAudio ? 3 : 2);  // next track id
	b.End(mvhd);

	BuildTrack(out, true);
	if (writeAudio)
		BuildTrack(out, false);
	b.End(moov);
}

bool Mp4Writer::Finish() {
	if (!file_)
		return false;
	bool ok = !failed_ && !video_.sizes.empty();
	if (ok) {
		uint64_t mdatEnd = writePos_;
		std::vector<uint8_t> moov;
		BuildMoov(&moov);
		ok = WriteBytes(moov.data(), moov.size());
		if (ok) {
			uint64_t mdatSize = mdatEnd - mdatStart_;
			uint8_t sizeBytes[8];
			for (int i = 0; i < 8; ++i)
				sizeBytes[i] = (uint8_t)(mdatSize >> (56 - 8 * i));
			ok = Seek64(file_, mdatStart_ + 8) && fwrite(sizeBytes, 1, 8, file_) == 8;
		}
	}
	if (fclose(file_) != 0)
		ok = false;
	file_ = nullptr;
	if (!ok)
		failed_ = true;
	return ok;
}

void Mp4Writer::Abort() {
	if (file_) {
		fclose(file_);
		file_ = nullptr;
	}
	failed_ = true;
}

}  // namespace Capture
