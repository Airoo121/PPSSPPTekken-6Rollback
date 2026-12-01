#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "Common/Thread/ThreadUtil.h"

// Host diagnostics only: one immutable report in flight and at most one pending.
// The emulation owner submits reports and calls Flush before a synchronous final
// report. The worker never reads emulated memory or captures its owner session.
class RollbackReportWriter {
public:
	struct Stats {
		uint64_t submitted = 0, completed = 0, coalesced = 0, failures = 0;
		double totalUs = 0, maximumUs = 0, lastUs = 0;
	};
	explicit RollbackReportWriter(std::function<bool(const std::string &)> write)
		: write_(std::move(write)), worker_([this] { Run(); }) {}
	~RollbackReportWriter() {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			stopping_ = true;
		}
		wake_.notify_all();
		worker_.join();  // Drain the last report before releasing callback storage.
	}
	RollbackReportWriter(const RollbackReportWriter &) = delete;
	RollbackReportWriter &operator=(const RollbackReportWriter &) = delete;

	void Submit(std::string report) {
		{
			std::lock_guard<std::mutex> lock(mutex_);
			++stats_.submitted;
			if (pending_) ++stats_.coalesced;
			latest_ = std::move(report);
			pending_ = true;
		}
		wake_.notify_all();
	}
	void Flush() {
		std::unique_lock<std::mutex> lock(mutex_);
		wake_.wait(lock, [this] { return !pending_ && !busy_; });
	}
	Stats GetStats() const {
		std::lock_guard<std::mutex> lock(mutex_);
		return stats_;
	}
private:
	void Run() {
		SetCurrentThreadName("RollbackReport");
		std::unique_lock<std::mutex> lock(mutex_);
		for (;;) {
			wake_.wait(lock, [this] { return pending_ || stopping_; });
			if (!pending_) return;
			std::string report = std::move(latest_);
			pending_ = false;
			busy_ = true;
			lock.unlock();
			const auto start = std::chrono::steady_clock::now();
			bool success = false;
			try {
				// Scoped storage uses JNI. Detach after each report so temporary
				// Java references do not accumulate on this native worker.
				AndroidJNIThreadContext jni;
				success = write_(report);
			} catch (...) { /* Diagnostic I/O cannot stop emulation. */ }
			const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
			lock.lock();
			++stats_.completed;
			if (!success) ++stats_.failures;
			stats_.totalUs += us;
			if (us > stats_.maximumUs) stats_.maximumUs = us;
			stats_.lastUs = us;
			busy_ = false;
			wake_.notify_all();
		}
	}
	std::function<bool(const std::string &)> write_;
	mutable std::mutex mutex_;
	std::condition_variable wake_;
	std::string latest_;
	Stats stats_;
	bool pending_ = false, busy_ = false, stopping_ = false;
	std::thread worker_;
};
