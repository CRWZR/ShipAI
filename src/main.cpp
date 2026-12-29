// ShipAI, prototype 0.2
// But : verifier que la DLL se charge, qu'elle entend les evenements du
// vaisseau, et qu'elle sait jouer un son. Rien d'autre.

#include "pch.h"

#include <cstring>
#include <memory>

// Lecteur WAV de Windows (winmm). Declare a la main pour ne pas inclure
// windows.h, qui entre en conflit avec CommonLibSF.
extern "C" __declspec(dllimport) int __stdcall PlaySoundW(const wchar_t* a_sound, void* a_module, unsigned long a_flags);

namespace
{
	constexpr unsigned long kSndAsync = 0x00000001;
	constexpr unsigned long kSndNoDefault = 0x00000002;
	constexpr unsigned long kSndFilename = 0x00020000;

	// Dossier Data/SFSE/Plugins/ShipAI, calcule depuis l'emplacement de Starfield.exe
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

	void Play(const wchar_t* a_file)
	{
		const auto      path = SoundFolder() / a_file;
		std::error_code ec;
		if (!std::filesystem::exists(path, ec)) {
			REX::ERROR("Son introuvable : {}", path.filename().string());
			return;
		}
		const auto ok = PlaySoundW(path.c_str(), nullptr, kSndAsync | kSndNoDefault | kSndFilename);
		REX::INFO("Lecture de {} : {}", path.filename().string(), ok ? "OK" : "ECHEC");
	}

	// Empeche un son de se repeter si le jeu renvoie le meme evenement
	class Cooldown
	{
	public:
		bool Ready()
		{
			const std::scoped_lock lock{ _mutex };
			const auto             now = std::chrono::steady_clock::now();
			if (_started && now - _last < std::chrono::seconds(30)) {
				return false;
			}
			_started = true;
			_last = now;
			return true;
		}

	private:
		std::mutex                            _mutex;
		std::chrono::steady_clock::time_point _last{};
		bool                                  _started{ false };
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
				REX::INFO("DECOLLAGE (mon vaisseau) : etat={}", a_event.state);
				// 0 = debut du decollage, 1 = decollage termine
				if (a_event.state == 0 && _cooldown.Ready()) {
					Play(L"takeoff.wav");
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Cooldown _cooldown;
	};

	class GravJumpSink final : public RE::BSTEventSink<RE::Spaceship::GravJumpEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::GravJumpEvent& a_event, RE::BSTEventSource<RE::Spaceship::GravJumpEvent>*) override
		{
			if (IsPlayerShip(a_event.ship.get())) {
				REX::INFO("SAUT (mon vaisseau) : etat={}", a_event.state);
				if (_cooldown.Ready()) {
					Play(L"gravjump.wav");
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Cooldown _cooldown;
	};

	// CommonLibSF ne decrit pas le contenu de cet evenement. Hypothese a verifier :
	// meme forme que le decollage (vaisseau, puis etat). On ne suit pas le pointeur.
	class LandingSink final : public RE::BSTEventSink<RE::Spaceship::LandingEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::LandingEvent& a_event, RE::BSTEventSource<RE::Spaceship::LandingEvent>*) override
		{
			struct Guess
			{
				const void*   ship;
				std::uint32_t state;
			};
			Guess guess{};
			std::memcpy(&guess, reinterpret_cast<const void*>(std::addressof(a_event)), sizeof(guess.ship) + sizeof(guess.state));

			if (IsPlayerShip(guess.ship)) {
				REX::INFO("ATTERRISSAGE (mon vaisseau) : etat={}", guess.state);
				if (_cooldown.Ready()) {
					Play(L"startup.wav");
				}
			} else {
				REX::INFO("ATTERRISSAGE (autre vaisseau, ou forme inconnue)");
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Cooldown _cooldown;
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
			Play(L"startup.wav");
		}
	}
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse);
	REX::INFO("ShipAI 0.2 chargee");

	const auto messaging = SFSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnMessage)) {
		REX::ERROR("Impossible d'ecouter les messages SFSE");
		return false;
	}
	return true;
}
