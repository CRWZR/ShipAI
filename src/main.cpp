// ShipAI, prototype 0.3
// Chaque situation a son dossier de repliques dans Data/SFSE/Plugins/ShipAI.
// Le plugin en tire une au hasard, sans reprendre la derniere jouee.
// Ajouter une replique = deposer un .wav dans le bon dossier, sans recompiler.

#include "pch.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

// Lecteur WAV de Windows (winmm). Declare a la main pour ne pas inclure
// windows.h, qui entre en conflit avec CommonLibSF.
extern "C" __declspec(dllimport) int __stdcall PlaySoundW(const wchar_t* a_sound, void* a_module, unsigned long a_flags);

namespace
{
	constexpr unsigned long kSndAsync = 0x00000001;
	constexpr unsigned long kSndNoDefault = 0x00000002;
	constexpr unsigned long kSndFilename = 0x00020000;

	const std::filesystem::path& SoundFolder()
	{
		static const std::filesystem::path folder = [] {
			std::wstring buffer(32768, L'\0');
			const auto   size = REX::W32::GetModuleFileNameW(nullptr, buffer.data(), static_cast<std::uint32_t>(buffer.size()));
			buffer.resize(size);
			return std::filesystem::path(buffer).parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"ShipAI";
		}();
		return folder;
	}

	// Une situation : un dossier de .wav et un delai minimum entre deux repliques
	class Situation
	{
	public:
		Situation(const char* a_folder, std::chrono::seconds a_delay) :
			_folder(a_folder), _delay(a_delay)
		{}

		void Speak() noexcept
		{
			// Une erreur de fichier ne doit jamais faire planter le jeu
			try {
				SpeakImpl();
			} catch (...) {
				REX::ERROR("{} : erreur pendant la lecture", _folder);
			}
		}

	private:
		void SpeakImpl()
		{
			const std::scoped_lock lock{ _mutex };

			const auto now = std::chrono::steady_clock::now();
			if (_played && now - _lastTime < _delay) {
				REX::INFO("{} : ignore, trop proche de la derniere", _folder);
				return;
			}

			std::vector<std::filesystem::path> files;
			std::error_code                    ec;
			for (std::filesystem::directory_iterator it{ SoundFolder() / _folder, ec }, end; !ec && it != end; it.increment(ec)) {
				const auto ext = it->path().extension().wstring();
				if (ext == L".wav" || ext == L".WAV") {
					files.push_back(it->path());
				}
			}
			if (files.empty()) {
				REX::WARN("{} : aucun .wav dans ce dossier", _folder);
				return;
			}

			if (files.size() > 1) {
				std::erase(files, _lastFile);
			}
			std::uniform_int_distribution<std::size_t> pick{ 0, files.size() - 1 };
			const auto                                 file = files[pick(_random)];

			const auto ok = PlaySoundW(file.c_str(), nullptr, kSndAsync | kSndNoDefault | kSndFilename);
			_played = true;
			_lastTime = now;
			_lastFile = file;
			REX::INFO("{} : {} ({})", _folder, file.filename().string(), ok ? "OK" : "ECHEC");
		}

		const char*                           _folder;
		std::chrono::seconds                  _delay;
		std::mutex                            _mutex;
		std::mt19937                          _random{ std::random_device{}() };
		std::chrono::steady_clock::time_point _lastTime{};
		std::filesystem::path                 _lastFile;
		bool                                  _played{ false };
	};

	// Vrai si l'evenement concerne le vaisseau du joueur. On compare seulement
	// les adresses, sans rien lire a l'interieur du vaisseau.
	bool IsPlayerShip(const void* a_ship)
	{
		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto mine = player ? player->GetSpaceship() : nullptr;
		return mine && a_ship == static_cast<const void*>(mine);
	}

	class TakeOffSink final : public RE::BSTEventSink<RE::Spaceship::TakeOffEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::TakeOffEvent& a_event, RE::BSTEventSource<RE::Spaceship::TakeOffEvent>*) override
		{
			if (IsPlayerShip(a_event.ship.get())) {
				REX::INFO("DECOLLAGE : etat={}", a_event.state);
				if (a_event.state == 0) {
					_start.Speak();
				} else if (a_event.state == 1) {
					_done.Speak();
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Situation _start{ "takeoff_start", std::chrono::seconds(30) };
		Situation _done{ "takeoff_done", std::chrono::seconds(30) };
	};

	class GravJumpSink final : public RE::BSTEventSink<RE::Spaceship::GravJumpEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::GravJumpEvent& a_event, RE::BSTEventSource<RE::Spaceship::GravJumpEvent>*) override
		{
			if (IsPlayerShip(a_event.ship.get())) {
				REX::INFO("SAUT : etat={}", a_event.state);
				// 0 = demande, 1 = animation, 2 = arrive, 3 = echec.
				// 0 arrive meme si le moteur n'est pas alimente : les repliques
				// de jump_request parlent donc de preparation, pas de depart.
				if (a_event.state == 0) {
					_request.Speak();
				} else if (a_event.state == 2) {
					_arrive.Speak();
				} else if (a_event.state == 3) {
					_fail.Speak();
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Situation _request{ "jump_request", std::chrono::seconds(120) };
		Situation _arrive{ "jump_arrive", std::chrono::seconds(20) };
		Situation _fail{ "jump_fail", std::chrono::seconds(60) };
	};

	// CommonLibSF ne decrit pas le contenu de cet evenement. Forme verifiee en jeu
	// (1.16.244) : le vaisseau, puis l'etat (0 = debut, 1 = pose).
	class LandingSink final : public RE::BSTEventSink<RE::Spaceship::LandingEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::LandingEvent& a_event, RE::BSTEventSource<RE::Spaceship::LandingEvent>*) override
		{
			struct Data
			{
				const void*   ship;
				std::uint32_t state;
			};
			Data data{};
			std::memcpy(&data, reinterpret_cast<const void*>(std::addressof(a_event)), sizeof(data.ship) + sizeof(data.state));

			if (IsPlayerShip(data.ship)) {
				REX::INFO("ATTERRISSAGE : etat={}", data.state);
				if (data.state == 0) {
					_start.Speak();
				} else if (data.state == 1) {
					_done.Speak();
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Situation _start{ "landing_start", std::chrono::seconds(30) };
		Situation _done{ "landing_done", std::chrono::seconds(30) };
	};

	template <class Event, class Sink>
	void Register(const char* a_name)
	{
		static Sink sink;
		if (const auto source = Event::GetEventSource()) {
			source->RegisterSink(&sink);
			REX::INFO("Ecoute active : {}", a_name);
		} else {
			REX::ERROR("Source introuvable : {}", a_name);
		}
	}

	void OnMessage(SFSE::MessagingInterface::Message* a_message)
	{
		if (a_message && a_message->type == SFSE::MessagingInterface::kPostDataLoad) {
			Register<RE::Spaceship::TakeOffEvent, TakeOffSink>("decollage");
			Register<RE::Spaceship::GravJumpEvent, GravJumpSink>("saut gravitationnel");
			Register<RE::Spaceship::LandingEvent, LandingSink>("atterrissage");
		}
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);
	REX::INFO("ShipAI 0.3 chargee");

	const auto messaging = SFSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnMessage)) {
		REX::ERROR("Impossible d'ecouter les messages SFSE");
		return false;
	}
	return true;
}
