// Copyright (c) 2012- PPSSPP Project.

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

// UnitTests
//
// This is a program to directly test various functions, without going
// through a PSP. Especially useful for things like opcode emitters,
// hashes, and various data conversion utility function.
//
// TODO: Make a test of nice unittest asserts and count successes etc.
// Or just integrate with an existing testing framework.
//
// To use, set command line parameter to one or more of the tests below, or "all".
// Search for "availableTests".
//
// Example of how to run with CMake:
//
// ./b.sh --unittest
// build/unittest EscapeMenuString

#include "ppsspp_config.h"
#include "Common/Net/SocketCompat.h"
#include "Core/GGPORollback.h"
#include "Core/RollbackInputHistory.h"
#include "Core/Tekken6RollbackInput.h"
#include "Core/Tekken6RollbackGame.h"
#include "Core/Tekken6RollbackSession.h"
#include "Core/SaveState.h"
#include "Core/RollbackEffectJournal.h"
#include "Core/RollbackReportWriter.h"
#include "Core/RollbackMemoryCopyPolicy.h"
#include "Core/RollbackSnapshotStore.h"
#include "GPU/Common/TextureCacheCommon.h"
#if PPSSPP_API(ANY_GL)
#include "Common/GPU/OpenGL/GLQueueRunner.h"
#endif
#include "Core/RollbackMetrics.h"
#include "Core/RollbackFastCores.h"
#include "Core/Tekken6Chat.h"
#include "Common/Data/Encoding/Compression.h"
#include "Core/Tekken6Mods.h"
#include "Core/RollbackReport.h"
#include <zlib.h>
#include "Common/Crypto/sha256.h"
#include "Core/RollbackHeadDelta.h"
#include "Core/RollbackRestoreSkip.h"
#include "Core/RollbackUpdate.h"
#include "Core/Capture/CaptureMp4.h"
#include "Core/RollbackRestoreCopy.h"
#include "Core/HW/StereoResampler.h"
#include "Core/HW/GranularMixer.h"
#include "Core/Capture/CaptureTypes.h"
#include "Core/HW/SimpleAudioDec.h"
#include "Core/HLE/AtracCtx.h"
#include "Core/HLE/sceNetAdhoc.h"
#include "Core/HLE/NetAdhocCommon.h"
#include "Core/HLE/ErrorCodes.h"
#include "Core/HLE/sceNetAdhocMatching.h"
#include "Core/HLE/sceNet.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/Replay.h"
#include "Core/HLE/sceNetInet.h"
#include "Core/HLE/sceKernelThread.h"
#include "Core/HLE/sceKernelMemory.h"
#include "Core/HLE/HLE.h"
#include "Core/CoreTiming.h"
#include "Core/Core.h"
#include "Core/MIPS/MIPS.h"
#include "Core/MIPS/JitCommon/JitBlockCache.h"
#include "Core/MIPS/JitCommon/JitCommon.h"
#include "Core/MIPS/MIPSAnalyst.h"
#include "Core/MemMap.h"
#include "Core/System.h"
#include "Core/CoreParameter.h"
#include "Common/File/FileUtil.h"
#include "ext/aemu_postoffice/client/postoffice_client.h"
#include "ext/aemu_postoffice/client/postoffice_mem.h"
#include "ext/aemu_postoffice/aemu_postoffice_packets.h"
#include "ext/aemu_postoffice/ext/enet/enet.h"
// From ext/aemu_postoffice/client/enet.h (plain C header).
extern "C" bool enet_should_give_up(double failing_since, double now, int error);
extern "C" void enet_test_fail_service(int calls, int error);

#include <typeinfo>
#include <thread>
#include <tuple>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <memory>
#include <deque>
#include <vector>
#include <string>
#include <sstream>
#include <iostream>
#include <stdexcept>
#include <unordered_map>

#if PPSSPP_PLATFORM(ANDROID)
#include <jni.h>
#endif

#include "Common/Data/Collections/TinySet.h"
#include "Common/Data/Collections/FastVec.h"
#include "Common/Data/Collections/CharQueue.h"
#include "Common/Data/Convert/SmallDataConvert.h"
#include "Common/Data/Text/Parsers.h"
#include "Common/Data/Text/WrapText.h"
#include "Common/Data/Encoding/Utf8.h"
#include "Common/Buffer.h"
#include "Common/File/Path.h"
#include "Common/Log/LogManager.h"
#include "Common/Math/SIMDHeaders.h"
#include "Common/Math/CrossSIMD.h"
// Get some more instructions for testing
#if PPSSPP_ARCH(SSE2)
#include <immintrin.h>
#endif

#include "Common/Input/InputState.h"
#include "Common/Math/math_util.h"
#include "Common/Render/DrawBuffer.h"
#include "Common/System/NativeApp.h"
#include "Common/System/System.h"
#include "Common/Thread/ThreadUtil.h"
#include "Common/Data/Format/IniFile.h"
#include "Common/TimeUtil.h"

#include "Common/ArmEmitter.h"
#if PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64)
#include "Common/x64Emitter.h"
#elif PPSSPP_ARCH(ARM64)
#include "Common/Arm64Emitter.h"
#endif
#include "Common/BitScan.h"
#include "Common/CPUDetect.h"
#include "Common/Thread/ThreadManager.h"
#include "Common/ExceptionHandlerSetup.h"
#include "Common/MemoryUtil.h"
#include "Core/RollbackWriteTracker.h"
#include "Common/Log.h"
#include "Common/StringUtils.h"
#include "Core/Config.h"
#include "Core/FrameTiming.h"
#include "Common/Data/Convert/ColorConv.h"
#include "Common/File/VFS/VFS.h"
#include "Common/File/VFS/DirectoryReader.h"
#include "Common/Math/fast/fast_matrix.h"
#include "Common/Serialize/Serializer.h"
#include "Common/Serialize/SerializeFuncs.h"
#include "Common/Serialize/SerializeMap.h"
#include "Common/Serialize/SerializeSet.h"
#include "Common/Serialize/SerializeList.h"
#include <map>
#include <set>
#include <list>
#include "Core/CmdLine.h"
#include "Core/HW/SasReverb.h"
#include "Common/Data/Collections/Hashmaps.h"
#include "Core/Util/BlockAllocator.h"
#include "Core/Debugger/Breakpoints.h"
#include "Core/Debugger/SymbolMap.h"
#include "Common/UI/Root.h"
#include "Common/UI/View.h"
#include "Common/UI/ViewGroup.h"
#include "Core/Debugger/MemBlockInfo.h"
#include "Core/FileLoaders/CachingFileLoader.h"
#include "Core/FileSystems/FileSystem.h"
#include "Core/FileSystems/ISOFileSystem.h"
#include "Core/MemMap.h"
#include "Core/KeyMap.h"
#include "Core/ControlMapper.h"
#include "Core/HLE/sceCtrl.h"
#include "Core/Util/PathUtil.h"
#include "Core/MIPS/MIPSVFPUUtils.h"
#include "GPU/Common/TextureDecoder.h"
#include "GPU/Common/GPUStateUtils.h"
#include "GPU/Math3D.h"

#include "Common/File/AndroidContentURI.h"

#include "unittest/JitHarness.h"
#include "unittest/TestVertexJit.h"
#include "unittest/UnitTest.h"
#include "ext/ggpo/sync.h"
#undef ASSERT

// Set to true for more verbose unit tests.
bool g_testLog = false;

std::string System_GetProperty(SystemProperty prop) { return ""; }
std::vector<std::string> System_GetPropertyStringVec(SystemProperty prop) { return std::vector<std::string>(); }
int64_t System_GetPropertyInt(SystemProperty prop) {
	return -1;
}
float System_GetPropertyFloat(SystemProperty prop) {
	return -1;
}
bool System_GetPropertyBool(SystemProperty prop) {
	switch (prop) {
	case SYSPROP_CAN_JIT:
		return true;
	default:
		return false;
	}
}
void System_Notify(SystemNotification notification) {}
void System_PostUIMessage(UIMessage message, std::string_view param) {}
void System_RunOnMainThread(std::function<void()>) {}
void System_AudioGetDebugStats(char *buf, size_t bufSize) { if (buf) buf[0] = '\0'; }
void System_AudioClear() {}
void System_AudioPushSamples(const s32 *audio, int numSamples, float volume) {}
bool System_AudioReplaceRecentSamples(const s32 *audio, int numSamples, float volume) { return false; }
std::vector<std::string> System_GetCameraDeviceList() { return std::vector<std::string>(); }

// Temporary hacks around annoying linking errors.  Copied from Headless.
void NativeFrame(GraphicsContext *graphicsContext) {}
void NativeResized() {}

bool System_MakeRequest(SystemRequestType type, int requestId, const std::string &param1, const std::string &param2, int64_t param3, int64_t param4) { return false; }
// Pulled in via Core/WebServer.cpp's OpenWebDebugger(), which CmdLine.cpp now references.
void System_LaunchUrl(LaunchUrlType urlType, std::string_view url) {}
void System_InputBoxGetString(const std::string &title, const std::string &defaultValue, std::function<void(bool, const std::string &)> cb) { cb(false, ""); }
void System_AskForPermission(SystemPermission permission) {}
PermissionStatus System_GetPermissionStatus(SystemPermission permission) { return PERMISSION_STATUS_GRANTED; }

// TODO: To avoid having to define these here, these should probably be turned into system "requests".
// To clear the secret entirely, just save an empty string.
bool NativeSaveSecret(std::string_view nameOfSecret, std::string_view data) { return false; }
std::string NativeLoadSecret(std::string_view nameOfSecret) { return ""; }

#if PPSSPP_PLATFORM(ANDROID)
JNIEnv *getEnv() {
	return nullptr;
}

jclass findClass(const char *name) {
	return nullptr;
}

bool System_AudioRecordingIsAvailable() { return false; }
bool System_AudioRecordingState() { return false; }
#endif

#ifndef M_PI_2
#define M_PI_2     1.57079632679489661923
#endif

bool TestMathUtil() {
	EXPECT_FALSE(my_isinf(1.0));
	volatile float zero = 0.0f;
	EXPECT_TRUE(my_isinf(1.0f/zero));
	EXPECT_FALSE(my_isnan(1.0f/zero));
	return true;
}

bool TestParsers() {
	const char *macstr = "01:02:03:ff:fe:fd";
	uint8_t mac[6];
	ParseMacAddress(macstr, mac);
	EXPECT_TRUE(mac[0] == 1);
	EXPECT_TRUE(mac[1] == 2);
	EXPECT_TRUE(mac[2] == 3);
	EXPECT_TRUE(mac[3] == 255);
	EXPECT_TRUE(mac[4] == 254);
	EXPECT_TRUE(mac[5] == 253);
	return true;
}

bool TestTruncateCpy() {
	// Normal in-bounds copy.
	char buf[8];
	size_t len = truncate_cpy_len(buf, "abc", 3);
	EXPECT_EQ_INT((int)len, 3);
	EXPECT_TRUE(strcmp(buf, "abc") == 0);

	// Exact fit (source length is Count - 1).
	len = truncate_cpy_len(buf, "abcdefg", 7);
	EXPECT_EQ_INT((int)len, 7);
	EXPECT_TRUE(strcmp(buf, "abcdefg") == 0);

	// Overflow - truncated to Count - 1 chars.
	len = truncate_cpy_len(buf, "abcdefghij", 10);
	EXPECT_EQ_INT((int)len, 7);
	EXPECT_TRUE(strcmp(buf, "abcdefg") == 0);

	// Zero-length source used to underflow to out[-1].
	buf[0] = 'X';
	len = truncate_cpy_len(buf, "", 0);
	EXPECT_EQ_INT((int)len, 0);
	EXPECT_EQ_INT((int)buf[0], 0);

	// Simple concatenation.
	char catBuf[16];
	len = truncate_cat(catBuf, sizeof(catBuf), "abc", 3, "def", 3);
	EXPECT_EQ_INT((int)len, 6);
	EXPECT_TRUE(strcmp(catBuf, "abcdef") == 0);

	// Truncation when the combined length exceeds the buffer.
	len = truncate_cat(catBuf, 8, "abcd", 4, "efghij", 6);
	EXPECT_EQ_INT((int)len, 7);
	EXPECT_TRUE(strcmp(catBuf, "abcdefg") == 0);

	// src1 alone already fills/overflows the buffer.
	len = truncate_cat(catBuf, 4, "abcdefg", 7, "xyz", 3);
	EXPECT_EQ_INT((int)len, 3);
	EXPECT_TRUE(strcmp(catBuf, "abc") == 0);

	// Both empty used to underflow to out[-1].
	catBuf[0] = 'X';
	len = truncate_cat(catBuf, sizeof(catBuf), "", 0, "", 0);
	EXPECT_EQ_INT((int)len, 0);
	EXPECT_EQ_INT((int)catBuf[0], 0);
	return true;
}

bool TestUtf8() {
	// Valid multi-byte UTF-8 (ASCII + 2-byte 'é' + 3-byte '€') round-trips unchanged.
	const std::string valid = "abc \xC3\xA9 \xE2\x82\xAC";
	EXPECT_TRUE(SanitizeUTF8(valid) == valid);

	// u8_nextchar must stop at the end of the buffer instead of reading past a
	// truncated multi-byte sequence (a lead byte with no continuation bytes).
	{
		std::string s = "abc";
		s += (char)0xF4;
		int index = 3;
		int size = (int)s.size();
		uint32_t c = u8_nextchar(s.data(), &index, size);
		EXPECT_EQ_INT(index, size);
		EXPECT_EQ_INT((int)c, 0xF4);
	}

	// A long run of stray continuation bytes must not walk off the end of the
	// internal offsetsFromUTF8 table (used to read arbitrarily far out of bounds).
	{
		std::string s(32, (char)0x80);
		int index = 0;
		int size = (int)s.size();
		uint32_t c = u8_nextchar(s.data(), &index, size);
		EXPECT_TRUE(index > 0 && index <= size);
	}

	// SanitizeUTF8 on a string that ends mid-sequence must not read or write past
	// the buffer, and must preserve the well-formed leading portion.
	{
		std::string truncated = "abc";
		truncated += (char)0xF4;
		std::string sanitized = SanitizeUTF8(truncated);
		EXPECT_TRUE(sanitized.substr(0, 3) == "abc");
	}

	// ConvertUTF8ToJavaModifiedUTF8 must simply drop an incomplete trailing
	// sequence rather than asserting or crashing.
	{
		std::string input = "abc";
		input += (char)0xF0;
		std::string output;
		ConvertUTF8ToJavaModifiedUTF8(&output, input);
		EXPECT_TRUE(output == "abc");
	}

	// ReplaceInvalidUTF8 must always return well-formed UTF-8, keeping the good parts.  This one
	// guards a WebSocket text frame (memory.readString reads arbitrary emulated memory), where a
	// single bad byte getting through disconnects conforming clients.
	{
		const std::string replacement = "\xEF\xBF\xBD";  // U+FFFD

		// Valid input is returned untouched, including 1/2/3/4-byte sequences.
		const std::string allValid = "abc \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x8E\xAE";
		EXPECT_TRUE(ReplaceInvalidUTF8(allValid) == allValid);
		EXPECT_TRUE(ReplaceInvalidUTF8("") == "");

		// Unlike SanitizeUTF8, it keeps going past the bad byte instead of truncating there.
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("ab\xFF" "cd")) == "ab" + replacement + "cd");

		// One replacement per bad byte, and resynchronization on the next valid sequence.
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\x80\x80")) == replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xC3")) == replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xC3?")) == replacement + "?");

		// Sequences that lenient decoders accept but that aren't legal UTF-8: overlong encodings,
		// surrogates, and anything past U+10FFFF.
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xC0\xAF")) == replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xE0\x80\xAF")) == replacement + replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xED\xA0\x80")) == replacement + replacement + replacement);
		EXPECT_TRUE(ReplaceInvalidUTF8(std::string("\xF4\x90\x80\x80")) == replacement + replacement + replacement + replacement);

		// Whatever the input, the output must itself survive a re-run unchanged - i.e. be valid.
		for (int b = 0; b < 256; ++b) {
			std::string input = "a";
			input += (char)b;
			input += "b";
			const std::string once = ReplaceInvalidUTF8(input);
			EXPECT_TRUE(ReplaceInvalidUTF8(once) == once);
		}
	}

	return true;
}

// PointerWrap is the savestate serializer. The same DoState() code runs in MEASURE, WRITE and READ
// mode, so mistakes here don't show up as compile errors - they show up as savestates that don't
// load, or worse. Everything read back came off disk and is therefore attacker-controllable, so the
// corrupt-input cases below matter as much as the round trips.

struct SerializerPOD {
	u32 a;
	s16 b;
	u8 c;
	float d;
};

// Held by pointer in a map below, the way a lot of HLE state is (sceMpeg's contexts, sceFont's
// fonts, sceKernelThread's pending calls, ...).
struct SerializerTestObj {
	u32 value = 0;
	void DoState(PointerWrap &p) {
		Do(p, value);
	}
};

// Shaped like real DoState() code: a versioned section, a few fields, and one field that only
// exists from version 2 on. Set version to 1 before serializing to produce an old-format buffer.
struct SerializerTestState {
	int version = 2;
	u32 a = 0;
	std::string name;
	std::vector<u32> values;
	int addedInV2 = 0;

	void DoState(PointerWrap &p) {
		PointerWrapSection s = p.Section("TestState", 1, version);
		if (!s)
			return;
		Do(p, a);
		Do(p, name);
		Do(p, values);
		if (s >= 2)
			Do(p, addedInV2);
	}
};

// Measures, then rewinds into a buffer of exactly the measured size - the same sequence
// CChunkFileReader::MeasureAndSavePtr() uses, so the measure-vs-write checkpoint machinery gets
// exercised as well. Returns false if either pass reported an error or the two disagreed.
template <class Func>
static bool SerializerWrite(std::vector<u8> *out, Func f) {
	u8 *ptr = nullptr;
	PointerWrap p(&ptr, PointerWrap::MODE_MEASURE);
	f(p);
	if (p.Failed())
		return false;
	// Fill with junk so a field the write pass forgets shows up as garbage rather than zero.
	out->assign(p.Offset(), 0xCD);
	p.RewindForWrite(out->empty() ? nullptr : &(*out)[0]);
	f(p);
	return p.CheckAfterWrite() && !p.Failed();
}

// Reads out of a copy of the buffer with the read end set, which is what LoadPtr() does and what
// all the bounds checks depend on.
template <class Func>
static PointerWrap::Error SerializerRead(const std::vector<u8> &buf, Func f) {
	std::vector<u8> copy = buf;
	u8 *ptr = copy.empty() ? nullptr : &copy[0];
	PointerWrap p(&ptr, PointerWrap::MODE_READ);
	if (!copy.empty())
		p.SetReadEnd(&copy[0] + copy.size());
	f(p);
	return p.error;
}

// A buffer whose first four bytes are a length/count field, for feeding hand-corrupted values in.
static std::vector<u8> SerializerBufferWithCount(int count, size_t totalSize) {
	std::vector<u8> buf(totalSize < sizeof(int) ? sizeof(int) : totalSize, 0);
	memcpy(&buf[0], &count, sizeof(int));
	return buf;
}

struct SerializerReservedTestState {
	SerializerTestState nested;
	std::string text;
	std::wstring wide;
	std::u16string utf16;
	std::vector<u32> values;
	std::map<u32, std::string> mapping;
	std::array<u8, 17> raw{};
	int measures = 0, writes = 0;
	void DoState(PointerWrap &p) {
		if (p.mode == PointerWrap::MODE_MEASURE) ++measures;
		if (p.mode == PointerWrap::MODE_WRITE) ++writes;
		auto section = p.Section("ReservedSnapshot", 1);
		if (!section) return;
		Do(p, text); Do(p, wide); Do(p, utf16); Do(p, values); Do(p, mapping);
		nested.DoState(p);
		// Same checked direct-output pattern as the RAM copy callback.
		if (!p.CheckWrite(raw.size())) return;
		if (p.mode == PointerWrap::MODE_WRITE) memcpy(*p.ptr, raw.data(), raw.size());
		else if (p.mode == PointerWrap::MODE_READ) {
			if (!p.CheckRead(raw.size())) return;
			memcpy(raw.data(), *p.ptr, raw.size());
		}
		p.SkipBytes(raw.size());
	}
};

bool TestSerializer() {
	// The single-pass writer must keep the existing bytes and decode format,
	// including changing container lengths across repeated use of one buffer.
	{
		SerializerReservedTestState state;
		std::vector<u8> classic, reserved;
		reserved.reserve(64 * 1024);
		const auto *allocation = reserved.data();
		for (u32 iteration = 0; iteration < 200; ++iteration) {
			state.text.assign((iteration * 37) % 257, char(iteration));
			state.wide.assign(iteration % 71, wchar_t(0x1234 + iteration));
			state.utf16.assign(iteration % 53, char16_t(0x4321 + iteration));
			state.values.assign((iteration * 19) % 127, iteration ^ 0x71234567);
			state.mapping = {{1, "one"}, {iteration + 2, state.text}};
			state.nested.version = 1 + (iteration & 1);
			state.nested.name = state.text;
			state.nested.values = state.values;
			state.raw.fill((u8)iteration);
			state.measures = state.writes = 0;
			EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &classic), CChunkFileReader::ERROR_NONE);
			EXPECT_EQ_INT(state.measures, 1); EXPECT_EQ_INT(state.writes, 1);
			state.measures = state.writes = 0;
			EXPECT_EQ_INT(CChunkFileReader::SaveToReservedPtr(state, &reserved, 64 * 1024), CChunkFileReader::ERROR_NONE);
			EXPECT_EQ_INT(state.measures, 0); EXPECT_EQ_INT(state.writes, 1);
			EXPECT_TRUE(reserved == classic);
			EXPECT_TRUE(reserved.data() == allocation);
			SerializerReservedTestState loaded;
			std::string error;
			EXPECT_EQ_INT(CChunkFileReader::LoadPtr(reserved.data(), reserved.size(), loaded, &error), CChunkFileReader::ERROR_NONE);
			EXPECT_TRUE(loaded.text == state.text && loaded.wide == state.wide && loaded.utf16 == state.utf16);
			EXPECT_TRUE(loaded.values == state.values && loaded.mapping == state.mapping && loaded.raw == state.raw);
		}
		// Every too-short write limit must fail without modifying its guard bytes,
		// including failures inside markers, primitive fields, strings and raw RAM.
		for (size_t limit = 0; limit <= classic.size(); ++limit) {
			std::vector<u8> guarded(classic.size() + 32, 0xA7);
			u8 *ptr = guarded.data();
			PointerWrap p(&ptr, PointerWrap::MODE_WRITE);
			p.SetWriteBuffer(&guarded, limit);
			state.DoState(p);
			EXPECT_EQ_INT(p.Failed(), limit < classic.size());
			EXPECT_TRUE(p.Offset() <= limit);
			for (size_t i = limit; i < guarded.size(); ++i) EXPECT_EQ_INT(guarded[i], 0xA7);
			if (limit == classic.size()) EXPECT_TRUE(std::equal(classic.begin(), classic.end(), guarded.begin()));
		}
		std::vector<u8> tiny;
		tiny.reserve(32);
		EXPECT_EQ_INT(CChunkFileReader::SaveToReservedPtr(state, &tiny, 32), CChunkFileReader::ERROR_BROKEN_STATE);
		EXPECT_TRUE(tiny.empty());
		EXPECT_EQ_INT(CChunkFileReader::SaveToReservedPtr(state, &tiny, tiny.capacity() + 1), CChunkFileReader::ERROR_BAD_ALLOC);
		EXPECT_EQ_INT(CChunkFileReader::SaveToReservedPtr(state, nullptr, 32), CChunkFileReader::ERROR_BAD_ALLOC);
		std::vector<u8> skipped(16, 0xA7);
		u8 *ptr = skipped.data();
		PointerWrap p(&ptr, PointerWrap::MODE_WRITE);
		p.SetWriteBuffer(&skipped, skipped.size());
		p.SkipBytes(SIZE_MAX);
		EXPECT_TRUE(p.Failed()); EXPECT_EQ_INT(p.Offset(), 0);
		for (u8 byte : skipped) EXPECT_EQ_INT(byte, 0xA7);
	}

	// Plain values and PODs survive a measure/write/read round trip, and the measure pass agrees
	// with the write pass about the size.
	{
		SerializerPOD pod{ 0x12345678, -1234, 0xAB, 1.5f };
		u32 plain = 0xDEADBEEF;
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, plain);
			Do(p, pod);
		}));
		EXPECT_EQ_INT((int)buf.size(), (int)(sizeof(u32) + sizeof(SerializerPOD)));

		u32 outPlain = 0;
		SerializerPOD outPod{};
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outPlain);
			Do(p, outPod);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_HEX(outPlain, plain);
		EXPECT_EQ_HEX(outPod.a, pod.a);
		EXPECT_EQ_INT(outPod.b, pod.b);
		EXPECT_EQ_INT(outPod.c, pod.c);
		EXPECT_EQ_FLOAT(outPod.d, pod.d);
	}

	// Strings, including the empty one and one with an embedded NUL - the length is serialized
	// separately, so the NUL shouldn't truncate anything.
	{
		std::string empty;
		std::string normal = "hello savestate";
		std::string embedded("a\0b", 3);
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, empty);
			Do(p, normal);
			Do(p, embedded);
		}));

		std::string outEmpty = "junk", outNormal, outEmbedded;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outEmpty);
			Do(p, outNormal);
			Do(p, outEmbedded);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_TRUE(outEmpty.empty());
		EXPECT_EQ_STR(outNormal, normal);
		EXPECT_EQ_INT((int)outEmbedded.size(), 3);
		EXPECT_TRUE(outEmbedded == embedded);
	}

	// The containers that DoState() code actually uses.
	{
		std::vector<u32> vec{ 1, 2, 3, 0xFFFFFFFF };
		std::vector<std::string> strs{ "one", "", "three" };
		std::map<u32, u32> map{ { 5, 50 }, { 1, 10 }, { 9, 90 } };
		std::set<u32> set{ 7, 3, 11 };
		std::list<u32> list{ 4, 5, 6 };
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, vec);
			Do(p, strs);
			Do(p, map);
			Do(p, set);
			Do(p, list);
		}));

		// Deliberately non-empty to start with, so a load that forgets to clear shows up.
		std::vector<u32> outVec{ 99, 99 };
		std::vector<std::string> outStrs{ "junk" };
		std::map<u32, u32> outMap{ { 123, 456 } };
		std::set<u32> outSet{ 123 };
		std::list<u32> outList{ 99 };
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outVec);
			Do(p, outStrs);
			Do(p, outMap);
			Do(p, outSet);
			Do(p, outList);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_TRUE(outVec == vec);
		EXPECT_TRUE(outStrs == strs);
		EXPECT_TRUE(outMap == map);
		EXPECT_TRUE(outSet == set);
		EXPECT_TRUE(outList == list);
	}

	// Sections: a matching title and an acceptable version give a usable section, and the marker
	// the section destructor writes lines up on read.
	{
		SerializerTestState state;
		state.a = 0x1234;
		state.name = "statename";
		state.values = { 10, 20 };
		state.addedInV2 = 77;
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { state.DoState(p); }));

		SerializerTestState out;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { out.DoState(p); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_HEX(out.a, state.a);
		EXPECT_EQ_STR(out.name, state.name);
		EXPECT_TRUE(out.values == state.values);
		EXPECT_EQ_INT(out.addedInV2, state.addedInV2);

		// A section written by a newer build than we understand must be refused, not
		// misinterpreted - this is what stops a future savestate from being read as garbage.
		bool sectionUsable = true;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			PointerWrapSection s = p.Section("TestState", 1, 1);
			sectionUsable = (bool)s;
		}), (int)PointerWrap::ERROR_FAILURE);
		EXPECT_FALSE(sectionUsable);

		// So must a different section title where we expected this one.
		sectionUsable = true;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			PointerWrapSection s = p.Section("SomethingElse", 1, 2);
			sectionUsable = (bool)s;
		}), (int)PointerWrap::ERROR_FAILURE);
		EXPECT_FALSE(sectionUsable);
	}

	// The backwards compatibility mechanism itself: a version 1 buffer read by version 2 code
	// yields a version 1 section, and the field that didn't exist yet keeps its default.
	{
		SerializerTestState old;
		old.version = 1;
		old.a = 0xAAAA;
		old.name = "old";
		old.values = { 1 };
		old.addedInV2 = 12345;  // Not written at version 1.
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { old.DoState(p); }));

		SerializerTestState out;  // version 2, addedInV2 defaults to 0
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { out.DoState(p); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_HEX(out.a, old.a);
		EXPECT_EQ_STR(out.name, old.name);
		EXPECT_EQ_INT(out.addedInV2, 0);
	}

	// A truncated savestate has to fail cleanly at every possible cut point rather than read past
	// the end of the buffer. This is the case a corrupt file on disk actually produces.
	{
		SerializerTestState state;
		state.a = 0x5555;
		state.name = "truncate me";
		state.values = { 1, 2, 3, 4, 5 };
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { state.DoState(p); }));

		for (size_t cut = 1; cut < buf.size(); ++cut) {
			std::vector<u8> truncated(buf.begin(), buf.begin() + cut);
			SerializerTestState out;
			const PointerWrap::Error err = SerializerRead(truncated, [&](PointerWrap &p) { out.DoState(p); });
			if (err != PointerWrap::ERROR_FAILURE) {
				printf("Truncating to %d of %d bytes was accepted\n", (int)cut, (int)buf.size());
				return false;
			}
		}
	}

	// Hand-corrupted counts and lengths. In each case there is nowhere near enough buffer left for
	// what the header claims, so the load must be refused before anything is allocated or copied.
	{
		// A vector claiming four billion elements.
		{
			std::vector<u8> buf = SerializerBufferWithCount((int)0xFFFFFFFF, 64);
			std::vector<u32> out;
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, out); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_TRUE(out.empty());
		}
		// A map, a set and a list claiming the same.
		{
			std::vector<u8> buf = SerializerBufferWithCount((int)0xFFFFFFFF, 64);
			std::map<u32, u32> outMap;
			std::set<u32> outSet;
			std::list<u32> outList;
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outMap); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outSet); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outList); }), (int)PointerWrap::ERROR_FAILURE);
			EXPECT_TRUE(outMap.empty());
			EXPECT_TRUE(outSet.empty());
			EXPECT_TRUE(outList.empty());
		}
		// Strings: negative, absurd, zero (there is always at least a NUL byte), and merely longer
		// than what's left in the buffer.
		{
			const int lengths[] = { -1, 0x7FFFFFFF, 0, 1000 };
			for (size_t i = 0; i < ARRAY_SIZE(lengths); ++i) {
				std::vector<u8> buf = SerializerBufferWithCount(lengths[i], 64);
				std::string out = "untouched";
				const PointerWrap::Error err = SerializerRead(buf, [&](PointerWrap &p) { Do(p, out); });
				if (err != PointerWrap::ERROR_FAILURE) {
					printf("String length %d was accepted\n", lengths[i]);
					return false;
				}
			}
		}
		// u16strings are measured in bytes, so on top of the above they can also claim a length
		// that isn't a whole number of characters.
		{
			const int lengths[] = { -1, 0x7FFFFFFF, 0, 1, 3, 1000 };
			for (size_t i = 0; i < ARRAY_SIZE(lengths); ++i) {
				std::vector<u8> buf = SerializerBufferWithCount(lengths[i], 64);
				std::u16string out = u"untouched";
				const PointerWrap::Error err = SerializerRead(buf, [&](PointerWrap &p) { Do(p, out); });
				if (err != PointerWrap::ERROR_FAILURE) {
					printf("u16string byte length %d was accepted\n", lengths[i]);
					return false;
				}
			}
		}
	}

	// Maps of pointers, which is how most HLE contexts are savestated. Loading deletes whatever
	// was in the map before reading the new contents, so bailing out on a corrupt count must not
	// leave the freed pointers behind - the next access to them, or the destructor, would be a
	// use-after-free.
	{
		std::map<u32, SerializerTestObj *> ptrMap;
		ptrMap[1] = new SerializerTestObj();
		ptrMap[1]->value = 0x1111;
		ptrMap[7] = new SerializerTestObj();
		ptrMap[7]->value = 0x7777;
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { Do(p, ptrMap); }));

		std::map<u32, SerializerTestObj *> outMap;
		outMap[99] = new SerializerTestObj();
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { Do(p, outMap); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_INT((int)outMap.size(), 2);
		EXPECT_EQ_HEX(outMap[1]->value, (u32)0x1111);
		EXPECT_EQ_HEX(outMap[7]->value, (u32)0x7777);

		std::vector<u8> badBuf = SerializerBufferWithCount((int)0xFFFFFFFF, 64);
		EXPECT_EQ_INT((int)SerializerRead(badBuf, [&](PointerWrap &p) { Do(p, outMap); }), (int)PointerWrap::ERROR_FAILURE);
		const bool leftDangling = !outMap.empty();
		outMap.clear();  // Must not delete these - the loader already did.
		EXPECT_FALSE(leftDangling);

		for (const std::pair<const u32, SerializerTestObj *> &entry : ptrMap)
			delete entry.second;
	}

	// Valid u16strings still round trip, including the empty one.
	{
		std::u16string empty;
		std::u16string text = u"unicode";
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) {
			Do(p, empty);
			Do(p, text);
		}));
		std::u16string outEmpty = u"junk", outText;
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) {
			Do(p, outEmpty);
			Do(p, outText);
		}), (int)PointerWrap::ERROR_NONE);
		EXPECT_TRUE(outEmpty.empty());
		EXPECT_TRUE(outText == text);
	}

	// Once a failure is latched the serializer drops to MODE_NOOP and stops touching the caller's
	// data, so the rest of a broken savestate can be walked without doing damage. A warning, on the
	// other hand, must not stop anything.
	{
		std::vector<u8> buf = SerializerBufferWithCount(-1, 64);
		u32 shouldBeUntouched = 0x11111111;
		std::string alsoUntouched = "keepme";
		bool wentNoop = false;
		const PointerWrap::Error err = SerializerRead(buf, [&](PointerWrap &p) {
			std::string bad;
			Do(p, bad);  // fails: negative length
			wentNoop = p.mode == PointerWrap::MODE_NOOP;
			Do(p, shouldBeUntouched);
			Do(p, alsoUntouched);
		});
		EXPECT_EQ_INT((int)err, (int)PointerWrap::ERROR_FAILURE);
		EXPECT_TRUE(wentNoop);
		EXPECT_EQ_HEX(shouldBeUntouched, (u32)0x11111111);
		EXPECT_EQ_STR(alsoUntouched, std::string("keepme"));

		u8 *ptr = &buf[0];
		PointerWrap p(&ptr, PointerWrap::MODE_READ);
		p.SetError(PointerWrap::ERROR_WARNING);
		EXPECT_FALSE(p.Failed());
		EXPECT_EQ_INT((int)p.mode, (int)PointerWrap::MODE_READ);
	}

	// A marker that doesn't match means the writer and reader disagree about the layout, which has
	// to be a hard failure - carrying on would read every following field from the wrong offset.
	{
		std::vector<u8> buf;
		EXPECT_TRUE(SerializerWrite(&buf, [&](PointerWrap &p) { p.DoMarker("Thing", 0x1234); }));
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { p.DoMarker("Thing", 0x1234); }), (int)PointerWrap::ERROR_NONE);
		EXPECT_EQ_INT((int)SerializerRead(buf, [&](PointerWrap &p) { p.DoMarker("Thing", 0x4321); }), (int)PointerWrap::ERROR_FAILURE);
	}

	// The measure pass and the write pass have to visit the same sections at the same offsets;
	// CheckAfterWrite() exists to catch DoState() code whose behaviour depends on something that
	// changed in between. Fake exactly that and make sure it's noticed rather than silently
	// producing a savestate that can't be loaded.
	{
		int pass = 0;
		std::vector<u8> buf;
		EXPECT_FALSE(SerializerWrite(&buf, [&](PointerWrap &p) {
			u32 v = 0;
			PointerWrapSection s = p.Section(pass++ == 0 ? "SectionA" : "SectionB", 1);
			if (s)
				Do(p, v);
		}));
	}

	return true;
}

bool TestMemBlockInfoSaveState() {
	MemBlockInfoInit();
	MemBlockOverrideDetailed();

	// Split the single initial slab (which spans the whole address space) into several
	// pieces, so the savestate has more than just the first slab.
	NotifyMemInfo(MemBlockFlags::ALLOC, 0x08800000, 0x1000, "InitialTag", 10);
	NotifyMemInfo(MemBlockFlags::ALLOC, 0x08810000, 0x1000, "SecondTag", 9);
	// FindMemInfo flushes pending notifications into the actual slab maps.
	FindMemInfo(0x08800000, 0x20000);

	// Round-trip through the savestate serializer.  This used to leave every slab but
	// the first with an uninitialized tagLen, which MemSlabMap::Split() would later use
	// as an unbounded memcpy length into a fixed 128 byte buffer, corrupting the heap.
	uint8_t *measurePtr = nullptr;
	PointerWrap pm(&measurePtr, PointerWrap::MODE_MEASURE);
	MemBlockInfoDoState(pm);
	size_t stateSize = (size_t)measurePtr;
	EXPECT_TRUE(stateSize > 0);

	std::vector<uint8_t> buffer(stateSize);
	uint8_t *writePtr = &buffer[0];
	PointerWrap pw(&writePtr, PointerWrap::MODE_WRITE);
	MemBlockInfoDoState(pw);

	uint8_t *readPtr = &buffer[0];
	PointerWrap pr(&readPtr, PointerWrap::MODE_READ);
	MemBlockInfoDoState(pr);

	// Force a split on a slab that was just loaded from the savestate - this is what used
	// to corrupt the heap (or crash outright) before the fix.
	NotifyMemInfo(MemBlockFlags::ALLOC, 0x08800100, 0x10, "SplitTag", 8);
	auto results = FindMemInfo(0x08800000, 0x20000);
	EXPECT_TRUE(!results.empty());

	MemBlockReleaseDetailed();
	MemBlockInfoShutdown();
	return true;
}

// Covers BreakpointManager::ChangeBreakPointAddress(), which the ImDebugger uses to relocate a
// breakpoint the user is editing. Only the pure bookkeeping is exercised here - there's no JIT in
// this build, so the cache invalidation it also does is a no-op.
bool TestBreakpoints() {
	const u32 kAddrA = 0x08804000;
	const u32 kAddrB = 0x08804100;
	const u32 kAddrC = 0x08804200;

	g_breakpoints.AddBreakPoint(kAddrA);
	g_breakpoints.ChangeBreakPoint(kAddrA, BreakAction(BREAK_ACTION_PAUSE | BREAK_ACTION_LOG));
	// Pretend it tripped a few times, so the reset below is actually testing something.
	g_breakpoints.GetBreakpointRefs()[0].numHits = 7;

	// A plain move: gone from the old address, present at the new one, action carried over, and the
	// hit count (which belonged to the old address) reset.
	EXPECT_TRUE(g_breakpoints.ChangeBreakPointAddress(kAddrA, kAddrB));
	EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(kAddrA));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrB));
	{
		std::vector<BreakPoint> bps = g_breakpoints.GetBreakpoints();
		EXPECT_EQ_INT((int)bps.size(), 1);
		EXPECT_EQ_INT((int)bps[0].action, (int)(BREAK_ACTION_PAUSE | BREAK_ACTION_LOG));
		EXPECT_EQ_INT((int)bps[0].numHits, 0);
	}

	// Moving onto an address that already has a breakpoint must be refused rather than creating a
	// duplicate - FindBreakpoint() only ever returns one entry per address, so the other would be
	// silently dead. Neither breakpoint should move.
	g_breakpoints.AddBreakPoint(kAddrC);
	EXPECT_FALSE(g_breakpoints.ChangeBreakPointAddress(kAddrB, kAddrC));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrB));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrC));
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 2);

	// Nothing to move.
	EXPECT_FALSE(g_breakpoints.ChangeBreakPointAddress(kAddrA, 0x08804300));
	EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(0x08804300));

	// Moving somewhere it already is succeeds and does nothing.
	EXPECT_TRUE(g_breakpoints.ChangeBreakPointAddress(kAddrB, kAddrB));
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrB));
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 2);

	g_breakpoints.RemoveBreakPoint(kAddrB);
	g_breakpoints.RemoveBreakPoint(kAddrC);
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 0);
	return true;
}

// The one-shot breakpoint behind step-over/step-out/run-until. It deliberately lives outside the
// user's breakpoint list, so the two must not be able to see or clobber each other.
bool TestTempBreakpoints() {
	const u32 kAddrA = 0x08804000;
	const u32 kAddrB = 0x08804100;

	// ExecBreakPoint's log path asks the symbol map to describe the address, and the unit test
	// build leaves g_symbolMap null (the emulator always creates one at boot).
	SymbolMap symbolMap;
	g_symbolMap = &symbolMap;

	g_breakpoints.SetTempBreakPoint(kAddrA);
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	// Invisible to the user's list, but the interpreter and JIT still have to check the address.
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 0);
	EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(kAddrA));
	EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(kAddrA));
	EXPECT_TRUE(g_breakpoints.RangeContainsBreakPoint(kAddrA - 4, 16));
	// This one is the trap: with no user breakpoints at all, the run loops and the JIT skip
	// breakpoint checking entirely unless HasBreakPoints() accounts for the temporary one.
	EXPECT_TRUE(g_breakpoints.HasBreakPoints());

	// Only one at a time - a second request replaces rather than accumulating.
	g_breakpoints.SetTempBreakPoint(kAddrB);
	EXPECT_FALSE(g_breakpoints.NeedsBreakCheckAt(kAddrA));
	EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(kAddrB));

	// A log-only user breakpoint at the same address is the case that used to break stepping: the
	// user breakpoint must log without stopping, and the pending step must still complete.
	g_breakpoints.AddBreakPoint(kAddrB);
	g_breakpoints.ChangeBreakPoint(kAddrB, BREAK_ACTION_LOG);
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	{
		std::vector<BreakPoint> bps = g_breakpoints.GetBreakpoints();
		EXPECT_EQ_INT((int)bps.size(), 1);
		EXPECT_EQ_INT((int)bps[0].action, (int)BREAK_ACTION_LOG);
	}
	{
		// Both fire: the log from the user breakpoint, the pause from the temporary one.
		BreakAction action = g_breakpoints.ExecBreakPoint(kAddrB);
		EXPECT_TRUE((action & BREAK_ACTION_LOG) != 0);
		EXPECT_TRUE((action & BREAK_ACTION_PAUSE) != 0);
		EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints()[0].numHits, 1);
	}

	// Removing the user breakpoint must not take the temporary one with it, and vice versa.
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	g_breakpoints.RemoveBreakPoint(kAddrB);
	EXPECT_EQ_INT((int)g_breakpoints.GetBreakpoints().size(), 0);
	EXPECT_TRUE(g_breakpoints.HasTempBreakPoint());
	EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(kAddrB));

	g_breakpoints.ClearTempBreakPoint();
	EXPECT_FALSE(g_breakpoints.HasTempBreakPoint());
	EXPECT_FALSE(g_breakpoints.NeedsBreakCheckAt(kAddrB));
	EXPECT_FALSE(g_breakpoints.HasBreakPoints());

	// A user breakpoint alone still behaves normally after all that.
	g_breakpoints.AddBreakPoint(kAddrA);
	EXPECT_TRUE(g_breakpoints.IsAddressBreakPoint(kAddrA));
	EXPECT_TRUE((g_breakpoints.ExecBreakPoint(kAddrA) & BREAK_ACTION_PAUSE) != 0);
	g_breakpoints.RemoveBreakPoint(kAddrA);
	EXPECT_FALSE(g_breakpoints.HasBreakPoints());

	g_symbolMap = nullptr;
	return true;
}

// The execution cut must return through the outer CPU loop, execute the
// interrupted instruction once, and remain independent of user breakpoints.
bool TestExecutionBoundary() {
	EXPECT_TRUE(!Memory::IsActive());
	Core_ProcessCPUQueue();
	struct Environment {
		MIPSState *mips = currentMIPS;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		CoreState state = coreState;
		u32 memorySize = Memory::g_MemorySize;
		u64 token = 0;
		bool memory = false, timing = false;
		~Environment() {
			Core_ClearExecutionBoundary(token);
			g_breakpoints.ClearAllBreakPoints();
			if (timing) CoreTiming::Shutdown();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips;
			PSP_CoreParameter().cpuCore = cpu;
			coreState = state;
			Memory::g_MemorySize = memorySize;
		}
	} environment;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	constexpr u32 address = 0x08804000;
	for (CPUCore cpu : {CPUCore::INTERPRETER, CPUCore::JIT, CPUCore::IR_INTERPRETER, CPUCore::JIT_IR}) {
		PSP_CoreParameter().cpuCore = cpu;
		mipsr4k.Reset();
		CoreTiming::Init(currentMIPS);
		environment.timing = true;
		Memory::WriteUnchecked_U32(0x25080001, address);  // addiu t0,t0,1
		Memory::WriteUnchecked_U32(0x08000000 | (address >> 2), address + 4);  // j address
		Memory::WriteUnchecked_U32(0, address + 8);
		currentMIPS->pc = address;
		g_breakpoints.ClearSkipFirst();
		int calls = 0;
		bool valid = true;
		EXPECT_EQ_INT(Core_SetExecutionBoundary(0, [] {}), 0);
		EXPECT_EQ_INT(Core_SetExecutionBoundary(address + 1, [] {}), 0);
		EXPECT_EQ_INT(Core_SetExecutionBoundary(address, {}), 0);
		environment.token = Core_SetExecutionBoundary(address, [&] {
			++calls;
			valid &= Core_IsExecutionBoundary() && coreState == CORE_RUNNING_CPU &&
				currentMIPS->pc == address && currentMIPS->r[8] == (u32)calls - 1;
			valid &= Core_SetExecutionBoundary(address, [] {}) == 0;
			if (calls == 3) Core_Stop();
		});
		EXPECT_TRUE(environment.token != 0);
		EXPECT_FALSE(Core_ClearExecutionBoundary(environment.token + 1));
		EXPECT_TRUE(g_breakpoints.HasBreakPoints());
		EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(address));
		EXPECT_TRUE(g_breakpoints.RangeContainsBreakPoint(address - 4, 12));
		EXPECT_FALSE(g_breakpoints.IsAddressBreakPoint(address));
		EXPECT_EQ_INT(g_breakpoints.GetBreakpoints().size(), 0);
		EXPECT_EQ_INT(Core_SetExecutionBoundary(address + 4, [] {}), 0);
		bool foreign = true;
		std::thread other([&] {
			foreign = Core_IsExecutionBoundary() || Core_ClearExecutionBoundary(environment.token) ||
				Core_SetExecutionBoundary(address, [] {}) != 0;
		});
		other.join();
		EXPECT_FALSE(foreign);
		coreState = CORE_RUNNING_CPU;
		currentMIPS->inDelaySlot = true;
		EXPECT_FALSE(Core_QueueExecutionBoundary(address));
		currentMIPS->inDelaySlot = false;
		EXPECT_EQ_INT(g_breakpoints.ExecBreakPoint(address), BREAK_ACTION_YIELD);
		EXPECT_EQ_INT(calls, 0);  // No callback while the JIT/interpreter is still on the stack.
		EXPECT_EQ_INT(coreState, CORE_REENTER_DISPATCH);
		coreState = CORE_RUNNING_CPU;  // The outer dispatcher consumes reentry.
		g_breakpoints.AddBreakPoint(address);
		g_breakpoints.ChangeBreakPoint(address, BREAK_ACTION_NONE);
		Core_RunLoopUntil(1000);
		EXPECT_TRUE(valid);
		EXPECT_EQ_INT(calls, 3);
		EXPECT_EQ_INT(currentMIPS->r[8], 2);
		EXPECT_EQ_INT(g_breakpoints.GetBreakpoints()[0].numHits, 2);
		EXPECT_FALSE(Core_IsExecutionBoundary());
		EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token));
		EXPECT_FALSE(Core_ClearExecutionBoundary(environment.token));
		g_breakpoints.RemoveBreakPoint(address);
		EXPECT_FALSE(g_breakpoints.HasBreakPoints());
		EXPECT_FALSE(g_breakpoints.NeedsBreakCheckAt(address));
		// One owner can interleave distinct cuts without skipping the next cut.
		std::vector<u32> cuts;
		currentMIPS->pc = address;
		currentMIPS->r[8] = 0;
		environment.token = Core_SetExecutionBoundaries({address, address + 4}, [&](u32 pc) {
			cuts.push_back(pc);
			if (cuts.size() == 5) Core_Stop();
			else Core_ReenterDispatcher();  // Restoring or invalidating code can request another dispatch.
		});
		EXPECT_TRUE(environment.token != 0);
		EXPECT_TRUE(g_breakpoints.NeedsBreakCheckAt(address + 4));
		EXPECT_TRUE(g_breakpoints.RangeContainsBreakPoint(address + 4, 4));
		coreState = CORE_RUNNING_CPU;
		Core_RunLoopUntil(1000);
		EXPECT_TRUE((cuts == std::vector<u32>{address, address + 4, address, address + 4, address}));
		EXPECT_EQ_INT(currentMIPS->r[8], 2);
		EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token));
		EXPECT_EQ_INT(Core_SetExecutionBoundaries({}, [](u32) {}), 0);
		EXPECT_EQ_INT(Core_SetExecutionBoundaries({address, address}, [](u32) {}), 0);
		EXPECT_EQ_INT(Core_SetExecutionBoundaries(std::vector<u32>(9, address), [](u32) {}), 0);
		// Receive draining and both reset barriers retain distinct owned cuts.
		std::vector<u32> maximum;
		for (u32 i = 0; i < CORE_MAX_EXECUTION_BOUNDARIES; ++i) {
			maximum.push_back(address + 0x100 + i * 4);
			Memory::WriteUnchecked_U32(0, maximum.back());
		}
		Memory::WriteUnchecked_U32(0x08000000 | (maximum[0] >> 2), maximum.back() + 4);
		Memory::WriteUnchecked_U32(0, maximum.back() + 8);
		cuts.clear(); currentMIPS->pc = maximum[0];
		environment.token = Core_SetExecutionBoundaries(maximum, [&](u32 pc) {
			cuts.push_back(pc);
			if (cuts.size() == maximum.size()) Core_Stop();
		});
		EXPECT_TRUE(environment.token != 0);
		coreState = CORE_RUNNING_CPU; Core_RunLoopUntil(1000);
		EXPECT_TRUE(cuts == maximum);
		EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token));
		maximum.push_back(maximum.back() + 4);
		EXPECT_EQ_INT(Core_SetExecutionBoundaries(maximum, [](u32) {}), 0);
		// Host frames can yield repeatedly at one CPU cut without executing the
		// instruction or advancing guest time. Normal execution then resumes once.
		const u32 previousLoopCount = currentMIPS->r[8];
		currentMIPS->pc = address; currentMIPS->r[8] = 0;
		int visits = 0;
		u64 heldTicks = 0;
		bool heldClock = true;
		environment.token = Core_SetExecutionBoundary(address, [&] {
			++visits;
			if (visits == 1) heldTicks = CoreTiming::GetTicks(currentMIPS);
			if (visits <= 3) {
				heldClock &= heldTicks == CoreTiming::GetTicks(currentMIPS);
				valid &= Core_NextFrame();
			} else if (visits == 5) Core_Stop();
		});
		EXPECT_TRUE(environment.token != 0);
		for (int i = 0; i < 3; ++i) {
			coreState = CORE_RUNNING_CPU; Core_RunLoopUntil(1000);
			EXPECT_TRUE(coreState == CORE_NEXTFRAME && currentMIPS->pc == address && currentMIPS->r[8] == 0);
			EXPECT_EQ_INT(visits, i + 1);
			EXPECT_TRUE(heldTicks == CoreTiming::GetTicks(currentMIPS) && !Core_IsExecutionBoundary());
		}
		coreState = CORE_RUNNING_CPU; Core_RunLoopUntil(1000);
		EXPECT_TRUE(heldClock && valid && visits == 5 && currentMIPS->r[8] == 1);
		EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token));
		currentMIPS->r[8] = previousLoopCount;
		currentMIPS->pc = address;
		// Pending cuts are canceled by teardown, without invoking their owner.
		environment.token = Core_SetExecutionBoundary(address, [&] { ++calls; });
		coreState = CORE_RUNNING_CPU;
		EXPECT_TRUE(Core_QueueExecutionBoundary(address));
		Core_NotifyLifecycle(CoreLifecycle::STOPPING);
		Core_Stop();
		Core_RunLoopUntil(1000);
		EXPECT_EQ_INT(calls, 3);
		EXPECT_FALSE(g_breakpoints.HasBreakPoints());
		EXPECT_FALSE(Core_ClearExecutionBoundary(environment.token));
		// A callback can release itself; exceptions and recursive CPU runs stop
		// the owner without executing the interrupted instruction.
		environment.token = Core_SetExecutionBoundary(address, [&] {
			valid &= Core_ClearExecutionBoundary(environment.token);
			Core_Stop();
		});
		coreState = CORE_RUNNING_CPU;
		EXPECT_TRUE(Core_QueueExecutionBoundary(address));
		coreState = CORE_RUNNING_CPU;
		Core_RunLoopUntil(1000);
		EXPECT_TRUE(valid);
		EXPECT_FALSE(g_breakpoints.HasBreakPoints());
		for (bool throwing : {false, true}) {
			environment.token = Core_SetExecutionBoundary(address, [&] {
				if (throwing) throw std::runtime_error("boundary test");
				Core_RunLoopUntil(1000);
			});
			coreState = CORE_RUNNING_CPU;
			EXPECT_TRUE(Core_QueueExecutionBoundary(address));
			coreState = CORE_RUNNING_CPU;
			Core_RunLoopUntil(1000);
			EXPECT_EQ_INT(coreState, CORE_POWERDOWN);
			EXPECT_FALSE(Core_IsExecutionBoundary());
			EXPECT_EQ_INT(currentMIPS->r[8], 2);
			Core_ClearExecutionBoundary(environment.token);
		}
		CoreTiming::Shutdown();
		environment.timing = false;
		mipsr4k.Shutdown();
	}
	return true;
}

// Bounded clearing must leave every formerly executable byte poisoned, including
// an arena's untouched tail, and reset its proof on free/reallocation.
bool TestRollbackCodeArena() {
#if PPSSPP_ARCH(X86) || PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(ARM64)
#if PPSSPP_ARCH(ARM64)
	Arm64Gen::ARM64CodeBlock code;
	constexpr u32 poison = 0xD4200000;
#else
	Gen::XCodeBlock code;
	constexpr u32 poison = 0xCCCCCCCC;
#endif
	constexpr size_t size = 8192;
	code.AllocCodeSpace(size);
	const u8 *base = code.GetCodePtr();
	code.ClearCodeSpace(256);
	u32 tail; memcpy(&tail, base + size - 4, 4);
	EXPECT_EQ_HEX(tail, poison);
	auto emitBytes = [&](size_t end) {
		const size_t begin = code.GetCodePtr() - base;
		code.BeginWrite(end - begin);
		memset(code.GetWritablePtrFromCodePtr(base + begin), 0x11, end - begin);
		code.ResetCodePtr(end);
		code.EndWrite();
	};
	emitBytes(768);
	EXPECT_EQ_INT(code.ClearUsedCodeSpace(256), 768);
	for (size_t at = 256; at < size; at += 4) {
		u32 word; memcpy(&word, base + at, 4); EXPECT_EQ_HEX(word, poison);
	}
	emitBytes(2048);
	EXPECT_EQ_INT(code.ClearUsedCodeSpace(256), 2048);
	for (size_t at = 256; at < size; at += 4) {
		u32 word; memcpy(&word, base + at, 4); EXPECT_EQ_HEX(word, poison);
	}
	// Lowering the preserved prefix requires a full clear of the new range.
	EXPECT_EQ_INT(code.ClearUsedCodeSpace(0), size);
	u32 first; memcpy(&first, base, 4); EXPECT_EQ_HEX(first, poison);
	code.FreeCodeSpace(); code.AllocCodeSpace(size); base = code.GetCodePtr();
	code.ResetCodePtr(512);
	EXPECT_EQ_INT(code.ClearUsedCodeSpace(0), size);
	memcpy(&tail, base + size - 4, 4); EXPECT_EQ_HEX(tail, poison);
#endif
	return true;
}

// Internal rollback loads may reuse compiler storage, but never stale guest code.
bool TestRollbackCPUState() {
	EXPECT_FALSE(Memory::IsActive());
	Core_ProcessCPUQueue();
	struct Environment {
		MIPSState *mips = currentMIPS;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		CoreState state = coreState;
		u32 memorySize = Memory::g_MemorySize;
		u64 token = 0;
		bool memory = false, timing = false;
		~Environment() {
			Core_ClearExecutionBoundary(token);
			if (timing) CoreTiming::Shutdown();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips;
			PSP_CoreParameter().cpuCore = cpu;
			coreState = state;
			Memory::g_MemorySize = memorySize;
		}
	} environment;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	struct CPUState {
		bool reuse = false, retain = false;
		void DoState(PointerWrap &p) {
			mipsr4k.DoState(p, reuse, retain);
			if (p.mode == p.MODE_READ && MIPSComp::jit) MIPSComp::jit->FinishStateLoad();
		}
	} state;
	constexpr u32 address = 0x08804000;
	for (CPUCore cpu : {CPUCore::INTERPRETER, CPUCore::JIT, CPUCore::IR_INTERPRETER, CPUCore::JIT_IR}) {
		PSP_CoreParameter().cpuCore = cpu;
		mipsr4k.Reset();
		CoreTiming::Init(currentMIPS); environment.timing = true;
		for (bool reuse : {false, true}) {
			state.reuse = reuse;
			Memory::WriteUnchecked_U32(0x25080001, address);  // addiu t0,t0,1
			Memory::WriteUnchecked_U32(0x08000000 | (address >> 2), address + 4);
			Memory::WriteUnchecked_U32(0, address + 8);
			constexpr u32 fpAddress = address + 0x40, roundingAddress = address + 0x80;
			Memory::WriteUnchecked_U32(0x460008A4, fpAddress);  // cvt.w.s f2,f1
			Memory::WriteUnchecked_U32(0x44091000, fpAddress + 4);  // mfc1 t1,f2
			Memory::WriteUnchecked_U32(0x08000000 | (fpAddress >> 2), fpAddress + 8);
			Memory::WriteUnchecked_U32(0, fpAddress + 12);
			Memory::WriteUnchecked_U32(0x44C8F800, roundingAddress);  // ctc1 t0,FCR31
			Memory::WriteUnchecked_U32(0x08000000 | (roundingAddress >> 2), roundingAddress + 4);
			Memory::WriteUnchecked_U32(0, roundingAddress + 8);
			if (MIPSComp::jit) {
				MIPSComp::jit->ClearCache();
				// Capture a CPU whose compiler has already seen non-default rounding.
				MIPSComp::jit->Compile(roundingAddress);
				MIPSComp::jit->Compile(address);
				EXPECT_TRUE(MIPSComp::jit->GetBlockCacheDebugInterface()->GetNumBlocks() > 0);
			}
			for (int i = 0; i < 32; ++i) { currentMIPS->r[i] = i * 123; currentMIPS->fi[i] = i * 456; }
			currentMIPS->r[0] = 0;
			for (int i = 0; i < 128; ++i) currentMIPS->vi[i] = i * 789;
			currentMIPS->vfpuCtrl[VFPU_CTRL_SPREFIX] = 0x12345;
			currentMIPS->pc = address; currentMIPS->nextPC = address + 4;
			currentMIPS->hi = 17; currentMIPS->lo = 23; currentMIPS->fcr31 = 3;
			currentMIPS->llBit = 1; currentMIPS->downcount = 1000;
			std::vector<u8> bytes, restored;
			EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &bytes), CChunkFileReader::ERROR_NONE);
			const auto *compiler = MIPSComp::jit;
			currentMIPS->r[8] = 0; currentMIPS->fcr31 = 0; currentMIPS->vi[5] = 0;
			currentMIPS->vcmpResult[0] = 123;
			currentMIPS->ClearJitCacheDeferred();
			// Loading must not reuse the already compiled +1 instruction.
			Memory::WriteUnchecked_U32(0x25080003, address);  // addiu t0,t0,3
			std::string error;
			EXPECT_EQ_INT(CChunkFileReader::LoadPtr(bytes.data(), bytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
			EXPECT_EQ_INT(currentMIPS->vcmpResult[0], 0);
			EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &restored), CChunkFileReader::ERROR_NONE);
			EXPECT_TRUE(bytes == restored);
			if (MIPSComp::jit) {
				EXPECT_EQ_INT(MIPSComp::jit->GetBlockCacheDebugInterface()->GetNumBlocks(), 0);
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(ARM64)
				if (reuse && cpu == CPUCore::JIT) EXPECT_TRUE(compiler == MIPSComp::jit);
#endif
			}
			environment.token = Core_SetExecutionBoundary(address + 4, [] { Core_Stop(); });
			EXPECT_TRUE(environment.token);
			coreState = CORE_RUNNING_CPU;
			Core_RunLoopUntil(CoreTiming::GetTicks(currentMIPS) + 1000);
			EXPECT_EQ_INT(currentMIPS->r[8], 8 * 123 + 3);
			EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token)); environment.token = 0;
			// Recompiled code must honor every restored/current FCR31 rounding mode,
			// including both signs, after both ordinary and internal state loads.
			const int positive[] = {2, 1, 2, 1}, negative[] = {-2, -1, -1, -2};
			for (int mode = 0; mode < 4; ++mode) {
				for (bool sign : {false, true}) {
					currentMIPS->fcr31 = mode;
					if (MIPSComp::jit) MIPSComp::jit->UpdateFCR31();
					currentMIPS->f[1] = sign ? -1.75f : 1.75f;
					currentMIPS->r[9] = 0xDEADBEEF;
					currentMIPS->pc = fpAddress; currentMIPS->nextPC = fpAddress + 4;
					currentMIPS->downcount = 1000;
					environment.token = Core_SetExecutionBoundary(fpAddress + 8, [] { Core_Stop(); });
					EXPECT_TRUE(environment.token);
					coreState = CORE_RUNNING_CPU;
					Core_RunLoopUntil(CoreTiming::GetTicks(currentMIPS) + 1000);
					EXPECT_EQ_INT((int)currentMIPS->r[9], sign ? negative[mode] : positive[mode]);
					EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token)); environment.token = 0;
				}
			}
			// Compare load cost without asserting a machine-dependent speed threshold.
			double start = time_now_d();
			for (int i = 0; i < 8; ++i)
				EXPECT_EQ_INT(CChunkFileReader::LoadPtr(bytes.data(), bytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
			printf("CPU state load core=%d reuse=%d mean=%.3f ms\n", (int)cpu, (int)reuse, (time_now_d() - start) * 1000.0 / 8);
		}
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(ARM64)
		if (cpu == CPUCore::JIT) {
			struct RollbackSetting {
				bool old = g_Config.bEnableTekken6Rollback;
				~RollbackSetting() { g_Config.bEnableTekken6Rollback = old; }
			} rollbackSetting;
			g_Config.bEnableTekken6Rollback = true;
			mipsr4k.Reset();
			Memory::WriteUnchecked_U32(0x25080001, address); // addiu t0,t0,1
			Memory::WriteUnchecked_U32(0, address + 4);
			Memory::WriteUnchecked_U32(0x08000000 | (address >> 2), address + 8);
			Memory::WriteUnchecked_U32(0, address + 12);
			environment.token = Core_SetExecutionBoundary(address + 8, [] { Core_Stop(); });
			currentMIPS->ProcessPendingInvalidates();
			MIPSComp::jit->Compile(address);
			const int id = MIPSComp::jit->GetBlockCache()->GetBlockNumberFromStartAddress(address);
			EXPECT_TRUE(id >= 0);
			state.reuse = true; state.retain = true;
			currentMIPS->r[8] = 100; currentMIPS->pc = address; currentMIPS->downcount = 1000;
			std::vector<u8> bytes; std::string error;
			EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &bytes), CChunkFileReader::ERROR_NONE);
			MIPSComp::jit->SaveAndClearEmuHackOps();
			EXPECT_EQ_INT(CChunkFileReader::LoadPtr(bytes.data(), bytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
			EXPECT_TRUE(MIPSComp::jit->GetBlockCache()->IsValidBlock(id));
			coreState = CORE_RUNNING_CPU;
			Core_RunLoopUntil(CoreTiming::GetTicks(currentMIPS) + 1000);
			EXPECT_EQ_INT(currentMIPS->r[8], 101);
			// A changed middle instruction must retire the old entry, even though
			// its original first word still matches the restored image.
			MIPSComp::jit->SaveAndClearEmuHackOps();
			Memory::WriteUnchecked_U32(0x25080002, address + 4);
			EXPECT_EQ_INT(CChunkFileReader::LoadPtr(bytes.data(), bytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
			EXPECT_FALSE(MIPSComp::jit->GetBlockCache()->IsValidBlock(id));
			coreState = CORE_RUNNING_CPU;
			Core_RunLoopUntil(CoreTiming::GetTicks(currentMIPS) + 1000);
			EXPECT_EQ_INT(currentMIPS->r[8], 103);
			// A retained ordinary call must reach the updated callee and set RA.
			constexpr u32 callAddress = address + 0x100;
			Memory::WriteUnchecked_U32(0x0C000000 | (address >> 2), callAddress);
			Memory::WriteUnchecked_U32(0, callAddress + 4);
			MIPSComp::jit->Compile(callAddress);
			const int callID = MIPSComp::jit->GetBlockCache()->GetBlockNumberFromStartAddress(callAddress);
			EXPECT_TRUE(callID >= 0);
			MIPSComp::jit->SaveAndClearEmuHackOps();
			EXPECT_EQ_INT(CChunkFileReader::LoadPtr(bytes.data(), bytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
			EXPECT_TRUE(MIPSComp::jit->GetBlockCache()->IsValidBlock(callID));
			currentMIPS->pc = callAddress; currentMIPS->nextPC = callAddress + 4; currentMIPS->downcount = 1000;
			coreState = CORE_RUNNING_CPU;
			Core_RunLoopUntil(CoreTiming::GetTicks(currentMIPS) + 1000);
			EXPECT_EQ_INT(currentMIPS->r[8], 103);
			EXPECT_EQ_INT(currentMIPS->r[MIPS_REG_RA], callAddress + 8);
			EXPECT_TRUE(Core_ClearExecutionBoundary(environment.token)); environment.token = 0;
			currentMIPS->ProcessPendingInvalidates();
			// Keep the execution-boundary registry fixed across warm FPU loads.
			constexpr u32 warmFP = address + 0x40, warmRounding = address + 0x80;
			Memory::WriteUnchecked_U32(0x460008A4, warmFP); // cvt.w.s f2,f1
			Memory::WriteUnchecked_U32(0x44091000, warmFP + 4);
			Memory::WriteUnchecked_U32(0x08000000 | (warmFP >> 2), warmFP + 8);
			Memory::WriteUnchecked_U32(0, warmFP + 12);
			Memory::WriteUnchecked_U32(0x44C8F800, warmRounding); // ctc1 t0,FCR31
			Memory::WriteUnchecked_U32(0x08000000 | (warmRounding >> 2), warmRounding + 4);
			Memory::WriteUnchecked_U32(0, warmRounding + 8);
			struct ExtraBoundary {
				u64 token = 0;
				~ExtraBoundary() { if (token) Core_ClearExecutionBoundary(token); }
			} fpBoundary;
			fpBoundary.token = Core_SetExecutionBoundary(warmFP + 8, [] { Core_Stop(); });
			EXPECT_TRUE(fpBoundary.token);
			currentMIPS->ProcessPendingInvalidates();
			MIPSComp::jit->Compile(warmRounding);
			MIPSComp::jit->Compile(warmFP);
			const int fpID = MIPSComp::jit->GetBlockCache()->GetBlockNumberFromStartAddress(warmFP);
			EXPECT_TRUE(fpID >= 0);
			const int positive[] = {2, 1, 2, 1}, negative[] = {-2, -1, -1, -2};
			for (int mode = 0; mode < 4; ++mode) for (bool sign : {false, true}) {
				currentMIPS->fcr31 = mode; MIPSComp::jit->UpdateFCR31();
				currentMIPS->f[1] = sign ? -1.75f : 1.75f;
				currentMIPS->r[9] = 0xDEADBEEF; currentMIPS->pc = warmFP; currentMIPS->nextPC = warmFP + 4;
				currentMIPS->downcount = 1000;
				std::vector<u8> roundingBytes;
				EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &roundingBytes), CChunkFileReader::ERROR_NONE);
				MIPSComp::jit->SaveAndClearEmuHackOps();
				EXPECT_EQ_INT(CChunkFileReader::LoadPtr(roundingBytes.data(), roundingBytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
				EXPECT_TRUE(MIPSComp::jit->GetBlockCache()->IsValidBlock(fpID));
				coreState = CORE_RUNNING_CPU;
				Core_RunLoopUntil(CoreTiming::GetTicks(currentMIPS) + 1000);
				EXPECT_EQ_INT((int)currentMIPS->r[9], sign ? negative[mode] : positive[mode]);
			}
			EXPECT_TRUE(Core_ClearExecutionBoundary(fpBoundary.token)); fpBoundary.token = 0;
			currentMIPS->ProcessPendingInvalidates(); MIPSComp::jit->Compile(address);
			// A serialized default-prefix policy cannot retain code when the
			// actual loaded CPU prefix is non-default.
			currentMIPS->vfpuCtrl[VFPU_CTRL_SPREFIX] = 0x12345;
			std::vector<u8> prefixBytes;
			EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &prefixBytes), CChunkFileReader::ERROR_NONE);
			MIPSComp::jit->SaveAndClearEmuHackOps();
			EXPECT_EQ_INT(CChunkFileReader::LoadPtr(prefixBytes.data(), prefixBytes.size(), state, &error), CChunkFileReader::ERROR_NONE);
			EXPECT_EQ_INT(MIPSComp::jit->GetBlockCache()->GetNumBlocks(), 0);
			EXPECT_EQ_INT(currentMIPS->vfpuCtrl[VFPU_CTRL_SPREFIX], 0x12345);
			currentMIPS->vfpuCtrl[VFPU_CTRL_SPREFIX] = 0xE4;
			MIPSComp::jit->Compile(address);
			const int policyID = MIPSComp::jit->GetBlockCache()->GetBlockNumberFromStartAddress(address);
			EXPECT_TRUE(policyID >= 0);
			EXPECT_EQ_INT(MIPSComp::jit->GetBlockCache()->RestoreRollbackSources(0xFFFFFFFF), 0);
			EXPECT_FALSE(MIPSComp::jit->GetBlockCache()->IsValidBlock(policyID));
			// Tagged words require semantic resolution even when raw bits match.
			MIPSComp::jit->Compile(address);
			auto *cache = MIPSComp::jit->GetBlockCache();
			const int taggedID = cache->GetBlockNumberFromStartAddress(address);
			EXPECT_TRUE(taggedID >= 0);
			const u32 original = Memory::Read_Instruction(address).encoding;
			const u32 tagged = Memory::ReadUnchecked_U32(address);
			EXPECT_TRUE(tagged != original);
			cache->SetRollbackSource(taggedID, {{address, original, false}}, 123);
			EXPECT_EQ_INT(cache->RestoreRollbackSources(123), 1);
			EXPECT_TRUE(cache->IsValidBlock(taggedID));
			cache->SetRollbackSource(taggedID, {{address, tagged, true}}, 123);
			EXPECT_EQ_INT(cache->RestoreRollbackSources(123), 0);
			EXPECT_FALSE(cache->IsValidBlock(taggedID));
			// The raw proof checks every word, even when compiler reads arrived out
			// of order. Changed middle/end words must take the semantic fallback.
			std::array<u32, 8> proofCode{0x25080001, 0x25080002, 0x25080003, 0x25080004,
				0x25080005, 0x25080006, 0x08000000 | (address >> 2), 0};
			for (int changed = -1; changed < int(proofCode.size()); ++changed) {
				for (size_t word = 0; word < proofCode.size(); ++word) Memory::WriteUnchecked_U32(proofCode[word], address + (u32)word * 4);
				MIPSComp::jit->Compile(address);
				const int proofID = cache->GetBlockNumberFromStartAddress(address);
				EXPECT_TRUE(proofID >= 0);
				std::vector<Memory::InstructionRead> reads;
				for (size_t word = proofCode.size(); word > 0; --word) reads.push_back({address + (u32)(word - 1) * 4, proofCode[word - 1], bool(word & 1)});
				cache->SetRollbackSource(proofID, std::move(reads), 124);
				cache->SaveAndClearEmuHackOps();
				if (changed >= 0) Memory::WriteUnchecked_U32(proofCode[changed] ^ 1, address + changed * 4);
				EXPECT_EQ_INT(cache->RestoreRollbackSources(124), changed < 0 ? 1 : 0);
				EXPECT_EQ_INT(cache->LastRollbackRawSourceProofs().second, 1);
				EXPECT_EQ_INT(cache->LastRollbackRawSourceProofs().first, changed < 0 ? 1 : 0);
				EXPECT_TRUE(cache->IsValidBlock(proofID) == (changed < 0));
				if (changed < 0) cache->DestroyBlock(proofID, DestroyType::INVALIDATE);
			}
			// Repeated, gapped, unaligned and tagged expectations never use a raw
			// equality proof. Keep their original per-read resolution rules.
			for (int mode = 0; mode < 5; ++mode) {
				for (size_t word = 0; word < proofCode.size(); ++word) Memory::WriteUnchecked_U32(proofCode[word], address + (u32)word * 4);
				MIPSComp::jit->Compile(address);
				const int proofID = cache->GetBlockNumberFromStartAddress(address);
				EXPECT_TRUE(proofID >= 0);
				const u32 proofTag = Memory::ReadUnchecked_U32(address);
				cache->SaveAndClearEmuHackOps();
				std::vector<Memory::InstructionRead> reads;
				for (u32 word = 0; word < 4; ++word) reads.push_back({address + word * 4, proofCode[word], false});
				if (mode == 0 || mode == 1) reads.back() = {address, proofCode[0] ^ (mode == 1 ? 1U : 0U), false};
				if (mode == 2) reads.back() = {address + 16, proofCode[4], false};
				if (mode == 3) reads.back().address = address + 1;
				if (mode == 4) { reads.front().value = proofTag; Memory::WriteUnchecked_U32(proofTag, address); }
				cache->SetRollbackSource(proofID, std::move(reads), 125);
				const bool valid = mode == 0 || mode == 2;
				EXPECT_EQ_INT(cache->RestoreRollbackSources(125), valid ? 1 : 0);
				EXPECT_EQ_INT(cache->LastRollbackRawSourceProofs().second, 0);
				EXPECT_TRUE(cache->IsValidBlock(proofID) == valid);
				if (valid) cache->DestroyBlock(proofID, DestroyType::INVALIDATE);
			}
			state.retain = false;
		}
#endif
		CoreTiming::Shutdown(); environment.timing = false;
		mipsr4k.Shutdown();
	}
	return true;
}

// v1.0.7 (2026-12-19): a partial checkpoint strips JIT tags only in the RAM it
// copied. Over the copied ranges the result must equal the full pass; outside
// them the buffer must be left alone.
bool TestRollbackStripRanges() {
	EXPECT_FALSE(Memory::IsActive());
	Core_ProcessCPUQueue();
	struct Environment {
		MIPSState *mips = currentMIPS;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		CoreState state = coreState;
		u32 memorySize = Memory::g_MemorySize;
		bool memory = false, timing = false;
		~Environment() {
			if (timing) CoreTiming::Shutdown();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips;
			PSP_CoreParameter().cpuCore = cpu;
			coreState = state;
			Memory::g_MemorySize = memorySize;
		}
	} environment;
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(ARM64)
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	PSP_CoreParameter().cpuCore = CPUCore::JIT;
	mipsr4k.Reset();
	CoreTiming::Init(currentMIPS); environment.timing = true;
	JitBlockCache *cache = MIPSComp::jit ? MIPSComp::jit->GetBlockCache() : nullptr;
	EXPECT_TRUE(cache != nullptr);
	// 4096 blocks, 256 bytes apart: 16 tracking blocks of 64 KiB, 256 JIT blocks each.
	constexpr u32 RAM_BASE = 0x08000000, base = 0x08900000, stride = 256, count = 4096;
	for (u32 i = 0; i < count; ++i) {
		const u32 address = base + i * stride;
		Memory::WriteUnchecked_U32(0x25080001 + (i & 0xFF), address);  // addiu t0,t0,n
		Memory::WriteUnchecked_U32(0x08000000 | ((address >> 2) & 0x03FFFFFF), address + 4);  // j self
		Memory::WriteUnchecked_U32(0, address + 8);
	}
	currentMIPS->ProcessPendingInvalidates();
	for (u32 i = 0; i < count; ++i) MIPSComp::jit->Compile(base + i * stride);
	u32 tagged = 0;
	for (u32 i = 0; i < count; ++i) tagged += MIPS_IS_EMUHACK(Memory::ReadUnchecked_U32(base + i * stride)) ? 1 : 0;
	EXPECT_EQ_INT((int)tagged, (int)count);
	const size_t bytes = Memory::g_MemorySize;
	const u8 *ram = Memory::GetPointerUnchecked(RAM_BASE);
	const std::vector<u8> live(ram, ram + bytes);
	std::vector<u8> full = live, ranged = live, partial = live;
	double started = time_now_d();
	cache->StripEmuHackOpsInBuffer(full.data(), bytes);
	const double fullUs = (time_now_d() - started) * 1000000.0;
	for (u32 i = 0; i < count; ++i) {
		u32 word; memcpy(&word, &full[base + i * stride - RAM_BASE], 4);
		if (word != 0x25080001 + (i & 0xFF)) { EXPECT_TRUE(false); break; }
	}
	// All of RAM as one range: the same bytes as the full pass.
	cache->StripEmuHackOpsInBuffer(ranged.data(), bytes, {{0, bytes}});
	EXPECT_TRUE(ranged == full);
	// Two copied 64 KiB blocks: stripped there exactly as the full pass does, nowhere else.
	constexpr size_t TRACK = 64 * 1024;
	const size_t first = (base - RAM_BASE) + 3 * TRACK;
	const std::vector<std::pair<size_t, size_t>> copied = {{first, first + TRACK}, {first + 5 * TRACK, first + 6 * TRACK}};
	started = time_now_d();
	cache->StripEmuHackOpsInBuffer(partial.data(), bytes, copied);
	const double rangeUs = (time_now_d() - started) * 1000000.0;
	u32 stripped = 0;
	bool rangesOk = true;
	for (u32 i = 0; i < count; ++i) {
		const size_t offset = base + i * stride - RAM_BASE;
		bool inside = false;
		for (const auto &range : copied) inside = inside || (offset >= range.first && offset < range.second);
		u32 got, want;
		memcpy(&got, &partial[offset], 4);
		memcpy(&want, inside ? &full[offset] : &live[offset], 4);
		rangesOk = rangesOk && got == want;
		stripped += inside ? 1 : 0;
	}
	EXPECT_TRUE(rangesOk && stripped == 2 * TRACK / stride);
	// Everything but the block words is untouched.
	for (u32 i = 0; i < count; ++i) memcpy(&partial[base + i * stride - RAM_BASE], &live[base + i * stride - RAM_BASE], 4);
	EXPECT_TRUE(partial == live);
	// The usual partial checkpoint: 65 data blocks written, no code among them.
	std::vector<std::pair<size_t, size_t>> dataRuns;
	for (size_t t = 300; t < 365; t += 2) dataRuns.emplace_back(t * TRACK, (t + 1) * TRACK);
	std::vector<u8> dataOnly = live;
	started = time_now_d();
	cache->StripEmuHackOpsInBuffer(dataOnly.data(), bytes, dataRuns);
	const double dataUs = (time_now_d() - started) * 1000000.0;
	EXPECT_TRUE(dataOnly == live);
	printf("JIT strip: %u blocks, full pass %.1f us, 2 copied code blocks %.1f us, %d data-only runs %.1f us\n",
		count, fullUs, rangeUs, (int)dataRuns.size(), dataUs);
	CoreTiming::Shutdown(); environment.timing = false;
#endif
	return true;
}

// v1.0.7 (2026-12-19) measurement on this machine: the RAM part of a partial
// checkpoint and of a restore compare, with code blocks always counted as
// changed (before) and tracked like other RAM (after). Layout from the
// 2026-12-19 PC deep-side report: 55 code blocks of 64 KiB holding JIT tags,
// 65 data blocks written since the checkpoint. One thread (the game splits the
// restore over up to 4); real RollbackHeadDelta::RestoreBlocks, kept-code on.
bool TestRollbackMarkerPageBench() {
	constexpr size_t RAM = 32 * 1024 * 1024, TRACK = 64 * 1024, TRACKS = RAM / TRACK, PAGES = RAM / 4096;
	constexpr size_t CODE_FIRST = 0x804000 / TRACK, CODE_BLOCKS = 55, DATA_FIRST = 300, DATA_BLOCKS = 65;
	std::vector<uint8_t> root(RAM), live, guest(RAM), buffer(RAM, 0);
	uint32_t seed = 12345;
	for (size_t i = 0; i < RAM; i += 4) {
		seed = seed * 1664525u + 1013904223u;
		const uint32_t w = 0x24000000 | (seed >> 8);  // never an emuhack word
		memcpy(&root[i], &w, 4);
	}
	live = root;
	for (size_t t = CODE_FIRST; t < CODE_FIRST + CODE_BLOCKS; ++t)
		for (size_t at = t * TRACK; at < (t + 1) * TRACK; at += 256) {
			const uint32_t tag = 0x68000000 | (uint32_t)(at / 256 & 0xFFFFFF);
			memcpy(&live[at], &tag, 4);
		}
	for (size_t t = DATA_FIRST; t < DATA_FIRST + DATA_BLOCKS; ++t)
		for (size_t at = t * TRACK; at < (t + 1) * TRACK; at += 4096) live[at + 100] ^= 0x5A;
	std::vector<uint8_t> before(PAGES, 0), after(PAGES, 0);
	for (size_t t = 0; t < TRACKS; ++t) {
		const bool code = t >= CODE_FIRST && t < CODE_FIRST + CODE_BLOCKS, data = t >= DATA_FIRST && t < DATA_FIRST + DATA_BLOCKS;
		for (size_t p = t * (TRACK / 4096); p < (t + 1) * (TRACK / 4096); ++p) {
			before[p] = (code || data) ? 1 : 0;
			after[p] = data ? 1 : 0;
		}
	}
	auto median = [](std::vector<double> v) { std::sort(v.begin(), v.end()); return v[v.size() / 2]; };
	auto captureUs = [&](const std::vector<uint8_t> &mask) {
		std::vector<double> samples;
		for (int run = 0; run < 15; ++run) {
			const double started = time_now_d();
			for (size_t t = 0; t < TRACKS; ++t)
				if (mask[t * (TRACK / 4096)]) memcpy(buffer.data() + t * TRACK, live.data() + t * TRACK, TRACK);
			samples.push_back((time_now_d() - started) * 1000000.0);
		}
		return median(samples);
	};
	const size_t blocks = RollbackHeadDelta::BlockCount(RAM);
	std::vector<uint8_t> savedBefore(blocks), savedAfter(blocks), guestBefore;
	auto restoreUs = [&](const std::vector<uint8_t> &mask, std::vector<uint8_t> &saved, size_t *rewritten, size_t *emuhacks) {
		std::vector<double> samples;
		for (int run = 0; run < 15; ++run) {
			memcpy(guest.data(), live.data(), RAM);
			size_t found = 0;
			const double started = time_now_d();
			*rewritten = RollbackHeadDelta::RestoreBlocks(guest.data(), root.data(), nullptr, saved.data(), RAM, 0, blocks, mask.data(), true, &found);
			samples.push_back((time_now_d() - started) * 1000000.0);
			*emuhacks = found;
		}
		return median(samples);
	};
	const double captureBefore = captureUs(before), captureAfter = captureUs(after);
	size_t rewrittenBefore = 0, rewrittenAfter = 0, emuhacksBefore = 0, emuhacksAfter = 0;
	const double restoreBefore = restoreUs(before, savedBefore, &rewrittenBefore, &emuhacksBefore);
	guestBefore = guest;
	const double restoreAfter = restoreUs(after, savedAfter, &rewrittenAfter, &emuhacksAfter);
	// Same RAM either way: data restored, code left as it is (with its tags).
	EXPECT_TRUE(guest == guestBefore);
	EXPECT_TRUE(rewrittenBefore == rewrittenAfter && rewrittenAfter == DATA_BLOCKS * (TRACK / RollbackHeadDelta::BLOCK_BYTES));
	EXPECT_TRUE(emuhacksBefore == CODE_BLOCKS * (TRACK / 256) && emuhacksAfter == 0);
	size_t keptBefore = 0, keptAfter = 0;
	for (size_t b = 0; b < blocks; ++b) {
		keptBefore += savedBefore[b] == RollbackHeadDelta::KEPT_EMUHACK_ONLY ? 1 : 0;
		keptAfter += savedAfter[b] == RollbackHeadDelta::KEPT_EMUHACK_ONLY ? 1 : 0;
	}
	EXPECT_TRUE(keptBefore == CODE_BLOCKS * (TRACK / RollbackHeadDelta::BLOCK_BYTES) && keptAfter == 0);
	printf("Marker pages (%d code + %d data blocks of 64 KiB): capture copy %.0f -> %.0f us, restore compare %.0f -> %.0f us (%d kept tags -> %d to verify)\n",
		(int)CODE_BLOCKS, (int)DATA_BLOCKS, captureBefore, captureAfter, restoreBefore, restoreAfter, (int)emuhacksBefore, (int)emuhacksAfter);
	return true;
}

// Repeated state loads may reuse a function hash only for identical code bytes.
bool TestFunctionHashSourceCache() {
	EXPECT_FALSE(Memory::IsActive());
	struct Environment {
		MIPSState *mips = currentMIPS;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		u32 memorySize = Memory::g_MemorySize;
		bool memory = false;
		~Environment() {
			MIPSAnalyst::Reset();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips; PSP_CoreParameter().cpuCore = cpu; Memory::g_MemorySize = memorySize;
		}
	} environment;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	PSP_CoreParameter().cpuCore = CPUCore::JIT;
	mipsr4k.Reset(); MIPSAnalyst::Reset();
	{
		// Exercise Memory::DoState's direct bulk copy as well as DoVoid. Its
		// callback must see only initialized, bounded destination storage.
		struct RamState {
			void DoState(PointerWrap &p) { Memory::DoState(p, false); }
		} state;
		std::vector<u8> classic, reserved;
		EXPECT_EQ_INT(CChunkFileReader::MeasureAndSavePtr(state, &classic), CChunkFileReader::ERROR_NONE);
		reserved.reserve(classic.size() + 64);
		EXPECT_EQ_INT(CChunkFileReader::SaveToReservedPtr(state, &reserved, classic.size() + 64), CChunkFileReader::ERROR_NONE);
		EXPECT_TRUE(classic == reserved);
		for (size_t limit : {size_t(0), size_t(16), size_t(512), classic.size() / 2, classic.size() - 1}) {
			std::vector<u8> guarded(classic.size() + 32, 0xA7);
			u8 *ptr = guarded.data();
			PointerWrap p(&ptr, PointerWrap::MODE_WRITE);
			p.SetWriteBuffer(&guarded, limit);
			state.DoState(p);
			EXPECT_TRUE(p.Failed()); EXPECT_TRUE(p.Offset() <= limit);
			for (size_t i = limit; i < guarded.size(); ++i) EXPECT_EQ_INT(guarded[i], 0xA7);
		}
	}
	constexpr u32 address = 0x08804000;
	Memory::WriteUnchecked_U32(0x24080001, address);  // addiu t0,zero,1
	Memory::WriteUnchecked_U32(0x25090002, address + 4);
	Memory::WriteUnchecked_U32(0x03E00008, address + 8);  // jr ra
	Memory::WriteUnchecked_U32(0, address + 12);
	MIPSAnalyst::RegisterFunction(address, 16, "hash_source_test");
	MIPSAnalyst::AnalyzedFunction function;
	EXPECT_TRUE(MIPSAnalyst::GetAnalyzedFunctionAt(address, &function) && function.hasHash);
	const u64 original = function.hash;
	auto readHash = [&] {
		MIPSAnalyst::RehashFunctions();
		return MIPSAnalyst::GetAnalyzedFunctionAt(address, &function) && function.hasHash;
	};
	EXPECT_TRUE(readHash() && function.hash == original);
	auto hashStats = MIPSAnalyst::GetFunctionHashCacheStats();
	const size_t initialRebuilds = hashStats.mapRebuilds;
	EXPECT_TRUE(readHash() && function.hash == original);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().mapRebuilds, initialRebuilds);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().sourceHits, 1);
	EXPECT_TRUE(MIPSAnalyst::GetFunctionHashCacheStats().bulkHits > 0);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkBytes, 16);
	// Relocation/immediate differences retain the format's normalized hash.
	Memory::WriteUnchecked_U32(0x24081234, address);
	EXPECT_TRUE(readHash() && function.hash == original);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().mapRebuilds, initialRebuilds);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().decodedFunctions, 1);
	// A changed interior opcode must never inherit the prior cached hash.
	Memory::WriteUnchecked_U32(0x35090002, address + 4);  // ori t1,t0,2
	EXPECT_TRUE(readHash() && function.hash != original);
	const u64 changed = function.hash;
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().mapRebuilds, initialRebuilds + 1);
	EXPECT_TRUE(readHash() && function.hash == changed);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().mapRebuilds, initialRebuilds + 1);
	// Real JIT emuhacks must take the canonical instruction-reading fallback.
	if (MIPSComp::jit) {
		MIPSComp::jit->Compile(address);
		EXPECT_TRUE(readHash() && function.hash == changed);
		MIPSComp::jit->ClearCache();
	}
	Memory::WriteUnchecked_U32(0x25090002, address + 4);
	EXPECT_TRUE(readHash() && function.hash == original);
	// Priming during live play (JIT emuhacks in RAM) caches the sources that a
	// later restore sees in clean RAM, so that restore decodes nothing.
	if (MIPSComp::jit) {
		const u32 primed = address + 0x100;
		Memory::WriteUnchecked_U32(0x24080005, primed);
		Memory::WriteUnchecked_U32(0x25090006, primed + 4);
		Memory::WriteUnchecked_U32(0x03E00008, primed + 8);
		Memory::WriteUnchecked_U32(0, primed + 12);
		MIPSAnalyst::RegisterFunction(primed, 16, "hash_source_prime");
		MIPSAnalyst::AnalyzedFunction primedFunction;
		EXPECT_TRUE(MIPSAnalyst::GetAnalyzedFunctionAt(primed, &primedFunction));
		const u64 primedHash = primedFunction.hash;
		// Test 71: sources cached at boot went stale (here an immediate changes
		// after caching), so a cache that merely has an entry per function is
		// not warm. Priming must still run once.
		MIPSAnalyst::RehashFunctions();
		Memory::WriteUnchecked_U32(0x24080007, primed);
		MIPSComp::jit->Compile(primed);
		MIPSAnalyst::PrimeFunctionHashSources();
		MIPSComp::jit->ClearCache();
		MIPSAnalyst::RehashFunctions();
		// Every source comes from the primed cache; live RAM held emuhacks, so
		// the bulk ranges are built here and serve the next restore.
		EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().decodedFunctions, 0);
		EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().sourceHits, 2);
		const auto beforeBulk = MIPSAnalyst::GetFunctionHashCacheStats();
		MIPSAnalyst::RehashFunctions();
		EXPECT_TRUE(MIPSAnalyst::GetFunctionHashCacheStats().bulkHits > beforeBulk.bulkHits);
		// A warm cache is left alone: priming again decodes nothing.
		MIPSAnalyst::PrimeFunctionHashSources();
		EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkHits, beforeBulk.bulkHits + 1);
		EXPECT_TRUE(MIPSAnalyst::GetAnalyzedFunctionAt(primed, &primedFunction) && primedFunction.hasHash && primedFunction.hash == primedHash);
		MIPSAnalyst::ForgetFunctions(primed, primed + 16);
		EXPECT_TRUE(readHash() && function.hash == original);
	}
	// A shorter function at the same start must not reuse the longer source.
	MIPSAnalyst::ForgetFunctions(address, address + 16);
	MIPSAnalyst::RegisterFunction(address, 8, "hash_source_short");
	EXPECT_TRUE(readHash() && function.hash != original && function.size == 8);
	// New function records can relocate the vector and invalidate map pointers.
	MIPSAnalyst::RegisterFunction(address + 16, 32, "hash_source_added");
	MIPSAnalyst::RehashFunctions();
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().mapEntries, 1);
	// Adjacent code ranges merge, while changed interior bytes still invalidate.
	MIPSAnalyst::RehashFunctions();
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkRanges, 2);
	Memory::WriteUnchecked_U32(0x25080003, address + 28);
	MIPSAnalyst::RehashFunctions();
	EXPECT_TRUE(MIPSAnalyst::GetFunctionHashCacheStats().decodedFunctions > 0);
	// Overlapping function ranges are safe when their canonical sources agree.
	MIPSAnalyst::RegisterFunction(address + 20, 20, "hash_source_overlap");
	MIPSAnalyst::RehashFunctions(); MIPSAnalyst::RehashFunctions();
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkBytes, 40);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkRanges, 2);
	MIPSAnalyst::RegisterFunction(address + 8, 8, "hash_source_adjacent");
	MIPSAnalyst::RehashFunctions(); MIPSAnalyst::RehashFunctions();
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkBytes, 48);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().bulkRanges, 1);
	MIPSAnalyst::ForgetFunctions(address, address + 48);
	MIPSAnalyst::RehashFunctions();
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().mapEntries, 0);
	EXPECT_EQ_INT(MIPSAnalyst::GetFunctionHashCacheStats().functions, 0);
	MIPSAnalyst::Reset();
	// Exercise a larger repeated load workload, recording speed without a
	// machine-dependent pass/fail threshold. All bytes are still compared.
	for (u32 i = 0; i < 128; ++i) {
		u32 base = address + i * 1024;
		for (u32 offset = 0; offset < 1024; offset += 4)
			Memory::WriteUnchecked_U32(0x25080001, base + offset);
		MIPSAnalyst::RegisterFunction(base, 1024, "hash_source_bench");
	}
	double started = time_now_d();
	for (int repeat = 0; repeat < 20; ++repeat) MIPSAnalyst::RehashFunctions();
	const double warmMs = (time_now_d() - started) * 1000.0 / 20;
	double coldMs = 0;
	for (u32 repeat = 0; repeat < 20; ++repeat) {
		for (u32 i = 0; i < 128; ++i) Memory::WriteUnchecked_U32(0x25080002 + repeat, address + i * 1024);
		started = time_now_d(); MIPSAnalyst::RehashFunctions(); coldMs += (time_now_d() - started) * 1000.0;
	}
	printf("Function hashing: byte-validated %.3f ms/load; changed-source decode %.3f ms/load\n", warmMs, coldMs / 20);
	return true;
}

// BlockAllocator backs sceKernelAllocPartitionMemory and friends. It's pure address bookkeeping -
// no real memory involved - which makes it cheap to check hard: after any sequence of operations
// the blocks must still tile the range exactly, and the free-space accessors must match reality.

// Rebuilds the block list through the public accessors and checks it tiles [start, start+size)
// with no gaps, overlaps or strays, then cross-checks GetTotalFreeBytes/GetLargestFreeBlockSize
// against what is actually in the list.
static bool ValidateAllocator(BlockAllocator &a, u32 rangeStart, u32 rangeSize) {
	u32 addr = rangeStart;
	u32 totalFree = 0;
	u32 largestFree = 0;
	int guard = 0;
	while (addr < rangeStart + rangeSize) {
		const u32 blockStart = a.GetBlockStartFromAddress(addr);
		const u32 blockSize = a.GetBlockSizeFromAddress(addr);
		if (blockStart != addr)
			return false;  // a gap, or the block misreports where it starts
		if (blockSize == 0 || blockSize == (u32)-1)
			return false;
		if ((u64)blockStart + blockSize > (u64)rangeStart + rangeSize)
			return false;  // runs off the end of the range
		if (a.IsBlockFree(addr)) {
			totalFree += blockSize;
			if (blockSize > largestFree)
				largestFree = blockSize;
		}
		addr += blockSize;
		if (++guard > 200000)
			return false;  // cycle in the list
	}
	if (addr != rangeStart + rangeSize)
		return false;  // last block overshot the end
	if (a.GetTotalFreeBytes() != totalFree)
		return false;
	if (a.GetLargestFreeBlockSize() != largestFree)
		return false;
	return true;
}

// Writes one allocator's state and reads it back into another, the way a savestate does.
// Returns false if either direction reported an error.
static bool SaveLoadAllocator(BlockAllocator &from, BlockAllocator &to) {
	std::vector<u8> buffer(64 * 1024);
	u8 *writePtr = buffer.data();
	PointerWrap pw(&writePtr, PointerWrap::MODE_WRITE);
	from.DoState(pw);
	if (pw.Failed())
		return false;
	const size_t written = (size_t)(writePtr - buffer.data());

	u8 *readPtr = buffer.data();
	PointerWrap pr(&readPtr, PointerWrap::MODE_READ);
	pr.SetReadEnd(buffer.data() + written);
	to.DoState(pr);
	if (pr.Failed())
		return false;
	// Both sides must have walked exactly the same number of bytes.
	return (size_t)(readPtr - buffer.data()) == written;
}

bool TestBlockAllocator() {
	const u32 kStart = 0x08800000;
	const u32 kSize = 0x00100000;  // 1MB
	const u32 kGrain = 256;

	// A fresh allocator is one free block covering everything.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(a.IsBlockFree(kStart));
	}

	// Bottom-up allocation starts at the bottom; top-down ends at the top.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);

		u32 sizeA = 0x1000;
		const u32 addrA = a.Alloc(sizeA, false, "bottom");
		EXPECT_EQ_INT((int)addrA, (int)kStart);
		EXPECT_FALSE(a.IsBlockFree(addrA));

		u32 sizeB = 0x1000;
		const u32 addrB = a.Alloc(sizeB, true, "top");
		EXPECT_EQ_INT((int)(addrB + sizeB), (int)(kStart + kSize));
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)(kSize - sizeA - sizeB));

		EXPECT_TRUE(a.Free(addrA));
		EXPECT_TRUE(a.Free(addrB));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Sizes are rounded up to the grain, and the caller is told about it.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 size = 1;
		const u32 addr = a.Alloc(size, false, "tiny");
		EXPECT_FALSE(addr == (u32)-1);
		EXPECT_EQ_INT((int)size, (int)kGrain);
		EXPECT_EQ_INT((int)a.GetBlockSizeFromAddress(addr), (int)kGrain);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Nonsense sizes are refused rather than wrapping into something huge.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 zero = 0;
		EXPECT_EQ_INT((int)a.Alloc(zero, false, "zero"), -1);
		u32 huge = kSize + 1;
		EXPECT_EQ_INT((int)a.Alloc(huge, false, "huge"), -1);
		// A failed allocation must not have disturbed anything.
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Freeing the middle of three leaves a hole; freeing its neighbours merges it all back.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 s1 = 0x10000, s2 = 0x10000, s3 = 0x10000;
		const u32 a1 = a.Alloc(s1, false, "1");
		const u32 a2 = a.Alloc(s2, false, "2");
		const u32 a3 = a.Alloc(s3, false, "3");
		EXPECT_TRUE(a1 < a2 && a2 < a3);

		EXPECT_TRUE(a.Free(a2));
		EXPECT_TRUE(a.IsBlockFree(a2));
		EXPECT_EQ_INT((int)a.GetBlockSizeFromAddress(a2), (int)s2);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_TRUE(a.Free(a1));
		// a1 and a2 are adjacent and both free now, so they must have become one block.
		EXPECT_EQ_INT((int)a.GetBlockStartFromAddress(a2), (int)a1);
		EXPECT_EQ_INT((int)a.GetBlockSizeFromAddress(a1), (int)(s1 + s2));
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_TRUE(a.Free(a3));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Double free, and freeing an address that was never allocated, must fail rather than corrupt.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 size = 0x1000;
		const u32 addr = a.Alloc(size, false, "once");
		EXPECT_TRUE(a.Free(addr));
		EXPECT_FALSE(a.Free(addr));
		EXPECT_FALSE(a.Free(kStart + kSize + 0x1000));  // outside the range entirely
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// AllocAt places a block exactly, and refuses if it is already taken.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		const u32 target = kStart + 0x20000;
		const u32 got = a.AllocAt(target, 0x1000, "at");
		EXPECT_EQ_INT((int)got, (int)target);
		EXPECT_FALSE(a.IsBlockFree(target));
		EXPECT_TRUE(a.IsBlockFree(kStart));  // the space below it stays free
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_EQ_INT((int)a.AllocAt(target, 0x1000, "again"), -1);
		EXPECT_EQ_INT((int)a.AllocAt(target + 0x800, 0x100, "overlap"), -1);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		EXPECT_TRUE(a.Free(target));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
	}

	// AllocAligned honours a coarser alignment than the allocator's own grain.
	{
		BlockAllocator a(16);
		a.Init(kStart + 16, kSize, false);  // deliberately not 4K-aligned to start with
		u32 skew = 0x30;
		EXPECT_FALSE(a.Alloc(skew, false, "skew") == (u32)-1);

		u32 size = 0x1000;
		const u32 addr = a.AllocAligned(size, 0x1000, 0x1000, false, "aligned");
		EXPECT_FALSE(addr == (u32)-1);
		EXPECT_EQ_INT((int)(addr & 0xFFF), 0);
		EXPECT_TRUE(ValidateAllocator(a, kStart + 16, kSize));

		u32 topSize = 0x1000;
		const u32 topAddr = a.AllocAligned(topSize, 0x1000, 0x1000, true, "aligned-top");
		EXPECT_FALSE(topAddr == (u32)-1);
		EXPECT_EQ_INT((int)(topAddr & 0xFFF), 0);
		EXPECT_TRUE(ValidateAllocator(a, kStart + 16, kSize));
	}

	// Fill the range completely, then drain it - nothing should leak or go missing.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		std::vector<u32> addrs;
		for (;;) {
			u32 size = 0x4000;
			const u32 addr = a.Alloc(size, false, "fill");
			if (addr == (u32)-1)
				break;
			addrs.push_back(addr);
		}
		EXPECT_EQ_INT((int)addrs.size(), (int)(kSize / 0x4000));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), 0);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));

		for (u32 addr : addrs)
			EXPECT_TRUE(a.Free(addr));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// AllocAt with a position that is not on the grain: it must still round down to a whole block
	// and keep the range tiled, and it reports back how much the caller actually got from their
	// requested position (which is less than a whole block, since the block starts lower).
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		const u32 unaligned = kStart + 0x2010;
		u32 size = 0x100;
		const u32 got = a.AllocAt(unaligned, size, "unaligned");
		EXPECT_EQ_INT((int)got, (int)unaligned);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
		// The block it landed in starts at the grain boundary below.
		EXPECT_EQ_INT((int)a.GetBlockStartFromAddress(unaligned), (int)(kStart + 0x2000));
		EXPECT_FALSE(a.IsBlockFree(unaligned));
		// Free() takes any address inside the block, so the address AllocAt handed back works.
		EXPECT_TRUE(a.Free(got));
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// FreeExact only accepts the true start of a block, so an unaligned AllocAt address is
	// rejected - worth pinning down, since Free() and FreeExact() differ here.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		const u32 unaligned = kStart + 0x2010;
		u32 size = 0x100;
		EXPECT_EQ_INT((int)a.AllocAt(unaligned, size, "unaligned"), (int)unaligned);
		EXPECT_FALSE(a.FreeExact(unaligned));
		EXPECT_TRUE(a.FreeExact(kStart + 0x2000));
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// A range whose size is not a multiple of the grain. The leftover tail can never be handed
	// out, but it must not break the tiling or the accounting.
	{
		BlockAllocator a(kGrain);
		const u32 oddSize = 0x10000 + 0x10;
		a.Init(kStart, oddSize, false);
		EXPECT_TRUE(ValidateAllocator(a, kStart, oddSize));
		std::vector<u32> addrs;
		for (;;) {
			u32 size = 0x1000;
			const u32 addr = a.Alloc(size, false, "odd");
			if (addr == (u32)-1)
				break;
			addrs.push_back(addr);
			EXPECT_TRUE(ValidateAllocator(a, kStart, oddSize));
		}
		for (size_t j = 0; j < addrs.size(); ++j)
			EXPECT_TRUE(a.Free(addrs[j]));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)oddSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, oddSize));
	}

	// Validating is quadratic in the block count, so the churn loops below only do it periodically.
	// A broken tiling or free count doesn't repair itself, so it's still caught, just a few steps late.
	auto validateEvery = [](int i, int count) {
		return (i & 63) == 63 || i == count - 1;
	};

	// Churn again, this time mixing in aligned allocations and AllocAt so the block list gets into
	// shapes the plain alloc/free loop never produces.
	{
		BlockAllocator a(16);
		a.Init(kStart, kSize, false);
		std::vector<u32> live;
		u32 rng = 987654321;
		auto next = [&rng]() { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7FFF; };

		const int kIterations = 3000;
		for (int i = 0; i < kIterations; ++i) {
			const int op = next() % 100;
			if (op < 30 && !live.empty()) {
				const size_t idx = next() % live.size();
				EXPECT_TRUE(a.Free(live[idx]));
				live.erase(live.begin() + idx);
			} else if (op < 60) {
				u32 size = ((next() % 32) + 1) * 16;
				const u32 addr = a.Alloc(size, (next() % 2) != 0, "churn2");
				if (addr != (u32)-1)
					live.push_back(addr);
			} else if (op < 90) {
				// Alignments of 16, 64, 256, 1024, 4096.
				const u32 align = 16u << ((next() % 5) * 2);
				u32 size = ((next() % 32) + 1) * 16;
				const u32 addr = a.AllocAligned(size, align, align, (next() % 2) != 0, "aligned2");
				if (addr != (u32)-1) {
					if ((addr & (align - 1)) != 0) {
						printf("AllocAligned returned %08x for alignment %08x at iteration %d\n", addr, align, i);
						return false;
					}
					live.push_back(addr);
				}
			} else {
				const u32 pos = kStart + ((next() % (kSize / 0x1000)) * 0x1000);
				const u32 addr = a.AllocAt(pos, 0x800, "at2");
				if (addr != (u32)-1)
					live.push_back(addr);
			}
			if (validateEvery(i, kIterations) && !ValidateAllocator(a, kStart, kSize)) {
				printf("BlockAllocator invariant broken by iteration %d\n", i);
				return false;
			}
		}

		for (size_t j = 0; j < live.size(); ++j)
			EXPECT_TRUE(a.Free(live[j]));
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Randomised churn. Fixed seed so a failure is reproducible; the point is to reach block
	// layouts hand-written cases would not, while checking the invariants after every step.
	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		std::vector<std::pair<u32, u32> > live;  // address, size
		u32 rng = 12345;
		auto next = [&rng]() { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7FFF; };

		const int kIterations = 2000;
		for (int i = 0; i < kIterations; ++i) {
			const bool doAlloc = live.empty() || (next() % 100) < 55;
			if (doAlloc) {
				u32 size = ((next() % 64) + 1) * kGrain;
				const bool fromTop = (next() % 2) != 0;
				const u32 addr = a.Alloc(size, fromTop, "churn");
				if (addr != (u32)-1) {
					// It must not overlap anything already handed out.
					for (size_t j = 0; j < live.size(); ++j) {
						const bool overlaps = addr < live[j].first + live[j].second && live[j].first < addr + size;
						EXPECT_FALSE(overlaps);
					}
					live.push_back(std::make_pair(addr, size));
				}
			} else {
				const size_t idx = next() % live.size();
				EXPECT_TRUE(a.Free(live[idx].first));
				live.erase(live.begin() + idx);
			}
			if (validateEvery(i, kIterations) && !ValidateAllocator(a, kStart, kSize)) {
				printf("BlockAllocator invariant broken by iteration %d\n", i);
				return false;
			}
		}

		for (size_t j = 0; j < live.size(); ++j)
			EXPECT_TRUE(a.Free(live[j].first));
		// Everything given back means one free block again - if merging ever misses a case, this
		// is where it shows up.
		EXPECT_EQ_INT((int)a.GetTotalFreeBytes(), (int)kSize);
		EXPECT_EQ_INT((int)a.GetLargestFreeBlockSize(), (int)kSize);
		EXPECT_TRUE(ValidateAllocator(a, kStart, kSize));
	}

	// Savestates. An allocator that nothing has Init'd yet has no blocks at all, and that has to
	// survive a round trip as readily as a populated one - sceVideocodec saves an allocator for
	// memory no game has asked for until it plays a video.
	{
		BlockAllocator empty(kGrain);
		BlockAllocator loaded(kGrain);
		loaded.Init(kStart, kSize, false);  // starts populated, to prove the load clears it
		EXPECT_TRUE(SaveLoadAllocator(empty, loaded));
		EXPECT_EQ_INT((int)loaded.GetTotalFreeBytes(), 0);
		EXPECT_EQ_INT((int)loaded.GetLargestFreeBlockSize(), 0);
		EXPECT_FALSE(loaded.IsBlockFree(kStart));

		// And an empty one can be Init'd afterwards and behave normally.
		loaded.Init(kStart, kSize, false);
		EXPECT_TRUE(ValidateAllocator(loaded, kStart, kSize));
	}

	{
		BlockAllocator a(kGrain);
		a.Init(kStart, kSize, false);
		u32 size1 = 0x1000, size2 = 0x2000;
		const u32 a1 = a.Alloc(size1, false, "saved1");
		const u32 a2 = a.Alloc(size2, true, "saved2");

		BlockAllocator b(kGrain);
		EXPECT_TRUE(SaveLoadAllocator(a, b));
		EXPECT_TRUE(ValidateAllocator(b, kStart, kSize));
		EXPECT_EQ_INT((int)b.GetTotalFreeBytes(), (int)a.GetTotalFreeBytes());
		EXPECT_EQ_INT((int)b.GetLargestFreeBlockSize(), (int)a.GetLargestFreeBlockSize());
		EXPECT_FALSE(b.IsBlockFree(a1));
		EXPECT_FALSE(b.IsBlockFree(a2));
		EXPECT_EQ_STR(std::string(b.GetBlockTag(a1)), std::string("saved1"));
		EXPECT_EQ_STR(std::string(b.GetBlockTag(a2)), std::string("saved2"));
		// The loaded copy is a working allocator, not just a readable snapshot.
		EXPECT_TRUE(b.Free(a1));
		EXPECT_TRUE(b.Free(a2));
		EXPECT_EQ_INT((int)b.GetLargestFreeBlockSize(), (int)kSize);
	}

	return true;
}

// SymbolMap holds the function/data/label tables the debugger and disassembler read. Symbols are
// stored relative to a module so they survive that module being unloaded and reloaded elsewhere,
// and only symbols belonging to a currently-loaded module count as "active". That indirection is
// where the surprises live, so most of this is about module lifetime and the shared label table.
bool TestSymbolMap() {
	const u32 kModStart = 0x08804000;
	const u32 kModSize = 0x00010000;

	// Functions are found by containing address, not just by their start.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func_a", kModStart + 0x100, 0x40);
		map.AddFunction("func_b", kModStart + 0x200, 0x80);
		map.SortSymbols();

		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)(kModStart + 0x100));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x120), (int)(kModStart + 0x100));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x13C), (int)(kModStart + 0x100));
		// One past the end belongs to nobody.
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x140), (int)SymbolMap::INVALID_ADDRESS);
		EXPECT_EQ_INT((int)map.GetFunctionSize(kModStart + 0x100), 0x40);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x27F), (int)(kModStart + 0x200));

		// AddFunction doubles as a label, so the name is reachable both ways.
		EXPECT_EQ_STR(map.GetLabelString(kModStart + 0x100), std::string("func_a"));
		u32 value = 0;
		EXPECT_TRUE(map.GetLabelValue("func_b", value));
		EXPECT_EQ_INT((int)value, (int)(kModStart + 0x200));
	}

	// SetFunctionSize and RemoveFunction.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		map.SortSymbols();

		EXPECT_TRUE(map.SetFunctionSize(kModStart + 0x100, 0x80));
		EXPECT_EQ_INT((int)map.GetFunctionSize(kModStart + 0x100), 0x80);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x170), (int)(kModStart + 0x100));

		EXPECT_TRUE(map.RemoveFunction(kModStart + 0x100, true));
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
		// Removing something that isn't there fails rather than doing damage.
		EXPECT_FALSE(map.RemoveFunction(kModStart + 0x100, true));
	}

	// Data symbols work the same way, and carry a type.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddData(kModStart + 0x400, 0x20, DATATYPE_WORD);
		map.SortSymbols();

		EXPECT_EQ_INT((int)map.GetDataStart(kModStart + 0x400), (int)(kModStart + 0x400));
		EXPECT_EQ_INT((int)map.GetDataStart(kModStart + 0x41F), (int)(kModStart + 0x400));
		EXPECT_EQ_INT((int)map.GetDataStart(kModStart + 0x420), (int)SymbolMap::INVALID_ADDRESS);
		EXPECT_EQ_INT((int)map.GetDataSize(kModStart + 0x400), 0x20);
		EXPECT_EQ_INT((int)map.GetDataType(kModStart + 0x400), (int)DATATYPE_WORD);
	}

	// Symbols only count as active while their module is loaded, and they come back - at the new
	// address - when it is loaded somewhere else. This is the whole point of storing them
	// module-relative.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 1);

		map.UnloadModule(kModStart, kModSize);
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 0);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);

		// Same module, different load address - the symbol should follow it.
		const u32 newStart = kModStart + 0x100000;
		map.AddModule("TEST", newStart, kModSize);
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 1);
		EXPECT_EQ_INT((int)map.GetFunctionStart(newStart + 0x100), (int)(newStart + 0x100));
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
	}

	// Symbols outside any module are stored against module index 0 ("absolute"), which is always
	// considered loaded - that's what makes labelling a heap or stack address work.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		const u32 outside = 0x0BFBF800;  // stack, well outside the module
		EXPECT_EQ_INT(map.GetModuleIndex(outside), -1);
		map.AddData(outside, 0x10, DATATYPE_BYTE, 0);
		map.AddLabel("stackthing", outside, 0);
		map.SortSymbols();

		EXPECT_EQ_INT((int)map.GetDataStart(outside), (int)outside);
		EXPECT_EQ_STR(map.GetLabelString(outside), std::string("stackthing"));
		// Unloading the module must not take an unrelated absolute symbol with it.
		map.UnloadModule(kModStart, kModSize);
		EXPECT_EQ_INT((int)map.GetDataStart(outside), (int)outside);
	}

	// Labels are one table shared by functions and data, and AddLabel deliberately leaves an
	// existing one alone. Pinning this down because it surprises people: hle.data.add reports the
	// name you asked for while the map keeps the old one, unless the caller forces it.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		const u32 addr = kModStart + 0x100;
		map.AddFunction("original", addr, 0x40);
		map.SortSymbols();
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("original"));

		map.AddLabel("replacement", addr);
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("original"));

		// SetLabelName is the way to actually change it...
		map.SetLabelName("replacement", addr);
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("replacement"));
		// ...and because the table is shared, that renamed the function too.
		std::vector<SymbolEntry> funcs = map.GetAllActiveSymbols(ST_FUNCTION);
		EXPECT_EQ_INT((int)funcs.size(), 1);
		EXPECT_EQ_STR(funcs[0].name, std::string("replacement"));
	}

	// Likewise, removing a data symbol with removeName drops the shared label, which is why
	// hle.data.remove has to check whether a function is using it first.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		const u32 addr = kModStart + 0x100;
		map.AddFunction("shared", addr, 0x40);
		map.AddData(addr, 0x10, DATATYPE_BYTE);
		map.SortSymbols();
		EXPECT_EQ_STR(map.GetLabelString(addr), std::string("shared"));

		EXPECT_TRUE(map.RemoveData(addr, true));
		map.SortSymbols();
		// The function is still there, but its name is gone with the label.
		EXPECT_EQ_INT((int)map.GetFunctionStart(addr), (int)addr);
		EXPECT_TRUE(map.GetLabelString(addr).empty());

		// Whereas removeName=false leaves the label for the function that still needs it.
		SymbolMap map2;
		map2.AddModule("TEST", kModStart, kModSize);
		map2.AddFunction("kept", addr, 0x40);
		map2.AddData(addr, 0x10, DATATYPE_BYTE);
		map2.SortSymbols();
		EXPECT_TRUE(map2.RemoveData(addr, false));
		map2.SortSymbols();
		EXPECT_EQ_STR(map2.GetLabelString(addr), std::string("kept"));
	}

	// GetSymbolInfo / GetDescription round out what the disassembler asks for.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("described", kModStart + 0x100, 0x40);
		map.SortSymbols();

		SymbolInfo info{};
		EXPECT_TRUE(map.GetSymbolInfo(&info, kModStart + 0x110, ST_FUNCTION));
		EXPECT_EQ_INT((int)info.address, (int)(kModStart + 0x100));
		EXPECT_EQ_INT((int)info.size, 0x40);
		EXPECT_FALSE(map.GetSymbolInfo(&info, kModStart + 0x900, ST_FUNCTION));
		EXPECT_EQ_STR(map.GetDescription(kModStart + 0x100), std::string("described"));
	}

	// Clear really clears, including the module table.
	{
		SymbolMap map;
		map.AddModule("TEST", kModStart, kModSize);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		map.AddData(kModStart + 0x400, 0x20, DATATYPE_WORD);
		map.SortSymbols();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 1);

		map.Clear();
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_FUNCTION).size(), 0);
		EXPECT_EQ_INT((int)map.GetAllActiveSymbols(ST_DATA).size(), 0);
		EXPECT_EQ_INT((int)map.getAllModules().size(), 0);
		EXPECT_EQ_INT((int)map.GetFunctionStart(kModStart + 0x100), (int)SymbolMap::INVALID_ADDRESS);
	}

	// Version() is what the ImDebugger's symbol list uses to notice its cached copy went stale.
	{
		SymbolMap map;
		const uint32_t v0 = map.Version();
		map.AddModule("TEST", kModStart, kModSize);
		const uint32_t v1 = map.Version();
		EXPECT_TRUE(v0 != v1);
		map.AddFunction("func", kModStart + 0x100, 0x40);
		const uint32_t v2 = map.Version();
		EXPECT_TRUE(v1 != v2);
		map.SetLabelName("renamed", kModStart + 0x100);
		const uint32_t v3 = map.Version();
		EXPECT_TRUE(v2 != v3);
		// Reads don't count as changes.
		map.SortSymbols();
		map.GetAllActiveSymbols(ST_FUNCTION);
		EXPECT_EQ_INT((int)map.Version(), (int)v3);
		map.UnloadModule(kModStart, kModSize);
		EXPECT_TRUE(v3 != map.Version());
		map.Clear();
		EXPECT_TRUE(v3 != map.Version());

		// The emulator throws the whole map away and builds a new one on every boot, so a fresh
		// map must never hand out a version a previous one already used - otherwise a cache built
		// from the last game's symbols looks current for the next game.
		SymbolMap map2;
		EXPECT_TRUE(map.Version() != map2.Version());
		map2.AddModule("TEST", kModStart, kModSize);
		map2.AddFunction("func", kModStart + 0x100, 0x40);
		EXPECT_TRUE(map.Version() != map2.Version());
	}

	return true;
}

// DenseHashMap/PrehashMap are open-addressed, linear-probing maps used in hot GPU paths - the
// texture cache, the shader managers, the software renderer's sampler/drawpixel caches. They use
// tombstones for removal, which is where the interesting failure modes live.
static void *HashValue(int i) {
	return (void *)(uintptr_t)(i + 1);  // never null, so GetOrNull can tell "missing" apart
}

bool TestHashmaps() {
	// The basics: insert, find, miss, remove, size.
	{
		DenseHashMap<uint32_t, void *> m(16);
		EXPECT_EQ_INT((int)m.size(), 0);
		EXPECT_TRUE(m.Insert(100, HashValue(1)));
		EXPECT_TRUE(m.Insert(200, HashValue(2)));
		EXPECT_EQ_INT((int)m.size(), 2);

		void *v = nullptr;
		EXPECT_TRUE(m.Get(100, &v));
		EXPECT_TRUE(v == HashValue(1));
		EXPECT_TRUE(m.Get(200, &v));
		EXPECT_TRUE(v == HashValue(2));
		EXPECT_FALSE(m.Get(300, &v));
		EXPECT_TRUE(m.ContainsKey(100));
		EXPECT_FALSE(m.ContainsKey(300));
		EXPECT_TRUE(m.GetOrNull(300) == nullptr);

		EXPECT_TRUE(m.Remove(100));
		EXPECT_EQ_INT((int)m.size(), 1);
		EXPECT_FALSE(m.Get(100, &v));
		// Removing what isn't there says so rather than corrupting the map.
		EXPECT_FALSE(m.Remove(100));
		EXPECT_FALSE(m.Remove(999));
		// The other entry must still be reachable - a tombstone can't cut the probe chain.
		EXPECT_TRUE(m.Get(200, &v));
	}

	// Iterate visits exactly the live entries, and Clear empties it.
	{
		DenseHashMap<uint32_t, void *> m(16);
		for (int i = 0; i < 6; i++)
			EXPECT_TRUE(m.Insert(i, HashValue(i)));
		EXPECT_TRUE(m.Remove(2));
		EXPECT_TRUE(m.Remove(4));

		int seen = 0;
		uint32_t keyMask = 0;
		bool valuesOk = true;
		m.Iterate([&](const uint32_t &key, void *value) {
			seen++;
			keyMask |= 1u << key;
			// The value must still be the one that went in with this key.
			if (value != HashValue((int)key))
				valuesOk = false;
		});
		EXPECT_TRUE(valuesOk);
		EXPECT_EQ_INT(seen, 4);
		EXPECT_EQ_INT((int)keyMask, (int)((1u << 0) | (1u << 1) | (1u << 3) | (1u << 5)));

		m.Clear();
		EXPECT_EQ_INT((int)m.size(), 0);
		void *v = nullptr;
		EXPECT_FALSE(m.Get(0, &v));
		// Still usable after Clear.
		EXPECT_TRUE(m.Insert(0, HashValue(42)));
		EXPECT_TRUE(m.Get(0, &v));
	}

	// Growing past the initial capacity must not lose or corrupt anything.
	{
		DenseHashMap<uint32_t, void *> m(8);
		const int kCount = 500;
		for (int i = 0; i < kCount; i++)
			EXPECT_TRUE(m.Insert(i * 7 + 1, HashValue(i)));
		EXPECT_EQ_INT((int)m.size(), kCount);
		for (int i = 0; i < kCount; i++) {
			void *v = nullptr;
			EXPECT_TRUE(m.Get(i * 7 + 1, &v));
			EXPECT_TRUE(v == HashValue(i));
		}
		// And nothing that was never inserted has appeared.
		for (int i = 0; i < kCount; i++) {
			void *v = nullptr;
			EXPECT_FALSE(m.Get(i * 7 + 2, &v));
		}
	}

	// Rebuild() compacts away tombstones without changing what's in the map.
	{
		DenseHashMap<uint32_t, void *> m(64);
		for (int i = 0; i < 20; i++)
			EXPECT_TRUE(m.Insert(i, HashValue(i)));
		for (int i = 0; i < 20; i += 2)
			EXPECT_TRUE(m.Remove(i));
		m.Rebuild();
		EXPECT_EQ_INT((int)m.size(), 10);
		for (int i = 1; i < 20; i += 2) {
			void *v = nullptr;
			EXPECT_TRUE(m.Get(i, &v));
			EXPECT_TRUE(v == HashValue(i));
		}
		for (int i = 0; i < 20; i += 2) {
			void *v = nullptr;
			EXPECT_FALSE(m.Get(i, &v));
		}
	}

	// Differential test against std::unordered_map. Fixed seed so a failure reproduces.
	{
		DenseHashMap<uint32_t, void *> m(16);
		std::unordered_map<uint32_t, void *> ref;
		uint32_t rng = 24680;
		auto next = [&rng]() { rng = rng * 1103515245u + 12345u; return (rng >> 16) & 0x7FFF; };

		for (int i = 0; i < 20000; i++) {
			const uint32_t key = next() % 500;
			if ((next() % 100) < 55) {
				if (ref.find(key) == ref.end()) {
					void *value = HashValue((int)key);
					EXPECT_TRUE(m.Insert(key, value));
					ref[key] = value;
				}
			} else {
				const bool had = ref.find(key) != ref.end();
				EXPECT_EQ_INT((int)m.Remove(key), (int)had);
				ref.erase(key);
			}
			if ((int)m.size() != (int)ref.size()) {
				printf("Hashmap size diverged at iteration %d: %d vs %d\n", i, (int)m.size(), (int)ref.size());
				return false;
			}
		}

		// Every key the reference has, the map must have - with the same value - and nothing else.
		for (const auto &pair : ref) {
			void *v = nullptr;
			if (!m.Get(pair.first, &v) || v != pair.second) {
				printf("Hashmap lost key %u\n", pair.first);
				return false;
			}
		}
		int seen = 0;
		m.Iterate([&](const uint32_t &key, void *value) {
			seen++;
			if (ref.find(key) == ref.end())
				printf("Hashmap has phantom key %u\n", key);
		});
		EXPECT_EQ_INT(seen, (int)ref.size());
	}

	// Insert/remove churn with fresh keys every round leaves tombstones behind. They take up
	// probe slots exactly like real entries do, so if they aren't counted towards the load factor
	// the table fills up with them - and then a lookup for a missing key never finds a FREE bucket
	// to stop at. The map stays small the whole time, so nothing here should be slow or fail.
	{
		DenseHashMap<uint32_t, void *> m(16);
		for (int round = 0; round < 200; round++) {
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Insert(round * 4 + i, HashValue(i)));
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Remove(round * 4 + i));
			EXPECT_EQ_INT((int)m.size(), 0);
			// A miss has to terminate. If tombstones have eaten every bucket, this is where a
			// linear-probing map spins forever.
			void *v = nullptr;
			EXPECT_FALSE(m.Get(0xD1A6, &v));
		}
	}

	// PrehashMap is the same structure keyed directly on a precomputed hash.
	{
		PrehashMap<void *> m(16);
		EXPECT_TRUE(m.Insert(0x1000, HashValue(1)));
		EXPECT_TRUE(m.Insert(0x2000, HashValue(2)));
		// It reports a duplicate rather than asserting, unlike DenseHashMap.
		EXPECT_FALSE(m.Insert(0x1000, HashValue(3)));

		void *v = nullptr;
		EXPECT_TRUE(m.Get(0x1000, &v));
		EXPECT_TRUE(v == HashValue(1));
		EXPECT_FALSE(m.Get(0x3000, &v));
		EXPECT_TRUE(m.Remove(0x1000));
		EXPECT_FALSE(m.Get(0x1000, &v));
		EXPECT_TRUE(m.Get(0x2000, &v));

		// Same tombstone churn as above.
		for (int round = 0; round < 200; round++) {
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Insert(0x10000 + round * 4 + i, HashValue(i)));
			for (int i = 0; i < 4; i++)
				EXPECT_TRUE(m.Remove(0x10000 + round * 4 + i));
			EXPECT_FALSE(m.Get(0xD1A6, &v));
		}
	}

	return true;
}

bool TestTinySet() {
	TinySet<int, 4> a;
	EXPECT_EQ_INT((int)a.size(), 0);
	a.push_back(1);
	EXPECT_EQ_INT((int)a.size(), 1);
	a.push_back(2);
	EXPECT_EQ_INT((int)a.size(), 2);
	TinySet<int, 4> b;
	b.push_back(8);
	b.push_back(9);
	b.push_back(10);
	EXPECT_EQ_INT((int)b.size(), 3);

	a.append(b);
	EXPECT_EQ_INT((int)a.size(), 5);
	EXPECT_EQ_INT((int)b.size(), 3);

	b.append(b);
	EXPECT_EQ_INT((int)b.size(), 6);

	EXPECT_EQ_INT(a[0], 1);
	EXPECT_EQ_INT(a[1], 2);
	EXPECT_EQ_INT(a[2], 8);
	EXPECT_EQ_INT(a[3], 9);
	EXPECT_EQ_INT(a[4], 10);
	a.append(a);
	EXPECT_EQ_INT(a.size(), 10);
	EXPECT_EQ_INT(a[9], 10);

	b.push_back(11);
	EXPECT_EQ_INT((int)b.size(), 7);
	b.push_back(12);
	EXPECT_EQ_INT((int)b.size(), 8);
	b.push_back(13);
	EXPECT_EQ_INT(b.size(), 9);
	return true;
}

bool TestFastVec() {
	FastVec<int> a;
	EXPECT_EQ_INT((int)a.size(), 0);
	a.push_back(1);
	EXPECT_EQ_INT((int)a.size(), 1);
	a.push_back(2);
	EXPECT_EQ_INT((int)a.size(), 2);
	FastVec<int> b;
	b.push_back(8);
	b.push_back(9);
	b.push_back(10);
	EXPECT_EQ_INT((int)b.size(), 3);
	for (int i = 0; i < 100; i++) {
		b.push_back(33);
	}
	EXPECT_EQ_INT((int)b.size(), 103);

	int items[4] = { 50, 60, 70, 80 };
	b.insert(b.begin() + 1, items, items + 4);
	EXPECT_EQ_INT(b[0], 8);
	EXPECT_EQ_INT(b[1], 50);
	EXPECT_EQ_INT(b[2], 60);
	EXPECT_EQ_INT(b[3], 70);
	EXPECT_EQ_INT(b[4], 80);
	EXPECT_EQ_INT(b[5], 9);

	b.resize(2);
	b.insert(b.end(), items, items + 4);
	EXPECT_EQ_INT(b[0], 8);
	EXPECT_EQ_INT(b[1], 50);
	EXPECT_EQ_INT(b[2], 50);
	EXPECT_EQ_INT(b[3], 60);
	EXPECT_EQ_INT(b[4], 70);
	EXPECT_EQ_INT(b[5], 80);


	return true;
}

// vfpu_dot's SIMD versions against the reference, on inputs chosen to make trouble: close
// exponents, cancelling products, ties, zeroes and subnormals, the overflow and underflow edges,
// inf and NaN, and sums whose rounding carries into the next power of two.
bool TestVFPUDot() {
	uint64_t state = 0x9E3779B97F4A7C15ULL;
	auto rnd = [&]() {
		state ^= state << 13;
		state ^= state >> 7;
		state ^= state << 17;
		return state;
	};
	auto fromBits = [](uint32_t bits) {
		float f;
		memcpy(&f, &bits, sizeof(f));
		return f;
	};
	auto toBits = [](float f) {
		uint32_t bits;
		memcpy(&bits, &f, sizeof(bits));
		return bits;
	};
	auto check = [&](const float a[4], const float b[4]) {
		const uint32_t expected = toBits(vfpu_dot_reference(a, b));
		const uint32_t actual = toBits(vfpu_dot(a, b));
		if (expected != actual) {
			printf("vfpu_dot(%08x %08x %08x %08x, %08x %08x %08x %08x) = %08x, expected %08x\n",
				toBits(a[0]), toBits(a[1]), toBits(a[2]), toBits(a[3]), toBits(b[0]), toBits(b[1]), toBits(b[2]), toBits(b[3]), actual, expected);
			return false;
		}
		return true;
	};
	for (int n = 0; n < 4000000; n++) {
		float a[4], b[4];
		const int mode = (int)(rnd() & 15);
		const int base = 1 + (int)(rnd() % 254);
		const int spread = mode < 8 ? 3 : 40;
		for (int i = 0; i < 4; i++) {
			if (mode == 15) {
				a[i] = fromBits((uint32_t)rnd());
				b[i] = fromBits((uint32_t)rnd());
				continue;
			}
			int ea = base + (int)(rnd() % (2 * spread + 1)) - spread;
			int eb = 127 + (int)(rnd() % (2 * spread + 1)) - spread;
			ea = std::max(0, std::min(254, ea));
			eb = std::max(0, std::min(254, eb));
			uint32_t xa = ((uint32_t)rnd() & 0x80000000) | (ea << 23) | ((uint32_t)rnd() & 0x7FFFFF);
			uint32_t xb = ((uint32_t)rnd() & 0x80000000) | (eb << 23) | ((uint32_t)rnd() & 0x7FFFFF);
			switch (rnd() & 63) {
			case 0: xa &= 0x80000000; break;
			case 1: xb &= 0x807FFFFF; break;
			case 2: xa |= 0x7F800000; xa &= 0xFF800000; break;
			case 3: xb |= 0x7FC00000; break;
			case 4: xa &= 0xFFFF0000; break;
			default: break;
			}
			a[i] = fromBits(xa);
			b[i] = fromBits(xb);
		}
		if (mode == 5) {
			// Nearly cancelling products.
			a[1] = -a[0];
			b[1] = fromBits(toBits(b[0]) ^ ((uint32_t)rnd() & 7));
		}
		if (!check(a, b))
			return false;
	}

	// Sums just below and above a power of two, whose rounding carries into the next exponent:
	// 1.0 from just under it, and inf at the top of the range.
	for (int e = 1; e <= 254; e++) {
		for (int s = 0; s < 2; s++) {
			const uint32_t sign = (uint32_t)s << 31;
			for (int k = 1; k <= 40; k++) {
				const uint32_t small = e - k >= 1 ? ((uint32_t)(e - k) << 23) | ((uint32_t)k * 0x2AAAA) : 0;
				float a[4] = { fromBits(sign | (e << 23)), fromBits((sign ^ 0x80000000u) | small), 0.0f, 0.0f };
				float b[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
				if (!check(a, b))
					return false;
				a[0] = fromBits(sign | (e << 23) | 0x7FFFFF);
				a[1] = fromBits(sign | small);
				if (!check(a, b))
					return false;
				a[2] = a[1];
				if (!check(a, b))
					return false;
			}
		}
	}
	return true;
}

bool TestVFPUSinCos() {
	float sine, cosine;
	vfpu_sincos(0.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, 0.0f);
	EXPECT_EQ_FLOAT(cosine, 1.0f);
	vfpu_sincos(1.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, 1.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, 0.0f);
	vfpu_sincos(2.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, 0.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, -1.0f);
	vfpu_sincos(3.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, -1.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, 0.0f);
	vfpu_sincos(4.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, 0.0f);
	EXPECT_EQ_FLOAT(cosine, 1.0f);
	vfpu_sincos(5.0f, sine, cosine);
	EXPECT_APPROX_EQ_FLOAT(sine, 1.0f);
	EXPECT_APPROX_EQ_FLOAT(cosine, 0.0f);

	vfpu_sincos(-1.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, -1.0f);
	EXPECT_EQ_FLOAT(cosine, 0.0f);
	vfpu_sincos(-2.0f, sine, cosine);
	EXPECT_EQ_FLOAT(sine, 0.0f);
	EXPECT_EQ_FLOAT(cosine, -1.0f);

	for (float angle = -10.0f; angle < 10.0f; angle += 0.1f) {
		vfpu_sincos(angle, sine, cosine);
		EXPECT_APPROX_EQ_FLOAT(sine, sinf(angle * M_PI_2));
		EXPECT_APPROX_EQ_FLOAT(cosine, cosf(angle * M_PI_2));

		if (g_testLog) {
			printf("sine: %f==%f cosine: %f==%f\n", sine, sinf(angle * M_PI_2), cosine, cosf(angle * M_PI_2));
		}
	}
	return true;
}

bool TestVFPUMatrixTranspose() {
	MatrixSize sz = M_4x4;
	int matrix = 0;  // M000
	u8 cols[4];
	u8 rows[4];

	GetMatrixColumns(matrix, sz, cols);
	GetMatrixRows(matrix, sz, rows);

	int transposed = Xpose(matrix);
	u8 x_cols[4];
	u8 x_rows[4];

	GetMatrixColumns(transposed, sz, x_cols);
	GetMatrixRows(transposed, sz, x_rows);

	for (int i = 0; i < GetMatrixSide(sz); i++) {
		EXPECT_EQ_INT(cols[i], x_rows[i]);
		EXPECT_EQ_INT(x_cols[i], rows[i]);
	}
	return true;
}

// TODO: Hook this up again!
void TestGetMatrix(int matrix, MatrixSize sz) {
	INFO_LOG(Log::System, "Testing matrix %s", GetMatrixNotation(matrix, sz).c_str());
	u8 fullMatrix[16];

	u8 cols[4];
	u8 rows[4];

	GetMatrixColumns(matrix, sz, cols);
	GetMatrixRows(matrix, sz, rows);

	GetMatrixRegs(fullMatrix, sz, matrix);

	int n = GetMatrixSide(sz);
	VectorSize vsz = GetVectorSize(sz);
	for (int i = 0; i < n; i++) {
		// int colName = GetColumnName(matrix, sz, i, 0);
		// int rowName = GetRowName(matrix, sz, i, 0);
		int colName = cols[i];
		int rowName = rows[i];
		INFO_LOG(Log::System, "Column %i: %s", i, GetVectorNotation(colName, vsz).c_str());
		INFO_LOG(Log::System, "Row %i: %s", i, GetVectorNotation(rowName, vsz).c_str());

		u8 colRegs[4];
		u8 rowRegs[4];
		GetVectorRegs(colRegs, vsz, colName);
		GetVectorRegs(rowRegs, vsz, rowName);

		// Check that the individual regs are the expected ones.
		std::stringstream a, b, c, d;
		for (int j = 0; j < n; j++) {
			a.clear();
			b.clear();
			a << (int)fullMatrix[i * 4 + j] << " ";
			b << (int)colRegs[j] << " ";

			c.clear();
			d.clear();

			c << (int)fullMatrix[j * 4 + i] << " ";
			d << (int)rowRegs[j] << " ";
		}
		INFO_LOG(Log::System, "Col: %s vs %s", a.str().c_str(), b.str().c_str());
		if (a.str() != b.str())
			INFO_LOG(Log::System, "WRONG!");
		INFO_LOG(Log::System, "Row: %s vs %s", c.str().c_str(), d.str().c_str());
		if (c.str() != d.str())
			INFO_LOG(Log::System, "WRONG!");
	}
}

bool TestParseLBN() {
	const char *validStrings[] = {
		"/sce_lbn0x5fa0_size0x1428",
		"/sce_lbn7050_sizeee850",
		"/sce_lbn0x5eeeh_size0x234x",  // Check for trailing chars. See #7960.
		"/sce_lbneee__size434.",  // Check for trailing chars. See #7960.
	};
	int expectedResults[][2] = {
		{0x5fa0, 0x1428},
		{0x7050, 0xee850},
		{0x5eee, 0x234},
		{0xeee,  0x434},
	};
	const char *invalidStrings[] = {
		"/sce_lbn0x5fa0_sze0x1428",
		"",
		"//",
	};
	for (int i = 0; i < ARRAY_SIZE(validStrings); i++) {
		u32 startSector = 0, readSize = 0;
		// printf("testing %s\n", validStrings[i]);
		EXPECT_TRUE(parseLBN(validStrings[i], &startSector, &readSize));
		EXPECT_EQ_INT(startSector, expectedResults[i][0]);
		EXPECT_EQ_INT(readSize, expectedResults[i][1]);
	}
	for (int i = 0; i < ARRAY_SIZE(invalidStrings); i++) {
		u32 startSector, readSize;
		EXPECT_FALSE(parseLBN(invalidStrings[i], &startSector, &readSize));
	}
	return true;
}

// Serves byte i as (u8)(i * 31 + 7), clamped to the file size like HTTPFileLoader.
// The read counter lives outside, since CachingFileLoader deletes its backend.
class PatternFileLoader : public FileLoader {
public:
	PatternFileLoader(s64 size, std::atomic<int> *reads) : size_(size), reads_(reads) {}
	bool Exists() override { return true; }
	bool IsDirectory() override { return false; }
	s64 FileSize() override { return size_; }
	Path GetPath() const override { return Path(); }
	size_t ReadAt(s64 pos, size_t bytes, size_t count, void *data, Flags flags) override {
		(*reads_)++;
		s64 end = std::min(pos + (s64)(bytes * count), size_);
		for (s64 i = pos; i < end; i++) {
			((u8 *)data)[i - pos] = (u8)(i * 31 + 7);
		}
		return pos < end ? (size_t)(end - pos) / bytes : 0;
	}

private:
	s64 size_;
	std::atomic<int> *reads_;
};

static bool MatchesPattern(const u8 *data, s64 pos, size_t bytes) {
	for (size_t i = 0; i < bytes; i++) {
		if (data[i] != (u8)((pos + i) * 31 + 7)) {
			return false;
		}
	}
	return true;
}

static bool TestCachingFileLoader() {
	// The last 64 KB block of the file is short.
	const s64 size = 3 * 65536 + 1234;
	std::atomic<int> reads{};
	std::unique_ptr<CachingFileLoader> loader(new CachingFileLoader(new PatternFileLoader(size, &reads)));
	std::vector<u8> buf(65536 * 2);

	s64 pos = 3 * 65536 + 100;
	EXPECT_EQ_INT(loader->ReadAt(pos, 100, buf.data()), 100);
	EXPECT_TRUE(MatchesPattern(buf.data(), pos, 100));
	pos = 2 * 65536 + 10;
	EXPECT_EQ_INT(loader->ReadAt(pos, (size_t)(size - pos), buf.data()), (int)(size - pos));
	EXPECT_TRUE(MatchesPattern(buf.data(), pos, (size_t)(size - pos)));

	// Both reads ended in the last block, so everything they touched is cached and there's
	// nothing left to read ahead. Nothing further should reach the backend, even past EOF.
	int readsBefore = reads;
	pos = 3 * 65536 + 100;
	for (int i = 0; i < 100; i++) {
		EXPECT_EQ_INT(loader->ReadAt(pos, 100, buf.data()), 100);
	}
	// Waits for any read-ahead.
	loader.reset();
	EXPECT_EQ_INT(reads, readsBefore);
	return true;
}

// So we can use EXPECT_TRUE, etc.
struct AlignedMem {
	AlignedMem(size_t sz, size_t alignment = 16) {
		p_ = AllocateAlignedMemory(sz, alignment);
	}
	~AlignedMem() {
		FreeAlignedMemory(p_);
	}

	operator void *() {
		return p_;
	}

	operator char *() {
		return (char *)p_;
	}

private:
	void *p_;
};

bool TestQuickTexHash() {
	static const int BUF_SIZE = 1024;
	AlignedMem buf(BUF_SIZE, 16);

	memset(buf, 0, BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0xaa756edc);

	memset(buf, 1, BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0x66f81b1c);

	strncpy(buf, "hello", BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0xf6028131);

	strncpy(buf, "goodbye", BUF_SIZE);
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0xef81b54f);

	// Simple patterns.
	for (int i = 0; i < BUF_SIZE; ++i) {
		char *p = buf;
		p[i] = i & 0xFF;
	}
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0x0d64531c);

	int j = 573;
	for (int i = 0; i < BUF_SIZE; ++i) {
		char *p = buf;
		j += ((i * 7) + (i & 3)) * 11;
		p[i] = j & 0xFF;
	}
	EXPECT_EQ_HEX(StableQuickTexHash(buf, BUF_SIZE), 0x58de8dbc);

	return true;
}

bool TestCLZ() {
	static const uint32_t input[] = {
		0xFFFFFFFF,
		0x00FFFFF0,
		0x00101000,
		0x00003000,
		0x00000001,
		0x00000000,
	};
	static const uint32_t expected[] = {
		0,
		8,
		11,
		18,
		31,
		32,
	};
	for (int i = 0; i < ARRAY_SIZE(input); i++) {
		EXPECT_EQ_INT(clz32(input[i]), expected[i]);
	}
	return true;
}

static bool TestMemMap() {
	Memory::g_MemorySize = Memory::RAM_DOUBLE_SIZE;

	enum class Flags {
		NO_KERNEL = 0,
		ALLOW_KERNEL = 1,
	};
	struct Range {
		uint32_t base;
		uint32_t size;
		Flags flags;
	};
	static const Range ranges[] = {
		{ 0x08000000, Memory::RAM_DOUBLE_SIZE, Flags::ALLOW_KERNEL },
		{ 0x00010000, Memory::SCRATCHPAD_SIZE, Flags::NO_KERNEL },
		{ 0x04000000, 0x00800000, Flags::NO_KERNEL },  // VRAM (although we don't take wrapping into account here...)
	};
	static const uint32_t extraBits[] = {
		0x00000000,
		0x40000000,
		0x80000000,
	};

	for (const auto &range : ranges) {
		size_t testBits = range.flags == Flags::ALLOW_KERNEL ? 3 : 2;
		for (size_t i = 0; i < testBits; ++i) {
			uint32_t base = range.base | extraBits[i];

			EXPECT_TRUE(Memory::IsValidAddress(base));
			EXPECT_TRUE(Memory::IsValidAddress(base + range.size - 1));
			EXPECT_FALSE(Memory::IsValidAddress(base + range.size));
			EXPECT_FALSE(Memory::IsValidAddress(base - 1));

			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, range.size), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, range.size + 1), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, range.size - 1), range.size - 1);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0), 0);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x80000001), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x40000001), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x20000001), range.size);
			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base, 0x10000001), range.size);

			EXPECT_EQ_HEX(Memory::ClampValidSizeAt(base + range.size - 0x10, 0x20000001), 0x10);
		}
	}

	EXPECT_FALSE(Memory::IsValidAddress(0x00015000));
	EXPECT_FALSE(Memory::IsValidAddress(0x04900000));
	EXPECT_EQ_HEX(Memory::ClampValidSizeAt(0x00015000, 4), 0);
	EXPECT_EQ_HEX(Memory::ClampValidSizeAt(0x04900000, 4), 0);

	// Test the regular kernel check
	EXPECT_TRUE(Memory::IsKernelAddress(0x08002000));
	EXPECT_TRUE(Memory::IsKernelAddress(0x08000000));  // to avoid our patches at the start of kernel ram
	EXPECT_TRUE(Memory::IsKernelAddress(0x08300000));  // to avoid our patches at the start of kernel ram
	EXPECT_FALSE(Memory::IsKernelAddress(0x08800000));  // to avoid our patches at the start of kernel ram

	// Test the code kernel space hack.
	EXPECT_TRUE(Memory::IsKernelCodeAddress(0x08002000));
	EXPECT_FALSE(Memory::IsKernelCodeAddress(0x08000000));  // to avoid our patches at the start of kernel ram
	EXPECT_TRUE(Memory::IsKernelCodeAddress(0x08300000));  // to avoid our patches at the start of kernel ram
	EXPECT_FALSE(Memory::IsKernelCodeAddress(0x08800000));  // to avoid our patches at the start of kernel ram

	return true;
}

static bool TestPath() {
	// Also test the Path class while we're at it.
	Path path("/asdf/jkl/");
	EXPECT_EQ_STR(path.ToString(), std::string("/asdf/jkl"));

	Path path2("/asdf/jkl");
	EXPECT_EQ_STR(path2.NavigateUp().ToString(), std::string("/asdf"));

	Path path3 = path2 / "foo/bar";
	EXPECT_EQ_STR(path3.WithExtraExtension(".txt").ToString(), std::string("/asdf/jkl/foo/bar.txt"));

	// An empty base does NOT anchor anything - the component is simply taken as-is. Anything
	// joining a user-configured directory with a request-supplied component has to check the base
	// itself (see LocalFromRemotePath in Core/WebServer.cpp, where this was a filesystem-wide leak).
	EXPECT_EQ_STR((Path("") / "/etc/passwd").ToString(), std::string("/etc/passwd"));
	EXPECT_EQ_INT((Path("") / "/etc/passwd").empty(), false);

	EXPECT_EQ_STR(Path("foo.bar/hello").GetFileExtension(), std::string());
	Path replaced("unset");
	EXPECT_EQ_INT(Path("foo.bar/hello.txt").WithReplacedExtension(".txt", ".html", &replaced), true);
	EXPECT_EQ_STR(replaced.ToString(), std::string("foo.bar/hello.html"));
	// The extension has to actually be there. This used to hand back "foo.bar/hello.txt", so a
	// caller asking for the .html next to it would have been pointed at the .txt itself.
	EXPECT_EQ_INT(Path("foo.bar/hello.txt").WithReplacedExtension(".png", ".html", &replaced), false);
	EXPECT_EQ_STR(replaced.ToString(), std::string("foo.bar/hello.html"));  // Untouched by the failure.
	// Only the trailing extension counts - a dot earlier in the name isn't one.
	EXPECT_EQ_INT(Path("foo.txt/hello").WithReplacedExtension(".txt", ".html", &replaced), false);

	EXPECT_EQ_STR(Path("C:\\Yo").NavigateUp().ToString(), std::string("C:"));
#if PPSSPP_PLATFORM(WINDOWS)
	EXPECT_EQ_STR(Path("C:").NavigateUp().ToString(), std::string("/"));

	EXPECT_EQ_STR(Path("C:\\Yo").GetDirectory(), std::string("C:"));
	EXPECT_EQ_STR(Path("C:\\Yo").GetFilename(), std::string("Yo"));
	EXPECT_EQ_STR(Path("C:\\Yo\\Lo").GetDirectory(), std::string("C:/Yo"));
	EXPECT_EQ_STR(Path("C:\\Yo\\Lo").GetFilename(), std::string("Lo"));

	EXPECT_EQ_STR(Path(R"(\\host\share\filename)").GetRootVolume().ToString(), std::string("//host"));
	EXPECT_EQ_STR(Path(R"(\\?\UNC\share\filename)").GetRootVolume().ToString(), std::string("//?/UNC"));
	EXPECT_EQ_STR(Path(R"(\\?\C:\share\filename)").GetRootVolume().ToString(), std::string("//?/C:"));
#endif

	std::string computedPath;

	EXPECT_TRUE(Path("/a/b").ComputePathTo(Path("/a/b/c/d/e"), computedPath));

	EXPECT_EQ_STR(computedPath, std::string("c/d/e"));

	EXPECT_TRUE(Path("/").ComputePathTo(Path("/home/foo/bar"), computedPath));
	EXPECT_EQ_STR(computedPath, std::string("home/foo/bar"));

	EXPECT_TRUE(Path("/a/b").ComputePathTo(Path("/a/b"), computedPath));
	EXPECT_EQ_STR(computedPath, std::string());

	return true;
}

static bool TestAndroidContentURI() {
	static const char *treeURIString = "content://com.android.externalstorage.documents/tree/primary%3APSP%20ISO";
	static const char *directoryURIString = "content://com.android.externalstorage.documents/tree/primary%3APSP%20ISO/document/primary%3APSP%20ISO";
	static const char *fileTreeURIString = "content://com.android.externalstorage.documents/tree/primary%3APSP%20ISO/document/primary%3APSP%20ISO%2FTekken%206.iso";
	static const char *fileNonTreeString = "content://com.android.externalstorage.documents/document/primary%3APSP%2Fcrash_bad_execaddr.prx";
	static const char *downloadURIString = "content://com.android.providers.downloads.documents/document/msf%3A10000000006";

	AndroidContentURI treeURI;
	EXPECT_TRUE(treeURI.Parse(treeURIString));
	AndroidContentURI dirURI;
	EXPECT_TRUE(dirURI.Parse(directoryURIString));
	AndroidContentURI fileTreeURI;
	EXPECT_TRUE(fileTreeURI.Parse(fileTreeURIString));
	AndroidContentURI fileTreeURICopy;
	EXPECT_TRUE(fileTreeURICopy.Parse(fileTreeURIString));
	AndroidContentURI fileURI;
	EXPECT_TRUE(fileURI.Parse(fileNonTreeString));

	EXPECT_EQ_STR(fileTreeURI.GetLastPart(), std::string("Tekken 6.iso"));

	EXPECT_TRUE(treeURI.TreeContains(fileTreeURI));

	EXPECT_TRUE(fileTreeURI.CanNavigateUp());
	fileTreeURI.NavigateUp();
	EXPECT_FALSE(fileTreeURI.CanNavigateUp());

	EXPECT_EQ_STR(fileTreeURI.FilePath(), fileTreeURI.RootPath());

	EXPECT_EQ_STR(fileTreeURI.ToString(), std::string(directoryURIString));

	std::string diff;
	EXPECT_TRUE(dirURI.ComputePathTo(fileTreeURICopy, diff));
	EXPECT_EQ_STR(diff, std::string("Tekken 6.iso"));

	EXPECT_EQ_STR(fileURI.GetFileExtension(), std::string(".prx"));
	EXPECT_TRUE(fileURI.CanNavigateUp());  // Can now virtually navigate up one step from these.

	// These are annoying because they hide the actual filename, and we can't get at a parent folder.
	// Decided to handle the ':' as a directory separator for navigation purposes, which fixes the problem (though not the extension thing).
	AndroidContentURI downloadURI;
	EXPECT_TRUE(downloadURI.Parse(std::string(downloadURIString)));
	EXPECT_EQ_STR(downloadURI.GetLastPart(), std::string("10000000006"));
	EXPECT_TRUE(downloadURI.CanNavigateUp());
	EXPECT_TRUE(downloadURI.NavigateUp());
	// While this is not an openable valid content URI, we can still get something that we can concatenate a filename on top of.
	EXPECT_EQ_STR(downloadURI.ToString(), std::string("content://com.android.providers.downloads.documents/document/msf%3A"));
	EXPECT_EQ_STR(downloadURI.GetLastPart(), std::string("msf:"));
	downloadURI = downloadURI.WithComponent("myfile");
	EXPECT_EQ_STR(downloadURI.ToString(), std::string("content://com.android.providers.downloads.documents/document/msf%3Amyfile"));
	return true;
}

class UnitTestWordWrapper : public WordWrapper {
public:
	UnitTestWordWrapper(std::string_view str, float maxW, int flags)
		: WordWrapper(str, maxW, flags) {
	}

protected:
	float MeasureWidth(std::string_view str) override {
		// Simple case for unit testing.
		int w = 0;
		for (UTF8 utf(str); !utf.end(); ) {
			uint32_t c = utf.next();
			switch (c) {
			case ' ':
			case '.':
				w += 1;
				break;
			case 0x00AD:
				// No width for soft hyphens.
				break;
			default:
				w += 2;
				break;
			}
		}

		return w;
	}
};

#define EXPECT_WORDWRAP_EQ_STR(a, l, f, b) if (UnitTestWordWrapper(a, l, f).Wrapped() != b) { printf("%s: Test Fail (%d, %s)\n%s\nvs\n%s\n", __FUNCTION__, l, #f, UnitTestWordWrapper(a, l, f).Wrapped().c_str(), std::string(b).c_str()); return false; }

static bool TestWrapText() {
	// If there's enough space, it shouldn't wrap.  This is exactly enough.
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, 0, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, FLAG_WRAP_TEXT, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, FLAG_ELLIPSIZE_TEXT, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 10, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello");

	// Try a single word that doesn't fit in the space.
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, 0, "Hello");
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, FLAG_WRAP_TEXT, "Hel\nlo");
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, FLAG_ELLIPSIZE_TEXT, "H...");
	EXPECT_WORDWRAP_EQ_STR("Hello", 6, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "H...");

	// Now, multiple words.
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, 0, "Hello goodbye");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, FLAG_WRAP_TEXT, "Hello \ngoodbye");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, FLAG_ELLIPSIZE_TEXT, "Hello...");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 14, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello \ngoodbye");

	// Multiple words with something short after...
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, 0, "Hello goodbye ");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, FLAG_WRAP_TEXT, "Hello \ngoodbye \nyes");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, FLAG_ELLIPSIZE_TEXT, "Hello...");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye yes", 14, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello \ngoodbye \nyes");

	// Now, multiple words, but only the first fits.
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, 0, "Hello ");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, FLAG_WRAP_TEXT, "Hello \ngoodb\nye");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, FLAG_ELLIPSIZE_TEXT, "Hel...");
	EXPECT_WORDWRAP_EQ_STR("Hello goodbye", 10, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello \ngoo...");

	// How about the shy character?
	const std::string shyTestString = StringFromFormat("Very%c%clong", 0xC2, 0xAD);
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, 0, shyTestString);
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, FLAG_WRAP_TEXT, "Very-\nlong");
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, FLAG_ELLIPSIZE_TEXT, "Very...");
	EXPECT_WORDWRAP_EQ_STR(shyTestString.c_str(), 10, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Very-\nlong");

	// Newlines should not be removed and should influence wrapping.
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, 0, "Hello\ngoodbye ");
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, FLAG_WRAP_TEXT, "Hello\ngoodbye \nyes\nno");
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, FLAG_ELLIPSIZE_TEXT, "Hello\ngoodb...\nno");
	EXPECT_WORDWRAP_EQ_STR("Hello\ngoodbye yes\nno", 14, FLAG_WRAP_TEXT | FLAG_ELLIPSIZE_TEXT, "Hello\ngoodbye \nyes\nno");

	return true;
}

static bool TestSmallDataConvert() {
	float f[4] = { 1.0f / 255.0f, 2.0f / 255.0f, 3.0f / 255.0f, 4.0f / 255.f };
	uint32_t result = Float4ToUint8x4_NoClamp(f);
	EXPECT_EQ_HEX(result, 0x04030201);
	result = Float4ToUint8x4(f);
	EXPECT_EQ_HEX(result, 0x04030201);
	return true;
}

bool TestInputMapping() {
	InputMapping mapping;
	mapping.deviceId = DEVICE_ID_PAD_0;
	mapping.keyCode = 20;
	InputMapping mapping2;
	mapping2.deviceId = DEVICE_ID_PAD_8;
	mapping2.keyCode = 38;
	std::string cfg = mapping.ToConfigString();

	InputMapping parsedMapping = InputMapping::FromConfigString(cfg);
	EXPECT_EQ_INT(parsedMapping.deviceId, mapping.deviceId);
	EXPECT_EQ_INT(parsedMapping.keyCode, mapping.keyCode);

	using KeyMap::MultiInputMapping;
	MultiInputMapping multi(mapping);

	EXPECT_EQ_STR(multi.ToConfigString(), mapping.ToConfigString());

	multi.mappings.push_back(mapping2);
	EXPECT_FALSE(multi.EqualsSingleMapping(mapping));
	EXPECT_TRUE(multi.mappings.contains(mapping2));
	EXPECT_TRUE(multi.mappings.contains(mapping));

	std::string cfgMulti = multi.ToConfigString();

	EXPECT_EQ_STR(cfgMulti, std::string("10-20:18-38"));

	MultiInputMapping parsedMulti = MultiInputMapping::FromConfigString(cfgMulti);

	EXPECT_EQ_INT((int)parsedMulti.mappings.size(), 2);

	// OK, both single and multiple mappings parse. Let's now see if the old parsing can handle a multimapping.
	// This is a requirement for the new format.

	InputMapping parsedMultiSingle = InputMapping::FromConfigString(cfgMulti);  // yes this is an intentional mismatch
	// We should get the first mapping.
	EXPECT_TRUE(parsedMultiSingle == mapping);
	return true;
}

// Records what the ControlMapper tells us, so a test can check it.
class TestControlListener : public ControlListener {
public:
	void OnVKey(VirtKey vkey, bool down) override {
		vkeyDown[vkey] = down;
	}
	void UpdatePSPButtons(uint32_t buttonMask, uint32_t changedMask) override {
		buttons = (buttons & ~changedMask) | buttonMask;
	}
	uint32_t buttons = 0;
	std::map<VirtKey, bool> vkeyDown;
};

static bool SendKey(ControlMapper *mapper, int keyCode, bool down) {
	KeyInput key{};
	key.deviceId = DEVICE_ID_PAD_0;
	key.keyCode = (InputKeyCode)keyCode;
	key.flags = down ? KeyInputFlags::DOWN : KeyInputFlags::UP;
	return mapper->Key(key);
}

// A mapping shouldn't fire when a longer mapping sharing an input with it is held. See #20621.
bool TestComboSuppression() {
	using KeyMap::MultiInputMapping;

	InputMapping a(DEVICE_ID_PAD_0, NKCODE_BUTTON_1);
	InputMapping b(DEVICE_ID_PAD_0, NKCODE_BUTTON_2);

	KeyMap::ClearAllMappings();
	KeyMap::SetInputMapping(CTRL_CIRCLE, MultiInputMapping(a), true);
	KeyMap::SetInputMapping(CTRL_SQUARE, MultiInputMapping(b), true);
	MultiInputMapping combo(a);
	combo.mappings.push_back(b);
	KeyMap::SetInputMapping(VIRTKEY_PAUSE, combo, true);

	TestControlListener listener;
	ControlMapper mapper;
	mapper.AddListener(&listener);

	// A on its own presses Circle.
	SendKey(&mapper, NKCODE_BUTTON_1, true);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_CIRCLE), (int)CTRL_CIRCLE);
	EXPECT_FALSE(listener.vkeyDown[VIRTKEY_PAUSE]);

	// Adding B completes the combo, so Circle lets go and Square never presses.
	SendKey(&mapper, NKCODE_BUTTON_2, true);
	EXPECT_TRUE(listener.vkeyDown[VIRTKEY_PAUSE]);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_CIRCLE), 0);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_SQUARE), 0);

	// Letting go of B ends the combo, and since A is still held, Circle comes back.
	SendKey(&mapper, NKCODE_BUTTON_2, false);
	EXPECT_FALSE(listener.vkeyDown[VIRTKEY_PAUSE]);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_CIRCLE), (int)CTRL_CIRCLE);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_SQUARE), 0);

	// And releasing A leaves nothing pressed.
	SendKey(&mapper, NKCODE_BUTTON_1, false);
	EXPECT_EQ_INT((int)(listener.buttons & (CTRL_CIRCLE | CTRL_SQUARE)), 0);

	// B on its own still presses Square - suppression only applies while the combo is held.
	SendKey(&mapper, NKCODE_BUTTON_2, true);
	EXPECT_EQ_INT((int)(listener.buttons & CTRL_SQUARE), (int)CTRL_SQUARE);
	EXPECT_FALSE(listener.vkeyDown[VIRTKEY_PAUSE]);
	SendKey(&mapper, NKCODE_BUTTON_2, false);

	mapper.RemoveListener(&listener);
	KeyMap::ClearAllMappings();
	return true;
}

bool TestEscapeMenuString() {
	char c;
	std::string temp = UnescapeMenuString("&File", &c);
	EXPECT_EQ_INT((int)c, (int)'F');
	EXPECT_EQ_STR(temp, std::string("File"));
	temp = UnescapeMenuString("U&til", &c);
	EXPECT_EQ_INT((int)c, (int)'t');
	EXPECT_EQ_STR(temp, std::string("Util"));
	temp = UnescapeMenuString("Ed&it", nullptr);
	EXPECT_EQ_STR(temp, std::string("Edit"));
	temp = UnescapeMenuString("Cut && Paste", nullptr);
	EXPECT_EQ_STR(temp, std::string("Cut & Paste"));
	temp = UnescapeMenuString("&A&B", &c);
	EXPECT_EQ_STR(temp, std::string("AB"));
	EXPECT_EQ_INT((int)c, (int)'A');
	return true;
}

bool TestSubstitutions() {
	std::string output = ApplySafeSubstitutions("%3 %2 %1", "a", "b", "c");
	EXPECT_EQ_STR(output, std::string("c b a"));
	return true;
}

bool TestIniFile() {
	const std::string testLine = "adsf\\#asdf = jkl\\# # comment";
	const std::string testLine2 = "# Just a comment";

	std::string temp;
	ParsedIniLine line(testLine);
	line.Reconstruct(&temp);
	EXPECT_EQ_STR(testLine, temp);

	temp.clear();
	ParsedIniLine line2(testLine2);
	line2.Reconstruct(&temp);

	EXPECT_EQ_STR(testLine2, temp);
	return true;
}

inline u32 ReferenceRGBA5551ToRGBA8888(u16 src) {
	u8 r = Convert5To8((src >> 0) & 0x1F);
	u8 g = Convert5To8((src >> 5) & 0x1F);
	u8 b = Convert5To8((src >> 10) & 0x1F);
	u8 a = (src >> 15) & 0x1;
	a = (a) ? 0xff : 0;
	return (a << 24) | (b << 16) | (g << 8) | r;
}

inline u32 ReferenceRGB565ToRGBA8888(u16 src) {
	u8 r = Convert5To8((src >> 0) & 0x1F);
	u8 g = Convert6To8((src >> 5) & 0x3F);
	u8 b = Convert5To8((src >> 11) & 0x1F);
	u8 a = 0xFF;
	return (a << 24) | (b << 16) | (g << 8) | r;
}

bool TestColorConv() {
	// Can exhaustively test the 16->32 conversions.
	for (int i = 0; i < 65536; i++) {
		u16 col16 = i;

		u32 reference = ReferenceRGBA5551ToRGBA8888(col16);
		u32 value = RGBA5551ToRGBA8888(col16);
		EXPECT_EQ_INT(reference, value);

		reference = ReferenceRGB565ToRGBA8888(col16);
		value = RGB565ToRGBA8888(col16);
		EXPECT_EQ_INT(reference, value);
	}

	return true;
}

CharQueue GetQueue() {
	CharQueue queue(5);
	return queue;
}

static std::array<uint8_t, 82> TekkenInboxFixture() {
	// Captured regular datagram: two neutral inputs, first sequence zero, tag zero.
	std::array<uint8_t, 82> packet{};
	const uint8_t prefix[] = {0x52, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0x44, 0, 0, 0, 5, 0, 0, 0, 0x10, 0, 0, 2};
	memcpy(packet.data(), prefix, sizeof(prefix));
	packet[78] = 0xAF; packet[79] = 0xBE; packet[80] = 0xAD; packet[81] = 0xDE;
	return packet;
}

bool TestTekken6PrivateReceiveFraming() {
	using namespace Tekken6Rollback;
	const std::array<uint8_t, 138> captured{
		0x54, 0x36, 0x47, 0x50, 0x01, 0x20, 0x00, 0x00, 0x4E, 0x6F, 0xF4, 0x51, 0xCB, 0x1E, 0xE3, 0x00,
		0x02, 0x52, 0x42, 0x26, 0x61, 0x01, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x6A, 0x00, 0x00, 0x00,
		0x6A, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x5C, 0x00, 0x00, 0x00,
		0x05, 0x00, 0x00, 0x00, 0x10, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
		0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAF, 0xBE, 0xAD, 0xDE
	};
	PrivateReceiveFraming<4> receipts;
	OnlineInbox::MAC peer{2, 0, 0, 0, 0, 2};
	OnlineInbox::PrivateSession session{};
	uint32_t matchEpoch = 0;
	const auto *inner = captured.data() + 32;
	const size_t size = captured.size() - 32;
	auto resolve = [&](uint64_t epoch, int socket, const OnlineInbox::MAC &mac, uint16_t port) {
		return receipts.Resolve(epoch, socket, mac, port, inner, size, &session, &matchEpoch);
	};
	EXPECT_FALSE(resolve(1, 3, peer, 4202));
	receipts.Observe(1, 3, peer, 4202, captured.data(), captured.size());
	EXPECT_TRUE(resolve(1, 3, peer, 4202) && matchEpoch == 1);
	EXPECT_TRUE(std::equal(session.begin(), session.end(), captured.begin() + 8));
	EXPECT_FALSE(resolve(0, 3, peer, 4202));
	EXPECT_FALSE(resolve(2, 3, peer, 4202));
	EXPECT_FALSE(resolve(1, 0, peer, 4202));
	EXPECT_FALSE(resolve(1, 5, peer, 4202));
	EXPECT_FALSE(resolve(1, 2, peer, 4202));
	EXPECT_FALSE(resolve(1, 3, peer, 4203));
	auto otherPeer = peer; otherPeer[5] ^= 1;
	EXPECT_FALSE(resolve(1, 3, otherPeer, 4202));
	auto changed = captured; changed[64] ^= 1;
	EXPECT_FALSE(receipts.Resolve(1, 3, peer, 4202, changed.data() + 32, size, &session, &matchEpoch));
	EXPECT_FALSE(receipts.Resolve(1, 3, peer, 4202, inner, size + 1, &session, &matchEpoch));
	EXPECT_FALSE(receipts.Resolve(1, 3, peer, 4202, inner, size, nullptr, &matchEpoch));
	// Wrapped input faults a raw inbox; resolved private framing admits it.
	OnlineInbox inbox;
	OnlineInbox::Route route{1, 3, peer, 4202, 1};
	auto token = inbox.Start("ULUS10466", route);
	inbox.Observe(token, 1, 3, peer, 4202, captured.data(), captured.size(), 1);
	EXPECT_TRUE(inbox.Status(1).fault == OnlineInbox::Fault::Malformed);
	route.privateSession = session; route.matchEpoch = matchEpoch;
	token = inbox.Start("ULUS10466", route);
	inbox.Observe(token, 1, 3, peer, 4202, captured.data(), captured.size(), 2);
	OnlineInbox::Packet admitted;
	EXPECT_TRUE(inbox.Pop(token, 1, &admitted) && admitted.size == size);
	EXPECT_TRUE(!memcmp(admitted.bytes.data(), inner, size));
	// A later raw/invalid receive replaces the receipt; old scope cannot leak.
	receipts.Observe(1, 3, peer, 4202, inner, size);
	EXPECT_FALSE(resolve(1, 3, peer, 4202));
	for (size_t n = 0; n < captured.size(); ++n) {
		receipts.Observe(1, 3, peer, 4202, captured.data(), captured.size());
		receipts.Observe(1, 3, peer, 4202, captured.data(), n);
		EXPECT_FALSE(resolve(1, 3, peer, 4202));
	}
	receipts.Observe(1, 3, peer, 4202, nullptr, captured.size());
	EXPECT_FALSE(resolve(1, 3, peer, 4202));
	for (size_t offset : {size_t(4), size_t(8), size_t(24), size_t(28), size_t(32)}) {
		changed = captured;
		if (offset == 8) std::fill(changed.begin() + 8, changed.begin() + 24, 0);
		else changed[offset] ^= 1;
		receipts.Observe(1, 3, peer, 4202, changed.data(), changed.size());
		EXPECT_FALSE(resolve(1, 3, peer, 4202));
	}
	return true;
}

bool TestTekken6RollbackInbox() {
	using namespace Tekken6Rollback;
	using Inbox = PacketInbox<4>;
	const Inbox::Route route{1, 3, {2, 0, 0, 0, 0, 2}, 4202, 0};
	const auto wire = TekkenInboxFixture();
	{
		NativeInputWireTrace trace;
		trace.ObserveCall(false, 0, 100, 3, 0x089FF390, 276, 0x80410709, 0);
		const auto lastReceive = trace.LastLiveCalls()[1];
		trace.ObserveCall(false, 1, 200, 3, 0, 0, 0, 0);
		trace.ObserveCall(true, 2, 201, 2, 0, 0, 0, 0);
		trace.ObserveCall(true, 3, 202, 2, 0, 0, 0, 0); // Unknown kind is ignored.
		EXPECT_TRUE((trace.CallCounts() == std::array<uint64_t, 6>{0, 1, 0, 1, 1, 0}));
		EXPECT_TRUE(trace.LastLiveCalls()[1] == lastReceive && lastReceive[0] == 100 && lastReceive[4] == 0x80410709);
		EXPECT_TRUE(trace.LastLiveCalls()[0] == NativeInputWireTrace::CallRow{});
		trace.Observe(false, 123, 3, wire.data(), wire.size());
		auto row = trace.Rows()[32];
		EXPECT_TRUE(row[0] == 123 && row[1] == 2 && row[2] == 3 && row[6] == 0 && row[7] == 2);
		EXPECT_TRUE(trace.Counts()[1] == 1 && trace.Counts()[3] == 1 && trace.Counts()[5] == 1);
		for (size_t n = 0; n < wire.size(); ++n) trace.Observe(false, n, 3, wire.data(), n);
		EXPECT_TRUE(trace.Counts()[5] == 1); // Truncations cannot create input observations.
		std::vector<u8> privateWire(32 + wire.size(), 0);
		WriteWord(privateWire.data(), 0x50473654); WriteWord(privateWire.data() + 4, 0x2001);
		privateWire[8] = 1; WriteWord(privateWire.data() + 24, 7); WriteWord(privateWire.data() + 28, (u32)wire.size());
		std::copy(wire.begin(), wire.end(), privateWire.begin() + 32);
		RoundInputDatagram::Bytes outer;
		size_t outerSize = 0;
		RoundInputDatagram::Session session{1};
		EXPECT_TRUE(RoundInputDatagram::Encode(session, 9, privateWire.data(), privateWire.size(), &outer, &outerSize));
		for (uint64_t tick = 1000; tick < 1040; ++tick) trace.Observe(true, tick, 2, outer.data(), outerSize);
		const auto rows = trace.Rows();
		EXPECT_TRUE(rows[0][0] == 1008 && rows[31][0] == 1039 && rows[32] == row);
		EXPECT_TRUE(rows[0][3] == 9 && rows[0][4] == 7 && rows[0][10] == outerSize);
		EXPECT_TRUE(trace.Counts()[4] == 40 && trace.Counts()[5] == 1);
		privateWire[28] ^= 1;
		trace.Observe(true, 1040, 2, privateWire.data(), privateWire.size());
		EXPECT_TRUE(trace.Counts()[4] == 40 && trace.Rows()[0][0] == 1008);
		trace.Observe(true, 1040, 2, nullptr, 0);
		EXPECT_TRUE(trace.Counts()[4] == 40);
		trace = {};
		EXPECT_TRUE((trace.Counts() == std::array<uint64_t, 6>{} && trace.Rows()[0] == NativeInputWireTrace::Row{}));
		EXPECT_TRUE((trace.CallCounts() == std::array<uint64_t, 6>{} && trace.LastLiveCalls()[1] == NativeInputWireTrace::CallRow{}));
	}
	Inbox inbox;
	Inbox::Packet packet;
	EXPECT_TRUE(!inbox.Start("UCES00356", route));
	auto badRoute = route;
	badRoute.peer[0] = 0xFF;
	EXPECT_TRUE(!inbox.Start("ULUS10466", badRoute));
	const auto token = inbox.Start("ULUS10466", route);
	EXPECT_TRUE(token && !inbox.Start("ULUS10466", route));
	EXPECT_TRUE(inbox.CaptureToken() == token);
	// Foreign traffic, including malformed bytes, cannot fault the bound opponent.
	inbox.Observe(token, 1, 4, route.peer, route.port, nullptr, 0, 1);
	badRoute.peer[5] = 3;
	inbox.Observe(token, 1, 3, badRoute.peer, route.port, nullptr, 0, 1);
	inbox.Observe(token, 1, 3, route.peer, 4203, nullptr, 0, 1);
	EXPECT_TRUE(inbox.Status(1).active && inbox.Status(1).pending == 0);
	auto control = wire; control[16] = 1;
	inbox.Observe(token, 1, 3, route.peer, route.port, control.data(), control.size(), 122);
	EXPECT_TRUE(inbox.Status(1).active && inbox.Status(1).pending == 0);
	inbox.Observe(token, 1, 3, route.peer, route.port, wire.data(), wire.size(), 123);
	EXPECT_TRUE(inbox.Status(1).pending == 1);
	auto controlWire = wire;
	controlWire[16] = 7;
	inbox.Observe(token, 1, 3, route.peer, route.port, controlWire.data(), controlWire.size(), 124);
	Inbox::ControlPacket controlPacket;
	// Native message type 7 is not a host rollback control.
	EXPECT_TRUE(!inbox.PopControl(token, 1, &controlPacket));
	EXPECT_TRUE(inbox.Status(1).pending == 1);
	EXPECT_TRUE(!inbox.Pop(token + 1, 1, &packet));
	EXPECT_TRUE(inbox.Pop(token, 1, &packet));
	EXPECT_TRUE(packet.size == wire.size() && packet.receivedUs == 123 && memcmp(packet.bytes.data(), wire.data(), wire.size()) == 0);
	RemoteInputs<16> inputs;
	EXPECT_TRUE(inputs.Reset("ULUS10466", 0, 0, 4));
	EXPECT_TRUE(inputs.ReceivePacket(packet.bytes.data(), packet.size) == RemoteInputs<16>::ReceiveResult::Accepted);
	EXPECT_TRUE(inputs.ConfirmedEnd() == 2);
	// Queue capacity is hard, and overflow cannot leave a partial usable timeline.
	for (int i = 0; i < 5; ++i) {
		inbox.Observe(token, 1, 3, route.peer, route.port, wire.data(), wire.size(), i);
	}
	EXPECT_TRUE(!inbox.Status(1).active && inbox.Status(1).fault == Inbox::Fault::Full && !inbox.Status(1).pending);
	EXPECT_TRUE(!inbox.Pop(token, 1, &packet));
	const auto next = inbox.Start("ULUS10466", route);
	EXPECT_TRUE(next > token && !inbox.Stop(token));
	// An operation begun before rebinding cannot publish into its replacement.
	inbox.Observe(token, 1, 3, route.peer, route.port, wire.data(), wire.size(), 124);
	EXPECT_TRUE(inbox.Status(1).active && !inbox.Status(1).pending);
	auto malformed = wire;
	malformed[80] = 0;
	inbox.Observe(next, 1, 3, route.peer, route.port, malformed.data(), malformed.size(), 125);
	EXPECT_TRUE(inbox.Status(1).fault == Inbox::Fault::Malformed);
	Inbox::FailureSample failure;
	EXPECT_TRUE(!inbox.CopyFailure(next + 1, &failure) && !inbox.CopyFailure(next, nullptr));
	EXPECT_TRUE(inbox.CopyFailure(next, &failure));
	EXPECT_TRUE(!failure.inputBody && failure.observedSize == malformed.size());
	EXPECT_TRUE(failure.packet.size == malformed.size() && failure.packet.receivedUs == 125);
	EXPECT_TRUE(memcmp(failure.packet.bytes.data(), malformed.data(), malformed.size()) == 0);
	// Evidence owns its bytes and cannot be drained as confirmed input.
	malformed[0] = 0;
	EXPECT_TRUE(failure.packet.bytes[0] == wire[0] && !inbox.Pop(next, 1, &packet));
	const auto changed = inbox.Start("ULUS10466", route);
	EXPECT_TRUE(!inbox.CopyFailure(changed, &failure) && !inbox.CopyFailure(next, &failure));
	inbox.Observe(changed, 1, 3, route.peer, route.port, wire.data(), wire.size(), 126);
	EXPECT_TRUE(!inbox.Status(2).active && inbox.Status(2).fault == Inbox::Fault::SessionChanged);
	EXPECT_TRUE(!inbox.Pop(changed, 2, &packet));
	const auto wrongTag = inbox.Start("ULUS10466", route);
	malformed = wire; malformed[22] = 1;
	inbox.Observe(wrongTag, 1, 3, route.peer, route.port, malformed.data(), malformed.size(), 127);
	EXPECT_TRUE(inbox.Status(1).fault == Inbox::Fault::WrongTag);
	EXPECT_TRUE(inbox.CopyFailure(wrongTag, &failure) && failure.inputBody && failure.packet.bytes[22] == 1);
	EXPECT_TRUE(inbox.Stop(wrongTag) && !inbox.CopyFailure(wrongTag, &failure));
	const auto oversized = inbox.Start("ULUS10466", route);
	inbox.Observe(oversized, 1, 3, route.peer, route.port, wire.data(), 1025, 128);
	EXPECT_TRUE(inbox.CopyFailure(oversized, &failure) && failure.observedSize == 1025 && !failure.packet.size);
	const auto missing = inbox.Start("ULUS10466", route);
	inbox.Observe(missing, 1, 3, route.peer, route.port, nullptr, 10, 129);
	EXPECT_TRUE(inbox.CopyFailure(missing, &failure) && failure.observedSize == 10 && !failure.packet.size);
	const auto bodyFault = inbox.Start("ULUS10466", route);
	malformed = wire; malformed[23] = 9;
	inbox.Observe(bodyFault, 1, 3, route.peer, route.port, malformed.data(), malformed.size(), 130);
	EXPECT_TRUE(inbox.CopyFailure(bodyFault, &failure) && failure.inputBody);
	inbox.Reset();
	EXPECT_TRUE(!inbox.CopyFailure(bodyFault, &failure));
	EXPECT_TRUE(!inbox.CaptureToken() && !inbox.Status(1).token);
	// Matching-thread receive copies and CPU-thread draining share no borrowed data.
	const auto concurrent = inbox.Start("ULUS10466", route);
	std::atomic<bool> failed{false}, done{false};
	std::thread producer([&] {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
		for (uint64_t i = 1; i <= 256; ++i) {
			while (inbox.Status(1).pending == 4) {
				if (std::chrono::steady_clock::now() > deadline) { failed = true; done = true; return; }
				std::this_thread::yield();
			}
			inbox.Observe(concurrent, 1, 3, route.peer, route.port, wire.data(), wire.size(), i);
		}
		done = true;
	});
	uint64_t count = 0;
	while (!done || inbox.Status(1).pending) {
		if (inbox.Pop(concurrent, 1, &packet)) {
			if (packet.receivedUs != ++count) { failed = true; }
		} else { std::this_thread::yield(); }
	}
	producer.join();
	EXPECT_TRUE(!failed && count == 256 && inbox.Status(1).active);
	EXPECT_TRUE(inbox.Stop(concurrent));
	// Live V5 private-lobby traffic has a T6GP envelope at the HLE boundary.
	// The native game removes it before its regular packet parser runs.
	Inbox::Route privateRoute = route;
	privateRoute.privateSession = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
	EXPECT_TRUE(!inbox.Start("ULUS10466", privateRoute));
	privateRoute.matchEpoch = 1;
	std::array<uint8_t, 258> wrapped{};
	WriteWord(wrapped.data(), 0x50473654); WriteWord(wrapped.data() + 4, 0x2001);
	std::copy(privateRoute.privateSession.begin(), privateRoute.privateSession.end(), wrapped.begin() + 8);
	WriteWord(wrapped.data() + 24, 1); WriteWord(wrapped.data() + 28, 226);
	std::copy(wire.begin(), wire.begin() + 30, wrapped.begin() + 32);
	WriteWord(wrapped.data() + 32, 226); wrapped[44] = 212; wrapped[55] = 8;
	wrapped[254] = 0xAF; wrapped[255] = 0xBE; wrapped[256] = 0xAD; wrapped[257] = 0xDE;
	const auto privateToken = inbox.Start("ULUS10466", privateRoute);
	EXPECT_TRUE(privateToken != 0);
	RelayControlDatagram::Bytes hostControl;
	const uint8_t body[] = {1, 2, 3, 4};
	size_t hostSize = 999;
	EXPECT_TRUE(RelayControlDatagram::Encode(privateRoute.privateSession, 1, body, sizeof(body), &hostControl, &hostSize));
	EXPECT_TRUE(hostSize == RelayControlDatagram::HEADER_BYTES + sizeof(body));
	const uint8_t *decodedBody = body;
	size_t decodedSize = 999;
	EXPECT_TRUE(!RelayControlDatagram::Decode(privateRoute.privateSession, 2, hostControl.data(), hostSize, &decodedBody, &decodedSize));
	EXPECT_TRUE(decodedBody == body && decodedSize == 999);
	for (size_t size = 0; size < hostSize; ++size)
		EXPECT_TRUE(!RelayControlDatagram::Decode(privateRoute.privateSession, 1, hostControl.data(), size, &decodedBody, &decodedSize));
	EXPECT_TRUE(!RelayControlDatagram::Decode(privateRoute.privateSession, 1, hostControl.data(), hostSize + 1, &decodedBody, &decodedSize));
	EXPECT_TRUE(RelayControlDatagram::Decode(privateRoute.privateSession, 1, hostControl.data(), hostSize, &decodedBody, &decodedSize));
	EXPECT_TRUE(decodedSize == sizeof(body) && !memcmp(decodedBody, body, sizeof(body)));
	EXPECT_TRUE(RelayControlDatagram::CONTROL_PORT != 4202);
	// Native sequence numbers restart each round. A delayed old-round packet
	// must be rejected even when its sequence/tag and native body match.
	RoundInputDatagram::Session roundSession{}; roundSession[0] = 0x41;
	RoundInputDatagram::Bytes roundPacket; size_t roundSize = 0;
	EXPECT_TRUE(RoundInputDatagram::Encode(roundSession, 2, wire.data(), wire.size(), &roundPacket, &roundSize));
	const uint8_t *roundBody = nullptr; size_t roundBytes = 0;
	EXPECT_TRUE(RoundInputDatagram::Decode(roundSession, 2, roundPacket.data(), roundSize, &roundBody, &roundBytes));
	EXPECT_TRUE(roundBytes == wire.size() && memcmp(roundBody, wire.data(), wire.size()) == 0);
	EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 1, roundPacket.data(), roundSize, &roundBody, &roundBytes));
	EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 3, roundPacket.data(), roundSize, &roundBody, &roundBytes));
	auto otherRoundSession = roundSession; otherRoundSession[15] ^= 1;
	EXPECT_FALSE(RoundInputDatagram::Decode(otherRoundSession, 2, roundPacket.data(), roundSize, &roundBody, &roundBytes));
	EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 2, wire.data(), wire.size(), &roundBody, &roundBytes));
	for (size_t size = 0; size < roundSize; ++size)
		EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 2, roundPacket.data(), size, &roundBody, &roundBytes));
	EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 2, roundPacket.data(), roundSize + 1, &roundBody, &roundBytes));
	auto badRoundPacket = roundPacket; badRoundPacket[4] = 2;
	EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 2, badRoundPacket.data(), roundSize, &roundBody, &roundBytes));
	badRoundPacket = roundPacket; badRoundPacket[28] ^= 1;
	EXPECT_FALSE(RoundInputDatagram::Decode(roundSession, 2, badRoundPacket.data(), roundSize, &roundBody, &roundBytes));
	EXPECT_FALSE(RoundInputDatagram::Encode(roundSession, 0, wire.data(), wire.size(), &roundPacket, &roundSize));
	EXPECT_FALSE(RoundInputDatagram::Encode({}, 2, wire.data(), wire.size(), &roundPacket, &roundSize));
	EXPECT_FALSE(RoundInputDatagram::Encode(roundSession, 2, controlWire.data(), controlWire.size(), &roundPacket, &roundSize));
	std::vector<uint8_t> privateRound(32 + wire.size());
	WriteWord(privateRound.data(), 0x50473654); WriteWord(privateRound.data() + 4, 0x2001);
	WriteWord(privateRound.data() + 28, (uint32_t)wire.size());
	std::copy(wire.begin(), wire.end(), privateRound.begin() + 32);
	EXPECT_TRUE(RoundInputDatagram::Encode(roundSession, 2, privateRound.data(), privateRound.size(), &roundPacket, &roundSize));
	EXPECT_TRUE(RoundInputDatagram::Decode(roundSession, 2, roundPacket.data(), roundSize, &roundBody, &roundBytes));
	EXPECT_TRUE(roundBytes == privateRound.size() && memcmp(roundBody, privateRound.data(), roundBytes) == 0);
	Inbox::Route sendRoute;
	EXPECT_TRUE(!inbox.RouteForSend(token, 1, &sendRoute));
	EXPECT_TRUE(inbox.RouteForSend(privateToken, 1, &sendRoute));
	EXPECT_TRUE(sendRoute.privateSession == privateRoute.privateSession && sendRoute.socket == privateRoute.socket);
	auto wrongPeer = route.peer; wrongPeer[5] ^= 1;
	EXPECT_TRUE(!inbox.ObserveControl(privateToken, 1, wrongPeer, hostControl.data(), hostSize, 199));
	auto oldControl = hostControl; oldControl[24] = 2;
	EXPECT_TRUE(!inbox.ObserveControl(privateToken, 1, route.peer, oldControl.data(), hostSize, 199));
	oldControl = hostControl; oldControl[8] ^= 1;
	EXPECT_TRUE(!inbox.ObserveControl(privateToken, 1, route.peer, oldControl.data(), hostSize, 199));
	oldControl = hostControl; oldControl[4] = 2;
	EXPECT_TRUE(!inbox.ObserveControl(privateToken, 1, route.peer, oldControl.data(), hostSize, 199));
	EXPECT_TRUE(inbox.ObserveControl(privateToken, 1, route.peer, hostControl.data(), hostSize, 199));
	EXPECT_TRUE(inbox.Status(1).controlPending == 1 && inbox.Status(1).pending == 0 && inbox.Status(1).accepted == 0);
	EXPECT_TRUE(inbox.PopControl(privateToken, 1, &controlPacket));
	EXPECT_TRUE(controlPacket.size == sizeof(body) && !memcmp(controlPacket.bytes.data(), body, sizeof(body)) && controlPacket.receivedUs == 199);
	EXPECT_TRUE(!inbox.PopControl(privateToken, 1, &controlPacket));
	// Excess controls are dropped without damaging confirmed game inputs.
	for (int i = 0; i < 8; ++i)
		EXPECT_TRUE(inbox.ObserveControl(privateToken, 1, route.peer, hostControl.data(), hostSize, i));
	EXPECT_TRUE(!inbox.ObserveControl(privateToken, 1, route.peer, hostControl.data(), hostSize, 200));
	EXPECT_TRUE(inbox.Status(1).active && inbox.Status(1).fault == Inbox::Fault::None && inbox.Status(1).pending == 0);
	for (int i = 0; i < 8; ++i) {
		EXPECT_TRUE(inbox.PopControl(privateToken, 1, &controlPacket));
		EXPECT_TRUE(controlPacket.receivedUs == i);
	}

	auto stale = wrapped; stale[8] ^= 1;
	inbox.Observe(privateToken, 1, 3, route.peer, route.port, stale.data(), stale.size(), 200);
	stale = wrapped; stale[24] = 2;
	inbox.Observe(privateToken, 1, 3, route.peer, route.port, stale.data(), stale.size(), 201);
	EXPECT_TRUE(inbox.Status(1).active && !inbox.Status(1).accepted);
	inbox.Observe(privateToken, 1, 3, route.peer, route.port, wrapped.data(), wrapped.size(), 202);
	EXPECT_TRUE(inbox.Pop(privateToken, 1, &packet) && packet.size == 226 && packet.receivedUs == 202);
	EXPECT_TRUE(memcmp(packet.bytes.data(), wrapped.data() + 32, 226) == 0);
	EXPECT_TRUE(inputs.Reset("ULUS10466", 0, 0, 4));
	EXPECT_TRUE(inputs.ReceivePacket(packet.bytes.data(), packet.size) == RemoteInputs<16>::ReceiveResult::Accepted && inputs.ConfirmedEnd() == 8);
	stale = wrapped; stale[28] = 225;
	inbox.Observe(privateToken, 1, 3, route.peer, route.port, stale.data(), stale.size(), 203);
	EXPECT_TRUE(inbox.Status(1).fault == Inbox::Fault::Malformed && inbox.CopyFailure(privateToken, &failure));
	EXPECT_TRUE(failure.observedSize == stale.size() && failure.packet.bytes[28] == 225);
	const auto wrappedBadBody = inbox.Start("ULUS10466", privateRoute);
	stale = wrapped; stale[55] = 9;
	inbox.Observe(wrappedBadBody, 1, 3, route.peer, route.port, stale.data(), stale.size(), 204);
	EXPECT_TRUE(inbox.CopyFailure(wrappedBadBody, &failure) && failure.inputBody);
	EXPECT_TRUE(inbox.Stop(wrappedBadBody));
	// No implicit auto-detection: a raw session rejects wrapped traffic.
	const auto rawAgain = inbox.Start("ULUS10466", route);
	inbox.Observe(rawAgain, 1, 3, route.peer, route.port, wrapped.data(), wrapped.size(), 205);
	EXPECT_TRUE(inbox.Status(1).fault == Inbox::Fault::Malformed && inbox.Stop(rawAgain));
	return true;
}

bool TestAdhocControlCallbacks() {
	EXPECT_EQ_INT(IsAdhocctlInCallback(), 0);
	{
		auto first = std::unique_ptr<PSPAction>(AfterAdhocMipsCall::Create());
		EXPECT_EQ_INT(IsAdhocctlInCallback(), 1);
		{
			auto second = std::unique_ptr<PSPAction>(AfterAdhocMipsCall::Create());
			EXPECT_EQ_INT(IsAdhocctlInCallback(), 2);
		}
		EXPECT_EQ_INT(IsAdhocctlInCallback(), 1);
	}
	EXPECT_EQ_INT(IsAdhocctlInCallback(), 0);
	// Cancelling calls before HLE dispatch must release their actions too.
	const u32 args[]{0};
	hleEnqueueCall(0x08800000, 1, args, AfterAdhocMipsCall::Create());
	hleEnqueueCall(0x08800000, 1, args, AfterAdhocMipsCall::Create());
	const int queued = IsAdhocctlInCallback();
	HLEShutdown();
	EXPECT_EQ_INT(queued, 2);
	EXPECT_EQ_INT(IsAdhocctlInCallback(), 0);
	return true;
}

bool TestAdhocControlLease() {
	std::atomic<bool> attempting{false};
	bool nonblockingRejected = false, timeoutRejected = false, waitedAcquired = false, ownerTracked = false;
	std::thread worker;
	bool ownerHeld = false, recursiveHeld = false, signaled = false;
	{
		AdhocControlLease owner;
		ownerHeld = owner.Held() && !owner.Waited() && AdhocControlLease::HeldOnCurrentThread();
		{ AdhocControlLease recursive(100); recursiveHeld = recursive.Held() && !recursive.Waited(); }
		worker = std::thread([&] {
			{ AdhocControlLease probe; nonblockingRejected = !probe.Held() && !probe.Waited() && !AdhocControlLease::HeldOnCurrentThread(); }
			{ AdhocControlLease timeout(5); timeoutRejected = !timeout.Held() && timeout.Waited() && !AdhocControlLease::HeldOnCurrentThread(); }
			attempting.store(true);
			{ AdhocControlLease waited(500); waitedAcquired = waited.Held(); ownerTracked = AdhocControlLease::HeldOnCurrentThread(); }
			ownerTracked = ownerTracked && !AdhocControlLease::HeldOnCurrentThread();
		});
		const double deadline = time_now_d() + 2.0;
		while (!attempting.load() && time_now_d() < deadline) std::this_thread::yield();
		signaled = attempting.load();
		sleep_ms(20, "unit-checkpoint-contention");
	}
	worker.join();
	EXPECT_TRUE(ownerHeld && recursiveHeld && signaled);
	EXPECT_TRUE(nonblockingRejected && timeoutRejected && waitedAcquired && ownerTracked);
	EXPECT_FALSE(AdhocControlLease::HeldOnCurrentThread());
	// A waiting discovery worker gets the next outer lease. CPU recursion under
	// an already held checkpoint remains valid and cannot deadlock that worker.
	std::atomic<bool> running{true}, workerOwns{false}, releaseWorker{false};
	bool pending = false, nested = false, bargingRejected = false;
	std::thread discovery;
	{
		AdhocControlLease owner;
		EXPECT_TRUE(owner.Held());
		discovery = std::thread([&] {
			auto lock = LockAdhocControlWorker(running);
			workerOwns.store(lock.owns_lock());
			while (!releaseWorker.load()) std::this_thread::yield();
		});
		const double deadline = time_now_d() + 2.0;
		while (!GetAdhocControlWorkerWaitStats().currentUs && time_now_d() < deadline) std::this_thread::yield();
		pending = GetAdhocControlWorkerWaitStats().currentUs != 0;
		AdhocControlLease recursive;
		nested = recursive.Held();
	}
	{ AdhocControlLease barger; bargingRejected = !barger.Held(); }
	const double deadline = time_now_d() + 2.0;
	while (!workerOwns.load() && time_now_d() < deadline) std::this_thread::yield();
	const bool acquired = workerOwns.load();
	releaseWorker.store(true);
	discovery.join();
	EXPECT_TRUE(pending && nested && bargingRejected && acquired);
	EXPECT_TRUE(GetAdhocControlWorkerWaitStats().currentUs == 0);
	running.store(false);
	{ auto stopped = LockAdhocControlWorker(running); EXPECT_FALSE(stopped.owns_lock()); }
	AdhocControlLease afterCancellation;
	EXPECT_TRUE(afterCancellation.Held() && GetAdhocControlWorkerWaitStats().currentUs == 0);
	return true;
}

bool TestRelayPdpRevive() {
	// Test 75 (PC): a relay connection died silently and the PC never noticed.
	// A reset session must revive with the same identity and keep receiving,
	// on Windows too, where the native handle changes.
	using HostSocket = decltype(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
	struct Fixture {
		HostSocket listener = INVALID_SOCKET, conn = INVALID_SOCKET;
		void *handle = nullptr;
		~Fixture() {
			if (handle) pdp_delete(handle);
			for (auto s : {listener, conn}) if (s != INVALID_SOCKET) closesocket(s);
			aemu_post_office_set_pdp_revive(false);
#ifdef _WIN32
			if (network) WSACleanup();
#endif
		}
#ifdef _WIN32
		bool network = false;
#endif
	} f;
#ifdef _WIN32
	WSADATA data{};
	EXPECT_EQ_INT(WSAStartup(MAKEWORD(2, 2), &data), 0);
	f.network = true;
#endif
	auto readAll = [](HostSocket s, void *buffer, int size) {
		char *p = (char *)buffer;
		while (size > 0) { const int r = recv(s, p, size, 0); if (r <= 0) return false; p += r; size -= r; }
		return true;
	};
	auto writeAll = [](HostSocket s, const void *buffer, int size) {
		const char *p = (const char *)buffer;
		while (size > 0) { const int r = send(s, p, size, MSG_NOSIGNAL); if (r <= 0) return false; p += r; size -= r; }
		return true;
	};
	auto resetConn = [](HostSocket s) {
		linger l{1, 0};  // RST, as when the relay drops a session.
		setsockopt(s, SOL_SOCKET, SO_LINGER, (const char *)&l, sizeof(l));
		closesocket(s);
	};
	f.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(bind(f.listener, (sockaddr *)&address, sizeof(address)), 0);
	socklen_t length = sizeof(address);
	EXPECT_EQ_INT(getsockname(f.listener, (sockaddr *)&address, &length), 0);
	EXPECT_EQ_INT(listen(f.listener, 4), 0);
	aemu_post_office_init();
	aemu_post_office_set_pdp_revive(true);
	const unsigned revivesBefore = aemu_post_office_pdp_revives();
	const aemu_post_office_sock_addr server{address.sin_addr.s_addr, address.sin_port};
	const char mac[6] = {2, 4, 6, 8, 10, 12};
	int state = -1;
	f.handle = pdp_create_v4(&server, mac, 10002, &state);
	EXPECT_TRUE(state == AEMU_POSTOFFICE_CLIENT_OK && f.handle);
	aemu_postoffice_init first{};
	f.conn = accept(f.listener, nullptr, nullptr);
	EXPECT_TRUE(f.conn != INVALID_SOCKET && readAll(f.conn, &first, sizeof(first)));
	const auto *session = (const pdp_session *)f.handle;
	const int identity = session->identity;
	EXPECT_EQ_INT(identity, pdp_get_native_sock(f.handle));
	int keepalive = 0; socklen_t optionLength = sizeof(keepalive);
	EXPECT_EQ_INT(getsockopt((HostSocket)pdp_get_native_sock(f.handle), SOL_SOCKET, SO_KEEPALIVE, (char *)&keepalive, &optionLength), 0);
	EXPECT_TRUE(keepalive != 0);
#ifdef _WIN32
	// Test 76: the Windows keepalive timing was compiled out (SO_KEEPALIVE only).
	DWORD idle = 0; int idleLength = sizeof(idle);
	EXPECT_EQ_INT(getsockopt((HostSocket)pdp_get_native_sock(f.handle), IPPROTO_TCP, TCP_KEEPIDLE, (char *)&idle, &idleLength), 0);
	EXPECT_EQ_INT((int)idle, 2);
#endif
	resetConn(f.conn); f.conn = INVALID_SOCKET;
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ_INT(pdp_peek_next_size(f.handle), 0);  // Revived, nothing buffered yet.
	aemu_postoffice_init second{};
	f.conn = accept(f.listener, nullptr, nullptr);
	EXPECT_TRUE(f.conn != INVALID_SOCKET && readAll(f.conn, &second, sizeof(second)));
	EXPECT_TRUE(memcmp(&first, &second, sizeof(first)) == 0);
	EXPECT_EQ_INT(aemu_post_office_pdp_revives(), revivesBefore + 1);
	EXPECT_EQ_INT(session->identity, identity);
	EXPECT_EQ_INT(pdp_is_dead(f.handle), 0);
	aemu_postoffice_pdp header{}; memcpy(header.addr, "\x01\x02\x03\x04\x05\x06", 6); header.port = 10001; header.size = 4;
	EXPECT_TRUE(writeAll(f.conn, &header, sizeof(header)) && writeAll(f.conn, "ping", 4));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	char buffer[16]{}, from[6]{}; int bytes = sizeof(buffer), port = 0;
	EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 4 && memcmp(buffer, "ping", 4) == 0 && port == 10001);
	EXPECT_EQ_INT((int)aemu_post_office_pdp_bytes_received(f.handle), (int)(sizeof(header) + 4));

	// Test 76 (PC): the relay kept a stream open but forwarded nothing for 77 s.
	// A forced reconnect replaces it, keeps the identity and resumes delivery,
	// even after the error budget is spent.
	const HostSocket silent = f.conn;
	f.conn = INVALID_SOCKET;
	for (int i = 0; i < 3; ++i) {
		EXPECT_TRUE(aemu_post_office_pdp_force_revive(f.handle));
		aemu_postoffice_init again{};
		const HostSocket next = accept(f.listener, nullptr, nullptr);
		EXPECT_TRUE(next != INVALID_SOCKET && readAll(next, &again, sizeof(again)));
		EXPECT_TRUE(memcmp(&first, &again, sizeof(first)) == 0);
		if (f.conn != INVALID_SOCKET) closesocket(f.conn);
		f.conn = next;
	}
	closesocket(silent);
	EXPECT_EQ_INT(session->identity, identity);
	EXPECT_EQ_INT(aemu_post_office_pdp_revives(), revivesBefore + 4);
	EXPECT_TRUE(writeAll(f.conn, &header, sizeof(header)) && writeAll(f.conn, "pong", 4));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 4 && memcmp(buffer, "pong", 4) == 0);
	// v0.6: a host control datagram queued behind native datagrams (a frozen
	// game reads nothing at a round end) is taken out; natives keep their order.
	{
		auto block = [&](const char *payload, uint32_t size) {
			aemu_postoffice_pdp h{}; memcpy(h.addr, "\x01\x02\x03\x04\x05\x06", 6); h.port = 10001; h.size = size;
			return writeAll(f.conn, &h, sizeof(h)) && writeAll(f.conn, payload, (int)size);
		};
		static const char magic[4] = {'T', '6', 'R', 'C'};
		EXPECT_TRUE(block("AAAA", 4) && block("T6RCdata", 8) && block("BBBBBB", 6));
		aemu_postoffice_pdp partial{}; memcpy(partial.addr, "\x01\x02\x03\x04\x05\x06", 6); partial.port = 10001; partial.size = 10;
		EXPECT_TRUE(writeAll(f.conn, &partial, sizeof(partial)) && writeAll(f.conn, "01", 2));  // Still arriving.
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		char taken[64]{}; int takenLength = sizeof(taken), takenPort = 0;
		EXPECT_EQ_INT(aemu_post_office_pdp_take_marked(f.handle, magic, from, &takenPort, taken, &takenLength), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(takenLength == 8 && memcmp(taken, "T6RCdata", 8) == 0 && takenPort == 10001);
		takenLength = sizeof(taken);
		EXPECT_EQ_INT(aemu_post_office_pdp_take_marked(f.handle, magic, from, &takenPort, taken, &takenLength), AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK);
		bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(bytes == 4 && memcmp(buffer, "AAAA", 4) == 0);
		bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(bytes == 6 && memcmp(buffer, "BBBBBB", 6) == 0);
		EXPECT_EQ_INT(pdp_peek_next_size(f.handle), 0);  // The partial datagram is not ready.
		EXPECT_TRUE(writeAll(f.conn, "23456789", 8));
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(bytes == 10 && memcmp(buffer, "0123456789", 10) == 0);
		// The control datagram as the newest complete block (not yet counted).
		EXPECT_TRUE(block("CCCC", 4) && block("T6RC", 4));
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		takenLength = sizeof(taken);
		EXPECT_EQ_INT(aemu_post_office_pdp_take_marked(f.handle, magic, from, &takenPort, taken, &takenLength), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(takenLength == 4 && memcmp(taken, "T6RC", 4) == 0);
		EXPECT_EQ_INT(pdp_peek_next_size(f.handle), 4);
		bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(bytes == 4 && memcmp(buffer, "CCCC", 4) == 0);
		EXPECT_EQ_INT(pdp_peek_next_size(f.handle), 0);
		// Too large for the caller: nothing is taken.
		EXPECT_TRUE(block("T6RCxxxxxxxx", 12));
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		takenLength = 8;
		EXPECT_EQ_INT(aemu_post_office_pdp_take_marked(f.handle, magic, from, &takenPort, taken, &takenLength), AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC);
		EXPECT_EQ_INT(takenLength, 12);
		bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(bytes == 12 && memcmp(buffer, "T6RCxxxxxxxx", 12) == 0);
	}
	// Upload progress (Test 83): a delivered datagram is acknowledged and
	// leaves nothing in flight on this loopback stream.
	uint64_t ackedBefore = 0, ackedAfter = 0; uint32_t inflight = 1;
	EXPECT_TRUE(aemu_post_office_pdp_tx_progress(f.handle, &ackedBefore, &inflight));
	const char peerMac[6] = {9, 8, 7, 6, 5, 4};
	EXPECT_EQ_INT(pdp_send(f.handle, peerMac, 10003, "upload", 6, false), AEMU_POSTOFFICE_CLIENT_OK);
	{
		aemu_postoffice_pdp outHeader{}; char outData[6];
		EXPECT_TRUE(readAll(f.conn, &outHeader, sizeof(outHeader)) && readAll(f.conn, outData, 6) && memcmp(outData, "upload", 6) == 0);
	}
	bool drained = false;
	for (int i = 0; i < 50 && !drained; ++i) {
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		drained = aemu_post_office_pdp_tx_progress(f.handle, &ackedAfter, &inflight) && inflight == 0 &&
			ackedAfter >= ackedBefore + sizeof(aemu_postoffice_pdp) + 6;
	}
	EXPECT_TRUE(drained);
	// Never under an in-flight operation.
	auto *mutableSession = (pdp_session *)f.handle;
	mutableSession->recving = true;
	EXPECT_FALSE(aemu_post_office_pdp_force_revive(f.handle));
	mutableSession->recving = false;
	return true;
}

bool TestRollbackTimeSync() {
	using namespace Tekken6Rollback;
	const double step = 1.001 / 60.0;
	// Overlay RTT probe: 20 bytes, ping/pong with a nonzero 64-bit nonce.
	{
		PingMessage ping; ping.kind = PingMessage::PING; ping.nonce = 0x1122334455667788ULL;
		PingMessage::Packet packet;
		EXPECT_TRUE(ping.Encode(&packet));
		PingMessage decoded;
		EXPECT_TRUE(PingMessage::Decode(packet.data(), packet.size(), &decoded) && decoded.kind == PingMessage::PING && decoded.nonce == ping.nonce);
		EXPECT_FALSE(PingMessage::Decode(packet.data(), packet.size() - 1, &decoded));
		auto bad = packet; bad[5] = 3;
		EXPECT_FALSE(PingMessage::Decode(bad.data(), bad.size(), &decoded));
		ping.nonce = 0;
		EXPECT_FALSE(ping.Encode(&packet));
		EXPECT_TRUE(PingMessage::BYTES != PaceReport::BYTES);
	}
	// Speed report wire format: 24 bytes, strict, range 10..60 FPS.
	{
		PaceReport report; report.sequence = 7; report.fpsX100 = 4250;
		PaceReport::Packet packet;
		EXPECT_TRUE(report.Encode(&packet));
		PaceReport decoded;
		EXPECT_TRUE(PaceReport::Decode(packet.data(), packet.size(), &decoded) && decoded.sequence == 7 && decoded.fpsX100 == 4250);
		EXPECT_FALSE(PaceReport::Decode(packet.data(), packet.size() - 1, &decoded));
		auto bad = packet; bad[20] = 1;
		EXPECT_FALSE(PaceReport::Decode(bad.data(), bad.size(), &decoded));
		report.fpsX100 = 999;
		EXPECT_FALSE(report.Encode(&packet));
	}
	// Device speed: full speed at its pace; frames that waited for the opponent
	// (network) never lower it; a genuinely slow device reports its real FPS.
	{
		LocalPaceMeter meter; double now = 1.0;
		for (int i = 0; i < 300; ++i) { now += step; meter.OnFrame(true, now, step, false); }
		EXPECT_TRUE(meter.CapabilityFps() == LocalPaceMeter::FullSpeed);
		for (int i = 0; i < 300; ++i) { now += (i % 3 == 0) ? 0.2 : step; meter.OnFrame(true, now, step, i % 3 == 0); }
		EXPECT_TRUE(meter.CapabilityFps() == LocalPaceMeter::FullSpeed);
		for (int i = 0; i < 300; ++i) { now += 1.0 / 45.0; meter.OnFrame(true, now, step, false); }
		EXPECT_TRUE(meter.CapabilityFps() > 43.0 && meter.CapabilityFps() < 47.0);
		// Paced slower by time sync and keeping that pace: still reports full speed.
		LocalPaceMeter paced; now = 1.0;
		for (int i = 0; i < 300; ++i) { now += step * 1.3; paced.OnFrame(true, now, step * 1.3, false); }
		EXPECT_TRUE(paced.CapabilityFps() == LocalPaceMeter::FullSpeed);
		// A rollback frame (45 ms) once a second, then catch-up frames (4 ms of
		// work, no limiter wait) until the schedule is restored: full speed at
		// every report, as the frame limiter kept the device on time.
		LocalPaceMeter hitches; now = 1.0;
		double deadline = 1.0;
		bool fullSpeed = true;
		for (int i = 0; i < 600; ++i) {
			deadline += step;
			const double work = i % 60 == 30 ? 0.045 : 0.004;
			now = std::max(now + work, deadline);
			hitches.OnFrame(true, now, step, false);
			fullSpeed = fullSpeed && hitches.CapabilityFps() == LocalPaceMeter::FullSpeed;
		}
		EXPECT_TRUE(fullSpeed);
	}
	// Time sync follows the opponent's reported speed, glides, and ignores stale
	// reports; a full-speed opponent never slows this device.
	{
		PeerPaceSync sync; double now = 1.0;
		for (int i = 0; i < 120; ++i) { now += step; EXPECT_TRUE(sync.Update(now, 60.0, now, true) == 1.0); }
		for (int i = 0; i < 180; ++i) { now += step; sync.Update(now, 57.0, now, true); }
		EXPECT_TRUE(std::abs(sync.Factor() - (60.0 / 57.0)) < 0.01);
		double previous = sync.Factor();
		for (int i = 0; i < 10; ++i) { now += step; const double f = sync.Update(now, 40.0, now, true); EXPECT_TRUE(f >= previous && f - previous < 0.02); previous = f; }
		for (int i = 0; i < 300; ++i) { now += step; sync.Update(now, 30.0, now, true); }
		EXPECT_TRUE(sync.Factor() == PeerPaceSync::MaxFactor);
		// Opponent recovers: back to full speed.
		for (int i = 0; i < 300; ++i) { now += step; sync.Update(now, 60.0, now, true); }
		EXPECT_TRUE(sync.Factor() == 1.0);
		// A report older than two seconds no longer slows the game.
		const double reportAt = now;
		for (int i = 0; i < 300; ++i) { now += step; sync.Update(now, 45.0, reportAt, true); }
		EXPECT_TRUE(sync.Factor() == 1.0);
		EXPECT_TRUE(sync.Update(now, 45.0, now, false) == 1.0);
	}
	// Adaptive drawing: frames that waited for the opponent are not measured,
	// so network waits alone can never switch it on.
	{
		AdaptiveDrawThinning t; double now = 1.0;
		for (int i = 0; i < 600; ++i) { now += 0.05; EXPECT_FALSE(t.OnFrameEnd(true, now, step, true)); }
		EXPECT_EQ_INT((int)t.Activations(), 0);
		EXPECT_TRUE(t.SkippedWaitFrames() == 600);
	}
	return true;
}

// Simulated networks through the real meter, controller and higher-delay-wins
// rule, round by round (60 probe echoes per round, deterministic noise).
// v0.8 Tekken 6 LOBBY | GLOBAL chat: room detection, the two-sided handshake,
// isolation between rooms, wire compatibility and limits.
namespace {
struct ChatPlayer {
	Tekken6Chat::MAC mac{};
	std::string name;
	Tekken6Chat::RoomTracker tracker;
	Tekken6Chat::RoomChat chat;
	std::vector<std::pair<Tekken6Chat::MAC, std::vector<uint8_t>>> inbox;
	uint64_t nonces = 0;
};
// The relay: a datagram addressed to one MAC reaches only that MAC.
struct ChatRelay {
	std::vector<ChatPlayer *> players;  // Those whose app handles room chat.
	std::vector<ChatPlayer *> directory;  // Everyone on the server (names); players when empty.
	size_t delivered = 0;
	bool badRoute = false;  // A datagram offered for another socket/port than the game uses.
	ChatPlayer *Lookup(const Tekken6Chat::MAC &mac) {
		for (auto *player : directory.empty() ? players : directory) if (player->mac == mac) return player;
		return nullptr;
	}
	ChatPlayer *Find(const Tekken6Chat::MAC &mac) {
		for (auto *player : players) if (player->mac == mac) return player;
		return nullptr;
	}
	// Each player's game traffic: unicast with its partner (or nothing).
	void GameTraffic(ChatPlayer &a, ChatPlayer &b, double now) {
		a.tracker.NoteSent(b.mac, 0x1234, now); b.tracker.NoteReceived(a.mac, 3, now);
		b.tracker.NoteSent(a.mac, 0x1234, now); a.tracker.NoteReceived(b.mac, 3, now);
	}
	void Pump(double now, const std::vector<std::string> &onServer) {
		for (auto *player : players) {
			const auto room = player->tracker.Evaluate(now);
			std::string peerName;
			bool known = false;
			if (const ChatPlayer *peer = room.kind == Tekken6Chat::RoomTracker::Room::Kind::One ? Lookup(room.peer) : nullptr) {
				peerName = peer->name;
				known = std::find(onServer.begin(), onServer.end(), peer->name) != onServer.end();
			}
			player->chat.SetLocalName(player->name);
			player->chat.Update(room, known, peerName, now, 1000, (player->mac[5] * 1000ULL) + ++player->nonces);
		}
		for (int round = 0; round < 4; ++round) {
			for (auto *player : players) {
				Tekken6Chat::Wire::Bytes bytes; size_t size = 0; Tekken6Chat::MAC to; int socket = 0; uint16_t port = 0;
				while (player->chat.Next(now, &bytes, &size, &to, &socket, &port)) {
					if (socket != 3 || port != 0x1234) badRoute = true;
					if (ChatPlayer *target = Find(to)) {
						target->inbox.emplace_back(player->mac, std::vector<uint8_t>(bytes.begin(), bytes.begin() + size));
						++delivered;
					}
					player->chat.Commit(now, 1000);
				}
			}
			for (auto *player : players) {
				for (auto &entry : player->inbox) player->chat.Receive(entry.first, entry.second.data(), entry.second.size(), now, 1000);
				player->inbox.clear();
			}
		}
	}
};
bool ChatLogHas(const Tekken6Chat::RoomChat &chat, const std::string &text) {
	for (const auto &entry : chat.Log()) if (entry.text == text) return true;
	return false;
}
size_t ChatLogCount(const Tekken6Chat::RoomChat &chat, const std::string &needle) {
	size_t count = 0;
	for (const auto &entry : chat.Log()) if (entry.text.find(needle) != std::string::npos) ++count;
	return count;
}
}  // namespace

// v1.0.7: the in-memory Tekken 6 mod patch. A synthetic base/target pair stands
// in for the real executables (the real asset is self-checked by its generator).
static std::vector<uint8_t> MakeTekken6ModPatch(const std::vector<uint8_t> &base, const std::vector<uint8_t> &target,
	const std::vector<std::pair<uint32_t, uint32_t>> &runs) {
	auto put32 = [](std::string &s, uint32_t v) { for (int i = 0; i < 4; ++i) s.push_back((char)((v >> (8 * i)) & 0xFF)); };
	auto sha = [](const std::vector<uint8_t> &d) {
		std::array<uint8_t, 32> out{}; sha256_context c; sha256_starts(&c); sha256_update(&c, d.data(), (uint32_t)d.size()); sha256_finish(&c, out.data()); return out;
	};
	std::string body; put32(body, (uint32_t)runs.size());
	for (const auto &[offset, length] : runs) { put32(body, offset); put32(body, length); body.append((const char *)target.data() + offset, length); }
	std::string packed; compress_string(body, &packed);
	std::string head = "T6MD"; put32(head, 1); put32(head, (uint32_t)base.size());
	const auto baseSha = sha(base), targetSha = sha(target);
	head.append((const char *)baseSha.data(), 32); put32(head, (uint32_t)target.size()); head.append((const char *)targetSha.data(), 32);
	put32(head, (uint32_t)packed.size()); head += packed;
	return std::vector<uint8_t>(head.begin(), head.end());
}

// Update 69: version 2 with a restore section (original bytes at `restoreRuns`).
static std::vector<uint8_t> MakeTekken6ModPatchV2(const std::vector<uint8_t> &base, const std::vector<uint8_t> &target,
	const std::vector<std::pair<uint32_t, uint32_t>> &runs, const std::vector<std::pair<uint32_t, uint32_t>> &restoreRuns) {
	auto put32 = [](std::string &s, uint32_t v) { for (int i = 0; i < 4; ++i) s.push_back((char)((v >> (8 * i)) & 0xFF)); };
	std::vector<uint8_t> patch = MakeTekken6ModPatch(base, target, runs);
	patch[4] = 2;
	std::string body; put32(body, (uint32_t)restoreRuns.size());
	for (const auto &[offset, length] : restoreRuns) { put32(body, offset); put32(body, length); body.append((const char *)base.data() + offset, length); }
	std::string packed; compress_string(body, &packed);
	std::string tail; put32(tail, (uint32_t)packed.size()); tail += packed;
	patch.insert(patch.end(), tail.begin(), tail.end());
	return patch;
}

// Version 4 add-ons for already modded ISOs, on a small synthetic game: one program
// segment, file offset 0x100 at 0x08804000. Each feature has one hook word.
static bool TestTekken6ModdedIso() {
	using namespace Tekken6Mods;
	auto put32 = [](std::string &s, uint32_t v) { for (int i = 0; i < 4; ++i) s.push_back((char)((v >> (8 * i)) & 0xFF)); };
	auto get32 = [](const std::vector<uint8_t> &d, size_t at) { uint32_t v; memcpy(&v, d.data() + at, 4); return v; };
	auto set32 = [](std::vector<uint8_t> &d, size_t at, uint32_t v) { memcpy(d.data() + at, &v, 4); };
	constexpr uint32_t BASE = 0x08804000, FILE_AT = 0x100, SIZE = 0x400;
	constexpr uint32_t LOBBY = 0x08270000, SELECTOR = 0x08264000, STAGES = 0x08264400;
	auto header = [&](std::vector<uint8_t> &d, size_t at, uint32_t offset, uint32_t address, uint32_t file, uint32_t memory) {
		const uint32_t h[8] = {1, offset, address, 0x20, file, memory, 7, 16};
		memcpy(d.data() + at, h, 32);
	};
	std::vector<uint8_t> game(FILE_AT + SIZE);
	memcpy(game.data(), "\x7f" "ELF\x01\x01\x01", 7);
	set32(game, 16, 2 | 8 << 16); set32(game, 28, 52); set32(game, 40, 52 | 32 << 16); set32(game, 44, 1);
	header(game, 52, FILE_AT, BASE, SIZE, 0x8000);
	for (uint32_t i = 0; i < SIZE; i += 4) set32(game, FILE_AT + i, 0x24000000 | i);
	auto spotAt = [&](uint32_t address) { return FILE_AT + (address - BASE); };

	struct Spot { uint32_t address, flags, after; };
	auto addon = [&](std::string &body, uint32_t feature, uint32_t address, const std::vector<uint32_t> &words, const std::vector<Spot> &spots) {
		put32(body, feature); put32(body, feature == FEATURE_STAGES ? 1 : 0); put32(body, address); put32(body, (uint32_t)words.size() * 4);
		for (uint32_t w : words) put32(body, w);
		put32(body, (uint32_t)spots.size());
		for (const Spot &s : spots) { put32(body, s.address); put32(body, 4); put32(body, s.flags); put32(body, get32(game, spotAt(s.address))); put32(body, s.after); }
	};
	auto makePatch = [&](uint32_t lobbyAddress) {
		std::string body; put32(body, 3);
		addon(body, FEATURE_LOBBY, lobbyAddress, {0x11, 0x12}, {{BASE + 0x10, 0, 0x1111}});
		addon(body, FEATURE_LOBBY_SELECTOR, SELECTOR, {0x21}, {{BASE + 0x20, 0, 0x2222}, {BASE + 0x24, 2, 0x2424}});
		addon(body, FEATURE_STAGES, STAGES, {0x31}, {{BASE + 0x30, 0, 0x3333}, {BASE + 0x34, 4, get32(game, spotAt(BASE + 0x34))}, {BASE + 0x38, 1, 0x3838}});
		std::string packed; compress_string(body, &packed);
		std::vector<uint8_t> target = game; target[0x1F0] ^= 1;
		auto patch = MakeTekken6ModPatchV2(game, target, {{0x1F0, 1}}, {{0x1F0, 4}});
		patch[4] = 4;
		std::string tail; put32(tail, 0); put32(tail, (uint32_t)packed.size()); tail += packed;
		patch.insert(patch.end(), tail.begin(), tail.end());
		return patch;
	};
	auto patch = makePatch(LOBBY);
	std::vector<uint8_t> out; std::vector<Tekken6Mods::CodeBlock> code; std::string reason; uint32_t own = 99;
	// The original game still gets the full mod, exactly as before.
	std::vector<uint8_t> full = game; full[0x1F0] ^= 1;
	EXPECT_TRUE(ApplyPatch(patch.data(), patch.size(), game.data(), game.size(), &out, &reason) && out == full);

	auto add = [&](const std::vector<uint8_t> &iso, uint32_t enabled) {
		return AddToModded(patch.data(), patch.size(), enabled, iso.data(), iso.size(), &out, &code, &reason, &own);
	};
	// `iso` with these words changed, and nothing else.
	auto changed = [&](std::vector<uint8_t> iso, const std::vector<std::pair<uint32_t, uint32_t>> &words) {
		for (const auto &[at, value] : words) set32(iso, spotAt(BASE + at), value);
		return iso;
	};
	// The ISO changed something unrelated: everything is added.
	std::vector<uint8_t> iso = changed(game, {{0x80, 0xAAAA}});
	EXPECT_TRUE(add(iso, FEATURE_ALL) && own == 0);
	EXPECT_TRUE(out == changed(iso, {{0x10, 0x1111}, {0x20, 0x2222}, {0x24, 0x2424}, {0x30, 0x3333}, {0x38, 0x3838}}));
	EXPECT_TRUE(code.size() == 3 && code[0].address == LOBBY && code[0].bytes.size() == 8 && code[0].bytes[4] == 0x12 && code[2].address == STAGES);
	EXPECT_TRUE(reason.find("Added: automatic lobby, lobby selector, multiplayer stages.") != std::string::npos);

	// SOLARIS 6: its own code behind the game, its program headers at the end of the file,
	// and its own multiplayer stage selector (the watched call). The size, the headers and
	// every byte of the ISO stay; only the lobby hooks are added.
	std::vector<uint8_t> solaris = game;
	const uint32_t ownCode = (uint32_t)solaris.size();
	solaris.resize(ownCode + 0x40 + 64, 0x5A);
	header(solaris, ownCode + 0x40, FILE_AT, BASE, SIZE, 0x8000);
	header(solaris, ownCode + 0x60, ownCode, 0x08C64100, 0x40, 0x10000);
	set32(solaris, 28, ownCode + 0x40); set32(solaris, 44, 2);
	solaris = changed(solaris, {{0x34, 0xBBBB}});
	EXPECT_TRUE(add(solaris, FEATURE_ALL) && own == FEATURE_STAGES);
	EXPECT_TRUE(out == changed(solaris, {{0x10, 0x1111}, {0x20, 0x2222}, {0x24, 0x2424}}) && code.size() == 2);
	EXPECT_TRUE(reason.find("Added: automatic lobby, lobby selector.") != std::string::npos);

	// DX Tech: fixed addresses in the game's heap. The stages would move the heap, so they
	// are left out; the lobby is not affected.
	iso = changed(game, {{0x80, 0x3C0509BD}, {0x88, 0x24A54280}});  // lui a1,0x9BD; addiu a1,a1,0x4280
	EXPECT_TRUE(add(iso, FEATURE_ALL) && own == 0);
	EXPECT_TRUE(out == changed(iso, {{0x10, 0x1111}, {0x20, 0x2222}, {0x24, 0x2424}}) && code.size() == 2);
	EXPECT_TRUE(reason.find("would break its own features: multiplayer stages.") != std::string::npos);
	// Its own variables inside the program, the game's own constant and the stacks are fine.
	iso = changed(game, {{0x80, 0x3C050881}, {0x84, 0x8CA5B000}, {0x90, 0x3C02094F}, {0x94, 0x34422095}, {0xA0, 0x3C0209FF}, {0xA4, 0x8C420010}});
	EXPECT_TRUE(add(iso, FEATURE_ALL) && code.size() == 3);

	// Its own lobby stays whole; an optional spot of its own is skipped alone.
	iso = changed(game, {{0x10, 0xCCCC}, {0x38, 0xDDDD}});
	EXPECT_TRUE(add(iso, FEATURE_ALL) && own == FEATURE_LOBBY);
	EXPECT_TRUE(out == changed(iso, {{0x20, 0x2222}, {0x24, 0x2424}, {0x30, 0x3333}}) && code.size() == 2 && code[0].address == SELECTOR);
	// Switched off in the settings: not added, except what every player needs (SPOT_ALWAYS).
	EXPECT_TRUE(add(game, 0) && out == changed(game, {{0x24, 0x2424}}) && code.size() == 1);
	EXPECT_TRUE(reason.find("Added") == std::string::npos);
	// It already has all of it: kept exactly as it is.
	EXPECT_FALSE(add(changed(game, {{0x10, 1}, {0x20, 1}, {0x30, 1}}), FEATURE_ALL));
	EXPECT_TRUE(reason == KEPT_AS_IS && own == (FEATURE_LOBBY | FEATURE_LOBBY_SELECTOR | FEATURE_STAGES) && out.empty() && code.empty());
	// Damaged programs are left to the loader; damaged patches are refused.
	iso = game; set32(iso, 28, 0xFFFFFFF0);
	EXPECT_FALSE(add(iso, FEATURE_ALL) || reason != KEPT_AS_IS);
	iso = game; set32(iso, 52 + 16, 0xFFFFFFFF);
	EXPECT_FALSE(add(iso, FEATURE_ALL) || reason != KEPT_AS_IS);
	for (size_t cut = 1; cut < 60; cut += 7)
		EXPECT_FALSE(AddToModded(patch.data(), patch.size() - cut, FEATURE_ALL, game.data(), game.size(), &out, &code, &reason));
	patch = makePatch(0x08900000);  // add-on code outside system memory
	EXPECT_FALSE(add(game, FEATURE_ALL));
	patch = makePatch(LOBBY); patch[4] = 3;
	EXPECT_FALSE(add(game, FEATURE_ALL));
	return true;
}

bool TestTekken6Mods() {
	if (!TestTekken6ModdedIso()) return false;
	std::vector<uint8_t> base(8192);
	for (size_t i = 0; i < base.size(); ++i) base[i] = (uint8_t)(i * 7 + 3);
	// Hooks inside the original, plus appended mod code past its end.
	std::vector<uint8_t> target = base;
	target[100] ^= 0xFF; target[101] ^= 0x55; target[4000] = 0x08;
	target.resize(base.size() + 3000);
	for (size_t i = base.size(); i < target.size(); ++i) target[i] = (uint8_t)(i % 13 ? 0 : 0x42);
	const auto patch = MakeTekken6ModPatch(base, target, {{100, 2}, {4000, 1}, {(uint32_t)base.size(), 3000}});
	std::vector<uint8_t> out;
	std::string reason;
	EXPECT_TRUE(Tekken6Mods::ApplyPatch(patch.data(), patch.size(), base.data(), base.size(), &out, &reason));
	EXPECT_TRUE(out == target && reason.empty());
	// A decrypt buffer with slack past the ELF: only the first base-size bytes count.
	std::vector<uint8_t> slack = base; slack.resize(base.size() + 336, 0xCD);
	EXPECT_TRUE(Tekken6Mods::ApplyPatch(patch.data(), patch.size(), slack.data(), slack.size(), &out, &reason) && out == target);
	// Already modded / another release: refused, nothing applied twice.
	EXPECT_FALSE(Tekken6Mods::ApplyPatch(patch.data(), patch.size(), target.data(), target.size(), &out, &reason));
	EXPECT_TRUE(reason.find("isn't the original USA game") != std::string::npos);
	// v1.0.6.2 Enhanced Features switches (version 3): a switched-off feature puts
	// back the original bytes at its spots, only where this mod's bytes are.
	{
		auto put32 = [](std::string &s, uint32_t v) { for (int i = 0; i < 4; ++i) s.push_back((char)((v >> (8 * i)) & 0xFF)); };
		auto v3 = MakeTekken6ModPatchV2(base, target, {{100, 2}, {4000, 1}, {(uint32_t)base.size(), 3000}}, {{100, 4}, {4000, 4}});
		v3[4] = 3;
		std::string tail; put32(tail, 2);
		for (const auto &[bit, offset, length] : {std::tuple<uint32_t, uint32_t, uint32_t>{Tekken6Mods::FEATURE_LOBBY, 100, 2},
				{Tekken6Mods::FEATURE_STAGES, 4000, 1}}) {
			std::string body; put32(body, 1); put32(body, offset); put32(body, length);
			body.append((const char *)target.data() + offset, length); body.append((const char *)base.data() + offset, length);
			std::string packed; compress_string(body, &packed);
			put32(tail, bit); put32(tail, (uint32_t)packed.size()); tail += packed;
		}
		v3.insert(v3.end(), tail.begin(), tail.end());
		EXPECT_TRUE(Tekken6Mods::ApplyPatch(v3.data(), v3.size(), base.data(), base.size(), &out, &reason) && out == target);
		std::vector<uint8_t> exe = out;
		EXPECT_TRUE(Tekken6Mods::SwitchOffFeatures(v3.data(), v3.size(), Tekken6Mods::FEATURE_ALL, &exe) && exe == target);
		EXPECT_TRUE(Tekken6Mods::SwitchOffFeatures(v3.data(), v3.size(), Tekken6Mods::FEATURE_ALL & ~Tekken6Mods::FEATURE_STAGES, &exe));
		EXPECT_TRUE(exe[4000] == base[4000] && exe[100] == target[100] && exe[101] == target[101]);
		exe = out;
		EXPECT_TRUE(Tekken6Mods::SwitchOffFeatures(v3.data(), v3.size(), 0, &exe));
		EXPECT_TRUE(exe[100] == base[100] && exe[101] == base[101] && exe[4000] == base[4000] &&
			memcmp(exe.data() + base.size(), target.data() + base.size(), 3000) == 0);
		// A modded ISO's own code at a switched-off spot stays as it is.
		exe = out; exe[100] = 0x11;
		EXPECT_TRUE(Tekken6Mods::SwitchOffFeatures(v3.data(), v3.size(), 0, &exe) && exe[100] == 0x11 && exe[101] == target[101]);
		// Version 2 has no switches; a truncated section is refused.
		EXPECT_FALSE(Tekken6Mods::SwitchOffFeatures(v3.data(), v3.size() - 2, 0, &exe));
		auto v2 = v3; v2[4] = 2;
		EXPECT_FALSE(Tekken6Mods::SwitchOffFeatures(v2.data(), v2.size(), 0, &exe));
	}
	std::vector<uint8_t> changed = base; changed[5] ^= 1;
	EXPECT_FALSE(Tekken6Mods::ApplyPatch(patch.data(), patch.size(), changed.data(), changed.size(), &out, &reason));
	EXPECT_FALSE(Tekken6Mods::ApplyPatch(patch.data(), patch.size(), base.data(), base.size() - 1, &out, &reason));
	// Damaged files: truncated, wrong magic, or a run that does not rebuild the target.
	EXPECT_FALSE(Tekken6Mods::ApplyPatch(patch.data(), 40, base.data(), base.size(), &out, &reason));
	auto badMagic = patch; badMagic[0] = 'X';
	EXPECT_FALSE(Tekken6Mods::ApplyPatch(badMagic.data(), badMagic.size(), base.data(), base.size(), &out, &reason));
	const auto incomplete = MakeTekken6ModPatch(base, target, {{100, 2}, {(uint32_t)base.size(), 3000}});
	EXPECT_FALSE(Tekken6Mods::ApplyPatch(incomplete.data(), incomplete.size(), base.data(), base.size(), &out, &reason));
	EXPECT_TRUE(out.empty() && reason.find("doesn't match this game") != std::string::npos);
	// Only ULUS10466 is considered at all.
	std::vector<Tekken6Mods::CodeBlock> blocks;
	EXPECT_FALSE(Tekken6Mods::PatchBootExecutable("ULES01376", base.data(), base.size(), &out, &blocks, &reason));
	EXPECT_TRUE(reason.empty());
	Tekken6Mods::SetBootExecutableDigest(target.data(), target.size());
	const auto digest = Tekken6Mods::BootExecutableDigest();
	Tekken6Mods::SetBootExecutableDigest(base.data(), base.size());
	EXPECT_TRUE(digest != Tekken6Mods::BootExecutableDigest());
	Tekken6Mods::SetBootExecutableDigest(nullptr, 0);
	EXPECT_TRUE(Tekken6Mods::BootExecutableDigest() == (std::array<uint8_t, 32>{}));
	return true;
}

// v1.0.6.2 Report a Problem: private data is removed and the .zip is readable.
static uint32_t ReportRead32(const std::vector<uint8_t> &z, size_t at) {
	return z[at] | (z[at + 1] << 8) | (z[at + 2] << 16) | ((uint32_t)z[at + 3] << 24);
}
static uint16_t ReportRead16(const std::vector<uint8_t> &z, size_t at) {
	return (uint16_t)(z[at] | (z[at + 1] << 8));
}

bool TestRollbackReport() {
	const std::string in =
		"{\"continuousPeerIP\": 1235537008, \"frame\": 12, \"relayIp\": \"203.0.113.9\"}\n"
		"connect to 192.168.1.20:27312 ok\r\n"
		"RollbackPSPTekken v1.0.6.2 on Windows 10.0.26200\n"
		"mac 00:1A:2b:3C:4d:5E end\n"
		"C:\\Users\\Some One\\Documents\\x.txt\n"
		"\"path\": \"C:\\\\Users\\\\Some One\\\\memstick\"\n"
		"AdhocServer: Player One (MAC: 00:11:22:33:44:55 - IP: 10.0.0.5) joined ULUS10466 group X\n"
		"AdhocServer: Invalid Opcode 0x07 in Logged-In State from Nick (MAC: 00:11:22:33:44:55 - IP: 10.0.0.5)\n"
		"Peer [00:11:22:33:44:55][10.0.0.5][Nick][123]\n"
		"Received chat message hello there\n"
		"Send Chat hi to Adhoc Server\n"
		"sceNetAdhocctlGetNameByAddr - [PlayerName:Nick]\n"
		"ramDifferences address 146792268\n"
		"last line without newline";
	const std::string expected =
		"{\"continuousPeerIP\": \"\", \"frame\": 12, \"relayIp\": \"\"}\n"
		"connect to x.x.x.x:27312 ok\r\n"
		"RollbackPSPTekken v1.0.6.2 on Windows 10.0.26200\n"
		"mac xx:xx:xx:xx:xx:xx end\n"
		"C:\\Users\\<user>\\Documents\\x.txt\n"
		"\"path\": \"C:\\\\Users\\\\<user>\\\\memstick\"\n"
		"AdhocServer: <player> (MAC: xx:xx:xx:xx:xx:xx - IP: x.x.x.x) joined ULUS10466 group X\n"
		"AdhocServer: Invalid Opcode 0x07 in Logged-In State from <player> (MAC: xx:xx:xx:xx:xx:xx - IP: x.x.x.x)\n"
		"Peer [xx:xx:xx:xx:xx:xx][x.x.x.x][<player>][123]\n"
		"[chat message removed]\n"
		"[chat message removed]\n"
		"sceNetAdhocctlGetNameByAddr - [PlayerName:<player>]\n"
		"ramDifferences address 146792268\n"
		"last line without newline";
	const std::string out = RollbackReport::Sanitize(in);
	if (out != expected) {
		size_t i = 0;
		while (i < out.size() && i < expected.size() && out[i] == expected[i]) i++;
		printf("Sanitize differs at %d: got \"%s\"\n", (int)i, out.substr(i > 20 ? i - 20 : 0, 80).c_str());
	}
	EXPECT_EQ_STR(out, expected);

	// 2026-12-25: IPv6, email, unexpected packet bytes, home folders, and this player's own names anywhere.
	const std::string more =
		"peer 2001:db8:0:1:2:3:4:5 and fe80::1c2d:3 at 12:34:567 Core::Init\n"
		"mail some.one@example.com now\n"
		"\"continuousRejectedPacketHex\": \"4e69636b00ff\", \"frame\": 7\n"
		"/home/someone/psp/x.txt\n"
		"Tekken6 rollback: relay my.server.example:27312 for KING_99, not KING_990\n";
	EXPECT_EQ_STR(RollbackReport::Sanitize(more, { "my.server.example", "king_99" }), std::string(
		"peer <ipv6> and <ipv6> at 12:34:567 Core::Init\n"
		"mail <email> now\n"
		"\"continuousRejectedPacketHex\": \"\", \"frame\": 7\n"
		"/home/<user>/psp/x.txt\n"
		"Tekken6 rollback: relay <private>:27312 for <private>, not KING_990\n"));
	EXPECT_EQ_STR(RollbackReport::RollbackLogLines("Loading D:/Games/x.iso\nTekken6 rollback: relay ok\nfriend Bob joined\n"),
		std::string("Tekken6 rollback: relay ok\n"));

	// The summary: speed without the first and last seconds, and whose stops they were.
	const std::string summary = RollbackReport::MatchSummary("15:11", "{\"continuousFrame\": 300, \"error\": \"\", \"appVersion\": \"v1.0.7\","
		"\"rollbackProfile\": \"Standard\", \"peerRollbackProfile\": 2, \"netRttSmoothedMs\": 67, \"netJitterMs\": 1, \"addedInputDelayFrames\": 1,"
		"\"ggpoCorrections\": 26, \"localPerfP90WorkMs\": 21.5, \"localPerfValid\": true, \"localPerfTier\": 2, \"peerPerfValid\": true, \"peerPerfTier\": 1,"
		"\"fastCoresColumns\": \"mask,hottestThermalStatus,awakeMs\", \"fastCores\": [240, 3, 9], \"relayPdpRevives\": 1, \"spikeTimelineColumns\": \"second,liveFrames,maxDepth\","
		"\"spikeTimeline\": \"1,0,0;2,5,0;3,60,4;4,50,6;5,60,1;6,9,0;\", \"freezeWaitsColumns\": \"atSec,durationMs,side\", \"freezeWaits\": \"3,700,2;4,300,3;\"}");
	EXPECT_EQ_STR(summary, std::string(
		"15:11  300 frames, 55.0 fps, ping 67 ms (jitter 1), delay 1F, 26 rollbacks (deepest 6F)\n"
		"    app v1.0.7, profile Standard, opponent Fluidity\n"
		"    this device: SLOW (needs 21.5 ms per frame, 16.7 is the limit), opponent's device: BORDERLINE\n"
		"    ! stops: 2, 1.0 s in total, longest 700 ms: this device 0, this device's connection 1, other side or server 1, unknown 0\n"
		"    ! this device is too slow for a steady 60 fps\n"
		"    ! this phone got hot, which makes it slower\n"
		"    ! the connection to the server was rebuilt, times: 1\n"));
	EXPECT_EQ_STR(RollbackReport::MatchSummary("15:12", "{\"continuousFrame\": 0, \"phase\": \"waiting\", \"error\": \"\"}"),
		std::string("15:12  no rollback match here, state: waiting\n"));

	// The zip: two entries, one compressible, one empty; read it back.
	std::string big;
	for (int i = 0; i < 200; i++) big += "frame 1234 rollback 2\n";
	const std::vector<std::pair<std::string, std::string>> files = { {"match-reports/a.json", big}, {"info.txt", ""} };
	const std::vector<uint8_t> zip = RollbackReport::MakeZip(files, 0x5B81, 0x6000);
	EXPECT_TRUE(zip.size() > 22 && zip.size() < big.size());
	EXPECT_EQ_INT(ReportRead32(zip, 0), 0x04034b50);
	const size_t eocd = zip.size() - 22;
	EXPECT_EQ_INT(ReportRead32(zip, eocd), 0x06054b50);
	EXPECT_EQ_INT(ReportRead16(zip, eocd + 10), 2);
	const uint32_t centralSize = ReportRead32(zip, eocd + 12);
	const uint32_t centralOffset = ReportRead32(zip, eocd + 16);
	EXPECT_EQ_INT(centralOffset + centralSize, (uint32_t)eocd);
	size_t cd = centralOffset;
	for (const auto &[name, data] : files) {
		EXPECT_EQ_INT(ReportRead32(zip, cd), 0x02014b50);
		const uint16_t method = ReportRead16(zip, cd + 10);
		const uint32_t crc = ReportRead32(zip, cd + 16);
		const uint32_t packedSize = ReportRead32(zip, cd + 20);
		const uint32_t size = ReportRead32(zip, cd + 24);
		const uint16_t nameLen = ReportRead16(zip, cd + 28);
		const uint32_t local = ReportRead32(zip, cd + 42);
		EXPECT_EQ_STR(std::string((const char *)&zip[cd + 46], nameLen), name);
		EXPECT_EQ_INT(size, (uint32_t)data.size());
		EXPECT_EQ_INT(crc, (uint32_t)crc32(0, (const Bytef *)data.data(), (uInt)data.size()));
		EXPECT_EQ_INT(ReportRead32(zip, local), 0x04034b50);
		const size_t dataAt = local + 30 + ReportRead16(zip, local + 26) + ReportRead16(zip, local + 28);
		std::string unpacked;
		if (method == 0) {
			unpacked.assign(packedSize ? (const char *)&zip[dataAt] : "", packedSize);
		} else {
			EXPECT_EQ_INT(method, 8);
			unpacked.resize(size);
			z_stream zs{};
			EXPECT_EQ_INT(inflateInit2(&zs, -MAX_WBITS), Z_OK);
			zs.next_in = (Bytef *)&zip[dataAt];
			zs.avail_in = packedSize;
			zs.next_out = (Bytef *)&unpacked[0];
			zs.avail_out = (uInt)unpacked.size();
			EXPECT_EQ_INT(inflate(&zs, Z_FINISH), Z_STREAM_END);
			inflateEnd(&zs);
		}
		EXPECT_TRUE(unpacked == data);
		cd += 46 + nameLen;
	}
	return true;
}

bool TestTekken6Chat() {
	using namespace Tekken6Chat;
	// Tekken 6 only, by verified IDs.
	for (const char *id : {"ULUS10466", "ULES01376", "ULJS00224", "ULJS19054", "ULAS42214", "ULKS46235"}) EXPECT_TRUE(IsTekken6DiscID(id));
	for (const char *id : {"ULUS10084", "ULES00851", "", "ULUS1046"}) EXPECT_FALSE(IsTekken6DiscID(id));
	// GLOBAL is exactly the BTLLOBBY group (8 bytes, no terminator).
	EXPECT_TRUE(IsGlobalGroup(reinterpret_cast<const uint8_t *>("BTLLOBBY"), 8));
	EXPECT_FALSE(IsGlobalGroup(reinterpret_cast<const uint8_t *>("BTLROOM1"), 8));
	EXPECT_FALSE(IsGlobalGroup(reinterpret_cast<const uint8_t *>("BTLLOBB\0"), 8));
	EXPECT_FALSE(IsGlobalGroup(nullptr, 8));
	// LOBBY is the room group: any group but BTLLOBBY (live: "PIWKYY48").
	EXPECT_TRUE(IsRoomGroup(reinterpret_cast<const uint8_t *>("PIWKYY48"), 8));
	EXPECT_FALSE(IsRoomGroup(reinterpret_cast<const uint8_t *>("BTLLOBBY"), 8));
	EXPECT_FALSE(IsRoomGroup(reinterpret_cast<const uint8_t *>("        "), 8));
	// Text: control characters out, no split characters, limits, trimmed.
	EXPECT_EQ_STR(Sanitize("  hi\x01 there\n ", 60), std::string("hi there"));
	EXPECT_EQ_STR(Sanitize("a\tb", 60), std::string("a b"));
	EXPECT_EQ_STR(Sanitize(std::string(80, 'x'), 60), std::string(60, 'x'));
	EXPECT_EQ_STR(Sanitize(std::string(59, 'x') + "\xC3\xA9", 60), std::string(59, 'x'));  // No half of "é".
	EXPECT_EQ_STR(Sanitize("\xFF\xFEok", 60), std::string("ok"));
	EXPECT_EQ_STR(ShortName("LongNickname"), std::string("LongNick"));

	// Wire: round trip, and older builds lift it out (T6RC, size fits) but
	// reject it (version), so it never reaches their game or rollback.
	{
		Wire wire; wire.type = Wire::Type::MESSAGE; wire.senderNonce = 7; wire.receiverNonce = 9; wire.sequence = 3;
		wire.name = "Lars"; wire.text = "GG!";
		Wire::Bytes bytes; size_t size = 0;
		EXPECT_TRUE(wire.Encode(&bytes, &size));
		EXPECT_TRUE(Wire::IsChat(bytes.data(), size));
		EXPECT_TRUE(size > Tekken6Rollback::RelayControlDatagram::HEADER_BYTES);
		EXPECT_TRUE(Wire::MAX_BYTES <= Tekken6Rollback::RelayControlDatagram::HEADER_BYTES + Tekken6Rollback::RelayControlDatagram::BODY_BYTES);
		EXPECT_TRUE(Tekken6Rollback::ReadWord(bytes.data()) == 0x43523654);
		Tekken6Rollback::RelayControlDatagram::Room room{}; room[0] = 7;
		const uint8_t *body = nullptr; size_t bodySize = 0;
		EXPECT_FALSE(Tekken6Rollback::RelayControlDatagram::Decode(room, 3, bytes.data(), size, &body, &bodySize));
		Wire decoded;
		EXPECT_TRUE(Wire::Decode(bytes.data(), size, &decoded));
		EXPECT_TRUE(decoded.type == Wire::Type::MESSAGE && decoded.senderNonce == 7 && decoded.receiverNonce == 9 && decoded.sequence == 3);
		EXPECT_EQ_STR(decoded.name, std::string("Lars"));
		EXPECT_EQ_STR(decoded.text, std::string("GG!"));
		EXPECT_FALSE(Wire::Decode(bytes.data(), size - 1, &decoded));  // Size mismatch.
		auto bad = bytes; bad[4] = 1; bad[5] = bad[6] = bad[7] = 0;    // A host control, not chat.
		EXPECT_FALSE(Wire::IsChat(bad.data(), size));
		bad = bytes; bad[Wire::HEADER_BYTES] = 9;                      // Unknown type.
		EXPECT_FALSE(Wire::Decode(bad.data(), size, &decoded));
		Wire empty = wire; empty.text.clear();
		EXPECT_FALSE(empty.Encode(&bytes, &size));
		Wire tooLong = wire; tooLong.text = std::string(61, 'x');
		EXPECT_FALSE(tooLong.Encode(&bytes, &size));
		// A host control datagram is never taken for chat.
		Tekken6Rollback::RelayControlDatagram::Bytes control; size_t written = 0;
		const uint8_t ping[20] = {1};
		EXPECT_TRUE(Tekken6Rollback::RelayControlDatagram::Encode(room, 3, ping, sizeof(ping), &control, &written));
		EXPECT_FALSE(Wire::IsChat(control.data(), written));
	}

	// Room detection: lobby broadcasts never make a room; one steady two-way
	// partner does; two make it ambiguous; silence ends it.
	{
		const MAC a{{0, 1, 2, 3, 4, 1}}, b{{0, 1, 2, 3, 4, 2}};
		RoomTracker tracker;
		for (int i = 0; i < 40; ++i) tracker.NoteReceived(a, 3, i * 0.1);  // Only receiving: someone's lobby beacon.
		EXPECT_TRUE(tracker.Evaluate(4.0).kind == RoomTracker::Room::Kind::None);
		for (int i = 40; i < 60; ++i) { tracker.NoteSent(a, 0x1234, i * 0.1); tracker.NoteReceived(a, 3, i * 0.1); }
		EXPECT_TRUE(tracker.Evaluate(5.0).kind == RoomTracker::Room::Kind::None);  // Not steady for long enough yet.
		for (int i = 60; i < 80; ++i) { tracker.NoteSent(a, 0x1234, i * 0.1); tracker.NoteReceived(a, 3, i * 0.1); }
		auto room = tracker.Evaluate(7.9);
		EXPECT_TRUE(room.kind == RoomTracker::Room::Kind::One && room.peer == a && room.socket == 3 && room.port == 0x1234);
		for (int i = 80; i < 110; ++i) { tracker.NoteSent(b, 0x1234, i * 0.1); tracker.NoteReceived(b, 4, i * 0.1);
			tracker.NoteSent(a, 0x1234, i * 0.1); tracker.NoteReceived(a, 3, i * 0.1); }
		EXPECT_TRUE(tracker.Evaluate(10.9).kind == RoomTracker::Room::Kind::None);  // Split traffic: no room.
		EXPECT_TRUE(tracker.Evaluate(20.0).kind == RoomTracker::Room::Kind::None);
		EXPECT_TRUE(tracker.Stats(20.0).empty() || tracker.Stats(20.0)[0].sent == 0);
	}

	// The Battle Lobby itself (seen live): unicast to every listed player at
	// ~4-7/s each, some answering. Never a room, even with one other player.
	{
		RoomTracker tracker;
		for (int i = 0; i < 100; ++i) {
			const double t = i * 0.2;
			for (uint8_t p = 1; p <= 5; ++p) {
				const MAC peer{{0, 9, 9, 9, 9, p}};
				tracker.NoteSent(peer, 0x1234, t);
				tracker.NoteReceived(peer, 3, t + 0.05);
			}
		}
		EXPECT_TRUE(tracker.Evaluate(20.0).kind == RoomTracker::Room::Kind::None);
		RoomTracker single;
		const MAC only{{0, 9, 9, 9, 9, 7}};
		for (int i = 0; i < 140; ++i) { single.NoteSent(only, 0x1234, i / 7.0); single.NoteReceived(only, 3, i / 7.0); }
		EXPECT_TRUE(single.Evaluate(20.0).kind == RoomTracker::Room::Kind::None);
	}
	// GLOBAL bridge identity and duplicate lines.
	{
		const uint8_t real[6] = {0x50, 0x03, 0x20, 0xe6, 0xc9, 0xfb}, other[6] = {0x24, 0x60, 0xd4, 0x33, 0x27, 0x78};
		const auto bridge = BridgeMAC(real);
		EXPECT_TRUE(IsBridgeMAC(bridge.data()) && !IsBridgeMAC(real) && !IsBridgeMAC(other));
		EXPECT_TRUE(bridge != BridgeMAC(other) && bridge == BridgeMAC(real));
		EXPECT_TRUE((bridge[0] & 1) == 0);  // Unicast.
		RecentLines recent;
		EXPECT_FALSE(recent.Seen("A: hi", 0.0));
		EXPECT_TRUE(recent.Seen("A: hi", 0.5));    // Same line through the other connection.
		EXPECT_FALSE(recent.Seen("B: hi", 0.6));
		EXPECT_FALSE(recent.Seen("A: hi", 4.0));   // Said again later: shown.
	}

	// Five players on one server in BTLLOBBY: A-B in room 1, C-D in room 2,
	// E waiting. LOBBY stays inside each room; E has none.
	{
		ChatPlayer A, B, C, D, E;
		ChatPlayer *all[] = {&A, &B, &C, &D, &E};
		const char *names[] = {"PlayerA", "PlayerB", "PlayerC", "PlayerD", "PlayerE"};
		for (int i = 0; i < 5; ++i) { all[i]->mac = MAC{{0x10, 0, 0, 0, 0, (uint8_t)(i + 1)}}; all[i]->name = names[i]; }
		ChatRelay relay;
		relay.players = {&A, &B, &C, &D, &E};
		const std::vector<std::string> server = {"PlayerA", "PlayerB", "PlayerC", "PlayerD", "PlayerE"};
		double t = 0.0;
		auto run = [&](double seconds, bool room1, bool room2) {
			for (double end = t + seconds; t < end; t += 0.1) {
				if (room1) relay.GameTraffic(A, B, t);
				if (room2) relay.GameTraffic(C, D, t);
				relay.Pump(t, server);
			}
		};
		EXPECT_TRUE(E.chat.Queue("Looking for an opponent.", t) == SendResult::NO_ROOM);
		run(3.0, true, true);
		for (auto *player : {&A, &B, &C, &D}) EXPECT_TRUE(player->chat.Status(t).state == LobbyState::ACTIVE);
		EXPECT_TRUE(E.chat.Status(t).state == LobbyState::NO_ROOM);
		EXPECT_EQ_STR(A.chat.Status(t).peerName, std::string("PlayerB"));
		EXPECT_TRUE(ChatLogHas(A.chat, "PlayerB joined the room chat") && ChatLogHas(B.chat, "PlayerA joined the room chat"));
		EXPECT_TRUE(A.chat.Queue("Ready?", t) == SendResult::QUEUED);
		EXPECT_TRUE(C.chat.Queue("Rematch?", t) == SendResult::QUEUED);
		run(1.0, true, true);
		EXPECT_TRUE(B.chat.Queue("Yes!", t) == SendResult::QUEUED);
		EXPECT_TRUE(D.chat.Queue("Sure!", t) == SendResult::QUEUED);
		run(1.0, true, true);
		EXPECT_TRUE(ChatLogHas(A.chat, "PlayerA: Ready?") && ChatLogHas(A.chat, "PlayerB: Yes!"));
		EXPECT_TRUE(ChatLogHas(B.chat, "PlayerA: Ready?") && ChatLogHas(B.chat, "PlayerB: Yes!"));
		EXPECT_TRUE(ChatLogHas(C.chat, "PlayerC: Rematch?") && ChatLogHas(D.chat, "PlayerC: Rematch?") && ChatLogHas(C.chat, "PlayerD: Sure!"));
		// Nothing crossed rooms, and E saw nothing.
		EXPECT_EQ_INT((int)(ChatLogCount(A.chat, "PlayerC") + ChatLogCount(A.chat, "PlayerD") + ChatLogCount(B.chat, "Rematch")), 0);
		EXPECT_EQ_INT((int)(ChatLogCount(C.chat, "PlayerA") + ChatLogCount(D.chat, "Ready?") + ChatLogCount(D.chat, "PlayerB")), 0);
		EXPECT_TRUE(E.chat.Log().empty());
		EXPECT_FALSE(A.chat.MirrorServerChat("PlayerB", "global line", 1000));
		EXPECT_EQ_INT((int)A.chat.IncomingCount(), 1);

		// A forged message from C addressed to A (the relay would deliver it):
		// C is not A's room partner, so A drops it.
		{
			Wire forged; forged.type = Wire::Type::MESSAGE; forged.senderNonce = 1; forged.receiverNonce = 1; forged.sequence = 99;
			forged.name = "PlayerC"; forged.text = "spoof";
			Wire::Bytes bytes; size_t size = 0;
			EXPECT_TRUE(forged.Encode(&bytes, &size));
			const auto rejected = A.chat.GetStats().rejected;
			A.chat.Receive(C.mac, bytes.data(), size, t, 1000);
			EXPECT_TRUE(A.chat.GetStats().rejected == rejected + 1 && !ChatLogHas(A.chat, "PlayerC: spoof"));
			// Same with B's MAC but the wrong room nonces (a stale or guessed room).
			A.chat.Receive(B.mac, bytes.data(), size, t, 1000);
			EXPECT_FALSE(ChatLogHas(A.chat, "PlayerB: spoof"));
		}
		// Duplicate (replayed) datagram from the real partner is dropped once seen.
		{
			Tekken6Chat::Wire::Bytes bytes; size_t size = 0; MAC to; int socket = 0; uint16_t port = 0;
			EXPECT_TRUE(B.chat.Queue("once", t) == SendResult::QUEUED);
			t += 1.0;
			EXPECT_TRUE(B.chat.Next(t, &bytes, &size, &to, &socket, &port) && to == A.mac);
			B.chat.Commit(t, 1000);
			A.chat.Receive(B.mac, bytes.data(), size, t, 1000);
			A.chat.Receive(B.mac, bytes.data(), size, t, 1000);
			EXPECT_EQ_INT((int)ChatLogCount(A.chat, "PlayerB: once"), 1);

			// Room 1 ends (B leaves): after the linger A has no room and cannot
			// send. Then A joins D (D left C): a new room with new nonces, and
			// the old room's datagram is rejected there.
			run(RoomChat::LINGER_SECONDS + 4.0, false, false);
			EXPECT_TRUE(A.chat.Status(t).state == LobbyState::NO_ROOM && ChatLogHas(A.chat, "PlayerB left the room"));
			EXPECT_TRUE(A.chat.Queue("hello?", t) == SendResult::NO_ROOM);
			for (double end = t + 3.0; t < end; t += 0.1) { relay.GameTraffic(A, D, t); relay.Pump(t, server); }
			EXPECT_TRUE(A.chat.Status(t).state == LobbyState::ACTIVE && A.chat.Status(t).peerName == "PlayerD");
			EXPECT_TRUE(D.chat.Status(t).state == LobbyState::ACTIVE && D.chat.Status(t).peerName == "PlayerA");
			EXPECT_FALSE(relay.badRoute);
			EXPECT_TRUE(C.chat.Status(t).state == LobbyState::NO_ROOM && B.chat.Status(t).state == LobbyState::NO_ROOM);
			const auto before = ChatLogCount(A.chat, "once");
			A.chat.Receive(B.mac, bytes.data(), size, t, 1000);
			EXPECT_EQ_INT((int)ChatLogCount(A.chat, "once"), (int)before);
			EXPECT_TRUE(A.chat.Queue("New room", t) == SendResult::QUEUED);
			for (double end = t + 1.0; t < end; t += 0.1) { relay.GameTraffic(A, D, t); relay.Pump(t, server); }
			EXPECT_TRUE(ChatLogHas(D.chat, "PlayerA: New room") && !ChatLogHas(B.chat, "PlayerA: New room") && !ChatLogHas(C.chat, "PlayerA: New room"));
		}
	}

	// A partner who is not in this server's player list is no room, and a
	// partner on an older version never answers: UNSUPPORTED, nothing sendable.
	{
		ChatPlayer A, B;
		A.mac = MAC{{0x20, 0, 0, 0, 0, 1}}; A.name = "A1"; B.mac = MAC{{0x20, 0, 0, 0, 0, 2}}; B.name = "B1";
		ChatRelay relay; relay.players = {&A, &B};
		double t = 0.0;
		for (; t < 3.0; t += 0.1) { relay.GameTraffic(A, B, t); relay.Pump(t, {}); }
		EXPECT_TRUE(A.chat.Status(t).state == LobbyState::NO_ROOM);
		ChatRelay oneSided; oneSided.players = {&A}; oneSided.directory = {&A, &B};  // B's app ignores room chat.
		for (; t < 20.0; t += 0.1) { oneSided.GameTraffic(A, B, t); oneSided.Pump(t, {"B1"}); }
		EXPECT_TRUE(A.chat.Status(t).state == LobbyState::UNSUPPORTED && !A.chat.CanSend());
		EXPECT_TRUE(A.chat.Queue("hi", t) == SendResult::NOT_READY);
		// Their server (GLOBAL) chat shows in LOBBY, tagged; other players' does not.
		EXPECT_TRUE(A.chat.MirrorServerChat("B1", "gg wp", 1000));
		EXPECT_FALSE(A.chat.MirrorServerChat("Someone", "hello all", 1000));
		EXPECT_TRUE(ChatLogHas(A.chat, "B1: gg wp  [GLOBAL]") && ChatLogCount(A.chat, "hello all") == 0);
		// Handshakes back off to one every 3 s: a handful, not a flood.
		EXPECT_TRUE(A.chat.GetStats().hellosSent >= 5 && A.chat.GetStats().hellosSent <= 12);
	}

	// Spam limits: outgoing at most 5 per 10 s and 0.75 s apart; incoming
	// bursts beyond 8 per 5 s are dropped.
	{
		RateLimiter limiter(5, 10.0, 0.75);
		EXPECT_TRUE(limiter.Allow(0.0));
		EXPECT_FALSE(limiter.Allow(0.5));
		int allowed = 1;
		for (double t = 1.0; t < 9.0; t += 1.0) allowed += limiter.Allow(t) ? 1 : 0;
		EXPECT_EQ_INT(allowed, 5);
		EXPECT_TRUE(limiter.Allow(10.5));

		ChatPlayer A, B;
		A.mac = MAC{{0x30, 0, 0, 0, 0, 1}}; A.name = "A2"; B.mac = MAC{{0x30, 0, 0, 0, 0, 2}}; B.name = "B2";
		ChatRelay relay; relay.players = {&A, &B};
		double t = 0.0;
		for (; t < 3.0; t += 0.1) { relay.GameTraffic(A, B, t); relay.Pump(t, {"A2", "B2"}); }
		EXPECT_TRUE(A.chat.CanSend() && B.chat.CanSend());
		EXPECT_TRUE(A.chat.Queue("1", t) == SendResult::QUEUED);
		EXPECT_TRUE(A.chat.Queue("2", t) == SendResult::RATE_LIMITED);
		EXPECT_TRUE(A.chat.Queue("   ", t + 2.0) == SendResult::EMPTY);
		// A modified sender that ignores its own limit: the receiver still caps it.
		std::vector<std::vector<uint8_t>> flood;
		Tekken6Chat::Wire::Bytes bytes; size_t size = 0; MAC to; int socket = 0; uint16_t port = 0;
		EXPECT_TRUE(A.chat.Next(t, &bytes, &size, &to, &socket, &port));
		Wire first; EXPECT_TRUE(Wire::Decode(bytes.data(), size, &first));
		for (uint32_t i = 0; i < 20; ++i) {
			Wire spam = first; spam.sequence = 100 + i; spam.text = "spam" + std::to_string(i);
			EXPECT_TRUE(spam.Encode(&bytes, &size));
			B.chat.Receive(A.mac, bytes.data(), size, t, 1000);
		}
		EXPECT_EQ_INT((int)ChatLogCount(B.chat, "A2: spam"), 8);
		EXPECT_TRUE(B.chat.GetStats().rateLimited >= 12);
	}
	return true;
}

// Update checker: versions, GitHub release parsing, asset choice, checksums,
// the 24 hour automatic check and safe package paths.
bool TestRollbackUpdate() {
	using namespace RollbackUpdate;
	std::vector<int> parts;
	EXPECT_TRUE(ParseVersion("v0.10.0", &parts));
	EXPECT_EQ_INT(parts.size(), 3);
	EXPECT_EQ_INT(parts[1], 10);
	EXPECT_TRUE(ParseVersion("0.9", &parts));
	EXPECT_TRUE(ParseVersion("V1.2.3.4", &parts));
	EXPECT_TRUE(ParseVersion("v0.10.0-beta", &parts));
	EXPECT_EQ_INT(parts.size(), 3);
	EXPECT_FALSE(ParseVersion("", &parts));
	EXPECT_FALSE(ParseVersion("latest", &parts));
	EXPECT_FALSE(ParseVersion("v.1", &parts));
	EXPECT_FALSE(ParseVersion("v1.2.3.4.5", &parts));
	// 0.10 is newer than 0.9 (numbers, not text).
	EXPECT_TRUE(IsNewer("v0.10.0", "v0.9"));
	EXPECT_FALSE(IsNewer("v0.9", "v0.10.0"));
	EXPECT_FALSE(IsNewer("v0.9.0", "v0.9"));
	EXPECT_FALSE(IsNewer("v0.10.0", "v0.10.0"));
	EXPECT_TRUE(IsNewer("v1.0", "v0.99.9"));
	EXPECT_FALSE(IsNewer("garbage", "v0.9"));
	EXPECT_FALSE(IsNewer("v0.10.0", "garbage"));

	const std::string hexA(64, 'a'), hexB(64, 'b');
	const std::string json = std::string("{\"tag_name\":\"v0.10.0\",\"name\":\"RollbackPSPTekken v0.10.0\",\"draft\":false,\"prerelease\":false,"
		"\"body\":\"## Changes\\r\\n- **Update checker**\\r\\n* `Ping` label\",\"assets\":["
		"{\"name\":\"RollbackPSPTekken.v0.10.0.Windows.debug.zip\",\"browser_download_url\":\"https://x/d.zip\",\"size\":5},"
		"{\"name\":\"RollbackPSPTekken.v0.10.0.Windows.zip\",\"browser_download_url\":\"https://x/w.zip\",\"size\":1234,\"digest\":\"sha256:") + hexA + "\"},"
		"{\"name\":\"RollbackPSPTekken.v0.10.0.Android.apk\",\"browser_download_url\":\"https://x/a.apk\",\"size\":99,\"digest\":\"SHA256:" + std::string(64, 'B') + "\"},"
		"{\"name\":\"SHA256SUMS.txt\",\"browser_download_url\":\"https://x/s.txt\",\"size\":10}]}";
	Release release;
	std::string error;
	EXPECT_TRUE(ParseRelease(json, &release, &error));
	EXPECT_EQ_STR(release.tag, std::string("v0.10.0"));
	EXPECT_EQ_INT(release.assets.size(), 4);
	const Asset *windows = SelectAsset(release, Platform::Windows);
	const Asset *android = SelectAsset(release, Platform::Android);
	EXPECT_TRUE(windows && android);
	EXPECT_EQ_STR(windows->url, std::string("https://x/w.zip"));  // Not the debug zip.
	EXPECT_EQ_INT(windows->size, 1234);
	EXPECT_EQ_STR(windows->sha256, hexA);
	EXPECT_EQ_STR(android->sha256, hexB);  // Lowercased.
	const Asset *sums = SelectChecksumAsset(release);
	EXPECT_TRUE(sums && sums->name == "SHA256SUMS.txt");
	EXPECT_EQ_STR(NotesToPlainText(release.notes), std::string("Changes\n- Update checker\n- Ping label"));
	EXPECT_FALSE(ParseRelease("{\"name\":\"no tag\"}", &release, &error));
	EXPECT_FALSE(ParseRelease("not json", &release, &error));
	std::string digest;
	EXPECT_FALSE(ParseDigest("sha1:" + hexA, &digest));
	EXPECT_FALSE(ParseDigest("sha256:" + hexA.substr(1), &digest));
	EXPECT_FALSE(ParseDigest("sha256:" + std::string(63, 'a') + "g", &digest));

	std::string found;
	const std::string list = hexA + "  RollbackPSPTekken.v0.10.0.Windows.zip\r\n" + hexB + " *RollbackPSPTekken.v0.10.0.Android.apk\n";
	EXPECT_TRUE(FindChecksum(list, "RollbackPSPTekken.v0.10.0.Android.apk", &found));
	EXPECT_EQ_STR(found, hexB);
	EXPECT_TRUE(FindChecksum(list, "RollbackPSPTekken.v0.10.0.Windows.zip", &found));
	EXPECT_EQ_STR(found, hexA);
	EXPECT_FALSE(FindChecksum(list, "Other.zip", &found));
	EXPECT_FALSE(FindChecksum(list, "RollbackPSPTekken.v0.10.0.Windows", &found));

	// At most once per 24 hours; a clock moved back allows a check.
	const int64_t day = AUTO_CHECK_INTERVAL_SECONDS;
	EXPECT_TRUE(AutoCheckDue(1000000, 0));
	EXPECT_FALSE(AutoCheckDue(1000000 + day - 1, 1000000));
	EXPECT_TRUE(AutoCheckDue(1000000 + day, 1000000));
	EXPECT_TRUE(AutoCheckDue(999, 1000000));

	// Package paths: the top folder is stripped; anything escaping it is refused.
	const std::vector<std::string> entries = {"RollbackPSPTekken v0.10.0/RollbackPSPTekken v0.10.0.exe",
		"RollbackPSPTekken v0.10.0/assets/compat.ini", "RollbackPSPTekken v0.10.0/README.txt"};
	const std::string top = PackageTopFolder(entries);
	EXPECT_EQ_STR(top, std::string("RollbackPSPTekken v0.10.0"));
	EXPECT_EQ_STR(PackageTopFolder({"a.exe", "assets/x"}), std::string(""));
	EXPECT_EQ_STR(PackageTopFolder({"a/x", "b/y"}), std::string(""));
	std::string relative;
	EXPECT_TRUE(SafePackagePath(entries[1], top, &relative));
	EXPECT_EQ_STR(relative, std::string("assets/compat.ini"));
	EXPECT_TRUE(SafePackagePath("RollbackPSPTekken v0.10.0\\assets\\x.ttf", top, &relative));
	EXPECT_EQ_STR(relative, std::string("assets/x.ttf"));
	EXPECT_FALSE(SafePackagePath("RollbackPSPTekken v0.10.0/../evil.exe", top, &relative));
	EXPECT_FALSE(SafePackagePath("Other/file.txt", top, &relative));
	EXPECT_FALSE(SafePackagePath("/abs/file", "", &relative));
	EXPECT_FALSE(SafePackagePath("C:/Windows/file", "", &relative));
	EXPECT_FALSE(SafePackagePath("dir/", "", &relative));
	EXPECT_FALSE(SafePackagePath("a/./b", "", &relative));
	EXPECT_TRUE(SafePackagePath("assets/a.ini", "", &relative));
	EXPECT_TRUE(IsAppExecutable("RollbackPSPTekken v0.10.0.exe"));
	EXPECT_FALSE(IsAppExecutable("assets/RollbackPSPTekken.exe"));
	EXPECT_FALSE(IsAppExecutable("other.exe"));
	// User data is never written by an update.
	EXPECT_TRUE(IsProtectedPackagePath("memstick/PSP/SAVEDATA/x.bin"));
	EXPECT_TRUE(IsProtectedPackagePath("Memstick"));
	EXPECT_TRUE(IsProtectedPackagePath("installed.txt"));
	EXPECT_FALSE(IsProtectedPackagePath("assets/compat.ini"));

	const uint8_t digestBytes[32] = {0x00, 0x01, 0xab, 0xff};
	EXPECT_EQ_STR(HexDigest(digestBytes).substr(0, 8), std::string("0001abff"));
	return true;
}

// Cheaper rollback safety copy: one merged pass restores the root and saves
// only the differing RAM blocks; completing the head rebuilds the old RAM.
bool TestRollbackHeadDelta() {
	using namespace RollbackHeadDelta;
	for (size_t bytes : {size_t(BLOCK_BYTES * 64), size_t(BLOCK_BYTES * 64 + 1000), size_t(100)}) {
		std::vector<uint8_t> root(bytes), guest(bytes), original, head(bytes, 0xCD);
		uint32_t seed = 12345;
		auto next = [&]() { seed = seed * 1103515245u + 12345u; return (uint8_t)(seed >> 16); };
		for (auto &b : root) b = next();
		guest = root;
		// Differences in a few blocks only, including the first and the last.
		const size_t blocks = BlockCount(bytes);
		for (size_t block : {size_t(0), blocks / 2, blocks - 1}) {
			const size_t at = std::min(bytes - 1, block * BLOCK_BYTES + 7);
			guest[at] ^= 0x5A;
		}
		original = guest;
		std::vector<uint8_t> saved(blocks, 0xFF);
		// Two disjoint ranges, as two threads would run them.
		size_t rewritten = RestoreBlocks(guest.data(), root.data(), head.data(), saved.data(), bytes, 0, blocks / 2);
		rewritten += RestoreBlocks(guest.data(), root.data(), head.data(), saved.data(), bytes, blocks / 2, blocks);
		EXPECT_TRUE(guest == root);
		EXPECT_EQ_INT((int)rewritten, blocks >= 3 ? 3 : 1);
		size_t marked = 0;
		for (uint8_t m : saved) marked += m;
		EXPECT_EQ_INT((int)marked, (int)rewritten);
		Complete(head.data(), root.data(), saved.data(), bytes);
		EXPECT_TRUE(head == original);
	}
	// Nothing differs: nothing rewritten, and the completed head is the root.
	{
		std::vector<uint8_t> root(BLOCK_BYTES * 8, 7), guest = root, head(root.size(), 0);
		std::vector<uint8_t> saved(BlockCount(root.size()), 1);
		EXPECT_EQ_INT((int)RestoreBlocks(guest.data(), root.data(), head.data(), saved.data(), root.size(), 0, saved.size()), 0);
		Complete(head.data(), root.data(), saved.data(), root.size());
		EXPECT_TRUE(head == root && guest == root);
	}
	return true;
}

bool TestRollbackDelaySimulation() {
	using namespace Tekken6Rollback;
	using P = RollbackProfile;
	struct Condition { const char *name; double jitter; int spikeEvery; double spikeMs; int lossPercent; };
	const Condition conditions[] = {
		{"stable", 2.0, 0, 0.0, 0},
		{"high jitter", 40.0, 0, 0.0, 0},
		{"ping spikes", 2.0, 15, 250.0, 0},
		{"packet loss", 2.0, 0, 0.0, 30},
	};
	const double latencies[] = {20, 50, 100, 150, 200};
	const P profiles[] = {P::RESPONSE, P::STANDARD, P::FLUIDITY};
	printf("Rollback profile simulation (delay per round, rounds 1-6; R/S/F):\n");
	for (const auto &condition : conditions) {
		for (double latency : latencies) {
			std::array<std::array<int, 6>, 3> delays{};
			uint32_t seed = 12345u + (uint32_t)latency;
			NetConditionMeter meter;
			for (int round = 0; round < 6; ++round) {
				// Probes measured during the round before this offer (none before round 1).
				if (round > 0) {
					for (int i = 0; i < 60; ++i) {
						seed = seed * 1664525u + 1013904223u;
						const double noise = ((double)(seed >> 8) / (double)(1u << 24) * 2.0 - 1.0) * condition.jitter;
						seed = seed * 1664525u + 1013904223u;
						if ((int)((seed >> 8) % 100) < condition.lossPercent) continue;  // Lost probe: no sample.
						double rtt = std::max(1.0, latency + noise);
						if (condition.spikeEvery && i % condition.spikeEvery == condition.spikeEvery - 1) rtt += condition.spikeMs;
						meter.AddRtt(rtt);
					}
				}
				for (int p = 0; p < 3; ++p) {
					DelayControllerInputs in;
					in.profile = profiles[p];
					in.netValid = meter.Valid();
					in.rttMs = meter.RttFor(profiles[p]); in.jitterMs = meter.JitterFor(profiles[p]);
					in.maxFrames = MAX_AUTO_DELAY_FRAMES;
					in.previousDelay = round > 0 ? delays[p][round - 1] : 0;
					delays[p][round] = RecommendRelayDelayFrames(in);
				}
			}
			printf("  %-11s %3.0fms:", condition.name, latency);
			for (int p = 0; p < 3; ++p) {
				printf(" %c", "RSF"[p]);
				for (int round = 0; round < 6; ++round) printf("%d", delays[p][round]);
			}
			printf("\n");
			for (int round = 0; round < 6; ++round) {
				// Profiles keep their order, and each recommendation is in range.
				// (Response counts jitter, Standard only the ping, so not on a very uneven link.)
				if (condition.jitter <= 2.0) EXPECT_TRUE(delays[0][round] <= delays[1][round]);
				EXPECT_TRUE(delays[1][round] <= delays[2][round]);
				for (int p = 0; p < 3; ++p) EXPECT_TRUE(delays[p][round] >= 1 && delays[p][round] <= 4);
				// Fluidity never drops more than one frame per round.
				if (round > 0) EXPECT_TRUE(delays[2][round] >= delays[2][round - 1] - 1);
			}
			// Stable connections settle: rounds 3-6 use one delay.
			if (condition.jitter <= 2.0 && !condition.spikeEvery) {
				for (int p = 0; p < 3; ++p)
					for (int round = 3; round < 6; ++round) EXPECT_EQ_INT(delays[p][round], delays[p][2]);
			}
			// Response and Standard: spikes do not change the delay at all.
			if (condition.spikeEvery)
				for (int p = 0; p < 2; ++p)
					for (int round = 2; round < 6; ++round) EXPECT_EQ_INT(delays[p][round], delays[p][1]);
			// Both players agree: every pairing applies the larger recommendation.
			for (int a = 0; a < 3; ++a)
				for (int b = 0; b < 3; ++b)
					EXPECT_EQ_INT(std::max(delays[a][5], delays[b][5]), std::max(delays[b][5], delays[a][5]));
		}
	}
	{
		// The Samsung's unstable session (2026-12-23, 4104): about 57 ms with long bad
		// spells. Its delay went 1F, 2F, 1F, 2F, 1F, 2F between rounds.
		auto choose = [](P profile, const NetConditionMeter &meter, int previous, uint64_t waitMs) {
			DelayControllerInputs in;
			in.profile = profile; in.netValid = true; in.maxFrames = MAX_AUTO_DELAY_FRAMES;
			in.rttMs = meter.RttFor(profile); in.jitterMs = meter.JitterFor(profile);
			in.lagValid = true; in.lag = {2700, 300, 1200, waitMs, previous}; in.previousDelay = previous;
			return RecommendRelayDelayFrames(in);
		};
		int old = 1;
		bool oldChanged = false;
		for (int badSeconds : {14, 0, 15, 2, 14, 6}) {  // At the end of the round.
			NetConditionMeter meter;
			for (int s = 0; s < 45; ++s) meter.AddRtt(s >= 45 - badSeconds ? 260.0 + 9 * (s % 5) : 55.0 + s % 5);
			for (P profile : {P::RESPONSE, P::STANDARD}) EXPECT_EQ_INT(choose(profile, meter, 1, badSeconds * 300), 1);
			DelayControllerInputs in;
			in.profile = P::RESPONSE; in.netValid = true; in.maxFrames = 4;
			in.rttMs = meter.RttMs(); in.jitterMs = badSeconds > 10 ? 77.5 : meter.JitterMs();  // As measured then.
			const int now = RecommendRelayDelayFrames(in);
			oldChanged |= now != old; old = now;
		}
		EXPECT_TRUE(oldChanged);  // The old numbers do swing.
		// A connection that stays worse does count, and a better one counts at once.
		NetConditionMeter worse;
		for (int s = 0; s < 60; ++s) worse.AddRtt(s < 20 ? 60.0 : 150.0);
		EXPECT_EQ_INT(choose(P::STANDARD, worse, 1, 0), 3);
		for (int s = 0; s < 32; ++s) worse.AddRtt(60.0);
		EXPECT_EQ_INT(choose(P::STANDARD, worse, 3, 0), 1);
		EXPECT_EQ_INT(choose(P::RESPONSE, worse, 2, 0), 1);
		// Too few samples (round 1's test): the plain median, as before.
		NetConditionMeter fresh;
		for (double ms : {100.0, 104.0, 109.0}) fresh.AddRtt(ms);
		EXPECT_TRUE(fresh.RttFor(P::STANDARD) == fresh.RttMs() && fresh.JitterFor(P::STANDARD) == fresh.JitterMs());
	}
	// A disconnection with a new opponent (or 2 minutes of silence) resets the
	// meter: the next match starts again from each profile's starting point.
	{
		NetConditionMeter meter;
		for (int i = 0; i < 10; ++i) meter.AddRtt(200);
		meter.Reset();
		DelayControllerInputs in;
		in.netValid = meter.Valid(); in.maxFrames = 4;
		in.profile = P::STANDARD; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
	}
	return true;
}

bool TestRollbackProfiles() {
	using namespace Tekken6Rollback;
	using P = RollbackProfile;
	auto recommend = [](P profile, double rtt, double jitter, int maxFrames = MAX_AUTO_DELAY_FRAMES, int previous = 0) {
		DelayControllerInputs in;
		in.profile = profile; in.netValid = true; in.rttMs = rtt; in.jitterMs = jitter;
		in.maxFrames = maxFrames; in.previousDelay = previous;
		return RecommendRelayDelayFrames(in);
	};
	// Simulated stable latencies (no jitter): Response < Standard < Fluidity.
	// Rollback absorbs the rest: Standard one frame (cap 3F), Response two
	// (cap 2F); Fluidity is the old Standard (cap 4F).
	struct Row { double rtt; int response, standard, fluidity; };
	const Row rows[] = {
		{20, 1, 1, 1},    // 0.6F one way. 0F is not possible (native path minimum 1F).
		{50, 1, 1, 1},    // 1.5F.
		{100, 1, 1, 3},   // 3.0F.
		{101, 1, 2, 3},
		{150, 2, 3, 4},   // 4.5F.
		{200, 2, 3, 4},   // 6.0F (profile caps).
		{201, 2, 4, 4},
	};
	for (const auto &row : rows) {
		EXPECT_EQ_INT(recommend(P::RESPONSE, row.rtt, 0), row.response);
		EXPECT_EQ_INT(recommend(P::STANDARD, row.rtt, 0), row.standard);
		EXPECT_EQ_INT(recommend(P::FLUIDITY, row.rtt, 0), row.fluidity);
		EXPECT_TRUE(recommend(P::RESPONSE, row.rtt, 0) <= recommend(P::STANDARD, row.rtt, 0));
		EXPECT_TRUE(recommend(P::STANDARD, row.rtt, 0) <= recommend(P::FLUIDITY, row.rtt, 0));
	}
	// An opponent that has not announced 4F support caps every profile at 3F.
	EXPECT_EQ_INT(recommend(P::FLUIDITY, 100, 0, LEGACY_MAX_DELAY_FRAMES), 3);
	EXPECT_EQ_INT(recommend(P::STANDARD, 200, 0, LEGACY_MAX_DELAY_FRAMES), 3);
	// v1.0.6.2: Ultra Low-Latency no longer caps the delay; a v1.0.6.1 opponent
	// with it on still announces 2F, and the lower limit wins.
	EXPECT_EQ_INT(LocalMaxDelayFrames(P::RESPONSE), 4);
	EXPECT_EQ_INT(LocalMaxDelayFrames(P::STANDARD), 5);
	EXPECT_EQ_INT(LocalMaxDelayFrames(P::FLUIDITY), 12);
	EXPECT_EQ_INT(AgreedMaxDelayFrames(12, true, 4), 4);    // The opponent is not on Fluidity.
	EXPECT_EQ_INT(AgreedMaxDelayFrames(4, true, 12), 4);    // This side is not.
	EXPECT_EQ_INT(AgreedMaxDelayFrames(12, true, 12), 12);
	EXPECT_EQ_INT(AgreedMaxDelayFrames(12, false, 0), 3);
	EXPECT_EQ_INT(AgreedMaxDelayFrames(4, true, 4), 4);
	EXPECT_EQ_INT(AgreedMaxDelayFrames(4, false, 0), 3);  // older opponent
	EXPECT_EQ_INT(AgreedMaxDelayFrames(2, true, 4), 2);   // this side has ULL
	EXPECT_EQ_INT(AgreedMaxDelayFrames(4, true, 2), 2);   // the opponent has ULL
	EXPECT_EQ_INT(AgreedMaxDelayFrames(2, false, 0), 2);
	EXPECT_EQ_INT(AgreedMaxDelayFrames(4, true, 0), 3);   // invalid announcement ignored
	EXPECT_EQ_INT(recommend(P::FLUIDITY, 200, 30, 2), 2);
	EXPECT_EQ_INT(recommend(P::STANDARD, 250, 0, 2), 2);
	{
		// Freezes alone cannot push past the 2F limit, and only count on Fluidity.
		DelayControllerInputs in;
		in.profile = P::FLUIDITY; in.maxFrames = 2;
		in.lagValid = true; in.lag.frames = 3600; in.lag.delayFrames = 2;
		in.lag.waitSleepMs = 5000; in.lag.corrections = 60;
		in.previousDelay = 2;
		EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 2);
		in.profile = P::STANDARD; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
	}
	// High jitter raises the delay (one-way latency plus jitter allowance).
	EXPECT_EQ_INT(recommend(P::STANDARD, 100, 0), 1);
	EXPECT_EQ_INT(recommend(P::STANDARD, 100, 20), 1);  // Standard: the ping alone.
	EXPECT_EQ_INT(recommend(P::FLUIDITY, 100, 20), 4);
	EXPECT_EQ_INT(recommend(P::RESPONSE, 50, 25), 1);  // 25 + 25 ms = 3F one way.
	EXPECT_EQ_INT(recommend(P::STANDARD, 50, 25), 1);
	// No measurement yet (first round): each profile's starting point.
	{
		DelayControllerInputs in;
		in.maxFrames = MAX_AUTO_DELAY_FRAMES;
		in.profile = P::RESPONSE; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
		in.profile = P::STANDARD; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
		in.profile = P::FLUIDITY; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 2);
	}
	// An improved connection lowers the delay at once; Fluidity one frame per round.
	EXPECT_EQ_INT(recommend(P::STANDARD, 50, 0, 4, 3), 1);
	EXPECT_EQ_INT(recommend(P::FLUIDITY, 50, 0, 4, 3), 2);
	EXPECT_EQ_INT(recommend(P::STANDARD, 50, 0, 4, 2), 1);
	// Near a boundary it stays (no oscillation): 95 ms at previous 2F.
	EXPECT_EQ_INT(recommend(P::STANDARD, 95, 0, 4, 2), 2);
	EXPECT_EQ_INT(recommend(P::STANDARD, 95, 0, 4, 0), 1);
	EXPECT_EQ_INT(recommend(P::STANDARD, 85, 0, 4, 2), 1);
	// A worse connection raises it at once.
	EXPECT_EQ_INT(recommend(P::STANDARD, 150, 0, 4, 1), 3);
	EXPECT_EQ_INT(recommend(P::STANDARD, 200, 0, 4, 1), 3);
	// The previous round's real rollbacks also count, on Fluidity only.
	{
		DelayControllerInputs in;
		in.netValid = true; in.rttMs = 20; in.maxFrames = 4;
		in.lagValid = true; in.lag = {3600, 300, 1650, 0, 1};  // ~5.5F late, 300 rollbacks/min.
		in.profile = P::RESPONSE; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
		in.profile = P::STANDARD; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
		in.profile = P::FLUIDITY; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 4);
		in.lag = {2051, 8, 15, 39, 1};  // Quiet round: the network decides.
		in.profile = P::STANDARD; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
	}
	// Fluidity: a round that kept waiting for the opponent's inputs (Samsung
	// 2026-11-09 round 21: ~5.4 s of waits a minute at 2F) goes up one frame.
	// Response and Standard do not: one frame covers 16.7 ms of a stop, but delays
	// every press (2026-12-24: 16 stops averaged 337 ms).
	{
		DelayControllerInputs in;
		in.netValid = true; in.rttMs = 50; in.maxFrames = 4;
		in.lagValid = true; in.lag = {4680, 24, 91, 7050, 2};
		in.profile = P::FLUIDITY; EXPECT_TRUE(RecommendRelayDelayFrames(in) >= 3);
		in.lag = {4680, 24, 91, 7050, 3};
		in.profile = P::FLUIDITY; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 4);
		in.profile = P::STANDARD; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
		in.profile = P::RESPONSE; EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
	}
	// Smoothed RTT/jitter: a single spike barely moves the choice.
	{
		NetConditionMeter meter;
		for (int i = 0; i < 4; ++i) meter.AddRtt(100);
		EXPECT_FALSE(meter.Valid());
		meter.AddRtt(100);
		EXPECT_TRUE(meter.Valid());
		EXPECT_TRUE(std::fabs(meter.RttMs() - 100.0) < 0.01 && meter.JitterMs() < 0.01);
		meter.AddRtt(300);  // Sudden spike: ignored by the median.
		EXPECT_TRUE(std::fabs(meter.RttMs() - 100.0) < 0.01 && meter.JitterMs() < 0.01);
		EXPECT_EQ_INT(recommend(P::STANDARD, meter.RttMs(), meter.JitterMs()), 1);
		// Sustained instability does count: half the samples 60 ms late.
		{
			NetConditionMeter unstable;
			for (int i = 0; i < 20; ++i) unstable.AddRtt(i % 2 ? 160 : 100);
			EXPECT_TRUE(unstable.JitterMs() >= 29.0);
			// Standard follows the ping alone; Fluidity adds the jitter.
			EXPECT_EQ_INT(recommend(P::STANDARD, unstable.RttMs(), unstable.JitterMs()), 2);  // 130 ms
			EXPECT_EQ_INT(recommend(P::FLUIDITY, unstable.RttMs(), unstable.JitterMs()), 4);
		}
		meter.AddRtt(100); meter.AddRtt(100); meter.AddRtt(100); meter.AddRtt(100);
		EXPECT_TRUE(meter.RttMs() < 115.0);
		meter.AddRtt(-1); meter.AddRtt(5000);  // Malformed samples are ignored.
		EXPECT_EQ_INT((int)meter.Samples(), 10);
	}
	// Negotiation, every profile pair at ~100 ms: both apply the larger proposal
	// through the real relay start offers, and each keeps its own profile.
	{
		using namespace GGPORollback;
		const P profiles[] = {P::RESPONSE, P::STANDARD, P::FLUIDITY};
		for (P left : profiles) {
			for (P right : profiles) {
				const int l = recommend(left, 100, 0), r = recommend(right, 100, 0);
				RelayStartOffer a;
				a.room[0] = 1; a.nonce[0] = 2; a.profile[0] = 3; a.epoch = 4; a.sequence = 500; a.slot = 1; a.startLeadFrames = 60;
				auto b = a; b.nonce[0] = 5; b.sequence = 507; b.slot = 2;
				a.delayFrames = (uint8_t)l; b.delayFrames = (uint8_t)r;
				RelayStartup x(a, 100), y(b, 100);
				RelayStartOffer::Packet ap, bp;
				EXPECT_TRUE(x.LocalOffer(&ap) && y.LocalOffer(&bp));
				EXPECT_TRUE(x.ReceiveOffer(bp.data(), bp.size(), 101) && y.ReceiveOffer(ap.data(), ap.size(), 101));
				DelayStartPlan px, py;
				EXPECT_TRUE(x.Plan(&px) && y.Plan(&py) && px == py);
				EXPECT_EQ_INT(px.delayFrames, std::max(l, r));
			}
		}
		// Response (1F) vs Fluidity (3F): both run 3F.
		EXPECT_EQ_INT(std::max(recommend(P::RESPONSE, 100, 0), recommend(P::FLUIDITY, 100, 0)), 3);
	}
	// Capability message: 28 bytes, strict, distinct from the other controls.
	{
		DelayCapabilityMessage message; message.profile = 2;
		DelayCapabilityMessage::Packet packet;
		EXPECT_TRUE(message.Encode(&packet));
		EXPECT_EQ_INT((int)packet.size(), 28);
		DelayCapabilityMessage decoded;
		EXPECT_TRUE(DelayCapabilityMessage::Decode(packet.data(), packet.size(), &decoded) &&
			decoded.maxDelayFrames == MAX_AUTO_DELAY_FRAMES && decoded.profile == 2);
		auto bad = packet; bad[20] = 1;
		EXPECT_FALSE(DelayCapabilityMessage::Decode(bad.data(), bad.size(), &decoded));
		bad = packet; bad[6] = 3;
		EXPECT_FALSE(DelayCapabilityMessage::Decode(bad.data(), bad.size(), &decoded));
		bad = packet; bad[5] = 0;
		EXPECT_FALSE(DelayCapabilityMessage::Decode(bad.data(), bad.size(), &decoded));
		EXPECT_FALSE(DelayCapabilityMessage::Decode(packet.data(), 27, &decoded));
		const size_t others[] = {PingMessage::BYTES, PaceReport::BYTES, GGPORollback::RelayStartOffer::BYTES, 40, 96, 116, 144};
		for (size_t size : others) EXPECT_TRUE(size != DelayCapabilityMessage::BYTES);
	}
	// 4F is enabled with a 4F-capable opponent.
	EXPECT_EQ_INT(ENABLED_MAX_DELAY_FRAMES, 4);
	EXPECT_EQ_INT(recommend(P::FLUIDITY, 200, 0, ENABLED_MAX_DELAY_FRAMES), 4);
	// 4F through the complete relay round start (offers, held cut, readiness
	// handshake, GGPO config) on both sides: delay 4 with a 4-frame prediction
	// window keeps the 8-update native budget. Also with the higher-wins mix.
	{
		using namespace GGPORollback;
		for (int leftDelay : {4, 2}) {
			RelayStartOffer a;
			a.room[0] = 1; a.nonce[0] = 2; a.profile[0] = 3; a.epoch = 4; a.sequence = 500; a.slot = 1; a.startLeadFrames = 60;
			auto b = a; b.nonce[0] = 5; b.sequence = 507; b.slot = 2;
			a.delayFrames = (uint8_t)leftDelay; b.delayFrames = 4;
			RelayStartup left(a, 100), right(b, 100);
			RelayStartOffer::Packet ap, bp;
			EXPECT_TRUE(left.LocalOffer(&ap) && right.LocalOffer(&bp));
			EXPECT_TRUE(left.ReceiveOffer(bp.data(), bp.size(), 101) && right.ReceiveOffer(ap.data(), ap.size(), 101));
			DelayStartPlan plan;
			EXPECT_TRUE(left.Plan(&plan) && plan.delayFrames == 4 && plan.firstSequence == 567);
			std::array<Inputs, 2> samples{};
			samples[0][0][0] = 1; samples[1][1][0] = 2;
			const auto checkpoint = RelayInputSceneCheckpoint(567, {568, 568, 88, 88}, samples);
			EXPECT_TRUE(left.AtSequence(567, 102) == RelayStartup::Cut::Hold && right.AtSequence(567, 102) == RelayStartup::Cut::Hold);
			EXPECT_TRUE(left.Hold(567, checkpoint, 102) && right.Hold(567, checkpoint, 102));
			RelayHandshakeMessage::Packet lr, rr;
			EXPECT_TRUE(left.LocalReady(&lr, 103) && left.ReadySent(lr, 103));
			EXPECT_TRUE(right.ReceiveReady(lr.data(), lr.size(), 104));
			EXPECT_TRUE(right.LocalReady(&rr, 104) && right.ReadySent(rr, 104));
			EXPECT_TRUE(left.ReceiveReady(rr.data(), rr.size(), 105));
			EXPECT_TRUE(left.LocalReady(&lr, 105) && left.ReadySent(lr, 105));
			EXPECT_TRUE(right.ReceiveReady(lr.data(), lr.size(), 106));
			GGPORollback::Config lc{"unchanged", 1, 1, 0, 0}, rc{"unchanged", 1, 1, 0, 0};
			EXPECT_TRUE(left.ConfigAtHold(567, 106, &lc) && right.ConfigAtHold(567, 106, &rc));
			EXPECT_TRUE(lc.localDelayFrames == 4 && rc.localDelayFrames == 4);
			EXPECT_TRUE(lc.predictionFrames == 4 && rc.predictionFrames == 4);
			EXPECT_TRUE(lc.localSlot == 1 && rc.localSlot == 2 && lc.firstSequence == 567 && rc.firstSequence == 567);
		}
	}
	// Profile names and the saved-value mapping (invalid falls back to Standard).
	EXPECT_TRUE(ToRollbackProfile(1) == P::RESPONSE && ToRollbackProfile(2) == P::FLUIDITY);
	EXPECT_TRUE(ToRollbackProfile(0) == P::STANDARD && ToRollbackProfile(7) == P::STANDARD && ToRollbackProfile(-1) == P::STANDARD);
	// Statistics row: real values, "--" when missing.
	{
		RollbackMetrics::Snapshot snapshot;
		snapshot.active = true; snapshot.pingMs = 100; snapshot.delayFrames = 3; snapshot.rollbackFrames = 2;
		snapshot.profile = 2; snapshot.recommendedDelayFrames = 4; snapshot.jitterMs = 9; snapshot.correctionsPerMinute = 12;
		EXPECT_EQ_STR(RollbackMetrics::Format(snapshot),
			std::string("Ping: 100ms   Delay Frames: 3f   Rollback Frames: 2f   Jitter: 9ms"));
		// A slow device changes only the color of the text, never the words.
		auto slow = snapshot;
		slow.transport = RollbackMetrics::Transport::TCP;
		slow.perfStatus = RollbackMetrics::PerfStatus::BOTH_SLOW;
		EXPECT_EQ_STR(RollbackMetrics::Format(slow),
			std::string("Ping: 100ms (TCP)   Delay Frames: 3f   Rollback Frames: 2f   Jitter: 9ms"));
		RollbackMetrics::Snapshot empty; empty.active = true;
		EXPECT_EQ_STR(RollbackMetrics::Format(empty),
			std::string("Ping: --   Delay Frames: --   Rollback Frames: 0f   Jitter: --"));
		RollbackMetrics::Snapshot inactive;
		EXPECT_TRUE(RollbackMetrics::Format(inactive).empty());
	}
	// Live store: profile/recommendation published per session; completed
	// rollbacks are counted per minute.
	{
		RollbackMetrics metrics;
		const auto session = metrics.BeginSession(0x1234);
		EXPECT_TRUE(session != 0);
		EXPECT_TRUE(metrics.SetGameplayActive(session, true));
		EXPECT_TRUE(metrics.RecordPeerPacket(session, 0x1234));
		EXPECT_TRUE(metrics.SetDelayController(session, 1, 2));
		EXPECT_FALSE(metrics.SetDelayController(session, 3, 2));
		EXPECT_FALSE(metrics.SetDelayController(session + 1, 1, 2));
		EXPECT_TRUE(metrics.RecordCompletedCorrection(session, 10, 13, 3));
		EXPECT_TRUE(metrics.RecordCompletedCorrection(session, 20, 22, 2));
		const auto read = metrics.Read();
		EXPECT_TRUE(read.active && read.profile == 1 && read.recommendedDelayFrames == 2u && read.correctionsPerMinute == 2);
		EXPECT_FALSE(read.jitterMs.has_value());  // No RTT yet, so no jitter shown.
	}
	return true;
}

bool TestRelayHybridDelay() {
	using namespace GGPORollback;
	// Offers carry each side's proposal; both apply the larger one.
	RelayStartOffer a;
	a.room[0] = 1; a.nonce[0] = 2; a.profile[0] = 3; a.epoch = 4; a.sequence = 500; a.slot = 1; a.startLeadFrames = 60;
	auto b = a; b.nonce[0] = 5; b.sequence = 507; b.slot = 2;
	a.delayFrames = 1; b.delayFrames = 3;
	RelayStartup left(a, 100), right(b, 100);
	RelayStartOffer::Packet ap, bp;
	EXPECT_TRUE(left.LocalOffer(&ap) && right.LocalOffer(&bp));
	EXPECT_TRUE(ap[6] == 1 && bp[6] == 3);
	RelayStartOffer decoded;
	EXPECT_TRUE(RelayStartOffer::Decode(bp.data(), bp.size(), &decoded) && decoded.delayFrames == 3);
	for (uint8_t bad : {uint8_t(0), uint8_t(13), uint8_t(255)}) {
		auto wrong = bp; wrong[6] = bad;
		EXPECT_FALSE(RelayStartOffer::Decode(wrong.data(), wrong.size(), &decoded));
	}
	{
		// v0.4: 4F is a valid offer (sent only to opponents that announced it).
		auto four = bp; four[6] = 4;
		EXPECT_TRUE(RelayStartOffer::Decode(four.data(), four.size(), &decoded) && decoded.delayFrames == 4);
		// Up to 12F when both sides are on Fluidity at very high ping.
		four[6] = 12;
		EXPECT_TRUE(RelayStartOffer::Decode(four.data(), four.size(), &decoded) && decoded.delayFrames == 12);
	}
	auto tooLarge = a; tooLarge.delayFrames = 13;
	RelayStartOffer::Packet unused;
	EXPECT_FALSE(tooLarge.Encode(&unused));
	EXPECT_TRUE(left.ReceiveOffer(bp.data(), bp.size(), 101));
	EXPECT_TRUE(right.ReceiveOffer(ap.data(), ap.size(), 101));
	DelayStartPlan x, y;
	EXPECT_TRUE(left.Plan(&x) && right.Plan(&y) && x == y);
	EXPECT_EQ_INT(x.delayFrames, 3);
	// An older build always offers 1; two such offers still agree on 1.
	{
		auto c = a, d = b; d.delayFrames = 1;
		RelayStartup l(c, 100), r(d, 100);
		RelayStartOffer::Packet cp, dp;
		EXPECT_TRUE(l.LocalOffer(&cp) && r.LocalOffer(&dp) && l.ReceiveOffer(dp.data(), dp.size(), 101) && r.ReceiveOffer(cp.data(), cp.size(), 101));
		DelayStartPlan p1, p2;
		EXPECT_TRUE(l.Plan(&p1) && r.Plan(&p2) && p1 == p2 && p1.delayFrames == 1);
	}
	// Proposal from the previous round (real numbers from the logs).
	using Tekken6Rollback::RoundLagSample;
	using Tekken6Rollback::ProposeRelayDelayFrames;
	EXPECT_EQ_INT(ProposeRelayDelayFrames(RoundLagSample{}), 1);                    // No data.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({2051, 8, 15, 39, 1}), 1);               // Samsung T83 round 4: quiet.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({3828, 436, 2122, 916, 1}), 2);          // Samsung T83 round 1: ~4.9F late.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({3623, 408, 1527, 0, 1}), 2);            // PC T81: ~3.7F late.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({3600, 300, 1650, 0, 1}), 3);            // ~5.5F late.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({3600, 30, 60, 5000, 1}), 3);            // Freezes piling up.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({3600, 300, 750, 0, 2}), 2);             // At 2F, 2.5F left: stays 2F.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({3600, 300, 450, 0, 2}), 1);             // At 2F, 1.5F left: back to 1F.
	EXPECT_EQ_INT(ProposeRelayDelayFrames({300, 300, 1800, 0, 1}), 1);             // Too short to judge.
	return true;
}

bool TestAdaptiveDrawThinning() {
	using Thinning = Tekken6Rollback::AdaptiveDrawThinning;
	const double step = 1.001 / 60.0;
	// Full speed: never thins.
	{
		Thinning t; double now = 1.0;
		for (int i = 0; i < 600; ++i) { now += step; EXPECT_FALSE(t.OnFrameEnd(true, now, step)); }
		EXPECT_EQ_INT((int)t.Activations(), 0);
	}
	// Isolated long frames (a network wait, a correction) do not trigger it.
	{
		Thinning t; double now = 1.0;
		for (int i = 0; i < 600; ++i) { now += (i % 10 == 0) ? 0.3 : step; EXPECT_FALSE(t.OnFrameEnd(true, now, step)); }
		EXPECT_EQ_INT((int)t.Activations(), 0);
	}
	// A slightly slow device starts at the lightest level: one frame in four,
	// and stays there once it keeps up.
	{
		Thinning t; double now = 1.0;
		for (int i = 0; i < Thinning::Window; ++i) { now += 1.0 / 40.0; t.OnFrameEnd(true, now, step); }
		EXPECT_EQ_INT(t.Level(), 1);
		int dropped = 0;
		for (int i = 0; i < 40; ++i) { now += step; if (t.OnFrameEnd(true, now, step)) ++dropped; }
		EXPECT_EQ_INT(dropped, 10);
		EXPECT_EQ_INT(t.Level(), 1);
		EXPECT_TRUE(t.ThinnedFrames() >= 10);
	}
	// A device still behind steps up one level at a time (never counting thinned frames
	// in its own escalation window), up to MaxLevel (1 in 3).
	{
		Thinning t; double now = 1.0;
		for (int i = 0; i < Thinning::Window; ++i) { now += 0.04; t.OnFrameEnd(true, now, step); }
		EXPECT_EQ_INT(t.Level(), 1);
		for (int level = 2; level <= Thinning::MaxLevel; ++level) {
			// Feed enough frames so Window unthinned frames accumulate despite 1-in-4 drops.
			for (int i = 0; i < Thinning::Window * 2 && t.Level() < level; ++i) { now += 0.04; t.OnFrameEnd(true, now, step); }
			EXPECT_EQ_INT(t.Level(), level);
		}
		// One full unthinned window at MaxLevel (68 frames = 45 unthinned, 2.72s < 3.0s hold) must not exceed MaxLevel.
		for (int i = 0; i < 68; ++i) { now += 0.04; t.OnFrameEnd(true, now, step); }
		EXPECT_EQ_INT(t.Level(), Thinning::MaxLevel);
		EXPECT_EQ_INT((int)t.Escalations(), Thinning::MaxLevel - 1);
		int dropped = 0;
		for (int i = 0; i < 30; ++i) { now += step; if (t.OnFrameEnd(true, now, step)) ++dropped; }
		EXPECT_EQ_INT(dropped, 10);
	}
	// After a step down, a device still too slow is back up within RelapseWindow frames
	// and waits twice as long before trying again.
	{
		Thinning t; double now = 1.0;
		for (int i = 0; i < Thinning::Window; ++i) { now += 1.0 / 40.0; t.OnFrameEnd(true, now, step); }
		EXPECT_EQ_INT(t.Level(), 1);
		for (int i = 0; i < 400 && t.Level() == 1; ++i) { now += step; t.OnFrameEnd(true, now, step); }
		EXPECT_EQ_INT(t.Level(), 0);
		int frames = 0;
		while (t.Level() == 0 && frames < Thinning::Window) { now += 1.0 / 40.0; t.OnFrameEnd(true, now, step); ++frames; }
		EXPECT_EQ_INT(t.Level(), 1);
		EXPECT_TRUE(frames <= Thinning::RelapseWindow);
		EXPECT_EQ_INT((int)(t.HoldSeconds() * 10), 60);
		EXPECT_EQ_INT((int)t.Activations(), 2);
	}
	// Leaving the live fight (or a replay) stops it at once.
	{
		Thinning t; double now = 1.0;
		for (int i = 0; i < Thinning::Window + 1; ++i) { now += 1.0 / 40.0; t.OnFrameEnd(true, now, step); }
		EXPECT_TRUE(t.Active());
		now += step;
		EXPECT_FALSE(t.OnFrameEnd(false, now, step));
		EXPECT_FALSE(t.Active());
	}
	// NEON: Network-stalled wall clock (35 ms/frame) with fast clean CPU work (5.5 ms)
	// must NEVER trigger draw thinning; genuine CPU overload (21 ms, p90 > 18 ms) must.
	{
		Thinning fastOnHighPing; double now = 1.0;
		for (int i = 0; i < 300; ++i) { now += 0.035; EXPECT_FALSE(fastOnHighPing.OnFrameEnd(true, now, step, false, 5.5)); }
		EXPECT_EQ_INT((int)fastOnHighPing.Activations(), 0);
		EXPECT_EQ_INT((int)fastOnHighPing.ThinnedFrames(), 0);

		Thinning slowCpu; now = 1.0;
		for (int i = 0; i < Thinning::Window; ++i) { now += 0.021; slowCpu.OnFrameEnd(true, now, step, false, 21.0); }
		EXPECT_EQ_INT(slowCpu.Level(), 1);
	}
	return true;
}

bool TestRelaySendStallWatchdog() {
	Tekken6Rollback::RelaySendStallWatchdog watch;
	// Healthy: acknowledgements keep arriving while waiting.
	for (int i = 0; i <= 20; ++i) EXPECT_FALSE(watch.Observe(50, true, 1000u + 100u * i, 280, 0.1 * i));
	// Nothing in flight: never a stall, however long the wait.
	EXPECT_FALSE(watch.Observe(50, true, 3000, 0, 9.0));
	// Unknown (no OS support): never kicks.
	Tekken6Rollback::RelaySendStallWatchdog unknown;
	for (int i = 0; i < 100; ++i) EXPECT_FALSE(unknown.Observe(7, false, 0, 0, 0.1 * i));
	// Stuck: data in flight, acknowledged count frozen from t=10.
	Tekken6Rollback::RelaySendStallWatchdog stuck;
	EXPECT_FALSE(stuck.Observe(60, true, 5000, 560, 10.0));
	EXPECT_FALSE(stuck.Observe(60, true, 5000, 840, 10.9));
	EXPECT_TRUE(stuck.Observe(60, true, 5000, 840, 11.0));
	stuck.Kicked(11.0, true);
	// The new connection restarts its count; spaced 2 s and needs 1 s of its own stall.
	EXPECT_FALSE(stuck.Observe(60, true, 0, 280, 11.1));
	EXPECT_FALSE(stuck.Observe(60, true, 0, 280, 12.5));
	EXPECT_TRUE(stuck.Observe(60, true, 0, 280, 13.0));
	stuck.Kicked(13.0, false);
	EXPECT_EQ_INT((int)stuck.Kicks(), 1);
	EXPECT_EQ_INT((int)stuck.Failures(), 1);
	// Capped until acknowledgements resume.
	Tekken6Rollback::RelaySendStallWatchdog capped;
	int kicks = 0;
	for (double t = 0.0; t < 60.0; t += 0.1) {
		if (capped.Observe(9, true, 0, 300, t)) { capped.Kicked(t, true); ++kicks; }
	}
	EXPECT_EQ_INT(kicks, Tekken6Rollback::RelaySendStallWatchdog::MaxKicksWithoutProgress);
	// Samsung 2026-11-08: the main relay stream was already stuck when the wait
	// began (14 KB queued, lost segments, acknowledged count frozen). Its own
	// watchdog reconnects 1 s into the wait, not after the ~2.5 s transport timeout.
	Tekken6Rollback::RelaySendStallWatchdog mainStream;
	EXPECT_FALSE(mainStream.Observe(2100, true, 4462379, 14358, 20.0));
	EXPECT_FALSE(mainStream.Observe(2100, true, 4462379, 14358, 20.99));
	EXPECT_TRUE(mainStream.Observe(2100, true, 4462379, 14358, 21.0));
	return true;
}

bool TestOpponentGoneWatchdog() {
	using W = Tekken6Rollback::OpponentGoneWatchdog;
	W gone;
	EXPECT_FALSE(gone.Observe(100, true, 500, 0.0));
	EXPECT_FALSE(gone.Observe(100, true, 500, 9.9));
	EXPECT_TRUE(gone.Observe(100, true, 500, 10.0));
	// Bytes still arriving (opponent alive, also waiting): never gone.
	W alive;
	for (int i = 0; i <= 30; ++i) EXPECT_FALSE(alive.Observe(100, true, 500 + i, (double)i));
	// The match advancing resets the wait.
	W moving;
	EXPECT_FALSE(moving.Observe(100, true, 500, 0.0));
	EXPECT_FALSE(moving.Observe(101, true, 500, 9.0));
	EXPECT_FALSE(moving.Observe(101, true, 500, 18.0));
	EXPECT_TRUE(moving.Observe(101, true, 500, 19.0));
	// No byte counter: the frozen sequence alone decides.
	W lan;
	EXPECT_FALSE(lan.Observe(7, false, 0, 0.0));
	EXPECT_TRUE(lan.Observe(7, false, 0, 10.5));
	return true;
}

bool TestRelaySilenceWatchdog() {
	Tekken6Rollback::RelaySilenceWatchdog watch;
	// Data keeps arriving during a long wait: never kick.
	for (int i = 0; i <= 10; ++i) EXPECT_FALSE(watch.Observe(100, 272u * i, 0.5 * i));
	// Silence starts at 5.0 s; the wait at 100 began at 0 s.
	EXPECT_FALSE(watch.Observe(100, 2720, 7.9));
	EXPECT_TRUE(watch.Observe(100, 2720, 8.0));
	watch.Kicked(8.0, true);
	EXPECT_FALSE(watch.Observe(100, 2720, 10.9));  // Spaced.
	EXPECT_TRUE(watch.Observe(100, 2720, 11.0));
	watch.Kicked(11.0, false);
	EXPECT_EQ_INT((int)watch.Kicks(), 1);
	EXPECT_EQ_INT((int)watch.Failures(), 1);
	// Data after a reconnect resets silence; a new wait sequence needs 3 s of its own.
	EXPECT_FALSE(watch.Observe(101, 3000, 12.0));
	EXPECT_FALSE(watch.Observe(101, 3000, 14.9));
	EXPECT_TRUE(watch.Observe(101, 3000, 15.0));
	// Capped while no byte arrives at all (peer gone).
	Tekken6Rollback::RelaySilenceWatchdog gone;
	double t = 0.0;
	int kicks = 0;
	for (; t < 100.0; t += 0.25) {
		if (gone.Observe(7, 0, t)) { gone.Kicked(t, true); ++kicks; }
	}
	EXPECT_EQ_INT(kicks, Tekken6Rollback::RelaySilenceWatchdog::MaxKicksWithoutData);
	return true;
}

bool TestAdhocReplayHeartbeat() {
	using HostSocket = decltype(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
	struct Connection {
		HostSocket listener = INVALID_SOCKET, client = INVALID_SOCKET, server = INVALID_SOCKET;
		int previous = metasocket.load();
		~Connection() {
			metasocket.store(previous);
			for (auto socket : {listener, client, server}) if (socket != INVALID_SOCKET) closesocket(socket);
#ifdef _WIN32
			if (network) WSACleanup();
#endif
		}
#ifdef _WIN32
		bool network = false;
#endif
	} connection;
#ifdef _WIN32
	WSADATA data{};
	EXPECT_EQ_INT(WSAStartup(MAKEWORD(2, 2), &data), 0);
	connection.network = true;
#endif
	connection.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	connection.client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	EXPECT_TRUE(connection.listener != INVALID_SOCKET && connection.client != INVALID_SOCKET);
	sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(bind(connection.listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
	socklen_t bytes = sizeof(address);
	EXPECT_EQ_INT(getsockname(connection.listener, reinterpret_cast<sockaddr *>(&address), &bytes), 0);
	EXPECT_EQ_INT(listen(connection.listener, 1), 0);
	EXPECT_EQ_INT(connect(connection.client, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
	connection.server = accept(connection.listener, nullptr, nullptr);
	EXPECT_TRUE(connection.server != INVALID_SOCKET);
	metasocket.store((int)connection.client);
	const char incoming[]{9, 8, 7};
	EXPECT_EQ_INT(send(connection.server, incoming, sizeof(incoming), MSG_NOSIGNAL), sizeof(incoming));
	const auto before = GetAdhocControlWorkerWaitStats();
	std::atomic<bool> running{true};
	std::thread worker;
	bool healthy = false, acquired = false, unheldRejected = false;
	{
		AdhocControlLease owner;
		EXPECT_TRUE(owner.Held() && owner.RetainServerHeartbeat());
		EXPECT_FALSE(owner.RetainServerHeartbeat());
		{ AdhocControlLease nested; EXPECT_TRUE(nested.Held()); EXPECT_FALSE(nested.RetainServerHeartbeat()); }
		worker = std::thread([&] {
			{ AdhocControlLease blocked; unheldRejected = !blocked.Held() && !blocked.RetainServerHeartbeat(); }
			auto lock = LockAdhocControlWorker(running); acquired = lock.owns_lock();
		});
		const double deadline = time_now_d() + 3.0;
		while (GetAdhocControlWorkerWaitStats().replayPings < before.replayPings + 2 && time_now_d() < deadline)
			sleep_ms(5, "unit-retained-control-heartbeat");
		healthy = AdhocControlLease::RetainedServerHeartbeatHealthy();
	}
	worker.join();
	EXPECT_TRUE(healthy && acquired && unheldRejected);
	const auto after = GetAdhocControlWorkerWaitStats();
	EXPECT_EQ_INT(after.replayPings - before.replayPings, 2);
	EXPECT_EQ_INT(after.replayPingFailures, before.replayPingFailures);
	// Only PING opcodes are sent; the worker must not read pending server data.
	char received[16]{};
	int count = 0;
	while (count < 2 && IsSocketReady((int)connection.server, true, false, nullptr, 100000) > 0) {
		const int n = (int)recv(connection.server, received + count, sizeof(received) - count, 0);
		if (n <= 0) break;
		count += n;
	}
	EXPECT_EQ_INT(count, 2);
	EXPECT_TRUE(received[0] == OPCODE_PING && received[1] == OPCODE_PING);
	EXPECT_TRUE(IsSocketReady((int)connection.client, true, false, nullptr, 100000) > 0);
	EXPECT_EQ_INT(recv(connection.client, received, sizeof(received), 0), sizeof(incoming));
	EXPECT_TRUE(memcmp(received, incoming, sizeof(incoming)) == 0);
	// Socket replacement invalidates the pin; cancellation removes the waiting
	// worker and lease destruction removes the capability before unlocking.
	bool rejected = false, cancelled = false;
	{
		AdhocControlLease owner;
		EXPECT_TRUE(owner.Held() && owner.RetainServerHeartbeat());
		metasocket.store((int)INVALID_SOCKET);
		worker = std::thread([&] { auto lock = LockAdhocControlWorker(running); cancelled = !lock.owns_lock(); });
		const double deadline = time_now_d() + 1.0;
		while (AdhocControlLease::RetainedServerHeartbeatHealthy() && time_now_d() < deadline)
			sleep_ms(1, "unit-retained-control-replaced-socket");
		rejected = !AdhocControlLease::RetainedServerHeartbeatHealthy();
		running.store(false); worker.join();
		metasocket.store((int)connection.client);
	}
	EXPECT_TRUE(rejected && cancelled && AdhocControlLease::RetainedServerHeartbeatHealthy());
	EXPECT_EQ_INT(GetAdhocControlWorkerWaitStats().replayPings, after.replayPings);
	EXPECT_EQ_INT(GetAdhocControlWorkerWaitStats().replayPingFailures, after.replayPingFailures + 1);
	// Ordinary leases never send a heartbeat, even with a valid control socket.
	running.store(true);
	{
		AdhocControlLease owner;
		EXPECT_TRUE(owner.Held());
		worker = std::thread([&] { auto lock = LockAdhocControlWorker(running); });
		sleep_ms(20, "unit-ordinary-control-lease");
	}
	worker.join();
	EXPECT_EQ_INT(GetAdhocControlWorkerWaitStats().replayPings, after.replayPings);
	// A real socket write failure rejects the retained capability too.
	EXPECT_EQ_INT(shutdown(connection.client, SD_BOTH), 0);
	{
		AdhocControlLease owner;
		EXPECT_TRUE(owner.Held() && owner.RetainServerHeartbeat());
		worker = std::thread([&] { auto lock = LockAdhocControlWorker(running); });
		const double deadline = time_now_d() + 1.0;
		while (AdhocControlLease::RetainedServerHeartbeatHealthy() && time_now_d() < deadline)
			sleep_ms(1, "unit-retained-control-write-failure");
		rejected = !AdhocControlLease::RetainedServerHeartbeatHealthy();
		running.store(false); worker.join();
	}
	EXPECT_TRUE(rejected && AdhocControlLease::RetainedServerHeartbeatHealthy());
	EXPECT_EQ_INT(GetAdhocControlWorkerWaitStats().replayPingFailures, after.replayPingFailures + 2);
	return true;
}

bool TestGLOverwrittenDraws() {
#if PPSSPP_API(ANY_GL)
	uint8_t pixel = 73;
	auto fill = [&](GLRStep &step) {
		if (step.stepType == GLRStepType::RENDER) step.render.framebuffer = reinterpret_cast<GLRFramebuffer *>(1);
		GLRRenderData state(GLRRenderCommand::DEPTH); state.depth.enabled = true; state.depth.write = true;
		step.commands.push_back(state);
		GLRRenderData stencil(GLRRenderCommand::STENCIL); stencil.stencil.enabled = true; stencil.stencil.writeMask = 0xFF;
		step.commands.push_back(stencil);
		GLRRenderData draw(GLRRenderCommand::DRAW); draw.draw.count = 123;
		step.commands.push_back(draw);
		GLRRenderData upload(GLRRenderCommand::TEXTURE_SUBIMAGE); upload.texture_subimage.data = &pixel;
		step.commands.push_back(upload);
		GLRRenderData uniform(GLRRenderCommand::UNIFORMMATRIX); uniform.uniformMatrix4.m[0] = 37.0f;
		step.commands.push_back(uniform);
		step.commands.push_back(draw);
	};
	constexpr int all = GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT;
	// No partial aspect/channel/scissor clear may discard earlier drawing.
	for (int aspects = 0; aspects < 8; ++aspects) for (int channels = 0; channels < 16; ++channels) for (int scissor : {-1, 0, 17}) {
		GLRStep step(GLRStepType::RENDER); fill(step);
		const int mask = ((aspects & 1) ? GL_COLOR_BUFFER_BIT : 0) |
			((aspects & 2) ? GL_DEPTH_BUFFER_BIT : 0) | ((aspects & 4) ? GL_STENCIL_BUFFER_BIT : 0);
		const bool full = aspects == 7 && channels == 15 && scissor == 0;
		EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&step, mask, channels, scissor), full ? 2 : 0);
		EXPECT_EQ_INT(step.commands.size(), full ? 4 : 6);
		EXPECT_TRUE(step.commands[0].cmd == GLRRenderCommand::DEPTH && step.commands[0].depth.enabled);
		if (full) {
			EXPECT_TRUE(step.commands[1].cmd == GLRRenderCommand::STENCIL && step.commands[1].stencil.writeMask == 0xFF);
			EXPECT_TRUE(step.commands[2].cmd == GLRRenderCommand::TEXTURE_SUBIMAGE && step.commands[2].texture_subimage.data == &pixel);
			EXPECT_TRUE(step.commands[3].cmd == GLRRenderCommand::UNIFORMMATRIX && step.commands[3].uniformMatrix4.m[0] == 37.0f);
			EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&step, all, 15, 0), 0);
		}
	}
	for (auto barrier : {GLRRenderCommand::BIND_FB_TEXTURE, GLRRenderCommand::GENMIPS, (GLRRenderCommand)255}) {
		GLRStep step(GLRStepType::RENDER); fill(step);
		step.commands.push_back(GLRRenderData(barrier));
		EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&step, all, 15, 0), 0);
		EXPECT_EQ_INT(step.commands.size(), 7);
	}
	for (auto type : {GLRStepType::COPY, GLRStepType::BLIT, GLRStepType::READBACK, GLRStepType::READBACK_IMAGE, GLRStepType::RENDER_SKIP}) {
		GLRStep step(type); fill(step);
		EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&step, all, 15, 0), 0);
		EXPECT_EQ_INT(step.commands.size(), 6);
	}
	for (bool depthWrite : {false, true}) for (int stencilMask : {0, 0x7F, 0xFE, 0xFF}) {
		GLRStep step(GLRStepType::RENDER); fill(step);
		GLRRenderData depth(GLRRenderCommand::DEPTH); depth.depth.enabled = true; depth.depth.write = depthWrite;
		GLRRenderData stencil(GLRRenderCommand::STENCIL); stencil.stencil.enabled = true; stencil.stencil.writeMask = stencilMask;
		step.commands.push_back(depth); step.commands.push_back(stencil);
		EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&step, all, 15, 0), depthWrite && stencilMask == 0xFF ? 2 : 0);
	}
	// Disabled state commands leave the last known GL write masks in force.
	GLRStep disabled(GLRStepType::RENDER); fill(disabled);
	GLRRenderData depth(GLRRenderCommand::DEPTH); depth.depth.enabled = false; depth.depth.write = false;
	GLRRenderData stencil(GLRRenderCommand::STENCIL); stencil.stencil.enabled = false; stencil.stencil.writeMask = 0;
	disabled.commands.push_back(depth); disabled.commands.push_back(stencil);
	EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&disabled, all, 15, 0), 2);
	GLRStep backbuffer(GLRStepType::RENDER); fill(backbuffer); backbuffer.render.framebuffer = nullptr;
	EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&backbuffer, all, 15, 0), 0);
	GLRStep inherited(GLRStepType::RENDER); inherited.render.framebuffer = reinterpret_cast<GLRFramebuffer *>(1);
	inherited.commands.push_back(GLRRenderData(GLRRenderCommand::DRAW));
	EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(&inherited, all, 15, 0), 0);
	EXPECT_EQ_INT(GLRDiscardDrawsOverwrittenByClear(nullptr, all, 15, 0), 0);
	std::printf("GLES overwritten-draw cleanup: 384 clear combinations, feedback/unknown and copy/readback barriers passed\n");
#endif
	return true;
}

bool TestAdhocPdpCheckpoint() {
	extern bool serverHasRelay;
	extern std::map<u64, AdhocSocketRequest> adhocSocketRequests;
	extern std::map<u64, AdhocSendTargets> sendTargetPeers;
	EXPECT_TRUE(!Memory::IsActive());
	EXPECT_TRUE(adhocSocketRequests.empty() && sendTargetPeers.empty());
	EXPECT_TRUE(!friendFinderRunning.load() && !netAdhocMatchingInited);
	for (auto *socket : adhocSockets) {
		EXPECT_TRUE(socket == nullptr);
	}
	struct Environment {
		MIPSState *previousMIPS = currentMIPS;
		CPUCore previousCPU = PSP_CoreParameter().cpuCore;
		bool previousHeadless = PSP_CoreParameter().headLess;
		CoreState previousCore = coreState;
		SymbolMap *previousSymbols = g_symbolMap;
		SymbolMap symbols;
		bool previousInited = netAdhocInited;
		bool previousNet = g_netInited;
		int previousMode = adhocctlCurrentMode;
		bool previousControl = netAdhocctlInited;
		bool previousRelay = serverHasRelay;
		bool previousWlan = g_Config.bEnableWlan;
		bool previousUPnP = g_Config.bEnableUPnP;
		bool previousRollback = g_Config.bEnableTekken6Rollback;
		bool previousLocalServer = isLocalServer;
		SockAddrIN4 previousLocalhost = g_localhostIP;
		char *previousPeek = dummyPeekBuf64k;
		int previousPeekSize = dummyPeekBuf64kSize;
		std::vector<char> peekBuffer = std::vector<char>(65536);
		u16 previousOffset = portOffset;
		u32 previousMemorySize = Memory::g_MemorySize;
		std::string previousMAC = g_Config.sMACAddress;
		bool memory = false;
		bool timing = false;
		bool threading = false;
		decltype(socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP)) peer = INVALID_SOCKET;
		std::vector<decltype(peer)> relaySockets;
		void *relayPeer = nullptr;
		AdhocPdpEffectWindowPtr effects;
#if PPSSPP_PLATFORM(WINDOWS)
		WSADATA wsa{};
		int network = WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
		~Environment() {
			__NetAdhocStopTekkenInputInbox(__NetAdhocTekkenInputInboxStatus().token);
			if (effects && !__NetAdhocStopPdpEffects(effects, nullptr)) {
				__NetAdhocShutdown();
			}
			adhocSocketRequests.clear();
			sendTargetPeers.clear();
			deleteAllAdhocSockets();
			if (relayPeer) {
				pdp_delete(relayPeer);
			}
			for (auto socket : relaySockets) {
				if (socket != INVALID_SOCKET) {
					closesocket(socket);
				}
			}
			if (peer != INVALID_SOCKET) {
				closesocket(peer);
			}
			if (timing) {
				if (threading) {
					hleCurrentThreadName = nullptr;
					kernelObjects.Clear();
					__KernelThreadingShutdown();
					__KernelMemoryShutdown();
					HLEShutdown();
				}
				CoreTiming::Shutdown();
			}
			if (memory) {
				mipsr4k.Shutdown();
				Memory::Shutdown();
			}
			currentMIPS = previousMIPS;
			PSP_CoreParameter().cpuCore = previousCPU;
			PSP_CoreParameter().headLess = previousHeadless;
			coreState = previousCore;
			g_symbolMap = previousSymbols;
			Memory::g_MemorySize = previousMemorySize;
			netAdhocInited = previousInited;
			g_netInited = previousNet;
			adhocctlCurrentMode = previousMode;
			netAdhocctlInited = previousControl;
			serverHasRelay = previousRelay;
			g_Config.bEnableWlan = previousWlan;
			g_Config.bEnableUPnP = previousUPnP;
			g_Config.bEnableTekken6Rollback = previousRollback;
			isLocalServer = previousLocalServer;
			g_localhostIP = previousLocalhost;
			dummyPeekBuf64k = previousPeek;
			dummyPeekBuf64kSize = previousPeekSize;
			portOffset = previousOffset;
			g_Config.sMACAddress = previousMAC;
#if PPSSPP_PLATFORM(WINDOWS)
			if (network == 0) {
				WSACleanup();
			}
#endif
		}
	} environment;
#if PPSSPP_PLATFORM(WINDOWS)
	EXPECT_EQ_INT(environment.network, 0);
#endif
	currentMIPS = &mipsr4k;
	PSP_CoreParameter().cpuCore = CPUCore::INTERPRETER;
	PSP_CoreParameter().headLess = true;
	g_symbolMap = &environment.symbols;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	{
		struct CopyWorkers {
			bool owned = !g_threadManager.IsInitialized();
			CopyWorkers() { if (owned) g_threadManager.Init(2, 1); }
			~CopyWorkers() { if (owned) g_threadManager.Teardown(); }
		} workers;
		// Both memory-copy policies must produce identical complete checkpoints
		// and restore RAM, VRAM and scratchpad, including the last byte of each.
		const std::array<u32, 6> addresses{0x08000000, 0x09FFFFFF, 0x04000000, 0x041FFFFF, 0x00010000, 0x00013FFF};
		for (size_t i = 0; i < addresses.size(); ++i) Memory::WriteUnchecked_U8((u8)(0x80 + i), addresses[i]);
		std::vector<u8> parallel, direct, restored;
		EXPECT_TRUE(SerializerWrite(&parallel, [&](PointerWrap &p) { Memory::DoState(p); }));
		EXPECT_TRUE(SerializerWrite(&direct, [&](PointerWrap &p) { Memory::DoState(p, false); }));
		EXPECT_TRUE(parallel == direct);
		for (u32 address : addresses) Memory::WriteUnchecked_U8(0, address);
		EXPECT_EQ_INT(SerializerRead(direct, [&](PointerWrap &p) { Memory::DoState(p, false); }), PointerWrap::ERROR_NONE);
		for (size_t i = 0; i < addresses.size(); ++i) EXPECT_EQ_INT(Memory::ReadUnchecked_U8(addresses[i]), 0x80 + i);
		EXPECT_TRUE(SerializerWrite(&restored, [&](PointerWrap &p) { Memory::DoState(p); }));
		EXPECT_TRUE(restored == parallel);
		struct MemoryRestore {
			int calls = 0;
			bool reject = false;
			static bool Copy(void *context, u8 *destination, const u8 *source, size_t bytes) {
				auto &r = *static_cast<MemoryRestore *>(context);
				++r.calls;
				if (r.reject) return false;
				memcpy(destination, source, bytes);
				return true;
			}
		} restore;
		Memory::StateMemoryCopy readCopy{&restore, MemoryRestore::Copy};
		for (u32 address : addresses) Memory::WriteUnchecked_U8(0, address);
		EXPECT_EQ_INT(SerializerRead(direct, [&](PointerWrap &p) { Memory::DoState(p, false, &readCopy); }), PointerWrap::ERROR_NONE);
		EXPECT_TRUE(restore.calls > 0);
		EXPECT_TRUE(SerializerWrite(&restored, [&](PointerWrap &p) { Memory::DoState(p, false); }));
		EXPECT_TRUE(restored == parallel);
		restore.reject = true;
		EXPECT_EQ_INT(SerializerRead(direct, [&](PointerWrap &p) { Memory::DoState(p, false, &readCopy); }), PointerWrap::ERROR_FAILURE);
		struct MemoryCapture {
			RollbackSnapshotStore store{3, 128 * 1024 * 1024};
			RollbackSnapshotStore::CopyReuse reuse;
			std::vector<u8> staged;
			static bool Copy(void *context, u8 *destination, const u8 *source, size_t bytes) {
				auto &c = *static_cast<MemoryCapture *>(context);
				return c.store.CopyForCapture(c.staged, destination - c.staged.data(), source, bytes, &c.reuse);
			}
		} capture;
		EXPECT_TRUE(capture.store.Capture(1, parallel) == RollbackSnapshotStore::Result::Stored);
		Memory::StateMemoryCopy copy{&capture, MemoryCapture::Copy};
		EXPECT_TRUE(SerializerWrite(&capture.staged, [&](PointerWrap &p) { Memory::DoState(p, false, &copy); }));
		EXPECT_TRUE(capture.staged != parallel);  // RAM stays in the retained pages.
		EXPECT_TRUE(capture.store.Capture(2, capture.staged, &capture.reuse) == RollbackSnapshotStore::Result::Stored);
		EXPECT_TRUE(capture.store.Restore(2, &restored) && restored == parallel);
		for (u32 address : addresses) Memory::WriteUnchecked_U8(0, address);
	}
	{
		// Restoring only actually removed emuhacks must preserve changed code,
		// ignore invalid/empty records, and retain ordered overlapping checks.
		struct CacheFixture {
			JitBlockCache cache{currentMIPS, nullptr};
			CacheFixture() { cache.Init(); }
			~CacheFixture() { for (int i = 0; i < cache.GetNumBlocks(); ++i) cache.GetBlock(i)->invalid = true; }
		} fixture;
		auto &cache = fixture.cache;
		constexpr u32 address = 0x08810000, opcode = 0x24020001;
		for (int i = 0; i < 5; ++i) {
			const int id = cache.AllocateBlock(address + i * 4);
			cache.GetBlock(id)->originalFirstOpcode = MIPSOpcode(opcode + i);
			Memory::WriteUnchecked_U32(opcode + i, address + i * 4);
		}
		cache.GetBlock(1)->originalAddress = 0xFFFFFFF0; // Empty entry: no instruction access.
		cache.GetBlock(2)->invalid = true;
		Memory::WriteUnchecked_U32(0xDEADBEEF, address + 3 * 4); // Game-modified code stays intact.
		cache.GetBlock(4)->originalAddress = address; // A second block overlaps the first.
		cache.GetBlock(4)->originalFirstOpcode = MIPSOpcode(opcode);
		const std::vector<u32> saved{0x68000001, 0, 0x68000003, 0x68000004, 0x68000005};
		cache.RestoreSavedEmuHackOps(saved);
		EXPECT_TRUE(Memory::ReadUnchecked_U32(address) == saved[0]);
		EXPECT_TRUE(Memory::ReadUnchecked_U32(address + 2 * 4) == opcode + 2);
		EXPECT_TRUE(Memory::ReadUnchecked_U32(address + 3 * 4) == 0xDEADBEEF);
		Memory::WriteUnchecked_U32(opcode, address);
		cache.RestoreSavedEmuHackOps(std::vector<u32>(4, 0x68000001));
		EXPECT_TRUE(Memory::ReadUnchecked_U32(address) == opcode); // Size mismatch changes nothing.
	}
	mipsr4k.Reset();
	CoreTiming::Init(currentMIPS);
	environment.timing = true;
	coreState = CORE_STEPPING_CPU;
	netAdhocInited = true;
	g_netInited = true;
	adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;
	netAdhocctlInited = false;
	serverHasRelay = false;
	g_Config.bEnableWlan = true;
	g_Config.bEnableUPnP = false;
	g_Config.sMACAddress = "02:00:00:00:00:01";
	isLocalServer = false;
	g_localhostIP.in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	dummyPeekBuf64k = environment.peekBuffer.data();
	dummyPeekBuf64kSize = (int)environment.peekBuffer.size();
	portOffset = 0;
	std::string error;
	auto *capacity = reinterpret_cast<s32_le *>(Memory::GetPointerWriteUnchecked(0x08800100));
	*capacity = 65536;
	AdhocSocketRequest request{PDP_RECV, 1, Memory::GetPointerWriteUnchecked(0x08801000), capacity,
		1000, 9000, reinterpret_cast<SceNetEtherAddr *>(Memory::GetPointerWriteUnchecked(0x08800110)),
		reinterpret_cast<u16_le *>(Memory::GetPointerWriteUnchecked(0x08800120))};
	AdhocPdpRequestCheckpoint frozen;
	EXPECT_TRUE(__NetAdhocFreezePdpRequest(request, 65536, 9500, &frozen, &error));
	EXPECT_EQ_INT(frozen.buffer, 0x08801000);
	EXPECT_EQ_INT(frozen.length, 0x08800100);
	EXPECT_EQ_INT(frozen.elapsedUs, 500);
	AdhocSocketRequest thawed{};
	EXPECT_TRUE(__NetAdhocThawPdpRequest(frozen, 20000, &thawed, &error));
	EXPECT_TRUE(thawed.buffer == request.buffer && thawed.length == capacity && thawed.remoteMAC == request.remoteMAC && thawed.remotePort == request.remotePort);
	EXPECT_EQ_INT(thawed.startTime, 19500);
	EXPECT_EQ_INT(thawed.timeout, 1000);
	EXPECT_EQ_INT(*capacity, 65536);
	*capacity = 3;
	thawed.id = 77;
	EXPECT_TRUE(!__NetAdhocThawPdpRequest(frozen, 20000, &thawed, &error));
	EXPECT_EQ_INT(thawed.id, 77);
	*capacity = 65536;
	EXPECT_TRUE(!__NetAdhocFreezePdpRequest(request, 65536, 8999, &frozen, &error));
	EXPECT_TRUE(!__NetAdhocThawPdpRequest(frozen, 499, &thawed, &error));
	const auto valid = frozen;
	frozen.buffer = 0xFFFFFFF0;
	EXPECT_TRUE(!__NetAdhocThawPdpRequest(frozen, 20000, &thawed, &error));
	frozen = valid;
	int hostValue = 5;
	request.length = reinterpret_cast<s32_le *>(&hostValue);
	EXPECT_TRUE(!__NetAdhocFreezePdpRequest(request, 5, 9500, &frozen, &error));
	request = {PDP_SEND, 1, Memory::GetPointerWriteUnchecked(0x08801000), nullptr, 0, 9000, nullptr, nullptr};
	EXPECT_TRUE(__NetAdhocFreezePdpRequest(request, 0, 9500, &frozen, &error));
	EXPECT_TRUE(__NetAdhocThawPdpRequest(frozen, 20000, &thawed, &error));
	EXPECT_TRUE(thawed.length == nullptr && thawed.remoteMAC == nullptr && thawed.remotePort == nullptr);
	request.type = PTP_RECV;
	EXPECT_TRUE(!__NetAdhocFreezePdpRequest(request, 0, 9500, &frozen, &error));

	SceNetEtherAddr mac{};
	getLocalMac(&mac);
	const int id = sceNetAdhocPdpCreate(reinterpret_cast<const char *>(&mac), 0, 4096, 1);
	EXPECT_TRUE(id > 0 && id <= MAX_SOCKET);
	auto *local = adhocSockets[id - 1];
	AdhocPdpCheckpointPtr checkpoint;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&checkpoint, &error));
	local->flags = 31;
	local->alerted_flags = 7;
	local->nonblocking = 0;
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(checkpoint, &error));
	EXPECT_EQ_INT(local->flags, 0);
	EXPECT_EQ_INT(local->alerted_flags, 0);
	EXPECT_EQ_INT(local->nonblocking, 1);
	adhocctlCurrentMode = ADHOCCTL_MODE_NONE;
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(checkpoint, &error));
	adhocctlCurrentMode = ADHOCCTL_MODE_NORMAL;
	// New arrivals stay in the OS queue throughout logical restore.
	environment.peer = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	EXPECT_TRUE(environment.peer != INVALID_SOCKET);
	sockaddr_in localAddress{};
	socklen_t length = sizeof(localAddress);
	EXPECT_EQ_INT(getsockname(local->data.pdp.id, reinterpret_cast<sockaddr *>(&localAddress), &length), 0);
	localAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(sendto(environment.peer, "FUTURE", 6, 0, reinterpret_cast<sockaddr *>(&localAddress), sizeof(localAddress)), 6);
	fd_set readable;
	FD_ZERO(&readable);
	FD_SET(local->data.pdp.id, &readable);
	timeval timeout{2, 0};
	EXPECT_EQ_INT(select(local->data.pdp.id + 1, &readable, nullptr, nullptr, &timeout), 1);
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(checkpoint, &error));
	FD_ZERO(&readable);
	FD_SET(local->data.pdp.id, &readable);
	timeout = {2, 0};
	EXPECT_EQ_INT(select(local->data.pdp.id + 1, &readable, nullptr, nullptr, &timeout), 1);
	char buffer[16]{};
	EXPECT_EQ_INT(recv(local->data.pdp.id, buffer, sizeof(buffer), 0), 6);
	EXPECT_TRUE(memcmp(buffer, "FUTURE", 6) == 0);
	// Rebind a real kernel network wait without retaining host RAM pointers.
	HLEInit();
	__KernelMemoryInit();
	__KernelThreadingInit();
	environment.threading = true;
	currentMIPS->pc = 0x08800000;
	const SceUID thread = __KernelSetupRootThread(0, 0, nullptr, 0x20, 4096, 0);
	EXPECT_TRUE(thread > 0);
	{
		// A checkpoint between context switches must not lose the running
		// thread's unbilled prefix when it is restored more than once.
		auto *running = kernelObjects.GetFast<PSPThread>(thread);
		EXPECT_TRUE(running != nullptr && __KernelGetCurThread() == thread);
		auto state = [&](PointerWrap &p) {
			CoreTiming::DoState(p);
			Do(p, currentMIPS->downcount);
			running->DoState(p);
			__KernelThreadingDoState(p);
		};
		KernelRollbackThreadRuntime initialRuntime;
		EXPECT_TRUE(__KernelCaptureRollbackThreadRuntime(&initialRuntime));
		std::vector<u8> initialBytes;
		EXPECT_TRUE(SerializerWrite(&initialBytes, state));
		__KernelSwitchContext(running, "rollback runtime prefix");
		currentMIPS->downcount -= (int)usToCycles(37);
		KernelRollbackThreadRuntime runtime;
		EXPECT_TRUE(__KernelCaptureRollbackThreadRuntime(&runtime));
		const u64 prefixUs = runtime.timeUs - runtime.lastSwitchUs;
		EXPECT_TRUE(prefixUs >= 37);  // Includes the scheduler's context-switch cost.
		std::vector<u8> bytes;
		EXPECT_TRUE(SerializerWrite(&bytes, state));
		currentMIPS->downcount -= (int)usToCycles(43);
		__KernelSwitchContext(running, "rollback runtime baseline");
		const u64 expected = ((u64)running->nt.runForClocks.hi << 32) | running->nt.runForClocks.lo;
		EXPECT_EQ_INT(SerializerRead(bytes, state), PointerWrap::ERROR_NONE);
		currentMIPS->downcount -= (int)usToCycles(43);
		__KernelSwitchContext(running, "ordinary state runtime rebase");
		const u64 rebased = ((u64)running->nt.runForClocks.hi << 32) | running->nt.runForClocks.lo;
		EXPECT_TRUE(expected == rebased + prefixUs);
		for (int repeat = 0; repeat < 2; ++repeat) {
			EXPECT_EQ_INT(SerializerRead(bytes, state), PointerWrap::ERROR_NONE);
			auto invalid = runtime;
			++invalid.thread;
			EXPECT_FALSE(__KernelRestoreRollbackThreadRuntime(invalid));
			invalid = runtime; ++invalid.ticks;
			EXPECT_FALSE(__KernelRestoreRollbackThreadRuntime(invalid));
			invalid = runtime; ++invalid.timeUs;
			EXPECT_FALSE(__KernelRestoreRollbackThreadRuntime(invalid));
			invalid = runtime; invalid.lastSwitchUs = runtime.timeUs + 1;
			EXPECT_FALSE(__KernelRestoreRollbackThreadRuntime(invalid));
			EXPECT_TRUE(__KernelRestoreRollbackThreadRuntime(runtime));
			currentMIPS->downcount -= (int)usToCycles(43);
			__KernelSwitchContext(running, "rollback runtime restored");
			const u64 restored = ((u64)running->nt.runForClocks.hi << 32) | running->nt.runForClocks.lo;
			EXPECT_TRUE(restored == expected);
		}
		// Leave the surrounding networking fixture at its original CPU time.
		EXPECT_EQ_INT(SerializerRead(initialBytes, state), PointerWrap::ERROR_NONE);
		EXPECT_TRUE(__KernelRestoreRollbackThreadRuntime(initialRuntime));
	}
	const u64 key = ((u64)thread << 32) | (u32)local->data.pdp.id;
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "PDP checkpoint test");
	request = {PDP_RECV, id, Memory::GetPointerWriteUnchecked(0x08801000), capacity, 0,
		(u64)(time_now_d() * 1000000.0), reinterpret_cast<SceNetEtherAddr *>(Memory::GetPointerWriteUnchecked(0x08800110)),
		reinterpret_cast<u16_le *>(Memory::GetPointerWriteUnchecked(0x08800120))};
	adhocSocketRequests.emplace(key, request);
	AdhocPdpCheckpointPtr waiting;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&waiting, &error));
	adhocSocketRequests.clear();
	AdhocPdpCheckpointPtr incomplete = waiting;
	EXPECT_TRUE(!__NetAdhocCapturePdpCheckpoint(&incomplete, &error));
	EXPECT_TRUE(incomplete == waiting);
	EXPECT_TRUE(error.find("no checkpointable PDP request") != std::string::npos);
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(waiting, &error));
	EXPECT_EQ_INT(adhocSocketRequests.size(), 1);
	EXPECT_TRUE(adhocSocketRequests.at(key).buffer == request.buffer && adhocSocketRequests.at(key).length == capacity);
	u32 waitError = 0;
	EXPECT_EQ_INT(__KernelGetWaitID(thread, WAITTYPE_NET, waitError), local->data.pdp.id);
	EXPECT_EQ_INT(waitError, 0);
	// A live wait absent from a checkpoint must not be erased by restore.
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(checkpoint, &error));
	EXPECT_TRUE(error.find("uncheckpointed kernel") != std::string::npos);
	EXPECT_EQ_INT(adhocSocketRequests.size(), 1);
	__KernelResumeThreadFromWait(thread, 0);
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(waiting, &error));
	EXPECT_TRUE(error.find("kernel wait") != std::string::npos);
	EXPECT_EQ_INT(adhocSocketRequests.size(), 1);
	adhocSocketRequests.clear();
	// A partially processed send retains its remaining destinations independently.
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "PDP send checkpoint test");
	request = {PDP_SEND, id, Memory::GetPointerWriteUnchecked(0x08801000), nullptr, 10000,
		(u64)(time_now_d() * 1000000.0), nullptr, nullptr};
	adhocSocketRequests.emplace(key, request);
	AdhocSendTargets targets{4, {}, true};
	targets.peers.push_back({htonl(INADDR_LOOPBACK), 42, 0, mac});
	sendTargetPeers.emplace(key, targets);
	AdhocPdpCheckpointPtr sending;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&sending, &error));
	adhocSocketRequests.clear();
	sendTargetPeers.clear();
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(sending, &error));
	EXPECT_EQ_INT(adhocSocketRequests.at(key).type, PDP_SEND);
	EXPECT_EQ_INT(sendTargetPeers.at(key).length, 4);
	EXPECT_EQ_INT(sendTargetPeers.at(key).peers.size(), 1);
	EXPECT_EQ_INT(sendTargetPeers.at(key).peers.front().port, 42);
	EXPECT_TRUE(sendTargetPeers.at(key).isBroadcast);
	__KernelResumeThreadFromWait(thread, 0);
	adhocSocketRequests.clear();
	sendTargetPeers.clear();
	// Stale transport identities reject before any logical field changes.
	netAdhocctlInited = true;
	local->flags = 99;
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(checkpoint, &error));
	EXPECT_TRUE(!__NetAdhocCapturePdpCheckpoint(&checkpoint, &error));
	EXPECT_EQ_INT(local->flags, 99);
	netAdhocctlInited = false;
	serverHasRelay = true;
	EXPECT_TRUE(!__NetAdhocCapturePdpCheckpoint(&checkpoint, &error));
	serverHasRelay = false;
	EXPECT_EQ_INT(NetAdhocPdp_Delete(id, 0), 0);
	const int replacement = sceNetAdhocPdpCreate(reinterpret_cast<const char *>(&mac), 0, 4096, 1);
	EXPECT_EQ_INT(replacement, id);
	adhocSockets[id - 1]->flags = 42;
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(checkpoint, &error));
	EXPECT_EQ_INT(adhocSockets[id - 1]->flags, 42);
	// The same handler journal also covers direct UDP, including native peer mapping.
	local = adhocSockets[replacement - 1];
	local->flags = 0;
	local->alerted_flags = 0;
	*capacity = 16;
	auto *guestBuffer = Memory::GetPointerWriteUnchecked(0x08801000);
	auto *guestMAC = reinterpret_cast<SceNetEtherAddr *>(Memory::GetPointerWriteUnchecked(0x08800110));
	auto *guestPort = reinterpret_cast<u16_le *>(Memory::GetPointerWriteUnchecked(0x08800120));
	memset(guestBuffer, 0xCC, 16);
	*guestMAC = {};
	*guestPort = 0;
	AdhocSocketRequest directReceive{PDP_RECV, replacement, guestBuffer, capacity, 0,
		(u64)(time_now_d() * 1000000.0), guestMAC, guestPort};
	const u64 directKey = ((u64)thread << 32) | (u32)local->data.pdp.id;
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "UDP effect callback test");
	adhocSocketRequests[directKey] = directReceive;
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	s64 directResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(directReceive, directResult), -1);
	length = sizeof(localAddress);
	EXPECT_EQ_INT(getsockname(local->data.pdp.id, reinterpret_cast<sockaddr *>(&localAddress), &length), 0);
	localAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(sendto(environment.peer, "UDPREC", 6, 0, reinterpret_cast<sockaddr *>(&localAddress), sizeof(localAddress)), 6);
	FD_ZERO(&readable);
	FD_SET(local->data.pdp.id, &readable);
	timeout = {2, 0};
	EXPECT_EQ_INT(select(local->data.pdp.id + 1, &readable, nullptr, nullptr, &timeout), 1);
	directResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(directReceive, directResult), 0);
	EXPECT_TRUE(directResult == 0 && *capacity == 6 && memcmp(guestBuffer, "UDPREC", 6) == 0);
	EXPECT_TRUE(memcmp(guestMAC, &mac, sizeof(mac)) == 0);
	sockaddr_in peerAddress{};
	length = sizeof(peerAddress);
	EXPECT_EQ_INT(getsockname(environment.peer, reinterpret_cast<sockaddr *>(&peerAddress), &length), 0);
	EXPECT_EQ_INT(*guestPort, ntohs(peerAddress.sin_port));
	AdhocSocketRequest directSend{PDP_SEND, replacement, guestBuffer, nullptr, 0, directReceive.startTime, nullptr, nullptr};
	AdhocSendTargets directTargets{6, {}, false};
	directTargets.peers.push_back({htonl(INADDR_LOOPBACK), ntohs(peerAddress.sin_port), 0, mac});
	adhocSocketRequests[directKey] = directSend;
	sendTargetPeers[directKey] = directTargets;
	directResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(directSend, directResult, sendTargetPeers.at(directKey)), 0);
	EXPECT_TRUE(directResult == 0 && sendTargetPeers.at(directKey).peers.empty());
	FD_ZERO(&readable);
	FD_SET(environment.peer, &readable);
	timeout = {2, 0};
	EXPECT_EQ_INT(select((int)environment.peer + 1, &readable, nullptr, nullptr, &timeout), 1);
	EXPECT_EQ_INT(recv(environment.peer, buffer, sizeof(buffer), 0), 6);
	EXPECT_TRUE(memcmp(buffer, "UDPREC", 6) == 0);
	EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
	EXPECT_EQ_INT(sendto(environment.peer, "UDPNXT", 6, 0, reinterpret_cast<sockaddr *>(&localAddress), sizeof(localAddress)), 6);
	FD_ZERO(&readable);
	FD_SET(local->data.pdp.id, &readable);
	timeout = {2, 0};
	EXPECT_EQ_INT(select(local->data.pdp.id + 1, &readable, nullptr, nullptr, &timeout), 1);
	*capacity = 16;
	memset(guestBuffer, 0xCC, 16);
	*guestMAC = {};
	*guestPort = 0;
	EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
	directResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(directReceive, directResult), -1);
	directResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(directReceive, directResult), 0);
	EXPECT_TRUE(directResult == 0 && *capacity == 6 && memcmp(guestBuffer, "UDPREC", 6) == 0);
	adhocSocketRequests[directKey] = directSend;
	sendTargetPeers[directKey] = directTargets;
	directResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(directSend, directResult, sendTargetPeers.at(directKey)), 0);
	EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
	EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
	environment.effects.reset();
	EXPECT_EQ_INT(recv(local->data.pdp.id, buffer, sizeof(buffer), 0), 6);
	EXPECT_TRUE(memcmp(buffer, "UDPNXT", 6) == 0);
	FD_ZERO(&readable);
	FD_SET(environment.peer, &readable);
	timeout = {};
	EXPECT_EQ_INT(select((int)environment.peer + 1, &readable, nullptr, nullptr, &timeout), 0);
	__KernelResumeThreadFromWait(thread, 0);
	adhocSocketRequests.clear();
	sendTargetPeers.clear();
	// Exercise the registered PSP syscall wrappers, including timing and log-stack
	// effects. Use the same replay sequence for UDP and the production relay client.
	auto immediatePdp = [&](int socketID, const SceNetEtherAddr &peerMAC, u16 peerPort,
		auto inject, auto takeSent, auto noSent) -> bool {
		extern std::map<u64, AdhocSocketRequest> adhocSocketRequests;
		extern std::map<u64, AdhocSendTargets> sendTargetPeers;
		// Prior pending-wait fixture calls bypassed syscall completion. Finish their
		// deferred reschedule before recording immediate calls at a clean boundary.
		CallSyscall(MIPSOpcode(GetSyscallOp("ThreadManForUser", 0x293B45B8)));
		EXPECT_EQ_INT(__KernelGetCurThread(), thread);
		const u32 previousPC = currentMIPS->pc;
		const u32 previousRA = currentMIPS->r[MIPS_REG_RA];
		currentMIPS->pc = 0x08800000;
		currentMIPS->r[MIPS_REG_RA] = 0x08800008;
		struct FriendScope {
			SceNetAdhocctlPeerInfo *previous = friends;
			SceNetAdhocctlPeerInfo peer{};
			~FriendScope() { friends = previous; }
		} friendScope;
		friendScope.peer.mac_addr = peerMAC;
		friendScope.peer.ip_addr = htonl(INADDR_LOOPBACK);
		friendScope.peer.last_recv = 1;
		friendScope.peer.next = friends;
		friends = &friendScope.peer;
		auto *destination = reinterpret_cast<SceNetEtherAddr *>(Memory::GetPointerWriteUnchecked(0x08800130));
		*destination = peerMAC;
		auto *socket = adhocSockets[socketID - 1];
		socket->nonblocking = 0;
		socket->flags = 0;
		socket->alerted_flags = 0;
		auto resetBuffer = [&]() {
			*capacity = 16;
			*guestMAC = {};
			*guestPort = 0;
			memset(guestBuffer, 0xCC, 16);
		};
		auto call = [&](bool send, int flag = 1) {
			const std::array<u32, 7> arguments = send ?
				std::array<u32, 7>{(u32)socketID, 0x08800130, peerPort, 0x08801000, 6, 0, (u32)flag} :
				std::array<u32, 7>{(u32)socketID, 0x08800110, 0x08800120, 0x08801000, 0x08800100, 0, (u32)flag};
			for (size_t i = 0; i < arguments.size(); ++i) {
				currentMIPS->r[MIPS_REG_A0 + i] = arguments[i];
			}
			CallSyscall(MIPSOpcode(GetSyscallOp("sceNetAdhoc", send ? 0xABED3790 : 0xDFE53E03)));
			return (int)currentMIPS->r[MIPS_REG_V0];
		};
		auto alertedSend = [&]() -> bool {
			// This nested error path pops the inner HLE log entry exactly once.
			hlePushFuncDesc("sceNetAdhoc", "sceNetAdhocPdpRecv");
			const auto *outer = HLEGetFunctionBeingCalled();
			socket->flags = ADHOC_F_ALERTSEND;
			const int result = hleCall(sceNetAdhoc, int, sceNetAdhocPdpSend, socketID,
				reinterpret_cast<const char *>(destination), peerPort, guestBuffer, 6, 0, 1);
			socket->flags = 0;
			const bool unwound = HLEGetFunctionBeingCalled() == outer;
			const int returned = hleNoLog(result);
			EXPECT_TRUE(unwound && !HLEGetFunctionBeingCalled());
			EXPECT_EQ_INT(returned, SCE_NET_ADHOC_ERROR_SOCKET_ALERTED);
			return true;
		};
		resetBuffer();
		const int baselineDowncount = currentMIPS->downcount;
		EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
		EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_EQ_INT(currentMIPS->downcount, baselineDowncount);
		EXPECT_TRUE(inject("NONBLK"));
		*capacity = 2;
		EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE);
		EXPECT_EQ_INT(*capacity, 6);
		std::array<u8, 16> partial;
		memcpy(partial.data(), guestBuffer, partial.size());
		const auto partialMAC = *guestMAC;
		const u16 partialPort = *guestPort;
		*capacity = 16;
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "NONBLK", 6) == 0);
		EXPECT_TRUE(memcmp(guestMAC, &peerMAC, sizeof(peerMAC)) == 0 && *guestPort == peerPort);
		EXPECT_EQ_INT(call(true), 0);
		EXPECT_TRUE(takeSent("NONBLK"));
		EXPECT_TRUE(alertedSend());
		const int headDowncount = currentMIPS->downcount;
		EXPECT_EQ_INT(baselineDowncount - headDowncount, 2 * usToCycles(50));
		EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
		EXPECT_TRUE(inject("NEXTNB"));
		const bool previousInet = netInetInited;
		netInetInited = true;
		const bool rejectedInet = !__NetAdhocBeginPdpRestore(environment.effects, &error);
		netInetInited = previousInet;
		EXPECT_TRUE(rejectedInet && !__NetAdhocPdpEffectsFailed(environment.effects));
		EXPECT_EQ_INT(currentMIPS->downcount, headDowncount);
		EXPECT_TRUE(memcmp(guestBuffer, "NONBLK", 6) == 0);
		EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
		resetBuffer();
		currentMIPS->downcount = baselineDowncount;
		EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
		EXPECT_EQ_INT(socket->nonblocking, 0);
		// A corrected branch reaches the same nonblocking receive slightly later.
		// Reuse its recorded WOULD_BLOCK without consuming the newly arrived packet
		// or changing emulated time. The remaining effects retain their exact ticks.
		currentMIPS->downcount -= 33;
		EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_EQ_INT(currentMIPS->downcount, baselineDowncount - 33);
		currentMIPS->downcount = baselineDowncount;
		EXPECT_EQ_INT(currentMIPS->downcount, baselineDowncount);
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		*capacity = 2;
		EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, partial.data(), partial.size()) == 0);
		EXPECT_TRUE(memcmp(guestMAC, &partialMAC, sizeof(partialMAC)) == 0 && *guestPort == partialPort);
		*capacity = 16;
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "NONBLK", 6) == 0);
		EXPECT_TRUE(memcmp(guestMAC, &peerMAC, sizeof(peerMAC)) == 0 && *guestPort == peerPort);
		currentMIPS->downcount -= 42;
		EXPECT_EQ_INT(call(true), 0);
		EXPECT_EQ_INT(currentMIPS->downcount, headDowncount - 42);
		currentMIPS->downcount += 42;
		EXPECT_TRUE(alertedSend());
		EXPECT_EQ_INT(currentMIPS->downcount, headDowncount);
		EXPECT_TRUE(socket->nonblocking == 1 && socket->alerted_flags == ADHOC_F_ALERTSEND);
		EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
		EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
		environment.effects.reset();
		EXPECT_TRUE(noSent());
		*capacity = 16;
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "NEXTNB", 6) == 0);
		// TEST 50's private receive uses a 4 KiB capacity even for small packets.
		// Replay must leave empty polls and the unwritten tail on its new branch alone.
		socket->flags = socket->alerted_flags = 0;
		*capacity = 4096;
		memset(guestBuffer, 0xCC, 4096);
		const int largeBufferStart = currentMIPS->downcount;
		EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
		EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_TRUE(!__NetAdhocPdpEffectsFailed(environment.effects));
		EXPECT_TRUE(*capacity == 4096 && guestBuffer[4095] == 0xCC);
		EXPECT_TRUE(inject("BIGBUF"));
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "BIGBUF", 6) == 0 && guestBuffer[4095] == 0xCC);
		const int largeBufferHead = currentMIPS->downcount;
		EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
		EXPECT_TRUE(inject("FUTURE"));
		EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
		*capacity = 4096;
		memset(guestBuffer, 0x5A, 4096);
		currentMIPS->downcount = largeBufferStart;
		EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
		EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_TRUE(*capacity == 4096 && guestBuffer[0] == 0x5A && guestBuffer[4095] == 0x5A);
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "BIGBUF", 6) == 0 && guestBuffer[6] == 0x5A && guestBuffer[4095] == 0x5A);
		EXPECT_TRUE(memcmp(guestMAC, &peerMAC, sizeof(peerMAC)) == 0 && *guestPort == peerPort);
		EXPECT_EQ_INT(currentMIPS->downcount, largeBufferHead);
		EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
		EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
		environment.effects.reset();
		*capacity = 4096;
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "FUTURE", 6) == 0 && noSent());
		// A slow peer can produce more than 8192 empty receives before the next
		// retained input cut. Keep every result and leave future host input queued.
		resetBuffer();
		const int pollStart = currentMIPS->downcount;
		EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
		for (int i = 0; i < 10000; ++i)
			EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_TRUE(!__NetAdhocPdpEffectsFailed(environment.effects));
		EXPECT_EQ_INT(__NetAdhocPdpEffectPosition(environment.effects), 10000);
		EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
		EXPECT_TRUE(inject("TAIL00"));
		EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
		currentMIPS->downcount = pollStart;
		EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
		for (int i = 0; i < 10000; ++i)
			EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_TRUE(*capacity == 16 && guestBuffer[0] == 0xCC);
		EXPECT_EQ_INT(currentMIPS->downcount, pollStart);
		EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
		EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
		environment.effects.reset();
		EXPECT_EQ_INT(call(false), 0);
		EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "TAIL00", 6) == 0 && noSent());
		memcpy(guestBuffer, "NEXTNB", 6);
		// Successful sends leave the host log stack alone. Top-level context may
		// differ across restore, but errors and nested contexts remain strict.
		for (int variant = 0; variant < 5; ++variant) {
			const int recordDepth = variant == 1 || variant == 3 ? 1 : 0;
			const int replayDepth = variant == 4 ? 2 : 1 - recordDepth;
			const bool alerted = variant == 2 || variant == 3;
			auto contextualSend = [&](int depth) {
				for (int i = 0; i < depth; ++i)
					hlePushFuncDesc("sceNetAdhoc", "sceNetAdhocPdpSend");
				const auto *before = HLEGetFunctionBeingCalled();
				const int result = sceNetAdhocPdpSend(socketID, reinterpret_cast<const char *>(destination),
					peerPort, guestBuffer, 6, 0, 1);
				if (!alerted && !__NetAdhocPdpEffectsFailed(environment.effects) && HLEGetFunctionBeingCalled() != before)
					return (int)SCE_NET_ADHOC_ERROR_INVALID_ARG;
				for (int i = 0; i < depth; ++i)
					hleNoLogVoid();
				return result;
			};
			socket->flags = alerted ? ADHOC_F_ALERTSEND : 0;
			socket->alerted_flags = 0;
			const int startDowncount = currentMIPS->downcount;
			EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
			EXPECT_EQ_INT(contextualSend(recordDepth), alerted ? SCE_NET_ADHOC_ERROR_SOCKET_ALERTED : 0);
			if (!alerted) EXPECT_TRUE(takeSent("NEXTNB"));
			const int endDowncount = currentMIPS->downcount;
			EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
			EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
			currentMIPS->downcount = startDowncount;
			EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
			EXPECT_EQ_INT(contextualSend(replayDepth), variant < 2 ? 0 : SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
			EXPECT_TRUE(!HLEGetFunctionBeingCalled() && noSent());
			if (variant < 2) {
				EXPECT_EQ_INT(currentMIPS->downcount, endDowncount);
				EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
				EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
			} else {
				EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
				EXPECT_EQ_INT(currentMIPS->downcount, startDowncount);
				EXPECT_EQ_INT(socket->alerted_flags, 0);
				EXPECT_TRUE(__NetAdhocBeginPdpHeadRecovery(environment.effects, &error));
				currentMIPS->downcount = endDowncount;
				EXPECT_TRUE(__NetAdhocFinishPdpHeadRecovery(environment.effects, &error));
			}
			environment.effects.reset();
			socket->flags = 0;
			socket->alerted_flags = 0;
		}
		// Receive replay must preserve recorded bytes and leave later packets queued,
		// even when top-level host logging differs. Errors and nesting stay strict.
		for (int variant = 0; variant < 8; ++variant) {
			const bool empty = variant == 2 || variant == 3;
			const bool alerted = variant == 4 || variant == 5;
			const int recordDepth = variant % 2;
			const int replayDepth = variant >= 6 ? 2 : 1 - recordDepth;
			auto contextualReceive = [&](int depth) {
				for (int i = 0; i < depth; ++i)
					hlePushFuncDesc("sceNetAdhoc", "sceNetAdhocPdpRecv");
				const int result = sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1);
				for (int i = 0; i < depth; ++i)
					hleNoLogVoid();
				return result;
			};
			resetBuffer();
			socket->flags = alerted ? ADHOC_F_ALERTRECV : 0;
			socket->alerted_flags = 0;
			if (!empty && !alerted) EXPECT_TRUE(inject("RECV01"));
			const int startDowncount = currentMIPS->downcount;
			EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
			const int expectedResult = alerted ? SCE_NET_ADHOC_ERROR_SOCKET_ALERTED : empty ? SCE_NET_ADHOC_ERROR_WOULD_BLOCK : 0;
			EXPECT_EQ_INT(contextualReceive(recordDepth), expectedResult);
			const int endDowncount = currentMIPS->downcount;
			EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
			EXPECT_TRUE(inject("LATER1"));
			EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
			resetBuffer();
			currentMIPS->downcount = startDowncount;
			EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
			EXPECT_EQ_INT(contextualReceive(replayDepth), variant < 4 ? expectedResult : SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
			EXPECT_TRUE(!HLEGetFunctionBeingCalled());
			if (variant < 4) {
				EXPECT_EQ_INT(currentMIPS->downcount, endDowncount);
				EXPECT_EQ_INT(*capacity, empty ? 16 : 6);
				if (!empty) {
					EXPECT_TRUE(memcmp(guestBuffer, "RECV01", 6) == 0);
					EXPECT_TRUE(memcmp(guestMAC, &peerMAC, sizeof(peerMAC)) == 0 && *guestPort == peerPort);
				} else {
					EXPECT_TRUE(guestBuffer[0] == 0xCC && *guestPort == 0);
				}
				EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
				EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
			} else {
				EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
				EXPECT_EQ_INT(currentMIPS->downcount, startDowncount);
				EXPECT_EQ_INT(socket->alerted_flags, 0);
				EXPECT_EQ_INT(*capacity, 16);
				EXPECT_TRUE(__NetAdhocBeginPdpHeadRecovery(environment.effects, &error));
				currentMIPS->downcount = endDowncount;
				EXPECT_TRUE(__NetAdhocFinishPdpHeadRecovery(environment.effects, &error));
			}
			environment.effects.reset();
			socket->flags = socket->alerted_flags = 0;
			resetBuffer();
			EXPECT_EQ_INT(call(false), 0);
			EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "LATER1", 6) == 0 && noSent());
		}
		{
			// v1.0.6: an ended rollback match mutes its opponent both ways (the
			// game sees a disconnect); clearing the mute restores normal traffic.
			const auto *mac = reinterpret_cast<const uint8_t *>(&peerMAC);
			__NetAdhocMuteRollbackPeer(mac);
			EXPECT_TRUE(__NetAdhocRollbackPeerMuted(mac));
			EXPECT_EQ_INT(call(true), 0);  // reported as sent, never sent
			EXPECT_TRUE(noSent());
			EXPECT_TRUE(inject("MUTED1"));
			resetBuffer();
			EXPECT_EQ_INT(call(false), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
			const auto muted = __NetAdhocMutedPeerStats();
			EXPECT_TRUE(muted[0] == 1 && muted[1] == 1 && muted[2] == 1);
			__NetAdhocMuteRollbackPeer(nullptr);
			EXPECT_FALSE(__NetAdhocRollbackPeerMuted(mac));
			EXPECT_TRUE(inject("AFTER1"));
			resetBuffer();
			EXPECT_EQ_INT(call(false), 0);
			EXPECT_TRUE(*capacity == 6 && memcmp(guestBuffer, "AFTER1", 6) == 0);
			EXPECT_EQ_INT(call(true), 0);
			EXPECT_TRUE(takeSent("AFTER1"));
			// A replay that cannot finish is abandoned in place: its window
			// closes and later calls are live again.
			const int abandonDowncount = currentMIPS->downcount;
			EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
			EXPECT_EQ_INT(call(true), 0);
			EXPECT_TRUE(takeSent("AFTER1"));
			EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
			EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
			currentMIPS->downcount = abandonDowncount;
			EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
			EXPECT_TRUE(__NetAdhocAbandonPdpEffects(environment.effects, &error));
			EXPECT_FALSE(__NetAdhocAbandonPdpEffects(environment.effects, &error));  // no longer the owner
			environment.effects.reset();
			EXPECT_EQ_INT(call(true), 0);
			EXPECT_TRUE(takeSent("AFTER1"));
			EXPECT_TRUE(noSent());
		}
		// A logical input cut may differ in instruction cost, but never promotes
		// an incomplete journal, a pending network request or a changed transport.
		EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
		EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
		EXPECT_TRUE(__NetAdhocBeginPdpRestore(environment.effects, &error));
		EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
		const int logicalDowncount = currentMIPS->downcount;
		currentMIPS->downcount -= 100;
		EXPECT_TRUE(!__NetAdhocFinishPdpEffects(environment.effects, &error));
		const int changedDowncount = currentMIPS->downcount;
		PSP_CoreParameter().headLess = false;
		EXPECT_FALSE(__NetAdhocPdpRequestsQuiescent());
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		// A launch option alone cannot grant interactive snapshot access. The
		// verified coordinator must also own the current CPU execution cut.
		const auto previousCoreProbe = g_Config.sTekken6RollbackCoreProbe;
		g_Config.sTekken6RollbackCoreProbe = "core.json";
		const bool optionGrantedAccess = __NetAdhocPdpRequestsQuiescent() ||
			__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error);
		g_Config.sTekken6RollbackCoreProbe = previousCoreProbe;
		EXPECT_FALSE(optionGrantedAccess);
		PSP_CoreParameter().headLess = true;
		EXPECT_TRUE(__NetAdhocPdpRequestsQuiescent());
		const u64 logicalKey = ((u64)thread << 32) | (u32)socket->data.pdp.id;
		adhocSocketRequests[logicalKey] = request;
		EXPECT_FALSE(__NetAdhocPdpRequestsQuiescent());
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		adhocSocketRequests.clear();
		sendTargetPeers[logicalKey] = {};
		EXPECT_FALSE(__NetAdhocPdpRequestsQuiescent());
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		sendTargetPeers.clear();
		__KernelWaitCurThread(WAITTYPE_NET, socket->data.pdp.id, 0, 0, false, "Logical cut orphan wait");
		EXPECT_FALSE(__NetAdhocPdpRequestsQuiescent());
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		__KernelResumeThreadFromWait(thread, 0);
		EXPECT_TRUE(__NetAdhocPdpRequestsQuiescent());
		const auto logicalOffset = portOffset;
		++portOffset;
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		portOffset = logicalOffset;
		currentMIPS->downcount = logicalDowncount - usToCycles(1001);
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		currentMIPS->downcount = logicalDowncount + usToCycles(1001);
		EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		currentMIPS->downcount = changedDowncount;
		EXPECT_TRUE(!__NetAdhocPdpEffectsFailed(environment.effects));
		EXPECT_TRUE(__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
		EXPECT_EQ_INT(currentMIPS->downcount, changedDowncount);
		EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
		environment.effects.reset();
		EXPECT_TRUE(noSent());
		// Initial blocking syscalls still fail before any native operation.
		EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
		EXPECT_EQ_INT(call(true, 0), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
		EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects) && noSent());
		EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
		environment.effects.reset();
		currentMIPS->pc = previousPC;
		currentMIPS->r[MIPS_REG_RA] = previousRA;
		return true;
	};
	auto directInject = [&](const char *payload) {
		if (sendto(environment.peer, payload, 6, 0, reinterpret_cast<sockaddr *>(&localAddress), sizeof(localAddress)) != 6) {
			return false;
		}
		FD_ZERO(&readable);
		FD_SET(local->data.pdp.id, &readable);
		timeout = {2, 0};
		return select(local->data.pdp.id + 1, &readable, nullptr, nullptr, &timeout) == 1;
	};
	auto directSent = [&](const char *payload) {
		FD_ZERO(&readable);
		FD_SET(environment.peer, &readable);
		timeout = {2, 0};
		return select((int)environment.peer + 1, &readable, nullptr, nullptr, &timeout) == 1 &&
			recv(environment.peer, buffer, sizeof(buffer), 0) == 6 && memcmp(buffer, payload, 6) == 0;
	};
	auto noDirectSent = [&]() {
		FD_ZERO(&readable);
		FD_SET(environment.peer, &readable);
		timeout = {};
		return select((int)environment.peer + 1, &readable, nullptr, nullptr, &timeout) == 0;
	};
	EXPECT_TRUE(immediatePdp(replacement, mac, ntohs(peerAddress.sin_port), directInject, directSent, noDirectSent));

	// The same adapter receives bytes from real UDP and production relay clients.
	auto nativeInbox = [&](int socketID, const SceNetEtherAddr &peerMAC, u16 peerPort, auto inject) -> bool {
		struct FriendScope {
			SceNetAdhocctlPeerInfo *previous = friends;
			SceNetAdhocctlPeerInfo peer{};
			~FriendScope() { friends = previous; }
		} friendScope;
		friendScope.peer.mac_addr = peerMAC;
		friendScope.peer.ip_addr = htonl(INADDR_LOOPBACK);
		friendScope.peer.last_recv = 1;
		friendScope.peer.next = friends;
		friends = &friendScope.peer;
		auto *socket = adhocSockets[socketID - 1];
		const auto oldFlags = socket->flags;
		socket->flags = 0;
		Tekken6Rollback::OnlineInbox::MAC peer{};
		memcpy(peer.data(), &peerMAC, peer.size());
		const bool wasBusy = isAdhocctlBusy;
		isAdhocctlBusy = true;
		const bool rejectedBusy = __NetAdhocStartTekkenInputInbox("ULUS10466", socketID, peer, peerPort, 0) == 0;
		isAdhocctlBusy = wasBusy;
		EXPECT_TRUE(rejectedBusy);
		const auto token = __NetAdhocStartTekkenInputInbox("ULUS10466", socketID, peer, peerPort, 0);
		EXPECT_TRUE(token != 0);
		auto packet = TekkenInboxFixture();
		for (size_t i = 0; i < 12; ++i) {
			Tekken6Rollback::WriteWord(packet.data() + 30 + i * 4, 0x10203040U + (u32)i);
		}
		EXPECT_TRUE(inject(packet.data(), packet.size()));
		*capacity = 128;
		const int before = currentMIPS->downcount;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		EXPECT_EQ_INT(before - currentMIPS->downcount, usToCycles(50));
		EXPECT_TRUE(*capacity == packet.size() && memcmp(guestBuffer, packet.data(), packet.size()) == 0);
		Tekken6Rollback::OnlineInbox::Packet copied;
		EXPECT_TRUE(__NetAdhocPopTekkenInput(token, &copied));
		EXPECT_TRUE(copied.size == packet.size() && copied.receivedUs > 0 && memcmp(copied.bytes.data(), packet.data(), packet.size()) == 0);
		// Use the actual host-inbox copy from the native UDP/relay receive,
		// not a manually decoded input, to correct two GGPO predictions.
		for (int localSlot : {1, 2}) {
			uint32_t modelFrame = 0;
			std::array<GGPORollback::Inputs, 2> observed{};
			GGPORollback::Callbacks callbacks;
			callbacks.save = [&](int frame, std::vector<uint8_t> &out) {
				if (modelFrame != (uint32_t)frame) return false;
				out.resize(sizeof(modelFrame)); memcpy(out.data(), &modelFrame, sizeof(modelFrame)); return true;
			};
			callbacks.load = [&](const std::vector<uint8_t> &in) {
				if (in.size() != sizeof(modelFrame)) return false;
				memcpy(&modelFrame, in.data(), sizeof(modelFrame)); return true;
			};
			callbacks.advance = [&](const GGPORollback::Inputs &inputs, bool) {
				if (modelFrame >= observed.size()) return false;
				observed[modelFrame++] = inputs; return true;
			};
			GGPORollback::Session ggpo({"ULUS10466", 0, localSlot, 8, 0}, std::move(callbacks));
			EXPECT_TRUE(ggpo.Step({}) == GGPORollback::StepResult::Advanced && ggpo.Step({}) == GGPORollback::StepResult::Advanced);
			GGPORollback::PacketReceiveStats counts;
			EXPECT_TRUE(ggpo.ReceiveNativePacket(copied.bytes.data(), copied.size, 0, &counts) == GGPORollback::PacketReceiveResult::Processed);
			EXPECT_TRUE(counts.accepted == 2 && counts.duplicates == 0 && counts.outsideWindow == 0);
			EXPECT_TRUE(ggpo.Correct() && modelFrame == 2 && ggpo.GetStats().lastCorrectionFrames == 2);
			EXPECT_TRUE(Tekken6Rollback::ReadWord(observed[0][2 - localSlot].data()) == 0x10203040U &&
				Tekken6Rollback::ReadWord(observed[1][2 - localSlot].data()) == 0x10203046U);
			EXPECT_TRUE(ggpo.ReceiveNativePacket(copied.bytes.data(), copied.size, 0, &counts) == GGPORollback::PacketReceiveResult::Processed);
			EXPECT_TRUE(counts.accepted == 0 && counts.duplicates == 2 && counts.outsideWindow == 0);
		}
		Tekken6Rollback::RemoteInputs<16> actual;
		EXPECT_TRUE(actual.Reset("ULUS10466", 0, 0, 4));
		EXPECT_TRUE(actual.ReceivePacket(copied.bytes.data(), copied.size) == Tekken6Rollback::RemoteInputs<16>::ReceiveResult::Accepted);
		EXPECT_TRUE(actual.ConfirmedEnd() == 2);
		Tekken6Rollback::Input decodedInput;
		EXPECT_TRUE(actual.TakeNext(&decodedInput) && decodedInput.words[0] == 0x10203040U && decodedInput.words[5] == 0x10203045U);
		EXPECT_TRUE(actual.TakeNext(&decodedInput) && decodedInput.words[0] == 0x10203046U && decodedInput.words[5] == 0x1020304BU);
		*capacity = 128;
		const auto initialMAC = *guestMAC;
		const auto initialPort = *guestPort;
		std::array<u8, 128> initialBytes;
		memcpy(initialBytes.data(), guestBuffer, initialBytes.size());
		EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
		EXPECT_TRUE(inject(packet.data(), packet.size()));
		AdhocSocketRequest pending{PDP_RECV, socketID, guestBuffer, capacity, 0,
			(u64)(time_now_d() * 1000000.0), guestMAC, guestPort};
		s64 result = -1;
		EXPECT_EQ_INT(DoBlockingPdpRecv(pending, result), 0);
		EXPECT_TRUE(result == 0 && *capacity == packet.size());
		EXPECT_TRUE(__NetAdhocTekkenInputInboxStatus().pending == 1);
		EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
		memcpy(guestBuffer, initialBytes.data(), initialBytes.size());
		*guestMAC = initialMAC; *guestPort = initialPort; *capacity = 128;
		EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
		result = -1;
		EXPECT_EQ_INT(DoBlockingPdpRecv(pending, result), 0);
		EXPECT_TRUE(result == 0 && *capacity == packet.size() && memcmp(guestBuffer, packet.data(), packet.size()) == 0);
		EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
		EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
		environment.effects.reset();
		// Replaying the receive cannot append a second copy or rewind host arrivals.
		EXPECT_TRUE(__NetAdhocTekkenInputInboxStatus().pending == 1 && __NetAdhocTekkenInputInboxStatus().accepted == 2);
		SceNetAdhocctlConnectPacketS2C changedPeer{};
		changedPeer.mac = peerMAC;
		changedPeer.ip = htonl(INADDR_LOOPBACK);
		friendScope.peer.port_offset = (isOriPort && !isPrivateIP(changedPeer.ip)) ? 0 : portOffset;
		memcpy(changedPeer.name.data, "refreshed nickname", sizeof("refreshed nickname"));
		addFriend(&changedPeer);
		// Repeated announcements of the same live route preserve queued inputs.
		EXPECT_TRUE(__NetAdhocTekkenInputInboxStatus().active && __NetAdhocTekkenInputInboxStatus().pending == 1);
		EXPECT_TRUE(__NetAdhocTekkenInputInboxStatus().accepted == 2);
		EXPECT_TRUE(__NetAdhocPopTekkenInput(token, &copied));
		// A changed endpoint must still invalidate the binding, even for one MAC.
		changedPeer.ip = htonl(INADDR_LOOPBACK + 1);
		addFriend(&changedPeer);
		EXPECT_TRUE(!__NetAdhocTekkenInputInboxStatus().active && __NetAdhocTekkenInputInboxStatus().pending == 0);
		EXPECT_TRUE(!__NetAdhocPopTekkenInput(token, &copied));
		changedPeer.ip = htonl(INADDR_LOOPBACK);
		addFriend(&changedPeer);
		// Ending host capture must leave the game's normal receive path working.
		EXPECT_TRUE(inject(packet.data(), packet.size()));
		*capacity = 128;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		EXPECT_TRUE(*capacity == packet.size() && memcmp(guestBuffer, packet.data(), packet.size()) == 0);
		EXPECT_TRUE(__NetAdhocStopTekkenInputInbox(token));
		// Rejected native UDP/relay bytes remain available only as diagnostics.
		const auto failureToken = __NetAdhocStartTekkenInputInbox("ULUS10466", socketID, peer, peerPort, 0);
		EXPECT_TRUE(failureToken != 0);
		packet[80] = 0;
		EXPECT_TRUE(inject(packet.data(), packet.size()));
		*capacity = 128;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		EXPECT_TRUE(*capacity == packet.size() && memcmp(guestBuffer, packet.data(), packet.size()) == 0);
		Tekken6Rollback::OnlineInbox::FailureSample failure;
		EXPECT_TRUE(__NetAdhocTekkenInputFailure(failureToken, &failure));
		EXPECT_TRUE(!failure.inputBody && failure.observedSize == packet.size() && failure.packet.size == packet.size());
		EXPECT_TRUE(memcmp(failure.packet.bytes.data(), packet.data(), packet.size()) == 0);
		EXPECT_TRUE(!__NetAdhocPopTekkenInput(failureToken, &copied) && __NetAdhocStopTekkenInputInbox(failureToken));
		EXPECT_TRUE(!__NetAdhocTekkenInputFailure(failureToken, &failure));
		const Tekken6Rollback::OnlineInbox::PrivateSession privateSession{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
		const auto wrappedToken = __NetAdhocStartTekkenInputInbox("ULUS10466", socketID, peer, peerPort, 0, privateSession, 7);
		EXPECT_TRUE(wrappedToken != 0);
		packet[80] = 0xAD;
		std::array<uint8_t, 114> wrapped{};
		Tekken6Rollback::WriteWord(wrapped.data(), 0x50473654); Tekken6Rollback::WriteWord(wrapped.data() + 4, 0x2001);
		std::copy(privateSession.begin(), privateSession.end(), wrapped.begin() + 8);
		Tekken6Rollback::WriteWord(wrapped.data() + 24, 8); Tekken6Rollback::WriteWord(wrapped.data() + 28, (u32)packet.size());
		std::copy(packet.begin(), packet.end(), wrapped.begin() + 32);
		// A previous/other match stays visible to the ISO, but never becomes input.
		EXPECT_TRUE(inject(wrapped.data(), wrapped.size())); *capacity = 128;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		EXPECT_TRUE(*capacity == wrapped.size() && !__NetAdhocPopTekkenInput(wrappedToken, &copied));
		EXPECT_TRUE(__NetAdhocTekkenInputInboxStatus().active);
		Tekken6Rollback::WriteWord(wrapped.data() + 24, 7);
		EXPECT_TRUE(inject(wrapped.data(), wrapped.size())); *capacity = 128;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		EXPECT_TRUE(*capacity == wrapped.size() && memcmp(guestBuffer, wrapped.data(), wrapped.size()) == 0);
		EXPECT_TRUE(__NetAdhocPopTekkenInput(wrappedToken, &copied) && copied.size == packet.size());
		EXPECT_TRUE(memcmp(copied.bytes.data(), packet.data(), packet.size()) == 0 && __NetAdhocStopTekkenInputInbox(wrappedToken));
		struct RollbackSetting {
			bool previous = g_Config.bEnableTekken6Rollback;
			~RollbackSetting() { g_Config.bEnableTekken6Rollback = previous; }
		} rollbackSetting;
		g_Config.bEnableTekken6Rollback = true;
		EXPECT_TRUE(inject(wrapped.data(), wrapped.size())); *capacity = 128;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		// TEST 50 removes T6GP before the game hook returns. Resolve only the
		// exact native receive, then bind the inbox to that explicit room.
		Tekken6Rollback::OnlineInbox::PrivateSession resolved{};
		u32 resolvedEpoch = 0;
		EXPECT_TRUE(__NetAdhocResolveTekkenPrivateReceive(socketID, peer, peerPort,
			packet.data(), packet.size(), &resolved, &resolvedEpoch));
		EXPECT_TRUE(resolved == privateSession && resolvedEpoch == 7);
		const auto resolvedToken = __NetAdhocStartTekkenInputInbox("ULUS10466", socketID, peer, peerPort, 0, resolved, resolvedEpoch);
		EXPECT_TRUE(resolvedToken != 0);
		EXPECT_TRUE(inject(wrapped.data(), wrapped.size())); *capacity = 128;
		EXPECT_EQ_INT(sceNetAdhocPdpRecv(socketID, guestMAC, guestPort, guestBuffer, capacity, 0, 1), 0);
		EXPECT_TRUE(__NetAdhocTekkenInputInboxStatus().active && __NetAdhocPopTekkenInput(resolvedToken, &copied));
		EXPECT_TRUE(copied.size == packet.size() && !memcmp(copied.bytes.data(), packet.data(), packet.size()));
		EXPECT_TRUE(__NetAdhocStopTekkenInputInbox(resolvedToken));
		socket->flags = oldFlags;
		return true;
	};
	auto injectUdpInput = [&](const uint8_t *payload, size_t size) {
		if (sendto(environment.peer, reinterpret_cast<const char *>(payload), (int)size, 0, reinterpret_cast<sockaddr *>(&localAddress), sizeof(localAddress)) != size) { return false; }
		FD_ZERO(&readable); FD_SET(local->data.pdp.id, &readable); timeout = {2, 0};
		return select(local->data.pdp.id + 1, &readable, nullptr, nullptr, &timeout) == 1;
	};
	EXPECT_TRUE(nativeInbox(replacement, mac, ntohs(peerAddress.sin_port), injectUdpInput));
	EXPECT_EQ_INT(NetAdhocPdp_Delete(replacement, 0), 0);

	// Use the production relay client against an ephemeral loopback wire fixture.
	// The fixture forwards PDP headers/payloads; it is not the deployed relay server.
	using HostSocket = decltype(environment.peer);
	auto ready = [](HostSocket socket, bool write) {
		fd_set sockets;
		FD_ZERO(&sockets);
		FD_SET(socket, &sockets);
		timeval timeout{2, 0};
		return select((int)socket + 1, write ? nullptr : &sockets, write ? &sockets : nullptr, nullptr, &timeout) == 1;
	};
	auto transfer = [&](HostSocket socket, void *buffer, size_t size, bool write) {
		auto *bytes = static_cast<char *>(buffer);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		while (size != 0 && std::chrono::steady_clock::now() < deadline) {
			if (!ready(socket, write)) {
				return false;
			}
			const int count = write ? send(socket, bytes, (int)size, MSG_NOSIGNAL) : recv(socket, bytes, (int)size, 0);
			if (count <= 0) {
				return false;
			}
			bytes += count;
			size -= count;
		}
		return size == 0;
	};
	auto waitUntil = [](const auto &predicate) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		while (!predicate()) {
			if (std::chrono::steady_clock::now() >= deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return true;
	};
	const HostSocket listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	environment.relaySockets.push_back(listener);
	EXPECT_TRUE(listener != INVALID_SOCKET);
	sockaddr_in relayAddress{};
	relayAddress.sin_family = AF_INET;
	relayAddress.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(bind(listener, reinterpret_cast<sockaddr *>(&relayAddress), sizeof(relayAddress)), 0);
	EXPECT_EQ_INT(listen(listener, 2), 0);
	length = sizeof(relayAddress);
	EXPECT_EQ_INT(getsockname(listener, reinterpret_cast<sockaddr *>(&relayAddress), &length), 0);
	aemu_post_office_init();
	const aemu_post_office_sock_addr relayEndpoint{relayAddress.sin_addr.s_addr, relayAddress.sin_port};
	int relayStatus = -1;
	void *relayHandle = pdp_create_v4(&relayEndpoint, reinterpret_cast<const char *>(&mac), 4201, &relayStatus);
	EXPECT_EQ_INT(relayStatus, AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(relayHandle != nullptr);
	// Only the HLE metadata is supplied by the fixture; no production endpoint override.
	serverHasRelay = true;
	local = static_cast<AdhocSocket *>(calloc(1, sizeof(AdhocSocket)));
	EXPECT_TRUE(local != nullptr);
	adhocSockets[id - 1] = local;
	local->type = SOCK_PDP;
	local->data.pdp.id = 2048 + id - 1;
	local->data.pdp.laddr = mac;
	local->data.pdp.lport = 4201;
	local->postofficeHandle = relayHandle;
	EXPECT_TRUE(ready(listener, false));
	const HostSocket relayLocal = accept(listener, nullptr, nullptr);
	environment.relaySockets.push_back(relayLocal);
	EXPECT_TRUE(relayLocal != INVALID_SOCKET);
	aemu_postoffice_init localInit{};
	EXPECT_TRUE(transfer(relayLocal, &localInit, sizeof(localInit), false));
	EXPECT_EQ_INT(localInit.init_type, AEMU_POSTOFFICE_INIT_PDP);
	EXPECT_EQ_INT(localInit.sport, 4201);
	EXPECT_TRUE(memcmp(localInit.src_addr, &mac, 6) == 0);
	SceNetEtherAddr remoteMAC = mac;
	remoteMAC.data[5] = 2;
	environment.relayPeer = pdp_create_v4(&relayEndpoint, reinterpret_cast<const char *>(&remoteMAC), 4202, &relayStatus);
	EXPECT_EQ_INT(relayStatus, AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(environment.relayPeer != nullptr && ready(listener, false));
	const HostSocket relayRemote = accept(listener, nullptr, nullptr);
	environment.relaySockets.push_back(relayRemote);
	EXPECT_TRUE(relayRemote != INVALID_SOCKET);
	aemu_postoffice_init remoteInit{};
	EXPECT_TRUE(transfer(relayRemote, &remoteInit, sizeof(remoteInit), false));
	EXPECT_EQ_INT(remoteInit.sport, 4202);
	EXPECT_TRUE(memcmp(remoteInit.src_addr, &remoteMAC, 6) == 0);
	// Coalesced writes preserve exact framing across empty, native input-sized,
	// maximum-sized and back-to-back datagrams. Rejected lengths emit no header.
	std::vector<char> outbound(AEMU_POSTOFFICE_PDP_BLOCK_MAX), inbound(outbound.size());
	for (size_t i = 0; i < outbound.size(); ++i) outbound[i] = (char)(i * 37 + 11);
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, outbound.data(), -1, true), AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY);
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, outbound.data(), (int)outbound.size() + 1, true), AEMU_POSTOFFICE_CLIENT_OUT_OF_MEMORY);
	for (int size : {0, 1, 76, 472, 1024, AEMU_POSTOFFICE_PDP_BLOCK_MAX, 472, 76}) {
		EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, outbound.data(), size, true), AEMU_POSTOFFICE_CLIENT_OK);
		aemu_postoffice_pdp header{};
		EXPECT_TRUE(transfer(relayRemote, &header, sizeof(header), false));
		EXPECT_TRUE(header.size == size && header.port == 4201 && !memcmp(header.addr, &mac, 6));
		if (size) {
			EXPECT_TRUE(transfer(relayRemote, inbound.data(), size, false));
			EXPECT_TRUE(!memcmp(inbound.data(), outbound.data(), size));
		}
		EXPECT_FALSE(static_cast<pdp_session *>(environment.relayPeer)->sending);
	}
	// Host controls use two additional connections. Native guest data stays on
	// relayLocal/relayRemote and must not be consumed by either host channel.
	using Channel = GGPORollback::RelayControlChannel;
	Channel::MAC leftMAC, rightMAC;
	memcpy(leftMAC.data(), &mac, 6); memcpy(rightMAC.data(), &remoteMAC, 6);
	const std::array<uint8_t, 16> room{1, 2, 3, 4};
	Channel hostLeft, hostRight;
	const auto leftPort = Tekken6Rollback::RelayControlDatagram::CONTROL_PORT;
	const auto rightPort = Tekken6Rollback::RelayControlDatagram::CONTROL_PORT;
	EXPECT_TRUE(hostLeft.Open(relayEndpoint.addr, relayEndpoint.port, leftMAC, leftPort, rightMAC, rightPort, room, 42));
	EXPECT_TRUE(ready(listener, false));
	HostSocket controlLeft = accept(listener, nullptr, nullptr); environment.relaySockets.push_back(controlLeft);
	EXPECT_TRUE(controlLeft != INVALID_SOCKET);
	aemu_postoffice_init controlInit{};
	EXPECT_TRUE(transfer(controlLeft, &controlInit, sizeof(controlInit), false) && controlInit.sport == leftPort);
	EXPECT_TRUE(hostRight.Open(relayEndpoint.addr, relayEndpoint.port, rightMAC, rightPort, leftMAC, leftPort, room, 42));
	EXPECT_TRUE(ready(listener, false));
	const HostSocket controlRight = accept(listener, nullptr, nullptr); environment.relaySockets.push_back(controlRight);
	EXPECT_TRUE(controlRight != INVALID_SOCKET);
	EXPECT_TRUE(transfer(controlRight, &controlInit, sizeof(controlInit), false) && controlInit.sport == rightPort);
	auto forwardControl = [&](HostSocket from, HostSocket to, const Channel::MAC &source, uint16_t sourcePort,
		const Channel::MAC &destination, uint16_t destinationPort, bool staleRoom = false) {
		aemu_postoffice_pdp header{};
		if (!transfer(from, &header, sizeof(header), false) || memcmp(header.addr, destination.data(), 6) || header.port != destinationPort ||
			header.size > Tekken6Rollback::RelayControlDatagram::HEADER_BYTES + 256) return false;
		std::array<uint8_t, Tekken6Rollback::RelayControlDatagram::HEADER_BYTES + 256> bytes{};
		if (!transfer(from, bytes.data(), header.size, false) || Tekken6Rollback::ReadWord(bytes.data()) != 0x43523654) return false;
		if (staleRoom) bytes[8] ^= 1;
		memcpy(header.addr, source.data(), 6); header.port = sourcePort;
		return transfer(to, &header, sizeof(header), true) && transfer(to, bytes.data(), header.size, true);
	};
	GGPORollback::RelayHandshakeMessage leftHello;
	leftHello.roomToken = room; leftHello.session[0] = 10; leftHello.roundEpoch = 42; leftHello.firstSequence = 600;
	leftHello.profileDigest[0] = 1; leftHello.checkpointDigest[0] = 2; leftHello.slot = 1;
	leftHello.delayFrames = 1; leftHello.kind = GGPORollback::RelayHandshakeMessage::HELLO;
	auto rightHello = leftHello; rightHello.slot = 2;
	GGPORollback::RelayHandshakeAgreement leftAgreement(leftHello), rightAgreement(rightHello);
	GGPORollback::RelayHandshakeMessage::Packet hello;
	EXPECT_TRUE(leftHello.Encode(&hello));
	EXPECT_TRUE(hostLeft.Send(hello.data(), hello.size()) == Channel::SendResult::Sent);
	EXPECT_TRUE(forwardControl(controlLeft, controlRight, leftMAC, leftPort, rightMAC, rightPort, true));
	Channel::Body hostBody; hostBody.fill(0xCC);
	size_t hostLength = 123;
	EXPECT_TRUE(waitUntil([&]() { return ready(controlRight, true); }));
	EXPECT_TRUE(hostRight.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Empty);
	EXPECT_TRUE(hostLength == 123 && hostBody[0] == 0xCC);  // A stale room cannot modify output.
	EXPECT_TRUE(hostLeft.Send(hello.data(), hello.size()) == Channel::SendResult::Sent);
	EXPECT_TRUE(forwardControl(controlLeft, controlRight, leftMAC, leftPort, rightMAC, rightPort));
	EXPECT_TRUE(waitUntil([&]() { return hostRight.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Packet; }));
	EXPECT_TRUE(hostLength == hello.size() && !memcmp(hostBody.data(), hello.data(), hello.size()));
	EXPECT_TRUE(rightAgreement.Receive(hostBody.data(), hostLength) && !rightAgreement.Ready());
	rightHello.kind = rightAgreement.NextKind();
	EXPECT_TRUE(rightHello.Encode(&hello));
	EXPECT_TRUE(hostRight.Send(hello.data(), hello.size()) == Channel::SendResult::Sent);
	rightAgreement.Sent(rightHello.kind);
	EXPECT_TRUE(!rightAgreement.Ready());
	EXPECT_TRUE(forwardControl(controlRight, controlLeft, rightMAC, rightPort, leftMAC, leftPort));
	EXPECT_TRUE(waitUntil([&]() { return hostLeft.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Packet; }));
	EXPECT_TRUE(leftAgreement.Receive(hostBody.data(), hostLength) && !leftAgreement.Ready());
	leftHello.kind = leftAgreement.NextKind();
	EXPECT_TRUE(leftHello.Encode(&hello));
	EXPECT_TRUE(hostLeft.Send(hello.data(), hello.size()) == Channel::SendResult::Sent);
	leftAgreement.Sent(leftHello.kind);
	EXPECT_TRUE(leftAgreement.Ready());
	EXPECT_TRUE(forwardControl(controlLeft, controlRight, leftMAC, leftPort, rightMAC, rightPort));
	EXPECT_TRUE(waitUntil([&]() { return hostRight.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Packet; }));
	EXPECT_TRUE(rightAgreement.Receive(hostBody.data(), hostLength) && rightAgreement.Ready());
	// Losing only the auxiliary TCP connection preserves native game sockets,
	// room/epoch filtering and the existing readiness agreement across recovery.
	for (auto &socket : environment.relaySockets) if (socket == controlLeft) socket = INVALID_SOCKET;
	closesocket(controlLeft);
	EXPECT_TRUE(waitUntil([&]() { return !hostLeft.IsOpen(); }));
	EXPECT_FALSE(hostLeft.Open(relayEndpoint.addr, relayEndpoint.port, leftMAC, leftPort, rightMAC, rightPort, room, 43));
	hostBody.fill(0xCC); hostLength = 123;
	EXPECT_TRUE(hostLeft.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Empty);
	EXPECT_TRUE(hostLength == 123 && hostBody[0] == 0xCC);
	EXPECT_TRUE(waitUntil([&]() { return hostLeft.MaintainConnection() && ready(listener, false) && hostLeft.IsOpen(); }));
	controlLeft = accept(listener, nullptr, nullptr); environment.relaySockets.push_back(controlLeft);
	EXPECT_TRUE(controlLeft != INVALID_SOCKET && transfer(controlLeft, &controlInit, sizeof(controlInit), false));
	EXPECT_TRUE(controlInit.sport == leftPort && !memcmp(controlInit.src_addr, leftMAC.data(), 6));
	EXPECT_TRUE(leftAgreement.Ready() && rightAgreement.Ready());
	EXPECT_TRUE(hostLeft.Send(hello.data(), hello.size()) == Channel::SendResult::Sent);
	EXPECT_TRUE(forwardControl(controlLeft, controlRight, leftMAC, leftPort, rightMAC, rightPort, true));
	EXPECT_TRUE(waitUntil([&]() { return ready(controlRight, true); }));
	EXPECT_TRUE(hostRight.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Empty);
	EXPECT_TRUE(hostLeft.Send(hello.data(), hello.size()) == Channel::SendResult::Sent);
	EXPECT_TRUE(forwardControl(controlLeft, controlRight, leftMAC, leftPort, rightMAC, rightPort));
	EXPECT_TRUE(waitUntil([&]() { return hostRight.Receive(&hostBody, &hostLength) == Channel::ReceiveResult::Packet; }));
	EXPECT_TRUE(hostLength == hello.size() && !memcmp(hostBody.data(), hello.data(), hello.size()));
	EXPECT_TRUE(pdp_peek_next_size(relayHandle) == 0 && pdp_peek_next_size(environment.relayPeer) == 0);

	auto readPeerPacket = [&](aemu_postoffice_pdp *header, char *payload) {
		return transfer(relayRemote, header, sizeof(*header), false) && header->size == 6 &&
			memcmp(header->addr, &mac, 6) == 0 && header->port == 4201 && transfer(relayRemote, payload, 6, false);
	};
	auto *session = static_cast<pdp_session *>(relayHandle);
	auto queuedState = [&]() {
		return std::array<int, 6>{session->sock, session->recv_ring_buf_start, session->recv_ring_buf_used,
			session->buffered_data, session->bytes_till_next_header, session->last_block_size};
	};
	AdhocPdpCheckpointPtr relayCheckpoint;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&relayCheckpoint, &error));
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, "QUEUED", 6, true), AEMU_POSTOFFICE_CLIENT_OK);
	aemu_postoffice_pdp wireHeader{};
	char wirePayload[6];
	EXPECT_TRUE(readPeerPacket(&wireHeader, wirePayload));
	EXPECT_TRUE(memcmp(wirePayload, "QUEUED", 6) == 0);
	memcpy(wireHeader.addr, &remoteMAC, 6);
	wireHeader.port = 4202;
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, sizeof(wireHeader), true));
	EXPECT_TRUE(transfer(relayLocal, wirePayload, sizeof(wirePayload), true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_peek_next_size(relayHandle) == 6; }));
	EXPECT_EQ_INT(session->buffered_data, 6);
	const auto queued = queuedState();
	// Readiness pacing can repeat this relay peek without consuming payload or
	// changing the logical guest socket/checkpoint state.
	EXPECT_EQ_INT(pdp_peek_next_size(relayHandle), 6);
	EXPECT_TRUE(queuedState() == queued);
	local->flags = 91;
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_EQ_INT(local->flags, 0);
	EXPECT_TRUE(queuedState() == queued);
	// A partial TCP header must remain in the native queue across restoration.
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, "FUTURE", 6, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(readPeerPacket(&wireHeader, wirePayload));
	EXPECT_TRUE(memcmp(wirePayload, "FUTURE", 6) == 0);
	memcpy(wireHeader.addr, &remoteMAC, 6);
	wireHeader.port = 4202;
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, 5, true));
	EXPECT_TRUE(ready(session->sock, false));
	EXPECT_EQ_INT(pdp_peek_next_size(relayHandle), 6);
	const auto partialHeader = queuedState();
	// Failure diagnostics must not consume the partial host header or mutate
	// retained reassembly state, guest flags, and the socket's nonblocking mode.
	const auto diagnosticFlags = std::array<int, 3>{local->flags, local->alerted_flags, local->nonblocking};
	for (int sample = 0; sample < 32; ++sample) {
		const auto tcp = __NetAdhocTekkenRelayTCPDiagnostics();
		EXPECT_TRUE(tcp.size() == 1 && tcp[0][0] == id && tcp[0][1] == session->sock);
#if PPSSPP_PLATFORM(ANDROID) || PPSSPP_PLATFORM(LINUX)
		EXPECT_TRUE(tcp[0][2] >= 104 && tcp[0][3] == 1);
#else
		EXPECT_TRUE(tcp[0][2] == -1 && tcp[0][3] == -1);
#endif
		EXPECT_TRUE(queuedState() == partialHeader);
		EXPECT_TRUE((std::array<int, 3>{local->flags, local->alerted_flags, local->nonblocking} == diagnosticFlags));
	}
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_TRUE(queuedState() == partialHeader);
	char peek[sizeof(wireHeader)];
	EXPECT_EQ_INT(recv(session->sock, peek, sizeof(peek), MSG_PEEK), 5);
	EXPECT_TRUE(memcmp(peek, &wireHeader, 5) == 0);
	// Also preserve a payload partly drained into the relay client's ring buffer.
	EXPECT_TRUE(transfer(relayLocal, reinterpret_cast<char *>(&wireHeader) + 5, sizeof(wireHeader) - 5, true));
	EXPECT_TRUE(transfer(relayLocal, wirePayload, 2, true));
	EXPECT_TRUE(waitUntil([&]() {
		pdp_peek_next_size(relayHandle);
		return session->bytes_till_next_header == 4;
	}));
	const auto partialPayload = queuedState();
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_TRUE(queuedState() == partialPayload);
	EXPECT_TRUE(transfer(relayLocal, wirePayload + 2, 4, true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_buffered_data_size(relayHandle) == 12; }));
	// Buffer-too-small must leave both packets intact and in their original order.
	SceNetEtherAddr sender{};
	int senderPort = 0;
	int bytes = 2;
	EXPECT_EQ_INT(pdp_recv(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC);
	EXPECT_EQ_INT(bytes, 6);
	const auto truncated = queuedState();
	// Peeking payload bytes must preserve the queued datagram and order, also
	// after a truncated peek. This is used to validate a host round envelope.
	bytes = 2;
	EXPECT_EQ_INT(pdp_peek_packet(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes), AEMU_POSTOFFICE_CLIENT_SESSION_DATA_TRUNC);
	EXPECT_EQ_INT(bytes, 6);
	for (int peek = 0; peek < 2; ++peek) {
		bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_peek_packet(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes), AEMU_POSTOFFICE_CLIENT_OK);
		EXPECT_TRUE(bytes == 6 && memcmp(buffer, "QUEUED", 6) == 0 && senderPort == 4202);
		EXPECT_TRUE(queuedState() == truncated);
	}
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_TRUE(queuedState() == truncated);
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 6 && memcmp(buffer, "QUEUED", 6) == 0 && memcmp(&sender, &remoteMAC, 6) == 0 && senderPort == 4202);
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 6 && memcmp(buffer, "FUTURE", 6) == 0);
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_EQ_INT(pdp_peek_next_size(relayHandle), 0);
	// Rebind a pending relay receive to the same real kernel wait.
	const u64 relayKey = ((u64)thread << 32) | (u32)local->data.pdp.id;
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "Relay checkpoint test");
	request = {PDP_RECV, id, Memory::GetPointerWriteUnchecked(0x08801000), capacity, 10000,
		(u64)(time_now_d() * 1000000.0), reinterpret_cast<SceNetEtherAddr *>(Memory::GetPointerWriteUnchecked(0x08800110)),
		reinterpret_cast<u16_le *>(Memory::GetPointerWriteUnchecked(0x08800120))};
	adhocSocketRequests.emplace(relayKey, request);
	AdhocPdpCheckpointPtr relayWaiting;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&relayWaiting, &error));
	adhocSocketRequests.clear();
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(relayWaiting, &error));
	EXPECT_TRUE(adhocSocketRequests.at(relayKey).buffer == request.buffer && adhocSocketRequests.at(relayKey).length == capacity);
	__KernelResumeThreadFromWait(thread, 0);
	adhocSocketRequests.clear();
	// Measure an actual peer echo through both production relay client sessions.
	// These metrics are fixture-local and never activate the gameplay overlay.
	RollbackMetrics relayMetrics;
	const auto metricsSession = relayMetrics.BeginSession(42);
	EXPECT_TRUE(relayMetrics.SetGameplayActive(metricsSession, true));
	const auto probeSent = RollbackMetrics::Clock::now();
	EXPECT_TRUE(relayMetrics.RecordProbeSent(metricsSession, 42, 1, probeSent));
	EXPECT_EQ_INT(pdp_send(relayHandle, reinterpret_cast<const char *>(&remoteMAC), 4202, "PING01", 6, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(wireHeader.size == 6 && wireHeader.port == 4202 && memcmp(wireHeader.addr, &remoteMAC, 6) == 0);
	EXPECT_TRUE(transfer(relayLocal, wirePayload, 6, false));
	EXPECT_TRUE(memcmp(wirePayload, "PING01", 6) == 0);
	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	memcpy(wireHeader.addr, &mac, 6);
	wireHeader.port = 4201;
	EXPECT_TRUE(transfer(relayRemote, &wireHeader, sizeof(wireHeader), true));
	EXPECT_TRUE(transfer(relayRemote, wirePayload, 6, true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_peek_next_size(environment.relayPeer) == 6; }));
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(environment.relayPeer, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 6 && memcmp(buffer, "PING01", 6) == 0 && memcmp(&sender, &mac, 6) == 0 && senderPort == 4201);
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, buffer, bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(readPeerPacket(&wireHeader, wirePayload));
	std::this_thread::sleep_for(std::chrono::milliseconds(15));
	memcpy(wireHeader.addr, &remoteMAC, 6);
	wireHeader.port = 4202;
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, sizeof(wireHeader), true));
	EXPECT_TRUE(transfer(relayLocal, wirePayload, 6, true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_peek_next_size(relayHandle) == 6; }));
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 6 && memcmp(buffer, "PING01", 6) == 0 && memcmp(&sender, &remoteMAC, 6) == 0 && senderPort == 4202);
	const auto probeReceived = RollbackMetrics::Clock::now();
	EXPECT_TRUE(relayMetrics.RecordProbeReply(metricsSession, 42, 1, probeReceived));
	const auto measured = relayMetrics.Read(probeReceived);
	const auto expectedMs = (std::chrono::duration_cast<std::chrono::microseconds>(probeReceived - probeSent).count() + 500) / 1000;
	EXPECT_TRUE(measured.active && measured.pingMs.has_value());
	EXPECT_EQ_INT(*measured.pingMs, expectedMs);
	EXPECT_TRUE(*measured.pingMs >= 25 && !measured.delayFrames.has_value());
	EXPECT_TRUE(!relayMetrics.RecordProbeReply(metricsSession, 42, 1, probeReceived));

	// Exercise the actual HLE pending-callback dispatch, not a substitute live lambda.
	*capacity = 16;
	memset(request.buffer, 0xCC, 16);
	*request.remoteMAC = {};
	*request.remotePort = 0;
	request.timeout = 0;
	request.startTime = (u64)(time_now_d() * 1000000.0);
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "PDP effect callback test");
	adhocSocketRequests[relayKey] = request;
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	AdhocPdpEffectWindowPtr another;
	EXPECT_TRUE(!__NetAdhocStartPdpEffects(&another, &error) && !another);
	s64 callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), -1);
	EXPECT_TRUE(!__NetAdhocPdpEffectsFailed(environment.effects));
	// Timeout decisions must be recorded rather than recomputed from replay wall time.
	request.timeout = 1;
	request.startTime = (u64)(time_now_d() * 1000000.0) - 10000;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), 0);
	const s64 timeoutResult = callbackResult;
	EXPECT_EQ_INT(timeoutResult, SCE_NET_ADHOC_ERROR_TIMEOUT);
	request.timeout = 0;
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, "REC001", 6, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(readPeerPacket(&wireHeader, wirePayload));
	memcpy(wireHeader.addr, &remoteMAC, 6);
	wireHeader.port = 4202;
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, sizeof(wireHeader), true));
	EXPECT_TRUE(transfer(relayLocal, wirePayload, 6, true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_peek_next_size(relayHandle) == 6; }));
	*capacity = 2;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), 0);
	EXPECT_EQ_INT(callbackResult, SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE);
	EXPECT_EQ_INT(*capacity, 6);
	*capacity = 16;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), 0);
	EXPECT_EQ_INT(callbackResult, 0);
	EXPECT_EQ_INT(*capacity, 6);
	EXPECT_TRUE(memcmp(request.buffer, "REC001", 6) == 0);
	EXPECT_TRUE(memcmp(request.remoteMAC, &remoteMAC, 6) == 0 && *request.remotePort == 4202);
	AdhocSocketRequest sendRequest{PDP_SEND, id, request.buffer, nullptr, 0, request.startTime, nullptr, nullptr};
	AdhocSendTargets initialTargets{6, {}, false};
	initialTargets.peers.push_back({htonl(INADDR_LOOPBACK), 4202, 0, remoteMAC});
	adhocSocketRequests[relayKey] = sendRequest;
	sendTargetPeers[relayKey] = initialTargets;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), 0);
	EXPECT_TRUE(callbackResult == 0 && sendTargetPeers.at(relayKey).peers.empty());
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(wireHeader.size == 6 && wireHeader.port == 4202);
	EXPECT_TRUE(transfer(relayLocal, wirePayload, 6, false));
	EXPECT_TRUE(memcmp(wirePayload, "REC001", 6) == 0);
	EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
	// A new arrival after recording must survive all replayed calls, including the
	// original empty receive and its timeout / buffer-too-small outcomes.
	EXPECT_EQ_INT(pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, "ARR001", 6, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(readPeerPacket(&wireHeader, wirePayload));
	memcpy(wireHeader.addr, &remoteMAC, 6);
	wireHeader.port = 4202;
	EXPECT_TRUE(transfer(relayLocal, &wireHeader, sizeof(wireHeader), true));
	EXPECT_TRUE(transfer(relayLocal, wirePayload, 6, true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_peek_next_size(relayHandle) == 6; }));
	*capacity = 16;
	memset(request.buffer, 0xCC, 16);
	*request.remoteMAC = {};
	*request.remotePort = 0;
	EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
	EXPECT_EQ_INT(adhocSocketRequests.at(relayKey).type, PDP_RECV);
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), -1);
	EXPECT_EQ_INT(*capacity, 16);
	EXPECT_EQ_INT(static_cast<u8 *>(request.buffer)[0], 0xCC);
	EXPECT_TRUE(!__NetAdhocFinishPdpEffects(environment.effects, &error));
	request.timeout = 1;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), 0);
	EXPECT_EQ_INT(callbackResult, timeoutResult);
	request.timeout = 0;
	*capacity = 2;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), 0);
	EXPECT_EQ_INT(callbackResult, SCE_NET_ADHOC_ERROR_NOT_ENOUGH_SPACE);
	EXPECT_EQ_INT(*capacity, 6);
	*capacity = 16;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), 0);
	EXPECT_TRUE(callbackResult == 0 && *capacity == 6 && memcmp(request.buffer, "REC001", 6) == 0);
	adhocSocketRequests[relayKey] = sendRequest;
	sendTargetPeers[relayKey] = initialTargets;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), 0);
	EXPECT_TRUE(callbackResult == 0 && sendTargetPeers.at(relayKey).peers.empty());
	EXPECT_TRUE(!__NetAdhocResumePdpEffectsAtQuiescentCut(environment.effects, &error));
	EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
	EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
	environment.effects.reset();
	fd_set sentAgain;
	FD_ZERO(&sentAgain);
	FD_SET(relayLocal, &sentAgain);
	timeval noWait{};
	EXPECT_EQ_INT(select((int)relayLocal + 1, &sentAgain, nullptr, nullptr, &noWait), 0);
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(relayHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 6 && memcmp(buffer, "ARR001", 6) == 0);
	__KernelResumeThreadFromWait(thread, 0);
	adhocSocketRequests.clear();
	sendTargetPeers.clear();
	auto relayInject = [&](const char *payload) {
		aemu_postoffice_pdp header{};
		memcpy(header.addr, &remoteMAC, 6);
		header.port = 4202;
		header.size = 6;
		return transfer(relayLocal, &header, sizeof(header), true) &&
			transfer(relayLocal, const_cast<char *>(payload), 6, true) &&
			waitUntil([&]() { return pdp_peek_next_size(relayHandle) == 6; });
	};
	auto relaySent = [&](const char *payload) {
		return transfer(relayLocal, &wireHeader, sizeof(wireHeader), false) && wireHeader.size == 6 &&
			memcmp(wireHeader.addr, &remoteMAC, 6) == 0 && wireHeader.port == 4202 &&
			transfer(relayLocal, wirePayload, 6, false) && memcmp(wirePayload, payload, 6) == 0;
	};
	auto noRelaySent = [&]() {
		FD_ZERO(&sentAgain);
		FD_SET(relayLocal, &sentAgain);
		noWait = {};
		return select((int)relayLocal + 1, &sentAgain, nullptr, nullptr, &noWait) == 0;
	};
	EXPECT_TRUE(immediatePdp(id, remoteMAC, 4202, relayInject, relaySent, noRelaySent));
	// Exhaustion stops before an extra live operation; a failure before any rewind
	// can be discarded without treating it as a recovered replay.
	*capacity = 16;
	memset(request.buffer, 0xCC, 16);
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "PDP effect capacity test");
	adhocSocketRequests[relayKey] = request;
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	for (int i = 0; i < 16384; ++i) {
		callbackResult = -1;
		EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), -1);
		EXPECT_TRUE(!__NetAdhocPdpEffectsFailed(environment.effects));
	}
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpRecv(request, callbackResult), -1);
	EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
	EXPECT_EQ_INT(NetAdhocPdp_Delete(id, 0), SCE_NET_ADHOC_ERROR_WOULD_BLOCK);
	EXPECT_TRUE(adhocSockets[id - 1] == local);
	EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
	environment.effects.reset();
	__KernelResumeThreadFromWait(thread, 0);
	adhocSocketRequests.clear();
	auto injectRelayInput = [&](const uint8_t *payload, size_t size) {
		if (pdp_send(environment.relayPeer, reinterpret_cast<const char *>(&mac), 4201, reinterpret_cast<const char *>(payload), (int)size, true) != AEMU_POSTOFFICE_CLIENT_OK) { return false; }
		aemu_postoffice_pdp header{};
		std::array<uint8_t, 1024> body{};
		if (!transfer(relayRemote, &header, sizeof(header), false) || header.size != size || !transfer(relayRemote, body.data(), size, false)) { return false; }
		memcpy(header.addr, &remoteMAC, 6); header.port = 4202;
		return transfer(relayLocal, &header, sizeof(header), true) && transfer(relayLocal, body.data(), size, true) &&
			waitUntil([&]() { return pdp_peek_next_size(relayHandle) == size; });
	};
	EXPECT_TRUE(nativeInbox(id, remoteMAC, 4202, injectRelayInput));
	// Busy, absent and dead client sessions reject before logical state changes.
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	u8 *emptyState = nullptr;
	PointerWrap ordinaryRestore(&emptyState, PointerWrap::MODE_READ);
	__NetAdhocDoState(ordinaryRestore);
	EXPECT_TRUE(ordinaryRestore.Failed());
	EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
	EXPECT_TRUE(adhocSockets[id - 1] == local && local->postofficeHandle == relayHandle);
	EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
	environment.effects.reset();
	// The rejected ordinary restore did not enter the network deserializer.
	local->flags = 92;
	session->sending = true;
	EXPECT_TRUE(!__NetAdhocCapturePdpCheckpoint(&relayWaiting, &error));
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_EQ_INT(local->flags, 92);
	session->sending = false;
	session->recving = true;
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	session->recving = false;
	AdhocPdpCheckpointPtr currentTransport;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&currentTransport, &error));
	friendFinderRunning = true;
	const bool finderRejected = !__NetAdhocRestorePdpCheckpoint(currentTransport, &error);
	friendFinderRunning = false;
	EXPECT_TRUE(finderRejected);
	EXPECT_EQ_STR(error, std::string("PDP transport or session has changed: controller stopped with discovery worker running"));
	netAdhocMatchingInited = true;
	const bool matchingRejected = !__NetAdhocCapturePdpCheckpoint(&relayWaiting, &error);
	netAdhocMatchingInited = false;
	EXPECT_TRUE(matchingRejected);
	local->postofficeHandle = nullptr;
	EXPECT_TRUE(!__NetAdhocCapturePdpCheckpoint(&relayWaiting, &error));
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	local->postofficeHandle = relayHandle;
	closesocket(relayLocal);
	environment.relaySockets[1] = INVALID_SOCKET;
	EXPECT_TRUE(waitUntil([&]() { return pdp_is_dead(relayHandle) != 0; }));
	EXPECT_TRUE(!__NetAdhocCapturePdpCheckpoint(&relayWaiting, &error));
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_EQ_INT(local->flags, 92);
	// A new connection can reuse the relay library's fixed session slot. Production
	// recovery invalidates the generation before create, including failed attempts.
	__NetAdhocInvalidatePdpCheckpoints("unit-relay-reconnect");
	EXPECT_EQ_STR(std::string(__NetAdhocPdpInvalidationReason()), std::string("unit-relay-reconnect"));
	pdp_delete(relayHandle);
	local->postofficeHandle = nullptr;
	relayHandle = pdp_create_v4(&relayEndpoint, reinterpret_cast<const char *>(&mac), 4201, &relayStatus);
	local->postofficeHandle = relayHandle;
	EXPECT_TRUE(relayHandle != nullptr && relayStatus == AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(ready(listener, false));
	HostSocket reconnected = accept(listener, nullptr, nullptr);
	environment.relaySockets.push_back(reconnected);
	EXPECT_TRUE(reconnected != INVALID_SOCKET);
	EXPECT_TRUE(transfer(reconnected, &localInit, sizeof(localInit), false));
	AdhocPdpCheckpointPtr reconnectedCheckpoint;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&reconnectedCheckpoint, &error));
	EXPECT_TRUE(!__NetAdhocRestorePdpCheckpoint(relayCheckpoint, &error));
	EXPECT_EQ_STR(error, std::string("PDP transport or session has changed: checkpoint generation"));
	EXPECT_EQ_INT(local->flags, 92);
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(reconnectedCheckpoint, &error));
	// Losing a transport during live recording must not transmit on the old
	// route or require restoring its retired checkpoint just to release history.
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	__NetAdhocInvalidatePdpCheckpoints(nullptr);
	EXPECT_EQ_STR(std::string(__NetAdhocPdpInvalidationReason()), std::string("unspecified"));
	callbackResult = -77;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, initialTargets), -1);
	EXPECT_EQ_INT(callbackResult, -77);
	EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
	EXPECT_TRUE(__NetAdhocPdpEffectsFailureReason(environment.effects).find("transport epoch changed") != std::string::npos);
	EXPECT_EQ_INT(local->flags, 92);
	FD_ZERO(&sentAgain);
	FD_SET(reconnected, &sentAgain);
	noWait = {};
	EXPECT_EQ_INT(select((int)reconnected + 1, &sentAgain, nullptr, nullptr, &noWait), 0);
	EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
	environment.effects.reset();
	// A verified reciprocal native sender can replace only its TCP channel.
	// Exercise the production client, pending callback journal, and reconnect
	// against an ephemeral endpoint; replay must perform no host I/O.
	local->flags = 0;
	local->alerted_flags = 0;
	int receiveID = 1;
	while (receiveID <= MAX_SOCKET && adhocSockets[receiveID - 1]) ++receiveID;
	EXPECT_TRUE(receiveID <= MAX_SOCKET);
	auto *ownedReceiver = static_cast<AdhocSocket *>(calloc(1, sizeof(AdhocSocket)));
	EXPECT_TRUE(ownedReceiver != nullptr);
	adhocSockets[receiveID - 1] = ownedReceiver;
	ownedReceiver->type = SOCK_PDP;
	ownedReceiver->data.pdp.id = 2048 + receiveID - 1;
	ownedReceiver->data.pdp.laddr = mac;
	ownedReceiver->data.pdp.lport = 4202;
	ownedReceiver->postofficeHandle = pdp_create_v4(&relayEndpoint, reinterpret_cast<const char *>(&mac), 4202, &relayStatus);
	EXPECT_TRUE(ownedReceiver->postofficeHandle && relayStatus == AEMU_POSTOFFICE_CLIENT_OK && ready(listener, false));
	const HostSocket receiveWire = accept(listener, nullptr, nullptr);
	environment.relaySockets.push_back(receiveWire);
	EXPECT_TRUE(receiveWire != INVALID_SOCKET && transfer(receiveWire, &localInit, sizeof(localInit), false));
	EXPECT_TRUE(localInit.sport == 4202 && !memcmp(localInit.src_addr, &mac, 6));
	g_Config.bEnableTekken6Rollback = true;
	memcpy(sendRequest.buffer, "RETRY1", 6);
	auto primeTargets = initialTargets;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, primeTargets), 0);
	EXPECT_TRUE(callbackResult == 0 && primeTargets.peers.empty());
	EXPECT_TRUE(transfer(reconnected, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(transfer(reconnected, wirePayload, 6, false) && !memcmp(wirePayload, "RETRY1", 6));
	const auto owner = __NetAdhocStartTekkenInputInbox("ULUS10466", receiveID, rightMAC, 4201, 7);
	EXPECT_TRUE(owner != 0 && __NetAdhocOwnedRelaySenderStats()[0] == 0);
	adhocSocketRequests.clear(); sendTargetPeers.clear();
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "owned native sender reconnect");
	adhocSocketRequests[relayKey] = sendRequest;
	sendTargetPeers[relayKey] = initialTargets;
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	const auto pinned = __NetAdhocOwnedRelaySenderStats();
	EXPECT_TRUE(pinned[0] == owner && pinned[1] == id && pinned[2] == receiveID);
	linger reset{1, 0};
	EXPECT_EQ_INT(setsockopt(reconnected, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char *>(&reset), sizeof(reset)), 0);
	for (auto &fd : environment.relaySockets) if (fd == reconnected) fd = INVALID_SOCKET;
	closesocket(reconnected);
	EXPECT_TRUE(waitUntil([&]() { return pdp_is_dead(relayHandle) != 0; }));
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), -1);
	EXPECT_TRUE(!__NetAdhocPdpEffectsFailed(environment.effects) && local->postofficeHandle == nullptr);
	AdhocPdpCheckpointPtr retiredSender;
	EXPECT_TRUE(__NetAdhocCapturePdpCheckpoint(&retiredSender, &error));
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	// The receive endpoint, local addressing and owner remain strict.
	ownedReceiver->data.pdp.lport++;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedReceiver->data.pdp.lport--;
	ownedReceiver->data.pdp.laddr.data[5] ^= 1;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedReceiver->data.pdp.laddr.data[5] ^= 1;
	const auto receiveHandle = ownedReceiver->postofficeHandle;
	ownedReceiver->postofficeHandle = environment.relayPeer;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedReceiver->postofficeHandle = receiveHandle;
	local->data.pdp.lport++;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	local->data.pdp.lport--;
	portOffset++;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	portOffset--;
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), 0);
	EXPECT_TRUE(callbackResult == 0 && sendTargetPeers.at(relayKey).peers.empty());
	EXPECT_TRUE(ready(listener, false));
	reconnected = accept(listener, nullptr, nullptr);
	environment.relaySockets.push_back(reconnected);
	EXPECT_TRUE(reconnected != INVALID_SOCKET && transfer(reconnected, &localInit, sizeof(localInit), false));
	EXPECT_TRUE(localInit.sport == 4201 && !memcmp(localInit.src_addr, &mac, 6));
	EXPECT_TRUE(transfer(reconnected, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(wireHeader.size == 6 && wireHeader.port == 4202 && !memcmp(wireHeader.addr, &remoteMAC, 6));
	EXPECT_TRUE(transfer(reconnected, wirePayload, 6, false) && !memcmp(wirePayload, "RETRY1", 6));
	relayHandle = local->postofficeHandle;
	const auto recovered = __NetAdhocOwnedRelaySenderStats();
	EXPECT_TRUE(recovered[3] == pinned[3] + 1 && recovered[4] == pinned[4] + 1);
	pdp_session *ownedTX = nullptr, *ownedRX = nullptr;
	for (int i = 0; i < NUM_PDP_SESSIONS; ++i) {
		auto &candidate = pdp_sessions[i];
		if (local->postofficeHandle == &candidate) ownedTX = &candidate;
		if (receiveHandle == &candidate) ownedRX = &candidate;
	}
	EXPECT_TRUE(ownedTX && ownedRX);
	ownedTX->sending = true;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedTX->sending = false;
	ownedTX->recving = true;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedTX->recving = false;
	ownedTX->pdp_port++;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedTX->pdp_port--;
	reinterpret_cast<char *>(ownedTX->pdp_mac)[5] ^= 1;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	reinterpret_cast<char *>(ownedTX->pdp_mac)[5] ^= 1;
	ownedRX->dead = true;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedRX->dead = false;
	ownedRX->recving = true;
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	ownedRX->recving = false;
	EXPECT_TRUE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(reconnectedCheckpoint, &error)); // A pre-pin baseline stays strict.
	EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
	// A future arrival belongs to the receiver's physical queue, never history.
	aemu_postoffice_pdp future{};
	memcpy(future.addr, &remoteMAC, 6); future.port = 4201; future.size = 6;
	// Diagnostic snapshots must leave fragmented live TCP data for the real
	// receiver, including a header that has not entered its reassembly ring.
	auto relaySocketSample = [&]() {
		for (const auto &row : __NetAdhocTekkenRelaySocketDiagnostics())
			if (row[3] == ownedRX->sock) return row;
		return std::array<s64, 16>{};
	};
	const auto beforeFragment = relaySocketSample();
	EXPECT_TRUE(beforeFragment[3] == ownedRX->sock && beforeFragment[10] == 0 && beforeFragment[14] == 0);
	EXPECT_TRUE(transfer(receiveWire, &future, 2, true));
	EXPECT_TRUE(waitUntil([&]() { return relaySocketSample()[14] == 2; }));
	const auto headerFragment = relaySocketSample();
	EXPECT_TRUE(headerFragment[10] == 0 && headerFragment[11] == 0 && headerFragment[15] == -1);
	EXPECT_TRUE(relaySocketSample() == headerFragment);
	EXPECT_TRUE(transfer(receiveWire, reinterpret_cast<char *>(&future) + 2, sizeof(future) - 2, true));
	EXPECT_TRUE(transfer(receiveWire, const_cast<char *>("FUTURE"), 3, true));
	EXPECT_TRUE(waitUntil([&]() {
		if (pdp_peek_next_size(receiveHandle) != 0) return false;
		return relaySocketSample()[12] == 3;
	}));
	const auto payloadFragment = relaySocketSample();
	EXPECT_TRUE(payloadFragment[10] == sizeof(future) + 3 && payloadFragment[11] == 0 && payloadFragment[15] == 6);
	EXPECT_TRUE(relaySocketSample() == payloadFragment);
	EXPECT_TRUE(transfer(receiveWire, const_cast<char *>("URE"), 3, true));
	EXPECT_TRUE(waitUntil([&]() { return pdp_peek_next_size(receiveHandle) == 6; }));
	const auto completePacket = relaySocketSample();
	EXPECT_TRUE(completePacket[10] == sizeof(future) + 6 && completePacket[11] == 6 && completePacket[12] == 0);
	EXPECT_TRUE(relaySocketSample() == completePacket);
	EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), -1);
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), 0);
	EXPECT_TRUE(callbackResult == 0 && sendTargetPeers.at(relayKey).peers.empty());
	EXPECT_TRUE(__NetAdhocFinishPdpEffects(environment.effects, &error));
	EXPECT_TRUE(__NetAdhocStopPdpEffects(environment.effects, &error));
	environment.effects.reset();
	EXPECT_TRUE(__NetAdhocOwnedRelaySenderStats() == recovered);
	FD_ZERO(&sentAgain); FD_SET(reconnected, &sentAgain); noWait = {};
	EXPECT_EQ_INT(select((int)reconnected + 1, &sentAgain, nullptr, nullptr, &noWait), 0);
	FD_ZERO(&sentAgain); FD_SET(listener, &sentAgain); noWait = {};
	EXPECT_EQ_INT(select((int)listener + 1, &sentAgain, nullptr, nullptr, &noWait), 0);
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(receiveHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
	EXPECT_TRUE(bytes == 6 && senderPort == 4201 && !memcmp(buffer, "FUTURE", 6));
	bytes = sizeof(buffer);
	EXPECT_EQ_INT(pdp_recv(receiveHandle, reinterpret_cast<char *>(&sender), &senderPort, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK);
	// v1.0.5: another lobby player is not a route change. The plain ISO sends
	// 28-byte status packets to the rest of a public Battle Lobby mid-fight.
	const char *invalidationBefore = __NetAdhocPdpInvalidationReason();
	const u64 otherSendsBefore = __NetAdhocOwnedSenderOtherPlayerSends();
	auto otherPlayerTargets = initialTargets; otherPlayerTargets.peers.front().mac.data[5] ^= 0x40;
	const SceNetEtherAddr otherPlayer = otherPlayerTargets.peers.front().mac;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, otherPlayerTargets), 0);
	EXPECT_TRUE(callbackResult == 0 && otherPlayerTargets.peers.empty());
	EXPECT_TRUE(transfer(reconnected, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(wireHeader.size == 6 && wireHeader.port == 4202 && !memcmp(wireHeader.addr, &otherPlayer, 6));
	EXPECT_TRUE(transfer(reconnected, wirePayload, 6, false));
	EXPECT_TRUE(__NetAdhocPdpInvalidationReason() == invalidationBefore);
	EXPECT_TRUE(__NetAdhocOwnedSenderOtherPlayerSends() == otherSendsBefore + 1);
	EXPECT_TRUE(__NetAdhocOwnedRelaySenderStats() == recovered);
	// Lobby peers joining or leaving: only the bound opponent changes the route.
	const u64 ignoredBefore = __NetAdhocIgnoredOtherPeerChanges();
	EXPECT_TRUE(__NetAdhocPeerChangeAffectsRollback(nullptr));
	// On a relay even the opponent's lobby entry being dropped or re-announced
	// at the same endpoint (2026-11-12 14:37) leaves the route alone; another
	// player never touches it. A changed opponent endpoint still does.
	{ extern bool serverHasRelay; EXPECT_TRUE(serverHasRelay); }
	EXPECT_FALSE(__NetAdhocPeerChangeAffectsRollback(&remoteMAC));
	EXPECT_FALSE(__NetAdhocPeerChangeAffectsRollback(&otherPlayer));
	EXPECT_TRUE(__NetAdhocIgnoredOtherPeerChanges() == ignoredBefore + 2);
	EXPECT_TRUE(__NetAdhocPeerChangeAffectsRollback(&remoteMAC, true));
	EXPECT_FALSE(__NetAdhocPeerChangeAffectsRollback(&otherPlayer, true));
	// A current owner rejects a changed destination before sending anything.
	auto ordinaryTargets = initialTargets; ordinaryTargets.peers.front().port = 4203;
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, ordinaryTargets), -1);
	FD_ZERO(&sentAgain); FD_SET(reconnected, &sentAgain); noWait = {};
	EXPECT_EQ_INT(select((int)reconnected + 1, &sentAgain, nullptr, nullptr, &noWait), 0);
	// After that epoch is detached, its stale pin cannot veto ordinary sends.
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, ordinaryTargets), 0);
	EXPECT_TRUE(callbackResult == 0 && ordinaryTargets.peers.empty());
	EXPECT_TRUE(transfer(reconnected, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(wireHeader.port == 4203 && wireHeader.size == 6);
	EXPECT_TRUE(transfer(reconnected, wirePayload, 6, false));
	EXPECT_TRUE(__NetAdhocStopTekkenInputInbox(owner));
	EXPECT_FALSE(__NetAdhocRestorePdpCheckpoint(retiredSender, &error));
	// No route bound any more: every peer change counts again, as before v1.0.5.
	EXPECT_TRUE(__NetAdhocPeerChangeAffectsRollback(&otherPlayer));
	__KernelResumeThreadFromWait(thread, 0);
	adhocSocketRequests.clear(); sendTargetPeers.clear();
	EXPECT_EQ_INT(NetAdhocPdp_Delete(receiveID, 0), 0);
	g_Config.bEnableTekken6Rollback = environment.previousRollback;
	// A changed outgoing payload must latch divergence and emit no second packet.
	local->flags = 0;
	local->alerted_flags = 0;
	__KernelWaitCurThread(WAITTYPE_NET, local->data.pdp.id, 0, 0, false, "PDP effect divergence test");
	memcpy(sendRequest.buffer, "DIFF01", 6);
	adhocSocketRequests[relayKey] = sendRequest;
	sendTargetPeers[relayKey] = initialTargets;
	EXPECT_TRUE(__NetAdhocStartPdpEffects(&environment.effects, &error));
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), 0);
	EXPECT_TRUE(transfer(reconnected, &wireHeader, sizeof(wireHeader), false));
	EXPECT_TRUE(transfer(reconnected, wirePayload, 6, false));
	EXPECT_TRUE(memcmp(wirePayload, "DIFF01", 6) == 0);
	EXPECT_TRUE(__NetAdhocPdpEffectsFailureReason(environment.effects).empty());
	EXPECT_TRUE(__NetAdhocSealPdpEffects(environment.effects, &error));
	memcpy(sendRequest.buffer, "DIFF02", 6);
	EXPECT_TRUE(__NetAdhocReplayPdpEffects(environment.effects, &error));
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), -1);
	EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
	const auto firstFailure = __NetAdhocPdpEffectsFailureReason(environment.effects);
	EXPECT_TRUE(!firstFailure.empty());
	EXPECT_TRUE(firstFailure.find("payloadOffset=5") != std::string::npos);
	EXPECT_TRUE(firstFailure.find("wire=unparsed") != std::string::npos);
	EXPECT_TRUE(!__NetAdhocFinishPdpEffects(environment.effects, &error));
	EXPECT_TRUE(!__NetAdhocStopPdpEffects(environment.effects, &error));
	FD_ZERO(&sentAgain);
	FD_SET(reconnected, &sentAgain);
	noWait = {};
	EXPECT_EQ_INT(select((int)reconnected + 1, &sentAgain, nullptr, nullptr, &noWait), 0);
	// Even a later matching call cannot conceal the failed correction.
	memcpy(sendRequest.buffer, "DIFF01", 6);
	callbackResult = -1;
	EXPECT_EQ_INT(DoBlockingPdpSend(sendRequest, callbackResult, sendTargetPeers.at(relayKey)), -1);
	EXPECT_TRUE(__NetAdhocPdpEffectsFailed(environment.effects));
	// Environment tears down the isolated failed replay before releasing RAM/threads.
	EXPECT_TRUE(__NetAdhocPdpEffectsFailureReason(environment.effects) == firstFailure);
	return true;
}

bool TestRollbackMetrics() {
	using Metrics = RollbackMetrics;
	using namespace std::chrono;
	Metrics metrics;
	const auto start = Metrics::Time{} + seconds(100);
	EXPECT_TRUE(!metrics.Read(start).active);
	EXPECT_TRUE(Metrics::Format(metrics.Read(start)).empty());
	EXPECT_EQ_INT(metrics.BeginSession(0), 0);
	const auto session = metrics.BeginSession(123);
	EXPECT_TRUE(session != 0);
	EXPECT_TRUE(metrics.SetGameplayActive(session, true));
	EXPECT_TRUE(!metrics.Read(start).active);
	EXPECT_TRUE(!metrics.RecordPeerPacket(session, 456, start));
	EXPECT_TRUE(!metrics.RecordProbeReply(session, 123, 1, start));
	EXPECT_TRUE(metrics.RecordPeerPacket(session, 123, start));
	EXPECT_TRUE(Metrics::Format(metrics.Read(start)) == "Ping: --   Delay Frames: --   Rollback Frames: 0f   Jitter: --");
	EXPECT_TRUE(!metrics.RecordProbeSent(session, 123, 0, start));
	EXPECT_TRUE(metrics.RecordProbeSent(session, 123, 1, start));
	EXPECT_TRUE(!metrics.RecordProbeSent(session, 123, 1, start));
	EXPECT_TRUE(!metrics.RecordProbeReply(session, 456, 1, start + milliseconds(80)));
	EXPECT_TRUE(metrics.RecordProbeReply(session, 123, 1, start + milliseconds(80)));
	EXPECT_TRUE(!metrics.RecordProbeReply(session, 123, 1, start + milliseconds(90)));
	EXPECT_TRUE(metrics.RecordAppliedLocalInput(session, 100, 102));
	EXPECT_TRUE(metrics.RecordCompletedCorrection(session, 110, 113, 3, start));
	EXPECT_TRUE(Metrics::Format(metrics.Read(start + milliseconds(90))) == "Ping: 80ms   Delay Frames: 2f   Rollback Frames: 3f   Jitter: --");
	// Invalid input samples and attempted/old corrections cannot change the last real values.
	EXPECT_TRUE(!metrics.RecordAppliedLocalInput(session, 101, 100));
	EXPECT_TRUE(!metrics.RecordAppliedLocalInput(session, 0, 200));
	EXPECT_TRUE(!metrics.RecordAppliedLocalInput(session, 102, 102));
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 113, 113, 0, start));
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 0, 200, 3, start));
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 10, 11, 1, start));
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 113, 115, 0, start));  // Nothing was late.
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 113, 115, 3, start));  // Later than it replayed.
	EXPECT_TRUE(Metrics::Format(metrics.Read(start + seconds(1))) == "Ping: 80ms   Delay Frames: 2f   Rollback Frames: 3f   Jitter: --");
	EXPECT_TRUE(metrics.RecordProbeSent(session, 123, 2, start + seconds(1)));
	EXPECT_TRUE(metrics.RecordProbeSent(session, 123, 3, start + seconds(1)));
	EXPECT_TRUE(metrics.RecordProbeReply(session, 123, 3, start + seconds(1) + milliseconds(42)));
	EXPECT_TRUE(!metrics.RecordProbeReply(session, 123, 2, start + seconds(1) + milliseconds(99)));
	// A second without a rollback: the number goes back to 0.
	EXPECT_TRUE(Metrics::Format(metrics.Read(start + seconds(2))) == "Ping: 42ms   Delay Frames: 2f   Rollback Frames: 0f   Jitter: --");
	// The late frames, not the replayed ones, averaged over the last second.
	EXPECT_TRUE(metrics.RecordCompletedCorrection(session, 116, 120, 2, start + milliseconds(1500)));
	EXPECT_EQ_INT((int)metrics.Read(start + seconds(2)).rollbackFrames, 2);
	EXPECT_TRUE(metrics.RecordCompletedCorrection(session, 130, 138, 7, start + milliseconds(1900)));
	EXPECT_EQ_INT((int)metrics.Read(start + seconds(2)).rollbackFrames, 5);  // 4.5
	EXPECT_EQ_INT((int)metrics.Read(start + milliseconds(2600)).rollbackFrames, 7);
	EXPECT_EQ_INT((int)metrics.Read(start + milliseconds(2950)).rollbackFrames, 0);
	EXPECT_EQ_INT((int)metrics.Read(start + milliseconds(2950)).correctionsPerMinute, 3);
	EXPECT_TRUE(!metrics.RecordPeerPacket(session, 123, start));
	EXPECT_TRUE(!metrics.Read(start + seconds(7)).active);
	EXPECT_TRUE(metrics.RecordPeerPacket(session, 123, start + seconds(7)));
	EXPECT_TRUE(!metrics.Read(start + seconds(7)).pingMs.has_value());
	// Leaving gameplay hides and resets frame metrics, while the same peer session may survive.
	EXPECT_TRUE(metrics.SetGameplayActive(session, false));
	EXPECT_TRUE(!metrics.Read(start + seconds(7)).active);
	EXPECT_TRUE(!metrics.RecordAppliedLocalInput(session, 200, 201));
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 200, 201, 1, start + seconds(7)));
	EXPECT_TRUE(metrics.SetGameplayActive(session, true));
	EXPECT_TRUE(Metrics::Format(metrics.Read(start + seconds(7))) == "Ping: --   Delay Frames: --   Rollback Frames: 0f   Jitter: --");
	EXPECT_TRUE(metrics.EndSession(session));
	const auto next = metrics.BeginSession(123);
	EXPECT_TRUE(next != session);
	EXPECT_TRUE(!metrics.EndSession(session));
	EXPECT_TRUE(!metrics.SetGameplayActive(session, true));
	EXPECT_TRUE(!metrics.RecordPeerPacket(session, 123, start));
	EXPECT_TRUE(!metrics.RecordProbeSent(session, 123, 4, start));
	EXPECT_TRUE(!metrics.RecordAppliedLocalInput(session, 1, 2));
	EXPECT_TRUE(!metrics.RecordCompletedCorrection(session, 1, 2, 1, start));
	EXPECT_TRUE(!metrics.Read(start).active);
	EXPECT_TRUE(metrics.SetGameplayActive(next, true));
	// Lost probes are bounded. Old echoes cannot revive a timed-out measurement.
	for (uint64_t i = 1; i <= 8; ++i) {
		EXPECT_TRUE(metrics.RecordProbeSent(next, 123, i, start));
	}
	EXPECT_TRUE(!metrics.RecordProbeSent(next, 123, 9, start));
	EXPECT_TRUE(!metrics.RecordProbeReply(next, 123, 1, start + seconds(6)));
	EXPECT_TRUE(metrics.RecordProbeSent(next, 123, 9, start + seconds(6)));
	EXPECT_TRUE(!metrics.RecordProbeReply(next, 123, 9, start + seconds(5)));
	EXPECT_TRUE(metrics.RecordProbeSent(next, 123, 10, start + seconds(7)));
	EXPECT_TRUE(metrics.RecordProbeReply(next, 123, 10, start + seconds(7) + microseconds(42499)));
	EXPECT_EQ_INT(*metrics.Read(start + seconds(8)).pingMs, 42);
	EXPECT_TRUE(metrics.RecordAppliedLocalInput(next, 0x100000000ULL, 0x100000000ULL));
	EXPECT_TRUE(metrics.RecordCompletedCorrection(next, 0x100000000ULL, 0x100000004ULL, 4, start + seconds(8)));
	EXPECT_TRUE(Metrics::Format(metrics.Read(start + seconds(8))) == "Ping: 42ms   Delay Frames: 0f   Rollback Frames: 4f   Jitter: --");
	// UI reads and telemetry writes use independent host threads.
	std::atomic<bool> finished{false};
	std::thread producer([&]() {
		for (uint64_t i = 1; i <= 2000; ++i) {
			metrics.RecordAppliedLocalInput(next, 0x100000000ULL + i, 0x100000000ULL + i);
			metrics.RecordCompletedCorrection(next, 0x100000000ULL + i, 0x100000004ULL + i, 4, start + seconds(8));
		}
		finished = true;
	});
	bool consistent = true;
	do {
		const auto snapshot = metrics.Read(start + seconds(8));
		consistent &= snapshot.active && snapshot.pingMs == 42 && snapshot.delayFrames == 0 && snapshot.rollbackFrames == 4;
	} while (!finished);
	producer.join();
	EXPECT_TRUE(consistent);
	metrics.Reset();
	EXPECT_TRUE(!metrics.Read(start + seconds(8)).active);
	EXPECT_TRUE(!metrics.RecordPeerPacket(next, 123, start + seconds(8)));
	return true;
}

bool TestRollbackAudioClone() {
	for (const char *fixture : {"sample.at3", "test_mono.at3", "atrac3_c0_mono.at3"}) {
		std::string file;
		EXPECT_TRUE(File::ReadBinaryFileToString(Path(std::string("pspautotests/tests/audio/atrac/") + fixture), &file));
		Track track;
		std::string error;
		EXPECT_TRUE(AnalyzeAtracTrack((const u8 *)file.data(), (u32)file.size(), &track, &error) == 0);
		EXPECT_TRUE(track.bytesPerFrame > 0 && track.dataByteOffset >= 0);
		EXPECT_TRUE(track.dataByteOffset + 8 * track.bytesPerFrame <= file.size());
		if (std::string(fixture) == "sample.at3") {
			// Decoder creation must publish complete shared tables before any user reads them.
			std::array<std::vector<int16_t>, 8> outputs;
			std::array<bool, 8> valid{};
			std::atomic<int> ready{0};
			std::atomic<bool> start{false};
			std::vector<std::thread> workers;
			for (int i = 0; i < 8; ++i) {
				workers.emplace_back([&, i] {
					Atrac decoder(i);
					decoder.CreateDecoder(track.codecType, track.bytesPerFrame, track.channels, track.jointStereo != 0);
					++ready;
					while (!start) {
						std::this_thread::yield();
					}
					for (int frame = 0; frame < 8; ++frame) {
						std::array<int16_t, 4096> pcm{};
						int consumed = 0, samples = 0;
						const auto *input = (const u8 *)file.data() + track.dataByteOffset + frame * track.bytesPerFrame;
						if (!decoder.Decoder()->Decode(input, track.bytesPerFrame, &consumed, 2, pcm.data(), &samples) ||
							consumed != track.bytesPerFrame || samples <= 0 || samples > 2048) {
							return;
						}
						outputs[i].insert(outputs[i].end(), pcm.begin(), pcm.begin() + samples * 2);
					}
					valid[i] = true;
				});
			}
			while (ready != int(outputs.size())) {
				std::this_thread::yield();
			}
			start = true;
			for (auto &worker : workers) {
				worker.join();
			}
			for (size_t i = 0; i < outputs.size(); ++i) {
				EXPECT_TRUE(valid[i]);
				EXPECT_TRUE(outputs[i] == outputs[0]);
			}
		}
		Atrac context(0);
		context.CreateDecoder(track.codecType, track.bytesPerFrame, track.channels, track.jointStereo != 0);
		auto initial = context.Decoder()->Clone();
		EXPECT_TRUE(initial != nullptr);
		std::array<std::vector<int16_t>, 8> expected;
		std::unique_ptr<AudioDecoder> checkpoint;
		for (int frame = 0; frame < 8; ++frame) {
			int consumed = 0, samples = 0;
			expected[frame].resize(4096);
			const auto *input = (const u8 *)file.data() + track.dataByteOffset + frame * track.bytesPerFrame;
			EXPECT_TRUE(context.Decoder()->Decode(input, track.bytesPerFrame, &consumed, 2, expected[frame].data(), &samples));
			EXPECT_EQ_INT(consumed, track.bytesPerFrame);
			EXPECT_TRUE(samples > 0 && samples <= 2048);
			expected[frame].resize(samples * 2);
			if (frame == 2) {
				checkpoint = context.Decoder()->Clone();
				EXPECT_TRUE(checkpoint != nullptr);
			}
		}
		// Clones must not retain aliases into either the live or frozen decoder.
		auto first = checkpoint->Clone();
		auto second = checkpoint->Clone();
		EXPECT_TRUE(first != nullptr && second != nullptr);
		checkpoint.reset();
		context.ReplaceDecoder(nullptr);
		for (auto *decoder : {initial.get(), first.get(), second.get()}) {
			const int start = decoder == initial.get() ? 0 : 3;
			for (int frame = start; frame < 8; ++frame) {
				std::vector<int16_t> actual(4096);
				int consumed = 0, samples = 0;
				const auto *input = (const u8 *)file.data() + track.dataByteOffset + frame * track.bytesPerFrame;
				EXPECT_TRUE(decoder->Decode(input, track.bytesPerFrame, &consumed, 2, actual.data(), &samples));
				EXPECT_EQ_INT(consumed, track.bytesPerFrame);
				EXPECT_TRUE(samples > 0 && samples <= 2048);
				actual.resize(samples * 2);
				EXPECT_TRUE(actual == expected[frame]);
			}
		}
	}
	return true;
}



// Test-only subprocess protocol. The controller owns a separate offline headless
// emulator and services GGPO's callbacks over stdin/stdout. No CPU run-loop is
// reentered from a debugger callback and this is never a production network API.
static int RunGGPOReplayBridge() {
	using namespace GGPORollback;
	std::string line;
	auto readLine = [&]() { return bool(std::getline(std::cin, line)) && line.size() <= 1024; };
	auto ack = [&]() { return readLine() && line == "OK"; };
	auto hex = [](const uint8_t *data, size_t size) {
		std::string result;
		for (size_t i = 0; i < size; ++i) { result += "0123456789abcdef"[data[i] >> 4]; result += "0123456789abcdef"[data[i] & 15]; }
		return result;
	};
	auto record = [](const std::string &text, Record *out) {
		if (text.size() != out->size() * 2) return false;
		auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
		for (size_t i = 0; i < out->size(); ++i) {
			const int a = digit(text[i * 2]), b = digit(text[i * 2 + 1]);
			if (a < 0 || b < 0) return false;
			(*out)[i] = uint8_t(a * 16 + b);
		}
		return true;
	};
	Callbacks callbacks;
	callbacks.save = [&](int frame, std::vector<uint8_t> &state) {
		std::cout << "GGPO SAVE " << frame << std::endl;
		if (!readLine()) return false;
		std::istringstream response(line); std::string ok; uint64_t id = 0;
		if (!(response >> ok >> id) || ok != "OK") return false;
		state.resize(sizeof(id)); memcpy(state.data(), &id, sizeof(id)); return true;
	};
	auto snapshot = [&](const char *command, const std::vector<uint8_t> &state) {
		if (state.size() != sizeof(uint64_t)) return false;
		uint64_t id; memcpy(&id, state.data(), sizeof(id));
		std::cout << "GGPO " << command << ' ' << id << std::endl; return ack();
	};
	callbacks.load = [&](const std::vector<uint8_t> &state) { return snapshot("LOAD", state); };
	callbacks.release = [&](const std::vector<uint8_t> &state) {
		if (!snapshot("FREE", state)) throw std::runtime_error("Bridge release failed");
	};
	callbacks.advance = [&](const Inputs &inputs, bool replay) {
		std::cout << "GGPO ADVANCE " << int(replay) << ' ' << hex(inputs[0].data(), 76) << ' ' << hex(inputs[1].data(), 76) << std::endl;
		return ack();
	};
	std::unique_ptr<Session> session;
	while (readLine()) {
		std::istringstream request(line); std::string command, data;
		request >> command;
		int result = -1;
		if ((command == "INIT" || command == "INITD") && !session) {
			GGPORollback::Config config{"ULUS10466"};
			if (!(request >> config.firstSequence >> config.localSlot >> config.predictionFrames >> config.localDelayFrames)) return 2;
			auto bound = callbacks;
			if (command == "INITD") bound.advance = {};
			session = std::make_unique<Session>(config, bound); result = session->GetStats().faulted ? 2 : 0;
		} else if (session) {
			Record input{};
			if (command == "STEP" && request >> data && record(data, &input)) result = int(session->Step(input));
			else if (command == "SEED_NATIVE") result = session->SeedNativeDelay() ? 0 : 2;
			else if (command == "RECEIVE" || command == "RECEIVE_NATIVE") {
				uint32_t sequence;
				if (request >> sequence >> data && record(data, &input)) result = int(command == "RECEIVE_NATIVE" ?
					session->ReceiveNativeSample(sequence, input) : session->Receive(sequence, input));
			} else if (command == "PREPARE" && request >> data) {
				PreparedFrame frame;
				if (data != "NONE" && !record(data, &input)) return 2;
				result = int(session->PrepareFrame(data == "NONE" ? nullptr : &input, &frame));
				if (result == int(PrepareResult::Ready)) {
					std::cout << "GGPO PREPARED " << frame.id << ' ' << frame.frame << ' ' << int(frame.replay) << ' '
						<< hex(frame.inputs[0].data(), 76) << ' ' << hex(frame.inputs[1].data(), 76) << std::endl;
				}
			} else if (command == "COMMIT") {
				uint64_t id;
				if (!(request >> id)) return 2;
				result = session->CommitFrame(id) ? 0 : 2;
			} else if (command == "CORRECT") result = session->Correct() ? 0 : 2;
			else if (command == "CLOSE") { session.reset(); std::cout << "GGPO CLOSED" << std::endl; return 0; }
		}
		if (result < 0) return 2;
		const auto &stats = session->GetStats();
		std::cout << "GGPO RESULT " << result << ' ' << stats.frame << ' ' << stats.lastCorrectionFrames << ' ' << stats.corrections << ' ' << stats.replayedFrames << std::endl;
		if (stats.faulted) { std::cerr << session->Error() << std::endl; return 3; }
	}
	return 2;
}

// A serialized callback handle tracks exactly-once retirement independently of
// the simulated state hash. Both execution contracts share this sparse oracle.
struct GGPOSparseCheckpointModel {
	struct State { uint64_t hash = 123, frame = 0; } state;
	struct Saved { State state; uint64_t id; };
	std::vector<GGPORollback::Inputs> observed;
	std::vector<int> savedFrames, loadedFrames;
	std::set<uint64_t> retained;
	uint64_t nextID = 0;
	size_t maximumRetained = 0;
	int releases = 0;
	bool handlesValid = true;
	int confirmedCalls = 0;
	std::unique_ptr<RollbackFlatSnapshotStore> flat;
	std::vector<u8> flatScratch;

	bool Advance(const GGPORollback::Inputs &inputs) {
		if (observed.size() <= state.frame) {
			observed.resize(state.frame + 1);
		}
		observed[state.frame] = inputs;
		for (const auto &record : inputs) {
			for (uint8_t byte : record) {
				state.hash = (state.hash ^ byte) * 1099511628211ULL;
			}
		}
		++state.frame;
		return true;
	}
	GGPORollback::Callbacks Bind(bool deferred) {
		GGPORollback::Callbacks callbacks;
		callbacks.confirmed = [this] {
			++confirmedCalls;
			return retained.empty() && (!flat || flat->Count() == 0);
		};
		callbacks.save = [this](int frame, std::vector<uint8_t> &out) {
			if (state.frame != (uint64_t)frame) {
				return false;
			}
			const Saved snapshot{state, ++nextID};
			if (flat) {
				flat->PrepareCaptureBuffer(&flatScratch);
				flatScratch.resize(sizeof(state));
				memcpy(flatScratch.data(), &state, sizeof(state));
				if (flat->CaptureOwned(snapshot.id, flatScratch) != RollbackSnapshotStore::Result::Stored) return false;
			}
			out.resize(sizeof(snapshot)); memcpy(out.data(), &snapshot, sizeof(snapshot));
			savedFrames.push_back(frame);
			retained.insert(snapshot.id);
			maximumRetained = std::max(maximumRetained, retained.size());
			return true;
		};
		callbacks.load = [this](const std::vector<uint8_t> &in) {
			if (in.size() != sizeof(Saved)) {
				return false;
			}
			Saved snapshot{}; memcpy(&snapshot, in.data(), sizeof(snapshot));
			if (!retained.count(snapshot.id)) {
				handlesValid = false; return false;
			}
			if (flat) {
				const auto restored = flat->ReadFrame(snapshot.id);
				if (!restored || restored->size() != sizeof(state) ||
					memcmp(restored->data(), &snapshot.state, sizeof(state))) return false;
			}
			state = snapshot.state; loadedFrames.push_back((int)state.frame); return true;
		};
		callbacks.release = [this](const std::vector<uint8_t> &in) {
			++releases;
			if (in.size() != sizeof(Saved)) {
				handlesValid = false; return;
			}
			Saved snapshot{}; memcpy(&snapshot, in.data(), sizeof(snapshot));
			if (retained.erase(snapshot.id) != 1) {
				handlesValid = false;
			}
			if (flat && !flat->ReleaseFrame(snapshot.id)) handlesValid = false;
		};
		if (!deferred) {
			callbacks.advance = [this](const GGPORollback::Inputs &inputs, bool) { return Advance(inputs); };
		}
		return callbacks;
	}
};

static bool TestGGPOSparseCheckpoints(bool deferred, bool demand = false, bool prune = false) {
	using namespace GGPORollback;
	auto remoteRecord = [](int frame) {
		Tekken6Rollback::Input input{{uint32_t(frame * 3 + 1), uint32_t(frame & 1), 7, 0x80808080U, 9, 10}, uint32_t(frame & 1)};
		Record out{}; input.ToNormalized(out.data(), out.size()); return out;
	};
	auto localRecord = [](int frame) {
		Record out{};
		for (size_t i = 0; i < 72; ++i) {
			out[i] = uint8_t(frame + i);
		}
		out[72] = frame & 1; return out;
	};
	auto step = [deferred](Session &session, GGPOSparseCheckpointModel &model, const Record &input) {
		if (!deferred) {
			return session.Step(input) == StepResult::Advanced;
		}
		PreparedFrame frame;
		return session.PrepareFrame(&input, &frame) == PrepareResult::Ready && !frame.replay &&
			model.state.frame == (uint64_t)frame.frame && model.Advance(frame.inputs) && session.CommitFrame(frame.id);
	};
	auto correct = [deferred](Session &session, GGPOSparseCheckpointModel &model) {
		if (!deferred) {
			return session.Correct();
		}
		for (int i = 0; i < 20; ++i) {
			PreparedFrame frame;
			const auto result = session.PrepareFrame(nullptr, &frame);
			if (result == PrepareResult::Idle) {
				return true;
			}
			if (result != PrepareResult::Ready || !frame.replay || model.state.frame != (uint64_t)frame.frame ||
				!model.Advance(frame.inputs) || !session.CommitFrame(frame.id)) {
				return false;
			}
		}
		return false;
	};
	if (demand) for (int slot : {1, 2}) {
		GGPOSparseCheckpointModel model;
		Session session({"ULUS10466", 100, slot, 4, 1, 2, 3, true, prune}, model.Bind(deferred));
		EXPECT_TRUE(session.Receive(100, remoteRecord(0)) == ReceiveResult::Accepted);
		EXPECT_FALSE(session.PredictionCheckpointNeeded());
		EXPECT_TRUE(step(session, model, localRecord(0)));
		const auto before = model.state;
		EXPECT_TRUE(session.PredictionCheckpointNeeded() && session.PredictionCheckpointNeeded());
		EXPECT_TRUE(model.savedFrames.empty() && model.state.frame == before.frame && model.state.hash == before.hash);
		bool foreign = true;
		std::thread probe([&] { foreign = session.PredictionCheckpointNeeded(); }); probe.join();
		EXPECT_FALSE(foreign);
		if (deferred) {
			const auto input = localRecord(1); PreparedFrame prepared;
			EXPECT_TRUE(session.PrepareFrame(&input, &prepared) == PrepareResult::Ready);
			EXPECT_FALSE(session.PredictionCheckpointNeeded());  // Already prepared; no second capture.
			EXPECT_TRUE(model.Advance(prepared.inputs) && session.CommitFrame(prepared.id));
		} else EXPECT_TRUE(step(session, model, localRecord(1)));
		EXPECT_FALSE(session.PredictionCheckpointNeeded());  // The retained root covers this stride.
		EXPECT_TRUE(step(session, model, localRecord(2)));
		EXPECT_TRUE(session.PredictionCheckpointNeeded());
		EXPECT_TRUE(session.Receive(103, remoteRecord(3)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.PredictionCheckpointNeeded());  // A future arrival does not fill the queue gap.
		EXPECT_TRUE(session.Receive(101, remoteRecord(1)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.Receive(102, remoteRecord(2)) == ReceiveResult::Accepted);
		EXPECT_TRUE(correct(session, model));
		EXPECT_FALSE(session.PredictionCheckpointNeeded());
		EXPECT_TRUE(session.CanRetire() && model.retained.empty());
	}
	if (demand && deferred) for (int slot : {1, 2}) for (bool nativeSeed : {false, true}) for (bool pendingSend : {false, true}) for (int arrivalUs : {0, 250, 999, 1001, 6000}) {
		// Compare the same two real input frames with an immediate-confirmed oracle.
		// Grace never simulates a frame; late arrivals still take the normal correction.
		GGPOSparseCheckpointModel actual, oracle;
		const GGPORollback::Config config{"ULUS10466", 100, slot, 4, 1, 2, 3, true, prune};
		Session session(config, actual.Bind(true)), reference(config, oracle.Bind(true));
		if (nativeSeed) EXPECT_TRUE(session.SeedNativeDelay() && reference.SeedNativeDelay());
		auto receive = [nativeSeed](Session &s, uint32_t sequence, const Record &record) {
			return nativeSeed ? s.ReceiveNativeSample(sequence, record) : s.Receive(sequence, record);
		};
		EXPECT_TRUE(receive(session, 100, remoteRecord(0)) == ReceiveResult::Accepted);
		EXPECT_TRUE(receive(reference, 100, remoteRecord(0)) == ReceiveResult::Accepted);
		EXPECT_TRUE(step(session, actual, localRecord(0)) && step(reference, oracle, localRecord(0)));
		const int nextFrame = nativeSeed ? 2 : 1;
		if (nativeSeed) EXPECT_TRUE(step(session, actual, localRecord(1)) && step(reference, oracle, localRecord(1)));
		EXPECT_TRUE(session.PredictionCheckpointNeeded());
		const auto head = actual.state;
		Tekken6Rollback::PredictionIngressGrace grace;
		bool delivered = false, queued = !pendingSend;
		int sendTaskRuns = 0;
		for (int nowUs = 0; nowUs <= 1000; ++nowUs) {
			if (!delivered && queued && nowUs >= arrivalUs) {
				EXPECT_TRUE(receive(session, 101, remoteRecord(1)) == ReceiveResult::Accepted); delivered = true;
			}
			if (!grace.Hold(101, nowUs, nowUs, session.PredictionCheckpointNeeded())) break;
			EXPECT_TRUE(actual.state.frame == head.frame && actual.state.hash == head.hash && actual.savedFrames.empty());
			// A pending local input cannot gate away the normal sender's turn.
			// Simulate that guest task before delivering its peer's response.
			if (!queued) { queued = true; ++sendTaskRuns; }
			// Native polls take time but no game update; use at most sixteen here.
			if (nowUs < 950) nowUs += 99;
		}
		EXPECT_TRUE(step(session, actual, localRecord(nextFrame)));
		if (!delivered) EXPECT_TRUE(receive(session, 101, remoteRecord(1)) == ReceiveResult::Accepted);
		EXPECT_TRUE(correct(session, actual));
		EXPECT_TRUE(receive(reference, 101, remoteRecord(1)) == ReceiveResult::Accepted);
		EXPECT_TRUE(step(reference, oracle, localRecord(nextFrame)));
		EXPECT_TRUE(actual.state.frame == oracle.state.frame && actual.state.hash == oracle.state.hash && actual.observed == oracle.observed);
		EXPECT_TRUE(session.CanRetire() && actual.retained.empty() && actual.handlesValid);
		EXPECT_EQ_INT(session.GetStats().localDelayFrames, 1);
		EXPECT_TRUE(delivered ? actual.savedFrames.empty() : !actual.savedFrames.empty());
		EXPECT_EQ_INT(sendTaskRuns, pendingSend ? 1 : 0);
		EXPECT_EQ_INT(grace.Counts()[2], delivered && (arrivalUs > 0 || pendingSend) ? 1 : 0);
	}
	GGPORollback::Config defaults{"ULUS10466"};
	EXPECT_EQ_INT(defaults.checkpointInterval, 1);
	EXPECT_FALSE(defaults.pruneConfirmedReplayCheckpoints);
	{
		GGPOSparseCheckpointModel model;
		auto invalid = defaults; invalid.pruneConfirmedReplayCheckpoints = true;
		Session rejected(invalid, model.Bind(deferred));
		EXPECT_TRUE(rejected.GetStats().faulted && model.savedFrames.empty());
	}
	for (int interval : {0, 3, 5}) {
		GGPOSparseCheckpointModel model;
		auto config = defaults; config.checkpointInterval = interval;
		Session invalid(config, model.Bind(deferred));
		EXPECT_TRUE(invalid.GetStats().faulted && model.savedFrames.empty());
	}
	for (int interval : {1, 2, 4}) for (int capacity : {0, 1, 2, 3, 5, 9, 10, 11}) {
		GGPOSparseCheckpointModel model;
		auto config = defaults; config.predictionFrames = 8;
		config.checkpointInterval = interval; config.checkpointCapacity = capacity;
		Session candidate(config, model.Bind(deferred));
		const bool valid = capacity >= 1 + (8 + interval - 1) / interval && capacity <= 10;
		EXPECT_TRUE(candidate.GetStats().faulted == !valid && model.savedFrames.empty());
	}
	if (deferred) {
		struct SyncProbe : PpssppGGPO::Sync {
			SyncProbe() : Sync(nullptr) {}
			using Sync::LoadFrame;
			void AtFrame(int frame) { _framecount = frame; }
			void Prediction(int frames) { _max_prediction_frames = frames; }
			void RollingBack(bool value) { _rollingback = value; }
			void Candidate(int frame, bool occupied, int bytes) {
				_savedstate.frames[0].frame = frame;
				_savedstate.frames[0].buf = occupied ? &marker : nullptr;
				_savedstate.frames[0].cbuf = bytes;
			}
			unsigned char marker = 0;
		};
		SyncProbe fresh;
		fresh.Prediction(9);
		EXPECT_FALSE(fresh.SetConfirmedReplayCheckpointPruning(true));
		EXPECT_TRUE(fresh.SetDemandCheckpoints(true));
		EXPECT_TRUE(fresh.SetConfirmedReplayCheckpointPruning(true));
		EXPECT_FALSE(fresh.SetDemandCheckpoints(false));
		EXPECT_TRUE(fresh.SetConfirmedReplayCheckpointPruning(false));
		EXPECT_TRUE(fresh.SetDemandCheckpoints(true) && fresh.SetDemandCheckpoints(false));
		EXPECT_FALSE(fresh.SetCheckpointInterval(0));
		EXPECT_FALSE(fresh.SetCheckpointInterval(3));
		EXPECT_TRUE(fresh.SetCheckpointInterval(4) && fresh.SetCheckpointInterval(2) && fresh.SetCheckpointInterval(1));
		EXPECT_FALSE(fresh.SetCheckpointCapacity(3));
		EXPECT_TRUE(fresh.SetCheckpointInterval(4) && fresh.SetCheckpointCapacity(3));
		EXPECT_FALSE(fresh.SetCheckpointCapacity(2) || fresh.SetCheckpointInterval(2));
		EXPECT_TRUE(fresh.SetCheckpointCapacity(10) && fresh.SetCheckpointInterval(1));
		fresh.RollingBack(true);
		EXPECT_FALSE(fresh.SetConfirmedReplayCheckpointPruning(true));
		EXPECT_FALSE(fresh.SetDemandCheckpoints(true));
		EXPECT_FALSE(fresh.SetCheckpointInterval(2));
		EXPECT_FALSE(fresh.SetCheckpointCapacity(10));
		fresh.RollingBack(false); fresh.AtFrame(1);
		EXPECT_FALSE(fresh.SetConfirmedReplayCheckpointPruning(true));
		EXPECT_FALSE(fresh.SetDemandCheckpoints(true));
		EXPECT_FALSE(fresh.SetCheckpointInterval(2));
		EXPECT_FALSE(fresh.SetCheckpointCapacity(10));
		fresh.AtFrame(0); fresh.Candidate(0, true, 1);
		EXPECT_FALSE(fresh.SetConfirmedReplayCheckpointPruning(true));
		EXPECT_FALSE(fresh.SetDemandCheckpoints(true));
		EXPECT_FALSE(fresh.SetCheckpointInterval(2));
		EXPECT_FALSE(fresh.SetCheckpointCapacity(10));
		for (int interval : {2, 4}) for (int candidate : {0, interval, interval * 2}) {
			SyncProbe missing;
			EXPECT_TRUE(missing.SetCheckpointInterval(interval));
			missing.AtFrame(interval * 2 + 1); missing.Candidate(candidate, candidate != interval, 1);
			bool rejected = false;
			try { missing.LoadFrame(interval * 2 - 1); } catch (const PpssppGGPO::Error &) { rejected = true; }
			EXPECT_TRUE(rejected && missing.GetFrameCount() == interval * 2 + 1);
		}
		for (int target : {-1, 5, 6}) {
			SyncProbe future;
			EXPECT_TRUE(future.SetCheckpointInterval(2));
			future.AtFrame(4);
			bool rejected = false;
			try { future.LoadFrame(target); } catch (const PpssppGGPO::Error &) { rejected = true; }
			EXPECT_TRUE(rejected && future.GetFrameCount() == 4);
		}
		SyncProbe noPayload;
		EXPECT_TRUE(noPayload.SetCheckpointInterval(2));
		noPayload.AtFrame(5); noPayload.Candidate(2, true, 0);
		bool rejected = false;
		try { noPayload.LoadFrame(3); } catch (const PpssppGGPO::Error &) { rejected = true; }
		EXPECT_TRUE(rejected && noPayload.GetFrameCount() == 5);
	}

	auto mismatch = [&](int interval, int slot, int delay, int firstWrong, int depth, bool nativeSamples, int prediction = 8) {
		GGPOSparseCheckpointModel reference, model;
		const uint32_t first = UINT32_MAX - 1;
		const int head = firstWrong + depth, root = demand ? firstWrong : firstWrong - firstWrong % interval;
		GGPORollback::Config sparse{"ULUS10466", first, slot, prediction, delay, interval}, literal = sparse;
		sparse.checkpointCapacity = interval == 4 || prediction == 4 ? 3 : 10;
		sparse.demandCheckpoints = demand;
		sparse.pruneConfirmedReplayCheckpoints = prune;
		if (sparse.checkpointCapacity == 3) model.flat = std::make_unique<RollbackFlatSnapshotStore>(3, sizeof(model.state) * 3);
		literal.checkpointInterval = 1;
		{
			Session ontime(literal, reference.Bind(false)), session(sparse, model.Bind(deferred));
			if (nativeSamples) {
				EXPECT_TRUE(ontime.SeedNativeDelay() && session.SeedNativeDelay());
			}
			for (int frame = 0; frame < head; ++frame) {
				if (!nativeSamples || frame > 0) {
					const int sample = frame - (nativeSamples ? 1 : 0);
					const auto record = remoteRecord(sample);
					EXPECT_TRUE((nativeSamples ? ontime.ReceiveNativeSample(first + sample, record) : ontime.Receive(first + frame, record)) == ReceiveResult::Accepted);
					if (frame < firstWrong) {
						EXPECT_TRUE((nativeSamples ? session.ReceiveNativeSample(first + sample, record) : session.Receive(first + frame, record)) == ReceiveResult::Accepted);
					}
				}
				EXPECT_TRUE(ontime.Step(localRecord(frame)) == StepResult::Advanced);
				EXPECT_TRUE(step(session, model, localRecord(frame)));
			}
			for (int frame = head - 1; frame >= firstWrong; --frame) {
				const int sample = frame - (nativeSamples ? 1 : 0);
				EXPECT_TRUE((nativeSamples ? session.ReceiveNativeSample(first + sample, remoteRecord(sample)) :
					session.Receive(first + frame, remoteRecord(frame))) == ReceiveResult::Accepted);
			}
			EXPECT_TRUE(correct(session, model));
			EXPECT_TRUE(!model.loadedFrames.empty() && model.loadedFrames.back() == root);
			EXPECT_EQ_INT(session.GetStats().frame, head);
			EXPECT_EQ_INT(session.GetStats().lastCorrectionFrames, head - root);
			EXPECT_TRUE(session.GetStats().replayedFrames == (uint64_t)(head - root) && session.GetStats().corrections == 1);
			EXPECT_TRUE(model.state.hash == reference.state.hash && model.state.frame == reference.state.frame && model.observed == reference.observed);
			EXPECT_TRUE(session.CanRetire());
			EXPECT_TRUE(session.GetStats().skippedReplayCheckpoints == (prune ? depth / interval : 0));
			const size_t expectedSaves = demand ? (depth + interval - 1) / interval + (prune ? 0 : depth / interval) :
				1 + head / interval + head / interval - root / interval;
			EXPECT_TRUE(model.savedFrames.size() == expectedSaves);
			for (int frame : model.savedFrames) {
				EXPECT_TRUE((frame - (demand ? firstWrong : 0)) % interval == 0);
			}
			for (int frame = 0; frame < head; ++frame) {
				EXPECT_TRUE(model.observed[frame][slot - 1] == (frame < delay ? Record{} : localRecord(frame - delay)));
				EXPECT_TRUE(model.observed[frame][2 - slot] == (nativeSamples && frame == 0 ? Record{} : remoteRecord(frame - (nativeSamples ? 1 : 0))));
			}
			EXPECT_TRUE(model.maximumRetained <= size_t(sparse.checkpointCapacity) && reference.maximumRetained <= 10);
			if (demand) EXPECT_TRUE(model.retained.empty() && model.confirmedCalls > 0);
		}
		EXPECT_TRUE(model.handlesValid && model.retained.empty() && model.releases == (int)model.savedFrames.size());
		EXPECT_TRUE(reference.handlesValid && reference.retained.empty() && reference.releases == (int)reference.savedFrames.size());
		return true;
	};
	// The compact mobile policy retains exactly three full roots at stride
	// two for four missing updates. Verify identical applied inputs/state on
	// both roles, delayed native samples and sequence/checkpoint ring wraps.
	for (int slot : {1, 2}) for (int firstWrong : {1, 2, 3, 29, 30, 125, 126, 127})
		for (int depth : {1, 2, 3, 4}) EXPECT_TRUE(mismatch(2, slot, 1, firstWrong, depth, true, 4));
	// Cover every aligned-root residue, queue/checkpoint ring wrap, and the
	// maximum missing-input window plus its confirmed checkpoint prefix.
	for (int interval : {2, 4}) for (int slot : {1, 2}) {
		for (int delay : {0, 1}) {
			for (int firstWrong : {0, 1, 2, 3, 4, 29, 30, 31, 32, 125, 126, 127, 128}) {
				for (int depth : {1, 3, 7, 8}) {
					EXPECT_TRUE(mismatch(interval, slot, delay, firstWrong, depth, false));
				}
			}
		}
		// Real native sample mapping retains its one-frame delay at uint32 wrap.
		for (int firstWrong : {1, 2, 3, 4, 29, 30, 31, 32})
			EXPECT_TRUE(mismatch(interval, slot, 1, firstWrong, 8, true));
	}
	for (int interval : {2, 4}) {
		GGPOSparseCheckpointModel reference, model;
		GGPORollback::Config sparse{"ULUS10466", 100, 1, 8, 1, interval}, literal = sparse;
		sparse.checkpointCapacity = interval == 4 ? 3 : 10;
		sparse.demandCheckpoints = demand;
		sparse.pruneConfirmedReplayCheckpoints = prune;
		if (interval == 4) model.flat = std::make_unique<RollbackFlatSnapshotStore>(3, sizeof(model.state) * 3);
		literal.checkpointInterval = 1;
		{
			Session ontime(literal, reference.Bind(false)), session(sparse, model.Bind(deferred));
			for (int frame = 0; frame < 180; ++frame) {
				EXPECT_TRUE(ontime.Receive(100 + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
				EXPECT_TRUE(ontime.Step(localRecord(frame)) == StepResult::Advanced);
				EXPECT_TRUE(step(session, model, localRecord(frame)));
				if (frame % 3 == 2) {
					for (int prior = frame; prior >= frame - 2; --prior) {
						EXPECT_TRUE(session.Receive(100 + prior, remoteRecord(prior)) == ReceiveResult::Accepted);
					}
					EXPECT_TRUE(correct(session, model));
					EXPECT_TRUE(model.loadedFrames.back() == frame - 2 - (demand ? 0 : (frame - 2) % interval));
					EXPECT_TRUE(model.state.hash == reference.state.hash && model.observed == reference.observed);
				}
			}
			EXPECT_TRUE(session.GetStats().corrections == 60 && session.GetStats().frame == 180);
			EXPECT_TRUE(model.maximumRetained <= 10);
		}
		EXPECT_TRUE(model.handlesValid && model.retained.empty() && model.releases == (int)model.savedFrames.size());
	}
	for (int interval : {2, 4}) {
		// Snapshot spacing changes storage work, never the 64 input updates.
		GGPOSparseCheckpointModel model;
		{
			const int capacity = interval == 4 ? 3 : 10;
			Session session({"ULUS10466", 10, 1, 8, 1, interval, capacity, demand, prune}, model.Bind(deferred));
			for (int frame = 0; frame < 64; ++frame) {
				EXPECT_TRUE(session.Receive(10 + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
				EXPECT_TRUE(step(session, model, localRecord(frame)));
			}
			EXPECT_TRUE(correct(session, model) && session.CanRetire());
			EXPECT_TRUE(model.state.frame == 64 && model.savedFrames.size() == size_t(demand ? 0 : 1 + 64 / interval) &&
				model.maximumRetained == size_t(demand ? 0 : capacity));
			EXPECT_TRUE(session.GetStats().corrections == 0);
			if (demand) EXPECT_TRUE(model.confirmedCalls == 64);
		}
		EXPECT_TRUE(model.handlesValid && model.retained.empty() && model.releases == (demand ? 0 : 1 + 64 / interval));
	}
	if (demand) {
		// Confirm an outstanding prediction one input at a time. A root need
		// not be globally stride-aligned; its earlier confirmed prefix remains
		// necessary for each later correction in the same prediction window.
		for (int prediction : {4, 8}) for (int interval : {2, 4})
		for (int batch : {1, 2, 3, 4, 5, 6, 8}) for (int firstWrong : {5, 6, 7, 9, 10, 11, 125, 126, 127}) {
			const int capacity = 1 + (prediction + interval - 1) / interval;
			GGPOSparseCheckpointModel model, reference;
			model.flat = std::make_unique<RollbackFlatSnapshotStore>(capacity, sizeof(model.state) * capacity);
			const uint32_t origin = UINT32_MAX - 3;
			Session session({"ULUS10466", origin, 1, prediction, 1, interval, capacity, true, prune}, model.Bind(deferred));
			Session ontime({"ULUS10466", origin, 1, prediction, 1}, reference.Bind(false));
			const int head = firstWrong + prediction;
			for (int frame = 0; frame < head; ++frame) {
				EXPECT_TRUE(ontime.Receive(origin + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
				EXPECT_TRUE(ontime.Step(localRecord(frame)) == StepResult::Advanced);
				if (frame < firstWrong) EXPECT_TRUE(session.Receive(origin + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
				EXPECT_TRUE(step(session, model, localRecord(frame)));
			}
			for (int frame = firstWrong; frame < head;) {
				const int end = std::min(head, frame + batch);
				for (; frame < end; ++frame)
					EXPECT_TRUE(session.Receive(origin + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
				const bool corrected = correct(session, model);
				if (!corrected) std::printf("Demand prefix root=%d confirmation=%d: %s\n", firstWrong, frame - 1, session.Error().c_str());
				EXPECT_TRUE(corrected);
				EXPECT_TRUE(session.GetStats().confirmedFrame == frame - 1 && session.GetStats().frame == head);
			}
			EXPECT_TRUE(model.state.hash == reference.state.hash && model.observed == reference.observed);
			EXPECT_TRUE(session.CanRetire() && model.retained.empty() && model.maximumRetained <= size_t(capacity));
		}
		// v1.0.5: replays save every fourth frame while live prediction keeps
		// stride two in the same five-root mobile ring. Bursty arrivals (0-7
		// frames late, many partial confirmations) must match the on-time
		// reference, never need a sixth root, and save fewer roots overall.
		for (int seed : {1, 7, 99}) {
			size_t saves[2] = {}; uint64_t replayed[2] = {};
			for (int replayInterval : {2, 4}) {
				const int capacity = 5;
				GGPOSparseCheckpointModel model, reference;
				model.flat = std::make_unique<RollbackFlatSnapshotStore>(capacity, sizeof(model.state) * capacity);
				GGPORollback::Config config{"ULUS10466", 50, 1, 8, 1, 2, capacity, true, prune};
				config.replayCheckpointInterval = replayInterval;
				Session session(config, model.Bind(deferred));
				Session ontime({"ULUS10466", 50, 1, 8, 1}, reference.Bind(false));
				uint32_t rng = (uint32_t)seed;
				int received = 0;
				bool ok = !session.GetStats().faulted;
				for (int frame = 0; ok && frame < 300; ++frame) {
					EXPECT_TRUE(ontime.Receive(50 + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
					EXPECT_TRUE(ontime.Step(localRecord(frame)) == StepResult::Advanced);
					rng = rng * 1103515245u + 12345u;
					const int lag = (int)((rng >> 16) % 8);
					while (received <= frame - lag) {
						EXPECT_TRUE(session.Receive(50 + received, remoteRecord(received)) == ReceiveResult::Accepted);
						++received;
					}
					ok = correct(session, model) && step(session, model, localRecord(frame));
					if (!ok) std::printf("Replay stride %d seed %d frame %d: %s\n", replayInterval, seed, frame, session.Error().c_str());
				}
				EXPECT_TRUE(ok);
				while (received < 300) {
					EXPECT_TRUE(session.Receive(50 + received, remoteRecord(received)) == ReceiveResult::Accepted);
					++received;
				}
				EXPECT_TRUE(correct(session, model));
				EXPECT_TRUE(model.state.hash == reference.state.hash && model.observed == reference.observed);
				EXPECT_TRUE(session.CanRetire() && model.maximumRetained <= size_t(capacity) && session.GetStats().corrections > 20);
				saves[replayInterval / 4] = model.savedFrames.size();
				replayed[replayInterval / 4] = session.GetStats().replayedFrames;
			}
			EXPECT_TRUE(saves[1] < saves[0] && replayed[1] >= replayed[0]);
		}
		{
			// Only demand mode, 2 or 4, and never closer than the live spacing.
			struct Probe : PpssppGGPO::Sync { Probe() : Sync(nullptr) {} void Prediction(int frames) { _max_prediction_frames = frames; } };
			Probe probe; probe.Prediction(9);
			EXPECT_FALSE(probe.SetReplayCheckpointInterval(4));
			EXPECT_TRUE(probe.SetCheckpointInterval(2) && probe.SetDemandCheckpoints(true));
			EXPECT_FALSE(probe.SetReplayCheckpointInterval(3) || probe.SetReplayCheckpointInterval(1) || probe.SetReplayCheckpointInterval(8));
			EXPECT_TRUE(probe.SetReplayCheckpointInterval(4) && probe.ReplayCheckpointInterval() == 4);
			EXPECT_TRUE(probe.SetCheckpointInterval(4) && !probe.SetReplayCheckpointInterval(2));
		}
		GGPOSparseCheckpointModel model;
		auto callbacks = model.Bind(deferred);
		callbacks.confirmed = [] { return false; };
		Session session({"ULUS10466", 10, 1, 8, 0, 4, 3, true, prune}, std::move(callbacks));
		EXPECT_TRUE(session.Receive(10, remoteRecord(0)) == ReceiveResult::Accepted);
		EXPECT_TRUE(step(session, model, localRecord(0)));
		EXPECT_FALSE(correct(session, model));
		EXPECT_TRUE(session.GetStats().faulted && model.state.frame == 1 && model.savedFrames.empty());
	}
	return true;
}

bool TestRollbackMemoryCopyPolicy() {
	using Policy = RollbackMemoryCopyPolicy;
	using Mode = Policy::Mode;
	constexpr size_t bytes = 32 * 1024 * 1024;
	for (int faster : {0, 1, 2}) {
		Policy policy;
		for (int i = 0; i < 16; ++i) {
			const auto mode = policy.Choose(bytes, 4);
			const double us = mode == Mode::Owner ? 10000.0 : faster == 0 ? 15000.0 : faster == 1 ? 5000.0 : 9500.0;
			policy.Observe(mode, us);
		}
		auto stats = policy.GetStats();
		EXPECT_TRUE(!stats.calibrating && stats.ownerSamples == 8 && stats.helperSamples == 8);
		const auto selected = faster == 1 ? Mode::Helpers : Mode::Owner;
		for (int i = 0; i < 32; ++i) {
			const auto mode = policy.Choose(bytes, 4);
			EXPECT_TRUE(mode == selected);  // No extra forced slow probes after calibration.
			policy.Observe(mode, mode == Mode::Owner ? 10000.0 : 5000.0);
		}
		const auto before = policy.GetStats();
		for (double bad : {0.0, -1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
			policy.Observe(selected, bad);
		policy.Observe((Mode)12, 1);
		stats = policy.GetStats();
		EXPECT_TRUE(stats.ownerSamples == before.ownerSamples && stats.helperSamples == before.helperSamples);
		// Changed load can change the measured choice without allocating storage
		// or adding synthetic copies. Both scheduling choices still copy all bytes.
		for (int i = 0; i < 64; ++i) {
			const auto mode = policy.Choose(bytes, 4);
			policy.Observe(mode, mode == selected ? 40000.0 : 1000.0);
		}
		EXPECT_TRUE(policy.Choose(bytes, 4) != selected);
		const auto revision = policy.GetStats().revision;
		EXPECT_TRUE(policy.Choose(bytes, 3) == Mode::Owner);
		stats = policy.GetStats();
		EXPECT_TRUE(stats.revision == revision + 1 && !stats.ownerSamples && !stats.helperSamples && stats.parts == 3);
		policy.Observe(Mode::Owner, 123);
		EXPECT_TRUE(policy.Choose(bytes / 2, 3) == Mode::Owner && !policy.GetStats().ownerSamples);
		EXPECT_TRUE(policy.Choose(bytes, 1) == Mode::Owner);
		policy.Observe(Mode::Helpers, 1);
		EXPECT_TRUE(!policy.GetStats().helperSamples && !policy.GetStats().calibrating);
	}
	return true;
}

bool TestRollbackReportWriter() {
	std::mutex mutex;
	std::condition_variable changed;
	bool entered = false, release = false;
	std::vector<std::string> writes;
	std::thread::id callbackThread;
	RollbackReportWriter writer([&](const std::string &text) {
		std::unique_lock<std::mutex> lock(mutex);
		if (text == "first") {
			entered = true; changed.notify_all();
			changed.wait(lock, [&] { return release; });
		}
		callbackThread = std::this_thread::get_id();
		writes.push_back(text);
		if (text == "throw") throw 7;
		return text != "fail";
	});
	struct ReleaseOnExit {
		std::mutex &mutex; std::condition_variable &changed; bool &release;
		~ReleaseOnExit() { std::lock_guard<std::mutex> lock(mutex); release = true; changed.notify_all(); }
	} unblock{mutex, changed, release};
	writer.Submit("first");
	{
		std::unique_lock<std::mutex> lock(mutex);
		const bool started = changed.wait_for(lock, std::chrono::seconds(5), [&] { return entered; });
		EXPECT_TRUE(started);
	}
	// A blocked write does not block submission. Keep just the newest pending
	// immutable report instead of accumulating a backlog during a storage stall.
	writer.Submit(std::string(32000, 'x'));
	std::string latest = "latest"; writer.Submit(latest); latest = "changed";
	{
		std::lock_guard<std::mutex> lock(mutex); release = true; changed.notify_all();
	}
	writer.Flush();
	EXPECT_TRUE(callbackThread != std::this_thread::get_id());
	EXPECT_TRUE(writes.size() == 2 && writes[0] == "first" && writes[1] == "latest");
	auto stats = writer.GetStats();
	EXPECT_TRUE(stats.submitted == 3 && stats.completed == 2 && stats.coalesced == 1 && stats.failures == 0);
	for (const auto *text : {"fail", "throw", "recovered"}) { writer.Submit(text); writer.Flush(); }
	stats = writer.GetStats();
	EXPECT_TRUE(stats.completed == 5 && stats.failures == 2 && writes.back() == "recovered");
	// After the flush barrier a synchronous final record cannot be overtaken
	// by an older pending write, matching failure-report publication ordering.
	writes.push_back("synchronous-final");
	EXPECT_TRUE(writes.back() == "synchronous-final");
	std::vector<int> ordered;
	{
		RollbackReportWriter draining([&](const std::string &text) { ordered.push_back(std::stoi(text)); return true; });
		for (int i = 0; i < 100; ++i) draining.Submit(std::to_string(i));
	}  // Destructor drains the last submitted report and joins the worker.
	EXPECT_TRUE(!ordered.empty() && ordered.back() == 99);
	for (size_t i = 1; i < ordered.size(); ++i) EXPECT_TRUE(ordered[i - 1] < ordered[i]);
	return true;
}

bool TestGGPORollbackDeferred() {
	using namespace GGPORollback;
	struct Model {
		struct State { uint64_t hash = 123; uint64_t frame = 0; } state;
		std::vector<Inputs> observed;
		int saves = 0, releases = 0, loads = 0;
		bool failSave = false, failLoad = false;
		bool Advance(const Inputs &in) {
			if (observed.size() <= state.frame) observed.resize(state.frame + 1);
			observed[state.frame] = in;
			for (auto &record : in) for (uint8_t b : record) state.hash = (state.hash ^ b) * 1099511628211ULL;
			++state.frame;
			return true;
		}
		Callbacks Bind(bool synchronous) {
			Callbacks callbacks;
			callbacks.save = [this](int frame, std::vector<uint8_t> &out) {
				if (failSave || state.frame != frame) return false;
				out.resize(sizeof(state)); memcpy(out.data(), &state, sizeof(state)); ++saves; return true;
			};
			callbacks.load = [this](const std::vector<uint8_t> &in) {
				if (failLoad || in.size() != sizeof(state)) return false;
				memcpy(&state, in.data(), sizeof(state)); ++loads; return true;
			};
			callbacks.release = [this](const std::vector<uint8_t> &) { ++releases; };
			if (synchronous) callbacks.advance = [this](const Inputs &in, bool) { return Advance(in); };
			return callbacks;
		}
		bool Execute(const PreparedFrame &frame) {
			return state.frame == frame.frame && Advance(frame.inputs);
		}
	};
	auto remoteRecord = [](int frame) {
		Record out{};
		Tekken6Rollback::Input input{{uint32_t(frame + 7), 3, 5, 0x80808080U, 9, 10}, uint32_t(frame & 1)};
		input.ToNormalized(out.data(), out.size()); return out;
	};
	auto localRecord = [](int frame) {
		Record out{}; for (size_t i = 0; i < 72; ++i) out[i] = uint8_t(frame + i); out[72] = frame & 1; return out;
	};
	auto drain = [](Session &session, Model &model) {
		for (int i = 0; i < 17; ++i) {
			PreparedFrame frame;
			const auto result = session.PrepareFrame(nullptr, &frame);
			if (result == PrepareResult::Idle) return true;
			if (result != PrepareResult::Ready || !frame.replay || !model.Execute(frame) || !session.CommitFrame(frame.id)) return false;
		}
		return false;
	};
	// The host runs each frame between API calls. No advance callback exists.
	// Compare 600 updates and corrections with the synchronous on-time engine.
	for (int slot : {1, 2}) for (int delay : {0, 1, 2, 8}) {
		Model reference, model;
		GGPORollback::Config config{"ULUS10466", 0xFFFFFFF0U, slot, 8, delay};
		{
			Session sync(config, reference.Bind(true)), deferred(config, model.Bind(false));
			uint64_t previousID = 0;
			for (int n = 0; n < 600; ++n) {
				EXPECT_TRUE(sync.Receive(config.firstSequence + n, remoteRecord(n)) == ReceiveResult::Accepted);
				EXPECT_TRUE(sync.Step(localRecord(n)) == StepResult::Advanced);
				const auto local = localRecord(n);
				PreparedFrame frame;
				EXPECT_TRUE(deferred.PrepareFrame(&local, &frame) == PrepareResult::Ready);
				EXPECT_TRUE(!frame.replay && frame.frame == n && frame.id > previousID);
				previousID = frame.id;
				EXPECT_TRUE(model.Execute(frame) && deferred.CommitFrame(frame.id));
				if (n % 4 == 3) {
					for (int f = n; f >= n - 3; --f) EXPECT_TRUE(deferred.Receive(config.firstSequence + f, remoteRecord(f)) == ReceiveResult::Accepted);
					EXPECT_TRUE(drain(deferred, model));
					EXPECT_TRUE(model.state.hash == reference.state.hash && model.state.frame == reference.state.frame);
					EXPECT_TRUE(model.observed == reference.observed);
					EXPECT_EQ_INT(deferred.GetStats().lastCorrectionFrames, 4);
				}
			}
			EXPECT_TRUE(deferred.GetStats().corrections == 150 && deferred.GetStats().replayedFrames == 600);
			for (int n = 0; n < 600; ++n) {
				EXPECT_TRUE(model.observed[n][slot - 1] == (n < delay ? Record{} : localRecord(n - delay)));
				EXPECT_TRUE(model.observed[n][2 - slot] == remoteRecord(n));
			}
		}
		EXPECT_EQ_INT(model.saves, model.releases);
		EXPECT_EQ_INT(reference.saves, reference.releases);
	}
	// The native coordinator seeds its ring before draining live datagrams.
	// Both paths must map the same sample to the same delayed application frame.
	for (int slot : {1, 2}) for (int delay : {0, 1, 2, 8}) {
		const uint32_t first = UINT32_MAX - 2;
		Model reference, model;
		Session ontime({"ULUS10466", first, slot, 8, delay}, reference.Bind(true));
		Session native({"ULUS10466", first, slot, 8, delay}, model.Bind(false));
		if (delay) EXPECT_TRUE(native.ReceiveNativeSample(first, remoteRecord(0)) == ReceiveResult::Invalid);
		EXPECT_TRUE(native.SeedNativeDelay());
		EXPECT_FALSE(native.SeedNativeDelay());
		EXPECT_TRUE(native.ReceiveNativeSample(first - 1, remoteRecord(99)) == ReceiveResult::OutOfWindow);
		for (int f = 0; f < 8; ++f)
			EXPECT_TRUE(native.ReceiveNativeSample(first + f, remoteRecord(f)) == ReceiveResult::Accepted);
		for (int n = 0; n < 600; ++n) {
			const Record applied = n < delay ? Record{} : remoteRecord(n - delay);
			EXPECT_TRUE(ontime.Receive(first + n, applied) == ReceiveResult::Accepted);
			EXPECT_TRUE(ontime.Step(localRecord(n)) == StepResult::Advanced);
			const auto local = localRecord(n);
			PreparedFrame frame;
			EXPECT_TRUE(native.PrepareFrame(&local, &frame) == PrepareResult::Ready && !frame.replay);
			EXPECT_TRUE(model.Execute(frame) && native.CommitFrame(frame.id));
			if (n % 4 == 3) {
				for (int f = n; f >= n - 3; --f) {
					EXPECT_TRUE(native.ReceiveNativeSample(first + f, remoteRecord(f)) ==
						(f < 8 ? ReceiveResult::Duplicate : ReceiveResult::Accepted));
					EXPECT_TRUE(native.ReceiveNativeSample(first + f, remoteRecord(f)) == ReceiveResult::Duplicate);
				}
				EXPECT_TRUE(drain(native, model));
				EXPECT_TRUE(model.observed == reference.observed && model.state.hash == reference.state.hash);
				EXPECT_TRUE(native.CanRetire());
			}
		}
		for (int n = 0; n < 600; ++n) {
			EXPECT_TRUE(model.observed[n][slot - 1] == (n < delay ? Record{} : localRecord(n - delay)));
			EXPECT_TRUE(model.observed[n][2 - slot] == (n < delay ? Record{} : remoteRecord(n - delay)));
		}
		EXPECT_TRUE(!native.GetStats().faulted);
		EXPECT_TRUE(delay < 4 ? native.GetStats().corrections > 0 : native.GetStats().corrections == 0);
	}
	// A verified receive cut may deliver a confirmation while a native update
	// is executing. Receive cannot restore state or invalidate its pending ticket.
	for (bool demand : {false, true}) for (int interval : {1, 2, 4}) for (int slot : {1, 2}) {
		const uint32_t first = UINT32_MAX - 3;
		Model reference, model;
		Session ontime({"ULUS10466", first, slot, 8, 1}, reference.Bind(true));
		Session native({"ULUS10466", first, slot, 8, 1, interval, interval == 4 ? 3 : 10, demand}, model.Bind(false));
		EXPECT_TRUE(native.SeedNativeDelay());
		for (int n = 0; n < 16; ++n) {
			EXPECT_TRUE(ontime.Receive(first + n, n ? remoteRecord(n - 1) : Record{}) == ReceiveResult::Accepted);
			EXPECT_TRUE(ontime.Step(localRecord(n)) == StepResult::Advanced);
			const auto local = localRecord(n);
			PreparedFrame frame;
			EXPECT_TRUE(native.PrepareFrame(&local, &frame) == PrepareResult::Ready && !frame.replay);
			const int loads = model.loads;
			if (n) EXPECT_TRUE(native.ReceiveNativeSample(first + n - 1, remoteRecord(n - 1)) == ReceiveResult::Accepted);
			EXPECT_EQ_INT(model.loads, loads);
			EXPECT_EQ_INT(native.GetStats().frame, n);
			EXPECT_TRUE(model.Execute(frame) && native.CommitFrame(frame.id));
			EXPECT_TRUE(drain(native, model));
			EXPECT_TRUE(model.observed == reference.observed && model.state.hash == reference.state.hash);
		}
		EXPECT_TRUE(native.GetStats().corrections > 0 && native.CanRetire());
	}
	for (int budget : {0, 1, 6, 8}) {
		Model model;
		Session session({"ULUS10466", 10, 1, budget, 0}, model.Bind(false));
		const Record local = localRecord(0);
		PreparedFrame frame;
		for (int i = 0; i < budget; ++i) {
			EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready);
			EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
		}
		frame.id = 999;
		EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Waiting && frame.id == 999);
		EXPECT_EQ_INT(model.state.frame, budget);
		for (int i = 0; i <= budget; ++i) EXPECT_TRUE(session.Receive(10 + i, remoteRecord(i)) == ReceiveResult::Accepted);
		EXPECT_TRUE(drain(session, model));
		EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready && !frame.replay);
		EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
	}
	// Retirement requires a fresh consistency check and the complete confirmed
	// tail. Neither an Idle request with missing inputs nor stale stats suffice.
	for (int slot : {1, 2}) {
		Model model;
		const uint32_t first = slot == 1 ? 100U : UINT32_MAX - 2;
		Session session({"ULUS10466", first, slot, 8, 0}, model.Bind(false));
		const Record local = localRecord(0);
		PreparedFrame frame;
		EXPECT_FALSE(session.CanRetire());
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle);
		EXPECT_TRUE(session.CanRetire());  // Empty history is consistent.
		for (int i = 0; i < 3; ++i) {
			EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready && !frame.replay);
			EXPECT_FALSE(session.CanRetire());
			EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
			EXPECT_FALSE(session.CanRetire());
		}
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle);
		EXPECT_FALSE(session.CanRetire());  // No correction, but still speculative.
		EXPECT_TRUE(session.Receive(first + 2, remoteRecord(2)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.Receive(first + 1, remoteRecord(1)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle);
		EXPECT_FALSE(session.CanRetire());  // Gap at frame zero remains.
		EXPECT_TRUE(session.Receive(first, remoteRecord(0)) == ReceiveResult::Accepted);
		const int savedBeforeProbe = model.saves;
		EXPECT_TRUE(session.CorrectionPending() && session.CorrectionPending());
		EXPECT_EQ_INT(model.saves, savedBeforeProbe);
		EXPECT_EQ_INT(session.GetStats().frame, 3);
		for (int i = 0; i < 3; ++i) {
			EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Ready && frame.replay && frame.frame == i);
			EXPECT_FALSE(session.CanRetire());
			EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
			EXPECT_FALSE(session.CanRetire());
		}
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && session.CanRetire());
		EXPECT_FALSE(session.CorrectionPending());
		EXPECT_EQ_INT(session.GetStats().confirmedFrame, 2);
		EXPECT_TRUE(session.Receive(first + 2, remoteRecord(2)) == ReceiveResult::Duplicate && session.CanRetire());
		EXPECT_TRUE(session.Receive(first + 3, remoteRecord(3)) == ReceiveResult::Accepted);
		EXPECT_FALSE(session.CanRetire());  // Even a future accepted input invalidates the check.
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && session.CanRetire());
		bool wrongThread = true;
		std::thread reader([&]() { wrongThread = session.CanRetire(); }); reader.join();
		EXPECT_FALSE(wrongThread);
		EXPECT_TRUE(session.Receive(first + 2, remoteRecord(7)) == ReceiveResult::Faulted);
		EXPECT_FALSE(session.CanRetire());
	}
	// Drain a bounded 1F native window without admitting a fifth local sample.
	// Only real samples can fill its final confirmation gap, including at wrap.
	for (int slot : {1, 2}) {
		Model model;
		const uint32_t first = UINT32_MAX - 1;
		Session session({"ULUS10466", first, slot, 8, 1}, model.Bind(false));
		EXPECT_TRUE(session.SeedNativeDelay());
		PreparedFrame frame;
		for (int i = 0; i < 4; ++i) {
			const Record local = localRecord(i);
			EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready && !frame.replay);
			EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
		}
		for (int i = 0; i < 3; ++i) {
			EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && !session.CanRetire());
			EXPECT_EQ_INT(session.GetStats().frame, 4);
		}
		EXPECT_TRUE(session.ReceiveNativeSample(first + 2, remoteRecord(2)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.ReceiveNativeSample(first + 1, remoteRecord(1)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && !session.CanRetire());
		EXPECT_TRUE(session.ReceiveNativeSample(first, remoteRecord(0)) == ReceiveResult::Accepted);
		for (int i = 1; i < 4; ++i) {
			EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Ready && frame.replay && frame.frame == i);
			EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
		}
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && session.CanRetire());
		EXPECT_EQ_INT(session.GetStats().frame, 4);
		EXPECT_EQ_INT(session.GetStats().confirmedFrame, 3);
		EXPECT_EQ_INT(session.GetStats().replayedFrames, 3);
		for (int i = 1; i < 4; ++i) {
			EXPECT_TRUE(model.observed[i][slot - 1] == localRecord(i - 1));
			EXPECT_TRUE(model.observed[i][2 - slot] == remoteRecord(i - 1));
		}
	}
	// Retirement cannot be queried as ready from inside a capture callback.
	{
		Model model;
		auto callbacks = model.Bind(false);
		auto save = callbacks.save;
		Session *active = nullptr;
		bool callbackReady = true;
		callbacks.save = [&](int frame, std::vector<uint8_t> &out) {
			callbackReady = active->CanRetire(); return save(frame, out);
		};
		Session session({"ULUS10466", 0, 1, 8, 0}, callbacks); active = &session;
		PreparedFrame frame;
		const Record local{};
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && session.CanRetire());
		EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready);
		EXPECT_FALSE(callbackReady);
		EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
	}
	// Confirmations can arrive while the emulator is executing a prepared frame.
	{
		Model model;
		Session session({"ULUS10466", 0, 1, 8, 0}, model.Bind(false));
		const Record local = localRecord(0);
		PreparedFrame frame;
		EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready);
		EXPECT_TRUE(session.Receive(0, remoteRecord(0)) == ReceiveResult::Accepted);
		EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
		EXPECT_TRUE(drain(session, model));
		EXPECT_TRUE(model.observed[0][1] == remoteRecord(0));
		EXPECT_TRUE(session.GetStats().corrections == 1 && session.GetStats().lastCorrectionFrames == 1);
	}
	// A new mismatch during catch-up must schedule another correction rather
	// than discarding the input or counting an incomplete pass as finished.
	for (bool demand : {false, true}) for (int interval : {1, 2, 4}) {
		Model model, reference;
		Session session({"ULUS10466", 0, 1, 8, 0, interval, interval == 4 ? 3 : 10, demand}, model.Bind(false));
		Session sync({"ULUS10466", 0, 1, 8, 0}, reference.Bind(true));
		const Record local{};
		PreparedFrame frame;
		for (int i = 0; i < 8; ++i) {
			EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready);
			EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
			EXPECT_TRUE(sync.Receive(i, remoteRecord(i)) == ReceiveResult::Accepted);
			EXPECT_TRUE(sync.Step(local) == StepResult::Advanced);
		}
		EXPECT_TRUE(session.Receive(0, remoteRecord(0)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Ready && frame.replay && frame.frame == 0);
		EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
		EXPECT_TRUE(session.GetStats().corrections == 0 && session.GetStats().lastCorrectionFrames == 0);
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Ready && frame.replay && frame.frame == 1);
		for (int i = 7; i >= 1; --i) EXPECT_TRUE(session.Receive(i, remoteRecord(i)) == ReceiveResult::Accepted);
		EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
		EXPECT_TRUE(drain(session, model));
		EXPECT_TRUE(model.state.hash == reference.state.hash && model.observed == reference.observed);
		EXPECT_TRUE(session.GetStats().corrections == 2 && session.GetStats().replayedFrames == uint64_t(16 - 1 / interval));
	}
	// Idle requests and blocked frames publish no ticket or new local input.
	{
		Model model;
		Session session({"ULUS10466", 0, 1, 0, 0}, model.Bind(false));
		PreparedFrame frame; frame.id = 99;
		EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Idle && frame.id == 99);
		EXPECT_TRUE(model.saves == 0 && model.state.frame == 0);
		EXPECT_TRUE(session.Receive(0, remoteRecord(0)) == ReceiveResult::Accepted);
		const Record local = localRecord(3);
		EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready && frame.id == 1);
		EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
	}
	// Callers must commit exactly once and cannot switch execution contracts.
	for (int misuse = 0; misuse < 5; ++misuse) {
		Model model;
		{
			Session session({"ULUS10466", 0, 1, 8, 0}, model.Bind(true));
			const Record local{};
			PreparedFrame frame;
			EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready);
			if (misuse == 0) EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Faulted);
			if (misuse == 1) EXPECT_TRUE(!session.CommitFrame(frame.id + 1));
			if (misuse == 2) {
				EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
				EXPECT_TRUE(!session.CommitFrame(frame.id));
			}
			if (misuse == 3) EXPECT_TRUE(session.Step(local) == StepResult::Faulted);
			if (misuse == 4) EXPECT_TRUE(!session.Correct());
			EXPECT_TRUE(session.GetStats().faulted);
		}
		EXPECT_EQ_INT(model.saves, model.releases);
	}
	// Capture/load/commit failures cannot publish a completed correction.
	for (int failure = 0; failure < 3; ++failure) {
		Model model;
		{
			Session session({"ULUS10466", 0, 1, 8, 0}, model.Bind(false));
			const Record local{};
			PreparedFrame frame;
			model.failSave = failure == 0;
			if (failure == 0) {
				EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Faulted);
			} else {
				EXPECT_TRUE(session.PrepareFrame(&local, &frame) == PrepareResult::Ready);
				EXPECT_TRUE(model.Execute(frame) && session.CommitFrame(frame.id));
				EXPECT_TRUE(session.Receive(0, remoteRecord(0)) == ReceiveResult::Accepted);
				model.failLoad = failure == 1;
				if (failure == 1) {
					EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Faulted);
				} else {
					EXPECT_TRUE(session.PrepareFrame(nullptr, &frame) == PrepareResult::Ready && frame.replay);
					EXPECT_TRUE(model.Execute(frame)); model.failSave = true;
					EXPECT_TRUE(!session.CommitFrame(frame.id));
				}
			}
			EXPECT_TRUE(session.GetStats().faulted && session.GetStats().corrections == 0 && session.GetStats().lastCorrectionFrames == 0);
		}
		EXPECT_EQ_INT(model.saves, model.releases);
	}
	return TestGGPOSparseCheckpoints(true) && TestGGPOSparseCheckpoints(true, true) && TestGGPOSparseCheckpoints(true, true, true);
}

bool TestGGPODelayChannel() {
	using namespace GGPORollback;
#if PPSSPP_PLATFORM(WINDOWS)
	struct Network {
		WSADATA data{};
		int result = WSAStartup(MAKEWORD(2, 2), &data);
		~Network() { if (!result) WSACleanup(); }
	} network;
	EXPECT_EQ_INT(network.result, 0);
#endif
	DelayLoopbackChannel left, right, stranger;
	EXPECT_TRUE(left.Open() && right.Open() && stranger.Open());
	EXPECT_TRUE(!left.Open() && !left.BindPeer(0) && !left.BindPeer(left.Port()));
	EXPECT_TRUE(left.BindPeer(right.Port()) && right.BindPeer(left.Port()) && stranger.BindPeer(left.Port()));
	EXPECT_TRUE(!left.BindPeer(stranger.Port()));
	DelayStartPlan plan;
	plan.session[0] = 23; plan.roundEpoch = 4; plan.firstSequence = 400;
	plan.profileDigest[0] = 5; plan.checkpointDigest[0] = 8;
	DelayStartAgreement p1(plan, 1, 0, 1000), p2(plan, 2, 0, 1000);
	DelayReadyMessage::Packet fromLeft, fromRight;
	EXPECT_TRUE(p1.HoldLocal(400, 0) && p2.HoldLocal(400, 0));
	EXPECT_TRUE(p1.LocalReadyPacket(0, &fromLeft) && p2.LocalReadyPacket(0, &fromRight));
	auto receive = [](DelayLoopbackChannel &channel, DelayReadyMessage::Packet *packet) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		do {
			const auto result = channel.Receive(packet);
			if (result != DelayLoopbackChannel::ReceiveResult::Empty) return result == DelayLoopbackChannel::ReceiveResult::Received;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (std::chrono::steady_clock::now() < deadline);
		return false;
	};
	// An unrelated endpoint knows the plan but cannot supply peer readiness.
	EXPECT_TRUE(stranger.Send(fromLeft));
	EXPECT_TRUE(left.Send(fromLeft));
	DelayReadyMessage::Packet received{};
	EXPECT_TRUE(receive(right, &received) && received == fromLeft);
	EXPECT_TRUE(p2.ReceiveReadyPacket(received.data(), received.size(), 10));
	GGPORollback::Config config;
	EXPECT_TRUE(!p1.TakeConfig(10, &config));
	EXPECT_TRUE(p2.TakeConfig(10, &config) && config.localDelayFrames == 1);
	// The retained sender message remains available after its gate is consumed.
	EXPECT_TRUE(right.Send(fromRight) && right.Send(fromRight));
	EXPECT_TRUE(receive(left, &received) && received == fromRight);
	EXPECT_TRUE(p1.ReceiveReadyPacket(received.data(), received.size(), 20));
	EXPECT_TRUE(receive(left, &received) && received == fromRight);
	EXPECT_TRUE(p1.ReceiveReadyPacket(received.data(), received.size(), 21));
	EXPECT_TRUE(p1.TakeConfig(22, &config) && config.localDelayFrames == 1);
	auto malformed = fromLeft; malformed[4] = 9;
	EXPECT_TRUE(!left.Send(malformed));
	bool wrongThreadRejected = false;
	std::thread other([&]() {
		wrongThreadRejected = !left.Send(fromLeft) && left.Port() == 0 &&
			left.Receive(&received) == DelayLoopbackChannel::ReceiveResult::Failed;
	});
	other.join();
	EXPECT_TRUE(wrongThreadRejected);
	left.Close();
	EXPECT_TRUE(left.Port() == 0 && !left.Send(fromLeft) && !left.BindPeer(right.Port()));
	EXPECT_TRUE(left.Receive(&received) == DelayLoopbackChannel::ReceiveResult::Failed);
	EXPECT_TRUE(left.Open() && left.BindPeer(right.Port()));
	return true;
}

bool TestGGPORelayStartup() {
	using namespace GGPORollback;
	// A token/epoch without a live, CPU-owned, acknowledged reset cannot arm
	// the native transport, including on the previous owned probe route.
	std::array<uint8_t, 16> unownedSession{}; unownedSession[0] = 1;
	EXPECT_FALSE(Tekken6Rollback::OwnsAgreedRoundReset(1, unownedSession, 2));
	const std::array<uint8_t, 6> macA{2, 0, 0, 0, 0, 1}, macB{2, 0, 0, 0, 0, 2}, macC{2, 0, 0, 0, 0, 3};
	const auto room = NativeRelayControlRoom(macA, macB);
	EXPECT_TRUE(room != decltype(room){} && room == NativeRelayControlRoom(macB, macA));
	EXPECT_TRUE(room != NativeRelayControlRoom(macA, macC));
	EXPECT_TRUE(NativeRelayControlRoom(macA, macA) == decltype(room){});
	auto multicast = macB; multicast[0] |= 1;
	EXPECT_TRUE(NativeRelayControlRoom(macA, multicast) == decltype(room){});
	RelayStartOffer leftOffer;
	leftOffer.room[0] = 1; leftOffer.nonce[0] = 2; leftOffer.profile[0] = 3;
	leftOffer.epoch = 4; leftOffer.sequence = 500; leftOffer.slot = 1;
	auto rightOffer = leftOffer; rightOffer.nonce[0] = 5; rightOffer.sequence = 507; rightOffer.slot = 2;
	RelayStartup left(leftOffer, 100), right(rightOffer, 100);
	RelayStartOffer::Packet lp, rp;
	EXPECT_TRUE(left.LocalOffer(&lp) && right.LocalOffer(&rp));
	RelayStartOffer decoded;
	for (size_t n = 0; n < lp.size(); ++n) EXPECT_FALSE(RelayStartOffer::Decode(lp.data(), n, &decoded));
	auto corrupt = lp; corrupt[7] = 1;
	EXPECT_FALSE(RelayStartOffer::Decode(corrupt.data(), corrupt.size(), &decoded));
	EXPECT_TRUE(left.ReceiveOffer(rp.data(), rp.size(), 110));
	EXPECT_TRUE(right.ReceiveOffer(lp.data(), lp.size(), 110));
	EXPECT_TRUE(left.ReceiveOffer(rp.data(), rp.size(), 111));
	DelayStartPlan plan, peerPlan;
	EXPECT_TRUE(left.Plan(&plan) && right.Plan(&peerPlan) && plan == peerPlan && plan.firstSequence == 687);
	EXPECT_TRUE(plan.checkpointDigest == decltype(plan.checkpointDigest){});
	const std::array<uint32_t, 4> scene{688, 688, 88, 88};
	std::array<Inputs, 2> heldSamples{};
	for (size_t sample = 0; sample < 2; ++sample) for (size_t slot = 0; slot < 2; ++slot) {
		heldSamples[sample][slot][0] = (uint8_t)(1 + sample + 2 * slot);
		heldSamples[sample][slot][72] = (uint8_t)slot;
	}
	const auto checkpoint = RelayInputSceneCheckpoint(687, scene, heldSamples);
	EXPECT_TRUE(checkpoint != NeutralDelayCheckpoint(687));
	EXPECT_TRUE(checkpoint != RelaySceneCheckpoint(687, scene));
	EXPECT_TRUE(checkpoint != RelayInputSceneCheckpoint(688, scene, heldSamples));
	for (size_t sample = 0; sample < 2; ++sample) for (size_t slot = 0; slot < 2; ++slot) {
		for (size_t byte : {size_t(0), size_t(20), size_t(72)}) {
			auto changed = heldSamples; changed[sample][slot][byte] ^= 1;
			EXPECT_TRUE(checkpoint != RelayInputSceneCheckpoint(687, scene, changed));
		}
	}
	for (size_t i = 0; i < scene.size(); ++i) {
		auto changed = scene; ++changed[i];
		EXPECT_TRUE(checkpoint != RelayInputSceneCheckpoint(687, changed, heldSamples));
	}
	EXPECT_TRUE(checkpoint != RelaySceneCheckpoint(688, scene));
	for (size_t i = 0; i < scene.size(); ++i) {
		auto changed = scene; ++changed[i];
		EXPECT_TRUE(checkpoint != RelaySceneCheckpoint(687, changed));
	}
	EXPECT_TRUE(left.AtSequence(600, 112) == RelayStartup::Cut::Native);
	RelayHandshakeMessage::Packet lr, rr;
	EXPECT_FALSE(left.LocalReady(&lr, 112));
	EXPECT_TRUE(left.AtSequence(687, 113) == RelayStartup::Cut::Hold);
	EXPECT_TRUE(left.Hold(687, checkpoint, 113));
	EXPECT_TRUE(left.Plan(&plan) && plan.checkpointDigest == checkpoint);
	EXPECT_TRUE(left.LocalReady(&lr, 114) && left.ReadySent(lr, 114));
	EXPECT_FALSE(right.ReceiveReady(lr.data(), lr.size(), 115));
	GGPORollback::Config config{"unchanged", 1, 1, 0, 0};
	EXPECT_FALSE(right.ConfigAtHold(687, 115, &config));
	EXPECT_FALSE(right.LocalReady(&rr, 115));  // Peer cannot remotely hold this game.
	EXPECT_TRUE(right.Hold(687, checkpoint, 116));
	EXPECT_TRUE(right.ReceiveReady(lr.data(), lr.size(), 116));
	EXPECT_TRUE(right.LocalReady(&rr, 117));
	EXPECT_TRUE(left.ReceiveReady(rr.data(), rr.size(), 118));
	EXPECT_FALSE(left.ConfigAtHold(687, 118, &config));  // Its own acceptance is not sent yet.
	EXPECT_FALSE(right.ConfigAtHold(687, 118, &config)); // A generated packet is not a send.
	EXPECT_TRUE(right.ReadySent(rr, 119));
	EXPECT_TRUE(left.LocalReady(&lr, 120) && left.ReadySent(lr, 120));
	EXPECT_TRUE(left.ConfigAtHold(687, 120, &config) && config.localDelayFrames == 1 && config.firstSequence == 687);
	EXPECT_TRUE(right.ReceiveReady(lr.data(), lr.size(), 121));
	EXPECT_TRUE(right.ConfigAtHold(687, 121, &config) && config.localSlot == 2);
	left.Started(); right.Started();
	EXPECT_TRUE(left.LocalReady(&lr, 40000));  // Retransmit after starting until peer delivery.
	EXPECT_TRUE(right.ReceiveReady(lr.data(), lr.size(), 40000));
	// Countdown startup explicitly binds its shorter lead. Merely seeing an
	// offer does not authorize startup or allow an incompatible timing policy.
	{
		auto a = leftOffer, b = rightOffer;
		a.startLeadFrames = b.startLeadFrames = 60;
		RelayStartup earlyLeft(a, 100), earlyRight(b, 100);
		RelayStartOffer::Packet ap, bp;
		EXPECT_TRUE(earlyLeft.LocalOffer(&ap) && earlyRight.LocalOffer(&bp));
		EXPECT_TRUE(ap[4] == 2 && ap[7] == 60);
		EXPECT_TRUE(RelayStartOffer::Decode(ap.data(), ap.size(), &decoded) && decoded.startLeadFrames == 60);
		auto legacy = ap; legacy[4] = 1; legacy[7] = 0;
		EXPECT_FALSE(RelayStartOffer::Decode(legacy.data(), legacy.size(), &decoded));
		for (uint8_t invalidLead : {uint8_t(0), uint8_t(59), uint8_t(181), uint8_t(255)}) {
			auto bad = ap; bad[7] = invalidLead;
			EXPECT_FALSE(RelayStartOffer::Decode(bad.data(), bad.size(), &decoded));
		}
		EXPECT_TRUE(earlyLeft.ReceiveOffer(bp.data(), bp.size(), 101));
		EXPECT_TRUE(earlyRight.ReceiveOffer(ap.data(), ap.size(), 101));
		DelayStartPlan x, y;
		EXPECT_TRUE(earlyLeft.Plan(&x) && earlyRight.Plan(&y) && x == y && x.firstSequence == 567);
		EXPECT_TRUE(earlyLeft.AtSequence(566, 102) == RelayStartup::Cut::Native);
		EXPECT_TRUE(earlyLeft.AtSequence(567, 103) == RelayStartup::Cut::Hold);
		EXPECT_FALSE(earlyLeft.ConfigAtHold(567, 104, &config));
		RelayStartup incompatible(a, 100);
		b.startLeadFrames = 180;
		EXPECT_TRUE(b.Encode(&bp));
		EXPECT_FALSE(incompatible.ReceiveOffer(bp.data(), bp.size(), 101));
		EXPECT_FALSE(incompatible.Plan(&x));
		EXPECT_TRUE(incompatible.AtSequence(567, 102) == RelayStartup::Cut::Native);
	}
	// OFF/stock peers never offer: native play continues without a held cut.
	RelayStartup single(leftOffer, 100);
	for (uint32_t seq = 500; seq < 2000; ++seq)
		EXPECT_TRUE(single.AtSequence(seq, 101) == RelayStartup::Cut::Native);
	EXPECT_FALSE(single.LocalReady(&lr, 102));
	EXPECT_FALSE(single.ConfigAtHold(687, 103, &config));
	EXPECT_TRUE(single.AtSequence(2000, 30100) == RelayStartup::Cut::Failed && !single.CommitPublished());
	// Wrong profile, slot, room, epoch or replaced nonce cannot alter the plan.
	for (int field = 0; field < 5; ++field) {
		auto wrong = rightOffer;
		if (field == 0) wrong.profile[0] ^= 1;
		if (field == 1) wrong.slot = 1;
		if (field == 2) wrong.room[1] = 9;
		if (field == 3) ++wrong.epoch;
		if (field == 4) wrong.nonce[0] ^= 1;
		EXPECT_TRUE(wrong.Encode(&rp));
		EXPECT_FALSE(left.ReceiveOffer(rp.data(), rp.size(), 40001));
		EXPECT_TRUE(left.Plan(&peerPlan) && peerPlan == plan);
	}
	EXPECT_TRUE(rightOffer.Encode(&rp));
	RelayStartup badCut(leftOffer, 100);
	EXPECT_TRUE(badCut.ReceiveOffer(rp.data(), rp.size(), 101));
	EXPECT_FALSE(badCut.Hold(687, {}, 102));
	EXPECT_FALSE(badCut.ConfigAtHold(687, 103, &config));
	RelayStartup changedCut(leftOffer, 100);
	EXPECT_TRUE(changedCut.ReceiveOffer(rp.data(), rp.size(), 101));
	EXPECT_TRUE(changedCut.Hold(687, checkpoint, 102));
	auto badDigest = checkpoint; badDigest[0] ^= 1;
	EXPECT_FALSE(changedCut.Hold(687, badDigest, 103));
	EXPECT_FALSE(changedCut.LocalReady(&lr, 104));
	// Matching input origins cannot admit different measured scene anchors.
	RelayStartup driftLeft(leftOffer, 100), driftRight(rightOffer, 100);
	EXPECT_TRUE(driftLeft.ReceiveOffer(rp.data(), rp.size(), 101));
	EXPECT_TRUE(driftRight.ReceiveOffer(lp.data(), lp.size(), 101));
	EXPECT_TRUE(driftLeft.Hold(687, checkpoint, 102));
	EXPECT_TRUE(driftRight.Hold(687, badDigest, 102));
	EXPECT_TRUE(driftLeft.LocalReady(&lr, 103) && driftLeft.ReadySent(lr, 103));
	EXPECT_TRUE(driftRight.ReceiveReady(lr.data(), lr.size(), 104));
	EXPECT_FALSE(driftRight.Valid());
	EXPECT_FALSE(driftRight.ConfigAtHold(687, 105, &config));
	EXPECT_FALSE(driftLeft.CommitPublished());
	RelayStartup missed(leftOffer, 100);
	EXPECT_TRUE(missed.ReceiveOffer(rp.data(), rp.size(), 101));
	EXPECT_TRUE(missed.AtSequence(688, 102) == RelayStartup::Cut::Failed);
	RelayStartup cancelled(leftOffer, 100);
	EXPECT_TRUE(cancelled.ReceiveOffer(rp.data(), rp.size(), 101));
	EXPECT_TRUE(right.CancelPacket(&rr));
	EXPECT_TRUE(cancelled.ReceiveReady(rr.data(), rr.size(), 102) && !cancelled.Valid());
	// Fresh nonces identify a fresh attempt even in the same room and match epoch.
	auto fresh = leftOffer; fresh.nonce[1] = 1;
	RelayStartup next(fresh, 100);
	EXPECT_TRUE(next.ReceiveOffer(rp.data(), rp.size(), 101) && next.Plan(&peerPlan));
	EXPECT_TRUE(peerPlan.session != plan.session);
	EXPECT_FALSE(next.ReceiveReady(rr.data(), rr.size(), 102));
	// A nearby sequence wrap selects the newer base consistently on both roles.
	leftOffer.sequence = 0xFFFFFFF0; rightOffer.sequence = 8;
	RelayStartup wrapLeft(leftOffer, 100), wrapRight(rightOffer, 100);
	EXPECT_TRUE(wrapLeft.LocalOffer(&lp) && wrapRight.LocalOffer(&rp));
	EXPECT_TRUE(wrapLeft.ReceiveOffer(rp.data(), rp.size(), 101) && wrapRight.ReceiveOffer(lp.data(), lp.size(), 101));
	EXPECT_TRUE(wrapLeft.Plan(&plan) && wrapRight.Plan(&peerPlan) && plan == peerPlan && plan.firstSequence == 188);
	return true;
}

bool TestGGPORoundTailInputs() {
	using namespace GGPORollback;
	RoundTailInputMessage message;
	message.session[0] = 1; message.roundEpoch = 2; message.firstSequence = 100;
	message.endSequence = 104; message.sequence = 103; message.slot = 2;
	RoundTailInputMessage::Packet packet;
	EXPECT_TRUE(message.Encode(&packet));
	RoundTailInputMessage parsed;
	EXPECT_TRUE(RoundTailInputMessage::Decode(packet.data(), packet.size(), &parsed));
	EXPECT_TRUE(parsed.input == message.input && parsed.sequence == 103 && parsed.slot == 2);
	for (size_t n = 0; n < packet.size(); ++n)
		EXPECT_FALSE(RoundTailInputMessage::Decode(packet.data(), n, &parsed));
	for (size_t offset : {size_t(0), size_t(4), size_t(6), size_t(7), size_t(64)}) {
		auto bad = packet; bad[offset] ^= 1;
		EXPECT_FALSE(RoundTailInputMessage::Decode(bad.data(), bad.size(), &parsed));
	}
	for (u32 sequence : {104U, 105U, 99U}) {
		auto bad = message; bad.sequence = sequence;
		EXPECT_FALSE(bad.Encode(&packet));
	}
	auto bad = message; bad.slot = 0; EXPECT_FALSE(bad.Encode(&packet));
	bad = message; bad.roundEpoch = 0; EXPECT_FALSE(bad.Encode(&packet));
	bad = message; bad.session = {}; EXPECT_FALSE(bad.Encode(&packet));
	std::array<int, 2> state{};
	auto &frame = state[0];
	Callbacks callbacks;
	callbacks.save = [&](int n, std::vector<uint8_t> &out) {
		if (n != frame) return false;
		out.resize(sizeof(state)); memcpy(out.data(), state.data(), sizeof(state)); return true;
	};
	callbacks.load = [&](const std::vector<uint8_t> &in) {
		if (in.size() != sizeof(state)) return false;
		memcpy(state.data(), in.data(), sizeof(state)); return true;
	};
	callbacks.advance = [&](const Inputs &in, bool) { state[1] += in[1][0]; ++frame; return true; };
	Session session({"ULUS10466", 100, 1, 8, 1}, callbacks);
	EXPECT_TRUE(session.SeedNativeDelay());
	for (int n = 0; n < 4; ++n) {
		if (n < 2) EXPECT_TRUE(session.ReceiveNativeSample(100 + n, Record{}) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.Step(Record{}) == StepResult::Advanced);
	}
	EXPECT_TRUE(frame == 4 && session.GetStats().confirmedFrame == 2 && !session.CanRetire());
	message.input[0] = 2;  // A real final input differing from its prediction must replay.
	EXPECT_TRUE(message.Encode(&packet) && RoundTailInputMessage::Decode(packet.data(), packet.size(), &parsed));
	EXPECT_TRUE(session.Receive(parsed.sequence, parsed.input) == ReceiveResult::Accepted);
	EXPECT_TRUE(session.Correct());
	EXPECT_TRUE(frame == 4 && session.GetStats().frame == 4 && session.GetStats().confirmedFrame == 3 && session.CanRetire());
	EXPECT_TRUE(state[1] == 2 && session.GetStats().corrections == 1 && session.GetStats().replayedFrames == 1);
	EXPECT_TRUE(session.Receive(parsed.sequence, parsed.input) == ReceiveResult::Duplicate);
	return true;
}

bool TestGGPODelayStart() {
	using namespace GGPORollback;
	{
		std::array<uint8_t, 16> attempt{};
		std::string path;
		const std::string valid = "0123456789abcdef0123456789ABCD01:C:\\Owned Pair\\peer.port";
		EXPECT_TRUE(ParseDelayControlOption(valid, &attempt, &path));
		EXPECT_TRUE(attempt[0] == 1 && attempt[1] == 0x23 && attempt[15] == 1);
		EXPECT_EQ_STR(path, std::string("C:\\Owned Pair\\peer.port"));
		const auto original = attempt;
		const auto originalPath = path;
		for (const std::string invalid : {std::string(), std::string("123:peer.port"),
			std::string("00000000000000000000000000000000:peer.port"),
			std::string("g123456789abcdef0123456789ABCD01:peer.port"),
			valid.substr(0, 33), valid.substr(0, 32) + "/peer.port", valid + std::string(1, '\0')}) {
			EXPECT_FALSE(ParseDelayControlOption(invalid, &attempt, &path));
			EXPECT_TRUE(attempt == original && path == originalPath);
		}
		EXPECT_FALSE(ParseDelayControlOption(valid, nullptr, &path));
		EXPECT_FALSE(ParseDelayControlOption(valid, &attempt, nullptr));
	}
	DelayStartPlan plan;
	plan.session[0] = 7; plan.roundEpoch = 9; plan.firstSequence = 0xFFFFFFFFU;
	plan.profileDigest[0] = 1; plan.checkpointDigest[0] = 2;
	{
		DelayReadyMessage ready{plan, 2};
		ready.plan.roundEpoch = 0x12345678U;
		ready.plan.firstSequence = 0x89ABCDEFU;
		DelayReadyMessage::Packet packet;
		EXPECT_TRUE(ready.Encode(&packet));
		const uint8_t prefix[] = {
			0x54, 0x36, 0x44, 0x52, 1, 2, 1, 0,
			7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
			0x78, 0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB, 0x89,
		};
		EXPECT_TRUE(memcmp(packet.data(), prefix, sizeof(prefix)) == 0);
		EXPECT_TRUE(packet[32] == 1 && packet[64] == 2);
		DelayReadyMessage decoded{plan, 1};
		for (size_t size = 0; size < packet.size(); ++size) {
			EXPECT_TRUE(!DelayReadyMessage::Decode(packet.data(), size, &decoded));
			EXPECT_TRUE(decoded.plan == plan && decoded.slot == 1);
		}
		EXPECT_TRUE(!DelayReadyMessage::Decode(packet.data(), packet.size() + 1, &decoded));
		EXPECT_TRUE(!DelayReadyMessage::Decode(nullptr, packet.size(), &decoded));
		EXPECT_TRUE(!DelayReadyMessage::Decode(packet.data(), packet.size(), nullptr));
		EXPECT_TRUE(DelayReadyMessage::Decode(packet.data(), packet.size(), &decoded));
		EXPECT_TRUE(decoded.plan == ready.plan && decoded.slot == 2);
		// Every altered byte must be rejected by parsing or identity matching.
		for (size_t byte = 0; byte < packet.size(); ++byte) {
			auto damaged = packet; damaged[byte] ^= 1;
			DelayStartAgreement gate(ready.plan, 1, 0, 1000);
			EXPECT_TRUE(!gate.ReceiveReadyPacket(damaged.data(), damaged.size(), 0));
			EXPECT_TRUE(!gate.ReceiveReadyPacket(packet.data(), packet.size(), 1));
		}
		auto unchanged = packet;
		ready.slot = 0;
		EXPECT_TRUE(!ready.Encode(&packet) && packet == unchanged);
		ready.slot = 2; ready.plan.delayFrames = 0;
		EXPECT_TRUE(!ready.Encode(&packet) && packet == unchanged);
	}
	{
		DelayCompletionMessage completion;
		completion.session[0] = 9; completion.roundEpoch = 3; completion.firstSequence = 600;
		completion.completedFrame = 899; completion.slot = 1;
		DelayCompletionMessage::Packet packet;
		EXPECT_TRUE(completion.Encode(&packet));
		DelayCompletionMessage decoded;
		EXPECT_TRUE(DelayCompletionMessage::Decode(packet.data(), packet.size(), &decoded));
		EXPECT_TRUE(decoded.session == completion.session && decoded.roundEpoch == 3 &&
			decoded.firstSequence == 600 && decoded.completedFrame == 899 && decoded.slot == 1);
		auto damaged = packet; damaged[32] ^= 1;
		EXPECT_TRUE(DelayCompletionMessage::Decode(damaged.data(), damaged.size(), &decoded));
		EXPECT_TRUE(decoded.completedFrame == 898);
		for (size_t size = 0; size < packet.size(); ++size)
			EXPECT_TRUE(!DelayCompletionMessage::Decode(packet.data(), size, &decoded));
		EXPECT_TRUE(!DelayCompletionMessage::Decode(packet.data(), packet.size() + 1, &decoded));
		completion.slot = 0; EXPECT_TRUE(!completion.Encode(&packet));
	}
	{
		RelayHandshakeMessage message;
		message.roomToken[0] = 7; message.session[0] = 9; message.roundEpoch = 4;
		message.firstSequence = 600; message.profileDigest[0] = 1; message.checkpointDigest[0] = 2;
		message.kind = RelayHandshakeMessage::HELLO; message.slot = 1; message.delayFrames = 1;
		RelayHandshakeMessage::Packet packet;
		EXPECT_TRUE(message.Encode(&packet));
		RelayHandshakeMessage decoded;
		EXPECT_TRUE(RelayHandshakeMessage::Verify(packet.data(), packet.size(), message.roomToken, &decoded));
		EXPECT_TRUE(decoded.session == message.session && decoded.firstSequence == 600 && decoded.slot == 1);
		auto altered = packet; altered[44] ^= 1;
		EXPECT_FALSE(RelayHandshakeMessage::Verify(altered.data(), altered.size(), message.roomToken, &decoded));
		EXPECT_TRUE(decoded.firstSequence == message.firstSequence);
		RelayHandshakeAgreement local(message);
		auto peer = message; peer.slot = 2;
		RelayHandshakeMessage::Packet incoming;
		EXPECT_TRUE(peer.Encode(&incoming));
		EXPECT_TRUE(local.Receive(incoming.data(), incoming.size()));
		EXPECT_FALSE(local.Ready());  // HELLO alone cannot start rollback.
		EXPECT_TRUE(local.NextKind() == RelayHandshakeMessage::ACCEPT);
		local.Sent(RelayHandshakeMessage::ACCEPT);
		EXPECT_FALSE(local.Ready());  // Own acceptance still needs a peer ACK.
		peer.kind = RelayHandshakeMessage::ACCEPT;
		EXPECT_TRUE(peer.Encode(&incoming));
		RelayHandshakeAgreement reordered(message);
		EXPECT_TRUE(reordered.Receive(incoming.data(), incoming.size()));
		EXPECT_FALSE(reordered.Ready());
		reordered.Sent(RelayHandshakeMessage::ACCEPT);
		EXPECT_TRUE(reordered.Ready());
		EXPECT_TRUE(local.Receive(incoming.data(), incoming.size()));
		EXPECT_TRUE(local.Ready());
		EXPECT_TRUE(local.Receive(incoming.data(), incoming.size()));
		EXPECT_TRUE(local.Ready());
		// A terminal observation shares transport/session scope with startup,
		// but must not accept its delayed readiness or a different end frame.
		auto terminal = message; terminal.firstSequence = 3888; terminal.checkpointDigest[0] ^= 0x40;
		RelayHandshakeAgreement endAgreement(terminal), startAgreement(message);
		peer = message; peer.slot = 2; peer.kind = RelayHandshakeMessage::ACCEPT;
		EXPECT_TRUE(peer.Encode(&incoming));
		EXPECT_FALSE(endAgreement.Receive(incoming.data(), incoming.size()));
		peer = terminal; peer.slot = 2; peer.kind = RelayHandshakeMessage::ACCEPT;
		EXPECT_TRUE(peer.Encode(&incoming));
		EXPECT_FALSE(startAgreement.Receive(incoming.data(), incoming.size()));
		EXPECT_TRUE(endAgreement.Receive(incoming.data(), incoming.size()));
		EXPECT_FALSE(endAgreement.Ready());
		endAgreement.Sent(RelayHandshakeMessage::ACCEPT); EXPECT_TRUE(endAgreement.Ready());
		// Slot and HELLO/ACCEPT direction do not change the new generation.
		// No local post-result polling cursor participates in its identity.
		RelayHandshakeMessage next, nextPeer;
		EXPECT_TRUE(RelayNextRoundPlan(terminal, 0, &next));
		auto remoteEnd = terminal; remoteEnd.slot = 2; remoteEnd.kind = RelayHandshakeMessage::ACCEPT;
		EXPECT_TRUE(RelayNextRoundPlan(remoteEnd, 0, &nextPeer));
		EXPECT_TRUE(next.session == nextPeer.session && next.checkpointDigest == nextPeer.checkpointDigest);
		EXPECT_TRUE(next.roundEpoch == terminal.roundEpoch + 1 && next.firstSequence == 0 && next.delayFrames == 1);
		EXPECT_TRUE(next.session != terminal.session && next.slot == 1 && nextPeer.slot == 2);
		RelayHandshakeAgreement nextAgreement(next);
		EXPECT_FALSE(nextAgreement.Receive(incoming.data(), incoming.size()));  // Old terminal ACK.
		EXPECT_TRUE(nextPeer.Encode(&incoming) && nextAgreement.Receive(incoming.data(), incoming.size()));
		nextAgreement.Sent(RelayHandshakeMessage::ACCEPT); EXPECT_FALSE(nextAgreement.Ready());
		nextPeer.kind = RelayHandshakeMessage::ACCEPT;
		EXPECT_TRUE(nextPeer.Encode(&incoming) && nextAgreement.Receive(incoming.data(), incoming.size()) && nextAgreement.Ready());
		for (int field = 0; field < 7; ++field) {
			auto changed = terminal; uint32_t mode = 0;
			if (field == 0) changed.firstSequence++;
			if (field == 1) changed.roundEpoch++;
			if (field == 2) changed.roomToken[0] ^= 1;
			if (field == 3) changed.session[0] ^= 1;
			if (field == 4) changed.profileDigest[0] ^= 0x80;
			if (field == 5) changed.checkpointDigest[0] ^= 1;
			if (field == 6) mode = 1;
			EXPECT_TRUE(RelayNextRoundPlan(changed, mode, &nextPeer));
			EXPECT_TRUE(nextPeer.session != next.session && nextPeer.checkpointDigest != next.checkpointDigest);
			RelayHandshakeAgreement wrong(next);
			nextPeer.slot = 2; nextPeer.kind = RelayHandshakeMessage::ACCEPT;
			EXPECT_TRUE(nextPeer.Encode(&incoming) && !wrong.Receive(incoming.data(), incoming.size()));
		}
		for (int field = 0; field < 9; ++field) {
			auto invalid = terminal; uint32_t mode = 0;
			if (field == 0) invalid.roomToken = {};
			if (field == 1) invalid.session = {};
			if (field == 2) invalid.profileDigest = {};
			if (field == 3) invalid.checkpointDigest = {};
			if (field == 4) invalid.roundEpoch = UINT32_MAX;
			if (field == 5) invalid.roundEpoch = 0;
			if (field == 6) invalid.slot = 0;
			if (field == 7) invalid.kind = RelayHandshakeMessage::CANCEL;
			if (field == 8) mode = 2;
			nextPeer = next;
			EXPECT_FALSE(RelayNextRoundPlan(invalid, mode, &nextPeer));
			EXPECT_TRUE(nextPeer.session == next.session && nextPeer.roundEpoch == next.roundEpoch);
		}
		EXPECT_FALSE(RelayNextRoundPlan(terminal, 0, nullptr));
		peer = message; peer.slot = 2; peer.kind = RelayHandshakeMessage::ACCEPT;
		peer.roundEpoch++;
		EXPECT_TRUE(peer.Encode(&incoming));
		RelayHandshakeAgreement stale(message);
		EXPECT_FALSE(stale.Receive(incoming.data(), incoming.size()));
		EXPECT_FALSE(stale.Ready());
		auto wrongRoom = message.roomToken; wrongRoom[0] ^= 1;
		EXPECT_FALSE(RelayHandshakeMessage::Verify(packet.data(), packet.size(), wrongRoom, &decoded));
		altered = packet; altered[132] = 1;
		EXPECT_FALSE(RelayHandshakeMessage::Verify(altered.data(), altered.size(), message.roomToken, &decoded));
	}
	GGPORollback::Config result{"unchanged", 17, 2, 8, 0};
	DelayStartPlan message;
	DelayStartAgreement left(plan, 1, 100, 500), right(plan, 2, 100, 500);
	EXPECT_TRUE(!left.LocalReady(100, &message));
	EXPECT_TRUE(!left.TakeConfig(100, &result) && result.discID == "unchanged");
	EXPECT_TRUE(left.HoldLocal(plan.firstSequence, 101) && left.LocalReady(102, &message));
	EXPECT_TRUE(right.ReceiveReady(1, message, 103));
	EXPECT_TRUE(right.ReceiveReady(1, message, 104));  // Retransmission is idempotent.
	EXPECT_TRUE(!right.TakeConfig(104, &result));  // Peer cannot hold us remotely.
	EXPECT_TRUE(right.HoldLocal(plan.firstSequence, 105));
	EXPECT_TRUE(!right.TakeConfig(105, &result));  // Must publish our own readiness.
	EXPECT_TRUE(right.LocalReady(106, &message) && left.ReceiveReady(2, message, 107));
	EXPECT_TRUE(left.TakeConfig(108, &result));
	EXPECT_TRUE(result.discID == "ULUS10466" && result.firstSequence == plan.firstSequence &&
		result.localSlot == 1 && result.localDelayFrames == 1);
	EXPECT_TRUE(right.TakeConfig(108, &result) && result.localSlot == 2 && result.localDelayFrames == 1);
	EXPECT_TRUE(!left.TakeConfig(109, &result) && !left.ReceiveReady(2, message, 109));
	for (int field = 0; field < 7; ++field) {
		auto wrong = plan;
		if (field == 0) wrong.session[0] ^= 1;
		if (field == 1) ++wrong.roundEpoch;
		if (field == 2) ++wrong.firstSequence;
		if (field == 3) wrong.profileDigest[0] ^= 1;
		if (field == 4) wrong.checkpointDigest[0] ^= 1;
		if (field == 5) wrong.delayFrames = 0;
		DelayStartAgreement gate(plan, 1, 100, 500);
		EXPECT_TRUE(gate.HoldLocal(plan.firstSequence, 100) && gate.LocalReady(100, &message));
		EXPECT_TRUE(!gate.ReceiveReady(field == 6 ? 1 : 2, wrong, 100));
		EXPECT_TRUE(!gate.ReceiveReady(2, plan, 101) && !gate.TakeConfig(101, &result));
	}
	for (int failure = 0; failure < 4; ++failure) {
		DelayStartAgreement gate(plan, 1, 100, 500);
		EXPECT_TRUE(gate.HoldLocal(plan.firstSequence, 100) && gate.LocalReady(100, &message));
		EXPECT_TRUE(gate.ReceiveReady(2, plan, 100));
		if (failure == 0) gate.Cancel();
		if (failure == 1) EXPECT_TRUE(!gate.HoldLocal(plan.firstSequence + 1, 101));
		if (failure == 2) EXPECT_TRUE(!gate.TakeConfig(600, &result));
		if (failure == 3) EXPECT_TRUE(!gate.TakeConfig(99, &result));
		EXPECT_TRUE(!gate.TakeConfig(601, &result));
	}
	for (int invalid = 0; invalid < 9; ++invalid) {
		auto wrong = plan;
		if (invalid == 0) wrong.session = {};
		if (invalid == 1) wrong.roundEpoch = 0;
		if (invalid == 2) wrong.profileDigest = {};
		if (invalid == 3) wrong.checkpointDigest = {};
		if (invalid == 4) wrong.delayFrames = 2;
		DelayStartAgreement gate(wrong, invalid == 5 ? 0 : 1,
			invalid == 8 ? UINT64_MAX : 100, invalid == 6 ? 0 : invalid == 7 ? 30001 : 500);
		EXPECT_TRUE(!gate.HoldLocal(plan.firstSequence, 100));
	}
	return true;
}

bool TestGGPORollback() {
	using namespace GGPORollback;
	struct Model {
		struct State { uint64_t hash = 123; uint64_t frame = 0; } state;
		std::vector<Inputs> observed;
		int saves = 0, releases = 0;
		bool failSave = false, failLoad = false, failAdvance = false;
		Callbacks Bind() {
			return {
				[this](int frame, std::vector<uint8_t> &out) {
					if (failSave || state.frame != frame) return false;
					out.resize(sizeof(state)); memcpy(out.data(), &state, sizeof(state)); ++saves; return true;
				},
				[this](const std::vector<uint8_t> &in) {
					if (failLoad || in.size() != sizeof(state)) return false;
					memcpy(&state, in.data(), sizeof(state)); return true;
				},
				[this](const std::vector<uint8_t> &) { ++releases; },
				[this](const Inputs &in, bool) {
					if (failAdvance) return false;
					if (observed.size() <= state.frame) observed.resize(state.frame + 1);
					observed[state.frame] = in;
					for (auto &record : in) for (uint8_t b : record) state.hash = (state.hash ^ b) * 1099511628211ULL;
					++state.frame; return true;
				}
			};
		}
	};
	auto remoteRecord = [](int frame) {
		Tekken6Rollback::Input input{{uint32_t(frame * 3 + 1), uint32_t(frame & 1), 7, 0x80808080U, 9, 10}, uint32_t(frame & 1)};
		Record out{}; input.ToNormalized(out.data(), out.size()); return out;
	};
	auto localRecord = [](int frame) {
		Record out{}; for (size_t i = 0; i < 72; ++i) out[i] = uint8_t(frame + i); out[72] = frame & 1; return out;
	};
	// Run real GGPO queue prediction, snapshot restore and replay against an
	// on-time reference, including input-delay padding and both player roles.
	for (int slot : {1, 2}) for (int delay : {0, 1, 2, 8}) {
		Model ontime, late;
		GGPORollback::Config config{"ULUS10466", 0xFFFFFFF0U, slot, 8, delay};
		{
			Session reference(config, ontime.Bind()), test(config, late.Bind());
			for (int frame = 0; frame < 600; ++frame) {
				auto remote = remoteRecord(frame);
				EXPECT_TRUE(reference.Receive(config.firstSequence + frame, remote) == ReceiveResult::Accepted);
				EXPECT_TRUE(reference.Step(localRecord(frame)) == StepResult::Advanced);
				EXPECT_TRUE(test.Step(localRecord(frame)) == StepResult::Advanced);
				if (frame % 4 == 3) {
					// Out-of-order delivery; a hole must not be treated as confirmed.
					for (int f = frame; f >= frame - 3; --f) EXPECT_TRUE(test.Receive(config.firstSequence + f, remoteRecord(f)) == ReceiveResult::Accepted);
					EXPECT_TRUE(test.Correct());
					EXPECT_TRUE(late.state.hash == ontime.state.hash && late.state.frame == ontime.state.frame);
					EXPECT_TRUE(late.observed == ontime.observed);
					EXPECT_EQ_INT(test.GetStats().lastCorrectionFrames, 4);
				}
			}
			EXPECT_TRUE(test.GetStats().corrections == 150 && test.GetStats().replayedFrames == 600);
			EXPECT_TRUE(test.GetStats().loads == 150 && !test.GetStats().faulted);
			// Verify local delay independently of the other GGPO instance.
			for (int frame = 0; frame < 600; ++frame) {
				const Record expected = frame < delay ? Record{} : localRecord(frame - delay);
				EXPECT_TRUE(late.observed[frame][slot - 1] == expected);
				EXPECT_TRUE(late.observed[frame][2 - slot] == remoteRecord(frame));
			}
		}
		EXPECT_EQ_INT(late.saves, late.releases);
		EXPECT_EQ_INT(ontime.saves, ontime.releases);
	}
	// Both peers must exchange application-frame sequences, including the
	// agreed neutral startup frame. Delaying only the local queue would make
	// each peer apply the other player's controls one frame too early.
	{
		constexpr uint32_t first = 0xFFFFFFF0U;
		Model left, right, reference;
		DelayStartPlan plan;
		plan.session[0] = 1; plan.roundEpoch = 1; plan.firstSequence = first;
		plan.profileDigest[0] = 1; plan.checkpointDigest[0] = 1;
		DelayStartAgreement leftStart(plan, 1, 0, 1000), rightStart(plan, 2, 0, 1000);
		DelayReadyMessage::Packet leftReady, rightReady;
		EXPECT_TRUE(leftStart.HoldLocal(first, 0) && rightStart.HoldLocal(first, 0));
		EXPECT_TRUE(leftStart.LocalReadyPacket(0, &leftReady) && rightStart.LocalReadyPacket(0, &rightReady));
		// Drop the first right-to-left message. Right consumes its config, but
		// its transport retains the exported readiness for later retransmission.
		EXPECT_TRUE(rightStart.ReceiveReadyPacket(leftReady.data(), leftReady.size(), 0));
		GGPORollback::Config leftConfig, rightConfig;
		EXPECT_TRUE(!leftStart.TakeConfig(0, &leftConfig));
		EXPECT_TRUE(rightStart.TakeConfig(0, &rightConfig));
		EXPECT_TRUE(leftStart.ReceiveReadyPacket(rightReady.data(), rightReady.size(), 10));
		EXPECT_TRUE(leftStart.ReceiveReadyPacket(rightReady.data(), rightReady.size(), 11));
		EXPECT_TRUE(leftStart.TakeConfig(12, &leftConfig));
		Session p1(leftConfig, left.Bind());
		Session p2(rightConfig, right.Bind());
		Session ontime({"ULUS10466", first, 1, 8, 1}, reference.Bind());
		auto sampled = [&](int slot, int frame) {
			return remoteRecord(2 * frame + slot);
		};
		auto applied = [&](int slot, int frame) {
			return frame == 0 ? Record{} : sampled(slot, frame - 1);
		};
		EXPECT_TRUE(p1.Receive(first, Record{}) == ReceiveResult::Accepted);
		EXPECT_TRUE(p2.Receive(first, Record{}) == ReceiveResult::Accepted);
		for (int frame = 0; frame < 600; ++frame) {
			EXPECT_TRUE(ontime.Receive(first + frame, applied(1, frame)) == ReceiveResult::Accepted);
			EXPECT_TRUE(ontime.Step(sampled(0, frame)) == StepResult::Advanced);
			EXPECT_TRUE(p1.Step(sampled(0, frame)) == StepResult::Advanced);
			EXPECT_TRUE(p2.Step(sampled(1, frame)) == StepResult::Advanced);
			if (frame % 4 == 3) {
				// Deliver the completed prefix backwards, then retransmit it.
				for (int f = frame; f >= frame - 3; --f) {
					const auto expected = f == 0 ? ReceiveResult::Duplicate : ReceiveResult::Accepted;
					EXPECT_TRUE(p1.Receive(first + f, applied(1, f)) == expected);
					EXPECT_TRUE(p2.Receive(first + f, applied(0, f)) == expected);
					EXPECT_TRUE(p1.Receive(first + f, applied(1, f)) == ReceiveResult::Duplicate);
					EXPECT_TRUE(p2.Receive(first + f, applied(0, f)) == ReceiveResult::Duplicate);
				}
				EXPECT_TRUE(p1.Correct() && p2.Correct() && ontime.Correct());
				EXPECT_TRUE(left.observed == right.observed && left.observed == reference.observed);
				EXPECT_TRUE(left.state.hash == right.state.hash && left.state.hash == reference.state.hash);
				EXPECT_TRUE(p1.CanRetire() && p2.CanRetire());
			}
		}
		for (int frame = 0; frame < 600; ++frame) {
			EXPECT_TRUE(left.observed[frame][0] == applied(0, frame));
			EXPECT_TRUE(left.observed[frame][1] == applied(1, frame));
		}
		EXPECT_TRUE(p1.GetStats().corrections > 0 && p2.GetStats().corrections > 0);
		EXPECT_EQ_INT(p1.GetStats().localDelayFrames, 1);
		EXPECT_EQ_INT(p2.GetStats().localDelayFrames, 1);
	}
	// Feed actual native datagram framing into the same GGPO model, including
	// multiple out-of-order batches and sequence wrap. Packet parsing does not
	// authenticate its source: the caller must bind the host inbox first.
	auto nativePacket = [](const std::vector<Tekken6Rollback::Batch> &batches, bool control = false) {
		std::vector<uint8_t> packet(12);
		auto half = [&](size_t at, uint16_t value) { packet[at] = uint8_t(value); packet[at + 1] = uint8_t(value >> 8); };
		half(4, 0x100); half(10, uint16_t(batches.size() + control));
		for (const auto &batch : batches) {
			const size_t offset = packet.size(), bodyBytes = 8 + 24 * batch.count;
			packet.resize(offset + 12 + bodyBytes);
			half(offset, uint16_t(12 + bodyBytes)); half(offset + 4, 5); half(offset + 10 + bodyBytes, 0xBEAF);
			size_t written = 0;
			if (!batch.Encode(packet.data() + offset + 10, bodyBytes, &written) || written != bodyBytes)
				return std::vector<uint8_t>{};
		}
		if (control) {
			const size_t offset = packet.size(); packet.resize(offset + 12);
			half(offset, 12); half(offset + 4, 4); half(offset + 10, 0xBEAF);
		}
		packet.resize(packet.size() + 2); half(packet.size() - 2, 0xDEAD);
		Tekken6Rollback::WriteWord(packet.data(), uint32_t(packet.size()));
		return packet;
	};
	auto nativeBatch = [&](uint32_t sequence, int frame, uint8_t count = 1) {
		Tekken6Rollback::Batch batch; batch.tag = 7; batch.sequence = sequence; batch.count = count;
		for (uint32_t i = 0; i < count; ++i) {
			const auto record = remoteRecord(frame + i);
			Tekken6Rollback::Input::FromNormalized(record.data(), record.size(), &batch.inputs[i]);
		}
		return batch;
	};
	for (int slot : {1, 2}) for (int delay : {0, 1, 2, 8}) {
		const uint32_t first = UINT32_MAX - 2;
		Model model;
		Session session({"ULUS10466", first, slot, 0, delay}, model.Bind());
		PacketReceiveStats counts{91, 92, 93};
		auto packet = nativePacket({nativeBatch(first, 0, 3)});
		if (delay) {
			EXPECT_TRUE(session.ReceiveNativeSamplePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Invalid);
			EXPECT_TRUE(counts.accepted == 91 && counts.duplicates == 92 && counts.outsideWindow == 93);
		}
		EXPECT_TRUE(session.SeedNativeDelay());
		EXPECT_TRUE(session.ReceiveNativeSample(first, remoteRecord(0)) == ReceiveResult::Accepted);
		const auto original = packet;
		EXPECT_TRUE(session.ReceiveNativeSamplePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
		EXPECT_TRUE(packet == original && counts.accepted == 2 && counts.duplicates == 1 && counts.outsideWindow == 0);
		EXPECT_TRUE(session.ReceiveNativeSamplePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
		EXPECT_TRUE(counts.accepted == 0 && counts.duplicates == 3 && counts.outsideWindow == 0);
		// A pre-origin packet must not replace startup padding, even at wrap.
		packet = nativePacket({nativeBatch(first - 1, 99)});
		EXPECT_TRUE(session.ReceiveNativeSamplePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
		EXPECT_TRUE(counts.accepted == 0 && counts.outsideWindow == 1 && !session.GetStats().faulted);
		EXPECT_TRUE(session.ReceiveNativeSample(first + 64 - delay, remoteRecord(64)) == ReceiveResult::Accepted);
		EXPECT_TRUE(session.ReceiveNativeSample(first + 65 - delay, remoteRecord(65)) == ReceiveResult::OutOfWindow);
		for (int frame = 0; frame < delay + 3; ++frame) {
			EXPECT_TRUE(session.Step(localRecord(frame)) == StepResult::Advanced);
			EXPECT_TRUE(model.observed[frame][2 - slot] == (frame < delay ? Record{} : remoteRecord(frame - delay)));
		}
		EXPECT_TRUE(session.Step(localRecord(100)) == StepResult::Waiting);
		EXPECT_FALSE(session.SeedNativeDelay());
	}
	for (int slot : {1, 2}) for (int delay : {0, 1, 2}) {
		Model ontime, late;
		GGPORollback::Config config{"ULUS10466", 0xFFFFFFF0U, slot, 8, delay};
		Session reference(config, ontime.Bind()), test(config, late.Bind());
		for (int frame = 0; frame < 128; ++frame) {
			EXPECT_TRUE(reference.Receive(config.firstSequence + frame, remoteRecord(frame)) == ReceiveResult::Accepted);
			EXPECT_TRUE(reference.Step(localRecord(frame)) == StepResult::Advanced);
			EXPECT_TRUE(test.Step(localRecord(frame)) == StepResult::Advanced);
			if (frame % 8 == 7) {
				std::vector<Tekken6Rollback::Batch> batches;
				for (int f = frame; f >= frame - 7; --f) batches.push_back(nativeBatch(config.firstSequence + f, f));
				const auto packet = nativePacket(batches, true);
				PacketReceiveStats counts;
				EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
				EXPECT_TRUE(counts.accepted == 8 && counts.duplicates == 0 && counts.outsideWindow == 0);
				EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
				EXPECT_TRUE(counts.accepted == 0 && counts.duplicates == 8 && counts.outsideWindow == 0);
				EXPECT_TRUE(test.Correct());
				EXPECT_TRUE(late.state.hash == ontime.state.hash && late.observed == ontime.observed);
			}
		}
		EXPECT_TRUE(test.GetStats().corrections == 16 && test.GetStats().replayedFrames == 128);
	}
	{
		Model model;
		Session test({"ULUS10466", 100, 1, 0, 0}, model.Bind());
		PacketReceiveStats counts{91, 92, 93};
		auto second = nativeBatch(101, 1); second.tag = 8;
		auto packet = nativePacket({nativeBatch(100, 0), second});
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::WrongTag);
		EXPECT_TRUE(counts.accepted == 91 && counts.duplicates == 92 && counts.outsideWindow == 93);
		EXPECT_TRUE(test.Step({}) == StepResult::Waiting);
		packet = nativePacket({nativeBatch(100, 0), nativeBatch(101, 1)});
		Tekken6Rollback::WirePacket wire;
		EXPECT_TRUE(Tekken6Rollback::WirePacket::Decode(packet.data(), packet.size(), &wire));
		packet[wire.messages[1].bodyOffset + 1] = 9;
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Invalid);
		EXPECT_TRUE(counts.accepted == 91 && counts.duplicates == 92 && counts.outsideWindow == 93);
		EXPECT_TRUE(test.Step({}) == StepResult::Waiting);
		packet.pop_back();
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7) == PacketReceiveResult::Invalid);
		EXPECT_TRUE(test.ReceiveNativePacket(nullptr, 0, 7) == PacketReceiveResult::Invalid);
		packet = nativePacket({}, true);
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::NoInputs);
		EXPECT_TRUE(counts.accepted == 0 && counts.duplicates == 0 && counts.outsideWindow == 0);
		packet = nativePacket({nativeBatch(100, 0, 0)});
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7) == PacketReceiveResult::NoInputs);
		packet = nativePacket({nativeBatch(99, 0), nativeBatch(165, 0)});
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
		EXPECT_TRUE(counts.accepted == 0 && counts.duplicates == 0 && counts.outsideWindow == 2);
		packet = nativePacket({nativeBatch(100, 0, 2)});
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Processed);
		EXPECT_TRUE(counts.accepted == 2 && counts.duplicates == 0 && counts.outsideWindow == 0);
		EXPECT_TRUE(test.Step({}) == StepResult::Advanced);
		second = nativeBatch(100, 0); second.inputs[0].words[0] ^= 1;
		packet = nativePacket({second});
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7, &counts) == PacketReceiveResult::Faulted);
		EXPECT_TRUE(counts.accepted == 2 && counts.duplicates == 0 && counts.outsideWindow == 0);
		EXPECT_TRUE(test.GetStats().faulted && test.Step({}) == StepResult::Faulted);
	}
	// A real packet may arrive after a frame ticket has been prepared. The
	// prepared prediction must be corrected after commit, without resampling.
	{
		Model model;
		auto callbacks = model.Bind();
		auto advance = callbacks.advance; callbacks.advance = {};
		Session test({"ULUS10466", 0xFFFFFFFFU, 2, 8, 0}, std::move(callbacks));
		auto local = localRecord(0);
		PreparedFrame frame;
		EXPECT_TRUE(test.PrepareFrame(&local, &frame) == PrepareResult::Ready && !frame.replay);
		const auto packet = nativePacket({nativeBatch(0xFFFFFFFFU, 0)});
		EXPECT_TRUE(test.ReceiveNativePacket(packet.data(), packet.size(), 7) == PacketReceiveResult::Processed);
		EXPECT_TRUE(advance(frame.inputs, false) && test.CommitFrame(frame.id));
		EXPECT_TRUE(test.PrepareFrame(nullptr, &frame) == PrepareResult::Ready && frame.replay && frame.frame == 0);
		EXPECT_TRUE(frame.inputs[0] == remoteRecord(0) && frame.inputs[1] == local);
		EXPECT_TRUE(advance(frame.inputs, true) && test.CommitFrame(frame.id));
		EXPECT_TRUE(test.PrepareFrame(nullptr, &frame) == PrepareResult::Idle);
		EXPECT_TRUE(model.state.frame == 1 && test.GetStats().lastCorrectionFrames == 1);
	}
	// Maximum prediction window must stall without consuming input or changing
	// state. Eight-frame corrections exercise the oldest retained snapshot.
	for (int budget : {0, 1, 6, 8}) {
		Model model;
		Session test({"ULUS10466", 10, 1, budget, 0}, model.Bind());
		for (int i = 0; i < budget; ++i) EXPECT_TRUE(test.Step(localRecord(i)) == StepResult::Advanced);
		EXPECT_TRUE(test.Step(localRecord(budget)) == StepResult::Waiting);
		EXPECT_EQ_INT(model.state.frame, budget);
		for (int i = 0; i <= budget; ++i) EXPECT_TRUE(test.Receive(10 + i, remoteRecord(i)) == ReceiveResult::Accepted);
		EXPECT_TRUE(test.Step(localRecord(budget)) == StepResult::Advanced);
		EXPECT_EQ_INT(test.GetStats().lastCorrectionFrames, budget);
		for (int i = 0; i <= budget; ++i) EXPECT_TRUE(model.observed[i][0] == localRecord(i));
	}
	// Confirmed-only and one-frame modes must continue past frame zero.
	for (int budget : {0, 1}) {
		Model model;
		Session test({"ULUS10466", 0, 1, budget, 0}, model.Bind());
		for (int frame = 0; frame < 300; ++frame) {
			EXPECT_TRUE(test.Receive(frame, remoteRecord(frame)) == ReceiveResult::Accepted);
			EXPECT_TRUE(test.Step(localRecord(frame)) == StepResult::Advanced);
		}
		EXPECT_TRUE(test.GetStats().corrections == 0);
	}
	// Held prediction must retain direction/auxiliary but not transient flags.
	{
		Model model;
		Session test({"ULUS10466", 0, 1, 8, 0}, model.Bind());
		auto record = remoteRecord(1);
		EXPECT_TRUE(test.Receive(0, record) == ReceiveResult::Accepted);
		EXPECT_TRUE(test.Step({}) == StepResult::Advanced);
		EXPECT_TRUE(test.Step({}) == StepResult::Advanced);
		for (int offset : {4, 8, 16, 20}) memset(record.data() + offset, 0, 4);
		EXPECT_TRUE(model.observed[1][1] == record);
		EXPECT_TRUE(test.Receive(1, record) == ReceiveResult::Accepted);
		EXPECT_TRUE(test.Correct());
		EXPECT_TRUE(test.GetStats().corrections == 0);
	}
	{
		Model model;
		Session test({"ULUS10466", 123, 1, 8, 0}, model.Bind());
		Record invalid{}; invalid[24] = 1;
		EXPECT_TRUE(test.Receive(123, invalid) == ReceiveResult::Invalid);
		invalid = {}; invalid[72] = 2;
		EXPECT_TRUE(test.Receive(123, invalid) == ReceiveResult::Invalid);
		EXPECT_TRUE(test.Receive(122, {}) == ReceiveResult::OutOfWindow);
		EXPECT_TRUE(test.Receive(188, {}) == ReceiveResult::OutOfWindow);
		EXPECT_TRUE(test.Receive(123, {}) == ReceiveResult::Accepted);
		EXPECT_TRUE(test.Receive(123, {}) == ReceiveResult::Duplicate);
		EXPECT_TRUE(test.Receive(123, remoteRecord(1)) == ReceiveResult::Faulted);
		EXPECT_TRUE(test.Step({}) == StepResult::Faulted && !test.Error().empty());
	}
	// Failed state callbacks must never report a successful correction.
	for (int failure = 0; failure < 3; ++failure) {
		Model model;
		{
			Session test({"ULUS10466", 0, 1, 8, 0}, model.Bind());
			EXPECT_TRUE(test.Step({}) == StepResult::Advanced);
			model.failSave = failure == 0; model.failLoad = failure == 1; model.failAdvance = failure == 2;
			EXPECT_TRUE(test.Receive(0, remoteRecord(1)) == ReceiveResult::Accepted);
			EXPECT_TRUE(!test.Correct());
			EXPECT_TRUE(test.GetStats().faulted && test.GetStats().corrections == 0 && test.GetStats().lastCorrectionFrames == 0);
		}
		EXPECT_EQ_INT(model.saves, model.releases);
	}
	{
		Model model;
		model.failSave = true;
		Session test({"ULUS10466", 0, 1, 8, 0}, model.Bind());
		EXPECT_TRUE(test.Step({}) == StepResult::Faulted && model.state.frame == 0);
	}
	for (const char *disc : {"UCES00356", "ULUS00000"}) {
		Model model;
		Session unsupported({disc, 0, 1, 8, 0}, model.Bind());
		EXPECT_TRUE(unsupported.GetStats().faulted && unsupported.Step({}) == StepResult::Faulted);
	}
	return TestGGPOSparseCheckpoints(false) && TestGGPOSparseCheckpoints(false, true) && TestGGPOSparseCheckpoints(false, true, true);
}

bool TestRollbackSnapshotStore() {
	{
		// Round-start prefault fills spares up to the store's limit and budget.
		RollbackFlatSnapshotStore flat(3, 3 * 1024, 3);
		EXPECT_EQ_INT((int)flat.MaxSpareBuffers(), 3);
		size_t accepted = 0;
		while (flat.SpareCount() < flat.MaxSpareBuffers()) {
			std::vector<u8> buffer(1024);
			if (!flat.RecycleCaptureBuffer(buffer)) break;
			++accepted;
		}
		EXPECT_EQ_INT((int)accepted, 3);
		EXPECT_EQ_INT((int)flat.SpareCount(), 3);
		// A capture takes a prepared (touched) spare instead of a fresh buffer.
		std::vector<u8> scratch;
		flat.PrepareCaptureBuffer(&scratch);
		EXPECT_TRUE(scratch.size() == 1024 && flat.SpareCount() == 2);
		// The budget still bounds the loop: a smaller store accepts fewer.
		RollbackFlatSnapshotStore tight(3, 2 * 1024, 3);
		accepted = 0;
		while (tight.SpareCount() < tight.MaxSpareBuffers()) {
			std::vector<u8> buffer(1024);
			if (!tight.RecycleCaptureBuffer(buffer)) break;
			++accepted;
		}
		EXPECT_EQ_INT((int)accepted, 2);
	}
	{
		std::array<u8, 64> current{}, incoming{};
		for (size_t i = 0; i < current.size(); ++i) current[i] = incoming[i] = (u8)i;
		using Cache = TextureCacheCommon;
		EXPECT_TRUE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data(), 64));
		EXPECT_TRUE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data() + 8, 32));
		incoming[8] ^= 1;
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data() + 8, 32));
		incoming[8] ^= 1; incoming[39] ^= 1;
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data() + 8, 32));
		EXPECT_TRUE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data() + 40, 24));
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 63, current.data() + 40, 24));
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data() + 1, incoming.data(), 63, current.data(), 1));
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data() + 64, 1));
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data(), incoming.data(), 64, current.data(), 0));
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(nullptr, incoming.data(), 64, current.data(), 1));
		EXPECT_FALSE(Cache::RollbackRangeUnchanged(current.data(), nullptr, 64, current.data(), 1));
	}
	using Store = RollbackSnapshotStore;
	using Result = Store::Result;
	constexpr size_t page = Store::SNAPSHOT_PAGE_BYTES;
	{
		// Parallel capture must split at serialized page boundaries even when
		// the source region begins inside a page. Retained states stay exact.
		Store store(8, page * 80);
		std::vector<u8> source(page * 8 + 17, 0xA5), staged(source.size() + 123, 0xCD), output;
		std::vector<std::vector<u8>> expected;
		for (int frame = 0; frame < 8; ++frame) {
			source[frame * page + 19] ^= 0x11;
			Store::CopyReuse proof;
			EXPECT_TRUE(store.CopyForCapture(staged, 123, source.data(), 0, &proof));
			const size_t split = page * 4 - 123;
			bool first = false, second = false;
			std::thread worker([&]() { first = store.CopyForCapture(staged, 123, source.data(), split, &proof); });
			second = store.CopyForCapture(staged, page * 4, source.data() + split, source.size() - split, &proof);
			worker.join();
			EXPECT_TRUE(first && second && store.Capture(frame, staged, &proof) == Result::Stored);
			expected.emplace_back(source);
		}
		for (int frame = 0; frame < 8; ++frame) {
			EXPECT_TRUE(store.Restore(frame, &output));
			EXPECT_TRUE(memcmp(output.data() + 123, expected[frame].data(), source.size()) == 0);
		}
	}
	{
		Store fused(4, page * 16), foreign(4, page * 16);
		std::vector<u8> source(page * 3 + 19, 0xA5), staged(source.size(), 0xCD), restored;
		EXPECT_TRUE(fused.Capture(1, source) == Result::Stored);
		Store::CopyReuse reuse;
		EXPECT_TRUE(fused.CopyForCapture(staged, 0, source.data(), source.size(), &reuse));
		EXPECT_TRUE(staged != source);  // Unchanged full pages have not been copied.
		Store::CopyReuse moved(std::move(reuse));
		EXPECT_TRUE(fused.Capture(2, staged, &reuse) == Result::InvalidState);
		EXPECT_FALSE(fused.CopyForCapture(staged, 0, source.data(), 1, &reuse));
		reuse = std::move(moved);
		const u8 changed = 0x11;
		EXPECT_TRUE(fused.CopyForCapture(staged, page + 3, &changed, 1, &reuse));
		source[page + 3] = changed;  // A partial overlap preserves the rest of the page.
		EXPECT_TRUE(foreign.Capture(2, staged, &reuse) == Result::InvalidState);
		EXPECT_TRUE(fused.Capture(2, staged, &reuse) == Result::Stored);
		EXPECT_TRUE(fused.Restore(2, &restored) && restored == source);
		EXPECT_TRUE(fused.PageBytes() == page * 5);
		EXPECT_TRUE(fused.Capture(3, staged, &reuse) == Result::InvalidState);
		EXPECT_FALSE(fused.CopyForCapture(staged, 0, source.data(), 1, &reuse));
		EXPECT_TRUE(fused.ReleaseFrame(1) && fused.PageBytes() == page * 4);
		EXPECT_TRUE(fused.Restore(2, &restored) && restored == source);
		Store::CopyReuse ranges;
		staged.assign(staged.size(), 0xEE);
		EXPECT_TRUE(fused.CopyForCapture(staged, 0, source.data(), 17, &ranges));
		EXPECT_TRUE(fused.CopyForCapture(staged, 17, source.data() + 17, source.size() - 17, &ranges));
		EXPECT_TRUE(fused.Capture(3, staged, &ranges) == Result::Stored);
		EXPECT_TRUE(fused.Restore(3, &restored) && restored == source);
		EXPECT_TRUE(fused.ReleaseFrame(2) && fused.PageBytes() == page * 4);
		fused.Clear();
		EXPECT_TRUE(fused.Capture(3, source) == Result::Stored);
		EXPECT_TRUE(fused.Capture(4, staged, &ranges) == Result::InvalidState);
	}
	{
		// A partial rewrite can undo the only difference in a fully classified
		// page. Downgrade its proof so sharing works even with no page budget left.
		Store store(4, page * 2);
		std::vector<u8> initial(page * 2, 0xA5), changed = initial, staged(initial.size(), 0xCD), output;
		EXPECT_TRUE(store.Capture(1, initial) == Result::Stored);
		changed[page - 1] ^= 1;
		Store::CopyReuse proof;
		EXPECT_TRUE(store.CopyForCapture(staged, 0, changed.data(), changed.size(), &proof));
		EXPECT_TRUE(store.Capture(2, staged, &proof) == Result::BudgetExceeded);
		EXPECT_TRUE(store.Count() == 1 && store.PageBytes() == page * 2);
		EXPECT_TRUE(store.CopyForCapture(staged, page - 1, initial.data() + page - 1, 1, &proof));
		EXPECT_TRUE(store.Capture(2, staged, &proof) == Result::Stored);
		EXPECT_TRUE(store.Restore(2, &output) && output == initial);
		EXPECT_TRUE(store.ReleaseFrame(1) && store.PageBytes() == page * 2);
		EXPECT_TRUE(store.ReleaseFrame(2) && store.PageBytes() == 0); // Proof owns no charged pages.
		EXPECT_TRUE(store.Capture(3, initial) == Result::Stored);
		Store::CopyReuse overwrite;
		EXPECT_TRUE(store.CopyForCapture(staged, 0, initial.data(), initial.size(), &overwrite));
		EXPECT_TRUE(store.CopyForCapture(staged, 0, changed.data(), changed.size(), &overwrite));
		EXPECT_TRUE(store.CopyForCapture(staged, 0, initial.data(), initial.size(), &overwrite));
		EXPECT_TRUE(store.Capture(4, staged, &overwrite) == Result::Stored);
		EXPECT_TRUE(store.Restore(4, &output) && output == initial);
		store.Clear();
		std::fill(changed.begin(), changed.end(), 0);
		EXPECT_TRUE(store.Capture(5, initial) == Result::Stored);
		EXPECT_TRUE(store.ReleaseFrame(5));
		Store::CopyReuse zeros;
		EXPECT_TRUE(store.CopyForCapture(staged, 0, changed.data(), changed.size(), &zeros));
		EXPECT_TRUE(store.Capture(6, staged, &zeros) == Result::Stored);
		EXPECT_TRUE(store.PageBytes() == page && store.Restore(6, &output) && output == changed);
		EXPECT_TRUE(store.ReleaseFrame(6) && store.PageBytes() == 0);
	}
	{
		// A rejected capture can tentatively share pages without retaining them
		// or consuming a capture ID. Check both full and partial-page changes.
		Store rejected(4, page * 4);
		std::vector<uint8_t> first(page * 2 + 7, 0xA5), changed = first, output;
		changed[page] = 0x5A;
		changed.back() = 0x11;
		EXPECT_TRUE(rejected.Capture(1, first) == Result::Stored);
		EXPECT_TRUE(rejected.Capture(2, changed) == Result::BudgetExceeded);
		EXPECT_TRUE(rejected.Count() == 1 && rejected.PageBytes() == 3 * page);
		EXPECT_TRUE(rejected.Restore(1, &output) && output == first);
		changed.back() = first.back();
		EXPECT_TRUE(rejected.Capture(2, changed) == Result::Stored);
		EXPECT_TRUE(rejected.PageBytes() == 4 * page);
		EXPECT_TRUE(rejected.ReleaseFrame(1) && rejected.PageBytes() == 3 * page);
		EXPECT_TRUE(rejected.Restore(2, &output) && output == changed);
		EXPECT_TRUE(rejected.ReleaseFrame(2) && rejected.PageBytes() == 0);
	}
	{
		Store owned(4, page * 4);
		std::vector<uint8_t> a(page * 2, 1), b = a, result;
		b[page] = 2;
		EXPECT_TRUE(owned.Capture(100, a) == Result::Stored);
		EXPECT_TRUE(owned.Capture(101, b) == Result::Stored);
		EXPECT_TRUE(owned.Capture(102, b) == Result::Stored);
		EXPECT_TRUE(owned.ReleaseFrame(101) && !owned.ReleaseFrame(101));
		EXPECT_TRUE(owned.PageBytes() == 3 * page && owned.Count() == 2);
		EXPECT_TRUE(owned.Restore(100, &result) && result == a);
		EXPECT_TRUE(owned.Restore(102, &result) && result == b);
		EXPECT_TRUE(owned.ReleaseFrame(100) && owned.PageBytes() == 2 * page);
		EXPECT_TRUE(owned.Restore(102, &result) && result == b);
		EXPECT_TRUE(owned.ReleaseFrame(102) && owned.PageBytes() == 0 && owned.Count() == 0);
	}
	{
		Store zeros(4, page * 2);
		std::vector<uint8_t> a(page * 6, 0), b = a, output;
		b[page * 2 + 19] = 7;
		EXPECT_TRUE(zeros.Capture(1, a) == Result::Stored && zeros.PageBytes() == page);
		EXPECT_TRUE(zeros.Capture(2, b) == Result::Stored && zeros.PageBytes() == 2 * page);
		EXPECT_TRUE(zeros.ReleaseFrame(1));
		EXPECT_TRUE(zeros.Restore(2, &output) && output == b);
		EXPECT_TRUE(zeros.Capture(3, a) == Result::Stored && zeros.PageBytes() == 2 * page);
		EXPECT_TRUE(zeros.ReleaseFrame(2) && zeros.PageBytes() == page);
		EXPECT_TRUE(zeros.Restore(3, &output) && output == a);
		EXPECT_TRUE(zeros.ReleaseFrame(3) && zeros.PageBytes() == 0);
		// The weak shared-zero reference must not keep a retired page in budget.
		EXPECT_TRUE(zeros.Capture(4, a) == Result::Stored && zeros.PageBytes() == page);
		EXPECT_TRUE(zeros.Restore(4, &output) && output == a);
		zeros.Clear();
		EXPECT_TRUE(zeros.PageBytes() == 0);
	}
	{
		using Flat = RollbackFlatSnapshotStore;
		Flat flat(3, page * 10);
		std::vector<u8> first(page + 7, 0x21), second = first, restored;
		const auto original = first;
		const auto *releasedData = first.data();
		const size_t releasedCapacity = first.capacity();
		second[page + 3] = 0x43;
		const auto expectedSecond = second;
		EXPECT_TRUE(flat.CaptureOwned(10, first) == Result::Stored && first.empty());
		EXPECT_TRUE(flat.CaptureOwned(20, second) == Result::Stored && second.empty());
		first.assign(13, 0xEE); // Reusing the caller cannot change the transferred state.
		EXPECT_TRUE(flat.Restore(10, &restored) && restored == original);
		EXPECT_TRUE(flat.UniqueBytes() == original.size() + expectedSecond.size());
		EXPECT_TRUE(flat.PageBytes() == flat.UniqueBytes());
		EXPECT_TRUE(flat.ReleaseFrame(10) && !flat.ReleaseFrame(10));
		EXPECT_TRUE(flat.Count() == 1 && flat.UniqueBytes() == expectedSecond.size());
		EXPECT_TRUE(flat.SpareBytes() == releasedCapacity);
		const auto caller = first;
		flat.PrepareCaptureBuffer(&first);
		EXPECT_TRUE(first == caller && flat.SpareBytes() == releasedCapacity);
		std::vector<u8> capture;
		capture.reserve(page * 20); // The caller's empty allocation is not retained as the spare.
		flat.PrepareCaptureBuffer(&capture);
		EXPECT_TRUE(capture.data() == releasedData && capture == original);
		EXPECT_TRUE(capture.size() == original.size() && flat.SpareBytes() == 0);
		std::fill(capture.begin(), capture.end(), 0x87);
		const auto expectedThird = capture;
		EXPECT_TRUE(flat.CaptureOwned(30, capture) == Result::Stored);
		EXPECT_TRUE(flat.Restore(20, &restored) && restored == expectedSecond);
		EXPECT_TRUE(flat.Restore(30, &restored) && restored == expectedThird);
		EXPECT_FALSE(flat.Restore(30, nullptr));
		EXPECT_FALSE(flat.Restore(29, &restored));
		EXPECT_TRUE(restored == expectedThird);
		EXPECT_TRUE(flat.ReleaseFrame(20) && flat.SpareBytes() > 0);
		flat.Clear();
		EXPECT_TRUE(flat.Count() == 0 && flat.UniqueBytes() == 0 && flat.RetainedCapacityBytes() == 0);
		EXPECT_TRUE(flat.SpareBytes() == 0 && flat.FirstFrame() == 0 && flat.LastFrame() == 0);
		flat.PrepareCaptureBuffer(nullptr);
		flat.PrepareCaptureBuffer(&capture);
		EXPECT_TRUE(capture.empty());
	}
	{
		using Flat = RollbackFlatSnapshotStore;
		Flat flat(3, page * 6);
		std::vector<u8> bytes(page + 7, 0x29), scratch;
		const auto expected = bytes;
		const auto *owned = bytes.data();
		EXPECT_TRUE(flat.CaptureOwned(9, bytes) == Result::Stored);
		auto root = flat.ReadFrame(9);
		EXPECT_TRUE(root && root->data() == owned && *root == expected);
		EXPECT_FALSE(flat.ReadFrame(8));
		EXPECT_TRUE(flat.ReleaseFrame(9) && !flat.ReadFrame(9));
		EXPECT_TRUE(flat.Count() == 0 && flat.RetainedCapacityBytes() == 0);
		EXPECT_TRUE(flat.SpareBytes() == 0); // A borrowed image cannot be recycled.
		flat.PrepareCaptureBuffer(&scratch);
		EXPECT_TRUE(scratch.empty());
		for (uint64_t id = 10; id < 90; ++id) {
			flat.PrepareCaptureBuffer(&scratch);
			scratch.assign(page + id % 17, (u8)id);
			EXPECT_TRUE(flat.CaptureOwned(id, scratch) == Result::Stored);
			EXPECT_TRUE(*root == expected);
			EXPECT_TRUE(flat.ReleaseFrame(id));
		}
		flat.Clear();
		EXPECT_TRUE(root->data() == owned && *root == expected);
		root.reset();
		EXPECT_TRUE(flat.Count() == 0 && flat.SpareBytes() == 0);
	}
	{
		// Read leases survive store-vector relocation, corrected-branch discard,
		// and destruction. Store capacity/order/budget failures remain transactional.
		RollbackFlatSnapshotStore::ReadLease first, last;
		std::vector<u8> expected(16, 0xA1);
		{
			RollbackFlatSnapshotStore flat(24, 1024);
			for (uint64_t id = 0xFFFFFFFFULL; id < 0x100000010ULL; ++id) {
				std::vector<u8> bytes(16, (u8)id);
				if (id == 0xFFFFFFFFULL) bytes = expected;
				EXPECT_TRUE(flat.CaptureOwned(id, bytes) == Result::Stored);
				if (id == 0xFFFFFFFFULL) first = flat.ReadFrame(id);
				last = flat.ReadFrame(id);
			}
			flat.DiscardBefore(0x100000001ULL);
			flat.DiscardAfter(0x10000000DULL);
			EXPECT_TRUE(first && *first == expected);
			EXPECT_TRUE(last && last->front() == 15);
		}
		EXPECT_TRUE(*first == expected && last->front() == 15);
	}
	{
		std::vector<u8> first(16, 0x12), candidate(16, 0x34), empty, restored;
		first.reserve(32);
		RollbackFlatSnapshotStore flat(2, first.capacity() + candidate.capacity());
		const auto expectedFirst = first;
		EXPECT_TRUE(flat.CaptureOwned(0xFFFFFFFFULL, first) == Result::Stored);
		const auto expectedCandidate = candidate;
		const auto *candidateData = candidate.data();
		const size_t candidateCapacity = candidate.capacity();
		EXPECT_TRUE(flat.CaptureOwned(0x100000000ULL, empty) == Result::InvalidState);
		EXPECT_TRUE(flat.CaptureOwned(0xFFFFFFFFULL, candidate) == Result::FrameOrder);
		EXPECT_TRUE(candidate == expectedCandidate && candidate.data() == candidateData);
		EXPECT_TRUE(candidate.capacity() == candidateCapacity && flat.Count() == 1);
		EXPECT_TRUE(flat.Restore(0xFFFFFFFFULL, &restored) && restored == expectedFirst);
		EXPECT_TRUE(flat.CaptureOwned(0x100000000ULL, candidate) == Result::Stored);
		std::vector<u8> full{1, 2, 3};
		const auto *fullData = full.data();
		EXPECT_TRUE(flat.CaptureOwned(0x100000001ULL, full) == Result::Full);
		EXPECT_TRUE(full == std::vector<u8>({1, 2, 3}) && full.data() == fullData);
		EXPECT_TRUE(flat.Count() == flat.MaxSnapshots() && flat.LastFrame() == 0x100000000ULL);
		flat.Clear();
		EXPECT_TRUE(flat.CaptureOwned(0, full) == Result::Stored); // Clear resets retained ID order.
	}
	{
		// Charge allocation capacity while retaining the exact logical byte count.
		std::vector<u8> first(16, 0x12), candidate(16, 0x34), restored;
		first.reserve(32);
		candidate.reserve(first.capacity() * 2);
		const size_t firstCapacity = first.capacity(), capacity = candidate.capacity();
		RollbackFlatSnapshotStore flat(4, capacity);
		EXPECT_TRUE(flat.CaptureOwned(10, first) == Result::Stored);
		const auto expected = candidate;
		const auto *candidateData = candidate.data();
		EXPECT_TRUE(flat.CaptureOwned(20, candidate) == Result::BudgetExceeded);
		EXPECT_TRUE(candidate == expected && candidate.data() == candidateData && candidate.capacity() == capacity);
		EXPECT_TRUE(flat.Count() == 1 && flat.UniqueBytes() == 16 && flat.RetainedCapacityBytes() == firstCapacity);
		EXPECT_TRUE(flat.ReleaseFrame(10) && flat.UniqueBytes() == 0 && flat.RetainedCapacityBytes() == 0);
		EXPECT_TRUE(flat.SpareBytes() == firstCapacity && flat.CaptureOwned(20, candidate) == Result::Stored);
		EXPECT_TRUE(flat.UniqueBytes() == expected.size() && flat.RetainedCapacityBytes() == capacity);
		EXPECT_TRUE(flat.Restore(20, &restored) && restored == expected);
		RollbackFlatSnapshotStore noSlots(0, 64), noBudget(1, 0);
		std::vector<u8> one{1};
		EXPECT_TRUE(noSlots.CaptureOwned(0, one) == Result::Full);
		EXPECT_TRUE(noBudget.CaptureOwned(0, one) == Result::BudgetExceeded && one == std::vector<u8>({1}));
	}
	{
		RollbackFlatSnapshotStore flat(6, page * 8);
		std::vector<std::pair<uint64_t, std::vector<u8>>> expected;
		for (uint64_t id : {100ULL, 105ULL, 110ULL, 115ULL}) {
			std::vector<u8> bytes(page, (u8)id);
			expected.emplace_back(id, bytes);
			EXPECT_TRUE(flat.CaptureOwned(id, bytes) == Result::Stored);
		}
		flat.DiscardBefore(105);
		EXPECT_TRUE(flat.Count() == 3 && flat.FirstFrame() == 105 && flat.UniqueBytes() == page * 3);
		flat.DiscardAfter(110);
		EXPECT_TRUE(flat.Count() == 2 && flat.LastFrame() == 110 && flat.UniqueBytes() == page * 2);
		std::vector<u8> bytes, restored;
		flat.PrepareCaptureBuffer(&bytes);
		bytes.resize(3); bytes[0] = 7; bytes[1] = 8; bytes[2] = 9;
		EXPECT_TRUE(flat.CaptureOwned(120, bytes) == Result::Stored);
		EXPECT_TRUE(flat.Restore(105, &restored) && restored == expected[1].second);
		EXPECT_TRUE(flat.Restore(110, &restored) && restored == expected[2].second);
		EXPECT_TRUE(flat.Restore(120, &restored) && restored == std::vector<u8>({7, 8, 9}));
		flat.DiscardBefore(121);
		EXPECT_TRUE(flat.Count() == 0 && flat.UniqueBytes() == 0 && flat.RetainedCapacityBytes() == 0);
		EXPECT_TRUE(flat.SpareBytes() == page);
		flat.Clear();
		EXPECT_TRUE(flat.SpareBytes() == 0);
	}
	{
		// Reclamation and corrected branches preserve every older byte, including
		// variable-size partial tails in recycled buffers.
		RollbackFlatSnapshotStore flat(10, page * 80, 3);
		std::vector<std::pair<uint64_t, std::vector<u8>>> reference;
		std::vector<u8> capture, restored;
		for (uint64_t id = 1; id <= 250; ++id) {
			if (reference.size() == 10) {
				EXPECT_TRUE(flat.ReleaseFrame(reference.front().first));
				reference.erase(reference.begin());
			}
			flat.PrepareCaptureBuffer(&capture);
			capture.resize(page * 3 + id % 3);
			std::fill(capture.begin(), capture.end(), (u8)id);
			capture.back() ^= 0xA5;
			reference.emplace_back(id, capture);
			EXPECT_TRUE(flat.CaptureOwned(id, capture) == Result::Stored && capture.empty());
			if (id % 13 == 0) {
				flat.DiscardAfter(reference[reference.size() - 3].first);
				reference.resize(reference.size() - 2);
			}
			for (const auto &state : reference) {
				EXPECT_TRUE(flat.Restore(state.first, &restored) && restored == state.second);
			}
			EXPECT_TRUE(flat.Count() == reference.size() && flat.RetainedCapacityBytes() <= page * 80);
			EXPECT_TRUE(flat.RetainedCapacityBytes() + flat.SpareBytes() <= page * 80);
		}
	}
	{
		// Three simultaneous roots can all recycle across a confirmed batch.
		// Reuse preserves initialized length and never changes borrowed images.
		RollbackFlatSnapshotStore flat(3, page * 3, 3);
		std::array<const u8 *, 3> allocations{};
		for (uint64_t id = 0; id < 3; ++id) {
			std::vector<u8> bytes(page, (u8)(0x40 + id));
			allocations[id] = bytes.data();
			EXPECT_TRUE(flat.CaptureOwned(id, bytes) == Result::Stored);
		}
		flat.DiscardBefore(3);
		EXPECT_TRUE(flat.Count() == 0 && flat.SpareBytes() == page * 3);
		for (uint64_t id = 3; id < 36; id += 3) {
			std::array<bool, 3> reused{};
			for (size_t slot = 0; slot < 3; ++slot) {
				std::vector<u8> bytes;
				flat.PrepareCaptureBuffer(&bytes);
				EXPECT_TRUE(bytes.size() == page && bytes.capacity() == page);
				const auto found = std::find(allocations.begin(), allocations.end(), bytes.data());
				EXPECT_TRUE(found != allocations.end() && !reused[found - allocations.begin()]);
				reused[found - allocations.begin()] = true;
				std::fill(bytes.begin(), bytes.end(), (u8)(id + slot));
				EXPECT_TRUE(flat.CaptureOwned(id + slot, bytes) == Result::Stored);
				EXPECT_TRUE(flat.RetainedCapacityBytes() + flat.SpareBytes() == page * 3);
			}
			for (size_t slot = 0; slot < 3; ++slot) {
				auto saved = flat.ReadFrame(id + slot);
				EXPECT_TRUE(saved && *saved == std::vector<u8>(page, (u8)(id + slot)));
			}
			flat.DiscardBefore(id + 3);
			EXPECT_TRUE(flat.SpareBytes() == page * 3);
		}
		auto scratch = std::vector<u8>{};
		flat.PrepareCaptureBuffer(&scratch);
		EXPECT_TRUE(flat.CaptureOwned(40, scratch) == Result::Stored);
		auto borrowed = flat.ReadFrame(40);
		const auto original = *borrowed;
		EXPECT_TRUE(flat.ReleaseFrame(40) && flat.SpareBytes() == page * 2);
		flat.Clear();
		EXPECT_TRUE(*borrowed == original && flat.SpareBytes() == 0);
	}
	{
		// A retired, unborrowed checkpoint can initialize the first recovery head.
		// Head writes/growth/teardown cannot change a retained or leased root.
		RollbackFlatSnapshotStore flat(3, page * 30, 3);
		std::vector<u8> retired(page + 7, 0x12), root(page + 7, 0x34), head, spareHead;
		retired.reserve(page * 10); root.reserve(page * 10);
		const auto *recycled = retired.data();
		EXPECT_TRUE(flat.CaptureOwned(1, retired) == Result::Stored);
		EXPECT_TRUE(flat.CaptureOwned(2, root) == Result::Stored);
		auto lease = flat.ReadFrame(2);
		EXPECT_TRUE(flat.ReleaseFrame(1));
		flat.PrepareCaptureBuffer(&head);
		EXPECT_TRUE(head.data() == recycled && head.size() == page + 7 && flat.SpareBytes() == 0);
		for (size_t size = page + 8; size < page * 2; size += 37) {
			head.resize(size); std::fill(head.begin(), head.end(), 0x56);
			EXPECT_TRUE(head.data() == recycled && head.capacity() == page * 10);
			EXPECT_TRUE(*lease == std::vector<u8>(page + 7, 0x34));
			// Same initialized head handover used after a successful correction.
			head.swap(spareHead); head.clear(); head.swap(spareHead);
			EXPECT_TRUE(head.size() == size && head.front() == 0x56 && head.back() == 0x56);
		}
		EXPECT_TRUE(flat.ReleaseFrame(2) && flat.SpareBytes() == 0);
		flat.Clear();
		EXPECT_TRUE(head.data() == recycled && *lease == std::vector<u8>(page + 7, 0x34));
	}
	{
		// New caller allocations may evict cached bytes only after successful
		// capture. Invalid order/budget/capacity cannot mutate the spare pool.
		RollbackFlatSnapshotStore flat(3, 192, 3);
		for (uint64_t id = 0; id < 3; ++id) {
			std::vector<u8> bytes(64, (u8)id);
			EXPECT_TRUE(flat.CaptureOwned(id, bytes) == Result::Stored);
		}
		flat.DiscardBefore(3);
		EXPECT_TRUE(flat.SpareBytes() == 192);
		std::vector<u8> oversized(193, 0xFF), empty;
		EXPECT_TRUE(flat.CaptureOwned(4, oversized) == Result::BudgetExceeded);
		EXPECT_TRUE(flat.CaptureOwned(4, empty) == Result::InvalidState);
		EXPECT_TRUE(flat.SpareBytes() == 192 && oversized.size() == 193);
		std::vector<u8> large(128, 0xAB);
		EXPECT_TRUE(flat.CaptureOwned(4, large) == Result::Stored);
		EXPECT_TRUE(flat.RetainedCapacityBytes() == 128 && flat.SpareBytes() == 64);
		std::vector<u8> duplicate(16, 0xDE);
		EXPECT_TRUE(flat.CaptureOwned(4, duplicate) == Result::FrameOrder);
		EXPECT_TRUE(flat.SpareBytes() == 64 && duplicate == std::vector<u8>(16, 0xDE));
		auto retained = flat.ReadFrame(4);
		EXPECT_TRUE(retained && *retained == std::vector<u8>(128, 0xAB));
		EXPECT_TRUE(flat.ReleaseFrame(4) && flat.SpareBytes() == 64);
		flat.Clear();
		EXPECT_TRUE(*retained == std::vector<u8>(128, 0xAB));
		RollbackFlatSnapshotStore uncached(1, 64, 0);
		std::vector<u8> bytes(64, 1);
		EXPECT_TRUE(uncached.CaptureOwned(0, bytes) == Result::Stored);
		EXPECT_TRUE(uncached.ReleaseFrame(0) && uncached.SpareBytes() == 0);
		// Fixed metadata clamps a caller's oversized cache request.
		RollbackFlatSnapshotStore capped(24, 24 * 16, 24);
		for (uint64_t id = 0; id < 24; ++id) {
			std::vector<u8> state(16, (u8)id);
			EXPECT_TRUE(capped.CaptureOwned(id, state) == Result::Stored);
		}
		capped.DiscardBefore(24);
		EXPECT_TRUE(capped.SpareBytes() == 16 * 16);
	}
	{
		// Transfer initialized work buffers between independent round stores.
		// No snapshot identity crosses the boundary and borrowed roots stay immutable.
		RollbackFlatSnapshotStore idle(3, page * 3, 3);
		std::vector<u8> borrowedBytes(page, 0x81), recycledBytes(page, 0x42);
		RollbackFlatSnapshotStore first(3, page * 3, 3);
		EXPECT_TRUE(first.CaptureOwned(1, borrowedBytes) == Result::Stored);
		const auto lease = first.ReadFrame(1);
		EXPECT_TRUE(first.ReleaseFrame(1) && first.SpareBytes() == 0);
		const auto *originalAllocation = recycledBytes.data();
		EXPECT_TRUE(first.RecycleCaptureBuffer(recycledBytes) && recycledBytes.empty());
		std::vector<u8> transfer;
		first.PrepareCaptureBuffer(&transfer);
		EXPECT_TRUE(transfer.data() == originalAllocation && transfer == std::vector<u8>(page, 0x42));
		EXPECT_TRUE(idle.RecycleCaptureBuffer(transfer) && first.Count() == 0 && idle.Count() == 0);
		first.Clear();
		for (int round = 0; round < 20; ++round) {
			RollbackFlatSnapshotStore next(3, page * 3, 3);
			idle.PrepareCaptureBuffer(&transfer);
			EXPECT_TRUE(transfer.data() == originalAllocation && next.RecycleCaptureBuffer(transfer));
			EXPECT_TRUE(idle.SpareBytes() == 0 && next.Count() == 0);
			next.PrepareCaptureBuffer(&transfer);
			std::fill(transfer.begin(), transfer.end(), (u8)round);
			EXPECT_TRUE(next.CaptureOwned(1, transfer) == Result::Stored);
			std::vector<u8> restored;
			EXPECT_TRUE(next.Restore(1, &restored) && restored == std::vector<u8>(page, (u8)round));
			EXPECT_TRUE(*lease == std::vector<u8>(page, 0x81));
			EXPECT_TRUE(next.ReleaseFrame(1));
			next.PrepareCaptureBuffer(&transfer);
			EXPECT_TRUE(idle.RecycleCaptureBuffer(transfer));
		}
		std::vector<u8> tooLarge(page * 4, 0xBB), empty;
		EXPECT_FALSE(idle.RecycleCaptureBuffer(tooLarge));
		EXPECT_FALSE(idle.RecycleCaptureBuffer(empty));
		EXPECT_TRUE(tooLarge == std::vector<u8>(page * 4, 0xBB) && idle.SpareBytes() == page);
		idle.Clear();
		EXPECT_TRUE(idle.SpareBytes() == 0 && *lease == std::vector<u8>(page, 0x81));
	}
	Store store(3, page * 4);
	std::vector<uint8_t> a(page * 2 + 7, 0x42);
	std::vector<uint8_t> b = a;
	std::vector<uint8_t> output{99};
	EXPECT_TRUE(store.Capture(100, {}) == Result::InvalidState);
	EXPECT_TRUE(store.Capture(100, a) == Result::Stored);
	EXPECT_TRUE(store.Capture(101, a) == Result::Stored);
	EXPECT_TRUE(store.PageBytes() == page * 3);
	EXPECT_TRUE(store.Capture(101, a) == Result::FrameOrder);
	b[page + 3] = 0x33;
	EXPECT_TRUE(store.Capture(102, b) == Result::Stored);
	EXPECT_TRUE(store.PageBytes() == page * 4);
	EXPECT_TRUE(store.Capture(103, b) == Result::Full);
	EXPECT_TRUE(store.UnsharedBytes() == a.size() * 3);
	EXPECT_TRUE(store.Restore(100, &output) && output == a);
	EXPECT_TRUE(store.Restore(102, &output) && output == b);
	EXPECT_FALSE(store.Restore(102, nullptr));
	EXPECT_FALSE(store.Restore(99, &output));
	EXPECT_TRUE(output == b);
	store.DiscardBefore(101);
	EXPECT_TRUE(store.PageBytes() == page * 4);
	EXPECT_FALSE(store.Restore(100, &output));
	std::vector<uint8_t> c = b;
	c[0] = 0x11;
	EXPECT_TRUE(store.Capture(103, c) == Result::BudgetExceeded);
	EXPECT_TRUE(store.Count() == 2 && store.LastFrame() == 102);
	EXPECT_TRUE(store.Restore(102, &output) && output == b);
	store.DiscardBefore(102);
	EXPECT_TRUE(store.PageBytes() == page * 3);
	EXPECT_TRUE(store.Capture(103, c) == Result::Stored);
	store.DiscardAfter(102);
	EXPECT_TRUE(store.PageBytes() == page * 3);
	EXPECT_FALSE(store.Restore(103, &output));
	EXPECT_TRUE(store.Capture(103, a) == Result::Stored);
	EXPECT_TRUE(store.Restore(103, &output) && output == a);
	store.DiscardBefore(104);
	EXPECT_TRUE(store.Count() == 0 && store.PageBytes() == 0);
	// Changes in serialized size must not share an incompatible partial last page.
	EXPECT_TRUE(store.Capture(0xFFFFFFFFULL, {1, 2, 3}) == Result::Stored);
	EXPECT_TRUE(store.Capture(0x100000000ULL, {1, 2}) == Result::Stored);
	EXPECT_TRUE(store.PageBytes() == page * 2);
	EXPECT_TRUE(store.Restore(0xFFFFFFFFULL, &output) && output == std::vector<uint8_t>({1, 2, 3}));
	EXPECT_TRUE(store.Restore(0x100000000ULL, &output) && output == std::vector<uint8_t>({1, 2}));
	store.Clear();
	EXPECT_TRUE(store.PageBytes() == 0 && store.Count() == 0);
	Store empty(0, page);
	EXPECT_TRUE(empty.Capture(0, {1}) == Result::Full);
	Store insufficient(1, page - 1);
	EXPECT_TRUE(insufficient.Capture(0, {1}) == Result::BudgetExceeded);

	// Compare repeated ring reclamation and correction branches with full buffers.
	Store rolling(9, page * 40);
	std::vector<std::pair<uint64_t, std::vector<uint8_t>>> reference;
	for (uint64_t frame = 0; frame < 250; ++frame) {
		if (reference.size() == 9) {
			rolling.DiscardBefore(reference[1].first);
			reference.erase(reference.begin());
		}
		std::vector<uint8_t> state = reference.empty() ? std::vector<uint8_t>(page * 3 + 1, 0) : reference.back().second;
		state[(frame * 631) % state.size()] = (uint8_t)frame;
		EXPECT_TRUE(rolling.Capture(frame, state) == Result::Stored);
		reference.emplace_back(frame, state);
		if (frame % 13 == 12) {
			const uint64_t branch = reference[reference.size() - 3].first;
			rolling.DiscardAfter(branch);
			reference.resize(reference.size() - 2);
		}
		for (const auto &expected : reference) {
			EXPECT_TRUE(rolling.Restore(expected.first, &output) && output == expected.second);
		}
		EXPECT_TRUE(rolling.Count() == reference.size());
		EXPECT_TRUE(rolling.PageBytes() <= rolling.PageBudgetBytes());
	}
	return true;
}

bool TestCoreCPUOwnerHandover() {
	Core_ProcessCPUQueue();
	const u64 initial = Core_SetExecutionBoundary(0x08801000, [] {});
	EXPECT_TRUE(initial && Core_ClearExecutionBoundary(initial));
	bool replacementAccepted = false;
	std::thread replacement([&] {
		Core_ProcessCPUQueue();
		const u64 token = Core_SetExecutionBoundary(0x08801000, [] {});
		replacementAccepted = token && Core_ClearExecutionBoundary(token);
	});
	replacement.join();
	// A retired owner must queue work until it explicitly becomes the CPU again.
	const u64 stale = Core_SetExecutionBoundary(0x08801000, [] {});
	if (stale) Core_ClearExecutionBoundary(stale);
	Core_ProcessCPUQueue();
	const u64 rebound = Core_SetExecutionBoundary(0x08801000, [] {});
	const bool restored = rebound && Core_ClearExecutionBoundary(rebound);
	EXPECT_TRUE(replacementAccepted && !stale && restored);
	return true;
}

bool TestRollbackClockReadIndependence() {
	const int savedDowncount = currentMIPS->downcount;
	const int savedHz = CPU_HZ;
	struct Cleanup {
		int downcount, hz;
		~Cleanup() { CoreTiming::Shutdown(); currentMIPS->downcount = downcount; CPU_HZ = hz; }
	} cleanup{savedDowncount, savedHz};
	CoreTiming::Init(currentMIPS);
	auto advanceTo = [](u64 target) {
		while (CoreTiming::GetTicks(currentMIPS) < target) {
			const u64 remaining = target - CoreTiming::GetTicks(currentMIPS);
			currentMIPS->downcount -= (int)std::min<u64>(remaining, 1000000000);
			CoreTiming::ForceCheck(currentMIPS);
		}
	};
	const u64 hz = CoreTiming::GetClockFrequencyHz();
	const u64 edge = (u64)UINT32_MAX + 1;
	advanceTo(edge);
	EXPECT_TRUE(CoreTiming::GetGlobalTimeUs() == edge * 1000000 / hz);
	// A read beyond the old rebase threshold must not discard fractional time.
	const u64 boundary = ((edge / (hz / 1000000)) + 1) * (hz / 1000000);
	advanceTo(boundary);
	EXPECT_TRUE(CoreTiming::GetGlobalTimeUs() == boundary * 1000000 / hz);
	EXPECT_TRUE(CoreTiming::PeekGlobalTimeUs() == boundary * 1000000 / hz);
	// Exercise conversion beyond the signed multiply's overflow threshold.
	const u64 distant = 10000000000000ULL;
	advanceTo(distant);
	const u64 expected = distant / hz * 1000000 + distant % hz * 1000000 / hz;
	EXPECT_TRUE(CoreTiming::GetGlobalTimeUs() == expected);
	EXPECT_TRUE(CoreTiming::PeekGlobalTimeUs() == expected);
	return true;
}

// v1.0.6.2: a tap pressed and released between two samples (a stalled frame)
// still reaches the next sample once, live and while rollback records input.
bool TestControllerTapLatch() {
	EXPECT_FALSE(Memory::IsActive());
	struct Environment {
		MIPSState *mips = currentMIPS;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		u32 memorySize = Memory::g_MemorySize;
		bool memory = false, timing = false, hle = false, controls = false;
		~Environment() {
			if (controls) __CtrlShutdown();
			if (hle) HLEShutdown();
			if (timing) CoreTiming::Shutdown();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips;
			PSP_CoreParameter().cpuCore = cpu;
			Memory::g_MemorySize = memorySize;
		}
	} environment;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	PSP_CoreParameter().cpuCore = CPUCore::INTERPRETER;
	mipsr4k.Reset();
	CoreTiming::Init(currentMIPS); environment.timing = true;
	HLEInit(); environment.hle = true;
	__CtrlInit(); environment.controls = true;
	const HLEFunction *peek = GetHLEFunc("sceCtrl", GetNibByName("sceCtrl", "sceCtrlPeekBufferPositive"));
	EXPECT_TRUE(peek && peek->func);
	const u32 addr = 0x08800000;
	const int initialDown = currentMIPS->downcount;
	int tick = 0;
	auto sample = [&]() {
		currentMIPS->downcount = initialDown - ++tick * 1000;
		__CtrlVblank();
		currentMIPS->r[MIPS_REG_A0] = addr;
		currentMIPS->r[MIPS_REG_A1] = 1;
		peek->func();
		return (int)(Memory::ReadUnchecked_U32(addr + 4) & CTRL_MASK_USER);
	};
	for (int recording = 0; recording < 2; ++recording) {
		std::string error;
		CtrlRollbackHistoryPtr history;
		if (recording) EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
		// Tap during a stall: pressed and released before the next sample.
		__CtrlUpdateButtons(CTRL_CROSS, 0);
		__CtrlUpdateButtons(0, CTRL_CROSS);
		EXPECT_EQ_INT(__CtrlPeekButtons(), 0);
		EXPECT_EQ_INT(sample(), CTRL_CROSS);
		EXPECT_EQ_INT(sample(), 0);  // Delivered once, then released.
		// A held button stays held; releasing it is seen at the next sample.
		__CtrlUpdateButtons(CTRL_SQUARE | CTRL_RIGHT, 0);
		EXPECT_EQ_INT(sample(), CTRL_SQUARE | CTRL_RIGHT);
		EXPECT_EQ_INT(sample(), CTRL_SQUARE | CTRL_RIGHT);
		__CtrlUpdateButtons(0, CTRL_MASK_USER);
		EXPECT_EQ_INT(sample(), 0);
		if (recording) {
			EXPECT_FALSE(__CtrlGetRollbackStats(history).failed);
			EXPECT_TRUE(__CtrlEndRollbackHistory(history, &error));
		}
	}
	return true;
}

bool TestRollbackControllerHistory() {
	EXPECT_FALSE(Memory::IsActive());
	struct Environment {
		MIPSState *mips = currentMIPS;
		CoreState state = coreState;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		u32 memorySize = Memory::g_MemorySize;
		bool memory = false, timing = false, hle = false, controls = false;
		~Environment() {
			ReplayAbort();
			if (controls) { __CtrlSetRapidFire(false, 5); __CtrlShutdown(); }
			if (hle) HLEShutdown();
			if (timing) CoreTiming::Shutdown();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips;
			coreState = state;
			PSP_CoreParameter().cpuCore = cpu;
			Memory::g_MemorySize = memorySize;
		}
	} environment;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	PSP_CoreParameter().cpuCore = CPUCore::INTERPRETER;
	mipsr4k.Reset();
	CoreTiming::Init(currentMIPS); environment.timing = true;
	HLEInit(); environment.hle = true;
	__CtrlInit(); environment.controls = true;
	const HLEFunction *setMode = GetHLEFunc("sceCtrl", GetNibByName("sceCtrl", "sceCtrlSetSamplingMode"));
	EXPECT_TRUE(setMode && setMode->func);
	currentMIPS->r[MIPS_REG_A0] = 1;
	setMode->func();
	const int initialDown = currentMIPS->downcount;
	auto time = [&](int i) { currentMIPS->downcount = initialDown - i * 1000; };
	// Full saves reset the timing event restore registry before visiting sceCtrl.
	// Measure timing separately so comparisons below contain only guest controls.
	auto serializeControls = [](PointerWrap &p) {
		u8 *ptr = nullptr;
		PointerWrap timing(&ptr, PointerWrap::MODE_MEASURE);
		CoreTiming::DoState(timing);
		__CtrlDoState(p);
	};
	auto state = [&](std::vector<u8> *out) { return SerializerWrite(out, serializeControls); };
	std::string error;
	CtrlRollbackHistoryPtr history, other;
	CtrlRollbackMarkPtr root, middle, end;
	EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
	EXPECT_FALSE(__CtrlStartRollbackHistory(&other, &error));
	EXPECT_TRUE(__CtrlMarkRollbackHistory(history, &root, &error));
	u64 position = 999;
	EXPECT_TRUE(__CtrlRollbackMarkPosition(history, root, &position) && position == 0);
	std::vector<u8> initial, expected[3], actual;
	Tekken6Rollback::AdmissionHistory<32> sampleBoundary;
	EXPECT_TRUE(state(&initial));
	__CtrlSetRapidFire(true, 2);
	for (int i = 0; i < 3; ++i) {
		time(i);
		__CtrlUpdateButtons(i & 1 ? CTRL_CROSS : CTRL_SQUARE | CTRL_LEFT, CTRL_MASK_USER);
		__CtrlSetAnalogXY(0, (i - 1) * .75f, .25f * i);
		__CtrlSetAnalogXY(1, .25f * i, (1 - i) * .5f);
		if (i == 1) {
			// Record the CPU cut immediately before this retained sample is due.
			++currentMIPS->downcount;
			sampleBoundary.Record(710, 832, __CtrlGetRollbackStats(history).position, CoreTiming::GetTicks(currentMIPS));
			--currentMIPS->downcount;
		}
		__CtrlVblank();
		EXPECT_FALSE(__CtrlGetRollbackStats(history).lastReplayedSampleValid);
		EXPECT_TRUE(state(&expected[i]));
		if (i == 0) EXPECT_TRUE(__CtrlMarkRollbackHistory(history, &middle, &error));
	}
	EXPECT_TRUE(__CtrlMarkRollbackHistory(history, &end, &error));
	bool foreign = true;
	CtrlRollbackMarkPtr foreignMark;
	std::thread wrongOwner([&] { foreign = __CtrlMarkRollbackHistory(history, &foreignMark, &error); });
	wrongOwner.join();
	EXPECT_FALSE(foreign);
	EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, false, &error));
	EXPECT_FALSE(__CtrlGetRollbackStats(history).lastReplayedSampleValid);
	EXPECT_FALSE(__CtrlCanFinishRollbackHistory(history, &error));
	EXPECT_FALSE(__CtrlEndRollbackHistory(history, &error));
	EXPECT_FALSE(__CtrlRetireRollbackHistory(history, middle, &error));
	EXPECT_FALSE(__CtrlReplayRollbackHistory(history, root, true, &error));
	EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
	__CtrlUpdateButtons(CTRL_TRIANGLE | CTRL_RIGHT, CTRL_MASK_USER);
	__CtrlSetAnalogXY(0, 1.0f, -1.0f);
	__CtrlSetAnalogXY(1, -1.0f, 1.0f);
	const int press = __CtrlPressFor(CTRL_CIRCLE, 4);
	const auto physical = __CtrlPeekButtons();
	const u16 vibration = sceCtrlGetLeftVibration();
	SceCtrl::SetLeftVibration(50000);  // Suppressed during resimulation.
	EXPECT_EQ_INT(sceCtrlGetLeftVibration(), vibration);
	for (int i = 0; i < 3; ++i) {
		time(i);
		// Different instruction overshoot at the same scheduled event still uses
		// the original sample timestamp; different scheduled ticks remain invalid.
		currentMIPS->downcount -= 7;
		__CtrlVblank(7);
		const auto sampled = __CtrlGetRollbackStats(history);
		EXPECT_TRUE(sampled.lastReplayedSampleValid && sampled.lastReplayedSamplePosition == sampled.position);
		EXPECT_TRUE(sampled.position == (u64)i + 1 && sampled.lastReplayedSampleTicks + 7 == CoreTiming::GetTicks(currentMIPS));
		if (i == 1) {
			using Result = Tekken6Rollback::AdmissionHistory<32>::Result;
			EXPECT_TRUE(sampleBoundary.Inspect(710, 832, sampled.position) == Result::Passed);
			EXPECT_TRUE(sampleBoundary.InspectTimed(710, 832, sampled.position, CoreTiming::GetTicks(currentMIPS),
				{sampled.lastReplayedSamplePosition, sampled.lastReplayedSampleTicks, sampled.lastReplayedSampleValid}) == Result::Ready);
		}
		EXPECT_TRUE(state(&actual) && actual == expected[i]);
		EXPECT_EQ_INT(__CtrlPeekButtons(), physical);
		EXPECT_TRUE(__CtrlPressActive(press));
		float x, y; __CtrlPeekAnalog(0, &x, &y);
		EXPECT_TRUE(x == 1.0f && y == -1.0f);
	}
	EXPECT_TRUE(__CtrlCanFinishRollbackHistory(history, &error));
	EXPECT_TRUE(__CtrlGetRollbackStats(history).replayed == 3);
	EXPECT_TRUE(__CtrlReplayRollbackHistory(history, middle, true, &error));
	EXPECT_FALSE(__CtrlGetRollbackStats(history).lastReplayedSampleValid);  // Earlier replay evidence cannot survive a restart.
	EXPECT_TRUE(SerializerRead(expected[0], serializeControls) == PointerWrap::ERROR_NONE);
	for (int i = 1; i < 3; ++i) {
		time(i); __CtrlVblank(); EXPECT_TRUE(state(&actual) && actual == expected[i]);
	}
	EXPECT_TRUE(__CtrlFinishRollbackHistory(history, &error));
	EXPECT_FALSE(__CtrlGetRollbackStats(history).lastReplayedSampleValid);
	EXPECT_TRUE(__CtrlRetireRollbackHistory(history, middle, &error));
	EXPECT_FALSE(__CtrlRollbackMarkPosition(history, root, &position));
	EXPECT_TRUE(__CtrlRollbackMarkPosition(history, middle, &position) && position == 1);
	EXPECT_TRUE(__CtrlGetRollbackStats(history).replayed == 5);
	__CtrlSetRapidFire(false, 5);
	for (int i = 3; i < 7; ++i) { time(i); __CtrlVblank(); }
	EXPECT_FALSE(__CtrlPressActive(press));
	EXPECT_EQ_INT(__CtrlPeekButtons(), CTRL_TRIANGLE | CTRL_RIGHT);
	EXPECT_TRUE(__CtrlEndRollbackHistory(history, &error));
	EXPECT_FALSE(__CtrlMarkRollbackHistory(history, &end, &error));
	// Rolling retention bounds memory while preserving valid marks across wrap.
	EXPECT_TRUE(__CtrlStartRollbackHistory(&other, &error));
	EXPECT_FALSE(__CtrlReplayRollbackHistory(other, middle, false, &error));
	for (int i = 0; i < 2200; ++i) {
		time(i); __CtrlVblank();
		if (i % 32 == 31) EXPECT_TRUE(__CtrlRetireRollbackHistory(other, nullptr, &error));
	}
	EXPECT_FALSE(__CtrlGetRollbackStats(other).failed);
	EXPECT_FALSE(__CtrlGetRollbackStats(other).lastReplayedSampleValid);
	EXPECT_TRUE(__CtrlMarkRollbackHistory(other, &root, &error));
	EXPECT_TRUE(state(&initial));
	time(2200); __CtrlVblank();
	EXPECT_TRUE(state(&expected[0]));
	EXPECT_TRUE(__CtrlReplayRollbackHistory(other, root, false, &error));
	EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
	// A clock mismatch cannot fall back to the current physical input.
	time(2201); __CtrlVblank();
	EXPECT_TRUE(__CtrlGetRollbackStats(other).failed && coreState == CORE_POWERDOWN);
	EXPECT_TRUE(state(&actual) && actual == initial);
	EXPECT_FALSE(__CtrlFinishRollbackHistory(other, &error));
	EXPECT_FALSE(__CtrlEndRollbackHistory(other, &error));
	EXPECT_TRUE(SerializerRead(expected[0], serializeControls) == PointerWrap::ERROR_NONE);
	EXPECT_TRUE(__CtrlRecoverRollbackHistory(other, &error));
	// Exhaustion is also a hard stop, even if the live controls would match.
	EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
	EXPECT_TRUE(__CtrlMarkRollbackHistory(history, &root, &error));
	EXPECT_TRUE(state(&initial));
	time(0); __CtrlVblank();
	EXPECT_TRUE(state(&expected[0]));
	EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, false, &error));
	EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
	time(0); __CtrlVblank();
	EXPECT_TRUE(__CtrlCanFinishRollbackHistory(history, &error));
	time(1); __CtrlVblank();
	EXPECT_TRUE(__CtrlGetRollbackStats(history).failed);
	EXPECT_TRUE(state(&actual) && actual == expected[0]);
	EXPECT_FALSE(__CtrlEndRollbackHistory(history, &error));
	EXPECT_TRUE(SerializerRead(expected[0], serializeControls) == PointerWrap::ERROR_NONE);
	EXPECT_TRUE(__CtrlRecoverRollbackHistory(history, &error));
	// A real event just beyond the captured head stays outside replay input.
	// Both independent passes must defer the same event before live observation.
	for (int beyondHead : {1000, (int)usToCycles(1000)}) {
		coreState = CORE_RUNNING_CPU;
		EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
		EXPECT_TRUE(__CtrlMarkRollbackHistory(history, &root, &error));
		EXPECT_TRUE(state(&initial));
		time(0); __CtrlVblank(); EXPECT_TRUE(state(&expected[0]));
		time(1); const u64 headTicks = CoreTiming::GetTicks(currentMIPS);
		EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, false, &error, headTicks, [] { return true; }));
		EXPECT_TRUE(__CtrlArmRollbackFutureSample(history, &error));
		EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
		time(0); __CtrlVblank();
		currentMIPS->downcount = initialDown - 1000 - beyondHead;
		__CtrlVblank();
		EXPECT_FALSE(__CtrlGetRollbackStats(history).failed);
		EXPECT_TRUE(__CtrlGetRollbackStats(history).position == 1 && __CtrlGetRollbackStats(history).end == 1);
		EXPECT_TRUE(state(&actual) && actual == expected[0]);
		EXPECT_FALSE(__CtrlFinishRollbackHistory(history, &error));
		EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, true, &error, headTicks));
		EXPECT_TRUE(__CtrlArmRollbackFutureSample(history, &error));
		EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
		time(0); __CtrlVblank();
		EXPECT_FALSE(__CtrlCanFinishRollbackHistory(history, &error));
		currentMIPS->downcount = initialDown - 1000 - beyondHead;
		__CtrlVblank();
		EXPECT_TRUE(__CtrlCanFinishRollbackHistory(history, &error));
		EXPECT_TRUE(__CtrlGetRollbackStats(history).replayed == 2);
		__CtrlUpdateButtons(CTRL_CIRCLE, CTRL_MASK_USER);
		const u64 handoffTicks = CoreTiming::GetTicks(currentMIPS);
		const u32 handoffPC = currentMIPS->pc;
		EXPECT_TRUE(__CtrlFinishRollbackHistory(history, &error));
		EXPECT_TRUE(CoreTiming::GetTicks(currentMIPS) == handoffTicks && currentMIPS->pc == handoffPC);
		EXPECT_TRUE(__CtrlGetRollbackStats(history).position == 2 && __CtrlGetRollbackStats(history).end == 2);
		EXPECT_EQ_INT(__CtrlPeekButtons(), CTRL_CIRCLE);
		EXPECT_TRUE(state(&actual) && actual != expected[0]);
		// GGPO checkpoints are captured at CommitFrame, before the future event
		// executes in the replay tail. Restoring that earlier controller state
		// must replay the now-recorded sample, without observing newer controls.
		const auto handedOff = actual;
		EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, false, &error));
		EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
		__CtrlUpdateButtons(CTRL_TRIANGLE, CTRL_MASK_USER);
		time(0); __CtrlVblank();
		currentMIPS->downcount = initialDown - 1000 - beyondHead;
		__CtrlVblank();
		EXPECT_TRUE(state(&actual) && actual == handedOff);
		EXPECT_EQ_INT(__CtrlPeekButtons(), CTRL_TRIANGLE);
		EXPECT_TRUE(__CtrlGetRollbackStats(history).position == 2);
		EXPECT_TRUE(__CtrlFinishRollbackHistory(history, &error));
		EXPECT_TRUE(__CtrlEndRollbackHistory(history, &error));
	}
	// Opting in never permits inside-window, far-future, duplicate or
	// independently mismatched events, or a tail without a completed head.
	for (int scenario = 0; scenario < 6; ++scenario) {
		coreState = CORE_RUNNING_CPU;
		EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
		EXPECT_TRUE(__CtrlMarkRollbackHistory(history, &root, &error));
		EXPECT_TRUE(state(&initial));
		time(0); __CtrlVblank(); EXPECT_TRUE(state(&expected[0]));
		time(1); const u64 headTicks = CoreTiming::GetTicks(currentMIPS);
		EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, false, &error, headTicks, [scenario] { return scenario != 2; }));
		if (scenario != 3) EXPECT_TRUE(__CtrlArmRollbackFutureSample(history, &error));
		EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
		time(0); __CtrlVblank();
		if (scenario >= 4) {
			time(2); __CtrlVblank(); EXPECT_FALSE(__CtrlGetRollbackStats(history).failed);
			if (scenario == 5) {
				EXPECT_TRUE(__CtrlReplayRollbackHistory(history, root, true, &error, headTicks));
				EXPECT_TRUE(__CtrlArmRollbackFutureSample(history, &error));
				EXPECT_TRUE(SerializerRead(initial, serializeControls) == PointerWrap::ERROR_NONE);
				time(0); __CtrlVblank();
			}
			time(3);
		} else if (scenario == 0) time(1);
		else if (scenario == 1) currentMIPS->downcount = initialDown - 1001 - usToCycles(1000);
		else time(2);
		__CtrlVblank();
		EXPECT_TRUE(__CtrlGetRollbackStats(history).failed && coreState == CORE_POWERDOWN);
		EXPECT_TRUE(state(&actual) && actual == expected[0]);
		EXPECT_FALSE(__CtrlFinishRollbackHistory(history, &error));
		EXPECT_TRUE(SerializerRead(expected[0], serializeControls) == PointerWrap::ERROR_NONE);
		EXPECT_TRUE(__CtrlRecoverRollbackHistory(history, &error));
	}
	EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
	// Network stalls can retain more than the former 1024-sample limit.
	for (int i = 0; i < 16384; ++i) {
		time(i); __CtrlVblank();
		if (i == 1024) EXPECT_FALSE(__CtrlGetRollbackStats(history).failed);
	}
	EXPECT_TRUE(state(&initial));
	time(16384); __CtrlVblank();
	EXPECT_TRUE(__CtrlGetRollbackStats(history).failed);
	EXPECT_TRUE(state(&actual) && actual == initial);
	EXPECT_TRUE(__CtrlEndRollbackHistory(history, &error));
	ReplayBeginSave();
	EXPECT_FALSE(__CtrlStartRollbackHistory(&history, &error));
	ReplayAbort();
	EXPECT_TRUE(__CtrlStartRollbackHistory(&history, &error));
	ReplayBeginSave();
	time(0); __CtrlVblank();
	EXPECT_TRUE(__CtrlGetRollbackStats(history).failed);
	ReplayAbort();
	EXPECT_TRUE(__CtrlEndRollbackHistory(history, &error));
	return true;
}

bool TestRollbackEffectJournal() {
	// A peer-list query retains ordered host output when corrected gameplay takes
	// a slightly different instruction path at the same call. It must not absorb
	// another thread/caller, a clock change, or a query beyond the replay budget.
	const AdhocGuestCallReplayPoint query{0x114, 0x089FDF18, 0x089FDF18, 222000000, 31196420611ULL};
	auto correctedQuery = query;
	correctedQuery.ticks += 2191;
	EXPECT_TRUE(query.Matches(correctedQuery) && correctedQuery.Matches(query));
	correctedQuery.ticks = query.ticks + 222000;
	EXPECT_TRUE(query.Matches(correctedQuery));
	++correctedQuery.ticks;
	EXPECT_FALSE(query.Matches(correctedQuery));
	for (int field = 0; field < 4; ++field) {
		correctedQuery = query;
		switch (field) {
		case 0: ++correctedQuery.thread; break;
		case 1: correctedQuery.pc += 4; break;
		case 2: correctedQuery.caller += 4; break;
		case 3: correctedQuery.clockHz = 333000000; break;
		}
		EXPECT_FALSE(query.Matches(correctedQuery));
	}
	correctedQuery = query;
	correctedQuery.ticks = UINT64_MAX;
	EXPECT_FALSE(query.Matches(correctedQuery));
	EXPECT_FALSE(AdhocGuestCallReplayPoint{}.Matches({}));

	using Journal = RollbackEffectJournal<int, int, 3>;
	using Status = Journal::Status;
	Journal journal;
	Journal other;
	int effects = 0;
	int result = -999;
	auto receive = [&]() noexcept { ++effects; return 77; };
	auto send = [&]() noexcept { ++effects; return 0; };
	auto wouldBlock = [&]() noexcept { ++effects; return -11; };
	const auto start = journal.Mark();
	EXPECT_TRUE(journal.IsRetained(start) && !journal.IsRetained(other.Mark()));
	EXPECT_TRUE(journal.Call(10, &result, receive) == Status::Live);
	EXPECT_EQ_INT(result, 77);
	const auto afterReceive = journal.Mark();
	EXPECT_TRUE(journal.Call(20, &result, send) == Status::Live);
	EXPECT_TRUE(journal.Call(11, &result, wouldBlock) == Status::Live);
	EXPECT_TRUE(journal.Call(30, &result, send) == Status::Full);
	EXPECT_EQ_INT(effects, 3);
	EXPECT_TRUE(journal.NextReplayRequest() == nullptr);
	EXPECT_FALSE(journal.BeginReplay(other.Mark()));
	EXPECT_TRUE(journal.BeginReplay(start));
	EXPECT_FALSE(journal.BeginReplay(start));
	EXPECT_TRUE(journal.NextReplayRequest() && *journal.NextReplayRequest() == 10);
	EXPECT_FALSE(journal.Reset());
	EXPECT_FALSE(journal.DiscardBefore(afterReceive));
	EXPECT_FALSE(journal.RestartReplay(start));
	EXPECT_TRUE(journal.Call(999, &result, receive) == Status::Diverged);
	EXPECT_EQ_INT(result, -11);
	EXPECT_TRUE(journal.HasDiverged());
	EXPECT_FALSE(journal.RestartReplay(start));
	EXPECT_TRUE(journal.Call(10, &result, receive) == Status::Diverged);
	EXPECT_FALSE(journal.FinishReplay());
	EXPECT_EQ_INT(effects, 3);
	journal.AbortReplay();
	EXPECT_FALSE(journal.HasDiverged());
	EXPECT_TRUE(journal.BeginReplay(start));
	EXPECT_TRUE(journal.Call(10, &result, receive) == Status::Replayed);
	EXPECT_EQ_INT(result, 77);
	EXPECT_TRUE(journal.NextReplayRequest() && *journal.NextReplayRequest() == 20);
	EXPECT_FALSE(journal.FinishReplay());
	EXPECT_TRUE(journal.Call(20, &result, send) == Status::Replayed);
	EXPECT_EQ_INT(result, 0);
	EXPECT_TRUE(journal.Call(11, &result, wouldBlock) == Status::Replayed);
	EXPECT_EQ_INT(result, -11);
	EXPECT_TRUE(journal.Call(30, &result, send) == Status::Exhausted);
	EXPECT_FALSE(journal.RestartReplay(other.Mark()));
	EXPECT_TRUE(journal.RestartReplay(start));
	for (int request : {10, 20, 11})
		EXPECT_TRUE(journal.Call(request, &result, receive) == Status::Replayed);
	EXPECT_EQ_INT(effects, 3);
	EXPECT_TRUE(journal.IsReplaying());
	EXPECT_TRUE(journal.FinishReplay());
	EXPECT_FALSE(journal.IsReplaying());
	EXPECT_FALSE(journal.FinishReplay());
	EXPECT_TRUE(journal.DiscardBefore(afterReceive));
	EXPECT_FALSE(journal.BeginReplay(start));
	EXPECT_FALSE(journal.IsRetained(start));
	EXPECT_TRUE(journal.IsRetained(afterReceive));
	EXPECT_TRUE(journal.Call(30, &result, send) == Status::Live);
	EXPECT_EQ_INT(effects, 4);
	EXPECT_TRUE(journal.BeginReplay(afterReceive));
	for (int request : {20, 11, 30}) {
		EXPECT_TRUE(journal.Call(request, &result, receive) == Status::Replayed);
	}
	EXPECT_EQ_INT(effects, 4);
	EXPECT_TRUE(journal.FinishReplay());
	EXPECT_TRUE(journal.Reset());
	EXPECT_FALSE(journal.BeginReplay(afterReceive));
	EXPECT_TRUE(journal.Call(10, nullptr, receive) == Status::InvalidOutput);
	EXPECT_EQ_INT(effects, 4);
	const auto empty = journal.Mark();
	EXPECT_TRUE(journal.BeginReplay(empty));
	EXPECT_TRUE(journal.Call(10, &result, receive) == Status::Exhausted);
	journal.AbortReplay();
	EXPECT_TRUE(journal.Call(10, &result, receive) == Status::Live);
	EXPECT_EQ_INT(effects, 5);
	// A long blocking PDP wait produces a distinct request for each poll because
	// its emulated tick changes. Keep a substantial wait stream replayable.
	using LongWaitJournal = RollbackEffectJournal<int, int, 4096>;
	LongWaitJournal longWait;
	int waitResult = 0;
	const auto waitStart = longWait.Mark();
	for (int poll = 0; poll < 1024; ++poll) {
		EXPECT_TRUE(longWait.Call(poll, &waitResult, []() noexcept { return -11; }) == LongWaitJournal::Status::Live);
		EXPECT_EQ_INT(waitResult, -11);
	}
	EXPECT_TRUE(longWait.BeginReplay(waitStart));
	for (int poll = 0; poll < 1024; ++poll)
		EXPECT_TRUE(longWait.Call(poll, &waitResult, []() noexcept { return 0; }) == LongWaitJournal::Status::Replayed);
	EXPECT_TRUE(longWait.FinishReplay());
	return true;
}

bool TestTekken6RollbackGame() {
	{
		// The performance log keeps the newest events in order and saturates durations.
		Tekken6Rollback::PerformanceEventLog log;
		EXPECT_EQ_INT((int)log.Size(), 0);
		const size_t total = Tekken6Rollback::PerformanceEventLog::Capacity + 5;
		for (size_t i = 0; i < total; ++i)
			log.Record(Tekken6Rollback::PerformanceEventLog::CAPTURE, 1000 + i, (u32)i, 0, 0, (double)i);
		EXPECT_EQ_INT((int)log.Size(), (int)Tekken6Rollback::PerformanceEventLog::Capacity);
		EXPECT_TRUE(log.Count() == total);
		EXPECT_EQ_INT((int)log.At(0).frame, 5);
		EXPECT_EQ_INT((int)log.At(log.Size() - 1).frame, (int)total - 1);
		log.Record(Tekken6Rollback::PerformanceEventLog::CORRECTION_END, 1, 0, 0, 0, 1e12);
		EXPECT_TRUE(log.At(log.Size() - 1).durationUs == 0xFFFFFFFFU);
		log.Record(Tekken6Rollback::PerformanceEventLog::CORRECTION_END, 1, 0, 0, 0, -5.0);
		EXPECT_TRUE(log.At(log.Size() - 1).durationUs == 0);

		// A wait episode ends on a sequence change or an explicit live cut.
		Tekken6Rollback::PredictionWaitEpisode wait;
		EXPECT_FALSE(wait.Finish(10, 10));
		EXPECT_FALSE(wait.Observe(7, 100, 1000));
		wait.AddSleep();
		EXPECT_FALSE(wait.Observe(7, 150, 1020));
		EXPECT_TRUE(wait.Observe(8, 400, 1075));
		EXPECT_TRUE(wait.Last().sequence == 7 && wait.Last().waits == 2 && wait.Last().sleeps == 1 && wait.Last().durationUs == 300 && wait.Last().guestUs == 75);
		EXPECT_TRUE(wait.Finish(450, 1080));
		EXPECT_TRUE(wait.Last().sequence == 8 && wait.Last().waits == 1 && wait.Last().sleeps == 0 && wait.Last().durationUs == 50 && wait.Last().guestUs == 5);
		EXPECT_FALSE(wait.Finish(500, 1090));
		wait.AddSleep();  // No open episode: ignored.
		EXPECT_FALSE(wait.Observe(9, 600, 2000));
		EXPECT_TRUE(wait.Finish(600, 1500) && wait.Last().sleeps == 0 && wait.Last().guestUs == 0);  // Restored backwards.
		log.Record(Tekken6Rollback::PerformanceEventLog::PREDICTION_WAIT, 1, 0, 0, 0, 0, 0x100000000ULL);
		EXPECT_TRUE(log.At(log.Size() - 1).guestUs == 0xFFFFFFFFU);
	}
	{
		// Normal completion validates the whole corrected trace and exact head,
		// but cannot be used as a fallback for failed diagnostic verification.
		using History = Tekken6Rollback::AdmissionHistory<32>;
		for (int fault = 0; fault < 10; ++fault) {
			const u32 first = UINT32_MAX - 2, head = first + 5;
			History history;
			for (u32 i = 0; i < 5; ++i) history.Record(first + i, 10 + i * 2, 20 + i * 3, 1000 + i * 100);
			Tekken6Rollback::AdmissionRebase<32> proof;
			EXPECT_TRUE(proof.Begin(first, head, 2, false));
			EXPECT_TRUE(proof.Captured(first + 2) && proof.Captured(first + 4));
			for (u32 i = 0; i < 5; ++i) {
				if ((fault == 1 && i == 3) || (fault == 7 && i == 0)) continue;
				auto mark = history.Recorded(first + i); ++mark.controls; mark.ticks += 10;
				if (i == 3 && fault == 2) ++mark.effects;
				if (i == 3 && fault == 3) ++mark.controls;
				if (i == 3 && fault == 4) mark.controls -= 3;  // Two samples short; one is allowed.
				EXPECT_TRUE(proof.Observe(false, mark));
				EXPECT_FALSE(proof.Observe(true, mark));  // Policy is fixed at Begin.
			}
			if (fault == 6) history.Record(first + 3 + 32, 16, 29, 1300);
			u32 changes = 99;
			const u32 completedHead = head + (fault == 5 ? 1 : 0);
			History *target = fault == 8 ? nullptr : &history;
			EXPECT_FALSE(proof.Commit(&history, true, &changes));
			EXPECT_TRUE(proof.CanCommitCorrected(target, completedHead) == (fault == 0 || fault == 9));
			EXPECT_TRUE(proof.CommitCorrected(target, completedHead, fault == 9 ? nullptr : &changes) == (fault == 0));
			EXPECT_TRUE(changes == (fault ? 99U : 3U));
			// The original root prefix is never rebased; all-or-nothing writes
			// include the odd frame owned by the sparse replacement at offset two.
			EXPECT_TRUE(history.Recorded(first).controls == 20);
			EXPECT_TRUE(history.Recorded(first + 2).controls == (fault ? 26U : 27U));
			EXPECT_TRUE(history.Recorded(first + 4).ticks == (fault ? 1400U : 1410U));
			if (!fault) EXPECT_FALSE(proof.CommitCorrected(&history, head, &changes));
		}
		History history;
		history.Record(10, 2, 3, 4);
		Tekken6Rollback::AdmissionRebase<32> diagnostic;
		EXPECT_TRUE(diagnostic.Begin(10, 11));
		EXPECT_TRUE(diagnostic.Captured(10));
		EXPECT_TRUE(diagnostic.Observe(false, history.Recorded(10)));
		u32 changes = 99;
		EXPECT_FALSE(diagnostic.CanCommitCorrected(&history, 11));
		EXPECT_FALSE(diagnostic.CommitCorrected(&history, 11, &changes));
		EXPECT_FALSE(diagnostic.Commit(&history, true, &changes));
		EXPECT_TRUE(diagnostic.Observe(true, history.Recorded(10)));
		EXPECT_TRUE(diagnostic.Commit(&history, true, &changes) && changes == 0);
	}
	{
		// Only an explicitly sparse checkpoint session can replay the extra
		// aligned-root prefix; the live native prediction limit stays eight.
		Tekken6Rollback::AdmissionRebase<32> bounds;
		EXPECT_FALSE(bounds.Begin(100, 109));
		EXPECT_TRUE(bounds.Begin(100, 109, 2));
		EXPECT_FALSE(bounds.Begin(100, 110, 2));
		EXPECT_FALSE(bounds.Begin(100, 108, 0));
		EXPECT_FALSE(bounds.Begin(100, 108, 3));
		EXPECT_TRUE(bounds.Begin(UINT32_MAX - 5, 5, 4));
		EXPECT_FALSE(bounds.Begin(100, 112, 4));
		EXPECT_FALSE(bounds.Begin(100, 108, 5));
		for (int fault = 0; fault < 3; ++fault) {
			// The longest four-update replay carries three confirmed prefix
			// frames. Rebase only after the independent trace agrees in full.
			using Marks = Tekken6Rollback::AdmissionHistory<32>;
			Marks history;
			Tekken6Rollback::AdmissionRebase<32> proof;
			const u32 first = UINT32_MAX - 5;
			EXPECT_TRUE(proof.Begin(first, first + 11, 4));
			for (u32 offset = 0; offset < 11; ++offset)
				history.Record(first + offset, offset * 2, offset * 3, offset * 1000);
			for (u32 offset = 0; offset < 11; ++offset) {
				if (offset % 4 == 0) EXPECT_TRUE(proof.Captured(first + offset));
				auto mark = history.Recorded(first + offset); ++mark.controls;
				EXPECT_TRUE(proof.Observe(false, mark));
				if (fault == 1 && offset == 3) continue;
				if (fault == 2 && offset == 3) ++mark.effects;
				EXPECT_TRUE(proof.Observe(true, mark));
			}
			u32 changes = 0;
			EXPECT_TRUE(proof.Commit(&history, true, &changes) == (fault == 0));
			EXPECT_TRUE(changes == (fault ? 0U : 11U));
			for (u32 offset = 0; offset < 11; ++offset)
				EXPECT_TRUE(history.Recorded(first + offset).controls == offset * 3 + (fault ? 0 : 1));
		}
		using History = Tekken6Rollback::AdmissionHistory<32>;
		for (int fault = 0; fault < 3; ++fault) {
			History history;
			for (u32 sequence = 100; sequence < 105; ++sequence)
				history.Record(sequence, sequence * 2, sequence * 3, sequence * 1000);
			Tekken6Rollback::AdmissionRebase<32> proof;
			EXPECT_TRUE(proof.Begin(100, 105, 2));
			EXPECT_TRUE(proof.Captured(102) && proof.Captured(104));
			for (u32 sequence = 102; sequence < 105; ++sequence) {
				auto replay = history.Recorded(sequence);
				++replay.controls; ++replay.ticks;
				EXPECT_TRUE(proof.Observe(false, replay));
				if (fault == 1 && sequence == 103) continue;
				auto reference = replay;
				if (fault == 2 && sequence == 103) ++reference.ticks;
				EXPECT_TRUE(proof.Observe(true, reference));
			}
			u32 changes = 99;
			EXPECT_FALSE(proof.Commit(&history, false, &changes));
			EXPECT_TRUE(changes == 99);
			if (fault) {
				EXPECT_FALSE(proof.Commit(&history, true, &changes));
				EXPECT_TRUE(changes == 99);
				for (u32 sequence = 100; sequence < 105; ++sequence) {
					const auto before = history.Recorded(sequence);
					EXPECT_TRUE(before.controls == sequence * 3 && before.ticks == sequence * 1000);
				}
			} else {
				EXPECT_TRUE(proof.Commit(&history, true, &changes) && changes == 3);
				for (u32 sequence = 100; sequence < 102; ++sequence) {
					const auto prefix = history.Recorded(sequence);
					EXPECT_TRUE(prefix.controls == sequence * 3 && prefix.ticks == sequence * 1000);
				}
				const auto odd = history.Recorded(103);
				EXPECT_TRUE(odd.controls == 310 && odd.ticks == 103001);
				EXPECT_TRUE(history.InspectTimed(103, odd.effects, odd.controls, odd.ticks, {}) == History::Result::Ready);
			}
		}
	}
	{
		// A validated due-sample crossing is already inside the replacement
		// checkpoint. A later restore cannot replay that sample a second time.
		using History = Tekken6Rollback::AdmissionHistory<32>;
		History history;
		history.Record(2828, 6340, 3508, 58924000000ULL);
		history.Record(2829, 6344, 3509, 58927632617ULL);
		history.Record(2830, 6348, 3511, 58931300000ULL);
		const History::Mark corrected{2829, 6344, 3510, true, 58927640590ULL};
		EXPECT_TRUE(history.InspectTimed(2829, 6344, 3510, corrected.ticks, {}) == History::Result::Passed);
		Tekken6Rollback::AdmissionRebase<32> proof;
		EXPECT_FALSE(proof.Begin(10, 19));
		EXPECT_TRUE(proof.Begin(2828, 2831));
		EXPECT_TRUE(proof.Captured(2829) && proof.Captured(2830) && proof.Captured(2831));
		EXPECT_FALSE(proof.Captured(2832));
		EXPECT_TRUE(proof.Observe(false, corrected));
		u32 changes = 99;
		EXPECT_FALSE(proof.Commit(&history, true, &changes));
		EXPECT_TRUE(history.Recorded(2829).controls == 3509);
		EXPECT_TRUE(proof.Observe(true, corrected));
		auto next = history.Recorded(2830);
		EXPECT_TRUE(proof.Observe(false, next));
		auto mismatch = next; ++mismatch.ticks;
		EXPECT_TRUE(proof.Observe(true, mismatch));
		EXPECT_FALSE(proof.Commit(&history, true, &changes));
		EXPECT_TRUE(history.Recorded(2829).controls == 3509);  // No partial update.
		EXPECT_TRUE(proof.Begin(2828, 2831));
		EXPECT_TRUE(proof.Captured(2829) && proof.Captured(2830));
		EXPECT_TRUE(proof.Observe(false, corrected) && proof.Observe(true, corrected));
		EXPECT_TRUE(proof.Observe(false, next) && proof.Observe(true, next));
		EXPECT_FALSE(proof.Commit(&history, false, &changes));
		EXPECT_TRUE(proof.Commit(&history, true, &changes) && changes == 1);
		EXPECT_TRUE(history.Recorded(2828).controls == 3508);  // Original root retained.
		EXPECT_TRUE(history.InspectTimed(2829, 6344, 3510, corrected.ticks, {}) == History::Result::Ready);
		EXPECT_FALSE(proof.Commit(&history, true, &changes));
	}
	{
		using Admission = Tekken6Rollback::AdmissionHistory<32>;
		Admission admissions;
		admissions.Record(710, 832, 421, 38464686190ULL);
		const Admission::TimedSample sample{422, 38464700000ULL, true};
		EXPECT_TRUE(admissions.Inspect(710, 832, 422) == Admission::Result::Passed);
		EXPECT_TRUE(admissions.InspectTimed(710, 832, 422, 38464703118ULL, sample) == Admission::Result::Ready);
		EXPECT_TRUE(admissions.InspectTimed(710, 831, 421, 38464686190ULL, {}) == Admission::Result::Wait);
		EXPECT_TRUE(admissions.InspectTimed(710, 832, 421, 38464686190ULL, {}) == Admission::Result::Ready);
		EXPECT_TRUE(admissions.InspectTimed(711, 832, 422, 38464703118ULL, sample) == Admission::Result::Missing);
		for (int field = 0; field < 8; ++field) {
			auto bad = sample;
			uint64_t effects = 832, controls = 422, ticks = 38464703118ULL;
			if (field == 0) bad.valid = false;
			if (field == 1) bad.position--;
			if (field == 2) bad.ticks = 38464686190ULL;  // Already due at the original cut.
			if (field == 3) bad.ticks = ticks + 1;  // Not yet due during replay.
			if (field == 4) effects++;
			if (field == 5) effects--;
			if (field == 6) controls++;
			if (field == 7) ticks = 38464686189ULL;
			EXPECT_TRUE(admissions.InspectTimed(710, effects, controls, ticks, bad) == Admission::Result::Passed);
		}
		admissions.Record(742, 832, 421, 38464686190ULL);  // Overwrite the same ring slot.
		EXPECT_TRUE(admissions.InspectTimed(710, 832, 422, 38464703118ULL, sample) == Admission::Result::Missing);
		admissions.Record(710, 832, UINT64_MAX, 1);
		EXPECT_TRUE(admissions.InspectTimed(710, 832, 0, 3, {0, 2, true}) == Admission::Result::Wait);
	}
	{
		// The mirror case ended two online matches (2026-12-23, Samsung). The replay
		// reached its cut 0.01-0.1 ms before a sample that the live game took just
		// before it. Values from reports 12438-31 and 4104-9 (their last poll).
		using Admission = Tekken6Rollback::AdmissionHistory<32>;
		struct Report { u32 sequence; u64 effects, controls, liveTicks, replayTicks, sampleTicks, nextTicks; };
		const Report reports[] = {
			{1596, 3186, 1586, 299840446511ULL, 299840438007ULL, 299836737200ULL, 299840440900ULL},
			{441, 873, 448, 128699921350ULL, 128699869426ULL, 128696167600ULL, 128699871300ULL},
		};
		for (const auto &r : reports) {
			Admission admissions;
			admissions.Record(r.sequence, r.effects, r.controls + 1, r.liveTicks);
			const Admission::TimedSample due{r.controls, r.sampleTicks, true, r.nextTicks, true};
			EXPECT_TRUE(admissions.Inspect(r.sequence, r.effects, r.controls) == Admission::Result::Wait);
			EXPECT_TRUE(admissions.InspectTimed(r.sequence, r.effects, r.controls, r.replayTicks, due) == Admission::Result::Ready);
			for (int field = 0; field < 7; ++field) {
				auto bad = due;
				u64 effects = r.effects, controls = r.controls, ticks = r.replayTicks;
				if (field == 0) bad.nextValid = false;
				if (field == 1) bad.nextTicks = r.liveTicks + 1;  // Live had not taken it yet.
				if (field == 2) ticks = r.nextTicks;               // Due now: it arrives first.
				if (field == 3) effects--;                         // A network effect is missing.
				if (field == 4) controls--;                        // Two samples short.
				if (field == 5) bad.nextTicks = ticks;
				if (field == 6) ticks = r.liveTicks;
				EXPECT_TRUE(admissions.InspectTimed(r.sequence, effects, controls, ticks, bad) == Admission::Result::Wait);
			}
			// A network effect too many still ends the replay.
			EXPECT_TRUE(admissions.InspectTimed(r.sequence, r.effects + 3, r.controls + 1, r.nextTicks, due) == Admission::Result::Passed);
		}
		// 2026-11-22, report 25044-1: this sample was already overdue at both cuts, so
		// it is lost, not late. Admitting that update would hide it.
		Admission lost;
		lost.Record(2710, 9538, 2692, 23685187023ULL);
		EXPECT_TRUE(lost.InspectTimed(2710, 9538, 2691, 23685204334ULL, {2691, 23681457800ULL, false, 23685161500ULL, true}) == Admission::Result::Wait);
		// The corrected update keeps the replay's own cut, one sample either side.
		for (int shift = -2; shift <= 2; ++shift) {
			Admission history;
			history.Record(50, 100, 60, 5000);
			Tekken6Rollback::AdmissionRebase<32> proof;
			EXPECT_TRUE(proof.Begin(50, 51, 1, false) && proof.Captured(50));
			EXPECT_TRUE(proof.Observe(false, {50, 100, (u64)(60 + shift), true, 4990}));
			u32 changes = 0;
			const bool allowed = shift >= -1 && shift <= 1;
			EXPECT_TRUE(proof.CommitCorrected(&history, 51, &changes) == allowed);
			EXPECT_TRUE(history.Recorded(50).controls == (allowed ? (u64)(60 + shift) : 60ULL));
		}
	}
	{
		Tekken6Rollback::ConsumedSceneTicket scene;
		EXPECT_FALSE(scene.Pending());
		EXPECT_FALSE(scene.Consumed(0, 1));
		EXPECT_FALSE(scene.Complete(0x09000000, 1));
		EXPECT_TRUE(scene.Consumed(0x09000000, 12));
		EXPECT_FALSE(scene.Consumed(0x09000000, 13));
		EXPECT_FALSE(scene.Complete(0x09000004, 12));
		EXPECT_FALSE(scene.Complete(0x09000000, 13));
		EXPECT_TRUE(scene.Matches(0x09000000, 12));
		EXPECT_TRUE(scene.Complete(0x09000000, 12));
		EXPECT_FALSE(scene.Complete(0x09000000, 12));
		EXPECT_FALSE(scene.Consumed(0x09000000, 12));
		EXPECT_FALSE(scene.Consumed(0x09000000, 14));
		EXPECT_FALSE(scene.Consumed(0x09000004, 13));
		EXPECT_TRUE(scene.Consumed(0x09000000, 13));
		EXPECT_TRUE(scene.Complete(0x09000000, 13));
	}
	using namespace Tekken6Rollback;
	{
		// A peer disappearing after startup held its first scene is recoverable
		// only before any delayed/predicted input or checkpoint was admitted.
		// Captured Test 40 continuation: the manager and local role stayed
		// unchanged, but the native mode became offline before a new 1F session.
		// This may exit natively without treating a present peer as retired.
		NativeStartupAbortState offline{true, true, true, false, false};
		offline.nativeOffline = true;
		EXPECT_TRUE(CanAbortNativeStartup(offline));
		for (bool NativeStartupAbortState::*unsafe : {&NativeStartupAbortState::timeline,
			&NativeStartupAbortState::ggpo, &NativeStartupAbortState::delayConfigured,
			&NativeStartupAbortState::framePending, &NativeStartupAbortState::sceneTicket,
			&NativeStartupAbortState::warmupScene, &NativeStartupAbortState::shadow,
			&NativeStartupAbortState::reference, &NativeStartupAbortState::replaying}) {
			auto blocked = offline; blocked.*unsafe = true;
			EXPECT_FALSE(CanAbortNativeStartup(blocked));
		}
		for (bool NativeStartupAbortState::*required : {&NativeStartupAbortState::automatic,
			&NativeStartupAbortState::continuous, &NativeStartupAbortState::routePhase,
			&NativeStartupAbortState::nativeOffline}) {
			auto blocked = offline; blocked.*required = false;
			EXPECT_FALSE(CanAbortNativeStartup(blocked));
		}
		NativeStartupAbortState startup{true, true, true, true, true};
		EXPECT_TRUE(CanAbortNativeStartup(startup));
		for (bool NativeStartupAbortState::*required : {&NativeStartupAbortState::automatic,
			&NativeStartupAbortState::continuous, &NativeStartupAbortState::routePhase,
			&NativeStartupAbortState::transportFailed, &NativeStartupAbortState::peerRetired}) {
			auto unsafe = startup; unsafe.*required = false;
			EXPECT_FALSE(CanAbortNativeStartup(unsafe));
		}
		for (bool NativeStartupAbortState::*unsafe : {&NativeStartupAbortState::timeline,
			&NativeStartupAbortState::ggpo, &NativeStartupAbortState::delayConfigured,
			&NativeStartupAbortState::framePending, &NativeStartupAbortState::sceneTicket,
			&NativeStartupAbortState::warmupScene, &NativeStartupAbortState::shadow,
			&NativeStartupAbortState::reference, &NativeStartupAbortState::replaying}) {
			auto blocked = startup; blocked.*unsafe = true;
			EXPECT_FALSE(CanAbortNativeStartup(blocked));
		}
		// The exact last failure had queued native records and held display
		// deferrals, but no delay configuration, scene ticket or restored state.
		// Those queue/wait counts alone must not imply an unsafe replay.
		startup.peerRetired = false;
		EXPECT_FALSE(CanAbortNativeStartup(startup));
		startup.peerRetired = true;
		EXPECT_TRUE(CanAbortNativeStartup(startup));
	}
	{
		CorrectionIngressBudget burst;
		EXPECT_FALSE(burst.Hold(100, 1000, false));
		EXPECT_TRUE(burst.Hold(100, 1000, true));
		EXPECT_TRUE(burst.Hold(100, 1100, true));
		EXPECT_FALSE(burst.Hold(100, 1200, false)); // No wait for future arrivals.
		for (int i = 0; i < 16; ++i) EXPECT_TRUE(burst.Hold(100, 1300, true));
		EXPECT_FALSE(burst.Hold(100, 1300, true)); // A persistent stream cannot starve correction.
		EXPECT_FALSE(burst.Hold(100, 1301, true));
		EXPECT_TRUE(burst.Hold(101, 2000, true));
		EXPECT_TRUE(burst.Hold(101, 3999, true));
		EXPECT_FALSE(burst.Hold(101, 4000, true));
		EXPECT_FALSE(burst.Hold(101, 1999, true)); // Clock reversal cannot extend a wait.
		burst.Reset();
		EXPECT_TRUE(burst.Hold(UINT32_MAX, UINT64_MAX - 1, true));
		EXPECT_TRUE(burst.Hold(UINT32_MAX, UINT64_MAX, true));
		EXPECT_FALSE(burst.Hold(UINT32_MAX, 0, true));
	}
	{
		PredictionIngressGrace grace;
		EXPECT_FALSE(grace.Hold(10, 100, 10, false));
		EXPECT_TRUE(grace.Hold(10, 100, 10, true));
		EXPECT_TRUE(grace.Hold(10, 1099, 100, true));
		EXPECT_FALSE(grace.Hold(10, 1100, 100, true));
		EXPECT_FALSE(grace.Hold(10, 2000, 100, true)); // Expiry cannot restart at the same cut.
		EXPECT_FALSE(grace.Hold(10, 2001, 100, false));
		EXPECT_TRUE(grace.Hold(11, 3000, 200, true));
		EXPECT_FALSE(grace.Hold(11, 3250, 450, false)); // Only real confirmations avoid capture.
		EXPECT_FALSE(grace.Hold(11, 3300, 500, true));
		EXPECT_TRUE((grace.Counts() == std::array<uint64_t, 6>({2, 3, 1, 1, 1250, 1000})));
		grace.Reset();
		for (int i = 0; i < 16; ++i) EXPECT_TRUE(grace.Hold(UINT32_MAX, UINT64_MAX - 1, UINT64_MAX - 1, true));
		EXPECT_FALSE(grace.Hold(UINT32_MAX, UINT64_MAX - 1, UINT64_MAX - 1, true)); // Static clocks cannot spin forever.
		EXPECT_FALSE(grace.Hold(UINT32_MAX, 0, 0, true));
		EXPECT_TRUE(grace.Hold(0, 10, 10, true)); // Sequence wrap starts a different cut.
		EXPECT_FALSE(grace.Hold(0, 9, 9, true)); // Backward clocks expire immediately.
		EXPECT_FALSE(grace.Hold(0, 100, 100, true));
		EXPECT_TRUE(grace.Hold(1, 200, 1000, true));
		EXPECT_TRUE(grace.Hold(1, 201, 1999, true));
		EXPECT_FALSE(grace.Hold(1, 202, 2000, true)); // Fast guest polls cannot create timer catch-up debt.
		EXPECT_TRUE(grace.Hold(2, 300, 3000, true));
		EXPECT_FALSE(grace.Hold(2, 301, 2999, true));

	}
	{
		// A correction can use seconds of host time without moving beyond the
		// retained native head. It must not become a fresh timer catch-up debt.
		NativePollPacer replayWait;
		EXPECT_FALSE(replayWait.Hold(2418, 1000, 1000, false));
		EXPECT_TRUE(replayWait.Hold(2418, 1500, 1500, false));
		replayWait.RebaseAfterReplay();
		EXPECT_FALSE(replayWait.Hold(2418, 2538500, 1500, false));
		EXPECT_TRUE(replayWait.Hold(2418, 2539000, 1500, false));
		EXPECT_TRUE(replayWait.GuestCatchups() == 0);
		// Real elapsed waiting after the new baseline still runs native timers.
		EXPECT_FALSE(replayWait.Hold(2418, 2541000, 1500, false));
		EXPECT_TRUE(replayWait.GuestCatchups() == 1);
		EXPECT_TRUE(replayWait.Hold(2418, 2541100, 4100, false));
		EXPECT_FALSE(replayWait.Hold(2418, 2541200, 4200, true));
		// Repeated same-sequence corrections and counter wrap remain bounded.
		replayWait.RebaseAfterReplay();
		EXPECT_FALSE(replayWait.Hold(2418, 5000000, 4200, false));
		EXPECT_TRUE(replayWait.Hold(2418, 5000500, 4200, false));
		EXPECT_TRUE(replayWait.GuestCatchups() == 1);
		replayWait.RebaseAfterReplay();
		EXPECT_FALSE(replayWait.Hold(UINT32_MAX, UINT64_MAX - 500, 4200, false));
		EXPECT_TRUE(replayWait.Hold(UINT32_MAX, UINT64_MAX - 1, 4200, false));
		EXPECT_FALSE(replayWait.Hold(0, 0, 4200, false));
	}
	{
		// Model a stalled relay input cut with real guest instructions advancing
		// 250us per released poll. Both policies must keep native timers moving;
		// the relay policy should retain about 400ms, not 1600ms, of idle work.
		for (bool relayWait : {false, true}) {
			NativePollPacer wait;
			uint64_t guest = 1000;
			for (uint64_t host = 1000; host <= 1601000; host += 250) {
				if (!wait.Hold(631, host, guest, false, relayWait)) guest += 250;
			}
			const uint64_t elapsed = guest - 1000;
			EXPECT_TRUE(relayWait ? elapsed >= 398000 && elapsed <= 402000 : elapsed >= 1598000 && elapsed <= 1602000);
			EXPECT_EQ_INT(wait.GuestClockDivisor(), relayWait ? 4 : 1);
			EXPECT_TRUE(wait.GuestCatchups() > 0);
			EXPECT_FALSE(wait.Hold(631, 1601250, guest, true, relayWait));
			// Switching back to ordinary timing rebases instead of charging the
			// slower relay interval as an immediate native timer catch-up debt.
			EXPECT_FALSE(wait.Hold(631, 1601500, guest, false, !relayWait));
			EXPECT_TRUE(wait.Hold(631, 1601750, guest, false, !relayWait));
		}
		// Test 65 Vivo: each host yield presented a frame (~16ms) and each
		// released poll ran a vblank (16.7ms) of guest time, so the 10ms periodic
		// poll fired after every yield. Relay waits must still hold 1/4 speed.
		for (bool relayWait : {false, true}) {
			NativePollPacer wait;
			uint64_t guest = 1000, released = 0;
			for (uint64_t host = 1000; host <= 1001000;) {
				if (wait.Hold(632, host, guest, false, relayWait)) {
					host += 16000;
				} else {
					guest += 16700; host += 1000; ++released;
				}
			}
			const uint64_t elapsed = guest - 1000;
			if (relayWait) {
				EXPECT_TRUE(elapsed >= 230000 && elapsed <= 270000);
			} else {
				EXPECT_TRUE(elapsed >= 900000);
			}
			EXPECT_TRUE(released > 10);  // Native timers keep running.
			// Readable data still wakes immediately while ahead of the target.
			EXPECT_FALSE(wait.Hold(632, 1001001, guest + 500000, true, relayWait));
		}
	}
	ReadinessCut recovering{};
	NativePollPacer pacer;
	unsigned polls = 0;
	for (uint64_t now = 1000; now < 1001000; now += 1000)
		if (!pacer.Hold(350, now, now, false)) ++polls;
	EXPECT_EQ_INT(polls, 100);
	EXPECT_FALSE(pacer.Hold(350, 1001500, 1001500, true));  // A real socket wakes immediately.
	EXPECT_TRUE(pacer.Hold(350, 1001501, 1001501, false));
	EXPECT_FALSE(pacer.Hold(351, 1001502, 1001502, false));
	EXPECT_FALSE(pacer.Hold(351, 1, 1, false));  // Clock reversal rebases the wait.
	EXPECT_FALSE(pacer.Hold(UINT32_MAX, UINT64_MAX - 1, UINT64_MAX - 1, false));
	EXPECT_FALSE(pacer.Hold(UINT32_MAX, UINT64_MAX, UINT64_MAX, false));
	EXPECT_FALSE(pacer.Hold(0, UINT64_MAX, UINT64_MAX, false));
	{
		NativePollPacer stalled;
		EXPECT_FALSE(stalled.Hold(574, 1000, 1000, false));
		EXPECT_TRUE(stalled.Hold(574, 2000, 1100, false));
		// Test 29 advanced guest time at about 0.1x host time while input was
		// missing. A periodic host poll alone must not starve native timers.
		EXPECT_FALSE(stalled.Hold(574, 6000, 1500, false));
		EXPECT_TRUE(stalled.GuestCatchups() == 1);
		EXPECT_TRUE(stalled.Hold(574, 6500, 6000, false));
		EXPECT_FALSE(stalled.Hold(574, 7000, 100, false));  // A restore rebases guest time.
		EXPECT_TRUE(stalled.Hold(574, 7100, 200, false));
		EXPECT_FALSE(stalled.Hold(574, 7200, 300, true));
		EXPECT_FALSE(stalled.Hold(575, 7300, 400, false));
		EXPECT_TRUE(stalled.Hold(575, 7400, 500, false));
	}
	recovering.localSlot = 1;
	recovering.slots[0] = {350, 356, 0, 1, true};
	recovering.slots[1] = {350, 342, 0, 0, false};
	NativeRecoverySendPlan resend{0x12345678, 0};
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 1, 356, 16, &resend));
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 355, 16, &resend));
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 356, 15, &resend));
	EXPECT_TRUE(resend.cursor == 0x12345678);
	EXPECT_TRUE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend));
	EXPECT_TRUE(resend.cursor == 324 && resend.pending == 8);
	// Sample lead 5: aimed recovery resend covers opponent gap, plus sweep/rotation.
	{
		ReadinessCut stuck = recovering;
		stuck.slots[0] = {1422, 1428, 0, 1, true};
		stuck.slots[1] = {1422, 1418, 0, 0, false};
		NativeRecoverySendPlan aimed{};
		EXPECT_TRUE(PlanNativeRecoverySend(stuck, 0, 1428, 16, &aimed, -4, 8, 5));
		EXPECT_TRUE(aimed.cursor == 1404 && aimed.pending == 8 && aimed.cursor <= 1409 && 1409 < aimed.cursor + 8);
		EXPECT_TRUE(PlanNativeRecoverySend(stuck, 0, 1428, 16, &aimed, -4, 8, 0));
		EXPECT_TRUE(aimed.cursor == 1396);
		// PC vs PC 2026-12-24: the peer stood at 3021 without record 3013 for 10.5 s,
		// while the retries started at 3015. One retry now brings 3013-3036.
		stuck.slots[0] = {3031, 3037, 0, 1, true};
		stuck.slots[1] = {3031, 3027, 0, 0, false};
		EXPECT_TRUE(PlanNativeRecoverySend(stuck, 0, 3037, 16, &aimed, -4, 8, 5));
		EXPECT_TRUE(aimed.cursor == 3013 && aimed.pending == 8);
		EXPECT_TRUE(PlanNativeRecoverySend(stuck, 16, 3021, 0, &aimed, -4, 8, 5));
		EXPECT_TRUE(aimed.cursor == 3021 && aimed.pending == 8);
		EXPECT_FALSE(PlanNativeRecoverySend(stuck, 8, 3029, 0, &aimed, -4, 8, 5));  // The game sends the last 8 itself.
		// Every delay, both barriers: the peer waits for the record its native queue
		// (remote lag) or its prediction (8 frames) needs, and its producer is lead or
		// lead + 1 past its update. We may know an older producer. The retry never starts
		// after that record, and no more than two batches before it when we are up to date.
		for (uint32_t delay = 1; delay <= 12; ++delay) for (uint32_t past : {5U, 6U}) for (uint32_t old : {0U, 1U, 4U, 9U}) {
			const uint32_t peer = 5000, limit = NativeRemoteLag(delay, 5), known = peer + past - old;
			// Our own queue trails too, by the least that allows a retry.
			const uint32_t lag = std::min<uint32_t>(limit, (uint32_t)std::max(1, 8 + (int)delay - 5)), sent = known + lag + 5;
			stuck.slots[0] = {known + lag, sent, 0, 1, true};
			stuck.slots[1] = {known + lag, known, 0, 0, false};
			EXPECT_TRUE(PlanNativeRecoverySend(stuck, 0, sent, 16, &aimed, (int)delay - 5, 8, 5));
			for (uint32_t missing : {peer - limit, peer + 5 - delay - 8}) {
				if (missing < sent - 32) { EXPECT_TRUE(aimed.cursor == sent - 32); continue; }  // Not retained: the oldest we have.
				EXPECT_TRUE(aimed.cursor <= missing);
				if (!old) { EXPECT_TRUE(missing < aimed.cursor + 8); }
			}
		}
	}
	for (uint32_t cursor : {332U, 340U}) {
		EXPECT_TRUE(PlanNativeRecoverySend(recovering, 356 - cursor, cursor, 0, &resend));
		EXPECT_TRUE(resend.cursor == cursor && resend.pending == 8);
	}
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 8, 348, 16, &resend));
	recovering.slots[1].producer = 343;
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend));
	EXPECT_TRUE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend, 1));
	EXPECT_TRUE(resend.cursor == 324 && resend.pending == 8);
	resend = {0x12345678, 0};
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 356, 15, &resend, 1));
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend, 5));  // Beyond the 4F maximum (v0.4).
	EXPECT_TRUE(resend.cursor == 0x12345678 && resend.pending == 0);
	recovering.slots[1].producer = 342;
	EXPECT_TRUE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend, 1));
	std::swap(recovering.slots[0], recovering.slots[1]); recovering.localSlot = 2;
	EXPECT_TRUE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend));
	recovering.slots[0].producer = 343;
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend));
	EXPECT_TRUE(PlanNativeRecoverySend(recovering, 0, 356, 16, &resend, 1));
	EXPECT_TRUE(resend.cursor == 324 && resend.pending == 8);
	EXPECT_TRUE(PlanNativeRecoverySend(recovering, 24, 332, 0, &resend, 1));
	EXPECT_TRUE(resend.cursor == 332 && resend.pending == 8);
	// Test 31 Android stall: read 1580, local producer 1586, remote producer
	// 1572. Negotiated 1F can reach both seven- and eight-update native gaps;
	// neither barrier may disable retransmission of the real local prefix.
	for (uint32_t slot : {1U, 2U}) {
		recovering.localSlot = slot;
		recovering.slots[slot - 1] = {1580, 1586, 0, 1, true};
		for (uint32_t lag : {7U, 8U}) {
			recovering.slots[2 - slot] = {1580, 1580 - lag, 0, 0, false};
			EXPECT_TRUE(PlanNativeRecoverySend(recovering, 0, 1586, 16, &resend, 1));
			EXPECT_TRUE(resend.cursor == 1554 && resend.pending == 8);
			for (uint32_t cursor : {1562U, 1570U, 1578U}) {
				const bool planned = PlanNativeRecoverySend(recovering, 1586 - cursor, cursor, 0, &resend, 1);
				EXPECT_TRUE(planned == (cursor != 1578));
				if (planned) EXPECT_TRUE(resend.cursor == cursor && resend.pending == 8);
			}
		}
		for (uint32_t lag : {0U, 6U, 9U, 300U}) {
			recovering.slots[2 - slot] = {1580, 1580 - lag, 0, 0, false};
			resend = {0x12345678, 0};
			EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 1586, 16, &resend, 1));
			EXPECT_TRUE(resend.cursor == 0x12345678 && resend.pending == 0);
		}
	}
	// Paired Test 57 wait: a four-frame window plus 1F delay stopped both
	// native consumers five records beyond the last contiguous arrival.
	// Exercise a dropped middle batch and replay the real retained prefix.
	for (uint32_t slot : {1U, 2U}) {
		ReadinessCut stalled{}; stalled.localSlot = slot;
		stalled.slots[slot - 1] = {3204, 3210, 0, 1, true};
		stalled.slots[2 - slot] = {3204, 3199, 0, 0, false};
		NativeRecoverySendPlan retry{0x12345678, 0};
		EXPECT_FALSE(PlanNativeRecoverySend(stalled, 0, 3210, 16, &retry, 1));
		EXPECT_FALSE(PlanNativeRecoverySend(stalled, 0, 3210, 15, &retry, 1, 4));
		EXPECT_TRUE(retry.cursor == 0x12345678 && retry.pending == 0);
		EXPECT_TRUE(PlanNativeRecoverySend(stalled, 0, 3210, 16, &retry, 1, 4));
		EXPECT_TRUE(retry.cursor == 3178 && retry.pending == 8);
		std::array<bool, 32> arrived{};
		for (uint32_t i = 0; i < arrived.size(); ++i) arrived[i] = i < 8 || i >= 16;
		uint32_t cursor = retry.cursor;
		for (int batch = 0; batch < 4; ++batch) {
			if (batch) {
				const bool selected = PlanNativeRecoverySend(stalled, 3210 - cursor, cursor, 0, &retry, 1, 4);
				// The final eight real inputs use the unchanged native small-queue path.
				EXPECT_TRUE(selected == (batch < 3));
				if (selected) EXPECT_TRUE(retry.cursor == cursor && retry.pending == 8);
			}
			for (uint32_t i = 0; i < 8; ++i) arrived[cursor + i - 3178] = true;
			cursor += 8;
		}
		EXPECT_TRUE(cursor == 3210 && std::all_of(arrived.begin(), arrived.end(), [](bool real) { return real; }));
		for (uint32_t prediction : {0U, 9U, UINT32_MAX})
			EXPECT_FALSE(PlanNativeRecoverySend(stalled, 0, 3210, 16, &retry, 1, prediction));
		for (uint32_t delay : {0U, 1U}) for (uint32_t prediction = 1; prediction <= 8; ++prediction) {
			const uint32_t barrier = std::min(8U - delay, prediction + delay);
			for (uint32_t lag : {0U, barrier - 1, barrier, 8U, 9U}) {
				stalled.slots[2 - slot].producer = 3204 - lag;
				const bool selected = PlanNativeRecoverySend(stalled, 0, 3210, 16, &retry, delay, prediction);
				EXPECT_TRUE(selected == (lag >= barrier && lag <= 8));
			}
		}
	}
	recovering.localSlot = 2;
	recovering.slots[1].producer = 31;
	EXPECT_FALSE(PlanNativeRecoverySend(recovering, 0, 31, 16, &resend));
	struct MemoryReader {
		std::vector<uint8_t> bytes = std::vector<uint8_t>(24 * 1024 * 1024);
		bool CanRead(uint32_t address, uint32_t size) const {
			return address >= 0x08800000 && address < 0x0A000000 && size <= 0x0A000000 - address;
		}
		uint32_t Word(uint32_t address) const { return ReadWord(bytes.data() + address - 0x08800000); }
		uint8_t Byte(uint32_t address) const { return bytes[address - 0x08800000]; }
		uint32_t Instruction(uint32_t address) const { return Word(address); }
		void Put(uint32_t address, uint32_t value) { WriteWord(bytes.data() + address - 0x08800000, value); }
	} memory;
	{
		// A native sender may have advanced its manager cursor while its actual
		// message is still queued. Such a queue must prevent host-only sleeping.
		constexpr uint32_t root = 0x09000000, client = 0x09000100, peers = 0x09000200;
		constexpr uint32_t peerBlock = 0x09001000, peerMap = 0x09002000, queue = 0x09003000;
		constexpr uint32_t sendBlock = 0x09004000, sendMap = 0x09005000;
		for (const auto &instruction : NATIVE_SEND_QUEUE_SIGNATURE) memory.Put(instruction.first, instruction.second);
		memory.Put(0x08C19D7C, root); memory.Put(root + 8, client); memory.Put(client + 8, peers);
		auto putIterator = [&](uint32_t address, uint32_t block, uint32_t cursor, uint32_t map) {
			memory.Put(address, cursor); memory.Put(address + 4, block);
			memory.Put(address + 8, block + 512); memory.Put(address + 12, map); memory.Put(map, block);
		};
		putIterator(peers + 0x14, peerBlock, peerBlock, peerMap);
		putIterator(peers + 0x24, peerBlock, peerBlock + 4, peerMap);
		memory.Put(peerBlock, queue);
		putIterator(queue + 0x28, sendBlock, sendBlock, sendMap);
		putIterator(queue + 0x38, sendBlock, sendBlock, sendMap);
		auto inspect = [&]() { return InspectNativeSendQueues("ULUS10466", 32 * 1024 * 1024, memory); };
		EXPECT_TRUE(inspect() == NativeSendQueueState::Empty);
		memory.Put(queue + 0x38, sendBlock + 4);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Pending);
		memory.Put(queue + 0x38, sendBlock);
		// Scan another peer after a deque block boundary, without reading past it.
		constexpr uint32_t nextBlock = 0x09006000, nextQueue = 0x09007000;
		putIterator(peers + 0x14, peerBlock, peerBlock + 508, peerMap);
		putIterator(peers + 0x24, nextBlock, nextBlock + 4, peerMap + 4);
		memory.Put(peerBlock + 508, queue); memory.Put(nextBlock, nextQueue);
		putIterator(nextQueue + 0x28, sendBlock, sendBlock, sendMap);
		putIterator(nextQueue + 0x38, sendBlock, sendBlock, sendMap);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Empty);
		memory.Put(nextQueue + 0x38, sendBlock + 4);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Pending);
		memory.Put(nextQueue + 0x38, sendBlock);
		memory.Put(peerMap + 4, 0xFFFFFFFC);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Unknown);
		memory.Put(peerMap + 4, nextBlock);
		memory.Put(nextQueue + 0x38, sendBlock + 1);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Unknown);
		memory.Put(nextQueue + 0x38, sendBlock);
		memory.Put(root + 8, 0x09FFFFFC);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Unknown);
		memory.Put(root + 8, client);
		const auto signature = NATIVE_SEND_QUEUE_SIGNATURE.front();
		memory.Put(signature.first, 0);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Unknown);
		memory.Put(signature.first, signature.second);
		EXPECT_TRUE(InspectNativeSendQueues("UCES00356", 32 * 1024 * 1024, memory) == NativeSendQueueState::Unknown);
		EXPECT_TRUE(InspectNativeSendQueues("ULUS10466", 64 * 1024 * 1024, memory) == NativeSendQueueState::Unknown);
		// Unsupported/cyclic lists cannot make the bounded scan hang.
		putIterator(peers + 0x14, peerBlock, peerBlock, peerMap);
		putIterator(peers + 0x24, peerBlock, peerBlock + 260, peerMap);
		for (unsigned i = 0; i < 65; ++i) memory.Put(peerBlock + i * 4, queue);
		EXPECT_TRUE(inspect() == NativeSendQueueState::Unknown);
	}
	constexpr uint32_t manager = 0x09F00000, first = 0x09F04000, flags = 0x09F18000;
	memory.Put(INPUT_MANAGER_POINTER, manager);
	memory.Put(manager + 8, 1);
	for (size_t i = 0; i < CONSUMER_SIGNATURE.size(); ++i) {
		memory.Put(CONSUMER_PC - 8 + (uint32_t)i * 4, CONSUMER_SIGNATURE[i]);
	}
	ConsumerCut cut;
	ConsumerRegisters regs;
	for (const auto mode : {Tekken6Rollback::InputMode::Offline, Tekken6Rollback::InputMode::Online}) {
		const uint32_t capacity = mode == Tekken6Rollback::InputMode::Online ? 300 : 60;
		memory.Put(manager + 16, (uint32_t)mode);
		for (uint32_t local = 1; local <= 2; ++local) {
			memory.Put(manager + 20, local);
			for (uint32_t slot = 1; slot <= 2; ++slot) {
				const uint32_t index = slot - 1;
				memory.Put(manager + 28 + 16 * index, first);
				memory.Put(manager + 32 + 16 * index, first + capacity * 76);
				memory.Put(manager + 60 + 16 * index, flags);
				for (uint32_t sequence : {0U, 59U, 60U, 299U, 300U, 601U, 0xFFFFFFFEU, 0xFFFFFFFFU}) {
					memory.Put(manager + 96 + 4 * index, sequence);
					memory.Put(manager + 88 + 4 * index, sequence + 1);
					memory.bytes[flags + sequence % capacity - 0x08800000] = 3;
					regs = {CONSUMER_PC, manager, slot, first + sequence % capacity * 76};
					EXPECT_TRUE(InspectConsumer("ULUS10466", 32 * 1024 * 1024, mode, slot, regs, memory, &cut));
					EXPECT_TRUE(cut.sequence == sequence && cut.producer == sequence + 1 && cut.ringCapacity == capacity);
					EXPECT_TRUE(cut.slot == slot && cut.record == regs.record);
					EXPECT_TRUE(cut.localSlot == (mode == Tekken6Rollback::InputMode::Online ? local : 0));
					EXPECT_TRUE(cut.remote == (mode == Tekken6Rollback::InputMode::Online && slot != local));
				}
			}
		}
	}
	const auto accepted = cut;
	auto reject = [&](auto context, const char *discID = "ULUS10466", uint32_t ram = 32 * 1024 * 1024) {
		return !InspectConsumer(discID, ram, Tekken6Rollback::InputMode::Online, 2, context, memory, &cut) &&
			cut.sequence == accepted.sequence && cut.record == accepted.record;
	};
	EXPECT_TRUE(reject(regs, "UCES00356") && reject(regs, "ULUS104660") && reject(regs, "ULUS10466", 64 * 1024 * 1024));
	auto invalid = regs; invalid.pc += 4; EXPECT_TRUE(reject(invalid));
	invalid = regs; invalid.slot = 1; EXPECT_TRUE(reject(invalid));
	invalid = regs; invalid.manager = 0x087FFFFC; EXPECT_TRUE(reject(invalid));
	invalid = regs; invalid.record += 76; EXPECT_TRUE(reject(invalid));
	memory.Put(manager + 20, 0); EXPECT_TRUE(reject(regs)); memory.Put(manager + 20, 2);
	memory.Put(manager + 8, 0); EXPECT_TRUE(reject(regs)); memory.Put(manager + 8, 1);
	memory.Put(manager + 16, 0); EXPECT_TRUE(reject(regs)); memory.Put(manager + 16, 1);
	memory.Put(manager + 92, 0xFFFFFFFFU); EXPECT_TRUE(reject(regs));
	memory.Put(manager + 92, 301); EXPECT_TRUE(reject(regs)); memory.Put(manager + 92, 0);
	memory.Put(manager + 48, first + 60 * 76); EXPECT_TRUE(reject(regs)); memory.Put(manager + 48, first + 300 * 76);
	memory.Put(manager + 44, 0xFFFFFFFC); EXPECT_TRUE(reject(regs)); memory.Put(manager + 44, first);
	memory.Put(manager + 76, 0x09FFFFFF); EXPECT_TRUE(reject(regs)); memory.Put(manager + 76, flags);
	for (uint8_t invalidFlags : {0, 1, 2, 7}) {
		memory.bytes[flags + 0xFFFFFFFFU % 300 - 0x08800000] = invalidFlags; EXPECT_TRUE(reject(regs));
	}
	memory.bytes[flags + 0xFFFFFFFFU % 300 - 0x08800000] = 3;
	memory.Put(CONSUMER_PC - 8, 0); EXPECT_TRUE(reject(regs)); memory.Put(CONSUMER_PC - 8, CONSUMER_SIGNATURE[0]);
	EXPECT_TRUE(!InspectConsumer("ULUS10466", 32 * 1024 * 1024, Tekken6Rollback::InputMode::Online, 2, regs, memory, nullptr));
	EXPECT_TRUE(!InspectConsumer("ULUS10466", 32 * 1024 * 1024, (Tekken6Rollback::InputMode)2, 2, regs, memory, &cut));
	return true;
}

bool TestTekken6TerminalPollTrace() {
	using Trace = Tekken6Rollback::TerminalPollTrace<4>;
	Trace trace;
	EXPECT_TRUE(trace.ExpectedEffects() == UINT64_MAX && trace.ExpectedControls() == UINT64_MAX);
	EXPECT_FALSE(trace.BeginReplay(1, 20));
	trace.Reset(1, 20);
	EXPECT_FALSE(trace.Complete());
	EXPECT_FALSE(trace.BeginReplay(1, 20));  // Empty traces do not authorize a replay.
	EXPECT_TRUE(trace.Record(20, 100, 200));
	EXPECT_TRUE(trace.Record(20, 100, 200));  // Repeated polls at one mark are distinct decisions.
	EXPECT_TRUE(trace.Record(20, 101, 201));
	EXPECT_FALSE(trace.BeginReplay(2, 20));
	EXPECT_FALSE(trace.BeginReplay(1, 21));
	EXPECT_TRUE(trace.BeginReplay(1, 20));
	EXPECT_TRUE(trace.ExpectedEffects() == 100 && trace.ExpectedControls() == 200);
	EXPECT_FALSE(trace.BeginReplay(1, 20));
	EXPECT_TRUE(trace.ReplayPoll(20, 100, 200));
	EXPECT_EQ_INT(trace.Cursor(), 1);
	EXPECT_FALSE(trace.Complete());
	EXPECT_TRUE(trace.ReplayPoll(20, 100, 200));
	EXPECT_TRUE(trace.ReplayPoll(20, 101, 201));
	EXPECT_TRUE(trace.Complete());
	EXPECT_TRUE(trace.ExpectedEffects() == UINT64_MAX && trace.ExpectedControls() == UINT64_MAX);
	EXPECT_FALSE(trace.ReplayPoll(20, 101, 201));  // Extra polls invalidate an otherwise complete tail.
	EXPECT_FALSE(trace.Complete());
	for (int mismatch = 0; mismatch < 3; ++mismatch) {
		trace.Reset(7, UINT32_MAX);
		EXPECT_TRUE(trace.Record(UINT32_MAX, 10, 20));
		EXPECT_TRUE(trace.BeginReplay(7, UINT32_MAX));
		EXPECT_FALSE(trace.ReplayPoll(mismatch == 0 ? 0 : UINT32_MAX, mismatch == 1 ? 11 : 10, mismatch == 2 ? 21 : 20));
		EXPECT_FALSE(trace.ReplayPoll(UINT32_MAX, 10, 20));  // A later matching poll cannot hide a failure.
		EXPECT_FALSE(trace.Complete());
	}
	for (int invalid = 0; invalid < 3; ++invalid) {
		trace.Reset(10, 30);
		EXPECT_TRUE(trace.Record(30, 10, 20));
		EXPECT_FALSE(trace.Record(invalid == 0 ? 31 : 30, invalid == 1 ? 9 : 10, invalid == 2 ? 19 : 20));
		EXPECT_FALSE(trace.BeginReplay(10, 30));
	}
	trace.Reset(0, 0); EXPECT_FALSE(trace.Record(0, 0, 0));
	trace.Reset(11, 0);
	for (int i = 0; i < 4; ++i) EXPECT_TRUE(trace.Record(0, i, i));
	EXPECT_FALSE(trace.Record(0, 4, 4));
	EXPECT_FALSE(trace.BeginReplay(11, 0));
	trace.Reset(12, 0);
	EXPECT_TRUE(trace.Record(0, 0, 0));
	EXPECT_TRUE(trace.BeginReplay(12, 0));
	EXPECT_FALSE(trace.Record(0, 1, 1));  // Replay never extends the recording.
	EXPECT_TRUE(trace.ReplayPoll(0, 0, 0) && trace.Complete());
	return true;
}

bool TestTekken6RollbackInputReset() {
	using namespace Tekken6Rollback;
	struct Reader {
		std::vector<uint8_t> bytes = std::vector<uint8_t>(24 * 1024 * 1024);
		bool CanRead(uint32_t a, uint32_t n) const { return a >= 0x08800000 && a < 0x0A000000 && n <= 0x0A000000 - a; }
		uint32_t Word(uint32_t a) const { return ReadWord(bytes.data() + a - 0x08800000); }
		uint32_t Instruction(uint32_t a) const { return Word(a); }
		void Put(uint32_t a, uint32_t v) { WriteWord(bytes.data() + a - 0x08800000, v); }
	} memory;
	constexpr uint32_t manager = 0x09F00000;
	for (size_t i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i) memory.Put(INPUT_RESET_PC + (uint32_t)i * 4, INPUT_RESET_SIGNATURE[i]);
	for (uint32_t caller : {ONLINE_RESET_CALLER, OFFLINE_RESET_CALLER}) {
		memory.Put(caller - 8, 0x0E26E0EC); memory.Put(caller - 4, 0x02002021);
	}
	memory.Put(INPUT_MANAGER_POINTER, manager); memory.Put(manager + 8, 1);
	InputResetCut cut;
	for (uint32_t local : {1U, 2U}) { for (bool online : {false, true}) { for (uint32_t sequence : {0U, 1943U, UINT32_MAX}) {
		memory.Put(manager + 16, online ? 1 : 0); memory.Put(manager + 20, local);
		for (uint32_t i = 0; i < 2; ++i) { memory.Put(manager + 96 + 4 * i, sequence); memory.Put(manager + 88 + 4 * i, sequence + 3 + i); }
		const auto before = memory.bytes;
		EXPECT_TRUE(InspectInputReset("ULUS10466", 32 * 1024 * 1024,
			{INPUT_RESET_PC, manager, online ? ONLINE_RESET_CALLER : OFFLINE_RESET_CALLER}, memory, &cut));
		EXPECT_TRUE(cut.kind == (online ? InputResetKind::OnlineSetup : InputResetKind::OfflineCleanup));
		EXPECT_TRUE(cut.manager == manager && cut.localSlot == local && cut.sequence[0] == sequence && cut.sequence[1] == sequence);
		EXPECT_TRUE(cut.producer[0] == sequence + 3 && cut.producer[1] == sequence + 4 && before == memory.bytes);
	} } }
	const InputResetRegisters regs{INPUT_RESET_PC, manager, ONLINE_RESET_CALLER};
	auto rejected = [&](InputResetRegisters r, const char *disc = "ULUS10466", uint32_t ram = 32 * 1024 * 1024) {
		cut.manager = 123;
		return !InspectInputReset(disc, ram, r, memory, &cut) && cut.manager == 123;
	};
	EXPECT_TRUE(rejected(regs, "UCES00356") && rejected(regs, "ULUS104660") && rejected(regs, "ULUS10466", 64 * 1024 * 1024));
	auto bad = regs; bad.pc += 4; EXPECT_TRUE(rejected(bad));
	bad = regs; bad.caller += 4; EXPECT_TRUE(rejected(bad));
	bad = regs; bad.manager = 0x09FFFFFC; EXPECT_TRUE(rejected(bad));
	bad.manager = manager + 1; EXPECT_TRUE(rejected(bad));
	memory.Put(INPUT_MANAGER_POINTER, manager + 4); EXPECT_TRUE(rejected(regs)); memory.Put(INPUT_MANAGER_POINTER, manager);
	memory.Put(manager + 8, 0); EXPECT_TRUE(rejected(regs)); memory.Put(manager + 8, 1);
	memory.Put(manager + 16, 0); EXPECT_TRUE(rejected(regs)); memory.Put(manager + 16, 1);
	for (uint32_t local : {0U, 3U}) { memory.Put(manager + 20, local); EXPECT_TRUE(rejected(regs)); }
	memory.Put(manager + 20, 2);
	for (size_t i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i) {
		const uint32_t a = INPUT_RESET_PC + (uint32_t)i * 4;
		memory.Put(a, INPUT_RESET_SIGNATURE[i] ^ 1); EXPECT_TRUE(rejected(regs)); memory.Put(a, INPUT_RESET_SIGNATURE[i]);
	}
	for (uint32_t a : {ONLINE_RESET_CALLER - 8, ONLINE_RESET_CALLER - 4}) {
		const auto word = memory.Word(a); memory.Put(a, word ^ 1); EXPECT_TRUE(rejected(regs)); memory.Put(a, word);
	}
	EXPECT_FALSE(InspectInputReset("ULUS10466", 32 * 1024 * 1024, regs, memory, nullptr));
	return true;
}

bool TestTekken6RollbackModeReset() {
	using namespace Tekken6Rollback;
	InputResetCut retired;
	for (uint32_t delta = 0; delta <= 8; ++delta) {
		retired.sequence = {4069 + delta, 4069 + delta};
		EXPECT_TRUE(RetiredResetCursor(4069, retired));
	}
	for (const auto &sequence : {std::array<uint32_t, 2>{4068, 4068}, {4078, 4078}, {4069, 4070}, {0, 0}}) {
		retired.sequence = sequence; EXPECT_FALSE(RetiredResetCursor(4069, retired));
	}
	retired.sequence = {0, 0}; EXPECT_FALSE(RetiredResetCursor(UINT32_MAX, retired));
	retired.sequence = {UINT32_MAX, UINT32_MAX}; EXPECT_TRUE(RetiredResetCursor(UINT32_MAX - 1, retired));
	struct Reader {
		std::vector<uint8_t> bytes = std::vector<uint8_t>(24 * 1024 * 1024);
		bool CanRead(uint32_t a, uint32_t n) const { return a >= 0x08800000 && a < 0x0A000000 && n <= 0x0A000000 - a; }
		uint32_t Word(uint32_t a) const { return ReadWord(bytes.data() + a - 0x08800000); }
		uint32_t Instruction(uint32_t a) const { return Word(a); }
		void Put(uint32_t a, uint32_t v) { WriteWord(bytes.data() + a - 0x08800000, v); }
	} memory;
	constexpr uint32_t manager = 0x09F00000;
	for (size_t i = 0; i < INPUT_MODE_RESET_SIGNATURE.size(); ++i) memory.Put(INPUT_MODE_RESET_PC + (uint32_t)i * 4, INPUT_MODE_RESET_SIGNATURE[i]);
	for (size_t i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i) memory.Put(INPUT_RESET_PC + (uint32_t)i * 4, INPUT_RESET_SIGNATURE[i]);
	for (uint32_t caller : {ONLINE_MODE_RESET_CALLER, OFFLINE_MODE_RESET_CALLER}) {
		memory.Put(caller - 8, 0x0E26E30B); memory.Put(caller - 4, caller == ONLINE_MODE_RESET_CALLER ? 0 : 0x00002821);
		memory.Put(caller, 0x0E26E0EC); memory.Put(caller + 4, 0x02002021);
	}
	memory.Put(INPUT_MANAGER_POINTER, manager); memory.Put(manager + 8, 1);
	InputResetCut cut;
	for (uint32_t local : {1U, 2U}) { for (uint32_t before : {0U, 1U}) { for (uint32_t after : {0U, 1U}) {
		for (uint32_t sequence : {0U, 1705U, UINT32_MAX}) {
			memory.Put(manager + 16, before); memory.Put(manager + 20, local);
			for (uint32_t i = 0; i < 2; ++i) { memory.Put(manager + 96 + 4 * i, sequence); memory.Put(manager + 88 + 4 * i, sequence + 5 + i); }
			const auto original = memory.bytes;
			EXPECT_TRUE(InspectInputModeReset("ULUS10466", 32 * 1024 * 1024,
				{INPUT_MODE_RESET_PC, manager, after ? ONLINE_MODE_RESET_CALLER : OFFLINE_MODE_RESET_CALLER, after}, memory, &cut));
			EXPECT_TRUE(cut.manager == manager && cut.localSlot == local && cut.modeBefore == before && cut.modeAfter == after);
			EXPECT_TRUE(cut.kind == (after ? InputResetKind::OnlineSetup : InputResetKind::OfflineCleanup));
			EXPECT_TRUE(cut.sequence[0] == sequence && cut.sequence[1] == sequence && cut.producer[0] == sequence + 5 && cut.producer[1] == sequence + 6);
			EXPECT_TRUE(original == memory.bytes);
		}
	} } }
	memory.Put(manager + 16, 1); memory.Put(manager + 20, 1);
	const InputModeResetRegisters regs{INPUT_MODE_RESET_PC, manager, ONLINE_MODE_RESET_CALLER, 1};
	auto rejected = [&](InputModeResetRegisters r, const char *disc = "ULUS10466", uint32_t ram = 32 * 1024 * 1024) {
		cut.manager = 123;
		return !InspectInputModeReset(disc, ram, r, memory, &cut) && cut.manager == 123;
	};
	EXPECT_TRUE(rejected(regs, "UCES00356") && rejected(regs, "ULUS104660") && rejected(regs, "ULUS10466", 64 * 1024 * 1024));
	auto bad = regs; bad.pc += 4; EXPECT_TRUE(rejected(bad));
	bad = regs; bad.caller += 4; EXPECT_TRUE(rejected(bad));
	bad = regs; bad.targetMode = 0; EXPECT_TRUE(rejected(bad));
	bad.targetMode = 2; EXPECT_TRUE(rejected(bad));
	bad = regs; bad.manager = manager + 1; EXPECT_TRUE(rejected(bad));
	bad.manager = 0x09FFFFFC; EXPECT_TRUE(rejected(bad));
	for (auto change : {std::pair<uint32_t, uint32_t>{INPUT_MANAGER_POINTER, manager + 4}, {manager + 8, 0}, {manager + 16, 2}, {manager + 20, 0}, {manager + 20, 3}}) {
		const auto word = memory.Word(change.first); memory.Put(change.first, change.second); EXPECT_TRUE(rejected(regs)); memory.Put(change.first, word);
	}
	for (const auto &site : {std::pair<uint32_t, size_t>{INPUT_MODE_RESET_PC, INPUT_MODE_RESET_SIGNATURE.size()}, {INPUT_RESET_PC, INPUT_RESET_SIGNATURE.size()}}) {
		for (size_t i = 0; i < site.second; ++i) {
			const uint32_t a = site.first + (uint32_t)i * 4, word = memory.Word(a);
			memory.Put(a, word ^ 1); EXPECT_TRUE(rejected(regs)); memory.Put(a, word);
		}
	}
	for (uint32_t caller : {ONLINE_MODE_RESET_CALLER, OFFLINE_MODE_RESET_CALLER}) {
		const InputModeResetRegisters r{INPUT_MODE_RESET_PC, manager, caller, caller == ONLINE_MODE_RESET_CALLER ? 1U : 0U};
		for (uint32_t a : {caller - 8, caller - 4, caller, caller + 4}) {
			const auto word = memory.Word(a); memory.Put(a, word ^ 1); EXPECT_TRUE(rejected(r)); memory.Put(a, word);
		}
	}
	EXPECT_FALSE(InspectInputModeReset("ULUS10466", 32 * 1024 * 1024, regs, memory, nullptr));
	return true;
}

bool TestTekken6RetainedLocalTail() {
	using namespace Tekken6Rollback;
	struct Reader {
		std::vector<uint8_t> bytes = std::vector<uint8_t>(24 * 1024 * 1024);
		bool CanRead(uint32_t a, uint32_t n) const { return a >= 0x08800000 && a < 0x0A000000 && n <= 0x0A000000 - a; }
		bool changeProducer = false;
		mutable uint32_t producerReads = 0;
		uint32_t Word(uint32_t a) const {
			const auto word = ReadWord(bytes.data() + a - 0x08800000);
			return changeProducer && a == 0x09F00058 && ++producerReads > 1 ? word + 1 : word;
		}
		uint8_t Byte(uint32_t a) const { return bytes[a - 0x08800000]; }
		uint32_t Instruction(uint32_t a) const { return Word(a); }
		void Put(uint32_t a, uint32_t v) { WriteWord(bytes.data() + a - 0x08800000, v); }
		void PutByte(uint32_t a, uint8_t v) { bytes[a - 0x08800000] = v; }
	} memory;
	constexpr uint32_t manager = 0x09F00000, ring = 0x09F04000, flags = 0x09F18000;
	for (size_t i = 0; i < INPUT_RESET_SIGNATURE.size(); ++i) memory.Put(INPUT_RESET_PC + (uint32_t)i * 4, INPUT_RESET_SIGNATURE[i]);
	memory.Put(ONLINE_RESET_CALLER - 8, 0x0E26E0EC); memory.Put(ONLINE_RESET_CALLER - 4, 0x02002021);
	memory.Put(INPUT_MANAGER_POINTER, manager); memory.Put(manager + 8, 1); memory.Put(manager + 16, 1);
	const InputResetRegisters regs{INPUT_RESET_PC, manager, ONLINE_RESET_CALLER};
	RetainedLocalTail tail;
	auto setup = [&](uint32_t local, uint32_t first, uint32_t produced) {
		memory.Put(manager + 20, local);
		for (uint32_t i = 0; i < 2; ++i) memory.Put(manager + 96 + 4 * i, first + (produced > 6 ? produced - 6 : 0));
		const uint32_t i = local - 1;
		memory.Put(manager + 28 + 16 * i, ring); memory.Put(manager + 32 + 16 * i, ring + 300 * 76);
		memory.Put(manager + 60 + 16 * i, flags); memory.Put(manager + 88 + 4 * i, first + produced);
		memory.Put(manager + 104 + 4 * i, first + (produced > 3 ? produced - 3 : 0));
		for (uint32_t n = 0; n < produced; ++n) {
			const uint32_t sequence = first + n, index = sequence % 300;
			memory.PutByte(flags + index, n + 6 < produced ? 15 : 9);
			Input input{{sequence, 2, 3, 4, 5, 6}, sequence & 1};
			input.ToNormalized(memory.bytes.data() + ring + index * 76 - 0x08800000, 76);
		}
	};
	for (uint32_t local : {1U, 2U}) { for (uint32_t first : {0U, 280U, UINT32_MAX - 15}) { for (uint32_t produced : {0U, 5U, 32U, 40U}) {
		setup(local, first, produced);
		const auto before = memory.bytes;
		EXPECT_TRUE(InspectRetainedLocalTail("ULUS10466", 32 * 1024 * 1024, regs, memory, manager, local, first, 3000, &tail));
		EXPECT_TRUE(before == memory.bytes && tail.manager == manager && tail.localSlot == local && tail.producer == first + produced);
		EXPECT_EQ_INT(tail.count, std::min(produced, 32U));
		for (uint32_t i = 0; i < tail.count; ++i) {
			EXPECT_TRUE(tail.records[i].sequence == first + produced - tail.count + i);
			EXPECT_TRUE(tail.records[i].input.words[0] == tail.records[i].sequence && tail.records[i].input.auxiliary == (tail.records[i].sequence & 1));
		}
	} } }
	setup(1, 100, 40);
	auto rejected = [&](uint32_t expectedManager = 0x09F00000, uint32_t local = 1, uint32_t first = 100, uint32_t maxUpdates = 3000) {
		tail.manager = 123; tail.count = 0;
		return !InspectRetainedLocalTail("ULUS10466", 32 * 1024 * 1024, regs, memory, expectedManager, local, first, maxUpdates, &tail) && tail.manager == 123 && tail.count == 0;
	};
	EXPECT_TRUE(rejected(manager + 4) && rejected(manager, 2) && rejected(manager, 1, 200) && rejected(manager, 1, 100, 599) && rejected(manager, 1, 100, 3601));
	for (auto change : {std::pair<uint32_t, uint32_t>{manager + 16, 0}, {manager + 8, 0}, {manager + 32, ring + 4},
		{manager + 28, ring + 1}, {manager + 60, 0x09FFFF80}, {manager + 88, 500}, {manager + 104, 141}, {manager + 100, 133}}) {
		const auto before = memory.Word(change.first); memory.Put(change.first, change.second);
		EXPECT_TRUE(rejected()); memory.Put(change.first, before);
	}
	const uint32_t lastIndex = 139 % 300, address = ring + lastIndex * 76;
	for (uint8_t flag : {uint8_t(0), uint8_t(8), uint8_t(0x81)}) {
		memory.PutByte(flags + lastIndex, flag); EXPECT_TRUE(rejected());
	}
	memory.PutByte(flags + lastIndex, 9);
	memory.Put(address + 24, 0xDEADBEEF);
	EXPECT_TRUE(InspectRetainedLocalTail("ULUS10466", 32 * 1024 * 1024, regs, memory, manager, 1, 100, 3000, &tail));
	EXPECT_TRUE(ReadWord(tail.records[31].raw.data() + 24) == 0xDEADBEEF && tail.records[31].input.words[0] == 139);
	memory.Put(address + 24, 0);
	memory.Put(address + 72, 2); EXPECT_TRUE(rejected()); memory.Put(address + 72, 1);
	memory.changeProducer = true; memory.producerReads = 0; EXPECT_TRUE(rejected()); memory.changeProducer = false;
	EXPECT_FALSE(InspectRetainedLocalTail("UCES00356", 32 * 1024 * 1024, regs, memory, manager, 1, 100, 3000, &tail));
	EXPECT_FALSE(InspectRetainedLocalTail("ULUS10466", 64 * 1024 * 1024, regs, memory, manager, 1, 100, 3000, &tail));
	EXPECT_FALSE(InspectRetainedLocalTail("ULUS10466", 32 * 1024 * 1024, regs, memory, manager, 1, 100, 3000, nullptr));
	for (size_t i = 0; i < INPUT_MODE_RESET_SIGNATURE.size(); ++i) memory.Put(INPUT_MODE_RESET_PC + (uint32_t)i * 4, INPUT_MODE_RESET_SIGNATURE[i]);
	memory.Put(ONLINE_MODE_RESET_CALLER - 8, 0x0E26E30B); memory.Put(ONLINE_MODE_RESET_CALLER - 4, 0);
	const InputModeResetRegisters modeRegs{INPUT_MODE_RESET_PC, manager, ONLINE_MODE_RESET_CALLER, 1};
	RetainedLocalTail early;
	EXPECT_TRUE(InspectRetainedLocalTailAtModeReset("ULUS10466", 32 * 1024 * 1024, modeRegs, memory, manager, 1, 100, 3000, &early));
	EXPECT_TRUE(early.consumed == 134 && early.producer == 140 && early.count == 32);
	EXPECT_TRUE(early.records[31].sequence == 139 && early.records[31].input.words[0] == 139);
	memory.Put(manager + 16, 0);
	EXPECT_FALSE(InspectRetainedLocalTailAtModeReset("ULUS10466", 32 * 1024 * 1024, modeRegs, memory, manager, 1, 100, 3000, &early));
	memory.Put(manager + 16, 1);
	memory.changeProducer = true; memory.producerReads = 0;
	EXPECT_FALSE(InspectRetainedLocalTailAtModeReset("ULUS10466", 32 * 1024 * 1024, modeRegs, memory, manager, 1, 100, 3000, &early));
	memory.changeProducer = false;
	return true;
}

bool TestTekken6RollbackReadiness() {
	using namespace Tekken6Rollback;
	struct Reader {
		std::vector<uint8_t> bytes = std::vector<uint8_t>(24 * 1024 * 1024);
		bool CanRead(uint32_t address, uint32_t size) const {
			return address >= 0x08800000 && address < 0x0A000000 && size <= 0x0A000000 - address;
		}
		uint32_t Word(uint32_t address) const { return ReadWord(bytes.data() + address - 0x08800000); }
		uint8_t Byte(uint32_t address) const { return bytes[address - 0x08800000]; }
		uint32_t Instruction(uint32_t address) const { return Word(address); }
		void Put(uint32_t address, uint32_t value) { WriteWord(bytes.data() + address - 0x08800000, value); }
	} memory;
	constexpr uint32_t manager = 0x09F00000, first = 0x09F04000, flags = 0x09F18000;
	memory.Put(INPUT_MANAGER_POINTER, manager);
	memory.Put(manager + 8, 1);
	memory.Put(manager + 16, 1);
	for (size_t i = 0; i < READINESS_SIGNATURE.size(); ++i) {
		memory.Put(READINESS_PC - 16 + (uint32_t)i * 4, READINESS_SIGNATURE[i]);
	}
	for (size_t i = 0; i < READINESS_GETTER_SIGNATURE.size(); ++i) {
		memory.Put(READINESS_GETTER + (uint32_t)i * 4, READINESS_GETTER_SIGNATURE[i]);
	}
	// Scene readiness requires the exact consumed pair, never a cached next
	// input bit or a manager from an earlier round. Both native monitor cuts
	// use this identity check before reflecting an existing owned ticket.
	for (uint32_t pc : {SYNC_SCENE_READY_PC, 0x08A2C414U}) {
		memory.Put(manager + 20, 1); memory.Put(manager + 96, 350); memory.Put(manager + 100, 350);
		ReadinessRegisters scene{pc, manager, 0};
		auto valid = [&] { return InspectConsumedSceneReadiness(scene, manager, 1, 350, memory); };
		EXPECT_TRUE(valid());
		memory.Put(manager + 12, 0); EXPECT_TRUE(valid());  // Missing next pair is not a missing consumed scene.
		memory.Put(manager + 100, 349); EXPECT_FALSE(valid()); memory.Put(manager + 100, 350);
		memory.Put(manager + 96, 351); EXPECT_FALSE(valid()); memory.Put(manager + 96, 350);
		memory.Put(manager + 16, 0); EXPECT_FALSE(valid()); memory.Put(manager + 16, 1);
		memory.Put(manager + 8, 0); EXPECT_FALSE(valid()); memory.Put(manager + 8, 1);
		memory.Put(manager + 20, 2); EXPECT_FALSE(valid()); memory.Put(manager + 20, 1);
		memory.Put(INPUT_MANAGER_POINTER, manager + 4); EXPECT_FALSE(valid()); memory.Put(INPUT_MANAGER_POINTER, manager);
		scene.manager += 4; EXPECT_FALSE(valid()); scene.manager = manager;
		scene.ready = 2; EXPECT_FALSE(valid()); scene.ready = 1; EXPECT_TRUE(valid());
		scene.pc += 4; EXPECT_FALSE(valid());
	}
	ReadinessRegisters regs{READINESS_PC, manager, 0};
	ReadinessCut cut;
	for (uint32_t local : {1U, 2U}) {
		memory.Put(manager + 20, local);
		for (uint32_t ready : {0U, 1U}) {
			regs.ready = ready;
			memory.Put(manager + 12, ready);
			for (uint32_t mask = 0; mask < 4; ++mask) {
				for (uint32_t sequence : {0U, 299U, 300U, 0xFFFFFFFFU}) {
					for (uint32_t i = 0; i < 2; ++i) {
						const bool present = (mask & (1 << i)) != 0;
						memory.Put(manager + 28 + 16 * i, first + 0x6000 * i);
						memory.Put(manager + 32 + 16 * i, first + 0x6000 * i + 300 * 76);
						memory.Put(manager + 60 + 16 * i, flags + 0x200 * i);
						memory.Put(manager + 96 + 4 * i, sequence);
						memory.Put(manager + 88 + 4 * i, sequence + (present ? 1 : 0));
						memory.bytes[flags + 0x200 * i + sequence % 300 - 0x08800000] = present ? (i + 1 == local ? 9 : 1) : 0;
					}
					EXPECT_TRUE(InspectReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, &cut));
					EXPECT_TRUE(cut.manager == manager && cut.localSlot == local && cut.nativeReady == (ready != 0));
					for (uint32_t i = 0; i < 2; ++i) {
						EXPECT_TRUE(cut.slots[i].sequence == sequence && cut.slots[i].present == ((mask & (1 << i)) != 0));
						EXPECT_TRUE(cut.slots[i].record == first + 0x6000 * i + (sequence % 300) * 76);
					}
				}
			}
		}
	}
	// A paused peer can leave the local queue several inputs ahead while both
	// native consumers still point at the same simulation sequence.
	memory.Put(manager + 20, 2);
	memory.Put(manager + 12, 1);
	regs.ready = 1;
	const uint32_t backlogSequence = 100;
	for (uint32_t i = 0; i < 2; ++i) {
		memory.Put(manager + 28 + 16 * i, first + 0x6000 * i);
		memory.Put(manager + 32 + 16 * i, first + 0x6000 * i + 300 * 76);
		memory.Put(manager + 60 + 16 * i, flags + 0x200 * i);
		memory.Put(manager + 96 + 4 * i, backlogSequence);
		memory.Put(manager + 88 + 4 * i, i == 0 ? backlogSequence + 1 : backlogSequence + 5);
		memory.bytes[flags + 0x200 * i + backlogSequence % 300 - 0x08800000] = i == 0 ? 1 : 9;
	}
	EXPECT_TRUE(InspectReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, &cut));
	EXPECT_TRUE(cut.slots[1].present && cut.slots[1].producer - cut.slots[1].sequence == 5);
	// Restore the final wrapped state used by the validation cases below.
	const uint32_t wrappedSequence = 0xFFFFFFFFU;
	for (uint32_t i = 0; i < 2; ++i) {
		memory.Put(manager + 96 + 4 * i, wrappedSequence);
		memory.Put(manager + 88 + 4 * i, 0);
		memory.bytes[flags + 0x200 * i + wrappedSequence % 300 - 0x08800000] = i == 0 ? 1 : 9;
	}
	EXPECT_TRUE(InspectReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, &cut));
	const auto expected = cut;
	auto reject = [&](ReadinessRegisters context, const char *discID = "ULUS10466", uint32_t ram = 32 * 1024 * 1024) {
		return !InspectReadiness(discID, ram, context, memory, &cut) && cut.manager == expected.manager &&
			cut.localSlot == expected.localSlot && cut.slots[0].sequence == expected.slots[0].sequence;
	};
	EXPECT_TRUE(reject(regs, "UCES00356") && reject(regs, "ULUS104660") && reject(regs, "ULUS10466", 64 * 1024 * 1024));
	auto bad = regs; bad.pc += 4; EXPECT_TRUE(reject(bad));
	bad = regs; bad.manager += 1; EXPECT_TRUE(reject(bad));
	bad = regs; bad.ready = 0; EXPECT_TRUE(reject(bad));
	memory.Put(INPUT_MANAGER_POINTER, manager + 4); EXPECT_TRUE(reject(regs)); memory.Put(INPUT_MANAGER_POINTER, manager);
	memory.Put(manager + 8, 0); EXPECT_TRUE(reject(regs)); memory.Put(manager + 8, 1);
	memory.Put(manager + 12, 2); EXPECT_TRUE(reject(regs)); memory.Put(manager + 12, 1);
	memory.Put(manager + 16, 0); EXPECT_TRUE(reject(regs)); memory.Put(manager + 16, 1);
	memory.Put(manager + 20, 3); EXPECT_TRUE(reject(regs)); memory.Put(manager + 20, 2);
	memory.Put(manager + 100, 0); EXPECT_TRUE(reject(regs)); memory.Put(manager + 100, 0xFFFFFFFFU);
	memory.Put(manager + 92, 0xFFFFFFFFU); EXPECT_TRUE(reject(regs)); memory.Put(manager + 92, 0);
	memory.Put(manager + 92, 300); EXPECT_TRUE(reject(regs)); memory.Put(manager + 92, 0);
	memory.Put(manager + 44, 0xFFFFFFFC); EXPECT_TRUE(reject(regs)); memory.Put(manager + 44, first + 0x6000);
	memory.Put(manager + 48, first + 0x6000 + 60 * 76); EXPECT_TRUE(reject(regs)); memory.Put(manager + 48, first + 0x6000 + 300 * 76);
	memory.Put(manager + 76, 0x09FFFFFF); EXPECT_TRUE(reject(regs)); memory.Put(manager + 76, flags + 0x200);
	for (uint8_t value : {2, 4, 7, 8, 0x11, 0xFF}) {
		memory.bytes[flags + 0x200 + 0xFFFFFFFFU % 300 - 0x08800000] = value; EXPECT_TRUE(reject(regs));
	}
	// An out-of-order hole is missing, even when a later record was produced.
	memory.bytes[flags + 0x200 + 0xFFFFFFFFU % 300 - 0x08800000] = 0;
	memory.Put(manager + 92, 1);
	EXPECT_TRUE(InspectReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, &cut) && !cut.slots[1].present);
	memory.Put(READINESS_PC - 16, 0); EXPECT_TRUE(reject(regs)); memory.Put(READINESS_PC - 16, READINESS_SIGNATURE[0]);
	memory.Put(READINESS_GETTER, 0); EXPECT_TRUE(reject(regs)); memory.Put(READINESS_GETTER, READINESS_GETTER_SIGNATURE[0]);
	EXPECT_TRUE(!InspectReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, nullptr));
	// Prepare complete pairs from actual local input and the remote host timeline.
	// Poisoned absent native records must never influence prediction.
	for (uint32_t local : {1U, 2U}) {
		memory.Put(manager + 20, local);
		memory.Put(manager + 12, 0); regs.ready = 0;
		const uint32_t localIndex = local - 1, remoteIndex = 1 - localIndex;
		const uint32_t sequence = 0xFFFFFFFFU;
		for (uint32_t i = 0; i < 2; ++i) {
			memory.Put(manager + 88 + 4 * i, i == localIndex ? 0 : sequence);
			memory.bytes[flags + 0x200 * i + sequence % 300 - 0x08800000] = i == localIndex ? 9 : 0;
			for (uint32_t byte = 0; byte < 76; ++byte) {
				memory.bytes[first + 0x6000 * i + sequence % 300 * 76 + byte - 0x08800000] = uint8_t(0x90 + byte);
			}
		}
		Input seed{{0x40, 0x20, 0x80, 0x400, 0x200, 0x800}, 1};
		RemoteInputs<16> history;
		EXPECT_TRUE(history.Reset("ULUS10466", sequence, 7, 2, seed));
		PreparedInputs<16> plan;
		const auto guestBefore = memory.bytes;
		EXPECT_TRUE(PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, history, &plan));
		EXPECT_TRUE(plan.frame == sequence && plan.localSlot == local && !plan.nativeReady && plan.remotePredicted);
		EXPECT_TRUE(history.NextFrame() == sequence && plan.nextHistory.NextFrame() == 0x100000000ULL && memory.bytes == guestBefore);
		Input selected;
		EXPECT_TRUE(Input::FromNormalized(plan.records[remoteIndex].data(), 76, &selected) && selected == seed.PredictHeld());
		for (uint32_t byte = 0; byte < 76; ++byte) { EXPECT_TRUE(plan.records[localIndex][byte] == uint8_t(0x90 + byte)); }
		const auto plannedRecords = plan.records;
		auto blocked = [&](const RemoteInputs<16> &timeline) {
			return !PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, timeline, &plan) &&
				plan.records == plannedRecords && plan.nextHistory.NextFrame() == 0x100000000ULL;
		};
		EXPECT_TRUE(blocked(plan.nextHistory));  // Native sequence has not advanced.
		RemoteInputs<16> noPrediction;
		EXPECT_TRUE(noPrediction.Reset("ULUS10466", sequence, 7, 0, seed) && blocked(noPrediction));
		memory.bytes[flags + 0x200 * localIndex + sequence % 300 - 0x08800000] = 0;
		memory.Put(manager + 88 + 4 * localIndex, sequence);
		EXPECT_TRUE(blocked(history));  // Local inputs are never predicted.
		memory.bytes[flags + 0x200 * localIndex + sequence % 300 - 0x08800000] = 9;
		memory.Put(manager + 88 + 4 * localIndex, 0);
		Batch batch; batch.tag = 7; batch.count = 1; batch.sequence = sequence;
		batch.inputs[0] = Input{{0x10, 0x20, 0, 0x100, 0x200, 0}, 0};
		std::array<uint8_t, Batch::MAX_BYTES> body{}; size_t written = 0;
		EXPECT_TRUE(batch.Encode(body.data(), body.size(), &written));
		auto late = plan.nextHistory;
		EXPECT_TRUE(late.ReceiveBody(body.data(), written) == RemoteInputs<16>::ReceiveResult::Accepted);
		EXPECT_TRUE(late.CorrectionFrame() == sequence && blocked(late));
		EXPECT_TRUE(late.RewindAfterRestore(sequence));
		EXPECT_TRUE(PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, late, &plan) && !plan.remotePredicted);
		EXPECT_TRUE(Input::FromNormalized(plan.records[remoteIndex].data(), 76, &selected) && selected == batch.inputs[0]);
		// Native availability must be corroborated by a matching host confirmation.
		memory.Put(manager + 88 + 4 * remoteIndex, 0);
		memory.bytes[flags + 0x200 * remoteIndex + sequence % 300 - 0x08800000] = 1;
		EXPECT_TRUE(!PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, late, &plan));
		EXPECT_TRUE(!PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, history, &plan));
		std::array<uint8_t, 76> actual{}; EXPECT_TRUE(batch.inputs[0].ToNormalized(actual.data(), 76));
		for (uint32_t byte = 0; byte < 76; ++byte) { memory.bytes[first + 0x6000 * remoteIndex + sequence % 300 * 76 + byte - 0x08800000] = actual[byte]; }
		EXPECT_TRUE(PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, late, &plan) && !plan.remotePredicted);
		EXPECT_TRUE(!PrepareInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, late, (PreparedInputs<16> *)nullptr));
	}
	return true;
}

bool TestTekken6ShadowInputs() {
	for (uint32_t first : {0U, 100U, UINT32_MAX}) {
		Tekken6Rollback::ReadinessCut cut;
		cut.slots[0].sequence = first;
		cut.slots[1].sequence = first;
		EXPECT_FALSE(Tekken6Rollback::HasTransientSequenceSkew(cut));
		cut.slots[1].sequence = first - 1;
		EXPECT_TRUE(Tekken6Rollback::HasTransientSequenceSkew(cut));
		cut.slots[1].sequence = first - 8;
		EXPECT_TRUE(Tekken6Rollback::HasTransientSequenceSkew(cut));
		cut.slots[1].sequence = first - 9;
		EXPECT_FALSE(Tekken6Rollback::HasTransientSequenceSkew(cut));
	}
	for (uint32_t slot : {1U, 2U}) {
		for (uint32_t sequence : {0U, 300U, UINT32_MAX}) {
			Tekken6Rollback::ReadinessCut cut;
			cut.localSlot = slot;
			auto &remote = cut.slots[2 - slot]; remote.sequence = sequence;
			remote.producer = sequence - 7; EXPECT_TRUE(Tekken6Rollback::HasNativeRemoteBudget(cut));
			remote.producer = sequence - 8; EXPECT_FALSE(Tekken6Rollback::HasNativeRemoteBudget(cut));
			remote.producer = sequence - 9; EXPECT_FALSE(Tekken6Rollback::HasNativeRemoteBudget(cut));
			remote.producer = sequence + 1; EXPECT_TRUE(Tekken6Rollback::HasNativeRemoteBudget(cut));
			remote.producer = sequence + 301; EXPECT_FALSE(Tekken6Rollback::HasNativeRemoteBudget(cut));
		}
	}
	using Admissions = Tekken6Rollback::AdmissionHistory<32>;
	Admissions admissions;
	EXPECT_FALSE(admissions.Recorded(1).valid);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 0, 0), (int)Admissions::Result::Missing);
	admissions.Record(1, 10, 20, 9007199254740991ULL);
	const auto originalAdmission = admissions.Recorded(1);
	EXPECT_TRUE(originalAdmission.valid && originalAdmission.sequence == 1 && originalAdmission.effects == 10 && originalAdmission.controls == 20 && originalAdmission.ticks == 9007199254740991ULL);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 9, 20), (int)Admissions::Result::Wait);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 10, 19), (int)Admissions::Result::Wait);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 10, 20), (int)Admissions::Result::Ready);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 11, 19), (int)Admissions::Result::Passed);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 9, 21), (int)Admissions::Result::Passed);
	admissions.Record(33, 30, 40);
	EXPECT_TRUE(admissions.Recorded(1).sequence == 33 && admissions.Recorded(1).valid && admissions.Recorded(1).ticks == 0);
	EXPECT_TRUE(originalAdmission.sequence == 1 && originalAdmission.effects == 10 && originalAdmission.controls == 20);
	EXPECT_EQ_INT((int)admissions.Inspect(1, 10, 20), (int)Admissions::Result::Missing);
	EXPECT_EQ_INT((int)admissions.Inspect(33, 30, 40), (int)Admissions::Result::Ready);
	admissions.Record(UINT32_MAX, 100, 200);
	admissions.Record(0, 101, 201);
	EXPECT_EQ_INT((int)admissions.Inspect(UINT32_MAX, 100, 200), (int)Admissions::Result::Ready);
	EXPECT_EQ_INT((int)admissions.Inspect(0, 101, 201), (int)Admissions::Result::Ready);

	using namespace Tekken6Rollback;
	struct Writer {
		std::vector<uint8_t> bytes = std::vector<uint8_t>(24 * 1024 * 1024);
		bool CanRead(uint32_t address, uint32_t size) const {
			return address >= 0x08800000 && address < 0x0A000000 && size <= 0x0A000000 - address;
		}
		uint32_t Word(uint32_t address) const { return ReadWord(bytes.data() + (address - 0x08800000)); }
		uint8_t Byte(uint32_t address) const { return bytes[address - 0x08800000]; }
		uint32_t Instruction(uint32_t address) const { return Word(address); }
		void Put(uint32_t address, uint32_t value) { WriteWord(bytes.data() + (address - 0x08800000), value); }
		bool WriteBytes(uint32_t address, const uint8_t *source, uint32_t size) {
			if (!CanRead(address, size)) return false;
			memcpy(bytes.data() + (address - 0x08800000), source, size);
			return true;
		}
	} memory;
	auto signature = [&](uint32_t address, const auto &words) {
		for (size_t i = 0; i < words.size(); ++i) memory.Put(address + (uint32_t)i * 4, words[i]);
	};
	signature(READINESS_PC - 16, READINESS_SIGNATURE);
	signature(READINESS_GETTER, READINESS_GETTER_SIGNATURE);
	signature(SHADOW_COPY_PC, SHADOW_COPY_PC_SIGNATURE);
	signature(SHADOW_CONSUME_PC, SHADOW_CONSUME_PC_SIGNATURE);
	signature(SHADOW_FINISH_PC, SHADOW_FINISH_PC_SIGNATURE);
	constexpr u32 manager = 0x09F00000, arena = 0x09F30000;
	for (u32 local : {1U, 2U}) { for (u32 sequence : {0U, 299U, 300U, 0xFFFFFFFFU}) { for (bool present : {false, true}) { for (bool stale : {false, true}) {
		if (stale && present) continue;
		memory.Put(INPUT_MANAGER_POINTER, manager);
		memory.Put(manager + 8, 1); memory.Put(manager + 12, present || stale ? 1 : 0);
		memory.Put(manager + 16, 1); memory.Put(manager + 20, local);
		InputPair records{};
		std::array<uint8_t, 112> before{};
		for (u32 i = 0; i < 2; ++i) {
			const u32 first = 0x09F04000 + 0x6000 * i, flags = 0x09F18000 + 0x200 * i;
			memory.Put(manager + 28 + 16 * i, first); memory.Put(manager + 32 + 16 * i, first + 300 * 76);
			memory.Put(manager + 60 + 16 * i, flags);
			memory.Put(manager + 96 + 4 * i, sequence);
			memory.Put(manager + 88 + 4 * i, i + 1 == local || present ? sequence + 1 : stale ? sequence - 1 : sequence);
			memory.Put(manager + 104 + 4 * i, 1234 + i);
			memory.bytes[flags + sequence % 300 - 0x08800000] = i + 1 == local ? 9 : present ? 1 : stale ? 7 : 0;
			std::array<uint8_t, 76> original{};
			original.fill(0xCD);
			if (i + 1 == local) {
				for (u32 b = 0; b < 76; ++b) original[b] = uint8_t(0x80 + b);
				records[i] = original;
			} else {
				Input input{{0x20, 0, 0, 0x40, 0, 0}, 1};
				EXPECT_TRUE(input.ToNormalized(records[i].data(), 76));
			}
			EXPECT_TRUE(memory.WriteBytes(first + sequence % 300 * 76, original.data(), 76));
		}
		memcpy(before.data(), memory.bytes.data() + (manager - 0x08800000), before.size());
		const auto allBefore = memory.bytes;
		ShadowInputTransaction transaction;
		ReadinessRegisters regs{READINESS_PC, manager, present || stale ? 1U : 0U};
		EXPECT_TRUE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction));
		EXPECT_TRUE(memcmp(before.data(), memory.bytes.data() + (manager - 0x08800000), before.size()) == 0);
		EXPECT_TRUE(std::equal(memory.bytes.begin(), memory.bytes.begin() + (arena - 0x08800000), allBefore.begin()));
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction));
		ShadowInputTransaction invalid;
		EXPECT_FALSE(StageShadowInputs("UCES00356", 32 * 1024 * 1024, regs, memory, arena, records, &invalid));
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 64 * 1024 * 1024, regs, memory, arena, records, &invalid));
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, manager, records, &invalid));
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena + 1, records, &invalid));
		if (!present) {
			const u32 remote = 2 - local;
			ReadinessCut cut;
			for (u32 lag : {1U, 8U}) {
				memory.Put(manager + 88 + 4 * remote, sequence - lag);
				EXPECT_FALSE(InspectReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, &cut));
				EXPECT_TRUE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut));
				EXPECT_FALSE(cut.slots[remote].present);
				if (lag == 8) {
					ShadowInputTransaction exhausted;
					const auto unchanged = memory.bytes;
					EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena + 0x20000, records, &exhausted));
					EXPECT_FALSE(exhausted.active);
					EXPECT_TRUE(memory.bytes == unchanged);
				}
			}
			if (stale) {
				memory.Put(manager + 88 + 4 * remote, sequence);
				EXPECT_TRUE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut));
				EXPECT_FALSE(cut.slots[remote].present);
				const u32 flag = memory.Word(manager + 60 + 16 * remote) + sequence % 300 - 0x08800000;
				for (u8 bad : {1, 3, 4, 9, 11, 15}) {
					memory.bytes[flag] = bad;
					EXPECT_FALSE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut));
				}
				memory.bytes[flag] = 7;
			}
			const auto beforeReplayMemory = memory.bytes;
			memory.Put(manager + 88 + 4 * remote, sequence - 9);
			EXPECT_FALSE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut));
			EXPECT_TRUE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 9, &cut));  // A round above 4F.
			EXPECT_FALSE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, MAX_REMOTE_LAG + 1, &cut));
			const ReplayReadinessWindow replay{sequence - 7, sequence + 1, local};
			EXPECT_TRUE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, replay, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 8, sequence + 1, local}, &cut));
			EXPECT_TRUE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 8, sequence + 1, local, 2}, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 8, sequence + 1, local, 0}, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 8, sequence + 1, local, 3}, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 9, sequence + 1, local, 2}, &cut));
			EXPECT_TRUE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 8, sequence, local, 2}, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 7, sequence + 1, 3 - local}, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence + 1, sequence + 2, local}, &cut));
			memory.Put(manager + 88 + 4 * remote, sequence - 17);
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, replay, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 8, sequence + 1, local, 2}, &cut));
			const ReplayReadinessWindow sparseHead{sequence - 9, sequence, local, 2};
			EXPECT_TRUE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, sparseHead, &cut));
			const ReplayReadinessWindow quarterHead{sequence - 11, sequence, local, 4};
			memory.Put(manager + 88 + 4 * remote, sequence - 19);
			EXPECT_TRUE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, quarterHead, &cut));
			EXPECT_FALSE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut));
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence - 12, sequence, local, 4}, &cut));
			memory.Put(manager + 88 + 4 * remote, sequence - 20);
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, quarterHead, &cut));
			memory.Put(manager + 88 + 4 * remote, sequence - 8);
			EXPECT_TRUE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence, sequence + 11, local, 4}, &cut));
			memory.Put(manager + 88 + 4 * remote, sequence - 9);
			EXPECT_FALSE(InspectReplayReadiness("ULUS10466", 32 * 1024 * 1024, regs, memory, {sequence, sequence + 11, local, 4}, &cut));
			memory.Put(manager + 88 + 4 * remote, sequence - 17);
			EXPECT_FALSE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 8, &cut));
			EXPECT_FALSE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024, regs, memory, 9, &cut));
			ShadowInputTransaction sparseHeadTransaction;
			EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena + 0x20000, records, &sparseHeadTransaction, &sparseHead));
			EXPECT_FALSE(sparseHeadTransaction.active);
			memory.Put(manager + 88 + 4 * remote, sequence - 9);
			ShadowInputTransaction replayTransaction;
			constexpr u32 replayArena = arena + 0x20000;
			EXPECT_TRUE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, replayArena, records, &replayTransaction, &replay));
			u32 selectedReplay = 0;
			for (u32 i = 0; i < 2; ++i) {
				EXPECT_TRUE(RouteShadowCopy(&replayTransaction, manager, i + 1, memory, &selectedReplay));
				memory.bytes[memory.Word(replayArena + 60 + 16 * i) + sequence % 300 - 0x08800000] |= 2;
			}
			EXPECT_TRUE(RouteShadowConsume(&replayTransaction, manager, memory, &selectedReplay));
			for (u32 i = 0; i < 2; ++i) {
				memory.Put(replayArena + 96 + 4 * i, sequence + 1);
				memory.bytes[memory.Word(replayArena + 60 + 16 * i) + sequence % 300 - 0x08800000] |= 4;
			}
			EXPECT_TRUE(FinishShadowInputs(&replayTransaction, replayArena, memory));
			EXPECT_TRUE(memory.Word(manager + 96) == sequence + 1 && memory.Word(manager + 100) == sequence + 1);
			EXPECT_TRUE(memory.Word(manager + 88 + 4 * remote) == sequence - 9);
			EXPECT_TRUE(memory.Byte(memory.Word(manager + 60 + 16 * remote) + sequence % 300) == (stale ? 7 : 0));
			memory.bytes = beforeReplayMemory;
			memory.Put(manager + 88 + 4 * remote, ReadWord(before.data() + 88 + 4 * remote));
		}
		u32 selected = 0;
		EXPECT_FALSE(RouteShadowConsume(&transaction, manager, memory, &selected));
		for (u32 slot : {1U, 2U}) {
			EXPECT_TRUE(RouteShadowCopy(&transaction, manager, slot, memory, &selected));
			EXPECT_EQ_HEX(selected, arena);
			EXPECT_FALSE(RouteShadowCopy(&transaction, manager, slot, memory, &selected));
			const u32 i = slot - 1, shadowFlags = memory.Word(arena + 60 + 16 * i) + sequence % 300;
			const u32 shadowRecord = memory.Word(arena + 28 + 16 * i) + sequence % 300 * 76;
			for (u32 b = 0; b < 76; ++b) EXPECT_TRUE(memory.Byte(shadowRecord + b) == records[i][b]);
			memory.bytes[shadowFlags - 0x08800000] |= 2;  // Native getter.
		}
		EXPECT_TRUE(RouteShadowConsume(&transaction, manager, memory, &selected));
		EXPECT_FALSE(FinishShadowInputs(&transaction, arena, memory));  // Not consumed yet.
		for (u32 i = 0; i < 2; ++i) {
			memory.Put(arena + 96 + 4 * i, sequence + 1);
			memory.bytes[memory.Word(arena + 60 + 16 * i) + sequence % 300 - 0x08800000] |= 4;
		}
		EXPECT_TRUE(FinishShadowInputs(&transaction, arena, memory));
		EXPECT_FALSE(transaction.active);
		EXPECT_FALSE(FinishShadowInputs(&transaction, arena, memory));
		for (u32 i = 0; i < 2; ++i) {
			EXPECT_TRUE(memory.Word(manager + 96 + 4 * i) == sequence + 1);
			EXPECT_TRUE(memory.Word(manager + 88 + 4 * i) == ReadWord(before.data() + 88 + 4 * i));
			EXPECT_TRUE(memory.Word(manager + 104 + 4 * i) == 1234 + i);
			const u32 flag = memory.Word(manager + 60 + 16 * i) + sequence % 300;
			EXPECT_EQ_INT(memory.Byte(flag), i + 1 == local ? 15 : present || stale ? 7 : 0);
			const u32 record = memory.Word(manager + 28 + 16 * i) + sequence % 300 * 76;
			for (u32 b = 0; b < 76; ++b) EXPECT_TRUE(memory.Byte(record + b) == allBefore[record + b - 0x08800000]);
		}
	} } } }
	// Delayed local staging must prove the exact earlier native sample, rather
	// than accepting a local prediction or discarding its analog bytes.
	// Test 85: the same proof for a 2F or 3F window agreed for a laggy round.
	for (u32 frames : {1U, 2U, 3U})
	for (u32 local : {1U, 2U}) for (u32 sequence : {0U, 299U, 300U, UINT32_MAX}) for (bool padding : {false, true}) {
		memory.Put(INPUT_MANAGER_POINTER, manager);
		memory.Put(manager + 8, 1); memory.Put(manager + 12, 1);
		memory.Put(manager + 16, 1); memory.Put(manager + 20, local);
		InputPair records{};
		for (u32 i = 0; i < 2; ++i) {
			const u32 first = 0x09F04000 + 0x6000 * i, flags = 0x09F18000 + 0x200 * i;
			memory.Put(manager + 28 + 16 * i, first); memory.Put(manager + 32 + 16 * i, first + 300 * 76);
			memory.Put(manager + 60 + 16 * i, flags);
			memory.Put(manager + 96 + 4 * i, sequence); memory.Put(manager + 88 + 4 * i, sequence + 1);
			memory.bytes[flags + sequence % 300 - 0x08800000] = i + 1 == local ? 9 : 1;
			std::array<u8, 76> current{}; current.fill(0xA5);
			EXPECT_TRUE(memory.WriteBytes(first + sequence % 300 * 76, current.data(), 76));
			if (i + 1 == local) {
				std::array<u8, 76> previous{};
				for (u32 b = 0; b < 76; ++b) previous[b] = (u8)(0x40 + b);
				EXPECT_TRUE(memory.WriteBytes(first + (sequence - frames) % 300 * 76, previous.data(), 76));
				memory.bytes[flags + (sequence - frames) % 300 - 0x08800000] = 15;
				if (!padding) records[i] = previous;
			}
		}
		const ReadinessRegisters regs{READINESS_PC, manager, 1};
		// Padding: the last of `frames` neutral updates. Otherwise past the padding.
		const NativeDelayWindow window{padding ? sequence - (frames - 1) : sequence - frames - 1, frames};
		ShadowInputTransaction transaction;
		const auto original = memory.bytes;
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction));
		EXPECT_TRUE(memory.bytes == original && !transaction.active);
		EXPECT_TRUE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction, nullptr, &window));
		const u32 localBase = memory.Word(manager + 28 + 16 * (local - 1));
		for (u32 b = 0; b < 76; ++b) {
			EXPECT_EQ_INT(memory.Byte(localBase + sequence % 300 * 76 + b), 0xA5);
			EXPECT_TRUE(memory.Byte(arena + 112 + (local - 1) * 300 * 76 + sequence % 300 * 76 + b) == records[local - 1][b]);
		}
		transaction = {}; memory.bytes = original;
		auto corrupted = records; corrupted[local - 1][40] ^= 1;
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, corrupted, &transaction, nullptr, &window));
		EXPECT_TRUE(memory.bytes == original && !transaction.active);
		const NativeDelayWindow future{sequence + 1};
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction, nullptr, &future));
		if (!padding) {
			const u32 flags = memory.Word(manager + 60 + 16 * (local - 1));
			for (u8 invalid : {0, 1, 3, 9, 0xFF}) {
				memory.bytes[flags + (sequence - frames) % 300 - 0x08800000] = invalid;
				const auto beforeReject = memory.bytes;
				EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction, nullptr, &window));
				EXPECT_TRUE(memory.bytes == beforeReject && !transaction.active);
			}
		}
	}
	// Above 4F (Fluidity at very high ping): the record applied is older than this
	// update, and the opponent's queue may trail by delay + 4, no further.
	for (u32 frames : {4U, 5U, 6U, 11U, 12U}) for (u32 local : {1U, 2U}) for (u32 sequence : {40U, 299U, 300U, 5U}) {
		constexpr u32 lead = NATIVE_SAMPLE_LEAD;
		const u32 sample = sequence + lead - frames, limit = NativeRemoteLag(frames, lead);
		EXPECT_EQ_INT((int)limit, frames == 4 ? 8 : (int)frames + 5);
		memory.Put(INPUT_MANAGER_POINTER, manager);
		memory.Put(manager + 8, 1); memory.Put(manager + 12, 1);
		memory.Put(manager + 16, 1); memory.Put(manager + 20, local);
		InputPair records{};
		for (u32 i = 0; i < 2; ++i) {
			const u32 base = 0x09F04000 + 0x6000 * i, flags = 0x09F18000 + 0x200 * i;
			memory.Put(manager + 28 + 16 * i, base); memory.Put(manager + 32 + 16 * i, base + 300 * 76);
			memory.Put(manager + 60 + 16 * i, flags);
			memory.Put(manager + 96 + 4 * i, sequence);
			memory.Put(manager + 88 + 4 * i, i + 1 == local ? sequence + lead : sequence - (limit - 1));
			for (u32 b = 0; b < 300; ++b) memory.bytes[flags + b - 0x08800000] = 7;
			if (i + 1 != local) continue;
			for (u32 ahead = 0; ahead < lead; ++ahead) memory.bytes[flags + (sequence + ahead) % 300 - 0x08800000] = 1;
			std::array<u8, 76> held{};
			for (u32 b = 0; b < 76; ++b) held[b] = (u8)(0x40 + b);
			EXPECT_TRUE(memory.WriteBytes(base + sample % 300 * 76, held.data(), 76));
			records[i] = held;
		}
		const ReadinessRegisters regs{READINESS_PC, manager, 1};
		const NativeDelayWindow window{sequence - frames - 20, frames, lead}, old{sequence - frames - 20, frames, 0};
		const auto original = memory.bytes;
		ShadowInputTransaction transaction;
		EXPECT_TRUE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction, nullptr, &window));
		EXPECT_EQ_INT((int)transaction.remoteLag, (int)limit);
		EXPECT_FALSE(transaction.localKept);
		memory.bytes = original; transaction = {};
		// PC vs an online opponent 2026-12-24: a replay sampled the pad again and the
		// ring's version of this record changed. The first version, known from the
		// ledger, is applied; anything else is still refused.
		{
			const u32 base = memory.Word(manager + 28 + 16 * (local - 1)), at = base + sample % 300 * 76;
			InputPair kept = records;
			Input first{{0x4000, 0x4000, 0, 0x10, 0x10, 0}, 1}, later{{0, 0, 0, 0, 0, 0}, 1};
			EXPECT_TRUE(first.ToNormalized(kept[local - 1].data(), 76));
			for (u32 b = 24; b < 72; ++b) kept[local - 1][b] = (u8)(b * 3);  // Local-only bytes, as captured live.
			std::array<u8, 76> resampled{};
			EXPECT_TRUE(later.ToNormalized(resampled.data(), 76));
			EXPECT_TRUE(memory.WriteBytes(at, resampled.data(), 76));
			const auto changed = memory.bytes;
			LocalInputLedger ledger;
			auto stage = [&](const LocalInputLedger *known) {
				memory.bytes = changed; transaction = {};
				return StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, kept, &transaction, nullptr, &window, known);
			};
			EXPECT_FALSE(stage(nullptr));
			EXPECT_FALSE(stage(&ledger));  // Never used or sent.
			Input pinned = first;
			EXPECT_FALSE(ledger.Pin(sample, &pinned));
			EXPECT_TRUE(stage(&ledger) && transaction.localKept);
			for (u32 b = 0; b < 76; ++b) {
				EXPECT_TRUE(memory.Byte(arena + 112 + (local - 1) * 300 * 76 + sequence % 300 * 76 + b) == kept[local - 1][b]);
				EXPECT_TRUE(memory.Byte(at + b) == resampled[b]);  // The game's ring is never written.
			}
			LocalInputLedger other;
			pinned = later;
			EXPECT_FALSE(other.Pin(sample, &pinned));
			EXPECT_FALSE(stage(&other));  // The kept record is not what was sent.
			LocalInputLedger neighbour;
			pinned = first;
			EXPECT_FALSE(neighbour.Pin(sample + 1, &pinned));
			EXPECT_FALSE(stage(&neighbour));
		}
		memory.bytes = original; transaction = {};
		if (frames > 4) EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction, nullptr, &old));
		memory.bytes = original; transaction = {};
		memory.Put(manager + 88 + 4 * (2 - local), sequence - limit);
		EXPECT_FALSE(StageShadowInputs("ULUS10466", 32 * 1024 * 1024, regs, memory, arena, records, &transaction, nullptr, &window));
		// Stopped at that barrier, the retained records still go out again.
		ReadinessCut stuck;
		stuck.localSlot = 1;
		stuck.slots[0] = {1000, 1000 + lead, 0, 1, true};
		stuck.slots[1] = {1000, 1000 - (frames + 3), 0, 7, false};
		NativeRecoverySendPlan plan;
		EXPECT_TRUE(PlanNativeRecoverySend(stuck, 0, 1000 + lead, 16, &plan, (int)frames - (int)lead, 8, lead));
		stuck.slots[1].producer = 1000 - (limit + 1);
		EXPECT_FALSE(PlanNativeRecoverySend(stuck, 0, 1000 + lead, 16, &plan, (int)frames - (int)lead, 8, lead));
	}
	// Startup hashes held real samples in canonical player order without
	// requiring the user to release controls at a KO or losing local analogs.
	for (u32 local : {1U, 2U}) for (u32 sequence : {0U, 299U, 300U, UINT32_MAX}) {
		memory.Put(INPUT_MANAGER_POINTER, manager);
		memory.Put(manager + 8, 1); memory.Put(manager + 12, 1);
		memory.Put(manager + 16, 1); memory.Put(manager + 20, local);
		DelayStartupInputs expected{};
		for (u32 slot = 0; slot < 2; ++slot) {
			const u32 base = 0x09F04000 + 0x6000 * slot, flags = 0x09F18000 + 0x200 * slot;
			memory.Put(manager + 28 + 16 * slot, base); memory.Put(manager + 32 + 16 * slot, base + 300 * 76);
			memory.Put(manager + 60 + 16 * slot, flags);
			memory.Put(manager + 96 + 4 * slot, sequence); memory.Put(manager + 88 + 4 * slot, sequence + 1);
			for (u32 sample = 0; sample < 2; ++sample) {
				const u32 tick = sequence - 1 + sample;
				memory.bytes[flags + tick % 300 - 0x08800000] = sample ? (slot + 1 == local ? 9 : 1) : 7;
				Input input{{1 + sample + slot * 2, 5, 6, 7, 8, 9}, slot};
				EXPECT_TRUE(input.ToNormalized(expected[sample][slot].data(), 76));
				auto raw = expected[sample][slot];
				if (slot + 1 == local) for (u32 b = 24; b < 72; ++b) raw[b] = (u8)(b + sample);
				EXPECT_TRUE(memory.WriteBytes(base + tick % 300 * 76, raw.data(), 76));
			}
		}
		ReadinessCut cut;
		EXPECT_TRUE(InspectReadinessWithRemoteLag("ULUS10466", 32 * 1024 * 1024,
			{READINESS_PC, manager, 1}, memory, 8, &cut));
		const auto original = memory.bytes;
		DelayStartupInputs observed{};
		EXPECT_TRUE(InspectDelayStartupInputs(cut, memory, &observed) && observed == expected);
		EXPECT_TRUE(memory.bytes == original);
		const u32 previousFlag = memory.Word(manager + 60) + (sequence - 1) % 300;
		for (u8 invalid : {0, 1, 3, 9, 0xFF}) {
			memory.bytes[previousFlag - 0x08800000] = invalid;
			EXPECT_FALSE(InspectDelayStartupInputs(cut, memory, &observed));
			EXPECT_TRUE(observed == expected);
		}
		memory.bytes = original;
		memory.Put(cut.slots[0].record + 72, 2);
		EXPECT_FALSE(InspectDelayStartupInputs(cut, memory, &observed));
		EXPECT_TRUE(observed == expected);
	}
	return true;
}

bool TestTekken6RollbackInput() {
	using namespace Tekken6Rollback;
	// Exact two-record body emitted by the game's encoder in the owned MIPS test.
	const uint8_t gameBody[] = {
		7, 2, 2, 0, 0xFE, 0xFF, 0xFF, 0xFF,
		0x40, 0x30, 0x20, 0x10, 0x41, 0x30, 0x20, 0x10,
		0x42, 0x30, 0x20, 0x10, 0x43, 0x30, 0x20, 0x10,
		0x44, 0x30, 0x20, 0x10, 0x45, 0x30, 0x20, 0x10,
		0x40, 0x31, 0x20, 0x10, 0x41, 0x31, 0x20, 0x10,
		0x42, 0x31, 0x20, 0x10, 0x43, 0x31, 0x20, 0x10,
		0x44, 0x31, 0x20, 0x10, 0x45, 0x31, 0x20, 0x10,
	};
	Batch batch;
	EXPECT_TRUE(Batch::Decode(gameBody, sizeof(gameBody), &batch));
	EXPECT_EQ_INT(batch.tag, 7);
	EXPECT_EQ_INT(batch.count, 2);
	EXPECT_TRUE(batch.sequence == 0xFFFFFFFEU);
	EXPECT_TRUE(batch.inputs[0].words[0] == 0x10203040U);
	EXPECT_TRUE(batch.inputs[1].words[5] == 0x10203145U);
	EXPECT_EQ_INT(batch.inputs[0].auxiliary, 0);
	EXPECT_EQ_INT(batch.inputs[1].auxiliary, 1);
	std::array<uint8_t, Batch::MAX_BYTES> encoded{};
	size_t written = 0;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(written == sizeof(gameBody) && memcmp(encoded.data(), gameBody, written) == 0);
	// Malformed decode/encode must not change the caller's output.
	const auto original = batch;
	EXPECT_TRUE(!Batch::Decode(gameBody, sizeof(gameBody) - 1, &batch));
	EXPECT_TRUE(batch.inputs[1] == original.inputs[1]);
	EXPECT_TRUE(!Batch::Decode(nullptr, sizeof(gameBody), &batch));
	EXPECT_TRUE(!Batch::Decode(gameBody, sizeof(gameBody), nullptr));
	encoded[1] = 9;
	EXPECT_TRUE(!Batch::Decode(encoded.data(), encoded.size(), &batch));
	batch.inputs[1].auxiliary = 2;
	const auto invalidOutput = encoded;
	EXPECT_TRUE(!batch.Encode(encoded.data(), encoded.size(), &written) && encoded == invalidOutput);
	batch = original;
	std::array<uint8_t, 76> normalized{};
	EXPECT_TRUE(batch.inputs[1].ToNormalized(normalized.data(), normalized.size()));
	Input input;
	EXPECT_TRUE(Input::FromNormalized(normalized.data(), normalized.size(), &input) && input == batch.inputs[1]);
	normalized[24] = 1;
	EXPECT_TRUE(!Input::FromNormalized(normalized.data(), normalized.size(), &input) && input == batch.inputs[1]);
	normalized[24] = 0;
	normalized[72] = 2;
	EXPECT_TRUE(!Input::FromNormalized(normalized.data(), normalized.size(), &input));
	// Preserve unknown header bits while deriving normalized auxiliary words.
	batch.unusedFlags = 0x80;
	batch.reserved = 0xFE;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	Batch decoded;
	EXPECT_TRUE(Batch::Decode(encoded.data(), written, &decoded));
	EXPECT_EQ_INT(decoded.unusedFlags, 0x80);
	EXPECT_EQ_INT(decoded.reserved, 0xFE);
	EXPECT_TRUE(decoded.inputs[1] == batch.inputs[1]);
	batch.count = 8;
	EXPECT_TRUE(!batch.Encode(encoded.data(), encoded.size(), &written));
	batch.unusedFlags = 0;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written) && written == Batch::MAX_BYTES);
	EXPECT_TRUE(!batch.Encode(encoded.data(), written - 1, &written));
	EXPECT_TRUE(Batch::Decode(encoded.data(), encoded.size(), &decoded) && decoded.count == 8);

	using Stream = RemoteInputs<16>;
	using Result = Stream::ReceiveResult;
	Stream stream;
	EXPECT_TRUE(stream.ReceiveBody(gameBody, sizeof(gameBody)) == Result::Inactive);
	EXPECT_TRUE(!stream.Reset("UCES00356", 0, 7, 4));
	EXPECT_TRUE(!stream.Reset("ULUS99999", 0, 7, 4));
	EXPECT_TRUE(!stream.Reset("ULUS10466", 0, 7, 16));
	Input press{{0x80, 0x80, 0x80, 0x400080, 0x400080, 0x400080}, 1};
	EXPECT_TRUE(stream.Reset("ULUS10466", 0xFFFFFFFEU, 7, 4, press));
	EXPECT_TRUE(stream.TakeNext(&input) && input == press.PredictHeld());
	EXPECT_TRUE(input.words[1] == 0 && input.words[3] == 0x400080 && input.auxiliary == 1);
	EXPECT_TRUE(stream.ReceiveBody(gameBody, sizeof(gameBody)) == Result::Accepted);
	EXPECT_TRUE(stream.CorrectionFrame() == 0xFFFFFFFEULL);
	EXPECT_TRUE(!stream.TakeNext(&input));
	EXPECT_TRUE(!stream.RewindAfterRestore(0xFFFFFFFFULL));
	EXPECT_TRUE(stream.RewindAfterRestore(0xFFFFFFFEULL));
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[0]);
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[1]);
	EXPECT_TRUE(stream.NextFrame() == 0x100000000ULL && stream.ConfirmedEnd() == stream.NextFrame());
	EXPECT_TRUE(stream.ReceiveBody(gameBody, sizeof(gameBody)) == Result::Duplicate);
	EXPECT_TRUE(stream.RetireBefore(0x100000000ULL));
	EXPECT_TRUE(stream.ReceiveBody(gameBody, sizeof(gameBody)) == Result::OutsideWindow);
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[1].PredictHeld());
	batch = original;
	batch.sequence = 0;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::Accepted);
	EXPECT_TRUE(stream.CorrectionFrame() == 0x100000000ULL);
	EXPECT_TRUE(stream.RewindAfterRestore(0x100000000ULL));
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[0]);
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[1]);

	// A conflicting second record cannot confirm the first record of the batch.
	EXPECT_TRUE(stream.Reset("ULUS10466", 100, 7, 2));
	batch.sequence = 101;
	batch.count = 1;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::Accepted);
	batch.sequence = 100;
	batch.count = 2;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::Conflict);
	EXPECT_TRUE(stream.ConfirmedEnd() == 100 && !stream.CorrectionFrame());
	EXPECT_TRUE(stream.TakeNext(&input) && input == Input{});
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[0]);
	EXPECT_TRUE(!stream.TakeNext(&input));
	EXPECT_TRUE(!stream.RetireBefore(101));
	EXPECT_TRUE(!stream.TakeNext(nullptr));
	batch.count = 0;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::Empty && stream.ConfirmedEnd() == 100);
	encoded[0] = 8;
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::WrongTag);
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written - 1) == Result::Malformed);
	batch.sequence = 115;
	batch.count = 2;
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::OutsideWindow);
	// Zero prediction budget waits for confirmed input; one frame allows one prediction.
	EXPECT_TRUE(stream.Reset("ULUS10466", 0, 7, 0));
	EXPECT_TRUE(!stream.TakeNext(&input));
	EXPECT_TRUE(stream.Reset("ULUS10466", 0, 7, 1));
	EXPECT_TRUE(stream.TakeNext(&input));
	EXPECT_TRUE(!stream.TakeNext(&input));
	// Repeated batches can overlap retired records, including across wire wrap.
	EXPECT_TRUE(stream.Reset("ULUS10466", 0xFFFFFFFEU, 7, 4));
	EXPECT_TRUE(stream.ReceiveBody(gameBody, sizeof(gameBody)) == Result::Accepted);
	EXPECT_TRUE(stream.TakeNext(&input) && stream.TakeNext(&input));
	EXPECT_TRUE(stream.RetireBefore(0x100000000ULL));
	batch = original;
	batch.sequence = 0xFFFFFFFFU;
	batch.count = 3;
	batch.inputs[1] = press;
	batch.inputs[2] = original.inputs[0];
	EXPECT_TRUE(batch.Encode(encoded.data(), encoded.size(), &written));
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::Accepted);
	EXPECT_TRUE(stream.TakeNext(&input) && input == press);
	EXPECT_TRUE(stream.TakeNext(&input) && input == original.inputs[0]);
	stream.Deactivate();
	EXPECT_TRUE(stream.ReceiveBody(encoded.data(), written) == Result::Inactive);
	EXPECT_TRUE(!stream.TakeNext(&input) && !stream.CorrectionFrame());
	// Actual 82-byte datagram prefix and delimiters from the read-only PC/Android
	// capture: one type-5 message containing two neutral input records.
	std::array<uint8_t, 82> datagram{};
	const uint8_t prefix[] = {0x52, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0x44, 0, 0, 0, 5, 0, 0, 0, 0x10, 0, 0, 2};
	memcpy(datagram.data(), prefix, sizeof(prefix));
	datagram[78] = 0xAF;
	datagram[79] = 0xBE;
	datagram[80] = 0xAD;
	datagram[81] = 0xDE;
	WirePacket packet;
	EXPECT_TRUE(WirePacket::Decode(datagram.data(), datagram.size(), &packet));
	EXPECT_EQ_INT(packet.count, 1);
	EXPECT_EQ_INT(packet.messages[0].type, 5);
	EXPECT_EQ_INT(packet.messages[0].flags, 16);
	EXPECT_EQ_INT(packet.messages[0].bodyOffset, 22);
	EXPECT_EQ_INT(packet.messages[0].bodyBytes, 56);
	EXPECT_TRUE(stream.ReceivePacket(datagram.data(), datagram.size()) == Result::Inactive);
	EXPECT_TRUE(stream.Reset("ULUS10466", 0, 0, 4));
	EXPECT_TRUE(stream.ReceivePacket(datagram.data(), datagram.size()) == Result::Accepted);
	EXPECT_TRUE(stream.ReceivePacket(datagram.data(), datagram.size()) == Result::Duplicate);
	EXPECT_TRUE(stream.ConfirmedEnd() == 2);
	const auto goodDatagram = datagram;
	datagram[80] = 0;
	EXPECT_TRUE(!WirePacket::Decode(datagram.data(), datagram.size(), &packet) && packet.count == 1);
	datagram = goodDatagram;
	datagram[78] = 0;
	EXPECT_TRUE(!WirePacket::Decode(datagram.data(), datagram.size(), &packet));
	datagram = goodDatagram;
	datagram[12] = 0xFF;
	EXPECT_TRUE(!WirePacket::Decode(datagram.data(), datagram.size(), &packet));
	datagram = goodDatagram;
	datagram[6] = 1;
	EXPECT_TRUE(!WirePacket::Decode(datagram.data(), datagram.size(), &packet));
	datagram = goodDatagram;
	datagram[5] = 2;
	EXPECT_TRUE(!WirePacket::Decode(datagram.data(), datagram.size(), &packet));
	EXPECT_TRUE(!WirePacket::Decode(goodDatagram.data(), goodDatagram.size() - 1, &packet));
	std::array<uint8_t, 150> combined{};
	memcpy(combined.data(), goodDatagram.data(), 12);
	WriteWord(combined.data(), (uint32_t)combined.size());
	combined[10] = 2;
	memcpy(combined.data() + 12, goodDatagram.data() + 12, 68);
	memcpy(combined.data() + 80, goodDatagram.data() + 12, 68);
	combined[148] = 0xAD;
	combined[149] = 0xDE;
	WriteWord(combined.data() + 94, 2);
	EXPECT_TRUE(WirePacket::Decode(combined.data(), combined.size(), &packet) && packet.count == 2);
	EXPECT_TRUE(stream.Reset("ULUS10466", 0, 0, 4));
	EXPECT_TRUE(stream.ReceivePacket(combined.data(), combined.size()) == Result::Accepted && stream.ConfirmedEnd() == 4);
	EXPECT_TRUE(stream.Reset("ULUS10466", 0, 0, 4));
	WriteWord(combined.data() + 94, 0);
	WriteWord(combined.data() + 98, 1);
	EXPECT_TRUE(stream.ReceivePacket(combined.data(), combined.size()) == Result::Conflict && stream.ConfirmedEnd() == 0);
	combined[91] = 9;
	EXPECT_TRUE(stream.ReceivePacket(combined.data(), combined.size()) == Result::Malformed && stream.ConfirmedEnd() == 0);
	combined[91] = 2;
	combined[84] = 1;  // An opaque non-input message must not enter the input history.
	EXPECT_TRUE(stream.ReceivePacket(combined.data(), combined.size()) == Result::Accepted && stream.ConfirmedEnd() == 2);
	return true;
}

bool TestRollbackInputHistory() {
	EXPECT_TRUE(SaveState::IsRollbackGameSupported("ULUS10466"));
	EXPECT_TRUE(SaveState::IsRollbackGameSupported("UCES00356"));
	EXPECT_TRUE(!SaveState::IsRollbackGameSupported("ULUS104660"));
	EXPECT_TRUE(!SaveState::IsRollbackGameSupported("ULUS99999"));
	EXPECT_TRUE(!SaveState::IsRollbackGameSupported(""));
	using History = RollbackInputHistory<int, 4>;
	using Result = History::ReceiveResult;
	History h;
	int value = -1;
	EXPECT_TRUE(h.Reset(100));
	EXPECT_TRUE(h.Receive(102, 2) == Result::Accepted);
	EXPECT_TRUE(h.Receive(102, 2) == Result::Duplicate);
	EXPECT_TRUE(h.Receive(102, 9) == Result::Conflict);
	EXPECT_TRUE(h.ConfirmedEnd() == 100);
	EXPECT_TRUE(h.TakeNext(0, &value));
	EXPECT_EQ_INT(value, 0);
	EXPECT_TRUE(h.TakeNext(0, &value));
	EXPECT_TRUE(h.TakeNext(0, &value));
	EXPECT_EQ_INT(value, 2);
	EXPECT_TRUE(h.Receive(101, 1) == Result::Accepted);
	EXPECT_TRUE(h.CorrectionFrame() == 101);
	EXPECT_FALSE(h.TakeNext(0, &value));
	EXPECT_FALSE(h.Rewind(102));
	EXPECT_FALSE(h.DiscardBefore(102));
	EXPECT_TRUE(h.Receive(100, 3) == Result::Accepted);
	EXPECT_TRUE(h.CorrectionFrame() == 100);
	EXPECT_TRUE(h.ConfirmedEnd() == 103);
	EXPECT_TRUE(h.Rewind(100));
	EXPECT_FALSE(h.CorrectionFrame().has_value());
	for (int expected : {3, 1, 2}) {
		EXPECT_TRUE(h.TakeNext(0, &value));
		EXPECT_EQ_INT(value, expected);
	}
	EXPECT_TRUE(h.DiscardBefore(103));
	EXPECT_TRUE(h.Receive(102, 2) == Result::OutsideWindow);
	EXPECT_TRUE(h.Receive(107, 7) == Result::OutsideWindow);
	EXPECT_TRUE(h.Receive(103, 4) == Result::Accepted);
	EXPECT_TRUE(h.TakeNext(0, &value));
	EXPECT_EQ_INT(value, 4);
	EXPECT_TRUE(h.TakeNext(5, &value));
	EXPECT_TRUE(h.Receive(104, 5) == Result::Accepted);
	EXPECT_FALSE(h.CorrectionFrame().has_value());
	EXPECT_TRUE(h.TakeNext(6, &value));
	EXPECT_TRUE(h.TakeNext(7, &value));
	EXPECT_FALSE(h.TakeNext(8, &value));
	EXPECT_FALSE(h.DiscardBefore(107));
	EXPECT_TRUE(h.DiscardBefore(105));
	EXPECT_TRUE(h.Receive(108, 8) == Result::Accepted);
	EXPECT_TRUE(h.Receive(109, 9) == Result::OutsideWindow);
	EXPECT_FALSE(h.TakeNext(0, nullptr));
	EXPECT_TRUE(h.Reset(0xFFFFFFFFULL));
	EXPECT_TRUE(h.TakeNext(8, &value));
	EXPECT_TRUE(h.NextFrame() == 0x100000000ULL);
	EXPECT_TRUE(h.Receive(0xFFFFFFFFULL, 9) == Result::Accepted);
	EXPECT_TRUE(h.CorrectionFrame() == 0xFFFFFFFFULL);
	EXPECT_FALSE(h.Reset(std::numeric_limits<uint64_t>::max()));
	EXPECT_TRUE(h.CorrectionFrame() == 0xFFFFFFFFULL);
	return true;
}

bool TestCharQueue() {
	// We use a tiny block size for testing.
	CharQueue queue = GetQueue();

	// Add 16 chars.
	queue.push_back("abcdefghijkl");
	queue.push_back("mnop");

	std::string testStr;
	queue.iterate_blocks([&](const char *buf, size_t sz) {
		testStr.append(buf, sz);
		return true;
	});
	EXPECT_EQ_STR(testStr, std::string("abcdefghijklmnop"));

	EXPECT_EQ_CHAR(queue.peek(11), 'l');
	EXPECT_EQ_CHAR(queue.peek(12), 'm');
	EXPECT_EQ_CHAR(queue.peek(15), 'p');
	EXPECT_EQ_INT(queue.block_count(), 3);  // Didn't fit in the first block, so the two pushes above should have each created one additional block.
	EXPECT_EQ_INT(queue.size(), 16);
	char dest[15];
	EXPECT_EQ_INT(queue.pop_front_bulk(dest, 4), 4);
	EXPECT_EQ_INT(queue.size(), 12);
	EXPECT_EQ_MEM(dest, "abcd", 4);
	EXPECT_EQ_INT(queue.pop_front_bulk(dest, 6), 6);
	EXPECT_EQ_INT(queue.size(), 6);
	EXPECT_EQ_MEM(dest, "efghij", 6);
	queue.push_back("qr");
	EXPECT_EQ_INT(queue.pop_front_bulk(dest, 4), 4);  // should pop off klmn
	EXPECT_EQ_MEM(dest, "klmn", 4);
	EXPECT_EQ_INT(queue.size(), 4);
	EXPECT_EQ_CHAR(queue.peek(3), 'r');
	queue.pop_front_bulk(dest, 4);
	EXPECT_EQ_MEM(dest, "opqr", 4);
	EXPECT_TRUE(queue.empty());
	queue.push_back("asdf");
	EXPECT_EQ_INT(queue.next_crlf_offset(), -1);
	queue.push_back("\r\r\n");
	EXPECT_EQ_INT(queue.next_crlf_offset(), 5);
	return true;
}

bool TestBuffer() {
	Buffer b = Buffer::Void();
	b.Append("hello");
	b.Append("world");
	std::string temp;
	b.Take(10, &temp);
	EXPECT_EQ_STR(temp, std::string("helloworld"));
	return true;
}

#if PPSSPP_ARCH(SSE2) && (defined(__GNUC__) || defined(__clang__) || defined(__INTEL_COMPILER))
[[gnu::target("sse4.1")]]
#endif
bool TestSIMD() {
#if PPSSPP_ARCH(SSE2)
	__m128i x = _mm_set_epi16(0, 0x4444, 0, 0x3333, 0, 0x2222, 0, 0x1111);
	__m128i y = _mm_packu_epi32_SSE2(x);

	uint64_t testdata[2];
	_mm_store_si128((__m128i *)testdata, y);
	EXPECT_EQ_INT(testdata[0], 0x4444333322221111);
	EXPECT_EQ_INT(testdata[1], 0);

	__m128i a = _mm_set_epi16(0, 0x4444, 0, 0x3333, 0, 0x2222, 0, 0x1111);
	__m128i b = _mm_set_epi16(0, (int16_t)0x8888, 0, 0x7777, 0, 0x6666, 0, 0x5555);
	__m128i c = _mm_packu2_epi32_SSE2(a, b);
	__m128i d = _mm_packu1_epi32_SSE2(b);

	uint64_t testdata2[4];
	_mm_store_si128((__m128i *)testdata2, c);
	_mm_store_si128((__m128i *)testdata2 + 1, d);
	EXPECT_EQ_INT(testdata2[0], 0x4444333322221111);
	EXPECT_EQ_INT(testdata2[1], 0x8888777766665555);
	EXPECT_EQ_INT(testdata2[2], 0x8888777766665555);
	EXPECT_EQ_INT(testdata2[2], 0x8888777766665555);
#endif

	const int testval[2][4] = {
		{ 0x1000, 0x2000, 0x3000, 0x7000 },
		{ -0x1000, -0x2000, -0x3000, -0x7000 }
	};

	for (int i = 0; i < 2; i++) {
		Vec4S32 s = Vec4S32::Load(testval[i]);
		Vec4S32 square = s * s;
		Vec4S32 square16 = s.Mul16(s);
		EXPECT_EQ_INT(square[0], square16[0]);
		EXPECT_EQ_INT(square[1], square16[1]);
		EXPECT_EQ_INT(square[2], square16[2]);
		EXPECT_EQ_INT(square[3], square16[3]);
	}
	return true;
}

bool TestVolumeFunc() {
	for (int i = 0; i <= 20; i++) {
		float mul = Volume10ToMultiplier(i);

		int vol100 = MultiplierToVolume100(mul);
		float mul2 = Volume100ToMultiplier(vol100);

		bool smaller = (fabsf(mul2 - mul) < 0.02f);
		EXPECT_TRUE(smaller);
		// printf("%d -> %f -> %d -> %f\n", i, mul, vol100, mul2);
	}
	return true;
}

bool TestLinAlg() {
	static const float m1[16] = {
		1, 2, 3, 4,
		5, 6, 7, 8,
		9, 10, 11, 12,
		13, 14, 15, 16
	};
	static const float m2[16] = {
		56, 0, 24, 2,
		0.5f, 35, 2, 4,
		1, 6, 1, 2,
		4, 0, -1, -4
	};
	static const float correct[16] = {
		298.f, 380.f, 462.f, 544.f,
		245.5f, 287.f, 328.5f, 370.f,
		66.f, 76.f, 86.f, 96.f,
		-57.f, -58.f, -59.f, -60.f,
	};

	float d[16]{};

	fast_matrix_mul_4x4(d, m1, m2);

	for (int i = 0; i < 16; i += 4) {
		// printf("%0.2f, %0.2f, %0.2f, %0.2f,\n", d[i], d[i + 1], d[i + 2], d[i + 3]);
	}

	for (int i = 0; i < 16; i++) {
		EXPECT_EQ_FLOAT(d[i], correct[i]);
	}


	// OK, now test 4x3 multiplication.
	float a4x4[16];
	float b4x4[16];

	ConvertMatrix4x3To4x4(a4x4, m1);
	ConvertMatrix4x3To4x4(b4x4, m1);
	Matrix4ByMatrix4(d, a4x4, b4x4);

	for (int i = 0; i < 16; i += 4) {
		// printf("%0.2f, %0.2f, %0.2f, %0.2f,\n", d[i], d[i + 1], d[i + 2], d[i + 3]);
	}

	static const float correct4x4[16] = {
		30.00, 36.00, 42.00, 0.00,
		66.00, 81.00, 96.00, 0.00,
		102.00, 126.00, 150.00, 0.00,
		148.00, 182.00, 216.00, 1.00,
	};

	for (int i = 0; i < 16; i++) {
		EXPECT_EQ_FLOAT(d[i], correct4x4[i]);
	}

	ConvertMatrix4x3To4x4Transposed(b4x4, m1);
	Matrix4ByMatrix4(d, a4x4, b4x4);

	static const float correct4x4transposed[16] = {
		14.00, 32.00, 50.00, 68.00,
		32.00, 77.00, 122.00, 167.00,
		50.00, 122.00, 194.00, 266.00,
		68.00, 167.00, 266.00, 366.00,
	};

	for (int i = 0; i < 16; i++) {
		EXPECT_EQ_FLOAT(d[i], correct4x4transposed[i]);
	}
	// TODO: Add direct 4x3 x 4x3 multiplication
	return true;
}

bool TestSplitSearch() {
	std::string part1 = "The quick brown fox jumps";
	std::string part2 = " over the lazy dog.";

	size_t offset = SplitSearch("jumps over", part1, part2);
	EXPECT_EQ_INT(offset, 20);
	offset = SplitSearch("quick", part1, part2);
	EXPECT_EQ_INT(offset, 4);
	offset = SplitSearch(" over", part1, part2);
	EXPECT_EQ_INT(offset, 25);
	offset = SplitSearch("fox jumps", part1, part2);
	EXPECT_EQ_INT(offset, 16);
	offset = SplitSearch("dog.", part1, part2);
	EXPECT_EQ_INT(offset, 40);
	return true;
}

bool TestFriendlyPath() {
	Path path("/home/user/PPSSPP/games/My Game (USA)/EBOOT.PBP");
	Path baseDir("/home/user/PPSSPP/games/");
	std::string friendlyPath = GetFriendlyPath(path, baseDir, "ms:/");
	EXPECT_EQ_STR(friendlyPath, std::string("ms:/My Game (USA)/EBOOT.PBP"));
	return true;
}

bool TestSasReverbRollback() {
	const int oldVolume = g_Config.iReverbVolume;
	struct RestoreVolume { int value; ~RestoreVolume() { g_Config.iReverbVolume = value; } } restoreVolume{oldVolume};
	g_Config.iReverbVolume = 100;
	for (int preset : {0, 6, 7, 8}) {
		SasReverb reverb;
		reverb.SetPreset(preset);
		reverb.SetParams(23, 96);
		std::vector<int16_t> input(512), output(1024), expected;
		for (int i = 0; i < 256; ++i) {
			for (size_t j = 0; j < input.size(); ++j)
				input[j] = (int16_t)(((j * 139 + i * 997) % 20001) - 10000);
			reverb.ProcessReverb(output.data(), input.data(), 256, 32767, 32767);
		}
		const auto state = reverb.CaptureRollbackState();
		std::fill(input.begin(), input.end(), 0);
		for (int i = 0; i < 12; ++i) {
			reverb.ProcessReverb(output.data(), input.data(), 256, 32767, 32767);
			expected.insert(expected.end(), output.begin(), output.end());
		}
		EXPECT_TRUE(std::any_of(expected.begin(), expected.end(), [](int16_t sample) { return sample != 0; }));
		reverb.SetPreset(preset);  // Ordinary restore clears the tail: rollback must recover it.
		EXPECT_TRUE(reverb.RestoreRollbackState(state));
		for (int i = 0; i < 12; ++i) {
			reverb.ProcessReverb(output.data(), input.data(), 256, 32767, 32767);
			EXPECT_TRUE(std::equal(output.begin(), output.end(), expected.begin() + i * output.size()));
		}
		const auto beforeInvalid = reverb.CaptureRollbackState();
		auto invalid = state;
		invalid.position = -1;
		EXPECT_FALSE(reverb.RestoreRollbackState(invalid));
		invalid = state;
		invalid.workspace.pop_back();
		EXPECT_FALSE(reverb.RestoreRollbackState(invalid));
		const auto afterInvalid = reverb.CaptureRollbackState();
		EXPECT_TRUE(beforeInvalid.workspace == afterInvalid.workspace);
		EXPECT_EQ_INT(beforeInvalid.position, afterInvalid.position);
	}
	SasReverb disabled;
	const auto off = disabled.CaptureRollbackState();
	EXPECT_TRUE(off.workspace.empty());
	EXPECT_TRUE(disabled.RestoreRollbackState(off));
	return true;
}

bool TestCmdLine() {
	{
		const char *argv[] = {
			"ppsspp",
			"--fullscreen",
			"--graphics=d3d11",
			"--pause-menu-exit",
			"My_Game.iso"
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Application);
		EXPECT_TRUE(options.fullscreen.value_or(false));
		if (options.bootFilenames.empty()) {
			EXPECT_TRUE(false);
			return false;
		}
		EXPECT_EQ_STR(options.bootFilenames[0], std::string("My_Game.iso"));
		EXPECT_TRUE(options.gpuBackend.has_value());
		EXPECT_EQ_INT((int)options.gpuBackend.value_or((GPUBackend)-1), (int)GPUBackend::DIRECT3D11);
		EXPECT_TRUE(options.pauseMenuExit.value_or(false));
	}
	// The timeouts are headless-only (only headless/Headless.cpp reads them), so they must be
	// parsed in Headless mode. --timeout is the old name for --timeout-wall and sets the same
	// field; --timeout-wall must not be swallowed by it, which is the interesting case since one
	// name is a prefix of the other.
	{
		const char *argv[] = {
			"ppsspp",
			"--timeout=3",
			"My_Game.iso"
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Headless);
		EXPECT_EQ_INT(options.timeoutWall.value_or(0), 3);
		EXPECT_FALSE(options.timeoutEmulated.has_value());
		EXPECT_FALSE(options.realtime.value_or(false));
	}
	{
		const char *argv[] = {
			"ppsspp",
			"--timeout-wall=4",
			"--timeout-emulated=5",
			"My_Game.iso"
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv, CmdLineMode::Headless);
		EXPECT_EQ_INT(options.timeoutWall.value_or(0), 4);
		EXPECT_EQ_INT(options.timeoutEmulated.value_or(0), 5);
	}
	{
		const char *argv[] = {"ppsspp", "--realtime", "--pdp-replay-probe=probe.json", "--pdp-ggpo-probe=ggpo.json", "--pdp-ggpo-live-controller-probe=controller.json", "My_Game.iso"};
		CommandLineOptions options;
		EXPECT_EQ_INT((int)options.Parse(ARRAY_SIZE(argv), argv, CmdLineMode::Headless), (int)CommandLineParseResult::Continue);
		EXPECT_TRUE(options.realtime.value_or(false));
		EXPECT_EQ_STR(options.pdpReplayProbe.value_or(""), std::string("probe.json"));
		EXPECT_EQ_STR(options.pdpGgpoProbe.value_or(""), std::string("ggpo.json"));
		EXPECT_EQ_STR(options.pdpGgpoLiveControllerProbe.value_or(""), std::string("controller.json"));
	}
	// The core experiment is an explicit launch option on both entry points.
	for (CmdLineMode mode : {CmdLineMode::Application, CmdLineMode::Headless}) {
		CommandLineOptions defaults;
		EXPECT_FALSE(defaults.tekken6RollbackCoreProbe.has_value());
		EXPECT_FALSE(defaults.tekken6RollbackAuditOnly.value_or(false));
		EXPECT_FALSE(defaults.tekken6RollbackAuditReset.value_or(false));
		EXPECT_FALSE(defaults.tekken6RollbackCoreFrames.has_value());
		EXPECT_FALSE(defaults.tekken6RollbackCoreStart.has_value());
		EXPECT_FALSE(defaults.tekken6RollbackOneFrame.has_value());
		EXPECT_FALSE(defaults.tekken6RollbackTerminalProbe.value_or(false));
		EXPECT_FALSE(defaults.tekken6RollbackRoundDrainProbe.value_or(false));
		const char *drain[] = {"ppsspp", "--tekken6-rollback-round-drain-probe"};
		CommandLineOptions drainOptions;
		EXPECT_EQ_INT((int)drainOptions.Parse(ARRAY_SIZE(drain), drain, mode), (int)CommandLineParseResult::Continue);
		EXPECT_TRUE(drainOptions.tekken6RollbackRoundDrainProbe.value_or(false));
		EXPECT_FALSE(defaults.tekken6RollbackRoundRetireProbe.value_or(false));
		const char *retire[] = {"ppsspp", "--tekken6-rollback-round-retire-probe"};
		CommandLineOptions retireOptions;
		EXPECT_EQ_INT((int)retireOptions.Parse(ARRAY_SIZE(retire), retire, mode), (int)CommandLineParseResult::Continue);
		EXPECT_TRUE(retireOptions.tekken6RollbackRoundRetireProbe.value_or(false));
		EXPECT_FALSE(defaults.tekken6RollbackRoundResumeProbe.value_or(false));
		const char *resume[] = {"ppsspp", "--tekken6-rollback-round-resume-probe"};
		CommandLineOptions resumeOptions;
		EXPECT_EQ_INT((int)resumeOptions.Parse(ARRAY_SIZE(resume), resume, mode), (int)CommandLineParseResult::Continue);
		EXPECT_TRUE(resumeOptions.tekken6RollbackRoundResumeProbe.value_or(false));
		const char *terminal[] = {"ppsspp", "--tekken6-rollback-core-probe=terminal.json", "--tekken6-rollback-terminal-probe"};
		CommandLineOptions terminalOptions;
		EXPECT_TRUE(terminalOptions.Parse(ARRAY_SIZE(terminal), terminal, mode) == CommandLineParseResult::Continue);
		EXPECT_TRUE(terminalOptions.tekken6RollbackTerminalProbe.value_or(false));
		const char *orphanTerminal[] = {"ppsspp", "--tekken6-rollback-terminal-probe"};
		CommandLineOptions orphanTerminalOptions;
		EXPECT_TRUE(orphanTerminalOptions.Parse(ARRAY_SIZE(orphanTerminal), orphanTerminal, mode) == CommandLineParseResult::Error);
		const char *auditTerminal[] = {"ppsspp", "--tekken6-rollback-core-probe=terminal.json", "--tekken6-rollback-terminal-probe", "--tekken6-rollback-audit-only"};
		CommandLineOptions auditTerminalOptions;
		EXPECT_TRUE(auditTerminalOptions.Parse(ARRAY_SIZE(auditTerminal), auditTerminal, mode) == CommandLineParseResult::Error);
		for (const char *count : {"600", "3000", "3600"}) {
			const std::string option = std::string("--tekken6-rollback-core-frames=") + count;
			const char *args[] = {"ppsspp", "--tekken6-rollback-core-probe=bounded.json", option.c_str()};
			CommandLineOptions bounded;
			EXPECT_TRUE(bounded.Parse(ARRAY_SIZE(args), args, mode) == CommandLineParseResult::Continue);
			EXPECT_EQ_INT(bounded.tekken6RollbackCoreFrames.value_or(0), atoi(count));
		}
		for (const char *count : {"-1", "0", "599", "3601"}) {
			const std::string option = std::string("--tekken6-rollback-core-frames=") + count;
			const char *args[] = {"ppsspp", "--tekken6-rollback-core-probe=bounded.json", option.c_str()};
			CommandLineOptions bounded;
			EXPECT_TRUE(bounded.Parse(ARRAY_SIZE(args), args, mode) == CommandLineParseResult::Error);
		}
		const char *orphanFrames[] = {"ppsspp", "--tekken6-rollback-core-frames=600"};
		CommandLineOptions orphanFramesOptions;
		EXPECT_TRUE(orphanFramesOptions.Parse(ARRAY_SIZE(orphanFrames), orphanFrames, mode) == CommandLineParseResult::Error);
		for (const char *start : {"240", "600", "1200"}) {
			const std::string option = std::string("--tekken6-rollback-core-start=") + start;
			const char *args[] = {"ppsspp", "--tekken6-rollback-core-probe=planned.json", option.c_str()};
			CommandLineOptions planned;
			EXPECT_TRUE(planned.Parse(ARRAY_SIZE(args), args, mode) == CommandLineParseResult::Continue);
			EXPECT_EQ_INT(planned.tekken6RollbackCoreStart.value_or(0), atoi(start));
		}
		for (const char *start : {"-1", "0", "239", "1201"}) {
			const std::string option = std::string("--tekken6-rollback-core-start=") + start;
			const char *args[] = {"ppsspp", "--tekken6-rollback-core-probe=planned.json", option.c_str()};
			CommandLineOptions planned;
			EXPECT_TRUE(planned.Parse(ARRAY_SIZE(args), args, mode) == CommandLineParseResult::Error);
		}
		const char *orphanStart[] = {"ppsspp", "--tekken6-rollback-core-start=600"};
		CommandLineOptions orphanStartOptions;
		EXPECT_TRUE(orphanStartOptions.Parse(ARRAY_SIZE(orphanStart), orphanStart, mode) == CommandLineParseResult::Error);
		const char *auditStart[] = {"ppsspp", "--tekken6-rollback-core-probe=planned.json", "--tekken6-rollback-core-start=600", "--tekken6-rollback-audit-only"};
		CommandLineOptions auditStartOptions;
		EXPECT_TRUE(auditStartOptions.Parse(ARRAY_SIZE(auditStart), auditStart, mode) == CommandLineParseResult::Error);
		const char *oneFrame[] = {"ppsspp", "--tekken6-rollback-core-probe=owned.json", "--tekken6-rollback-core-start=600",
			"--tekken6-rollback-one-frame=0123456789abcdef0123456789abcd01:C:\\Owned Pair\\peer.port"};
		CommandLineOptions oneFrameOptions;
		EXPECT_TRUE(oneFrameOptions.Parse(ARRAY_SIZE(oneFrame), oneFrame, mode) == CommandLineParseResult::Continue);
		EXPECT_TRUE(oneFrameOptions.tekken6RollbackOneFrame.has_value());
		const char *unplannedDelay[] = {"ppsspp", "--tekken6-rollback-core-probe=owned.json", oneFrame[3]};
		CommandLineOptions unplannedDelayOptions;
		EXPECT_TRUE(unplannedDelayOptions.Parse(ARRAY_SIZE(unplannedDelay), unplannedDelay, mode) == CommandLineParseResult::Error);
		const char *invalidDelay[] = {"ppsspp", "--tekken6-rollback-core-probe=owned.json", "--tekken6-rollback-core-start=600",
			"--tekken6-rollback-one-frame=00000000000000000000000000000000:peer.port"};
		CommandLineOptions invalidDelayOptions;
		EXPECT_TRUE(invalidDelayOptions.Parse(ARRAY_SIZE(invalidDelay), invalidDelay, mode) == CommandLineParseResult::Error);
		const char *auditFrames[] = {"ppsspp", "--tekken6-rollback-core-probe=bounded.json", "--tekken6-rollback-core-frames=600", "--tekken6-rollback-audit-only"};
		CommandLineOptions auditFramesOptions;
		EXPECT_TRUE(auditFramesOptions.Parse(ARRAY_SIZE(auditFrames), auditFrames, mode) == CommandLineParseResult::Error);
		const char *argv[] = {"ppsspp", "--tekken6-rollback-core-probe=core.json", "My_Game.iso"};
		CommandLineOptions options;
		EXPECT_EQ_INT((int)options.Parse(ARRAY_SIZE(argv), argv, mode), (int)CommandLineParseResult::Continue);
		EXPECT_EQ_STR(options.tekken6RollbackCoreProbe.value_or(""), std::string("core.json"));
		const char *observe[] = {"ppsspp", "--tekken6-rollback-core-probe=baseline.json", "--tekken6-rollback-audit-only"};
		CommandLineOptions baseline;
		EXPECT_EQ_INT((int)baseline.Parse(ARRAY_SIZE(observe), observe, mode), (int)CommandLineParseResult::Continue);
		EXPECT_TRUE(baseline.tekken6RollbackAuditOnly.value_or(false));
		const char *reset[] = {"ppsspp", "--tekken6-rollback-core-probe=reset.json", "--tekken6-rollback-audit-only", "--tekken6-rollback-audit-reset"};
		CommandLineOptions resetOptions;
		EXPECT_EQ_INT((int)resetOptions.Parse(ARRAY_SIZE(reset), reset, mode), (int)CommandLineParseResult::Continue);
		EXPECT_TRUE(resetOptions.tekken6RollbackAuditReset.value_or(false));
		const char *noBaseline[] = {"ppsspp", "--tekken6-rollback-core-probe=reset.json", "--tekken6-rollback-audit-reset"};
		CommandLineOptions noBaselineOptions;
		EXPECT_EQ_INT((int)noBaselineOptions.Parse(ARRAY_SIZE(noBaseline), noBaseline, mode), (int)CommandLineParseResult::Error);
		const char *resetOrphan[] = {"ppsspp", "--tekken6-rollback-audit-reset"};
		CommandLineOptions resetOrphanOptions;
		EXPECT_EQ_INT((int)resetOrphanOptions.Parse(ARRAY_SIZE(resetOrphan), resetOrphan, mode), (int)CommandLineParseResult::Error);
		const char *orphan[] = {"ppsspp", "--tekken6-rollback-audit-only"};
		CommandLineOptions orphanOptions;
		EXPECT_EQ_INT((int)orphanOptions.Parse(ARRAY_SIZE(orphan), orphan, mode), (int)CommandLineParseResult::Error);
	}
	{
		const char *argv[] = {"ppsspp", "--tekken6-rollback-core-probe=core.json", "--pdp-ggpo-continuous-probe=other.json"};
		CommandLineOptions options;
		EXPECT_EQ_INT((int)options.Parse(ARRAY_SIZE(argv), argv, CmdLineMode::Headless), (int)CommandLineParseResult::Error);
	}
	// Test GL version override
	{
		const char *argv[] = {
			"ppsspp",
			"--graphics=gles3.3",
		};
		int argc = ARRAY_SIZE(argv);
		CommandLineOptions options;
		options.Parse(argc, argv);
		EXPECT_EQ_INT(options.force_gl_version, 33);
	}
	return true;
}

// Check that RTTI is working.
bool TestLang() {
	struct Base { virtual ~Base() = default; };
	struct Derived : Base {};

	Base* b = new Derived;
	bool equals = typeid(*b) == typeid(Derived);
	EXPECT_TRUE(equals);
	return true;
}

typedef bool (*TestFunc)();
struct TestItem {
	const char *name;
	TestFunc func;
};

static std::vector<uint8_t> ReadWholeFile(const std::string &path) {
	std::vector<uint8_t> data;
	FILE *f = fopen(path.c_str(), "rb");
	if (!f)
		return data;
	uint8_t buf[4096];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		data.insert(data.end(), buf, buf + n);
	fclose(f);
	return data;
}

static size_t FindTag(const std::vector<uint8_t> &d, const char *tag, size_t from = 0) {
	for (size_t i = from; i + 4 <= d.size(); ++i) {
		if (memcmp(&d[i], tag, 4) == 0)
			return i;
	}
	return std::string::npos;
}

static uint32_t BE32(const std::vector<uint8_t> &d, size_t pos) {
	return ((uint32_t)d[pos] << 24) | ((uint32_t)d[pos + 1] << 16) | ((uint32_t)d[pos + 2] << 8) | d[pos + 3];
}

// Rollback audio splice: the queued sound blends into the corrected sound
// instead of jumping (the pop players heard on every rollback).
bool TestRollbackCPUThreadHandover() {
	// v1.0.4 (Samsung A52s crash, 2026-11-10 17:51): Android starts a new CPU/
	// render thread whenever the app returns from the background. A rollback
	// history created before that could no longer be closed ("Cannot close
	// controller history ..."), the failed session kept it open and the game
	// exit crashed. The thread that took over the CPU may close it; any other
	// thread still may not.
	EXPECT_FALSE(Memory::IsActive());
	struct Environment {
		MIPSState *mips = currentMIPS;
		CoreState state = coreState;
		CPUCore cpu = PSP_CoreParameter().cpuCore;
		u32 memorySize = Memory::g_MemorySize;
		bool memory = false, timing = false, hle = false, controls = false;
		~Environment() {
			if (controls) __CtrlShutdown();
			if (hle) HLEShutdown();
			if (timing) CoreTiming::Shutdown();
			if (memory) { mipsr4k.Shutdown(); Memory::Shutdown(); }
			currentMIPS = mips;
			coreState = state;
			PSP_CoreParameter().cpuCore = cpu;
			Memory::g_MemorySize = memorySize;
			Core_ProcessCPUQueue();  // The test thread owns the CPU again.
		}
	} environment;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	environment.memory = Memory::Init(Memory::MemMapSetupFlags::Default);
	EXPECT_TRUE(environment.memory);
	PSP_CoreParameter().cpuCore = CPUCore::INTERPRETER;
	mipsr4k.Reset();
	CoreTiming::Init(currentMIPS); environment.timing = true;
	HLEInit(); environment.hle = true;
	__CtrlInit(); environment.controls = true;

	CtrlRollbackHistoryPtr history;
	std::string startError;
	bool started = false;
	std::thread first([&] {
		Core_ProcessCPUQueue();  // The CPU thread before the app went to the background.
		started = __CtrlStartRollbackHistory(&history, &startError);
	});
	first.join();
	EXPECT_TRUE(started && history);

	// A thread that never took over the CPU is still refused, with its own reason.
	std::string outsiderError;
	bool outsiderClosed = true;
	std::thread outsider([&] { outsiderClosed = __CtrlEndRollbackHistory(history, &outsiderError); });
	outsider.join();
	EXPECT_FALSE(outsiderClosed);
	EXPECT_TRUE(outsiderError == "Controller history belongs to another CPU thread");

	// The replacement CPU thread (back from the background) closes it.
	std::string resumedError;
	bool statsVisible = false, resumedClosed = false, closedTwice = true;
	std::thread resumed([&] {
		Core_ProcessCPUQueue();
		statsVisible = !__CtrlGetRollbackStats(history).failed;  // {} (failed) for a foreign thread.
		resumedClosed = __CtrlEndRollbackHistory(history, &resumedError);
		std::string again;
		closedTwice = __CtrlEndRollbackHistory(history, &again);
	});
	resumed.join();
	EXPECT_TRUE(statsVisible);
	EXPECT_TRUE(resumedClosed);
	EXPECT_FALSE(closedTwice);
	// The outsider's stats view stays empty too.
	bool outsiderSees = true;
	std::thread late([&] { outsiderSees = !__CtrlGetRollbackStats(history).failed; });
	late.join();
	EXPECT_FALSE(outsiderSees);
	return true;
}

bool TestRollbackFastCores() {
	using RollbackFastCores::Pick;
	EXPECT_TRUE(Pick({572, 572, 572, 572, 1024, 1024, 1024, 1024}) == 0xF0);  // Vivo V2036
	EXPECT_TRUE(Pick({414, 414, 414, 414, 900, 900, 900, 1024}) == 0xF0);     // One faster core on top.
	EXPECT_TRUE(Pick({250, 250, 250, 250, 780, 780, 780, 1024}) == 0xF0);
	EXPECT_TRUE(Pick({1024, 1024, 400, 400, 400, 400, 400, 400}) == 0x03);
	EXPECT_TRUE(Pick({400, 400, 400, 400, 400, 400, 400, 1024}) == 0);        // One fast core: leave it.
	EXPECT_TRUE(Pick({1024, 1024, 1024, 1024, 1024, 1024, 1024, 1024}) == 0);
	EXPECT_TRUE(Pick({1500000, 1500000, 1500000, 1500000, 2000000, 2000000, 2000000, 2000000}) == 0);  // Too alike.
	EXPECT_TRUE(Pick({}) == 0 && Pick({0, 1024, 1024}) == 0);
	return true;
}

bool TestRollbackFreezeSide() {
	using Probe = Tekken6Rollback::FreezeLinkProbe;
	using Side = Probe::Side;
	// One stop of `stopMs`, polled every 10 ms, 52 ms ping. The server confirms
	// `oneWay`-old data unless the link is down between downFrom and downTo.
	auto tcp = [](int stopMs, int downFrom, int downTo, int pollStall, bool answers) {
		Probe probe;
		probe.Start(100.0);
		uint64_t acked = 5000;
		uint32_t inflight = 408;  // Three inputs were on their way.
		for (int ms = 0; ms <= stopMs; ms += 10) {
			if (ms > 0 && ms < pollStall) continue;
			if (answers && ms >= 30 && !(ms >= downFrom && ms < downTo) && inflight) { acked += inflight; inflight = 0; }
			probe.Poll(100.0 + ms / 1000.0, true, acked, inflight, -1);
		}
		return probe.Judge(100.0 + stopMs / 1000.0, 52.0);
	};
	for (int stop : {110, 250, 420, 700, 1500}) {
		EXPECT_TRUE(tcp(stop, 0, 0, 0, true) == Side::OTHER_SIDE);
		EXPECT_TRUE(tcp(stop, 0, stop - 5, 0, true) == Side::THIS_LINK);
		EXPECT_TRUE(tcp(stop, 0, 0, 0, false) == Side::THIS_LINK);
		EXPECT_TRUE(tcp(stop, 0, 0, stop * 3 / 4, true) == Side::THIS_DEVICE);
	}
	// A reconnect starts its count again: no confirmation by itself.
	{
		Probe probe;
		probe.Start(10.0);
		probe.Poll(10.0, true, 90000, 300, -1);
		probe.Poll(10.1, true, 90000, 300, -1);
		probe.Poll(10.2, true, 28, 0, -1);
		EXPECT_EQ_INT((int)probe.Confirms(), 0);
		EXPECT_EQ_INT((int)probe.UnconfirmedMs(), 100);
	}
	// UDP relay: a ping answer every 500 ms. Short stops stay unknown.
	auto udp = [](int stopMs, bool serverAlive) {
		Probe probe;
		probe.Start(50.0);
		for (int ms = 0; ms <= stopMs; ms += 10)
			probe.Poll(50.0 + ms / 1000.0, false, 0, 0, serverAlive ? (ms + 200) % 500 : ms + 20);
		return probe.Judge(50.0 + stopMs / 1000.0, 167.0);
	};
	EXPECT_TRUE(udp(1200, true) == Side::OTHER_SIDE);
	EXPECT_TRUE(udp(1200, false) == Side::THIS_LINK);
	EXPECT_TRUE(udp(150, false) == Side::UNKNOWN);
	Probe none;
	none.Start(1.0);
	for (int i = 1; i <= 30; ++i) none.Poll(1.0 + i * 0.01, false, 0, 0, -1);
	EXPECT_TRUE(none.Judge(1.3, 50.0) == Side::UNKNOWN);  // Direct UDP: no server to ask.
	return true;
}

bool TestRollbackSpikeTimeline() {
	// v1.0.5 network spike tests: one row per host second, gaps kept.
	using Log = Tekken6Rollback::PerformanceEventLog;
	Log log;
	const uint64_t t0 = 1000ULL * 1000000ULL;
	log.Record(Log::CAPTURE, t0 + 100, 1, 0, 0, 900);
	log.NoteLiveFrame(t0 + 150);
	log.Record(Log::CAPTURE, t0 + 200, 2, 1, 0, 800);
	log.Record(Log::CORRECTION_END, t0 + 300, 2, 3, 0, 20000);
	log.Record(Log::CORRECTION_END, t0 + 400, 3, 5, 0, 30000);
	log.Record(Log::PREDICTION_WAIT, t0 + 500, 3, 1, 1, 150000);
	log.NoteSample(t0 + 600, 59.5, 60.0, 312.4, 40.2, 250);
	log.NoteLiveFrame(t0 + 3 * 1000000ULL);  // two empty seconds between
	const auto &timeline = log.Timeline();
	EXPECT_EQ_INT((int)timeline.Size(), 4);
	const auto &s0 = timeline.Index(0);
	EXPECT_TRUE(s0.second == 1000 && s0.liveFrames == 1 && s0.captureUs == 1700);
	EXPECT_TRUE(s0.corrections == 2 && s0.maxDepth == 5 && s0.correctionUs == 50000 && s0.maxCorrectionUs == 30000);
	EXPECT_TRUE(s0.waits == 1 && s0.waitUs == 150000 && s0.maxWaitUs == 150000);
	EXPECT_TRUE(s0.fps100 == 5950 && s0.vps100 == 6000 && s0.rttMs == 312 && s0.jitterMs == 40 && s0.simDelayMs == 250);
	EXPECT_TRUE(timeline.Index(1).second == 1001 && timeline.Index(1).liveFrames == 0);
	EXPECT_TRUE(timeline.Index(3).second == 1003 && timeline.Index(3).liveFrames == 1);
	// A jump longer than the ring keeps only the newest seconds.
	log.NoteLiveFrame(t0 + 1000ULL * 1000000ULL);
	log.NotePace(t0 + 1000ULL * 1000000ULL, 1.15);
	log.NotePace(t0 + 1000ULL * 1000000ULL, 1.05);
	EXPECT_EQ_INT((int)timeline.Size(), (int)Tekken6Rollback::SpikeTimeline::Capacity);
	EXPECT_TRUE(timeline.Index(timeline.Size() - 1).second == 2000 && timeline.Index(timeline.Size() - 1).liveFrames == 1 &&
		timeline.Index(timeline.Size() - 1).maxPace1000 == 1150);
	EXPECT_TRUE(timeline.Index(0).second == 2000 - Tekken6Rollback::SpikeTimeline::Capacity + 1);
	return true;
}

// Fake protection: records calls and never touches memory.
static std::vector<std::tuple<uintptr_t, size_t, bool>> g_trackerProtectCalls;
static bool TrackerFakeProtect(void *address, size_t bytes, bool writable) {
	g_trackerProtectCalls.emplace_back((uintptr_t)address, bytes, writable);
	return true;
}
static RollbackWriteTracker::Tracker *g_faultTestTracker = nullptr;
static bool TrackerTestFaultHandler(uintptr_t address, void *) {
	return g_faultTestTracker && g_faultTestTracker->OnFault(address);
}
static bool TrackerRealProtect(void *address, size_t bytes, bool writable) {
	return ProtectMemoryPages(address, bytes, writable ? (MEM_PROT_READ | MEM_PROT_WRITE) : MEM_PROT_READ);
}

// v1.0.7 (2026-12-21): VRAM is tracked by a second Tracker with eight mirror
// views (dirtyViewMask_ is 8 bits). A write through any mirror marks only its
// block; kernel writes are opened ahead (PrepareHostWrite); a nine-view
// attach is refused.
// v1.0.7 (2026-12-21) hot-block pinning: a block written in 4 intervals in a
// row stays writable (no more faults) and counts as changed in every interval;
// after 256 intervals every pin is dropped, the block is marked written in the
// new interval and protected again.
bool TestRollbackPinnedBlocks() {
	using namespace RollbackWriteTracker;
	constexpr size_t BYTES = 64 * 1024, PAGE = 16 * 1024;
	static std::vector<uint8_t> memory(2 * BYTES + PAGE);
	uint8_t *base = (uint8_t *)(((uintptr_t)memory.data() + PAGE - 1) & ~(uintptr_t)(PAGE - 1));
	const uint8_t *views[2] = {base, base + BYTES};
	auto protect = [](void *, size_t, bool) { return true; };
	Tracker tracker;
	EXPECT_TRUE(tracker.Attach(views, 2, BYTES, PAGE, protect));
	uint32_t g = tracker.BeginInterval();
	for (int i = 0; i < 4; ++i) {
		EXPECT_TRUE(tracker.OnFault((uintptr_t)views[1] + 2 * PAGE));  // block 2, every interval
		g = tracker.BeginInterval();
	}
	EXPECT_TRUE(tracker.PinnedBlocks() == 1 && tracker.Pins() == 1);
	const uint32_t pinnedAt = g;
	// Pinned: always changed, even for checkpoints taken after the last write.
	for (int i = 0; i < 10; ++i) g = tracker.BeginInterval();
	EXPECT_TRUE(tracker.Changed(2, g) && tracker.Changed(2, pinnedAt) && !tracker.Changed(1, 1));
	tracker.PrepareHostWrite(views[0] + 2 * PAGE, 8);  // already open: not counted as a new open
	EXPECT_TRUE(tracker.Prepares() == 0);
	// Unpin after 256 intervals: marked in that interval, then tracked normally.
	uint32_t unpinnedAt = 0;
	for (int i = 0; i < 300 && !unpinnedAt; ++i) {
		g = tracker.BeginInterval();
		if (!tracker.PinnedBlocks()) unpinnedAt = g;
	}
	EXPECT_TRUE(unpinnedAt != 0);
	EXPECT_TRUE(tracker.Changed(2, unpinnedAt) && !tracker.Changed(2, unpinnedAt + 1));
	g = tracker.BeginInterval();
	EXPECT_FALSE(tracker.Changed(2, g));
	EXPECT_TRUE(tracker.OnFault((uintptr_t)views[0] + 2 * PAGE));  // faults again once protected
	EXPECT_TRUE(tracker.Changed(2, g));
	tracker.Detach();
	return true;
}

bool TestRollbackVramTracker() {
	using namespace RollbackWriteTracker;
	constexpr size_t BYTES = 64 * 1024, PAGE = 16 * 1024;
	static std::vector<uint8_t> memory(9 * BYTES + PAGE);
	uint8_t *base = (uint8_t *)(((uintptr_t)memory.data() + PAGE - 1) & ~(uintptr_t)(PAGE - 1));
	const uint8_t *views[9];
	for (int i = 0; i < 9; ++i) views[i] = base + i * BYTES;
	static int protects = 0;
	auto protect = [](void *, size_t, bool) { ++protects; return true; };
	Tracker tracker;
	EXPECT_FALSE(tracker.Attach(views, 9, BYTES, PAGE, protect));
	EXPECT_TRUE(tracker.Attach(views, 8, BYTES, PAGE, protect));
	EXPECT_FALSE(tracker.OnFault((uintptr_t)views[0]));  // not armed before the first interval
	const uint32_t g1 = tracker.BeginInterval();
	EXPECT_TRUE(g1 == 1);
	EXPECT_TRUE(tracker.OnFault((uintptr_t)views[7] + PAGE + 100));  // last mirror, block 1
	EXPECT_FALSE(tracker.OnFault((uintptr_t)base + 8 * BYTES));      // past the eighth view
	const uint32_t g2 = tracker.BeginInterval();
	EXPECT_TRUE(tracker.Changed(1, g1) && !tracker.Changed(0, g1) && !tracker.Changed(2, g1) && !tracker.Changed(1, g2));
	tracker.PrepareHostWrite(views[3] + 3 * PAGE + 8, 16);
	EXPECT_TRUE(tracker.Changed(3, g2) && !tracker.Changed(1, g2));
	tracker.Detach();
	EXPECT_FALSE(tracker.Attached() || tracker.Armed());
	return true;
}

bool TestRollbackWriteTracker() {
	using RollbackWriteTracker::Tracker;
	const size_t pageSize = (size_t)GetMemoryProtectPageSize();
	const size_t bytes = pageSize * 4;
	uint8_t *a = (uint8_t *)AllocateMemoryPages(bytes, MEM_PROT_READ | MEM_PROT_WRITE);
	uint8_t *b = (uint8_t *)AllocateMemoryPages(bytes, MEM_PROT_READ | MEM_PROT_WRITE);
	EXPECT_TRUE(a && b);
	{
		// Logic with two aliasing views and injected protection.
		Tracker tracker;
		const uint8_t *views[2] = {a, b};
		EXPECT_FALSE(tracker.Attach(views, 2, bytes + 1, pageSize, TrackerFakeProtect));  // not page multiple
		EXPECT_TRUE(tracker.Attach(views, 2, bytes, pageSize, TrackerFakeProtect));
		EXPECT_FALSE(tracker.Armed() || tracker.OnFault((uintptr_t)a));
		g_trackerProtectCalls.clear();
		EXPECT_EQ_INT((int)tracker.BeginInterval(), 1);
		EXPECT_TRUE(tracker.Armed() && g_trackerProtectCalls.size() == 2 && !std::get<2>(g_trackerProtectCalls[0]) &&
			std::get<1>(g_trackerProtectCalls[0]) == bytes);
		// A write through the second view marks the shared page and opens it in that view only (R23).
		g_trackerProtectCalls.clear();
		EXPECT_TRUE(tracker.OnFault((uintptr_t)(b + pageSize + 5)));
		EXPECT_TRUE(g_trackerProtectCalls.size() == 1 && std::get<2>(g_trackerProtectCalls[0]) &&
			std::get<0>(g_trackerProtectCalls[0]) == (uintptr_t)(b + pageSize) && std::get<1>(g_trackerProtectCalls[0]) == pageSize);
		EXPECT_TRUE(tracker.Changed(1, 1) && !tracker.Changed(0, 1) && !tracker.Changed(2, 1));
		EXPECT_FALSE(tracker.OnFault((uintptr_t)(a + bytes)));  // outside the state
		// The next interval re-protects only what was opened: page 1 in the second view.
		g_trackerProtectCalls.clear();
		EXPECT_EQ_INT((int)tracker.BeginInterval(), 2);
		EXPECT_TRUE(g_trackerProtectCalls.size() == 1 && !std::get<2>(g_trackerProtectCalls[0]) &&
			std::get<0>(g_trackerProtectCalls[0]) == (uintptr_t)(b + pageSize) && std::get<1>(g_trackerProtectCalls[0]) == pageSize);
		// Kernel-write preparation marks every page of the range, in the current interval.
		g_trackerProtectCalls.clear();
		tracker.PrepareHostWrite(a + pageSize * 2 - 1, 2);
		EXPECT_TRUE(g_trackerProtectCalls.size() == 2 && tracker.Prepares() == 2);
		EXPECT_TRUE(tracker.PageGeneration(1) == 2 && tracker.PageGeneration(2) == 2 && tracker.PageGeneration(3) == 0);
		EXPECT_TRUE(tracker.Changed(1, 1) && tracker.Changed(2, 2) && !tracker.Changed(1, 3));
		// Kernel preparation of a page already open in this interval: no protect calls.
		g_trackerProtectCalls.clear();
		tracker.PrepareHostWrite(a + pageSize * 2, 4);
		EXPECT_TRUE(g_trackerProtectCalls.empty());
		// v1.0.7: a marker write is tracked like a kernel write: its page is opened
		// once in the written view and changed in this interval only.
		uint32_t *marker = (uint32_t *)(a + pageSize * 3);
		tracker.MarkerWrite32(marker, 0x12345678);
		EXPECT_TRUE(*marker == 0x12345678 && g_trackerProtectCalls.size() == 1 && std::get<2>(g_trackerProtectCalls[0]) &&
			std::get<0>(g_trackerProtectCalls[0]) == (uintptr_t)(a + pageSize * 3));
		EXPECT_TRUE(tracker.MarkerOpens() == 1 && tracker.PageGeneration(3) == 2 && tracker.Changed(3, 2) && !tracker.Changed(3, 3));
		g_trackerProtectCalls.clear();
		tracker.MarkerWrite32(marker, 7);  // same page again: nothing to do
		EXPECT_TRUE(*marker == 7 && g_trackerProtectCalls.empty() && tracker.MarkerOpens() == 1);
		tracker.MarkerWrite32((uint32_t *)(b + pageSize * 3 + 8), 9);  // the same page through the other view
		EXPECT_TRUE(g_trackerProtectCalls.size() == 1 && std::get<0>(g_trackerProtectCalls[0]) == (uintptr_t)(b + pageSize * 3) &&
			tracker.MarkerOpens() == 2 && tracker.Prepares() == 2);
		// The next interval re-protects pages 1-3 of the first view (one run) and page 3
		// of the second; afterwards the marker page no longer counts as changed.
		g_trackerProtectCalls.clear();
		EXPECT_EQ_INT((int)tracker.BeginInterval(), 3);
		EXPECT_TRUE(g_trackerProtectCalls.size() == 2 &&
			std::get<0>(g_trackerProtectCalls[0]) == (uintptr_t)(a + pageSize) && std::get<1>(g_trackerProtectCalls[0]) == pageSize * 3 &&
			std::get<0>(g_trackerProtectCalls[1]) == (uintptr_t)(b + pageSize * 3) && std::get<1>(g_trackerProtectCalls[1]) == pageSize);
		EXPECT_TRUE(!tracker.Changed(3, 3) && !tracker.Changed(1, 3));
		g_trackerProtectCalls.clear();
		tracker.Detach();
		EXPECT_TRUE(!tracker.Attached() && !tracker.Armed() && g_trackerProtectCalls.size() == 2 && std::get<2>(g_trackerProtectCalls[0]));
		EXPECT_TRUE(tracker.BeginInterval() == 0);
	}
	{
		// Real read-only pages and the real fault handler.
		Tracker tracker;
		const uint8_t *views[1] = {a};
		EXPECT_TRUE(tracker.Attach(views, 1, bytes, pageSize, TrackerRealProtect));
		g_faultTestTracker = &tracker;
		InstallExceptionHandler(&TrackerTestFaultHandler);
		const uint32_t generation = tracker.BeginInterval();
		EXPECT_EQ_INT((int)generation, 1);
		volatile uint8_t *page2 = a + pageSize * 2;
		page2[3] = 0x5A;
		page2[4] = 0xA5;  // same page: no second fault
		EXPECT_TRUE(page2[3] == 0x5A && page2[4] == 0xA5 && tracker.Faults() == 1);
		EXPECT_TRUE(tracker.Changed(2, generation) && !tracker.Changed(1, generation) && !tracker.Changed(3, generation));
		// A marker write opens its page without a fault; later writes there this
		// interval need none either.
		tracker.MarkerWrite32((uint32_t *)(a + pageSize), 0xCAFEF00D);
		EXPECT_TRUE(*(volatile uint32_t *)(a + pageSize) == 0xCAFEF00D && tracker.Changed(1, generation) && tracker.Faults() == 1);
		volatile uint8_t *page1 = a + pageSize;
		page1[100] = 1;
		EXPECT_TRUE(tracker.Faults() == 1);
		// Next interval: every page read-only again, the marker page too (v1.0.7).
		const uint32_t next = tracker.BeginInterval();
		EXPECT_TRUE(!tracker.Changed(1, next) && !tracker.Changed(2, next));
		page2[3] = 0x11;
		page1[101] = 2;
		EXPECT_TRUE(tracker.Faults() == 3 && tracker.PageGeneration(2) == next && tracker.PageGeneration(1) == next);
		volatile uint8_t *page3 = a + pageSize * 3;
		page3[0] = 5;
		EXPECT_TRUE(tracker.Faults() == 4 && tracker.PageGeneration(3) == next);
		tracker.Detach();
		a[0] = 9;  // writable again without the tracker
		EXPECT_TRUE(a[0] == 9 && tracker.Faults() == 4);
		UninstallExceptionHandler();
		g_faultTestTracker = nullptr;
	}
	{
		// v1.0.6 fix (2026-11-13 Samsung desync): a checkpoint on the emulation
		// thread waits for a kernel write into RAM in flight on another thread
		// (async disc read), instead of re-protecting RAM under it (EFAULT, data lost).
		auto &global = RollbackWriteTracker::Global();
		const uint8_t *views[1] = {a};
		EXPECT_TRUE(global.Attach(views, 1, bytes, pageSize, TrackerFakeProtect));
		EXPECT_EQ_INT((int)global.BeginInterval(), 1);
		std::atomic<uint32_t> began{0};
		uint32_t pageGeneration = 0, generationDuringRead = 0, beganDuringRead = 0;
		std::thread checkpoint;
		{
			RollbackWriteTracker::HostWriteScope read(a + pageSize, 16);
			pageGeneration = global.PageGeneration(1);
			checkpoint = std::thread([&] { began.store(global.BeginInterval()); });
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			generationDuringRead = global.Generation();
			beganDuringRead = began.load();
		}
		checkpoint.join();
		EXPECT_TRUE(pageGeneration == 1 && generationDuringRead == 1 && beganDuringRead == 0);
		EXPECT_EQ_INT((int)began.load(), 2);
		// Without a checkpoint running, a scope does not block.
		{
			RollbackWriteTracker::HostWriteScope read(a, 4);
		}
		EXPECT_EQ_INT((int)global.BeginInterval(), 3);
		global.Detach();
	}
	{
		// Phase 2 restore loops: a page known unchanged (mask 0) is skipped.
		std::vector<uint8_t> guest(4 * RollbackHeadDelta::BLOCK_BYTES, 1), root = guest, head(guest.size(), 0);
		guest[RollbackHeadDelta::BLOCK_BYTES + 10] = 9;      // block 1 differs, tracked
		guest[2 * RollbackHeadDelta::BLOCK_BYTES + 10] = 9;  // block 2 differs, (wrongly) untracked: proves the skip
		std::vector<uint8_t> mask(guest.size() / 4096, 0), saved(4, 7);
		mask[RollbackHeadDelta::BLOCK_BYTES / 4096 + 1] = 1;
		EXPECT_EQ_INT((int)RollbackHeadDelta::RestoreBlocks(guest.data(), root.data(), head.data(), saved.data(), guest.size(), 0, 4, mask.data()), 1);
		EXPECT_TRUE(saved[0] == 0 && saved[1] == 1 && saved[2] == 0 && saved[3] == 0);
		EXPECT_TRUE(guest[RollbackHeadDelta::BLOCK_BYTES + 10] == 1 && head[RollbackHeadDelta::BLOCK_BYTES + 10] == 9);
		EXPECT_TRUE(guest[2 * RollbackHeadDelta::BLOCK_BYTES + 10] == 9);
		// Without a mask every block is compared, as before.
		EXPECT_EQ_INT((int)RollbackHeadDelta::RestoreBlocks(guest.data(), root.data(), head.data(), saved.data(), guest.size(), 0, 4), 1);
		EXPECT_TRUE(saved[2] == 1 && guest == root);
		{
			// v1.0.6 kept-code restore: a block differing only by emuhack words in
			// guest is kept (mark 2) and counted; an emuhack plus a real change, or
			// an emuhack in the root, is rewritten as before.
			const size_t B = RollbackHeadDelta::BLOCK_BYTES;
			std::vector<uint8_t> root2(3 * B, 0), head2(3 * B, 0xEE), saved2(3, 9);
			for (size_t i = 0; i < root2.size(); i += 4) { const uint32_t w = 0x24000000 | (uint32_t)(i / 4); memcpy(&root2[i], &w, 4); }
			std::vector<uint8_t> guest2 = root2;
			const uint32_t tag = 0x68000123, tag2 = 0x68000456, other = 0x24001111;
			memcpy(&guest2[16], &tag, 4); memcpy(&guest2[64], &tag2, 4);  // block 0: two tags only
			memcpy(&guest2[B + 8], &tag, 4); guest2[B + 100] ^= 1;        // block 1: a tag and a real change
			memcpy(&root2[2 * B + 4], &tag, 4); memcpy(&guest2[2 * B + 4], &other, 4);  // block 2: emuhack in the root
			const std::vector<uint8_t> before = guest2;
			size_t emuhacks = 0;
			const size_t rewrote = RollbackHeadDelta::RestoreBlocks(guest2.data(), root2.data(), head2.data(), saved2.data(), guest2.size(), 0, 3, nullptr, true, &emuhacks);
			EXPECT_TRUE(rewrote == 2 && emuhacks == 2 && saved2[0] == RollbackHeadDelta::KEPT_EMUHACK_ONLY && saved2[1] == 1 && saved2[2] == 1);
			EXPECT_TRUE(memcmp(guest2.data(), before.data(), B) == 0 && memcmp(guest2.data() + B, root2.data() + B, 2 * B) == 0);
			// The completed head is the root where kept (same code, no tags) and the old RAM where rewritten.
			RollbackHeadDelta::Complete(head2.data(), root2.data(), saved2.data(), head2.size());
			EXPECT_TRUE(memcmp(head2.data(), root2.data(), B) == 0 && memcmp(head2.data() + B, before.data() + B, 2 * B) == 0);
			// Without keepEmuhackOnly the tag-only block is rewritten, as before v1.0.6.
			std::vector<uint8_t> guest3 = before, head3(3 * B, 0), saved3(3, 9);
			EXPECT_TRUE(RollbackHeadDelta::RestoreBlocks(guest3.data(), root2.data(), head3.data(), saved3.data(), guest3.size(), 0, 3) == 3 && guest3 == root2);
			// Hand-off ranges: a range is kept only if it touches no rewritten block and lies in RAM.
			std::vector<uint8_t> marks = {0, 2, 1, 2};
			RollbackRestoreSkip::Info info;
			info.marks = marks.data(); info.bytes = 4 * B; info.active = true;
			EXPECT_TRUE(info.RangeKept(0x08000000, 2 * (u32)B) && !info.RangeKept(0x08000000 + (u32)B, (u32)B + 4) &&
				info.RangeKept(0x88000000 + 3 * (u32)B, 16) && !info.RangeKept(0x04000000, 4) && !info.RangeKept(0x08000000 + 3 * (u32)B, (u32)B + 4));
			EXPECT_TRUE(info.MarkAt(0x48000000 + (u32)B + 4) == 2 && info.MarkAt(0x00010000) == 1);
			// Function-hash compare: an emuhack in a kept block reads as the root's word there.
			std::vector<uint8_t> rootImage(4 * B, 0), clean(64, 0), ram(64, 0);
			for (size_t i = 0; i < rootImage.size(); i += 4) { const uint32_t w = 0x24000000 | (uint32_t)(i / 4); memcpy(&rootImage[i], &w, 4); }
			memcpy(clean.data(), &rootImage[B + 256], 64);
			ram = clean;
			info.root = rootImage.data();
			memcpy(&ram[8], &tag, 4);  // a kept tag over the root's own instruction
			EXPECT_TRUE(info.MatchesIgnoringKeptTags(clean.data(), ram.data(), 0x08000000 + (u32)B + 256, 64));
			EXPECT_FALSE(info.MatchesIgnoringKeptTags(clean.data(), ram.data(), 0x08000000 + 2 * (u32)B + 256, 64));  // block 2 is rewritten
			{
				// v1.0.7: an untouched block (mark 0: not written since the checkpoint,
				// so not compared) may hold tags too; each must sit over the root's word.
				std::vector<uint8_t> clean0(64), ram0;
				memcpy(clean0.data(), &rootImage[256], 64);
				ram0 = clean0;
				memcpy(&ram0[8], &tag, 4);
				EXPECT_TRUE(info.MatchesIgnoringKeptTags(clean0.data(), ram0.data(), 0x08000000 + 256, 64));
				clean0[8] ^= 1;  // the tag hides an instruction other than the cached one
				EXPECT_FALSE(info.MatchesIgnoringKeptTags(clean0.data(), ram0.data(), 0x08000000 + 256, 64));
			}
			std::vector<uint8_t> changed = clean;
			changed[12] ^= 1;  // the cached code differs from the root under no tag
			EXPECT_FALSE(info.MatchesIgnoringKeptTags(changed.data(), ram.data(), 0x08000000 + (u32)B + 256, 64));
			changed = clean;
			changed[8] ^= 1;  // the tag hides an instruction other than the cached one
			EXPECT_FALSE(info.MatchesIgnoringKeptTags(changed.data(), ram.data(), 0x08000000 + (u32)B + 256, 64));
			info.active = false;
			EXPECT_FALSE(info.RangeKept(0x08000000, 4));
		}
		std::vector<uint8_t> destination(4 * 4096, 2), source(destination.size(), 2);
		source[10] = 5; source[3 * 4096] = 5;
		const uint8_t copyMask[4] = {1, 0, 0, 0};
		EXPECT_EQ_INT((int)RollbackRestoreCopy::CopyChangedBlocks(destination.data(), source.data(), destination.size(), 0, 4, copyMask), 4096);
		EXPECT_TRUE(destination[10] == 5 && destination[3 * 4096] == 2);
		EXPECT_EQ_INT((int)RollbackRestoreCopy::CopyChangedBlocks(destination.data(), source.data(), destination.size(), 0, 4), 4096);
		EXPECT_TRUE(destination == source);
	}
	FreeMemoryPages(a, bytes);
	FreeMemoryPages(b, bytes);
	return true;
}

static bool TrackerPspRamProtect(void *address, size_t bytes, bool writable) {
	return Memory::ProtectRamRange(address, bytes, writable);
}
// v1.0.6: write tracking on the real PSP RAM mapping. On Windows each RAM
// mirror is two views (31 MiB + 1 MiB) and one VirtualProtect cannot cross
// them (the 2026-11-12 PC match never tracked: error 487 at every checkpoint).
bool TestRollbackRamTracking() {
	const u32 savedSize = Memory::g_MemorySize;
	Memory::g_MemorySize = Memory::RAM_NORMAL_SIZE;
	EXPECT_TRUE(Memory::Init(Memory::MemMapSetupFlags::Default));
	const size_t bytes = Memory::g_MemorySize;
	uint8_t *views[4] = {Memory::base + 0x08000000, Memory::base + 0x48000000, Memory::base + 0x88000000, Memory::base + 0xC8000000};
	bool ok = true;
	for (uint8_t *view : views) {
		ok = ok && Memory::ProtectRamRange(view, bytes, false) && Memory::ProtectRamRange(view, bytes, true);
		// A range across the view boundary, and a single page in the second view.
		ok = ok && Memory::ProtectRamRange(view + Memory::RAM_VIEW_BYTES - 4096, 8192, false) &&
			Memory::ProtectRamRange(view + Memory::RAM_VIEW_BYTES - 4096, 8192, true);
	}
	EXPECT_TRUE(ok);
	EXPECT_FALSE(Memory::ProtectRamRange(Memory::base + 0x04000000, 4096, true));  // VRAM: not RAM
	{
		RollbackWriteTracker::Tracker tracker;
		const uint8_t *constViews[4] = {views[0], views[1], views[2], views[3]};
		const size_t pageSize = (size_t)GetMemoryProtectPageSize();
		EXPECT_TRUE(tracker.Attach(constViews, 4, bytes, pageSize, TrackerPspRamProtect));
		g_faultTestTracker = &tracker;
		InstallExceptionHandler(&TrackerTestFaultHandler);
		const uint32_t generation = tracker.BeginInterval();
		EXPECT_TRUE(generation == 1 && tracker.Armed());
		// Written through the uncached mirror, past the 31 MiB view boundary.
		const size_t offset = Memory::RAM_VIEW_BYTES + 3 * pageSize + 12;
		volatile uint8_t *uncached = views[1] + offset;
		*uncached = 0x77;
		EXPECT_TRUE(views[0][offset] == 0x77 && tracker.Faults() == 1 && tracker.Changed(offset / pageSize, generation));
		volatile uint8_t *low = views[3] + 5 * pageSize;
		*low = 0x33;
		EXPECT_TRUE(views[0][5 * pageSize] == 0x33 && tracker.Faults() == 2 && !tracker.Changed(6, generation));
		tracker.Detach();
		views[0][0] = 1;  // writable again everywhere
		views[2][bytes - 1] = 2;
		EXPECT_TRUE(views[1][0] == 1 && views[0][bytes - 1] == 2 && tracker.Faults() == 2);
		UninstallExceptionHandler();
		g_faultTestTracker = nullptr;
	}
	{
		// v1.0.6 tracking blocks: rounding, and 16 KiB blocks on the real RAM views
		// (one fault for clustered writes, the whole block counts as changed).
		using RollbackWriteTracker::TrackingBlockBytes;
		const size_t osPage = (size_t)GetMemoryProtectPageSize();
		EXPECT_TRUE(TrackingBlockBytes(4096, 16) == 16384 && TrackingBlockBytes(4096, 0) == 4096 && TrackingBlockBytes(4096, 12) == 16384);
		EXPECT_TRUE(TrackingBlockBytes(16384, 4) == 16384 && TrackingBlockBytes(4096, 100000) == 256 * 1024 && TrackingBlockBytes(65536, 16) == 65536);
		const size_t block = TrackingBlockBytes(osPage, 16);
		RollbackWriteTracker::Tracker tracker;
		const uint8_t *constViews[4] = {views[0], views[1], views[2], views[3]};
		EXPECT_TRUE(tracker.Attach(constViews, 4, bytes, block, TrackerPspRamProtect));
		g_faultTestTracker = &tracker;
		InstallExceptionHandler(&TrackerTestFaultHandler);
		const uint32_t generation = tracker.BeginInterval();
		// Two writes 4 KiB apart in one block (through two mirrors), then the next block.
		volatile uint8_t *first = views[0] + 7 * block + 100;
		volatile uint8_t *second = views[2] + 7 * block + 4096 + 100;
		*first = 0x41;
		*second = 0x42;
		const uint64_t faultsOneBlock = tracker.Faults();
		volatile uint8_t *next = views[0] + 8 * block;
		*next = 0x43;
		// A block across the 31 MiB view boundary of each mirror.
		volatile uint8_t *edge = views[1] + Memory::RAM_VIEW_BYTES + 8;
		*edge = 0x44;
		const bool written = views[1][7 * block + 100] == 0x41 && views[0][7 * block + 4096 + 100] == 0x42 &&
			views[3][8 * block] == 0x43 && views[0][Memory::RAM_VIEW_BYTES + 8] == 0x44;
		tracker.Detach();
		UninstallExceptionHandler();
		g_faultTestTracker = nullptr;
		// R23: a fault opens only the mirror it came through, so the second write
		// (another mirror) faults once more even inside the same block.
		EXPECT_TRUE(written && faultsOneBlock == 2u && tracker.Faults() == faultsOneBlock + 2);
		EXPECT_TRUE(tracker.Changed(7, generation) && tracker.Changed(8, generation) && !tracker.Changed(6, generation) &&
			tracker.Changed(Memory::RAM_VIEW_BYTES / block, generation) && tracker.PageSize() == block && tracker.Pages() == bytes / block);
	}
	mipsr4k.Shutdown(); Memory::Shutdown();
	Memory::g_MemorySize = savedSize;
	return true;
}

bool TestRollbackOpponentSilence() {
	// v1.0.5: how long the current wait has been silent, for handing a
	// mid-round Tekken disconnect reset to the game instead of stopping.
	Tekken6Rollback::OpponentGoneWatchdog watchdog;
	EXPECT_TRUE(watchdog.SilentSeconds(10.0) == 0.0);
	watchdog.Observe(100, true, 500, 10.0);
	watchdog.Observe(100, true, 500, 11.5);
	EXPECT_TRUE(std::fabs(watchdog.SilentSeconds(11.5) - 1.5) < 1e-9);
	// Relay data still arriving: not silent, even at a frozen sequence.
	watchdog.Observe(100, true, 600, 12.0);
	EXPECT_TRUE(watchdog.SilentSeconds(12.0) < 1e-9);
	// A wait last observed more than a second ago is stale.
	EXPECT_TRUE(watchdog.SilentSeconds(14.0) == 0.0);
	// A new sequence starts a new wait.
	watchdog.Observe(101, true, 600, 20.0);
	EXPECT_TRUE(watchdog.SilentSeconds(20.0) < 1e-9);
	return true;
}

bool TestRollbackSoftPacing() {
	// v1.0.5: frames slow by up to 20% only one frame before the eight-frame
	// prediction barrier, only after it lasts 50 ms, and recover in ~0.1 s.
	using Pacer = Tekken6Rollback::PredictionLeadPacer;
	Pacer pacer;
	double t = 100.0;
	auto run = [&](int lead, int frames) {
		double f = 1.0;
		for (int i = 0; i < frames; ++i) { t += 1.0 / 60.0; f = pacer.Update(t, lead, 8, true); }
		return f;
	};
	EXPECT_TRUE(run(5, 120) == 1.0);
	// Six of eight is ordinary jitter now: full speed.
	EXPECT_TRUE(run(6, 120) == 1.0);
	EXPECT_TRUE(pacer.PacedFrames() == 0);
	// A two-frame blip at seven (33 ms) is filtered out.
	run(7, 2);
	EXPECT_TRUE(run(6, 60) == 1.0 && pacer.PacedFrames() == 0);
	// Held at seven: slows to MaxFactor within about a third of a second.
	run(7, 20);
	EXPECT_TRUE(pacer.Factor() > 1.05);
	EXPECT_TRUE(std::fabs(run(7, 120) - Pacer::MaxFactor) < 0.002);
	EXPECT_TRUE(run(12, 120) <= Pacer::MaxFactor + 1e-9);
	// A correction (lead -1) keeps the factor.
	EXPECT_TRUE(std::fabs(run(-1, 5) - Pacer::MaxFactor) < 0.002);
	// Back to full speed within about a tenth of a second.
	run(0, 8);
	EXPECT_TRUE(pacer.Factor() < 1.02);
	EXPECT_TRUE(run(2, 60) == 1.0);
	EXPECT_TRUE(pacer.MaxFactorSeen() <= Pacer::MaxFactor + 1e-9 && pacer.PacedFrames() > 0);
	// Off (or not live) is always full speed, at once.
	run(7, 60);
	t += 1.0 / 60.0;
	EXPECT_TRUE(pacer.Update(t, 7, 8, false) == 1.0);
	// Very small windows are never paced.
	Pacer small;
	EXPECT_TRUE(small.Update(1.0, 2, 2, true) == 1.0 && small.Update(2.0, 2, 2, true) == 1.0);
	return true;
}

bool TestRollbackNeonHighPing() {
	using namespace Tekken6Rollback;
	const double step = 1.001 / 60.0;
	// 1 & 6: DevicePerfMonitor must judge clean CPU work only — never demote a fast
	// PC to SLOW/VERY_SLOW when network/host waits stretch wall-clock flip intervals.
	{
		DevicePerfMonitor mon;
		double t = 10.0;
		for (int i = 0; i < DevicePerfMonitor::WindowFrames + 5; ++i) {
			t += 0.032;  // 31 FPS wall clock from network/host waits
			mon.OnFrame(true, 5.2, t, step, false, 1);  // 5.2 ms clean CPU work
		}
		const auto snap = mon.Read(t);
		EXPECT_TRUE(snap.valid);
		EXPECT_EQ_INT((int)snap.tier, (int)DevicePerfTier::FAST);
		EXPECT_TRUE(snap.capFps == DevicePerfMonitor::FullSpeed);
		EXPECT_TRUE(snap.p90WorkMs < 6.0);
	}
	// Genuinely slow CPU devices still classify as SLOW and VERY_SLOW accurately.
	{
		DevicePerfMonitor slowMon;
		double t = 10.0;
		for (int i = 0; i < DevicePerfMonitor::WindowFrames + 5; ++i) {
			t += 0.017;
			slowMon.OnFrame(true, 15.5, t, step, false, 1);
		}
		const auto snap = slowMon.Read(t);
		EXPECT_TRUE(snap.valid);
		EXPECT_EQ_INT((int)snap.tier, (int)DevicePerfTier::SLOW);

		DevicePerfMonitor verySlowMon;
		t = 10.0;
		for (int i = 0; i < DevicePerfMonitor::WindowFrames + 5; ++i) {
			t += 0.022;
			verySlowMon.OnFrame(true, 21.5, t, step, false, 1);
		}
		const auto vsSnap = verySlowMon.Read(t);
		EXPECT_TRUE(vsSnap.valid);
		EXPECT_EQ_INT((int)vsSnap.tier, (int)DevicePerfTier::VERY_SLOW);
		EXPECT_TRUE(vsSnap.capFps < 52.0);
	}
	// LocalPaceMeter with clean workMs: never drops PaceReport FPS on network waits,
	// while still reporting true capability FPS for genuinely CPU-bound devices.
	{
		LocalPaceMeter fastMeter;
		double t = 1.0;
		for (int i = 0; i < 180; ++i) {
			t += 0.035;
			fastMeter.OnFrame(true, t, step, false, 6.0);
		}
		EXPECT_TRUE(fastMeter.CapabilityFps() == LocalPaceMeter::FullSpeed);

		LocalPaceMeter slowMeter;
		t = 1.0;
		for (int i = 0; i < 180; ++i) {
			t += 0.022;
			slowMeter.OnFrame(true, t, step, false, 22.0);
		}
		EXPECT_TRUE(slowMeter.CapabilityFps() < 48.0);
	}
	// 3: Pre-R1 multi-nonce probe ring matches RTT >= 150 ms replies arriving after
	// subsequent pings are sent, deduplicates redundant echoes, and selects ping-based
	// Round 1 delay while respecting profile caps (Response=2F, Standard=3F, Fluidity=4F).
	{
		PreProbeTracker tracker;
		NetConditionMeter meter;
		tracker.RecordSent(1, 100.000);
		tracker.RecordSent(2, 100.150);  // Sent before nonce 1's 180 ms reply arrives!
		double rtt = 0.0;
		EXPECT_TRUE(tracker.MatchReply(1, 100.180, &rtt));
		EXPECT_TRUE(std::fabs(rtt - 180.0) < 0.1);
		meter.AddRtt(rtt);
		// Duplicate PONG on redundant control channel is ignored.
		EXPECT_FALSE(tracker.MatchReply(1, 100.185, &rtt));
		tracker.RecordSent(3, 100.300);
		EXPECT_TRUE(tracker.MatchReply(2, 100.330, &rtt));
		EXPECT_TRUE(std::fabs(rtt - 180.0) < 0.1);
		meter.AddRtt(rtt);
		EXPECT_EQ_INT((int)meter.Samples(), 2);

		DelayControllerInputs in;
		in.netValid = meter.HasSamples();
		in.rttMs = meter.RttMs();
		in.jitterMs = meter.JitterMs();
		in.maxFrames = MAX_AUTO_DELAY_FRAMES;

		in.profile = RollbackProfile::RESPONSE;
		EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 2);  // Ping-based 2F (capped by Response)
		in.profile = RollbackProfile::STANDARD;
		EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 3);  // Ping-based 3F (capped by Standard)
		in.profile = RollbackProfile::FLUIDITY;
		EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 4);  // Ping-based 4F (capped by Fluidity)

		// Low ping still starts at 1F for Response/Standard.
		in.rttMs = 20.0;
		in.profile = RollbackProfile::RESPONSE;
		EXPECT_EQ_INT(RecommendRelayDelayFrames(in), 1);
	}
	// 1: FrameTiming::NoteSkippedFrame resets frameStart_ and marks polluted so thinned
	// frames never create multi-frame 30-60 ms workMs spikes on the next present.
	{
		FrameTiming timing;
		timing.PostSubmit(false);
		timing.PostPresent();
		timing.NoteSkippedFrame();
		EXPECT_TRUE(timing.LastWorkWasPolluted());
		timing.PostSubmit(false);
		timing.PostPresent();
		EXPECT_FALSE(timing.LastWorkWasPolluted());
		EXPECT_TRUE(timing.CurrentWorkMs() < 20.0);
	}
	return true;
}

// v1.0.7 (2026-12-22): a UDP (ENet) relay session survives brief socket errors.
// Each one used to reconnect the relay in the middle of a fight.
bool TestRelayEnetSocketErrors() {
#ifdef _WIN32
	const int unreachable = WSAENETUNREACH, badSocket = WSAENOTSOCK;
#else
	const int unreachable = ENETUNREACH, badSocket = EBADF;
#endif
	EXPECT_FALSE(enet_should_give_up(10.0, 10.0, unreachable));
	EXPECT_FALSE(enet_should_give_up(10.0, 12.9, unreachable));
	EXPECT_TRUE(enet_should_give_up(10.0, 13.1, unreachable));
	EXPECT_FALSE(enet_should_give_up(0.0, 100.0, unreachable));
	EXPECT_TRUE(enet_should_give_up(10.0, 10.0, badSocket));

	// A tiny relay on this machine: counts connections and datagrams, and sends
	// every datagram back.
	struct Relay {
		ENetHost *host = nullptr;
		std::atomic<bool> running{false};
		std::atomic<int> connects{0}, inits{0}, datagrams{0};
		std::thread thread;
		void *session = nullptr;
		bool enabled = false;
		void Run() {
			while (running.load()) {
				ENetEvent event;
				while (enet_host_service(host, &event, 0) > 0) {
					if (event.type == ENET_EVENT_TYPE_CONNECT) ++connects;
					if (event.type != ENET_EVENT_TYPE_RECEIVE) continue;
					if (event.packet->dataLength == sizeof(aemu_postoffice_init)) {
						++inits;
						enet_packet_destroy(event.packet);
					} else {
						++datagrams;
						if (enet_peer_send(event.peer, 0, event.packet) != 0) enet_packet_destroy(event.packet);
					}
				}
				aemu_post_office_pump_enet();
				sleep_ms(1, "test-relay");
			}
		}
		~Relay() {
			enet_test_fail_service(0, 0);
			if (session) pdp_delete(session);
			running.store(false);
			if (thread.joinable()) thread.join();
			if (host) enet_host_destroy(host);
			if (enabled) aemu_post_office_enable_enet(false);
			aemu_post_office_set_pdp_revive(false);
		}
	} relay;
	aemu_post_office_init();
	EXPECT_EQ_INT(aemu_post_office_enable_enet(true), 0);
	relay.enabled = true;
	aemu_post_office_set_pdp_revive(true);
	ENetAddress any{};
	any.host = ENET_HOST_ANY;
	relay.host = enet_host_create(&any, 4, 1, 0, 0);
	EXPECT_TRUE(relay.host != nullptr);
	EXPECT_EQ_INT(enet_socket_get_address(relay.host->socket, &any), 0);
	relay.running.store(true);
	relay.thread = std::thread([&relay] { relay.Run(); });
	const aemu_post_office_sock_addr server{htonl(INADDR_LOOPBACK), htons(any.port)};
	const char mac[6] = {2, 4, 6, 8, 10, 18};
	int state = -1;
	relay.session = pdp_create_v4_transport(&server, mac, 10007, true, false, &state);
	EXPECT_TRUE(relay.session != nullptr && state == AEMU_POSTOFFICE_CLIENT_OK && aemu_post_office_pdp_is_enet(relay.session));
	auto until = [](double seconds, const std::function<bool()> &done) {
		const double end = time_now_d() + seconds;
		while (!done()) { if (time_now_d() >= end) return false; sleep_ms(2, "test-until"); }
		return true;
	};
	auto echoed = [&](char tag) {
		if (pdp_send_ex(relay.session, mac, 10007, &tag, 1, true, false) != AEMU_POSTOFFICE_CLIENT_OK) return false;
		return until(2.0, [&] {
			char from[8], data[64]; int port = 0, size = sizeof(data);
			return pdp_recv(relay.session, from, &port, data, &size, true) == AEMU_POSTOFFICE_CLIENT_OK && size == 1 && data[0] == tag;
		});
	};
	EXPECT_TRUE(until(2.0, [&] { return relay.inits.load() == 1; }));
	EXPECT_TRUE(echoed('a'));

	const unsigned revives = aemu_post_office_pdp_revives();
	struct aemu_post_office_link_health before{}, after{};
	aemu_post_office_link_health(&before);
	// Bursts of failing calls, as on a Wi-Fi hiccup: same connection, data flows on.
	for (char tag = 'b'; tag < 'g'; ++tag) {
		enet_test_fail_service(40, unreachable);
		EXPECT_TRUE(echoed(tag));
		EXPECT_FALSE(pdp_is_dead(relay.session));
	}
	aemu_post_office_link_health(&after);
	EXPECT_EQ_INT((int)(after.service_errors - before.service_errors), 200);
	EXPECT_TRUE(after.last_error == unreachable && after.given_up == before.given_up);
	EXPECT_TRUE(aemu_post_office_pdp_revives() == revives && relay.connects.load() == 1);

	// Nothing works for three seconds: the connection is given up and the session
	// reconnects, as before.
	enet_test_fail_service(INT_MAX, unreachable);
	EXPECT_TRUE(until(5.0, [&] { aemu_post_office_link_health(&after); return after.given_up > before.given_up; }));
	enet_test_fail_service(0, 0);
	EXPECT_FALSE(pdp_is_dead(relay.session));
	EXPECT_EQ_INT((int)(aemu_post_office_pdp_revives() - revives), 1);
	// The relay sees the new connection a moment after the client does.
	EXPECT_TRUE(until(2.0, [&] { return relay.connects.load() == 2; }));
	aemu_post_office_link_health(&after);
	EXPECT_EQ_INT((int)(after.revives_receive - before.revives_receive), 1);
	EXPECT_TRUE(echoed('z'));
	return true;
}

// The control channel reconnects in the background, never through the library's
// blocking revive, and not in a tight loop when the relay keeps closing it.
bool TestRelayControlBackgroundReconnect() {
	using HostSocket = decltype(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
	struct Fixture {
		HostSocket listener = INVALID_SOCKET;
		bool network = false;
		~Fixture() {
			aemu_post_office_set_pdp_revive(false);
			if (listener != INVALID_SOCKET) closesocket(listener);
#ifdef _WIN32
			if (network) WSACleanup();
#endif
		}
	} f;
#ifdef _WIN32
	WSADATA data{};
	EXPECT_EQ_INT(WSAStartup(MAKEWORD(2, 2), &data), 0);
	f.network = true;
#endif
	f.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(bind(f.listener, (sockaddr *)&address, sizeof(address)), 0);
	socklen_t length = sizeof(address);
	EXPECT_EQ_INT(getsockname(f.listener, (sockaddr *)&address, &length), 0);
	EXPECT_EQ_INT(listen(f.listener, 4), 0);
	aemu_post_office_init();
	aemu_post_office_set_pdp_revive(true);
	const unsigned revives = aemu_post_office_pdp_revives();
	GGPORollback::RelayControlChannel channel;
	EXPECT_TRUE(channel.Open(address.sin_addr.s_addr, address.sin_port, {2, 4, 6, 8, 10, 20}, 62982, {2, 4, 6, 8, 10, 22}, 62982, {1, 2, 3}, 7));
	double lastReconnect = 0.0;
	for (int round = 0; round < 3; ++round) {
		const HostSocket conn = accept(f.listener, nullptr, nullptr);
		EXPECT_TRUE(conn != INVALID_SOCKET);
		closesocket(conn);  // The relay drops it.
		const double end = time_now_d() + 4.0;
		while (channel.IsOpen() && time_now_d() < end) sleep_ms(1, "test-control");
		EXPECT_FALSE(channel.IsOpen());
		while (!channel.IsOpen() && time_now_d() < end) {
			EXPECT_TRUE(channel.MaintainConnection());
			sleep_ms(1, "test-control");
		}
		EXPECT_TRUE(channel.IsOpen());
		if (round > 0) EXPECT_TRUE(time_now_d() - lastReconnect >= 0.9);
		lastReconnect = time_now_d();
	}
	EXPECT_TRUE(aemu_post_office_pdp_revives() == revives);
	return true;
}

// Early inputs: strict wire format, and a two-player run over a 3-frame link. The
// game's own packet leaves every second frame; early messages (some lost, some
// twice) must give the same match with clearly fewer and shallower rollbacks.
bool TestRollbackEarlyInputs() {
	using namespace GGPORollback;
	using Tekken6Rollback::Input;
	EarlyInputMessage message;
	message.session[0] = 9; message.roundEpoch = 3; message.firstSequence = 60; message.slot = 2;
	message.batch.tag = 7; message.batch.count = 3; message.batch.sequence = 200;
	for (uint32_t i = 0; i < 3; ++i) { message.batch.inputs[i].words = {1 + i, 2, 3, 4, 5, 6}; message.batch.inputs[i].auxiliary = i & 1; }
	EarlyInputMessage::Packet packet;
	EXPECT_TRUE(message.Encode(&packet));
	EarlyInputMessage parsed;
	EXPECT_TRUE(EarlyInputMessage::Decode(packet.data(), packet.size(), &parsed));
	EXPECT_TRUE(parsed.session == message.session && parsed.roundEpoch == 3 && parsed.firstSequence == 60 && parsed.slot == 2 &&
		parsed.batch.sequence == 200 && parsed.batch.count == 3 && parsed.batch.tag == 7 && parsed.batch.inputs[2] == message.batch.inputs[2]);
	EXPECT_FALSE(EarlyInputMessage::Decode(packet.data(), packet.size() - 1, &parsed));
	for (size_t at : {size_t(0), size_t(4), size_t(5), size_t(6), size_t(33), size_t(35), packet.size() - 1}) {
		auto bad = packet; bad[at] ^= 0x40;
		EXPECT_FALSE(EarlyInputMessage::Decode(bad.data(), bad.size(), &parsed));
	}
	message.batch.count = 5;
	EXPECT_FALSE(message.Encode(&packet));
	for (size_t other : {size_t(RoundTailInputMessage::BYTES), size_t(RelayHandshakeMessage::BYTES), size_t(RelayStartOffer::BYTES),
		size_t(DelayCompletionMessage::BYTES), Tekken6Rollback::PaceReport::BYTES, Tekken6Rollback::PingMessage::BYTES,
		Tekken6Rollback::DevicePerfMessage::BYTES}) EXPECT_TRUE(EarlyInputMessage::BYTES != other);

	static constexpr int FRAMES = 900, LINK = 3;
	const uint32_t first = 0xFFFFFF00U;  // Sequences wrap during the run.
	auto pressed = [](int player, int frame) {
		Input input;  // A new button every 3-7 frames.
		input.words[0] = (uint32_t)((frame + player * 2) / (player ? 7 : 3)) * 0x9E3779B1U;
		input.words[3] = input.words[0] >> 7; input.auxiliary = (input.words[0] >> 5) & 1;
		// Like the game: every new button also carries its press and first repeat.
		if ((frame + player * 2) % (player ? 7 : 3) == 0) {
			input.words[1] = input.words[2] = input.words[0];
			input.words[4] = input.words[5] = input.words[3];
		}
		return input;
	};
	struct Player {
		std::vector<Inputs> applied = std::vector<Inputs>(FRAMES + 32);
		int frame = 0;
		uint64_t replayed = 0;
		std::unique_ptr<Session> session;
	};
	struct Result { uint64_t corrections = 0, replayed = 0; std::vector<Inputs> applied; bool ok = false; };
	auto play = [&](bool early) {
		Result result;
		Player players[2];
		for (int p = 0; p < 2; ++p) {
			auto &me = players[p];
			Callbacks callbacks;
			callbacks.save = [&me](int frame, std::vector<uint8_t> &token) { token.resize(4); memcpy(token.data(), &frame, 4); return true; };
			callbacks.load = [&me](const std::vector<uint8_t> &token) { memcpy(&me.frame, token.data(), 4); return true; };
			callbacks.advance = [&me](const Inputs &inputs, bool replay) { me.applied[me.frame++] = inputs; me.replayed += replay; return true; };
			me.session = std::make_unique<Session>(GGPORollback::Config{"ULUS10466", first, p + 1, 8, 1}, callbacks);
			if (!me.session->SeedNativeDelay()) return result;
		}
		struct Wire { int at, to; uint32_t sequence; std::vector<Input> inputs; };
		std::deque<Wire> wires;
		uint32_t dice = 12345;
		for (int frame = 0; frame < FRAMES + LINK + 2; ++frame) {
			for (auto it = wires.begin(); it != wires.end();) {
				if (it->at > frame) { ++it; continue; }
				for (size_t i = 0; i < it->inputs.size(); ++i) {
					Record record;
					if (!it->inputs[i].ToNormalized(record.data(), record.size())) return result;
					const auto got = players[it->to].session->ReceiveNativeSample(it->sequence + (uint32_t)i, record);
					if (got == ReceiveResult::Faulted || got == ReceiveResult::Invalid) return result;
				}
				it = wires.erase(it);
			}
			for (int p = 0; p < 2; ++p) {
				if (frame >= FRAMES) { if (!players[p].session->Correct()) return result; continue; }
				Record local;
				pressed(p, frame).ToNormalized(local.data(), local.size());
				if (players[p].session->Step(local) != StepResult::Advanced) return result;
				auto send = [&](int count, int delay) {
					Wire wire{frame + delay, 1 - p, 0, {}};
					const int from = std::max(0, frame - count + 1);
					wire.sequence = first + (uint32_t)from;
					for (int f = from; f <= frame; ++f) wire.inputs.push_back(pressed(p, f));
					wires.push_back(wire);
				};
				if ((frame & 1) == p || frame == FRAMES - 1) send(8, LINK);  // The game's own packet.
				if (early) {
					dice = dice * 1664525U + 1013904223U;
					if ((dice >> 24) >= 40) send(4, LINK);       // ~16% lost.
					if ((dice >> 24) >= 240) send(4, LINK + 2);  // A late duplicate.
				}
			}
		}
		for (auto &me : players) {
			if (me.session->GetStats().faulted || me.frame != FRAMES) return result;
			result.corrections += me.session->GetStats().corrections; result.replayed += me.replayed;
		}
		if (players[0].applied != players[1].applied) return result;
		result.applied = players[0].applied; result.ok = true;
		return result;
	};
	const auto stock = play(false), early = play(true);
	EXPECT_TRUE(stock.ok && early.ok);
	EXPECT_TRUE(stock.applied == early.applied);  // Exactly the same match.
	const bool fewer = stock.corrections > 100 && early.replayed * 100 < stock.replayed * 88;
	if (!fewer) printf("rollbacks %d -> %d, replayed frames %d -> %d\n", (int)stock.corrections, (int)early.corrections, (int)stock.replayed, (int)early.replayed);
	EXPECT_TRUE(fewer);
	return true;
}

// Held buttons. The inputs come from a copy of the game's own pad update
// (0x088AB114-0x088AB20C), two real sessions play them over a link, and the
// opponent may only roll back for real changes, not for the game's repeats.
bool TestRollbackHeldInputs() {
	using namespace Tekken6Rollback;
	struct Pad {  // One group: held, previous held and a signed timer per button.
		uint32_t previous = 0; int32_t timer[32]{};
		void Update(uint32_t held, uint32_t *words) {
			const uint32_t pressed = held & ~previous;
			uint32_t repeat = 0;
			previous = held;
			for (int bit = 0; bit < 32; ++bit) {
				const uint32_t mask = 1u << bit;
				if (pressed & mask) { timer[bit] = 20; repeat |= mask; }
				else if (!(held & mask)) timer[bit] = 20;
				else if (--timer[bit] <= 0) { timer[bit] = 6; repeat |= mask; }
			}
			words[0] = held; words[1] = pressed; words[2] = repeat;
		}
	};
	static constexpr int FRAMES = 1800, LINK = 5;
	struct Script { std::vector<Input> inputs; int changes = 0, repeats = 0; };
	// hold: average length in frames; skip: the game now and then loses a sample.
	auto script = [](uint32_t seed, int hold, bool skip) {
		Script out;
		Pad raw, mapped;
		uint32_t dice = seed, direction = 0, button = 0, last = 0;
		auto roll = [&](uint32_t n) { dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5; return dice % n; };
		for (int frame = 0; frame < FRAMES; ++frame) {
			if (roll(hold) == 0) direction = roll(3) ? 0x10u << roll(4) : 0;
			if (roll(hold) == 0) button = roll(2) ? 0x1000u << roll(4) : 0;
			for (int pass = skip && roll(40) == 0 ? 2 : 1; pass > 0; --pass) {
				Input input;
				raw.Update(direction | button, &input.words[0]);
				mapped.Update((button >> 12) | (direction << 16), &input.words[3]);
				if (pass > 1) continue;
				const uint32_t held = direction | button;
				if (held != last) ++out.changes;
				else if (input.words[2] | input.words[5]) ++out.repeats;
				last = held;
				out.inputs.push_back(input);
			}
		}
		return out;
	};
	struct Result { bool ok = false; int corrections[2]{}; };
	auto play = [&](const Script (&scripts)[2]) {
		Result result;
		struct Side { std::vector<GGPORollback::Inputs> applied = std::vector<GGPORollback::Inputs>(FRAMES + 16); int frame = 0; std::unique_ptr<GGPORollback::Session> session; } sides[2];
		for (int p = 0; p < 2; ++p) {
			auto &me = sides[p];
			GGPORollback::Callbacks callbacks;
			callbacks.save = [](int frame, std::vector<uint8_t> &token) { token.resize(4); memcpy(token.data(), &frame, 4); return true; };
			callbacks.load = [&me](const std::vector<uint8_t> &token) { memcpy(&me.frame, token.data(), 4); return true; };
			callbacks.advance = [&me](const GGPORollback::Inputs &inputs, bool) { me.applied[me.frame++] = inputs; return true; };
			me.session = std::make_unique<GGPORollback::Session>(GGPORollback::Config{"ULUS10466", 100, p + 1, 8, 1}, callbacks);
			if (!me.session->SeedNativeDelay()) return result;
		}
		uint32_t dice = 7;
		int arrived[2] = {-1, -1};
		for (int frame = 0; frame < FRAMES + LINK + 4; ++frame) for (int p = 0; p < 2; ++p) {
			// Uneven arrival, always in order: LINK to LINK + 2 frames late.
			dice = dice * 1664525U + 1013904223U;
			const int newest = std::min(frame - LINK - (frame < FRAMES ? (int)((dice >> 28) % 3) : 0), FRAMES - 1);
			while (arrived[p] < newest) {
				GGPORollback::Record record;
				if (!scripts[1 - p].inputs[++arrived[p]].ToNormalized(record.data(), record.size())) return result;
				if (sides[p].session->ReceiveNativeSample(100 + arrived[p], record) != GGPORollback::ReceiveResult::Accepted) return result;
			}
			if (frame >= FRAMES) { if (!sides[p].session->Correct()) return result; continue; }
			GGPORollback::Record local;
			scripts[p].inputs[frame].ToNormalized(local.data(), local.size());
			if (sides[p].session->Step(local) != GGPORollback::StepResult::Advanced) return result;
		}
		if (sides[0].applied != sides[1].applied) return result;
		for (int p = 0; p < 2; ++p) {
			if (sides[p].session->GetStats().faulted || sides[p].frame != FRAMES) return result;
			result.corrections[p] = (int)sides[p].session->GetStats().corrections;
		}
		result.ok = true;
		return result;
	};
	int longChanges = 0, longRepeats = 0;
	for (uint32_t seed = 1; seed <= 6; ++seed) for (int hold : {4, 30, 200}) for (bool skip : {false, true}) {
		const Script scripts[2] = {script(seed * 77 + 1, hold, skip), script(seed * 91 + 5, hold, skip)};
		const auto result = play(scripts);
		EXPECT_TRUE(result.ok);
		for (int p = 0; p < 2; ++p) {
			const Script &other = scripts[1 - p];
			// A skipped sample shifts the timers: at most two wrong guesses each.
			const int allowed = other.changes + (skip ? FRAMES / 40 * 2 : 0);
			if (result.corrections[p] > allowed || getenv("T6_SHOW")) printf("hold %d skip %d: rollbacks %d, changes %d, repeats %d\n",
				hold, skip, result.corrections[p], other.changes, other.repeats);
			EXPECT_TRUE(result.corrections[p] <= allowed);
			if (hold == 200) { longChanges += other.changes; longRepeats += other.repeats; }
		}
	}
	EXPECT_TRUE(longRepeats > longChanges * 10);  // The repeats, each a rollback before, were really there.
	return true;
}

// Very high ping. The delay rule, then whole matches between two real GGPO sessions
// at ~510 ms with uneven arrival and a 200 ms hitch: Fluidity must keep full speed,
// and at 4F the waits must be spread out instead of stopping and echoing.
bool TestRollbackHighPing() {
	using namespace Tekken6Rollback;
	auto recommend = [](RollbackProfile profile, double rtt, double jitter, int limit, int previous = 0) {
		DelayControllerInputs in;
		in.profile = profile; in.netValid = true; in.rttMs = rtt; in.jitterMs = jitter;
		in.maxFrames = limit; in.previousDelay = previous;
		return RecommendRelayDelayFrames(in);
	};
	for (double rtt = 0.0; rtt <= 600.0; rtt += 5.0) for (double jitter : {0.0, 5.0, 40.0}) {
		EXPECT_TRUE(recommend(RollbackProfile::RESPONSE, rtt, jitter, 12) <= 2);
		EXPECT_TRUE(recommend(RollbackProfile::STANDARD, rtt, jitter, 12) == (rtt <= 100 ? 1 : rtt <= 133 ? 2 : rtt <= 200 ? 3 : rtt <= 233 ? 4 : 5));
		EXPECT_TRUE(recommend(RollbackProfile::STANDARD, rtt, jitter, 4) <= 4);  // Against Response.
		EXPECT_TRUE(recommend(RollbackProfile::FLUIDITY, rtt, jitter, 4) <= 4);  // Only one side on Fluidity.
		const int fluidity = recommend(RollbackProfile::FLUIDITY, rtt, jitter, 12);
		EXPECT_TRUE(fluidity <= 12 && (rtt >= HIGH_PING_MS || fluidity <= 4));
		if (jitter == 5.0 && rtt >= HIGH_PING_MS && fluidity < 12) EXPECT_TRUE(HighPingPacer::Target(rtt, jitter, fluidity) == 1.0);
	}
	// Standard and Response, or only one side on Fluidity: exactly the rules from before.
	for (int mine = 0; mine < 3; ++mine) for (int peer = -1; peer < 3; ++peer)
		EXPECT_TRUE(UsesHighPingRules((RollbackProfile)mine, peer) == (mine == 2 && peer == 2));
	for (RollbackProfile profile : {RollbackProfile::STANDARD, RollbackProfile::RESPONSE})
		for (double rtt = 0.0; rtt <= 1000.0; rtt += 10.0) for (double jitter : {0.0, 8.0, 60.0}) for (int limit : {3, 4, 12}) {
			const int before = std::max(1, std::min({limit, ProfileDelayCap(profile), NetworkDelayFrames(profile, rtt, jitter)}));
			EXPECT_EQ_INT(recommend(profile, rtt, jitter, limit), before);
			EXPECT_EQ_INT(LocalMaxDelayFrames(profile), profile == RollbackProfile::STANDARD ? 5 : 4);
		}
	{
		HighPingPacer pacer;
		for (int i = 0; i < 600; ++i) pacer.Update(1.0 + i / 60.0, true, 510.0, 8.0, 3, UsesHighPingRules(RollbackProfile::STANDARD, 2));
		EXPECT_TRUE(pacer.MaxFactorSeen() == 1.0 && pacer.Seconds() == 0.0);
		for (int i = 0; i < 600; ++i) pacer.Update(20.0 + i / 60.0, true, 510.0, 8.0, 4, UsesHighPingRules(RollbackProfile::FLUIDITY, 2));
		EXPECT_TRUE(pacer.MaxFactorSeen() > 1.3);
	}
	for (int ms : {66, 67, 100, 101, 133, 134, 200, 201, 233, 234, 900})
		EXPECT_EQ_INT(recommend(RollbackProfile::STANDARD, ms, 30, 12), ms <= 100 ? 1 : ms <= 133 ? 2 : ms <= 200 ? 3 : ms <= 233 ? 4 : 5);
	EXPECT_EQ_INT(recommend(RollbackProfile::FLUIDITY, 250, 5, 12), 4);
	EXPECT_EQ_INT(recommend(RollbackProfile::FLUIDITY, 290, 5, 12), 4);
	EXPECT_EQ_INT(recommend(RollbackProfile::FLUIDITY, 510, 8, 12), 11);
	EXPECT_EQ_INT(recommend(RollbackProfile::FLUIDITY, 60, 5, 12, 11), 10);  // Down one frame a round.
	EXPECT_EQ_INT(recommend(RollbackProfile::FLUIDITY, 510, 8, 4, 11), 4);   // At once when a side leaves Fluidity.
	DelayCapabilityMessage cap, parsed;
	DelayCapabilityMessage::Packet packet;
	cap.maxDelayFrames = 12; cap.profile = 2;
	EXPECT_TRUE(cap.Encode(&packet) && DelayCapabilityMessage::Decode(packet.data(), packet.size(), &parsed) && parsed.maxDelayFrames == 12);
	packet[5] = 13;
	EXPECT_FALSE(DelayCapabilityMessage::Decode(packet.data(), packet.size(), &parsed));
	GGPORollback::RelayStartOffer offer;
	offer.room[0] = 1; offer.epoch = 1; offer.slot = 1; offer.startLeadFrames = 60; offer.profile[0] = 1; offer.nonce[0] = 1;
	GGPORollback::RelayStartOffer::Packet offerPacket;
	offer.delayFrames = 12; EXPECT_TRUE(offer.Encode(&offerPacket));
	offer.delayFrames = 13; EXPECT_FALSE(offer.Encode(&offerPacket));

	constexpr double FRAME_MS = 1001.0 / 60.0;
	constexpr double RTT_MS = 510.0, JITTER_MS = 8.0;
	static constexpr int UPDATES = 1500;
	const uint32_t first = 5000;
	auto pressed = [](int player, uint32_t sample) {
		Input input;
		input.words[0] = (sample / (player ? 9 : 13)) * 0x9E3779B1U;
		return input;
	};
	struct Result { bool ok = false; double fps = 0.0, longestMs = 0.0; };
	auto play = [&](int delay, bool pace) {
		Result result;
		struct Side { std::vector<GGPORollback::Inputs> applied = std::vector<GGPORollback::Inputs>(UPDATES + 64); int frame = 0;
			double nextAt = 0.0, lastRun = 0.0; std::unique_ptr<GGPORollback::Session> session; } sides[2];
		for (int p = 0; p < 2; ++p) {
			auto &me = sides[p];
			GGPORollback::Callbacks callbacks;
			callbacks.save = [](int frame, std::vector<uint8_t> &token) { token.resize(4); memcpy(token.data(), &frame, 4); return true; };
			callbacks.load = [&me](const std::vector<uint8_t> &token) { memcpy(&me.frame, token.data(), 4); return true; };
			callbacks.advance = [&me](const GGPORollback::Inputs &inputs, bool) { me.applied[me.frame++] = inputs; return true; };
			GGPORollback::Config config{"ULUS10466", first, p + 1, 8, delay};
			config.nativeSampleLead = (int)NATIVE_SAMPLE_LEAD;
			me.session = std::make_unique<GGPORollback::Session>(config, callbacks);
			if (me.session->GetStats().faulted || !me.session->SeedNativeDelay()) return result;
			me.nextAt = p * 9.0;
		}
		struct Wire { double at; int to; uint32_t sample; };
		std::vector<Wire> wire;
		uint32_t dice = 99;
		auto roll = [&](double range) { dice = dice * 1664525U + 1013904223U; return (dice >> 16) / 65536.0 * range; };
		const double factor = pace ? HighPingPacer::Target(RTT_MS, JITTER_MS, delay) : 1.0;
		double settledAt = 0.0; int settledFrame = 0; bool hitched = false;
		for (double now = 0.0; now < 90000.0; now += 0.5) {
			for (int p = 0; p < 2; ++p) {
				auto &me = sides[p];
				if (now < me.nextAt || me.session->GetStats().frame >= UPDATES) continue;
				me.nextAt += FRAME_MS * factor;
				if (me.nextAt < now) me.nextAt = now + FRAME_MS * factor;
				for (size_t i = 0; i < wire.size();) {
					if (wire[i].to != p || wire[i].at > now) { ++i; continue; }
					GGPORollback::Record record;
					pressed(1 - p, wire[i].sample).ToNormalized(record.data(), record.size());
					const auto got = me.session->ReceiveNativeSample(wire[i].sample, record);
					if (got == GGPORollback::ReceiveResult::Faulted || got == GGPORollback::ReceiveResult::Invalid) return result;
					wire[i] = wire.back(); wire.pop_back();
				}
				if (p == 1 && !hitched && now > 6000.0) { hitched = true; me.nextAt = now + 200.0; continue; }
				const uint32_t sample = first + (uint32_t)me.session->GetStats().frame + NATIVE_SAMPLE_LEAD - 1;
				GGPORollback::Record local;
				pressed(p, sample).ToNormalized(local.data(), local.size());
				const auto step = me.session->Step(local);
				if (step == GGPORollback::StepResult::Waiting) continue;
				if (step != GGPORollback::StepResult::Advanced) return result;
				// Half the round trip less the frame polling that is part of the measured ping.
				wire.push_back({now + RTT_MS / 2.0 - FRAME_MS / 2.0 + roll(JITTER_MS), 1 - p, sample});
				if (p == 0) {
					if (now > 9000.0) {
						if (!settledAt) { settledAt = now; settledFrame = me.session->GetStats().frame; }
						else result.longestMs = std::max(result.longestMs, now - me.lastRun);
						result.fps = now > settledAt ? (me.session->GetStats().frame - settledFrame) * 1000.0 / (now - settledAt) : 0.0;
					}
					me.lastRun = now;
				}
			}
		}
		for (auto &me : sides) if (!me.session->Correct() || me.session->GetStats().faulted || me.session->GetStats().frame != UPDATES) return result;
		// Same match on both sides, apart from the last updates still being predicted.
		for (int f = 0; f < UPDATES - 20; ++f) if (sides[0].applied[f] != sides[1].applied[f]) return result;
		result.ok = true;
		return result;
	};
	const int delay = recommend(RollbackProfile::FLUIDITY, RTT_MS, JITTER_MS, 12);
	const Result old = play(4, false), even = play(4, true), fluidity = play(delay, true);
	const bool good = old.ok && even.ok && fluidity.ok && fluidity.fps > 59.5 && fluidity.longestMs < 35.0 &&
		even.fps > 38.0 && even.longestMs < 60.0 && old.fps < 48.0;
	if (!good || getenv("T6_SHOW")) printf("510 ms: 4F before %.1f fps, longest stop %.0f ms | 4F even %.1f fps, %.0f ms | %dF %.1f fps, %.0f ms (ok %d %d %d)\n",
		old.fps, old.longestMs, even.fps, even.longestMs, delay, fluidity.fps, fluidity.longestMs, old.ok, even.ok, fluidity.ok);
	EXPECT_TRUE(good);
	return true;
}

// The ping test before round 1: two devices with a real frame loop each, where one
// may reach the round start later and some echoes are slow. The delay must be the
// one the true ping and the profile give, every time, within the 0.85 s limit.
bool TestRollbackRoundOnePing() {
	using namespace Tekken6Rollback;
	uint32_t dice = 2463534242U;
	auto roll = [&](uint32_t n) { dice ^= dice << 13; dice ^= dice >> 17; dice ^= dice << 5; return dice % n; };
	auto delayFor = [](RollbackProfile profile, const NetConditionMeter &meter) {
		DelayControllerInputs in;
		in.profile = profile; in.netValid = meter.HasSamples(); in.maxFrames = MAX_AUTO_DELAY_FRAMES;
		in.rttMs = meter.RttMs(); in.jitterMs = meter.JitterMs();
		return RecommendRelayDelayFrames(in);
	};
	struct Case { double oneWayMs; int response, standard, fluidity; };
	int oldWrong = 0, runs = 0;
	for (const Case &c : {Case{13.0, 1, 1, 1}, Case{70.0, 2, 3, 4}}) {
		for (int lateMs = 0; lateMs <= 400; lateMs += 50) {
			for (int seed = 0; seed < 40; ++seed) {
				struct Message { double at; int to; bool pong; uint64_t nonce; };
				std::vector<Message> wire;
				PreProbeTracker tracker[2];
				NetConditionMeter firstTwo[2];
				double start[2] = {100.0 + roll(16) / 1000.0, 100.0 + (lateMs + (int)roll(16)) / 1000.0};
				double pingAt[2] = {}, doneAt[2] = {};
				uint64_t nonce = 0;
				for (int ms = 0; ms < 1400; ++ms) {
					const double now = 100.0 + ms / 1000.0;
					for (int p = 0; p < 2; ++p) {
						if (now < start[p]) continue;  // Still loading: nothing is answered.
						const int age = (int)((now - start[p]) * 1000.0 + 0.5);
						if (age % 17) continue;  // Once a frame.
						auto send = [&](bool pong, uint64_t id) {
							const double slow = roll(20) == 0 ? 0.050 : 0.0;  // 5% hiccups.
							wire.push_back({now + c.oneWayMs / 1000.0 + slow, 1 - p, pong, id});
						};
						if (!doneAt[p] && now >= pingAt[p]) {
							pingAt[p] = now + PreProbeTracker::SendIntervalSeconds;
							tracker[p].RecordSent(++nonce, now);
							send(false, nonce);
						}
						for (size_t i = 0; i < wire.size();) {
							if (wire[i].to != p || wire[i].at > now) { ++i; continue; }
							const Message got = wire[i];
							wire.erase(wire.begin() + i);
							tracker[p].NotePeer(now);
							double rtt = 0.0;
							if (!got.pong) send(true, got.nonce);
							else if (!doneAt[p] && tracker[p].MatchReply(got.nonce, now, &rtt) && firstTwo[p].Samples() < 2) firstTwo[p].AddRtt(rtt);
						}
						if (!doneAt[p] && (tracker[p].Counted() >= PreProbeTracker::WantedReplies || now - start[p] >= 0.85)) doneAt[p] = now;
					}
				}
				for (int p = 0; p < 2; ++p) {
					NetConditionMeter meter;
					EXPECT_TRUE(doneAt[p] > 0.0 && doneAt[p] - start[p] < 0.88);
					EXPECT_TRUE(tracker[p].Fill(&meter));
					EXPECT_EQ_INT(delayFor(RollbackProfile::RESPONSE, meter), c.response);
					EXPECT_EQ_INT(delayFor(RollbackProfile::STANDARD, meter), c.standard);
					if (c.oneWayMs > 50.0) EXPECT_EQ_INT(delayFor(RollbackProfile::FLUIDITY, meter), c.fluidity);
					++runs;
					oldWrong += delayFor(RollbackProfile::STANDARD, firstTwo[p]) != c.standard;
				}
			}
		}
	}
	EXPECT_TRUE(oldWrong > runs / 10);  // The old rule (first two echoes) got many of these wrong.
	{
		// 2026-12-23 14:04: 154 samples at 67 ms from the last match, then a new
		// match with the same phone over a ~475 ms server.
		EXPECT_FALSE(CanReusePing(false, true, 240.0, 154));
		EXPECT_FALSE(CanReusePing(false, true, 5.0, 154));  // Also straight after it.
		EXPECT_TRUE(CanReusePing(true, true, 5.0, 154));    // Rounds 2+ keep it.
		EXPECT_FALSE(CanReusePing(true, false, 5.0, 154));
		EXPECT_FALSE(CanReusePing(true, true, 700.0, 154));
		EXPECT_FALSE(CanReusePing(true, true, 5.0, 4));
		NetConditionMeter old, fresh;
		for (int i = 0; i < 32; ++i) old.AddRtt(67.0);
		PreProbeTracker probe;
		probe.NotePeer(50.0);
		for (int i = 0; i < 6; ++i) probe.RecordSent(i + 1, 50.0 + i * 0.05);
		double ms = 0.0;
		for (int i = 0; i < 6; ++i) EXPECT_TRUE(probe.MatchReply(i + 1, 50.0 + i * 0.05 + 0.475, &ms));
		EXPECT_TRUE(probe.Fill(&fresh));
		EXPECT_EQ_INT(delayFor(RollbackProfile::FLUIDITY, old), 2);
		EXPECT_EQ_INT(delayFor(RollbackProfile::FLUIDITY, fresh), 4);
		EXPECT_EQ_INT(delayFor(RollbackProfile::STANDARD, fresh), 4);  // 5F by the table, 4F allowed here.
		EXPECT_EQ_INT(delayFor(RollbackProfile::RESPONSE, fresh), 2);
	}
	// Only slow, uncounted echoes: the fastest is used. None at all: no guess.
	PreProbeTracker tracker;
	NetConditionMeter meter;
	double rtt = 0.0;
	EXPECT_FALSE(tracker.Fill(&meter));
	tracker.RecordSent(1, 10.0); tracker.RecordSent(2, 10.05);
	tracker.NotePeer(10.3);
	EXPECT_TRUE(tracker.MatchReply(1, 10.3, &rtt) && tracker.MatchReply(2, 10.3, &rtt));
	EXPECT_EQ_INT((int)tracker.Counted(), 0);
	EXPECT_TRUE(tracker.Fill(&meter) && meter.Samples() == 1 && std::fabs(meter.RttMs() - 250.0) < 0.1);
	return true;
}

// Catch-up after a rollback, through the real FrameTiming: no burst of very short
// pictures, including the first one after a rollback frame, which has no input
// sample (the 2026-12-23 build missed exactly that one).
bool TestRollbackCatchUp() {
	EXPECT_TRUE(std::fabs(RollbackCatchUp::Interval(0.020) - (RollbackCatchUp::Frame - 0.005)) < 1e-9);
	EXPECT_TRUE(std::fabs(RollbackCatchUp::Interval(0.001) - (RollbackCatchUp::Frame - 0.0015)) < 1e-9);
	{
		RollbackCatchUp rule;
		EXPECT_TRUE(rule.LateTarget(0.010) == 0.0 && rule.OnTimeTarget(5.0, 5.01) == 5.0);  // Nothing shown yet.
		rule.OnPresent(10.0, true);
		EXPECT_TRUE(rule.LateTarget(0.010) > 10.0115 && rule.LateTarget(0.030) == 0.0);  // Near the limit: hurry.
		EXPECT_TRUE(rule.OnTimeTarget(10.004, 10.006) > 10.0115);  // The last picture was late.
		EXPECT_TRUE(rule.OnTimeTarget(10.004, 10.017) > 10.0115 && rule.OnTimeTarget(10.004, 10.017) <= 10.017);
		EXPECT_TRUE(rule.OnTimeTarget(10.020, 10.030) == 10.020);
		rule.OnPresent(11.0, false);
		EXPECT_TRUE(rule.LateTarget(0.010) == 0.0);
	}
	const bool savedSteady = g_Config.bUltraLowLatencySteadyPresent;
	struct Restore { bool steady; ~Restore() { g_Config.bUltraLowLatencySteadyPresent = steady; FrameTiming::testLiveRollback = false; } } restore{savedSteady};
	g_Config.bUltraLowLatencySteadyPresent = true;
	FrameTiming::testLiveRollback = true;
	while (time_now_d() < 0.02) sleep_ms(1, "test-clock");
	const double step = RollbackCatchUp::Frame;
	// ull, normal work, rollback work: PC and phone, both latency modes.
	for (bool ull : {true, false}) for (double workMs : {4.0, 9.0}) {
		FrameTiming timing;
		double deadline = time_now_d(), shown = 0.0, unused = 0.0, shortest = 1.0, first = 0.0, overslept = 0.0;
		for (int i = 0; i < 24; ++i) {
			const bool rollback = i == 8;
			const double work = (rollback ? 36.0 : workMs) / 1000.0, workStart = time_now_d();
			sleep_precise(work, "test-work");
			overslept = std::max(overslept, time_now_d() - workStart - work);
			if (!rollback) timing.NoteInputSample(time_now_d() - 0.001);
			deadline += step;
			const double now = time_now_d();
			if (now < deadline) timing.DeferWaitUntil(deadline, &unused);
			else timing.NoteLateFrame(now - deadline);
			timing.PostSubmit(ull);
			const double present = time_now_d();
			timing.PostPresent();
			if (i == 9) first = present - shown;
			if (i > 8) shortest = std::min(shortest, present - shown);
			shown = present;
		}
		if (first < 0.0105 || shortest < 0.0105) printf("ull=%d work=%.0f first=%.2f ms shortest=%.2f ms\n", ull, workMs, first * 1000.0, shortest * 1000.0);
		EXPECT_TRUE(first >= 0.0105 && shortest >= 0.0105);
		const double behind = time_now_d() - deadline;
		if (behind >= 0.004) printf("ull=%d work=%.0f behind=%.2f ms, longest oversleep=%.2f ms\n", ull, workMs, behind * 1000.0, overslept * 1000.0);
		EXPECT_TRUE(behind < 0.004);  // Back on schedule: no time lost.
	}
	return true;
}

bool TestUltraLowLatencyFrameTiming() {
	// v1.0.5 Ultra Low-Latency Mode: the frame-limiter wait moves from before
	// Present to after it (before the next frame samples input). Same deadline,
	// same frame rate; only where the wait happens changes.
	std::vector<float> values;
	for (int i = 1; i <= 100; ++i) values.push_back((float)i);
	double avg = 0.0, p95 = 0.0, max = 0.0;
	SummarizeMs(values, &avg, &p95, &max);
	EXPECT_TRUE(std::fabs(avg - 50.5) < 1e-6 && p95 == 95.0 && max == 100.0);
	std::vector<float> empty;
	SummarizeMs(empty, &avg, &p95, &max);
	EXPECT_TRUE(avg == 0.0 && p95 == 0.0 && max == 0.0);

	// The input samples below are back-dated; run alone, that was before time zero.
	while (time_now_d() < 0.02) sleep_ms(1, "test-clock");
	const bool savedMode = g_Config.bUltraLowLatency;
	auto timed = [](const std::function<void()> &fn) {
		const double start = time_now_d();
		fn();
		return (time_now_d() - start) * 1000.0;
	};
	for (bool ull : {false, true}) {
		g_Config.bUltraLowLatency = ull;
		FrameTiming timing;
		double curFrameTime = 0.0;
		const double deadline = time_now_d() + 0.030;
		timing.DeferWaitUntil(deadline, &curFrameTime);
		// The emulated PSP sampled input 5 ms before the frame was submitted.
		timing.NoteInputSample(time_now_d() - 0.005);
		const double beforePresentMs = timed([&] { timing.PostSubmit(ull); });
		const double afterPresentMs = timed([&] { timing.PostPresent(); });
		if (ull) {
			// Presented at once; the wait comes after Present.
			EXPECT_TRUE(beforePresentMs < 10.0);
			EXPECT_TRUE(afterPresentMs >= 25.0);
			// Input to Present: just the work since the sample, no limiter wait.
			EXPECT_TRUE(timing.CurrentSampleToPresentMs() >= 4.0 && timing.CurrentSampleToPresentMs() < 20.0);
		} else {
			// Standard PPSSPP: the whole wait sits between the sample and Present.
			EXPECT_TRUE(beforePresentMs >= 25.0);
			EXPECT_TRUE(afterPresentMs < 10.0);
			EXPECT_TRUE(timing.CurrentSampleToPresentMs() >= 30.0);
		}
		// Either way the frame-time bookkeeping gets the same deadline.
		EXPECT_TRUE(curFrameTime == deadline);
		// A frame with no deferred wait (fast-forward, menus) never sleeps.
		EXPECT_TRUE(timed([&] { timing.PostSubmit(ull); timing.PostPresent(); }) < 10.0);
		// Every host frame is traced (latency-trace.json).
		EXPECT_EQ_INT((int)timing.TraceSize(), 2);
	}
	// Only game frames (with an input sample) are measured: a UI-only present
	// neither records latency nor joins two game frames into one interval.
	{
		g_Config.bUltraLowLatency = true;
		FrameTiming timing;
		timing.NoteInputSample(time_now_d());
		timing.PostSubmit(true); timing.PostPresent();
		const double first = timing.CurrentSampleToPresentMs();
		timing.PostSubmit(true); timing.PostPresent();  // Menu frame.
		EXPECT_TRUE(timing.CurrentSampleToPresentMs() == first);
		EXPECT_TRUE(timing.LastLatencySummary().frames == 0);
	}
	{
		// Rollback events mark the frame they happened in, and such frames go
		// to the separate rollback trace that survives returning to the menus.
		FrameTiming timing;
		timing.PostSubmit(true); timing.PostPresent();
		EXPECT_TRUE(timing.RollbackTraceSize() == 0 && (timing.LastTraceFlags() & 0x1E0) == 0);
		timing.NoteFrameEvent(FrameTiming::FRAME_CORRECTION);
		timing.NoteFrameEvent(FrameTiming::FRAME_CAPTURE);
		timing.PostSubmit(true); timing.PostPresent();
		EXPECT_TRUE(timing.RollbackTraceSize() == 1 && (timing.LastTraceFlags() & 0x1E0) == (32 | 64));
		timing.NoteFrameEvent(FrameTiming::FRAME_WAIT | FrameTiming::FRAME_PACED);
		timing.PostSubmit(true); timing.PostPresent();
		EXPECT_TRUE(timing.RollbackTraceSize() == 2 && (timing.LastTraceFlags() & 0x1E0) == (128 | 256));
		// Events are consumed: the next plain frame is not a rollback frame.
		timing.PostSubmit(true); timing.PostPresent();
		EXPECT_TRUE(timing.RollbackTraceSize() == 2 && (timing.LastTraceFlags() & 0x1E0) == 0 && timing.TraceSize() == 4);
		for (size_t i = 0; i < FrameTiming::ROLLBACK_TRACE_FRAMES + 5; ++i) {
			timing.NoteFrameEvent(FrameTiming::FRAME_CAPTURE);
			timing.PostSubmit(true); timing.PostPresent();
		}
		EXPECT_TRUE(timing.RollbackTraceSize() == FrameTiming::ROLLBACK_TRACE_FRAMES && timing.TraceSize() == FrameTiming::TRACE_FRAMES);
	}
	{
		// v1.0.6 steady present: the cushion is the 90th percentile of recent
		// work (+0.5 ms), capped at 12 ms, and 0 until 30 frames were seen.
		PresentCushion cushion;
		for (int i = 0; i < 29; ++i) cushion.Add(3.0);
		EXPECT_TRUE(cushion.Ms() == 0.0);
		cushion.Add(3.0);
		EXPECT_TRUE(std::fabs(cushion.Ms() - 3.5) < 1e-6);
		// 1 frame in 9 saves a checkpoint (8 ms): covered.
		cushion.Reset();
		for (int i = 0; i < 120; ++i) cushion.Add(i % 9 == 0 ? 8.0 : 3.0);
		EXPECT_TRUE(std::fabs(cushion.Ms() - 8.5) < 1e-6);
		// Rare huge rollback frames (3%) are not covered.
		cushion.Reset();
		for (int i = 0; i < 120; ++i) cushion.Add(i % 30 == 0 ? 60.0 : 3.0);
		EXPECT_TRUE(std::fabs(cushion.Ms() - 3.5) < 1e-6);
		// A slow device never holds a frame longer than 12 ms; old samples roll out.
		for (int i = 0; i < 120; ++i) cushion.Add(15.0);
		EXPECT_TRUE(cushion.Ms() == PresentCushion::MAX_MS && cushion.Count() == PresentCushion::WINDOW);
		cushion.Add(-1.0); cushion.Add(5000.0);
		EXPECT_TRUE(cushion.Count() == PresentCushion::WINDOW);
	}
	for (bool steady : {false, true}) {
		// Real timing: after 30 frames of ~11 ms work, a 1 ms frame is held to
		// ~11.5 ms after its start (steady on), or presented at once (off). The
		// wait after Present still ends at the same deadline.
		const bool savedSteady = g_Config.bUltraLowLatencySteadyPresent;
		g_Config.bUltraLowLatency = true;
		g_Config.bUltraLowLatencySteadyPresent = steady;
		FrameTiming timing;
		double curFrameTime = 0.0;
		auto frame = [&](double workMs, double periodMs) {
			const double start = time_now_d();
			timing.DeferWaitUntil(start + periodMs / 1000.0, &curFrameTime);
			sleep_precise(workMs / 1000.0, "test-work");
			const double submit = time_now_d();
			timing.PostSubmit(true);
			const double held = (time_now_d() - submit) * 1000.0;
			timing.PostPresent();
			return held;
		};
		frame(0.0, 1.0);  // sets the first frame start
		for (int i = 0; i < 30; ++i) frame(11.0, 13.0);
		const double held = frame(1.0, 20.0);
		if (steady ? !(held >= 8.0 && held < 16.0 && timing.CurrentCushionMs() >= 11.0) : !(held < 4.0 && timing.CurrentCushionMs() == 0.0))
			printf("steady=%d held=%.2f ms cushion=%.2f ms\n", steady, held, timing.CurrentCushionMs());
		EXPECT_TRUE(steady ? (held >= 8.0 && held < 16.0 && timing.CurrentCushionMs() >= 11.0) : (held < 4.0 && timing.CurrentCushionMs() == 0.0));
		// Never held past the frame's own deadline (1 ms before it).
		const double start = time_now_d();
		timing.DeferWaitUntil(start + 0.003, &curFrameTime);
		timing.PostSubmit(true);
		EXPECT_TRUE((time_now_d() - start) * 1000.0 < 7.0);
		timing.PostPresent();
		g_Config.bUltraLowLatencySteadyPresent = savedSteady;
	}
	g_Config.bUltraLowLatency = savedMode;
	return true;
}

bool TestRelayNetSim() {
	// v1.0.5 network test simulator: held datagrams leave on time with nothing
	// sent after them (the 2026-11-11 test stop: a held next-round reply was
	// never sent), never overtake each other, and still go out before a close.
	using HostSocket = decltype(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
	struct Fixture {
		HostSocket listener = INVALID_SOCKET, conn = INVALID_SOCKET;
		void *handle = nullptr;
		std::atomic<bool> ticking{false};
		std::thread tick;
		~Fixture() {
			ticking.store(false);
			if (tick.joinable()) tick.join();
			aemu_post_office_set_send_netsim(0, 0);
			if (handle) pdp_delete(handle);
			for (auto s : {listener, conn}) if (s != INVALID_SOCKET) closesocket(s);
#ifdef _WIN32
			if (network) WSACleanup();
#endif
		}
#ifdef _WIN32
		bool network = false;
#endif
	} f;
#ifdef _WIN32
	WSADATA data{};
	EXPECT_EQ_INT(WSAStartup(MAKEWORD(2, 2), &data), 0);
	f.network = true;
#endif
	auto readAll = [](HostSocket s, void *buffer, int size) {
		char *p = (char *)buffer;
		while (size > 0) { const int r = recv(s, p, size, 0); if (r <= 0) return false; p += r; size -= r; }
		return true;
	};
	f.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(bind(f.listener, (sockaddr *)&address, sizeof(address)), 0);
	socklen_t length = sizeof(address);
	EXPECT_EQ_INT(getsockname(f.listener, (sockaddr *)&address, &length), 0);
	EXPECT_EQ_INT(listen(f.listener, 4), 0);
	aemu_post_office_init();
	aemu_post_office_set_pdp_revive(false);
	const aemu_post_office_sock_addr server{address.sin_addr.s_addr, address.sin_port};
	const char mac[6] = {2, 4, 6, 8, 10, 16};
	int state = -1;
	f.handle = pdp_create_v4(&server, mac, 10005, &state);
	EXPECT_TRUE(state == AEMU_POSTOFFICE_CLIENT_OK && f.handle);
	aemu_postoffice_init init{};
	f.conn = accept(f.listener, nullptr, nullptr);
	EXPECT_TRUE(f.conn != INVALID_SOCKET && readAll(f.conn, &init, sizeof(init)));
#ifdef _WIN32
	DWORD timeout = 3000;
#else
	timeval timeout{3, 0};
#endif
	setsockopt(f.conn, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
	f.ticking.store(true);
	f.tick = std::thread([&f] {
		while (f.ticking.load()) {
			aemu_post_office_netsim_tick();
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	});
	const char peer[6] = {1, 2, 3, 4, 5, 6};
	auto send1 = [&](uint32_t seq) {
		return pdp_send(f.handle, peer, 10001, (const char *)&seq, 4, true) == AEMU_POSTOFFICE_CLIENT_OK;
	};
	auto receive1 = [&](uint32_t *seq) {
		aemu_postoffice_pdp h{};
		return readAll(f.conn, &h, sizeof(h)) && h.size == 4 && readAll(f.conn, seq, 4);
	};
	uint32_t seq = 0;

	// 1. One held datagram, nothing after it: it still leaves after ~150 ms.
	aemu_post_office_set_send_netsim(150, 0);
	double sent = time_now_d();
	EXPECT_TRUE(send1(1));
	EXPECT_TRUE(receive1(&seq));
	double waited = time_now_d() - sent;
	EXPECT_TRUE(seq == 1 && waited >= 0.14 && waited < 1.0);

	// 2. A send after the spike ends does not overtake the held one.
	aemu_post_office_set_send_netsim(300, 0);
	EXPECT_TRUE(send1(2));
	aemu_post_office_set_send_netsim(0, 0);
	EXPECT_TRUE(send1(3));
	EXPECT_TRUE(receive1(&seq) && seq == 2);
	EXPECT_TRUE(receive1(&seq) && seq == 3);
	// Queue empty and simulator off again: sends go straight out.
	sent = time_now_d();
	EXPECT_TRUE(send1(4));
	EXPECT_TRUE(receive1(&seq) && seq == 4 && time_now_d() - sent < 0.1);

	// 3. Closing with held datagrams sends them first, in order.
	f.ticking.store(false);
	f.tick.join();
	aemu_post_office_set_send_netsim(200, 0);
	EXPECT_TRUE(send1(5));
	EXPECT_TRUE(send1(6));
	pdp_delete(f.handle);
	f.handle = nullptr;
	EXPECT_TRUE(receive1(&seq) && seq == 5);
	EXPECT_TRUE(receive1(&seq) && seq == 6);
	aemu_post_office_set_send_netsim(0, 0);
	return true;
}

bool TestRelayCrowdedLobby() {
	// v1.0.4: a crowded Battle Lobby. The relay closes a session once ~500 KB
	// waits for it. The pump keeps reading while the game reads nothing, drops
	// old lobby datagrams when the client buffer is full (never the oldest
	// one, never T6RC controls) and leaves stream errors to the game's receive.
	using HostSocket = decltype(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
	struct Fixture {
		HostSocket listener = INVALID_SOCKET, conn = INVALID_SOCKET;
		void *handle = nullptr;
		std::atomic<bool> pumping{false};
		std::thread pump;
		void StartPump() {
			pumping.store(true);
			pump = std::thread([this] {
				while (pumping.load()) {
					aemu_post_office_pdp_pump();
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			});
		}
		void StopPump() {
			pumping.store(false);
			if (pump.joinable()) pump.join();
		}
		~Fixture() {
			StopPump();
			if (handle) pdp_delete(handle);
			for (auto s : {listener, conn}) if (s != INVALID_SOCKET) closesocket(s);
			aemu_post_office_set_pdp_keep_magic(nullptr);
#ifdef _WIN32
			if (network) WSACleanup();
#endif
		}
#ifdef _WIN32
		bool network = false;
#endif
	} f;
#ifdef _WIN32
	WSADATA data{};
	EXPECT_EQ_INT(WSAStartup(MAKEWORD(2, 2), &data), 0);
	f.network = true;
#endif
	auto readAll = [](HostSocket s, void *buffer, int size) {
		char *p = (char *)buffer;
		while (size > 0) { const int r = recv(s, p, size, 0); if (r <= 0) return false; p += r; size -= r; }
		return true;
	};
	auto writeAll = [](HostSocket s, const void *buffer, int size) {
		const char *p = (const char *)buffer;
		while (size > 0) { const int r = send(s, p, size, MSG_NOSIGNAL); if (r <= 0) return false; p += r; size -= r; }
		return true;
	};
	f.listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	sockaddr_in address{}; address.sin_family = AF_INET; address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	EXPECT_EQ_INT(bind(f.listener, (sockaddr *)&address, sizeof(address)), 0);
	socklen_t length = sizeof(address);
	EXPECT_EQ_INT(getsockname(f.listener, (sockaddr *)&address, &length), 0);
	EXPECT_EQ_INT(listen(f.listener, 4), 0);
	aemu_post_office_init();
	aemu_post_office_set_pdp_revive(false);
	static const char keepMagic[4] = {'T', '6', 'R', 'C'};
	aemu_post_office_set_pdp_keep_magic(keepMagic);
	const aemu_post_office_sock_addr server{address.sin_addr.s_addr, address.sin_port};
	const char mac[6] = {2, 4, 6, 8, 10, 14};
	int state = -1;
	f.handle = pdp_create_v4(&server, mac, 10004, &state);
	EXPECT_TRUE(state == AEMU_POSTOFFICE_CLIENT_OK && f.handle);
	aemu_postoffice_init init{};
	f.conn = accept(f.listener, nullptr, nullptr);
	EXPECT_TRUE(f.conn != INVALID_SOCKET && readAll(f.conn, &init, sizeof(init)));

	// One relay datagram: 4-byte tag, 4-byte sequence, filler.
	auto datagram = [&](const char *tag, uint32_t seq, uint32_t size) {
		std::vector<char> bytes(sizeof(aemu_postoffice_pdp) + size, (char)(seq & 0x7F));
		aemu_postoffice_pdp h{}; memcpy(h.addr, "\x01\x02\x03\x04\x05\x06", 6); h.port = 10001; h.size = size;
		memcpy(bytes.data(), &h, sizeof(h));
		memcpy(bytes.data() + sizeof(h), tag, 4);
		memcpy(bytes.data() + sizeof(h) + 4, &seq, 4);
		return bytes;
	};
	auto waitReceived = [&](unsigned int total) {
		struct aemu_post_office_pdp_stats stats{};
		const double deadline = time_now_d() + 10.0;
		while (time_now_d() < deadline) {
			if (aemu_post_office_pdp_stats(f.handle, &stats) && stats.received_bytes >= total) return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return false;
	};

	// 1. 600 lobby datagrams of 1000 bytes (~600 KB, more than the relay lets
	// wait) while the game reads nothing. Datagram 1 is a T6RC control.
	const int COUNT = 600;
	unsigned int total = 0;
	f.StartPump();
	for (int seq = 0; seq < COUNT; ++seq) {
		auto bytes = datagram(seq == 1 ? "T6RC" : "LOBY", (uint32_t)seq, 1000);
		EXPECT_TRUE(writeAll(f.conn, bytes.data(), (int)bytes.size()));
		total += (unsigned int)bytes.size();
	}
	EXPECT_TRUE(waitReceived(total));
	f.StopPump();
	struct aemu_post_office_pdp_stats stats{};
	EXPECT_TRUE(aemu_post_office_pdp_stats(f.handle, &stats));
	EXPECT_TRUE(!stats.dead && stats.failures == 0);
	EXPECT_TRUE(stats.dropped_datagrams > 0);
	EXPECT_TRUE(stats.pumped_bytes > 0);
	EXPECT_TRUE(stats.queued_bytes <= stats.limit_bytes && stats.peak_queued_bytes <= AEMU_POSTOFFICE_PDP_RECV_BUF);
	EXPECT_EQ_INT(stats.limit_bytes, AEMU_POSTOFFICE_PDP_RECV_BUF);
	{
		// The oldest and the control datagram survive; the rest is the newest
		// lobby traffic, in order, ending with the last one sent.
		char buffer[2048], from[6]; int port = 0;
		std::vector<uint32_t> lobby;
		bool sawControl = false, ordered = true;
		int reads = 0;
		while (true) {
			int bytes = sizeof(buffer);
			const int status = pdp_recv(f.handle, from, &port, buffer, &bytes, true);
			if (status == AEMU_POSTOFFICE_CLIENT_SESSION_WOULD_BLOCK) break;
			EXPECT_EQ_INT(status, AEMU_POSTOFFICE_CLIENT_OK);
			EXPECT_EQ_INT(bytes, 1000);
			uint32_t seq = 0; memcpy(&seq, buffer + 4, 4);
			if (memcmp(buffer, "T6RC", 4) == 0) {
				EXPECT_EQ_INT(reads, 1);
				EXPECT_EQ_INT((int)seq, 1);
				sawControl = true;
			} else {
				if (!lobby.empty() && seq <= lobby.back()) ordered = false;
				lobby.push_back(seq);
			}
			++reads;
		}
		EXPECT_TRUE(sawControl && ordered && !lobby.empty());
		EXPECT_EQ_INT((int)lobby.front(), 0);
		EXPECT_EQ_INT((int)lobby.back(), COUNT - 1);
		EXPECT_EQ_INT((int)(lobby.size() + stats.dropped_datagrams), COUNT - 1);
		EXPECT_EQ_INT(pdp_peek_next_size(f.handle), 0);
		EXPECT_EQ_INT(pdp_buffered_data_size(f.handle), 0);
	}

	// 2. The game peeked a datagram's size, then the lobby filled the buffer
	// before it read it: the receive still returns that same datagram.
	{
		auto first = datagram("PEEK", 7000, 600);
		EXPECT_TRUE(writeAll(f.conn, first.data(), (int)first.size()));
		total += (unsigned int)first.size();
		int peeked = 0;
		for (int i = 0; i < 500 && peeked != 600; ++i) {
			peeked = pdp_peek_next_size(f.handle);
			if (peeked != 600) std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		EXPECT_EQ_INT(peeked, 600);
		const unsigned int droppedBefore = stats.dropped_datagrams;
		f.StartPump();
		for (int seq = 0; seq < 300; ++seq) {
			auto bytes = datagram("LOBY", 8000 + (uint32_t)seq, 1000);
			EXPECT_TRUE(writeAll(f.conn, bytes.data(), (int)bytes.size()));
			total += (unsigned int)bytes.size();
		}
		EXPECT_TRUE(waitReceived(total));
		f.StopPump();
		EXPECT_TRUE(aemu_post_office_pdp_stats(f.handle, &stats));
		EXPECT_TRUE(stats.dropped_datagrams > droppedBefore);
		char buffer[2048], from[6]; int port = 0, bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_OK);
		uint32_t seq = 0; memcpy(&seq, buffer + 4, 4);
		EXPECT_TRUE(bytes == 600 && memcmp(buffer, "PEEK", 4) == 0 && seq == 7000);
		while (true) {
			bytes = sizeof(buffer);
			if (pdp_recv(f.handle, from, &port, buffer, &bytes, true) != AEMU_POSTOFFICE_CLIENT_OK) break;
		}
		memcpy(&seq, buffer + 4, 4);
		EXPECT_EQ_INT((int)seq, 8299);
	}

	// 3. The relay drops the connection while only the pump is reading: the
	// pump records it and leaves the session alone; the game's next receive
	// ends it (revive is off here).
	{
		linger l{1, 0};
		setsockopt(f.conn, SOL_SOCKET, SO_LINGER, (const char *)&l, sizeof(l));
		closesocket(f.conn); f.conn = INVALID_SOCKET;
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		for (int i = 0; i < 5; ++i) aemu_post_office_pdp_pump();
		EXPECT_TRUE(aemu_post_office_pdp_stats(f.handle, &stats));
		EXPECT_TRUE(!stats.dead && stats.failures == 1);
		char buffer[64], from[6]; int port = 0, bytes = sizeof(buffer);
		EXPECT_EQ_INT(pdp_recv(f.handle, from, &port, buffer, &bytes, true), AEMU_POSTOFFICE_CLIENT_SESSION_DEAD);
		EXPECT_TRUE(aemu_post_office_pdp_stats(f.handle, &stats));
		EXPECT_TRUE(stats.dead && stats.failures == 1);
		EXPECT_TRUE(aemu_post_office_pdp_pump() >= 0);  // Skips the ended session.
	}

	// 4. A lower limit is clamped so the kept oldest datagram plus a new one fit.
	aemu_post_office_pdp_set_recv_limit(f.handle, 100);
	EXPECT_TRUE(aemu_post_office_pdp_stats(f.handle, &stats));
	EXPECT_EQ_INT(stats.limit_bytes, 2 * ((int)sizeof(aemu_postoffice_pdp) + AEMU_POSTOFFICE_PDP_BLOCK_MAX));
	return true;
}

// 2026-12-25 (Vivo): the sound of a match with a bad connection spell. The game makes a
// quarter of the sound during a stop, and afterwards short rollbacks hold it up. The output
// may go quiet for the stop, once, and must then play on without breaking up again.
bool TestRollbackAudioStops() {
	StereoResampler resampler;
	std::vector<s32> frame(735 * 2, 8000);  // one game frame of a steady sound
	std::vector<s16> out(256 * 2);          // 5.8 ms device callbacks, as on the phones and the PC
	double nextFrame = 0.0, now = 0.0;
	int gaps = 0, gapsAfter = 0, quietAfter = 0;
	bool sounding = false;
	auto run = [&](double seconds, double speed, double hiccupEvery, bool after) {
		const double end = now + seconds;
		double hiccup = now + hiccupEvery, held = 0.0;
		nextFrame = std::max(nextFrame, now);
		for (; now < end; now += 256.0 / 44100.0) {
			if (hiccupEvery > 0.0 && now >= hiccup) { hiccup += hiccupEvery; held = now + 0.045; }  // a rollback
			if (now >= held) {
				for (; nextFrame <= now; nextFrame += 1.0 / (60.0 * speed))
					resampler.PushSamples(frame.data(), 735, 1.0f);
			}
			resampler.SetRollbackState(true, speed < 1.0);
			resampler.Mix(out.data(), 256, false, 44100);
			int quiet = 0;
			for (int i = 0; i < 256; ++i) {
				const bool sound = out[i * 2] > 4000;
				if (sounding && !sound) { ++gaps; if (after) ++gapsAfter; }
				sounding = sound;
				if (!sound) ++quiet;
			}
			if (after) quietAfter += quiet;
		}
	};
	run(6.0, 1.0, 0.0, false);  // a clean match fills the buffer
	gaps = 0;
	run(3.0, 1.0, 0.5, false);
	const int gapsBefore = gaps;
	run(1.0, 0.25, 0.0, false);
	const int gapsStop = gaps - gapsBefore;
	run(5.0, 1.0, 0.5, true);
	printf("sound breaks: %d in play, %d in the stop, %d after it (%d ms quiet)\n", gapsBefore, gapsStop, gapsAfter, quietAfter * 10 / 441);
	EXPECT_EQ_INT(gapsBefore, 0);
	EXPECT_TRUE(gapsStop <= 1);
	EXPECT_EQ_INT(gapsAfter, 0);
	EXPECT_TRUE(quietAfter * 10 / 441 <= 120);  // the last bit of the stop, then nothing
	return true;
}

bool TestRollbackAudioSplice() {
	auto maxStep = [](const std::vector<s16> &out) {
		int step = 0;
		for (size_t i = 2; i < out.size(); i += 2)
			step = std::max(step, std::abs((int)out[i] - (int)out[i - 2]));
		return step;
	};
	// Predicted +12000 is queued (~46 ms). The replay's corrected sound for the
	// newest 256 of those samples is -12000, and live output continues at -12000.
	auto run = [&](bool replace, bool *changed) {
		StereoResampler resampler;
		std::vector<s32> before(2048 * 2, 12000), tail(256 * 2, -12000), after(512 * 2, -12000);
		resampler.PushSamples(before.data(), 2048, 1.0f);
		if (replace)
			*changed = resampler.ReplaceRecentSamples(tail.data(), 256, 1.0f);
		resampler.PushSamples(after.data(), 512, 1.0f);
		std::vector<s16> out(2400 * 2);
		resampler.Mix(out.data(), 2400, false, 44100);
		return maxStep(out);
	};
	{
		// 2026-12-25: a real wave, game-sized blocks and a running device. The replay of a
		// rollback that changed nothing must not touch the queued sound.
		StereoResampler wave;
		std::vector<s32> history, block(64 * 2);
		std::vector<s16> device(480 * 2);
		int made = 0, touched = 0, tried = 0;
		wave.SetRollbackState(true, false);
		for (int frame = 0; frame < 600; ++frame) {
			for (int b = 0; b < 11 + (frame & 1); ++b) {
				for (int i = 0; i < 64; ++i, ++made)
					block[i * 2] = block[i * 2 + 1] = (int)(9000.0 * sin(made * 0.05) + 3000.0 * sin(made * 0.31));
				wave.PushSamples(block.data(), 64, 1.0f);
				history.insert(history.end(), block.begin(), block.end());
			}
			wave.Mix(device.data(), 480, false, 44100);
			wave.Mix(device.data(), (frame & 1) ? 288 : 224, false, 44100);
			if (frame > 60 && frame % 7 == 0) {
				++tried;
				touched += wave.ReplaceRecentSamples(history.data() + history.size() - 256 * 2, 256, 1.0f) ? 1 : 0;
			}
		}
		printf("identical replays that changed the sound: %d of %d\n", touched, tried);
		EXPECT_EQ_INT(touched, 0);
	}
	bool changed = false;
	const int plain = run(false, &changed);
	const int replaced = run(true, &changed);
	EXPECT_TRUE(plain >= 20000);    // A straight jump of ~24000.
	EXPECT_TRUE(replaced <= 400);   // Spread over 256 samples: ~94 per sample.
	EXPECT_TRUE(changed);
	{
		// Unchanged sound after a rollback: nothing is touched.
		StereoResampler resampler;
		std::vector<s32> before(2048 * 2, 5000), same(256 * 2, 5000);
		resampler.PushSamples(before.data(), 2048, 1.0f);
		EXPECT_TRUE(!resampler.ReplaceRecentSamples(same.data(), 256, 1.0f));
	}
	{
		GranularMixer granular;
		std::vector<s32> before(1000 * 2, 5000), same(256 * 2, 5000), other(256 * 2, -5000);
		granular.PushSamples(before.data(), 1000, 1.0f);
		EXPECT_TRUE(!granular.ReplaceRecentSamples(same.data(), 256, 1.0f));
		EXPECT_TRUE(granular.ReplaceRecentSamples(other.data(), 256, 1.0f));
		EXPECT_TRUE(!granular.ReplaceRecentSamples(other.data(), 256, 1.0f));
	}
	return true;
}

// v1.0.7 (2026-12-20): frame-advantage balancing from measured arrival lateness.
// PC vs Vivo: PC saw the Vivo's inputs 4.9 frames late, the Vivo saw the PC's
// 1.9 frames early: the PC is ~3.4 frames ahead and must slow (capped at 3%);
// the Vivo must not. Inside the 1-frame dead zone or with a stale peer, nobody slows.
// 2026-12-22 playability pass: inputs that never change after they were sent,
// two games pulled back together, no false slow device, even round starts.
// 2026-12-25: packets recorded between two rounds of Tekken 6.
bool TestRollbackRoundSync() {
	using Tekken6Rollback::RoundSyncPacket;
	const auto bytes = [](const char *hex) {
		std::vector<uint8_t> out;
		for (; hex[0] && hex[1]; hex += 2) out.push_back((uint8_t)strtoul(std::string(hex, 2).c_str(), nullptr, 16));
		return out;
	};
	const auto numbers = [](const std::vector<uint8_t> &p) { return RoundSyncPacket::ReadyNumbers(p.data(), p.size()); };
	const auto one = bytes("260000000001000000000100180095362f0000000100edfeadde000000000d000000afbeadde");
	EXPECT_TRUE(numbers(one) == std::vector<uint16_t>{0x3695});
	// A keep-alive and a "ready" in one packet.
	const auto two = bytes("360000000001000000000200100000000f00000010000000" "0000afbe" "180093362f0000000100edfeadde000000000d000000afbeadde");
	EXPECT_TRUE(numbers(two) == std::vector<uint16_t>{0x3693});
	// A keep-alive and an answer need nothing back.
	EXPECT_TRUE(numbers(bytes("1e0000000001000000000100100000000f000000100000000000afbeadde")).empty());
	const auto answer = bytes("1c00000000010000000001000e0000000100000002009336afbeadde");
	EXPECT_TRUE(numbers(answer).empty());
	const auto made = RoundSyncPacket::AnswerTo(0x3693);
	EXPECT_TRUE(std::vector<uint8_t>(made.begin(), made.end()) == answer);
	// Cut, damaged or foreign packets are left alone.
	for (size_t size = 0; size < two.size(); ++size)
		EXPECT_TRUE(RoundSyncPacket::ReadyNumbers(two.data(), size).empty());
	for (size_t at : { size_t(0), size_t(5), size_t(10), size_t(12), size_t(16), one.size() - 3, one.size() - 1 }) {
		auto bad = one; bad[at] ^= 0x40;
		EXPECT_TRUE(numbers(bad).empty());
	}
	return true;
}

bool TestRollbackPhaseAndInputs() {
	using namespace Tekken6Rollback;
	const double step = 1.001 / 60.0;
	auto inputAt = [](uint32_t sequence) {
		Input input;
		input.words[0] = 0x100 + sequence; input.words[3] = sequence & 0xF; input.auxiliary = sequence & 1;
		return input;
	};
	auto datagram = [&](uint32_t first, uint32_t changed, bool privateRoom) {
		Batch batch; batch.tag = 7; batch.sequence = first; batch.count = 8;
		for (uint32_t i = 0; i < 8; ++i) {
			batch.inputs[i] = inputAt(first + i);
			if (first + i == changed) { batch.inputs[i].words[0] ^= 0x8000; batch.inputs[i].auxiliary ^= 1; }
		}
		const size_t body = Batch::MAX_BYTES;
		std::vector<uint8_t> packet(12 + 12 + body + 2);
		auto half = [&](size_t at, uint16_t value) { packet[at] = uint8_t(value); packet[at + 1] = uint8_t(value >> 8); };
		half(4, 0x100); half(10, 1); half(12, uint16_t(12 + body)); half(16, 5); half(22 + body, 0xBEAF); half(24 + body, 0xDEAD);
		size_t written = 0;
		batch.Encode(packet.data() + 22, body, &written);
		WriteWord(packet.data(), uint32_t(packet.size()));
		if (privateRoom) {
			std::vector<uint8_t> header(32);
			WriteWord(header.data(), 0x50473654); WriteWord(header.data() + 4, 0x2001); WriteWord(header.data() + 28, uint32_t(packet.size()));
			packet.insert(packet.begin(), header.begin(), header.end());
		}
		return packet;
	};
	// Input ledger: a record re-sampled by a rollback replay goes out unchanged.
	for (bool privateRoom : {false, true}) {
		LocalInputLedger ledger;
		auto sent = datagram(2733, UINT32_MAX, privateRoom);
		const auto original = sent;
		EXPECT_EQ_INT((int)ledger.PinPacket(sent.data(), sent.size(), 7, 60), 0);
		EXPECT_TRUE(sent == original);
		auto resend = datagram(2734, 2738, privateRoom);
		EXPECT_FALSE(resend == datagram(2734, UINT32_MAX, privateRoom));
		EXPECT_EQ_INT((int)ledger.PinPacket(resend.data(), resend.size(), 7, 60), 1);
		EXPECT_TRUE(resend == datagram(2734, UINT32_MAX, privateRoom));
		EXPECT_TRUE(ledger.Restored() == 1 && ledger.LastRestored() == 2738);
		// Another dispatcher tag and start-up records are not ours to change.
		auto other = datagram(2734, 2738, privateRoom);
		const auto untouched = other;
		EXPECT_EQ_INT((int)ledger.PinPacket(other.data(), other.size(), 8, 60), 0);
		EXPECT_EQ_INT((int)ledger.PinPacket(other.data(), other.size(), 7, 3000), 0);
		EXPECT_TRUE(other == untouched);
		// Truncated datagrams are left alone.
		EXPECT_EQ_INT((int)ledger.PinPacket(other.data(), other.size() - 1, 7, 60), 0);
	}
	{
		// The version this game used first also wins, across the ring and 2^32.
		LocalInputLedger ledger;
		for (uint32_t i = 0; i < 2000; ++i) {
			const uint32_t sequence = 0xFFFFFC00U + i;
			Input first = inputAt(sequence), again = first;
			EXPECT_FALSE(ledger.Pin(sequence, &first));
			again.words[1] = 5;
			EXPECT_TRUE(ledger.Pin(sequence, &again) && again == first);
		}
		// A retransmission older than the ledger cannot evict a newer record.
		Input old = inputAt(1), newest = inputAt(0xFFFFFC00U + 1999);
		EXPECT_FALSE(ledger.Pin(0xFFFFFC00U + 1999 - LocalInputLedger::CAPACITY, &old));
		newest.words[2] = 9;
		EXPECT_TRUE(ledger.Pin(0xFFFFFC00U + 1999, &newest) && newest == inputAt(0xFFFFFC00U + 1999));
	}
	// The 2026-12-21 match end: the opponent refuses a changed resend. With the
	// ledger the same resend is an ordinary duplicate.
	for (bool pinned : {false, true}) {
		GGPORollback::Callbacks callbacks;
		callbacks.save = [](int, std::vector<uint8_t> &token) { token.assign(4, 1); return true; };
		callbacks.load = [](const std::vector<uint8_t> &) { return true; };
		callbacks.advance = [](const GGPORollback::Inputs &, bool) { return true; };
		GGPORollback::Session receiver({"ULUS10466", 100, 2, 8, 1}, callbacks);
		EXPECT_TRUE(receiver.SeedNativeDelay());
		LocalInputLedger sender;
		auto first = datagram(100, UINT32_MAX, false), second = datagram(101, 104, false);
		sender.PinPacket(first.data(), first.size(), 7, 100);
		if (pinned) sender.PinPacket(second.data(), second.size(), 7, 100);
		GGPORollback::PacketReceiveStats counts;
		EXPECT_TRUE(receiver.ReceiveNativeSamplePacket(first.data(), first.size(), 7, &counts) == GGPORollback::PacketReceiveResult::Processed);
		EXPECT_EQ_INT((int)counts.accepted, 8);
		const auto result = receiver.ReceiveNativeSamplePacket(second.data(), second.size(), 7, &counts);
		EXPECT_TRUE(result == (pinned ? GGPORollback::PacketReceiveResult::Processed : GGPORollback::PacketReceiveResult::Faulted));
		EXPECT_TRUE(receiver.GetStats().faulted == !pinned);
	}
	// Two games 2.7 frames apart (the split seen on 12-21) meet again; neither
	// side ever changes speed by more than 1%, and both rest once together.
	struct Outcome { double gap, slowest, fastest, seconds, behindFastest; };
	auto converge = [&](double startGap, bool aheadCan, bool behindCan, double drift) {
		PhaseNudge ahead, behind;
		double now = 10.0, gap = startGap, smooth = startGap, slowest = 1.0, fastest = 1.0, met = -1.0, behindFastest = 1.0;
		std::deque<double> wire(24, startGap);  // reports arrive ~0.4 s late
		for (int i = 0; i < 60 * 25; ++i) {
			now += step;
			smooth += (gap - smooth) * std::min(1.0, step);
			wire.push_back(smooth); const double seen = wire.front(); wire.pop_front();
			const double a = ahead.Update(now, true, seen, aheadCan, true), b = behind.Update(now, true, -seen, behindCan, true);
			gap += 1.0 / a - 1.0 / b + drift * step;
			slowest = std::max({slowest, a, b}); fastest = std::min({fastest, a, b});
			behindFastest = std::min(behindFastest, b);
			if (met < 0.0 && std::abs(gap) < 1.0) met = now - 10.0;
		}
		return Outcome{gap, slowest, fastest, met, behindFastest};
	};
	{
		const auto pcs = converge(2.7, true, true, 0.0);
		EXPECT_TRUE(std::abs(pcs.gap) < 0.7 && pcs.seconds > 0.0 && pcs.seconds < 5.0);
		EXPECT_TRUE(pcs.slowest <= 1.0 + PhaseNudge::MaxChange + 1e-9 && pcs.fastest >= 1.0 - PhaseNudge::MaxChange - 1e-9);
		// A phone that cannot run faster: the other side does its half alone.
		const auto phone = converge(2.7, true, false, 0.0);
		EXPECT_TRUE(std::abs(phone.gap) < 0.7 && phone.seconds > 0.0 && phone.seconds < 8.0 && phone.behindFastest == 1.0);
		// A slow phone that keeps losing 0.4 frames per second is still held close.
		const auto slowPhone = converge(2.7, true, false, 0.4);
		EXPECT_TRUE(slowPhone.gap > 0.0 && slowPhone.gap < 1.6);
	}
	{
		// A phone losing 0.8 frames per second: 1% could not hold it, 2% does, and
		// two PCs that start apart close the gap without ever going past 1%.
		const auto struggling = converge(1.3, true, false, 0.8);
		EXPECT_TRUE(struggling.gap > 0.0 && struggling.gap < 1.5);
		EXPECT_TRUE(struggling.slowest > 1.0 + PhaseNudge::MaxChange && struggling.slowest <= 1.0 + PhaseNudge::StrongChange + 1e-9);
		EXPECT_TRUE(converge(1.7, true, true, 0.0).slowest <= 1.0 + PhaseNudge::MaxChange + 1e-9);
	}
	{
		// Small gaps, unknown gaps and menus never change the speed.
		PhaseNudge nudge; double now = 1.0;
		for (int i = 0; i < 300; ++i) { now += step; EXPECT_TRUE(nudge.Update(now, true, i & 1 ? 0.5 : -0.5, true, true) == 1.0); }
		for (int i = 0; i < 300; ++i) { now += step; EXPECT_TRUE(nudge.Update(now, false, 5.0, true, true) == 1.0); }
		for (int i = 0; i < 120; ++i) { now += step; nudge.Update(now, true, 5.0, true, true); }
		EXPECT_TRUE(nudge.Factor() > 1.009);
		EXPECT_TRUE(nudge.Update(now + step, true, 5.0, true, false) == 1.0);
		for (int i = 0; i < 120; ++i) { now += step; nudge.Update(now, true, -5.0, false, true); }
		EXPECT_TRUE(nudge.Factor() == 1.0);
	}
	// One 150 ms hiccup is not a slow device, and an old reading expires.
	{
		LocalPaceMeter meter; DevicePerfMonitor monitor; double now = 1.0;
		for (int i = 0; i < 240; ++i) {
			const double work = i == 100 ? 95.0 : 4.5;
			now += std::max(step, work / 1000.0);
			meter.OnFrame(true, now, step, false, work);
			monitor.OnFrame(true, work, now, step, false, 1);
			EXPECT_TRUE(meter.CapabilityFps() == LocalPaceMeter::FullSpeed);
			const auto snap = monitor.Read(now);
			EXPECT_TRUE(!snap.valid || snap.tier == DevicePerfTier::FAST);
		}
		// Really slow (22 ms per frame): still reported, then every frame carries
		// rollback work, no window fills, and the reading is dropped after 5 s.
		for (int i = 0; i < 130; ++i) { now += 0.022; meter.OnFrame(true, now, step, false, 22.0); }
		EXPECT_TRUE(meter.CapabilityFps() < 50.0);
		for (int i = 0; i < 240; ++i) { now += step; meter.OnFrame(true, now, step, true, 0.0); }
		EXPECT_TRUE(meter.CapabilityFps() < 50.0);
		for (int i = 0; i < 120; ++i) { now += step; meter.OnFrame(true, now, step, true, 0.0); }
		EXPECT_TRUE(meter.CapabilityFps() == LocalPaceMeter::FullSpeed);
	}
	// Round start: both sides compute the same moment, in the usual order and when
	// the two ACCEPTs cross on the way (neither side used to align then).
	{
		using namespace GGPORollback;
		for (bool crossing : {false, true}) {
			const double oneWay = 0.0335;
			RelayHandshakeMessage left;
			left.roomToken[0] = 1; left.session[0] = 2; left.roundEpoch = 3; left.firstSequence = 600;
			left.profileDigest[0] = 4; left.checkpointDigest[0] = 5; left.slot = 1; left.delayFrames = 1;
			left.kind = RelayHandshakeMessage::HELLO;
			auto right = left; right.slot = 2;
			RelayHandshakeAgreement a(left), b(right);
			RelayHandshakeMessage::Packet fromLeft, fromRight;
			EXPECT_TRUE(left.Encode(&fromLeft) && right.Encode(&fromRight));
			EXPECT_TRUE(a.Receive(fromRight.data(), fromRight.size()));
			if (crossing) EXPECT_TRUE(b.Receive(fromLeft.data(), fromLeft.size()));
			left.kind = right.kind = RelayHandshakeMessage::ACCEPT;
			EXPECT_TRUE(left.Encode(&fromLeft) && right.Encode(&fromRight));
			const double leftSent = 5.000, rightSent = crossing ? 5.020 : leftSent + oneWay + 0.004;
			const double rightReady = std::max(rightSent, leftSent + oneWay), leftReady = rightSent + oneWay;
			a.Sent(RelayHandshakeMessage::ACCEPT, leftSent);
			if (!crossing) EXPECT_TRUE(b.Receive(fromLeft.data(), fromLeft.size()));
			b.Sent(RelayHandshakeMessage::ACCEPT, rightSent);
			b.Sent(RelayHandshakeMessage::ACCEPT, rightSent + 0.05);  // A resend does not move the start.
			if (crossing) EXPECT_TRUE(b.Receive(fromLeft.data(), fromLeft.size()));
			EXPECT_TRUE(a.Receive(fromRight.data(), fromRight.size()));
			EXPECT_TRUE(a.Ready() && b.Ready());
			const double leftStart = std::max(leftReady, a.AcceptSentAt() + oneWay);
			const double rightStart = std::max(rightReady, b.AcceptSentAt() + oneWay);
			EXPECT_TRUE(std::abs(leftStart - rightStart) < 1e-9);
		}
	}
	return true;
}

bool TestRollbackAdvantageSync() {
	using Tekken6Rollback::FrameAdvantageSync;
	auto run = [](double localLate, double peerLate, double peerAge, double seconds) {
		FrameAdvantageSync sync;
		double now = 100.0, factor = 1.0;
		for (int i = 0; i < (int)(seconds * 60.0); ++i, now += 1.0 / 60.0)
			factor = sync.Update(now, true, localLate, true, peerLate, now - peerAge, true);
		return std::make_pair(factor, sync.LocalSmoothedLead());
	};
	const auto ahead = run(4.9, -1.9, 0.1, 5.0);
	EXPECT_TRUE(ahead.first > 1.029 && ahead.first <= FrameAdvantageSync::MaxSlowdown + 1.0 + 1e-9);
	const auto behind = run(-1.9, 4.9, 0.1, 5.0);
	EXPECT_TRUE(behind.first == 1.0 && behind.second < -1.8);  // negative lateness is a valid sample
	EXPECT_TRUE(run(2.5, 1.0, 0.1, 5.0).first == 1.0);   // 0.75 frame ahead: dead zone
	EXPECT_TRUE(run(4.9, -1.9, 3.0, 5.0).first == 1.0);  // peer report stale
	{
		// Not live (menus, replays): never paced; no samples keeps the old value.
		FrameAdvantageSync sync;
		EXPECT_TRUE(sync.Update(1.0, true, 6.0, true, 0.0, 1.0, false) == 1.0 && !sync.HasLocalLead());
		sync.Update(2.0, true, 3.0, true, 0.0, 2.0, true);
		sync.Update(2.1, false, 99.0, true, 0.0, 2.1, true);
		EXPECT_TRUE(std::abs(sync.LocalSmoothedLead() - 3.0) < 1e-9);
	}
	return true;
}

bool TestRollbackAdvantageHold() {
	using Tekken6Rollback::FrameAdvantageHold;
	using Tekken6Rollback::DepthReport;
	// Closed loop, 20 s at 240 Hz: each side corrects 5 times a second with a
	// depth of base + gap (this side) and base - gap (peer); every hold moves
	// this side one frame back. The peer reports its average every 0.15 s.
	auto run = [](double gap, bool live, bool react, double *finalGap) {
		FrameAdvantageHold hold;
		double peerAvg = 0.0;
		bool peerHas = false;
		int holds = 0;
		for (int i = 0; i < 4800; ++i) {
			const double now = 1.0 + i / 240.0;
			if (i % 48 == 0) {
				const double local = std::max(0.0, 3.5 + gap), peer = std::max(0.0, 3.5 - gap);
				hold.NoteCorrection(now, (uint32_t)std::lround(local));
				peerAvg = peerHas ? peerAvg + (peer - peerAvg) * 0.1 : peer;
				peerHas = true;
			}
			const double peerAt = 1.0 + std::floor((now - 1.0) / 0.15) * 0.15;
			if (hold.Update(now, true, peerAvg, peerAt, live)) {
				++holds;
				if (react) gap -= 1.0;
			}
		}
		if (finalGap) *finalGap = gap;
		return holds;
	};
	double finalGap = 0.0;
	// PC relay: ~2 frames ahead (depth 5.5 vs 1.5). Two holds close it, no overshoot.
	const int closing = run(2.0, true, true, &finalGap);
	EXPECT_TRUE(closing >= 2 && closing <= 3);
	EXPECT_TRUE(finalGap <= 0.5 && finalGap >= -1.0);
	// If holds had no effect, they keep coming but are rate limited.
	const int stuck = run(2.0, true, false, nullptr);
	EXPECT_TRUE(stuck >= 4 && stuck <= 12);  // About one per 3 s (credit decay).
	EXPECT_EQ_INT(run(-2.0, true, true, nullptr), 0);  // Behind: never holds.
	EXPECT_EQ_INT(run(0.5, true, true, nullptr), 0);   // Half a frame: inside the deadzone.
	EXPECT_EQ_INT(run(2.0, false, true, nullptr), 0);  // Not live.
	// The report round-trips; a PaceReport-shaped packet is not a DepthReport.
	DepthReport report; report.sequence = 77; report.depthX100 = 551;
	DepthReport::Packet packet;
	EXPECT_TRUE(report.Encode(&packet));
	DepthReport back;
	EXPECT_TRUE(DepthReport::Decode(packet.data(), packet.size(), &back));
	EXPECT_EQ_INT((int)back.depthX100, 551);
	EXPECT_EQ_INT((int)back.sequence, 77);
	Tekken6Rollback::PaceReport pace;
	Tekken6Rollback::PaceReport::Packet pacePacket;
	EXPECT_TRUE(pace.Encode(&pacePacket));
	EXPECT_FALSE(DepthReport::Decode(pacePacket.data(), pacePacket.size(), &back));
	Tekken6Rollback::PaceReport paceBack;
	EXPECT_FALSE(Tekken6Rollback::PaceReport::Decode(packet.data(), packet.size(), &paceBack));
	return true;
}

bool TestRollbackRestoreCopy() {
	using namespace RollbackRestoreCopy;
	const size_t bytes = 64 * BLOCK_BYTES + 100;  // Odd tail block too.
	std::vector<uint8_t> live(bytes), snapshot(bytes);
	uint32_t seed = 7;
	for (size_t i = 0; i < bytes; ++i) {
		seed = seed * 1664525u + 1013904223u;
		snapshot[i] = (uint8_t)(seed >> 24);
	}
	live = snapshot;
	// Change bytes in three blocks: first byte of block 3, last byte of block 10, the tail.
	live[3 * BLOCK_BYTES] ^= 0xFF;
	live[11 * BLOCK_BYTES - 1] ^= 0x01;
	live[bytes - 1] ^= 0x80;
	EXPECT_EQ_INT((int)BlockCount(bytes), 65);
	// Split like the threads do; every split must give the same result.
	for (int parts : {1, 2, 3, 4}) {
		std::vector<uint8_t> work = live;
		size_t changed = 0;
		const size_t blocks = BlockCount(bytes);
		for (int i = 0; i < parts; ++i)
			changed += CopyChangedBlocks(work.data(), snapshot.data(), bytes, blocks * i / parts, blocks * (i + 1) / parts);
		EXPECT_TRUE(work == snapshot);
		EXPECT_EQ_INT((int)changed, (int)(2 * BLOCK_BYTES + 100));
	}
	// Nothing changed: nothing written, still identical.
	std::vector<uint8_t> same = snapshot;
	EXPECT_EQ_INT((int)CopyChangedBlocks(same.data(), snapshot.data(), bytes, 0, BlockCount(bytes)), 0);
	EXPECT_TRUE(same == snapshot);
	// Everything changed: same as a full copy.
	std::vector<uint8_t> all(bytes, 0x5A);
	EXPECT_EQ_INT((int)CopyChangedBlocks(all.data(), snapshot.data(), bytes, 0, BlockCount(bytes)), (int)bytes);
	EXPECT_TRUE(all == snapshot);
	return true;
}

bool TestCapture() {
	using namespace Capture;

	// --- Annex B parsing ---
	const uint8_t stream[] = {
		0, 0, 0, 1, 0x09, 0xF0,                    // AUD (dropped)
		0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1F, 0xAA,  // SPS
		0, 0, 0, 1, 0x68, 0xCE, 0x3C, 0x80,        // PPS
		0, 0, 1, 0x65, 0x88, 0x84, 0x21,           // IDR slice
	};
	auto nals = SplitAnnexB(stream, sizeof(stream));
	EXPECT_EQ_INT((int)nals.size(), 4);
	EXPECT_EQ_INT(nals[1].type, 7);
	EXPECT_EQ_INT((int)nals[1].size, 5);
	EXPECT_EQ_INT(nals[3].type, 5);
	EXPECT_TRUE(AnnexBHasIdr(stream, sizeof(stream)));
	std::vector<uint8_t> sps, pps, sample;
	ExtractParameterSets(stream, sizeof(stream), &sps, &pps);
	EXPECT_EQ_INT((int)sps.size(), 5);
	EXPECT_EQ_INT(sps[1], 0x42);
	EXPECT_EQ_INT((int)pps.size(), 4);
	EXPECT_TRUE(AnnexBToAvcSample(stream, sizeof(stream), &sample));
	// Only the slice remains, with a 4-byte length.
	EXPECT_EQ_INT((int)sample.size(), 4 + 4);
	EXPECT_EQ_INT(sample[3], 4);
	EXPECT_EQ_INT(sample[4], 0x65);
	const uint8_t onlySps[] = { 0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1F };
	std::vector<uint8_t> noSlice;
	EXPECT_FALSE(AnnexBToAvcSample(onlySps, sizeof(onlySps), &noSlice));

	// --- AAC config ---
	auto asc48 = MakeAacAudioSpecificConfig(48000, 2);
	EXPECT_EQ_INT((int)asc48.size(), 2);
	EXPECT_EQ_INT(asc48[0], 0x11);
	EXPECT_EQ_INT(asc48[1], 0x90);
	auto asc44 = MakeAacAudioSpecificConfig(44100, 2);
	EXPECT_EQ_INT(asc44[0], 0x12);
	EXPECT_EQ_INT(asc44[1], 0x10);
	EXPECT_TRUE(MakeAacAudioSpecificConfig(12345, 2).empty());
	EXPECT_EQ_INT((int)UsToTicks(1000000, 90000), 90000);
	EXPECT_EQ_INT((int)UsToTicks(33333, 90000), 3000);

	// --- MP4 writer ---
	const char *tmp = getenv("TEMP");
	std::string path = std::string(tmp ? tmp : ".") + "/ppsspp_capture_unittest.mp4";
	{
		FILE *f = fopen(path.c_str(), "wb");
		EXPECT_TRUE(f != nullptr);
		Mp4Writer w;
		Mp4VideoParams vp;
		vp.width = 1280;
		vp.height = 720;
		vp.sps = sps;
		vp.pps = pps;
		Mp4AudioParams ap;
		ap.sampleRate = 48000;
		ap.channels = 2;
		ap.audioSpecificConfig = asc48;
		EXPECT_TRUE(w.Open(f, vp, &ap));
		const uint8_t slice[] = { 0, 0, 0, 3, 0x41, 0x9A, 0x02 };
		const uint8_t aac[] = { 0x21, 0x10, 0x05 };
		// A delta frame before any keyframe is skipped.
		EXPECT_TRUE(w.WriteVideo(slice, sizeof(slice), 900000, false));
		EXPECT_EQ_INT((int)w.VideoSamples(), 0);
		EXPECT_TRUE(w.WriteVideo(sample.data(), sample.size(), 1000000, true));
		EXPECT_TRUE(w.WriteAudio(aac, sizeof(aac), 990000));  // Before the first frame: dropped.
		EXPECT_TRUE(w.WriteAudio(aac, sizeof(aac), 1010000));
		EXPECT_TRUE(w.WriteVideo(slice, sizeof(slice), 1033333, false));
		EXPECT_TRUE(w.WriteAudio(aac, sizeof(aac), 1031333));
		EXPECT_TRUE(w.WriteVideo(slice, sizeof(slice), 1066666, false));
		EXPECT_EQ_INT((int)w.VideoSamples(), 3);
		EXPECT_EQ_INT((int)w.AudioSamples(), 2);
		EXPECT_TRUE(w.Finish());
	}
	std::vector<uint8_t> mp4 = ReadWholeFile(path);
	remove(path.c_str());
	EXPECT_TRUE(mp4.size() > 200);
	EXPECT_TRUE(FindTag(mp4, "ftyp") == 4);
	size_t mdat = FindTag(mp4, "mdat");
	EXPECT_TRUE(mdat != std::string::npos);
	// 64-bit mdat size: header (16) + 8 + 7*2 video bytes + 3*2 audio bytes.
	EXPECT_EQ_INT(BE32(mp4, mdat - 4), 1);
	EXPECT_EQ_INT((int)BE32(mp4, mdat + 4), 0);
	EXPECT_EQ_INT((int)BE32(mp4, mdat + 8), 16 + 8 + 14 + 6);
	size_t moov = FindTag(mp4, "moov");
	EXPECT_TRUE(moov != std::string::npos && moov > mdat);
	EXPECT_EQ_INT((int)(BE32(mp4, moov - 4) + moov - 4), (int)mp4.size());
	EXPECT_TRUE(FindTag(mp4, "avcC", moov) != std::string::npos);
	EXPECT_TRUE(FindTag(mp4, "esds", moov) != std::string::npos);
	size_t stss = FindTag(mp4, "stss", moov);
	EXPECT_TRUE(stss != std::string::npos);
	EXPECT_EQ_INT((int)BE32(mp4, stss + 8), 1);   // one sync sample
	EXPECT_EQ_INT((int)BE32(mp4, stss + 12), 1);  // ... the first
	size_t stsz = FindTag(mp4, "stsz", moov);
	EXPECT_EQ_INT((int)BE32(mp4, stsz + 12), 3);  // video sample count
	EXPECT_EQ_INT((int)BE32(mp4, stsz + 16), 8);  // first sample size
	size_t stsz2 = FindTag(mp4, "stsz", stsz + 4);
	EXPECT_EQ_INT((int)BE32(mp4, stsz2 + 12), 2);  // audio sample count
	size_t stts = FindTag(mp4, "stts", moov);
	EXPECT_EQ_INT((int)BE32(mp4, stts + 8), 1);  // one run: 3 x 3000 ticks
	EXPECT_EQ_INT((int)BE32(mp4, stts + 12), 3);
	EXPECT_EQ_INT((int)BE32(mp4, stts + 16), 3000);
	// Audio starts 10 ms after video: empty edit of 10 ms.
	size_t elst = FindTag(mp4, "elst", moov);
	EXPECT_TRUE(elst != std::string::npos);
	EXPECT_EQ_INT((int)BE32(mp4, elst + 12), 10);
	EXPECT_EQ_INT((int)BE32(mp4, elst + 16), -1);

	// --- Replay buffer ---
	auto packet = [](int64_t pts, bool audio, bool key, uint32_t gen = 1) {
		EncodedPacket p;
		p.data = std::make_shared<std::vector<uint8_t>>(1000, 0);
		p.ptsUs = pts;
		p.audio = audio;
		p.keyframe = key;
		p.generation = gen;
		return p;
	};
	ReplayBuffer rb;
	rb.SetLimits(10 * 1000000LL, 0);
	rb.Push(packet(0, true, true));        // Audio before any keyframe: ignored.
	rb.Push(packet(0, false, false));      // Delta before any keyframe: ignored.
	EXPECT_EQ_INT((int)rb.Count(), 0);
	for (int i = 0; i < 20 * 30; ++i) {
		const int64_t pts = 1000000 + i * 33333LL;
		rb.Push(packet(pts, false, i % 30 == 0));
		rb.Push(packet(pts + 1000, true, true));
	}
	EXPECT_TRUE(rb.SpanUs() <= 11 * 1000000LL);
	EXPECT_TRUE(rb.SpanUs() >= 9 * 1000000LL);
	auto clip = rb.Extract(5 * 1000000LL);
	EXPECT_FALSE(clip.empty());
	EXPECT_FALSE(clip.front().audio);
	EXPECT_TRUE(clip.front().keyframe);
	const int64_t newest = 1000000 + (20 * 30 - 1) * 33333LL;
	EXPECT_TRUE(clip.front().ptsUs <= newest - 5 * 1000000LL);
	EXPECT_TRUE(clip.front().ptsUs > newest - 6 * 1000000LL);
	for (const auto &p : clip) {
		EXPECT_TRUE(p.ptsUs >= clip.front().ptsUs);
	}
	// Byte cap trims whole GOPs.
	rb.SetLimits(10 * 1000000LL, 200 * 1000);
	EXPECT_TRUE(rb.Bytes() <= 200 * 1000);
	EXPECT_TRUE(rb.Count() > 0);
	// A new encoder generation starts over.
	rb.Push(packet(newest + 33333, false, true, 2));
	EXPECT_EQ_INT((int)rb.Count(), 1);

	// --- Audio clock ---
	AudioClock clock;
	clock.Reset(48000);
	EXPECT_EQ_INT((int)clock.Adjust(0, 480), 0);
	for (int i = 1; i < 100; ++i) {
		EXPECT_EQ_INT((int)clock.Adjust(i * 10000, 480), 0);
	}
	// A 500 ms stall: padded with silence back to the wall clock.
	int64_t pad = clock.Adjust(1500000, 480);
	EXPECT_TRUE(pad > 20000 && pad < 26000);
	// A burst far ahead of real time: samples dropped.
	int64_t drop = clock.Adjust(1500001, 48000);
	EXPECT_TRUE(drop < 0);
	EXPECT_EQ_INT((int)clock.SamplesToUs(48000), 1000000);

	// --- Colour conversion ---
	uint8_t rgba[4 * 4 * 2];
	for (int i = 0; i < 8; ++i) {
		const uint8_t v = i < 4 ? 255 : 0;  // Top row white, bottom row black.
		rgba[i * 4 + 0] = v;
		rgba[i * 4 + 1] = v;
		rgba[i * 4 + 2] = v;
		rgba[i * 4 + 3] = 255;
	}
	uint8_t y[8], uv[4];
	RgbaToNv12(rgba, 4, 2, 16, y, 4, uv, 4);
	EXPECT_EQ_INT(y[0], 235);
	EXPECT_EQ_INT(y[4], 16);
	EXPECT_EQ_INT(uv[0], 128);
	EXPECT_EQ_INT(uv[1], 128);
	uint8_t red[4 * 2 * 2];
	for (int i = 0; i < 4; ++i) {
		red[i * 4 + 0] = 255;
		red[i * 4 + 1] = 0;
		red[i * 4 + 2] = 0;
		red[i * 4 + 3] = 255;
	}
	uint8_t ry[4], ru[1], rv[1];
	RgbaToI420(red, 2, 2, 8, ry, 2, ru, rv, 1);
	EXPECT_EQ_INT(ry[0], 82);
	EXPECT_EQ_INT(ru[0], 90);
	EXPECT_EQ_INT(rv[0], 240);
	return true;
}

#define TEST_ITEM(name) { #name, &Test ##name, }

bool TestArmEmitter();
bool TestArm64Emitter();
bool TestCrossSIMD();
bool TestX64Emitter();
bool TestRiscVEmitter();
bool TestLoongArch64Emitter();
bool TestShaderGenerators();
bool TestSoftwareGPUJit();
bool TestIRPassSimplify();
bool TestThreadManager();
bool TestVFS();
bool TestZipSlip();
bool TestLzrc();
bool TestMpegCsc();
bool TestSplineTessellation();
bool TestGEMath();
bool TestDemangle();

// The 8.3 short names games read out of d_private. These aren't verified against hardware yet (no
// pspautotest covers d_private), so this pins down the behavior we chose - notably that the counter
// keeps going past ~4 rather than switching to a hash the way Windows does.
bool TestFatShortNames() {
	auto shortNamesFor = [](const std::vector<std::string> &names) {
		std::vector<PSPFileInfo> listing;
		for (const std::string &name : names) {
			PSPFileInfo info;
			info.name = name;
			listing.push_back(info);
		}
		std::vector<std::string> shortNames;
		GenerateFatShortNames(listing, &shortNames);
		return shortNames;
	};

	// A name that is already valid uppercase 8.3 is kept as-is, and the navigation entries are
	// left alone. "readme.md" is not: its extension is lowercase, which a PSP can't record, so it
	// gets a counter - see the case block below.
	std::vector<std::string> plain = shortNamesFor({".", "..", "TEST.TXT", "readme.md", "WIPEOUT"});
	EXPECT_EQ_STR(plain[0], std::string("."));
	EXPECT_EQ_STR(plain[1], std::string(".."));
	EXPECT_EQ_STR(plain[2], std::string("TEST.TXT"));
	EXPECT_EQ_STR(plain[3], std::string("README~1.MD"));
	EXPECT_EQ_STR(plain[4], std::string("WIPEOUT"));

	// Capitalisation, as recorded off a real PSP by pspautotests io/shortname. FAT keeps a
	// lowercase flag for the base and another for the extension, but the PSP only honours the
	// base one - so a lowercase base survives on its own and a lowercase extension never does.
	std::vector<std::string> cased = shortNamesFor({"shrt", "readme.txt", "UPPER.TXT", "MiXeD.txt"});
	// All lowercase, no extension: representable, so no counter.
	EXPECT_EQ_STR(cased[0], std::string("SHRT"));
	// Lowercase extension: not representable.
	EXPECT_EQ_STR(cased[1], std::string("README~1.TXT"));
	// Already uppercase throughout.
	EXPECT_EQ_STR(cased[2], std::string("UPPER.TXT"));
	// Mixed case in the base.
	EXPECT_EQ_STR(cased[3], std::string("MIXED~1.TXT"));

	// Long names get truncated to six characters plus a counter, which keeps counting past ~4.
	std::vector<std::string> many = shortNamesFor({
		"sample-12s.mp3",
		"sample-15s-cbr-128kbps.mp3",
		"sample-15s-cbr-192kbps.mp3",
		"sample-15s-cbr-320kbps.mp3",
		"sample-15s-cbr-64kbps.mp3",
		"sample-15s-vbr-v0.mp3",
		"music-sample-320kbps.mp3",
	});
	EXPECT_EQ_STR(many[0], std::string("SAMPLE~1.MP3"));
	EXPECT_EQ_STR(many[1], std::string("SAMPLE~2.MP3"));
	EXPECT_EQ_STR(many[2], std::string("SAMPLE~3.MP3"));
	EXPECT_EQ_STR(many[3], std::string("SAMPLE~4.MP3"));
	EXPECT_EQ_STR(many[4], std::string("SAMPLE~5.MP3"));
	EXPECT_EQ_STR(many[5], std::string("SAMPLE~6.MP3"));
	// A different stem numbers independently.
	EXPECT_EQ_STR(many[6], std::string("MUSIC-~1.MP3"));

	// Spaces and characters FAT won't take force a counter even when the name is short enough.
	std::vector<std::string> odd = shortNamesFor({"my song.mp3", "a+b.mp3", "no_ext", ".hidden"});
	EXPECT_EQ_STR(odd[0], std::string("MYSONG~1.MP3"));
	EXPECT_EQ_STR(odd[1], std::string("A_B~1.MP3"));
	// All lowercase with no extension, so this one keeps its name.
	EXPECT_EQ_STR(odd[2], std::string("NO_EXT"));
	EXPECT_EQ_STR(odd[3], std::string("HIDDEN~1"));

	// The rest of what io/shortname records, so the whole recorded set is pinned here and not
	// only in a test that needs a PSP to re-run.
	std::vector<std::string> hw = shortNamesFor({
		"a.b.c.txt", "noextensionhere", "sp ace.txt", "+plus[brack].txt",
		"toolongextension.mpeg", "LongDirectoryName",
	});
	EXPECT_EQ_STR(hw[0], std::string("ABC~1.TXT"));
	EXPECT_EQ_STR(hw[1], std::string("NOEXTE~1"));
	EXPECT_EQ_STR(hw[2], std::string("SPACE~1.TXT"));
	EXPECT_EQ_STR(hw[3], std::string("_PLUS_~1.TXT"));
	EXPECT_EQ_STR(hw[4], std::string("TOOLON~1.MPE"));
	EXPECT_EQ_STR(hw[5], std::string("LONGDI~1"));

	// Two long names sharing a six character stem must not collide.
	std::vector<std::string> collide = shortNamesFor({"longname-one.txt", "longname-two.txt"});
	EXPECT_EQ_STR(collide[0], std::string("LONGNA~1.TXT"));
	EXPECT_EQ_STR(collide[1], std::string("LONGNA~2.TXT"));

	return true;
}

// Tab/Shift+Tab focus navigation walks the view hierarchy in declaration order rather than by
// geometry, so what it does is entirely determined by CollectTabOrder - which is worth pinning
// down, since the interesting cases (nesting, hidden tabs, disabled items) are all structural.
bool TestUITabOrder() {
	using namespace UI;

	LinearLayout root(ORIENT_VERTICAL);

	// A label is not a tab stop, but the item after it is.
	root.Add(new TextView("label"));
	Choice *a = root.Add(new Choice("a"));

	// Nested groups are flattened in place, in order.
	LinearLayout *inner = root.Add(new LinearLayout(ORIENT_HORIZONTAL));
	Choice *b = inner->Add(new Choice("b"));
	Choice *disabled = inner->Add(new Choice("disabled"));
	disabled->SetEnabled(false);

	// A hidden subtree is skipped whole - this is how the inactive tabs of a TabHolder,
	// which are V_GONE rather than removed, stay out of the way.
	LinearLayout *hidden = root.Add(new LinearLayout(ORIENT_VERTICAL));
	hidden->SetVisibility(V_GONE);
	hidden->Add(new Choice("hidden"));

	root.Add(new Spacer());
	Choice *c = root.Add(new Choice("c"));
	Choice *invisible = root.Add(new Choice("invisible"));
	invisible->SetVisibility(V_INVISIBLE);

	std::vector<View *> order;
	root.CollectTabOrder(&order);
	EXPECT_EQ_INT((int)order.size(), 3);
	EXPECT_TRUE(order[0] == a);
	EXPECT_TRUE(order[1] == b);
	EXPECT_TRUE(order[2] == c);

	// Tab walks forwards and wraps at the end, Shift+Tab does the reverse.
	EXPECT_TRUE(FindTabOrderNeighbor(&root, a, FocusMove::NEXT) == b);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, b, FocusMove::NEXT) == c);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, c, FocusMove::NEXT) == a);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, c, FocusMove::PREV) == b);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, b, FocusMove::PREV) == a);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, a, FocusMove::PREV) == c);

	// A view that has gone away (or was never a stop) doesn't stall navigation - it starts
	// from whichever end we're heading towards.
	EXPECT_TRUE(FindTabOrderNeighbor(&root, disabled, FocusMove::NEXT) == a);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, disabled, FocusMove::PREV) == c);
	EXPECT_TRUE(FindTabOrderNeighbor(&root, nullptr, FocusMove::NEXT) == a);

	// With a single stop, both directions land back on it, and with none there's nothing to do.
	LinearLayout one(ORIENT_VERTICAL);
	Choice *only = one.Add(new Choice("only"));
	EXPECT_TRUE(FindTabOrderNeighbor(&one, only, FocusMove::NEXT) == only);
	EXPECT_TRUE(FindTabOrderNeighbor(&one, only, FocusMove::PREV) == only);

	LinearLayout empty(ORIENT_VERTICAL);
	empty.Add(new TextView("just a label"));
	EXPECT_TRUE(FindTabOrderNeighbor(&empty, nullptr, FocusMove::NEXT) == nullptr);

	return true;
}

bool TestTextureReplacer();

TestItem availableTests[] = {
	TEST_ITEM(AdhocControlCallbacks),
	TEST_ITEM(AdhocControlLease),
	TEST_ITEM(AdhocReplayHeartbeat),
	TEST_ITEM(RelayPdpRevive),
	TEST_ITEM(RelaySilenceWatchdog),
	TEST_ITEM(OpponentGoneWatchdog),
	TEST_ITEM(RelaySendStallWatchdog),
	TEST_ITEM(AdaptiveDrawThinning),
	TEST_ITEM(RelayHybridDelay),
	TEST_ITEM(RollbackTimeSync),
	TEST_ITEM(RollbackProfiles),
	TEST_ITEM(RollbackDelaySimulation),
	TEST_ITEM(Tekken6Chat),
	TEST_ITEM(Tekken6Mods),
	TEST_ITEM(RollbackReport),
	TEST_ITEM(RollbackHeadDelta),
	TEST_ITEM(RollbackUpdate),
	TEST_ITEM(Capture),
	TEST_ITEM(RollbackRestoreCopy),
	TEST_ITEM(RollbackAudioSplice),
	TEST_ITEM(RollbackAudioStops),
	TEST_ITEM(RollbackAdvantageSync),
	TEST_ITEM(RollbackPhaseAndInputs),
	TEST_ITEM(RollbackRoundSync),
	TEST_ITEM(RollbackAdvantageHold),
	TEST_ITEM(RelayCrowdedLobby),
	TEST_ITEM(RelayNetSim),
	TEST_ITEM(RelayEnetSocketErrors),
	TEST_ITEM(RelayControlBackgroundReconnect),
	TEST_ITEM(RollbackCatchUp),
	TEST_ITEM(RollbackEarlyInputs),
	TEST_ITEM(RollbackRoundOnePing),
	TEST_ITEM(RollbackHighPing),
	TEST_ITEM(RollbackHeldInputs),
	TEST_ITEM(UltraLowLatencyFrameTiming),
	TEST_ITEM(RollbackSpikeTimeline),
	TEST_ITEM(RollbackFastCores),
	TEST_ITEM(RollbackFreezeSide),
	TEST_ITEM(RollbackSoftPacing),
	TEST_ITEM(RollbackOpponentSilence),
	TEST_ITEM(RollbackWriteTracker),
	TEST_ITEM(RollbackVramTracker),
	TEST_ITEM(RollbackPinnedBlocks),
	TEST_ITEM(RollbackStripRanges),
	TEST_ITEM(RollbackMarkerPageBench),
	TEST_ITEM(RollbackRamTracking),
	TEST_ITEM(RollbackCPUThreadHandover),
	TEST_ITEM(AdhocPdpCheckpoint),
	TEST_ITEM(RollbackMetrics),
	TEST_ITEM(RollbackEffectJournal),
	TEST_ITEM(CoreCPUOwnerHandover),
	TEST_ITEM(RollbackClockReadIndependence),
	TEST_ITEM(RollbackControllerHistory),
	TEST_ITEM(ControllerTapLatch),
	TEST_ITEM(GGPORollback),
	TEST_ITEM(GGPORollbackDeferred),
	TEST_ITEM(RollbackReportWriter),
	TEST_ITEM(RollbackMemoryCopyPolicy),
	TEST_ITEM(GGPORoundTailInputs),
	TEST_ITEM(GGPODelayStart),
	TEST_ITEM(GGPORelayStartup),
	TEST_ITEM(GGPODelayChannel),
	TEST_ITEM(RollbackSnapshotStore),
	TEST_ITEM(RollbackAudioClone),
	TEST_ITEM(RollbackInputHistory),
	TEST_ITEM(Tekken6RollbackInput),
	TEST_ITEM(Tekken6RollbackGame),
	TEST_ITEM(Tekken6TerminalPollTrace),
	TEST_ITEM(Tekken6RollbackInputReset),
	TEST_ITEM(Tekken6RollbackModeReset),
	TEST_ITEM(Tekken6RetainedLocalTail),
	TEST_ITEM(Tekken6RollbackReadiness),
	TEST_ITEM(Tekken6ShadowInputs),
	TEST_ITEM(Tekken6PrivateReceiveFraming),
	TEST_ITEM(Tekken6RollbackInbox),
	TEST_ITEM(RollbackNeonHighPing),
#if PPSSPP_ARCH(ARM64) || PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86)
	TEST_ITEM(Arm64Emitter),
#endif
#if PPSSPP_ARCH(ARM) || PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86)
	TEST_ITEM(ArmEmitter),
#endif
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86)
	TEST_ITEM(X64Emitter),
#endif
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(RISCV64)
	TEST_ITEM(RiscVEmitter),
#endif
#if PPSSPP_ARCH(AMD64) || PPSSPP_ARCH(X86) || PPSSPP_ARCH(LOONGARCH64)
	TEST_ITEM(LoongArch64Emitter),
#endif
	TEST_ITEM(VertexJit),
	TEST_ITEM(VFPUSinCos),
	TEST_ITEM(VFPUDot),
	TEST_ITEM(MathUtil),
	TEST_ITEM(Parsers),
	TEST_ITEM(TruncateCpy),
	TEST_ITEM(MemBlockInfoSaveState),
	TEST_ITEM(Serializer),
	TEST_ITEM(BlockAllocator),
	TEST_ITEM(SymbolMap),
	TEST_ITEM(Hashmaps),
	TEST_ITEM(Breakpoints),
	TEST_ITEM(TempBreakpoints),
	TEST_ITEM(ExecutionBoundary),
	TEST_ITEM(RollbackCodeArena),
	TEST_ITEM(RollbackCPUState),
	TEST_ITEM(FunctionHashSourceCache),
	TEST_ITEM(Utf8),
	TEST_ITEM(IRPassSimplify),
	TEST_ITEM(Jit),
	TEST_ITEM(VFPUMatrixTranspose),
	TEST_ITEM(ParseLBN),
	TEST_ITEM(CachingFileLoader),
	TEST_ITEM(QuickTexHash),
	TEST_ITEM(CLZ),
	TEST_ITEM(MemMap),
	TEST_ITEM(ShaderGenerators),
	TEST_ITEM(SoftwareGPUJit),
	TEST_ITEM(Path),
	TEST_ITEM(AndroidContentURI),
	TEST_ITEM(ThreadManager),
	TEST_ITEM(WrapText),
	TEST_ITEM(TinySet),
	TEST_ITEM(FastVec),
	TEST_ITEM(SmallDataConvert),
	TEST_ITEM(InputMapping),
	TEST_ITEM(ComboSuppression),
	TEST_ITEM(EscapeMenuString),
	TEST_ITEM(VFS),
	TEST_ITEM(Substitutions),
	TEST_ITEM(IniFile),
	TEST_ITEM(ColorConv),
	TEST_ITEM(CharQueue),
	TEST_ITEM(Buffer),
	TEST_ITEM(SIMD),
	TEST_ITEM(CrossSIMD),
	TEST_ITEM(VolumeFunc),
	TEST_ITEM(SplitSearch),
	TEST_ITEM(FriendlyPath),
	TEST_ITEM(LinAlg),
	TEST_ITEM(Lang),
	TEST_ITEM(CmdLine),
	TEST_ITEM(SasReverbRollback),
	TEST_ITEM(ZipSlip),
	TEST_ITEM(Lzrc),
	TEST_ITEM(MpegCsc),
	TEST_ITEM(SplineTessellation),
	TEST_ITEM(GEMath),
	TEST_ITEM(Demangle),
	TEST_ITEM(TextureReplacer),
	TEST_ITEM(GLOverwrittenDraws),
	TEST_ITEM(UITabOrder),
	TEST_ITEM(FatShortNames),
};

int main(int argc, const char *argv[]) {
	// Never block on a modal dialog - these get run from CI and from tooling.
	SetupCRT(true);
	SetCurrentThreadName("UnitTest");
	TimeInit();
	if (argc == 2 && !strcmp(argv[1], "--ggpo-replay-bridge")) return RunGGPOReplayBridge();

	printf("CPU name: %s\n", cpu_info.cpu_string);
	printf("ABI: %s\n", GetCompilerABI());

	// In case we're on ARM, assume these are available.
	cpu_info.bNEON = true;
	cpu_info.bVFP = true;
	cpu_info.bVFPv3 = true;
	cpu_info.bVFPv4 = true;
	g_Config.bEnableLogging = true;
	g_logManager.DisableOutput(LogOutput::DebugString);  // not really needed

	// Collect the set of tests to run: "all", or one or more test names by
	// (case-insensitive) name. Every non-"all" argument must match a known test name, or we
	// bail out with the usage text - a silent partial run (e.g. from a typo) would be worse
	// than an error.
	std::vector<TestItem> testsToRun;
	bool badArg = false;
	if (argc == 2 && !strcasecmp(argv[1], "all")) {
		for (const auto &f : availableTests) {
			testsToRun.push_back(f);
		}
	} else {
		for (int i = 1; i < argc; ++i) {
			const TestItem *found = nullptr;
			for (const auto &f : availableTests) {
				if (!strcasecmp(argv[i], f.name)) {
					found = &f;
					break;
				}
			}
			if (found) {
				testsToRun.push_back(*found);
			} else {
				fprintf(stderr, "Unknown test: %s\n", argv[i]);
				badArg = true;
			}
		}
	}

	if (testsToRun.empty() || badArg) {
		fprintf(stderr, "You may select tests to run by passing one or more arguments, either \"all\" or one or more of the below.\n");
		fprintf(stderr, "\n");
		fprintf(stderr, "Available tests:\n");
		for (auto f : availableTests) {
			fprintf(stderr, "  * %s\n", f.name);
		}
		return 1;
	}

	int passes = 0;
	int fails = 0;
	std::vector<const char *> failedTests;
	for (const auto &f : testsToRun) {
		printf("\n**** Running test %s ****\n", f.name);
		if (f.func()) {
			++passes;
		} else {
			printf("%s: FAILED\n", f.name);
			failedTests.push_back(f.name);
			++fails;
		}
	}
	if (passes > 0) {
		printf("%d tests passed.\n", passes);
	}
	if (fails > 0) {
		printf("%d tests failed!\n", fails);
		for (auto testName : failedTests) {
			printf("  * %s\n", testName);
		}
		return 2;
	}

	return 0;
}
