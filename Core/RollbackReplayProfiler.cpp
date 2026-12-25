#include "ppsspp_config.h"

#include "Core/RollbackReplayProfiler.h"
#include "Common/Data/Format/JSONWriter.h"
#include "Core/Config.h"

#ifdef _WIN32

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Common/CommonWindows.h"
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

namespace RollbackReplayProfiler {
namespace {

constexpr int STACK_WORDS = 96;        // 768 bytes of stack scanned per sample
constexpr int CALLERS = 8;             // return-address candidates kept
constexpr LONGLONG INTERVAL_100NS = 2500;  // 250 us

struct Sample {
	uint64_t pc = 0;
	uint64_t callers[CALLERS]{};
};

std::atomic<bool> g_active{false};
std::atomic<HANDLE> g_thread{nullptr};
DWORD g_threadId = 0;
bool g_started = false;
uint64_t g_exeBase = 0, g_exeEnd = 0;
std::mutex g_mutex;  // guards the round's counts below
struct Counts {
	uint64_t samples = 0, jit = 0;
	std::unordered_map<uint64_t, uint64_t> exeLeaf, inclusive, outsideCallers;
	std::unordered_map<std::string, uint64_t> modules;
};
Counts g_counts;
std::unordered_map<uint64_t, std::string> g_moduleCache;  // sampler thread only
std::atomic<uint64_t> g_activeUs{0};
LARGE_INTEGER g_activeStart{}, g_frequency{};

std::string ModuleName(uint64_t pc);

// Sampler thread, never while the emulation thread is suspended.
void Flush(std::vector<Sample> &local) {
	if (local.empty()) return;
	std::lock_guard<std::mutex> guard(g_mutex);
	for (const Sample &s : local) {
		++g_counts.samples;
		const bool inExe = s.pc >= g_exeBase && s.pc < g_exeEnd;
		if (inExe) {
			g_counts.exeLeaf[s.pc - g_exeBase]++;
		} else {
			auto it = g_moduleCache.find(s.pc & ~0xFFFULL);
			if (it == g_moduleCache.end()) it = g_moduleCache.emplace(s.pc & ~0xFFFULL, ModuleName(s.pc)).first;
			if (it->second.empty()) ++g_counts.jit;  // No module: JIT (guest MIPS) code.
			else g_counts.modules[it->second]++;
			if (s.callers[0]) g_counts.outsideCallers[s.callers[0] - g_exeBase]++;
		}
		// Inclusive (heuristic stack scan): each exe address once per sample.
		uint64_t seen[CALLERS + 1];
		int seenCount = 0;
		auto add = [&](uint64_t pc) {
			for (int i = 0; i < seenCount; ++i) if (seen[i] == pc) return;
			seen[seenCount++] = pc;
			g_counts.inclusive[pc - g_exeBase]++;
		};
		if (inExe) add(s.pc);
		for (uint64_t caller : s.callers) if (caller) add(caller);
	}
	local.clear();
}

void SamplerLoop() {
	HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
	std::vector<Sample> local;
	local.reserve(2048);
	for (;;) {
		LARGE_INTEGER due;
		due.QuadPart = -INTERVAL_100NS;
		if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, INFINITE);
		else Sleep(1);
		if (!g_active.load(std::memory_order_acquire)) {
			Flush(local);
			continue;
		}
		HANDLE thread = g_thread.load(std::memory_order_acquire);
		if (!thread || SuspendThread(thread) == (DWORD)-1) continue;
		// Nothing that can take a lock runs while the thread is suspended.
		CONTEXT context{};
		context.ContextFlags = CONTEXT_CONTROL;
		uint64_t stack[STACK_WORDS];
		bool haveStack = false;
		Sample sample;
		if (GetThreadContext(thread, &context)) {
			sample.pc = context.Rip;
			SIZE_T read = 0;
			haveStack = ReadProcessMemory(GetCurrentProcess(), (const void *)context.Rsp, stack, sizeof(stack), &read) && read == sizeof(stack);
		}
		ResumeThread(thread);
		if (!sample.pc) continue;
		if (haveStack) {
			int found = 0;
			for (int i = 0; i < STACK_WORDS && found < CALLERS; ++i) {
				if (stack[i] >= g_exeBase && stack[i] < g_exeEnd) sample.callers[found++] = stack[i];
			}
		}
		local.push_back(sample);
		if (local.size() >= 1024) Flush(local);
	}
}

void EnsureStarted() {
	if (!g_started) {
		g_started = true;
		MODULEINFO info{};
		if (GetModuleInformation(GetCurrentProcess(), GetModuleHandleW(nullptr), &info, sizeof(info))) {
			g_exeBase = (uint64_t)info.lpBaseOfDll;
			g_exeEnd = g_exeBase + info.SizeOfImage;
		}
		QueryPerformanceFrequency(&g_frequency);
		std::thread(SamplerLoop).detach();
	}
	const DWORD id = GetCurrentThreadId();
	if (id != g_threadId) {
		HANDLE handle = nullptr;
		if (DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle,
				THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0)) {
			g_thread.store(handle, std::memory_order_release);  // An older handle is kept open (rare).
			g_threadId = id;
		}
	}
}

