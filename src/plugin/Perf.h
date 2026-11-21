// Hearthshop - run your own shop in Skyrim Special Edition.
// Copyright (C) 2026 evodube. GPL-3.0 (LICENSE.txt).
#pragma once

// Anything of Hearthshop's that takes long enough to be felt (3 ms and more: a fifth of a frame at 60 fps) is written
// to Hearthshop.log with its name, so a hitch can be traced to what caused it.
namespace Perf
{
	class Timed
	{
	public:
		explicit Timed(const char* a_what) : what_(a_what), t0_(std::chrono::steady_clock::now()) {}
		~Timed()
		{
			const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0_).count();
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
}
