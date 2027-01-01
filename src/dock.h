#pragma once

// Interprete le signal d'amarrage du jeu. Sans dependance au jeu, pour pouvoir
// etre teste a part. Forme relevee en jeu (1.16.244) apres les deux vaisseaux :
// un octet "termine" (0 ou 1), puis, 4 octets plus loin, 0 = amarrage, 1 = desamarrage.

#include <chrono>
#include <cstdint>

class DockWatch
{
public:
	using Time = std::chrono::steady_clock::time_point;

	enum class Change
	{
		kNone,
		kDocked,
		kUndocked
	};

	// On n'annonce que la fin d'une vraie manoeuvre, dont on a vu le debut. Un
	// amarrage instantane (voyage rapide, partie chargee) reste silencieux.
	Change Update(std::uint64_t a_data, Time a_now)
	{
		const auto complete = a_data & 0xFF;
		const auto kind = (a_data >> 32) & 0xFF;
		if (complete > 1 || kind > 1) {
			return Change::kNone;
		}
		if (!complete) {
			_running = true;
			_kind = kind;
			_start = a_now;
			return Change::kNone;
		}
		const auto elapsed = a_now - _start;
		const bool seen = _running && _kind == kind && elapsed >= std::chrono::seconds(1) && elapsed < std::chrono::minutes(3);
		_running = false;
		if (!seen) {
			return Change::kNone;
		}
		return kind == 0 ? Change::kDocked : Change::kUndocked;
	}

	void Forget() { _running = false; }

private:
	bool          _running{ false };
	std::uint64_t _kind{ 0 };
	Time          _start{};
};
