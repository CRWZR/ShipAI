// S.E.L.E.N. 0.5 : Synthetic Evolving Lattice for Experimental Navigation
// Chaque situation a son dossier de repliques dans Data/SFSE/Plugins/SELEN.
// Le plugin en tire une au hasard, sans reprendre la derniere jouee.
// Avant de parler, elle attend que les PNJ autour du joueur se taisent.
// Ajouter une replique = deposer un .wav dans le bon dossier, sans recompiler.

#include "pch.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>
#include <thread>
#include <cstdio>
#include <utility>
#include <vector>

// Lecteur WAV de Windows (winmm). Declare a la main pour ne pas inclure
// windows.h, qui entre en conflit avec CommonLibSF.
extern "C" __declspec(dllimport) int __stdcall PlaySoundW(const wchar_t* a_sound, void* a_module, unsigned long a_flags);

namespace
{
	constexpr unsigned long kSndAsync = 0x00000001;
	constexpr unsigned long kSndNoDefault = 0x00000002;
	constexpr unsigned long kSndMemory = 0x00000004;

	const std::filesystem::path& SoundFolder()
	{
		static const std::filesystem::path folder = [] {
			std::wstring buffer(32768, L'\0');
			const auto   size = REX::W32::GetModuleFileNameW(nullptr, buffer.data(), static_cast<std::uint32_t>(buffer.size()));
			buffer.resize(size);
			return std::filesystem::path(buffer).parent_path() / L"Data" / L"SFSE" / L"Plugins" / L"SELEN";
		}();
		return folder;
	}

	// PlaySound n'a pas de reglage de volume : on charge le .wav en memoire et on
	// multiplie les echantillons avant de le jouer.
	void ApplyVolume(std::vector<char>& a_wav, int a_percent)
	{
		const auto u32 = [&](std::size_t a_at) { std::uint32_t v; std::memcpy(&v, a_wav.data() + a_at, 4); return v; };
		const auto u16 = [&](std::size_t a_at) { std::uint16_t v; std::memcpy(&v, a_wav.data() + a_at, 2); return v; };

		bool pcm16 = false;
		for (std::size_t at = 12; at + 8 <= a_wav.size();) {
			const std::size_t size = u32(at + 4), body = at + 8;
			const std::size_t end = std::min(body + size, a_wav.size());
			if (std::memcmp(a_wav.data() + at, "fmt ", 4) == 0 && end - body >= 16) {
				pcm16 = u16(body) == 1 && u16(body + 14) == 16;
			} else if (std::memcmp(a_wav.data() + at, "data", 4) == 0) {
				for (auto i = body; pcm16 && i + 2 <= end; i += 2) {
					std::int16_t sample;
					std::memcpy(&sample, a_wav.data() + i, 2);
					sample = static_cast<std::int16_t>(std::clamp(sample * a_percent / 100, -32768, 32767));
					std::memcpy(a_wav.data() + i, &sample, 2);
				}
				return;
			}
			at = body + size + (size & 1);
		}
	}

	bool PlayFile(const std::filesystem::path& a_file)
	{
		static std::mutex        mutex;
		static std::vector<char> playing;  // doit rester en vie pendant la lecture

		std::ifstream     stream{ a_file, std::ios::binary };
		std::vector<char> wav{ std::istreambuf_iterator<char>{ stream }, {} };
		if (wav.size() < 44 || std::memcmp(wav.data(), "RIFF", 4) != 0) {
			return false;
		}
		ApplyVolume(wav, Settings::volume);

		const std::scoped_lock lock{ mutex };
		PlaySoundW(nullptr, nullptr, 0);  // arrete la precedente avant de liberer sa memoire
		playing = std::move(wav);
		return PlaySoundW(reinterpret_cast<const wchar_t*>(playing.data()), nullptr, kSndAsync | kSndNoDefault | kSndMemory) != 0;
	}

	// Une situation : un dossier de .wav et un delai minimum entre deux repliques
	class Situation
	{
	public:
		Situation(const char* a_folder, std::chrono::seconds a_delay) :
			_folder(a_folder), _delay(a_delay)
		{}

		[[nodiscard]] const char* Name() const noexcept { return _folder; }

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

			const auto ok = PlayFile(file);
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

	using Clock = std::chrono::steady_clock;

