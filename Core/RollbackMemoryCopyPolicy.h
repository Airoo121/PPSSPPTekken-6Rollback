#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

// Host-only scheduling policy. Every observation is a required complete copy;
// calibration never adds an extra copy or changes any serialized state byte.
class RollbackMemoryCopyPolicy {
public:
	enum class Mode { Owner, Helpers };
	struct Stats {
		size_t bytes = 0;
		int parts = 0;
		uint64_t revision = 0, ownerSamples = 0, helperSamples = 0;
		double ownerMedianUs = 0, helperMedianUs = 0;
		Mode preferred = Mode::Owner;
		bool calibrating = true;
	};
	Mode Choose(size_t bytes, int parts) {
		if (bytes != bytes_ || parts != parts_) {
			bytes_ = bytes; parts_ = parts; windows_ = {}; preferred_ = Mode::Owner; ++revision_;
		}
		if (!bytes || parts < 2) return Mode::Owner;
		if (windows_[0].count < WINDOW || windows_[1].count < WINDOW)
			return windows_[0].count <= windows_[1].count ? Mode::Owner : Mode::Helpers;
		return preferred_;
	}
	void Observe(Mode mode, double us) {
		if (!bytes_ || parts_ < 1 || !std::isfinite(us) || us <= 0 ||
			(mode != Mode::Owner && mode != Mode::Helpers) || (mode == Mode::Helpers && parts_ < 2)) return;
		auto &window = windows_[mode == Mode::Helpers ? 1 : 0];
		window.samples[window.count++ % WINDOW] = us;
		if (windows_[0].count >= WINDOW && windows_[1].count >= WINDOW) {
			// Prefer fewer competing threads unless helpers are more than 10%
			// faster. A deteriorating selected mode can trigger a new choice as
			// its real copy timings replace the old window; no forced slow probes.
			preferred_ = Median(windows_[1]) < Median(windows_[0]) * 0.9 ? Mode::Helpers : Mode::Owner;
		}
	}
	Stats GetStats() const {
		return {bytes_, parts_, revision_, windows_[0].count, windows_[1].count,
			Median(windows_[0]), Median(windows_[1]), preferred_,
			parts_ >= 2 && (windows_[0].count < WINDOW || windows_[1].count < WINDOW)};
	}
private:
	static constexpr size_t WINDOW = 8;
	struct Window { std::array<double, WINDOW> samples{}; uint64_t count = 0; };
	static double Median(const Window &window) {
		const size_t count = (size_t)std::min<uint64_t>(WINDOW, window.count);
		if (!count) return 0;
		auto values = window.samples;
		std::sort(values.begin(), values.begin() + count);
		return count & 1 ? values[count / 2] : (values[count / 2 - 1] + values[count / 2]) / 2;
	}
	size_t bytes_ = 0;
	int parts_ = 0;
	uint64_t revision_ = 0;
	std::array<Window, 2> windows_{};
	Mode preferred_ = Mode::Owner;
};
