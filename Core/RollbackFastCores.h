#pragma once

// Phones pair fast and slow CPU cores (Vivo V2036: four at 1024, four at 572). In
// a match there the game thread spent 11% of its time on the slow ones and changed
// core 27 times a second (profile 2026-12-19). During a rollback match it now stays
// off the slowest group.
// The system also keeps a core only as fast as its load asks for: the Vivo's ran at
// 1450 of 2016 MHz, so every frame took 13.1 ms instead of 9.1 and a rollback-sized
// one 26 instead of 18 (measured 2026-12-24). Staying awake for the last 5 ms of a
// frame's wait instead of sleeping counts as load and brings the full speed back.
// Host scheduling only: the game's own timing is unchanged.

#include <algorithm>
#include <cstdint>
#include <vector>

#if defined(__ANDROID__)
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <dlfcn.h>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace RollbackFastCores {

// The cores outside the slowest group, or 0 to leave the choice to the system:
// cores alike, an unknown speed, or fewer than two fast ones (the renderer and the
// audio mixer need room too).
inline uint64_t Pick(const std::vector<int> &capacity) {
	if (capacity.empty() || capacity.size() > 64) return 0;
	const int slowest = *std::min_element(capacity.begin(), capacity.end());
	const int fastest = *std::max_element(capacity.begin(), capacity.end());
	if (slowest <= 0 || slowest * 10 > fastest * 7) return 0;
	uint64_t mask = 0;
	int count = 0;
	for (size_t i = 0; i < capacity.size(); ++i)
		if (capacity[i] * 10 > slowest * 11) { mask |= 1ULL << i; ++count; }
	return count >= 2 ? mask : 0;
}

struct Stats {
	uint64_t mask = 0;  // 0 = not used on this device
	int error = 0;      // errno of the last failed change
	uint64_t fastFrames = 0, slowFrames = 0;
	double averageMHz = 0.0;  // speed of the game thread's core, about twice a second
	int hottest = 0;          // highest thermal status of this match (0 none ... 6 shutdown)
	uint64_t awakeUs = 0;     // time spent awake instead of asleep
};

constexpr double AWAKE_SECONDS = 0.005;
constexpr int HOT_STATUS = 2;  // ATHERMAL_STATUS_MODERATE: the phone sleeps as usual again.

#if defined(__ANDROID__)
class MatchThread {
public:
	static MatchThread &Get() { static MatchThread instance; return instance; }
	void SetMatch(bool inMatch) {
		if (inMatch == inMatch_) return;
		inMatch_ = inMatch;
		if (inMatch) {
			const uint64_t mask = stats_.mask;
			stats_ = Stats{};
			stats_.mask = mask;
			frames_ = 0; sumMHz_ = 0.0; samplesMHz_ = 0;
			Apply();
			CheckHeat();
		} else {
			awake_.store(false, std::memory_order_relaxed);
			Release();
		}
	}
	// Call only where the frame limiter would sleep, on the game thread.
	bool Awake() const { return awake_.load(std::memory_order_relaxed) && gettid() == tid_; }
	void NoteAwake(double seconds) { stats_.awakeUs += (uint64_t)(seconds * 1000000.0); }
	// Once per new game frame, on the game thread. Returns true on a slow core.
	bool NoteFrame() {
		if (inMatch_ && gettid() != tid_) Apply();  // The render loop was restarted.
		const int cpu = sched_getcpu();
		++frames_;
		if (frames_ % 30 == 0) SampleSpeed(cpu);
		if (frames_ % 300 == 0) CheckHeat();
		if (!stats_.mask || cpu < 0 || cpu > 63) return false;
		const bool slow = !(stats_.mask >> cpu & 1);
		++(slow ? stats_.slowFrames : stats_.fastFrames);
		return slow;
	}
	const Stats &GetStats() const { return stats_; }
private:
	static std::vector<int> ReadSpeeds() {
		std::vector<int> speeds;
		const long cores = sysconf(_SC_NPROCESSORS_CONF);
		for (const char *file : {"/sys/devices/system/cpu/cpu%d/cpu_capacity", "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq"}) {
			speeds.clear();
			for (int i = 0; i < cores && i < 64; ++i) {
				char path[96];
				snprintf(path, sizeof(path), file, i);
				int value = 0;
				if (FILE *f = fopen(path, "r")) {
					if (fscanf(f, "%d", &value) != 1) value = 0;
					fclose(f);
				}
				if (value <= 0) { speeds.clear(); break; }
				speeds.push_back(value);  // Only the ratios count.
			}
			if (!speeds.empty()) break;
		}
		return speeds;
	}
	void SampleSpeed(int cpu) {
		char path[80];
		snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
		int kHz = 0;
		if (FILE *f = fopen(path, "r")) {
			if (fscanf(f, "%d", &kHz) != 1) kHz = 0;
			fclose(f);
		}
		if (kHz <= 0) return;
		sumMHz_ += kHz / 1000.0;
		stats_.averageMHz = sumMHz_ / ++samplesMHz_;
	}
	void CheckHeat() {
		// Android 11+. Without it there is nothing to ask: stay awake.
		using Acquire = void *(*)();
		using Status = int (*)(void *);
		static const Status getStatus = (Status)dlsym(RTLD_DEFAULT, "AThermal_getCurrentThermalStatus");
		static void *const manager = [] {
			const auto acquire = (Acquire)dlsym(RTLD_DEFAULT, "AThermal_acquireManager");
			return acquire ? acquire() : nullptr;
		}();
		const int status = manager && getStatus ? getStatus(manager) : 0;
		stats_.hottest = std::max(stats_.hottest, status);
		awake_.store(inMatch_ && status < HOT_STATUS, std::memory_order_relaxed);
	}
	void Apply() {
		if (!looked_) { looked_ = true; stats_.mask = Pick(ReadSpeeds()); }
		tid_ = gettid();
		oldNice_ = getpriority(PRIO_PROCESS, tid_);
		if (oldNice_ > -4 && setpriority(PRIO_PROCESS, tid_, -4) != 0) stats_.error = errno;
		haveOld_ = stats_.mask && sched_getaffinity(tid_, sizeof(old_), &old_) == 0;
		if (!haveOld_) return;
		cpu_set_t set;
		CPU_ZERO(&set);
		for (int i = 0; i < 64; ++i) if (stats_.mask >> i & 1) CPU_SET(i, &set);
		if (sched_setaffinity(tid_, sizeof(set), &set) != 0) { stats_.error = errno; haveOld_ = false; }
	}
	void Release() {
		if (haveOld_) sched_setaffinity(tid_, sizeof(old_), &old_);
		if (oldNice_ > -4) setpriority(PRIO_PROCESS, tid_, oldNice_);
		haveOld_ = false;
	}
	bool inMatch_ = false, looked_ = false, haveOld_ = false;
	pid_t tid_ = 0;
	int oldNice_ = 0;
	cpu_set_t old_{};
	Stats stats_;
	std::atomic<bool> awake_{false};
	uint32_t frames_ = 0, samplesMHz_ = 0;
	double sumMHz_ = 0.0;
};
inline void SetMatch(bool inMatch) { MatchThread::Get().SetMatch(inMatch); }
inline bool NoteFrame() { return MatchThread::Get().NoteFrame(); }
inline Stats GetStats() { return MatchThread::Get().GetStats(); }
inline bool Awake() { return MatchThread::Get().Awake(); }
inline void NoteAwake(double seconds) { MatchThread::Get().NoteAwake(seconds); }
#else
inline void SetMatch(bool) {}
inline bool NoteFrame() { return false; }
inline Stats GetStats() { return {}; }
inline bool Awake() { return false; }
inline void NoteAwake(double) {}
#endif

}  // namespace RollbackFastCores