	// Dernier sous-titre affiche : couvre aussi les voix sans personnage a
	// proximite (radio, autres vaisseaux), si les sous-titres sont actives.
	class Subtitles final :
		public RE::BSTEventSink<RE::ShowSubtitleEvent::Event>,
		public RE::BSTEventSink<RE::HideSubtitleEvent::Event>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::ShowSubtitleEvent::Event&, RE::BSTEventSource<RE::ShowSubtitleEvent::Event>*) override
		{
			_shownAt = Clock::now().time_since_epoch().count();
			return RE::BSEventNotifyControl::kContinue;
		}

		RE::BSEventNotifyControl ProcessEvent(const RE::HideSubtitleEvent::Event&, RE::BSTEventSource<RE::HideSubtitleEvent::Event>*) override
		{
			_shownAt = 0;
			return RE::BSEventNotifyControl::kContinue;
		}

		// Un sous-titre jamais efface ne doit pas la rendre muette : 8 s maximum
		[[nodiscard]] bool Visible() const
		{
			const auto shown = _shownAt.load();
			return shown != 0 && Clock::now() - Clock::time_point{ Clock::duration{ shown } } < std::chrono::seconds(8);
		}

	private:
		std::atomic<Clock::rep> _shownAt{ 0 };
	};

	Subtitles& GetSubtitles()
	{
		static Subtitles subtitles;
		return subtitles;
	}

	// Renvoie ce qui l'empeche de parler, ou nullptr si la voie est libre.
	// A appeler depuis le thread principal.
	const char* WhoIsTalking()
	{
		if (GetSubtitles().Visible()) {
			return "sous-titre affiche";
		}

		static const RE::BSFixedString dialogueMenu{ "DialogueMenu" };
		if (const auto ui = RE::UI::GetSingleton(); ui && ui->IsMenuOpen(dialogueMenu)) {
			return "dialogue en cours";
		}

		const auto player = RE::PlayerCharacter::GetSingleton();
		const auto lists = RE::ProcessLists::GetSingleton();
		if (!player || !lists) {
			return nullptr;
		}
		if (player->IsTalking()) {
			return "le joueur parle";
		}
		for (const auto& handle : lists->highActorHandles) {
			const auto actor = handle.get();
			// Seulement les personnages du meme lieu : l'equipage a bord
			if (actor && actor->parentCell == player->parentCell && actor->IsTalking()) {
				return "un PNJ parle";
			}
		}
		return nullptr;
	}

	// Garde la prochaine replique en attente jusqu'a ce que tout le monde se taise
	class Director
	{
	public:
		void Request(Situation& a_situation, std::chrono::milliseconds a_silence = kSilence)
		{
			if (!Settings::enabled) {
				return;
			}
			const std::scoped_lock lock{ _mutex };
			_pending = &a_situation;
			_silence = a_silence;
			_requested = Clock::now();
			_lastNoise = _requested;
			_reason = nullptr;
		}

		// Appele a chaque image par SFSE, sur le thread principal
		void Tick()
		{
			const auto now = Clock::now();
			if (now < _nextCheck) {
				return;
			}
			_nextCheck = now + std::chrono::milliseconds(150);

			Situation* ready = nullptr;
			{
				const std::scoped_lock lock{ _mutex };
				if (!_pending) {
					WatchOverlap(now);
					return;
				}
				if (const auto reason = WhoIsTalking()) {
					_lastNoise = now;
					if (reason != _reason) {
						_reason = reason;
						REX::INFO("{} : attend ({})", _pending->Name(), reason);
					}
				}
				if (now - _requested > kMaxWait) {
					REX::INFO("{} : abandonne, trop tard", _pending->Name());
					_pending = nullptr;
					return;
				}
				if (now - _lastNoise >= _silence) {
					ready = std::exchange(_pending, nullptr);
				}
			}
			if (ready) {
				ready->Speak();
				_spokeAt = now;
				_watching = true;
			}
		}

	private:
		// Pour le journal : quelqu'un s'est-il mis a parler juste apres elle ?
		void WatchOverlap(Clock::time_point a_now)
		{
			if (!_watching) {
				return;
			}
			if (a_now - _spokeAt > std::chrono::seconds(4)) {
				_watching = false;
			} else if (const auto reason = WhoIsTalking()) {
				_watching = false;
				REX::INFO("chevauchement possible : {}, {} ms apres elle", reason,
					std::chrono::duration_cast<std::chrono::milliseconds>(a_now - _spokeAt).count());
			}
		}

		// Silence exige avant de parler. Laisse aussi a l'equipage le temps de
		// reagir en premier au meme evenement.
		static constexpr std::chrono::milliseconds kSilence{ 1200 };
		// Au-dela, la replique n'a plus de sens
		static constexpr auto kMaxWait = std::chrono::seconds(14);

		std::mutex        _mutex;
		Situation*        _pending{ nullptr };
		const char*       _reason{ nullptr };
		Clock::time_point _requested{};
		Clock::time_point _lastNoise{};
		Clock::time_point _nextCheck{};
		Clock::time_point _spokeAt{};
		std::chrono::milliseconds _silence{ kSilence };
		bool              _watching{ false };
	};

	Director& GetDirector()
	{
		static Director director;
		return director;
	}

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
					// L'equipage reagit souvent au decollage : on lui laisse la priorite
					GetDirector().Request(_start, std::chrono::milliseconds(2500));
				} else if (a_event.state == 1) {
					GetDirector().Request(_done);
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
					GetDirector().Request(_request);
				} else if (a_event.state == 2) {
					GetDirector().Request(_arrive);
				} else if (a_event.state == 3) {
					GetDirector().Request(_fail);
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
					GetDirector().Request(_start);
				} else if (data.state == 1) {
					GetDirector().Request(_done);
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

			if (const auto show = RE::ShowSubtitleEvent::Event::GetEventSource()) {
				show->RegisterSink(&GetSubtitles());
			}
			if (const auto hide = RE::HideSubtitleEvent::Event::GetEventSource()) {
				hide->RegisterSink(&GetSubtitles());
			}

			if (const auto tasks = SFSE::GetTaskInterface()) {
				tasks->AddPermanentTask([] { GetDirector().Tick(); });
				REX::INFO("Attente des silences active");
			} else {
				REX::ERROR("Interface de taches SFSE introuvable");
			}
		}
	}
}

