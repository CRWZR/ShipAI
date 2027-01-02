#pragma once

// La memoire de S.E.L.E.N. : combien de vols, ou elle en est, ce qu'elle a deja dit.
// Sans dependance au jeu, pour pouvoir etre testee a part.

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

class Story
{
public:
	static constexpr int kMemories = 3;
	static constexpr int kCities = 4;  // New Atlantis, Akila, Neon, Cydonia

	// Ce qu'elle doit dire en arrivant en orbite ou apres un saut
	enum class Moment
	{
		kAwakening,
		kCaptain,
		kUsual
	};

	void Load(const std::filesystem::path& a_file)
	{
		const std::scoped_lock lock{ _mutex };
		_file = a_file;
		std::ifstream file{ a_file };
		for (std::string line; std::getline(file, line);) {
			Read(line, " flights = %d", _flights);
			Read(line, " awake = %d", _awake);
			Read(line, " captain = %d", _captain);
			Read(line, " memories = %d", _memories);
			Read(line, " cities = %d", _cities);
			Read(line, " adaptation_from = %d", _adaptationFrom);
			Read(line, " crew_from = %d", _crewFrom);
			Read(line, " awakening_pause = %d", _awakeningPause);
		}
		_flights = std::max(_flights, 0);
		_memories = std::clamp(_memories, 0, kMemories);
		_awakeningPause = std::clamp(_awakeningPause, 0, 60);
	}

	int CountFlight()
	{
		const std::scoped_lock lock{ _mutex };
		++_flights;
		Save();
		return _flights;
	}

	[[nodiscard]] int Flights() const
	{
		const std::scoped_lock lock{ _mutex };
		return _flights;
	}

	[[nodiscard]] bool Awake() const
	{
		const std::scoped_lock lock{ _mutex };
		return _awake != 0;
	}

	// Secondes entre le decollage et la 2e partie de son reveil, quand les moteurs se calment
	[[nodiscard]] int AwakeningPause() const
	{
		const std::scoped_lock lock{ _mutex };
		return _awakeningPause;
	}

	[[nodiscard]] const char* Stage() const
	{
		const std::scoped_lock lock{ _mutex };
		// Elle ne dit "Captain" qu'apres la scene ou elle le decide
		return _captain ? "crew" : _flights >= _adaptationFrom ? "adaptation" : "prototype";
	}

	[[nodiscard]] Moment OnArrival() const
	{
		const std::scoped_lock lock{ _mutex };
		if (!_awake) {
			return Moment::kAwakening;
		}
		return _flights >= _crewFrom && !_captain ? Moment::kCaptain : Moment::kUsual;
	}

	// Prochain souvenir, de 0 a 2, ou -1. Ils sont repartis dans la periode d'adaptation.
	[[nodiscard]] int NextMemory() const
	{
		const std::scoped_lock lock{ _mutex };
		if (!_awake || _memories >= kMemories) {
			return -1;
		}
		const int due = _adaptationFrom + (_crewFrom - _adaptationFrom) * (_memories + 1) / (kMemories + 1);
		return _flights >= due ? _memories : -1;
	}

	[[nodiscard]] bool Visited(int a_city) const
	{
		const std::scoped_lock lock{ _mutex };
		return (_cities & (1 << a_city)) != 0;
	}

	void Visit(int a_city)
	{
		const std::scoped_lock lock{ _mutex };
		_cities |= 1 << a_city;
		Save();
	}

	void Awaken() { Set(_awake, 1); }
	void MeetCaptain() { Set(_captain, 1); }
	void Remember(int a_memory) { Set(_memories, a_memory + 1); }

private:
	static void Read(const std::string& a_line, const char* a_format, int& a_value) { std::sscanf(a_line.c_str(), a_format, &a_value); }

	void Set(int& a_what, int a_to)
	{
		const std::scoped_lock lock{ _mutex };
		a_what = a_to;
		Save();
	}

	void Save() const
	{
		if (_file.empty()) {
			return;
		}
		std::ofstream file{ _file };
		file << "; S.E.L.E.N memory. Edit only while the game is closed. Delete this file to make her start over.\n"
			 << "flights = " << _flights << "\nawake = " << _awake << "\ncaptain = " << _captain << "\nmemories = " << _memories
			 << "\n\n; Cities she has commented on: add 1 for New Atlantis, 2 for Akila, 4 for Neon, 8 for Cydonia\ncities = " << _cities
			 << "\n\n; Number of flights before her personality changes\nadaptation_from = " << _adaptationFrom << "\ncrew_from = " << _crewFrom
			 << "\n\n; Seconds between takeoff and the second part of her awakening\nawakening_pause = " << _awakeningPause << "\n";
	}

	mutable std::mutex    _mutex;
	std::filesystem::path _file;
	int                   _flights{ 0 };
	int                   _awake{ 0 };
	int                   _captain{ 0 };
	int                   _memories{ 0 };
	int                   _cities{ 0 };
	int                   _adaptationFrom{ 11 };
	int                   _crewFrom{ 31 };
	int                   _awakeningPause{ 11 };
};
