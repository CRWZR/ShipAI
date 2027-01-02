#pragma once

// Reglages partages, lus dans settings.ini

#include <atomic>

namespace Settings
{
	inline constexpr int kMaxVolume = 150;

	inline std::atomic<int>  volume{ 70 };
	inline std::atomic<bool> enabled{ true };
}