namespace
{
	void LoadSettings()
	{
		std::ifstream file{ SoundFolder() / L"settings.ini" };
		for (std::string line; std::getline(file, line);) {
			int value = 0;
			if (std::sscanf(line.c_str(), " volume = %d", &value) == 1) {
				Settings::volume = std::clamp(value, 0, Settings::kMaxVolume);
			} else if (std::sscanf(line.c_str(), " enabled = %d", &value) == 1) {
				Settings::enabled = value != 0;
			}
		}
		REX::INFO("Reglages : voix={} volume={}%", Settings::enabled.load(), Settings::volume.load());
	}

	void SaveSettings()
	{
		std::ofstream file{ SoundFolder() / L"settings.ini" };
		file << "; volume : 0 a " << Settings::kMaxVolume << ", enabled : 0 ou 1\n"
			 << "volume = " << Settings::volume.load() << "\nenabled = " << (Settings::enabled ? 1 : 0) << "\n";
		if (!file) {
			REX::WARN("Impossible d'enregistrer settings.ini");
		}
	}
}

// Attend que le curseur se pose : on n'enregistre et on ne parle qu'une fois
void Settings::Changed()
{
	static std::atomic<int> latest{ 0 };
	std::thread([mine = ++latest] {
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
		if (mine != latest) {
			return;
		}
		SaveSettings();
		if (enabled) {
			static Situation sample{ "landing_done", std::chrono::seconds(0) };
			sample.Speak();
		}
	}).detach();
}

SFSE_PLUGIN_LOAD(const SFSE::LoadInterface* a_sfse)
{
	SFSE::Init(a_sfse, { .trampoline = true, .trampolineSize = 128 });
	REX::INFO("S.E.L.E.N. 0.5 chargee");
	LoadSettings();

	if (a_sfse->RuntimeVersion() == SFSE::RUNTIME_SF_1_16_244) {
		Menu::Install();
	} else {
		REX::WARN("Autre version du jeu : pas de page dans les parametres, reglages dans settings.ini");
	}

	const auto messaging = SFSE::GetMessagingInterface();
	if (!messaging || !messaging->RegisterListener(OnMessage)) {
		REX::ERROR("Impossible d'ecouter les messages SFSE");
		return false;
	}
	return true;
}
