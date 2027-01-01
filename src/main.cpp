// S.E.L.E.N 0.8 : Synthetic Evolving Lattice for Experimental Navigation
// Chaque situation a son dossier de repliques dans Data/SFSE/Plugins/SELEN.
// Le plugin en tire une au hasard, sans reprendre la derniere jouee.
// Avant de parler, elle attend que les PNJ autour du joueur se taisent.
// Ajouter une replique = deposer un .wav dans le bon dossier, sans recompiler.

#include "pch.h"
#include "dock.h"
#include "settings.h"
#include "story.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <functional>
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
	Story g_story;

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

		enum class Result
		{
			kSpoken,
			kNoFile,
			kNotNow
		};

		Result Speak() noexcept
		{
			// Une erreur de fichier ne doit jamais faire planter le jeu
			try {
				return SpeakImpl();
			} catch (...) {
				REX::ERROR("{} : erreur pendant la lecture", _folder);
				return Result::kNotNow;
			}
		}

	private:
		using Files = std::vector<std::filesystem::path>;

		static Files List(const std::string& a_folder)
		{
			Files           files;
			std::error_code ec;
			for (std::filesystem::directory_iterator it{ SoundFolder() / L"voice" / a_folder, ec }, end; !ec && it != end; it.increment(ec)) {
				const auto ext = it->path().extension().wstring();
				if (ext == L".wav" || ext == L".WAV") {
					files.push_back(it->path());
				}
			}
			return files;
		}

		Result SpeakImpl()
		{
			const std::scoped_lock lock{ _mutex };

			const auto now = std::chrono::steady_clock::now();
			if (_played && now - _lastTime < _delay) {
				REX::INFO("{} : ignore, trop proche de la derniere", _folder);
				return Result::kNotNow;
			}

			// Une fois sur deux une annonce neutre, sinon une replique de son caractere actuel
			auto files = List(_folder);
			auto own = List(std::string{ _folder } + "_" + g_story.Stage());
			if (!own.empty() && (files.empty() || std::uniform_int_distribution<int>{ 0, 1 }(_random) == 1)) {
				files = std::move(own);
			}
			if (files.empty()) {
				REX::WARN("{} : aucun .wav", _folder);
				return Result::kNoFile;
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
			return ok ? Result::kSpoken : Result::kNoFile;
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
		static const RE::BSFixedString loadingMenu{ "LoadingMenu" };
		if (const auto ui = RE::UI::GetSingleton()) {
			if (ui->IsMenuOpen(dialogueMenu)) {
				return "dialogue en cours";
			}
			if (ui->IsMenuOpen(loadingMenu)) {
				return "ecran de chargement";
			}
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
		struct Options
		{
			std::chrono::milliseconds silence{ 1200 };   // calme exige avant de parler
			std::chrono::milliseconds maxWait{ 14000 };  // au-dela, la replique n'a plus de sens
			std::function<void()>     after{};           // une fois dite, ou si son .wav manque
			std::chrono::milliseconds notBefore{ 0 };    // delai minimum apres la demande
			const void*               place{ nullptr };  // si le joueur quitte ce lieu, elle se tait
		};

		void Request(Situation& a_situation) { Request(a_situation, Options{}); }

		void Request(Situation& a_situation, Options a_options)
		{
			if (!Settings::enabled) {
				return;
			}
			const std::scoped_lock lock{ _mutex };
			_pending = &a_situation;
			_options = std::move(a_options);
			_requested = Clock::now();
			_lastNoise = _requested;
			_reason = nullptr;
		}

		[[nodiscard]] bool IsPending(const Situation& a_situation)
		{
			const std::scoped_lock lock{ _mutex };
			return _pending == &a_situation;
		}

		// Partie chargee : ce qu'elle allait dire ne vaut plus
		void Forget()
		{
			const std::scoped_lock lock{ _mutex };
			_pending = nullptr;
			_calm = false;
		}

		// Dans deux minutes, si rien ne se passe, elle partagera peut-etre un souvenir
		void ExpectCalm()
		{
			const auto             player = RE::PlayerCharacter::GetSingleton();
			const std::scoped_lock lock{ _mutex };
			_calmPlace = player ? player->parentCell : nullptr;
			_calmAt = Clock::now() + std::chrono::minutes(2);
			_calm = true;
		}

		void NoCalm()
		{
			const std::scoped_lock lock{ _mutex };
			_calm = false;
		}

		// Appele a chaque image par SFSE, sur le thread principal
		void Tick()
		{
			const auto now = Clock::now();
			if (now < _nextCheck) {
				return;
			}
			_nextCheck = now + std::chrono::milliseconds(150);

			Situation*            ready = nullptr;
			std::function<void()> after;
			{
				const std::scoped_lock lock{ _mutex };
				if (!_pending) {
					WatchOverlap(now);
					Remember(now);
				}
				if (!_pending) {
					return;
				}
				if (_options.place) {
					const auto player = RE::PlayerCharacter::GetSingleton();
					if (player && player->parentCell != _options.place) {
						REX::INFO("{} : abandonne, le joueur est parti", _pending->Name());
						_pending = nullptr;
						return;
					}
				}
				const auto reason = WhoIsTalking();
				if (reason) {
					_lastNoise = now;
					if (reason != _reason) {
						_reason = reason;
						REX::INFO("{} : attend ({})", _pending->Name(), reason);
					}
				}
				if (!reason && now - _requested >= _options.notBefore && now - _lastNoise >= _options.silence) {
					ready = std::exchange(_pending, nullptr);
					after = std::move(_options.after);
				} else if (now - _requested > _options.maxWait) {
					REX::INFO("{} : abandonne", _pending->Name());
					_pending = nullptr;
				}
			}
			if (ready) {
				if (ready->Speak() != Situation::Result::kNotNow && after) {
					after();
				}
				_spokeAt = now;
				_watching = true;
			}
		}

	private:
		// Un souvenir, si le joueur est toujours au meme endroit et que tout est calme
		void Remember(Clock::time_point a_now)
		{
			if (!_calm || a_now < _calmAt) {
				return;
			}
			_calm = false;
			const auto next = g_story.NextMemory();
			const auto player = RE::PlayerCharacter::GetSingleton();
			if (next < 0 || !Settings::enabled || !player || player->parentCell != _calmPlace || player->IsInCombat()) {
				return;
			}
			static Situation memories[Story::kMemories]{
				{ "memory_1", std::chrono::seconds(0) }, { "memory_2", std::chrono::seconds(0) }, { "memory_3", std::chrono::seconds(0) }
			};
			_pending = &memories[next];
			_options = { std::chrono::milliseconds(4000), std::chrono::milliseconds(60000), [next] { g_story.Remember(next); }, {} };
			_requested = a_now;
			_lastNoise = a_now;
			_reason = nullptr;
		}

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

		std::mutex        _mutex;
		Situation*        _pending{ nullptr };
		const char*       _reason{ nullptr };
		Clock::time_point _requested{};
		Clock::time_point _lastNoise{};
		Clock::time_point _nextCheck{};
		Clock::time_point _spokeAt{};
		bool              _watching{ false };
		Options           _options;
		bool              _calm{ false };
		Clock::time_point _calmAt{};
		const void*       _calmPlace{ nullptr };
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

	std::atomic<Clock::rep> g_awokeAt{ 0 };

	void HasAwoken()
	{
		g_awokeAt = Clock::now().time_since_epoch().count();
		g_story.Awaken();
	}

	Situation& AwakeningEnd()
	{
		static Situation end{ "awakening_2", std::chrono::seconds(0) };
		return end;
	}

	Situation& AwakeningStart()
	{
		static Situation start{ "awakening_1", std::chrono::seconds(0) };
		return start;
	}

	// Son reveil encadre le vacarme des moteurs, qui va de 5 a 11 secondes environ :
	// quelques mots des l'appui, la suite quand le calme revient (facultative :
	// sans dossier awakening_2, elle s'eveille en silence).
	void WakeUpAtTakeOff()
	{
		GetDirector().Request(AwakeningStart(), { std::chrono::milliseconds(0), std::chrono::milliseconds(1500), [] {
										  GetDirector().Request(AwakeningEnd(), { std::chrono::milliseconds(300), std::chrono::milliseconds(60000), &HasAwoken, std::chrono::seconds(g_story.AwakeningPause()) });
									  },
										 {} });
	}

	// En orbite ou apres un saut : le calme se prete a ses grands moments
	void OnArrival(Situation& a_usual)
	{
		// Elle vient de se reveiller pendant la montee : on ne lui coupe pas la parole
		if (const auto awoke = g_awokeAt.load(); awoke != 0 && Clock::now() - Clock::time_point{ Clock::duration{ awoke } } < std::chrono::seconds(30)) {
			GetDirector().ExpectCalm();
			return;
		}

		static Situation captain{ "captain", std::chrono::seconds(0) };

		switch (g_story.OnArrival()) {
		case Story::Moment::kAwakening:
			// La suite est deja prevue, sinon quelqu'un parlait au decollage : on recommence ici
			if (!GetDirector().IsPending(AwakeningEnd())) {
				GetDirector().Request(AwakeningStart(), { std::chrono::milliseconds(1200), std::chrono::milliseconds(60000), &HasAwoken, {} });
			}
			break;
		case Story::Moment::kCaptain:
			GetDirector().Request(captain, { std::chrono::milliseconds(2000), std::chrono::milliseconds(60000), [] { g_story.MeetCaptain(); }, {} });
			break;
		default:
			GetDirector().Request(a_usual);
		}
		GetDirector().ExpectCalm();
	}

	// Avant son reveil, elle ne dit rien
	void Usual(Situation& a_situation)
	{
		GetDirector().NoCalm();
		if (g_story.Awake()) {
			GetDirector().Request(a_situation);
		}
	}

	// Une partie chargee peut mettre le joueur n'importe ou
	class LoadSink final : public RE::BSTEventSink<RE::TESLoadGameEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::TESLoadGameEvent&, RE::BSTEventSource<RE::TESLoadGameEvent>*) override
		{
			GetDirector().Forget();
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	class TakeOffSink final : public RE::BSTEventSink<RE::Spaceship::TakeOffEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::TakeOffEvent& a_event, RE::BSTEventSource<RE::Spaceship::TakeOffEvent>*) override
		{
			if (IsPlayerShip(a_event.ship.get())) {
				REX::INFO("DECOLLAGE : etat={}", a_event.state);
				if (a_event.state == 0) {
					const auto flight = g_story.CountFlight();
					REX::INFO("Vol numero {}, caractere : {}", flight, g_story.Stage());
					GetDirector().NoCalm();
					// Tout de suite, avant que les moteurs la couvrent, ou pas du tout
					if (g_story.Awake()) {
						GetDirector().Request(_start, { std::chrono::milliseconds(0), std::chrono::milliseconds(0), {}, {} });
					} else {
						WakeUpAtTakeOff();
					}
				} else if (a_event.state == 1) {
					OnArrival(_done);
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
					Usual(_request);
				} else if (a_event.state == 2) {
					OnArrival(_arrive);
				} else if (a_event.state == 3) {
					Usual(_fail);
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
					Usual(_start);
				} else if (data.state == 1) {
					Usual(_done);
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		Situation _start{ "landing_start", std::chrono::seconds(30) };
		Situation _done{ "landing_done", std::chrono::seconds(30) };
	};

	// Appele a chaque image sur le thread principal : le vaisseau s'est-il amarre ?
	void WatchDocking()
	{
		static DockWatch         watch;
		static Clock::time_point nextCheck{};
		static Situation         docked{ "dock_done", std::chrono::seconds(30) };
		static Situation         undocked{ "undock_done", std::chrono::seconds(30) };

		const auto now = Clock::now();
		if (now < nextCheck) {
			return;
		}
		nextCheck = now + std::chrono::milliseconds(150);

		static const RE::BSFixedString loadingMenu{ "LoadingMenu" };
		const auto                     ui = RE::UI::GetSingleton();
		const auto                     player = RE::PlayerCharacter::GetSingleton();
		const bool                     loading = !ui || ui->IsMenuOpen(loadingMenu);
		const auto                     ship = player && !loading ? player->GetSpaceship() : nullptr;

		const auto change = watch.Update(ship, ship && ship->IsSpaceshipDocked(), loading);
		if (change == DockWatch::Change::kNone) {
			return;
		}
		const bool isDocked = change == DockWatch::Change::kDocked;
		REX::INFO("{}", isDocked ? "AMARRE" : "DESAMARRE");
		GetDirector().NoCalm();
		if (g_story.Awake()) {
			// Une fois dans la station, le joueur n'est plus a portee de ses haut-parleurs
			Director::Options options;
			options.silence = std::chrono::milliseconds(600);
			options.maxWait = std::chrono::milliseconds(10000);
			options.place = player->parentCell;
			GetDirector().Request(isDocked ? docked : undocked, std::move(options));
		}
	}

	// Pour le journal seulement : CommonLibSF ne decrit pas le contenu de cet
	// evenement. On le note brut pour savoir un jour reconnaitre le debut de la manoeuvre.
	class DockSink final : public RE::BSTEventSink<RE::Spaceship::DockEvent>
	{
	public:
		RE::BSEventNotifyControl ProcessEvent(const RE::Spaceship::DockEvent& a_event, RE::BSTEventSource<RE::Spaceship::DockEvent>*) override
		{
			std::uint64_t data[3];
			std::memcpy(data, reinterpret_cast<const void*>(std::addressof(a_event)), sizeof(data));
			const auto who = [](std::uint64_t a_value) { return IsPlayerShip(reinterpret_cast<const void*>(a_value)) ? " (joueur)" : ""; };
			REX::INFO("SIGNAL AMARRAGE : {:X}{} | {:X}{} | {:X}", data[0], who(data[0]), data[1], who(data[1]), data[2]);
			return RE::BSEventNotifyControl::kContinue;
		}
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
			Register<RE::Spaceship::DockEvent, DockSink>("amarrage");
			Register<RE::TESLoadGameEvent, LoadSink>("chargement d'une partie");

			if (const auto show = RE::ShowSubtitleEvent::Event::GetEventSource()) {
				show->RegisterSink(&GetSubtitles());
			}
			if (const auto hide = RE::HideSubtitleEvent::Event::GetEventSource()) {
				hide->RegisterSink(&GetSubtitles());
			}

			if (const auto tasks = SFSE::GetTaskInterface()) {
				tasks->AddPermanentTask([] {
					WatchDocking();
					GetDirector().Tick();
				});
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
	REX::INFO("S.E.L.E.N 0.8 chargee");
	LoadSettings();
	g_story.Load(SoundFolder() / L"memory.ini");
	REX::INFO("Memoire : {} vols, caractere : {}, eveillee : {}", g_story.Flights(), g_story.Stage(), g_story.Awake());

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