std::string ModuleName(uint64_t pc) {
	HMODULE module = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)pc, &module) || !module)
		return "";
	wchar_t path[MAX_PATH]{};
	const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
	std::wstring wide(path, length);
	const size_t slash = wide.find_last_of(L"\\/");
	if (slash != std::wstring::npos) wide = wide.substr(slash + 1);
	return std::string(wide.begin(), wide.end());  // System module names are ASCII.
}

template <typename Key>
std::vector<std::pair<Key, uint64_t>> Top(const std::unordered_map<Key, uint64_t> &counts, size_t limit) {
	std::vector<std::pair<Key, uint64_t>> sorted(counts.begin(), counts.end());
	std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.second > b.second; });
	if (sorted.size() > limit) sorted.resize(limit);
	return sorted;
}

}  // namespace

void SetCorrectionActive(bool active) {
	if (!g_Config.bRollbackReplayProfiler) return;
	LARGE_INTEGER now;
	QueryPerformanceCounter(&now);
	if (active) {
		EnsureStarted();
		if (!g_active.load(std::memory_order_relaxed)) g_activeStart = now;
		g_active.store(true, std::memory_order_release);
	} else if (g_active.exchange(false, std::memory_order_acq_rel) && g_frequency.QuadPart) {
		g_activeUs.fetch_add((uint64_t)((now.QuadPart - g_activeStart.QuadPart) * 1000000 / g_frequency.QuadPart));
	}
}

void ResetRound() {
	if (!g_started) return;
	std::lock_guard<std::mutex> guard(g_mutex);
	g_counts = Counts();
	g_activeUs.store(0);
}

void WriteReport(json::JsonWriter &j) {
	if (!g_Config.bRollbackReplayProfiler || !g_started) return;
	std::lock_guard<std::mutex> guard(g_mutex);
	const Counts &c = g_counts;
	j.pushDict("replayProfile");
	j.writeString("note", "Correction-time samples of the emulation thread (~250 us) this round. Addresses are exe-relative (RVA); "
		"resolve with this build's PDB. jit = guest MIPS code. inclusive/outsideCallers come from a stack scan (heuristic).");
	char base[32];
	snprintf(base, sizeof(base), "0x%llx", (unsigned long long)g_exeBase);
	j.writeString("exeBase", base);
	j.writeFloat("samples", (double)c.samples);
	j.writeFloat("activeMs", g_activeUs.load() / 1000.0);
	j.writeFloat("intervalUs", INTERVAL_100NS / 10.0);
	j.writeFloat("jit", (double)c.jit);
	j.pushArray("modules");
	for (const auto &m : Top(c.modules, 20)) { j.pushArray(); j.writeString(m.first); j.writeFloat((double)m.second); j.pop(); }
	j.pop();
	auto writePairs = [&](const char *name, const std::unordered_map<uint64_t, uint64_t> &counts, size_t limit) {
		j.pushArray(name);
		for (const auto &p : Top(counts, limit)) { j.pushArray(); j.writeFloat((double)p.first); j.writeFloat((double)p.second); j.pop(); }
		j.pop();
	};
	writePairs("leaf", c.exeLeaf, 600);
	writePairs("inclusive", c.inclusive, 800);
	writePairs("outsideCallers", c.outsideCallers, 200);
	j.pop();
}

}  // namespace RollbackReplayProfiler

#else

namespace RollbackReplayProfiler {
void SetCorrectionActive(bool) {}
void ResetRound() {}
void WriteReport(json::JsonWriter &) {}
}  // namespace RollbackReplayProfiler

#endif
