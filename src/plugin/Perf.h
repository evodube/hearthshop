// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Anything of Hearthshop's that takes long enough to be felt (3 ms and more: a fifth of a frame at 60 fps) is written
// to Hearthshop.log with its name, so a hitch can be traced to what caused it.
namespace Perf
{
	// every timed piece of work, added up between reports (a minute's): how often, how long all told, the longest
	struct Acc
	{
		double        total = 0.0, worst = 0.0;
		std::uint32_t n = 0;
	};
	inline std::mutex& Mtx()
	{
		static std::mutex m;
		return m;
	}
	inline std::map<std::string, Acc>& Accs()
	{
		static std::map<std::string, Acc> m;
		return m;
	}
	inline void Add(const char* a_what, double a_ms)
	{
		std::lock_guard lk(Mtx());
		auto&           a = Accs()[a_what];
		a.total += a_ms;
		a.worst = (std::max)(a.worst, a_ms);
		++a.n;
	}

	class Timed
	{
	public:
		explicit Timed(const char* a_what) : what_(a_what), t0_(std::chrono::steady_clock::now()) {}
		~Timed()
		{
			const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count();
			Add(what_, ms);
			if (ms >= 3.0) {
				spdlog::info("Slow: {} took {:.1f} ms", what_, ms);
			}
		}
		Timed(const Timed&) = delete;
		Timed& operator=(const Timed&) = delete;

	private:
		const char*                           what_;
		std::chrono::steady_clock::time_point t0_;
	};

	// The minute's work, written to the log and started afresh: where you were, the game's own frames, then each of
	// Hearthshop's pieces of work (each frame's at most a few hundredths of a millisecond when there's nothing to do)
	inline void Report(const std::string& a_where, double a_seconds, std::uint32_t a_frames, double a_frameMs, double a_worstFrameMs,
		const std::string& a_extra)
	{
		std::map<std::string, Acc> accs;
		{
			std::lock_guard lk(Mtx());
			accs.swap(Accs());
		}
		const double fps = a_seconds > 0.0 ? a_frames / a_seconds : 0.0;
		spdlog::info("Perf, the last {:.0f} s ({}): the game's frames {:.1f} ms on average ({:.0f} fps), the longest {:.1f} ms{}", a_seconds,
			a_where, a_frames ? a_frameMs / a_frames : 0.0, fps, a_worstFrameMs, a_extra);
		std::vector<std::pair<std::string, Acc>> list(accs.begin(), accs.end());
		std::sort(list.begin(), list.end(), [](const auto& x, const auto& y) { return x.second.total > y.second.total; });
		for (const auto& [what, a] : list) {
			spdlog::info("  {}: {:.2f} ms all told, {} time(s), {:.3f} ms on average, the longest {:.2f} ms ({:.2f}% of the game's time)", what,
				a.total, a.n, a.n ? a.total / a.n : 0.0, a.worst, a_seconds > 0.0 ? a.total / (a_seconds * 10.0) : 0.0);
		}
	}
}
