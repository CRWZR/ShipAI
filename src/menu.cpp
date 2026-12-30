// La page SELEN dans le menu Parametres du jeu.
//
// Derive de Menu.cpp et main.cpp de SoftLanding 1.2.1, Copyright (C) 2026 Cave069,
// licence GPL-3.0 : https://www.nexusmods.com/starfield/mods/19238
// Modifie en decembre 2026 : une seule page, et cohabitation avec SoftLanding.
//
// Valable pour Starfield 1.16.244 uniquement.

#include "pch.h"
#include "settings.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <excpt.h>
#include <intrin.h>
#include <string>
#include <string_view>

namespace
{
	constexpr std::uint8_t kPage = 97;        // celles du jeu vont de 0 a 6, SoftLanding prend 83 et 84
	constexpr std::uint8_t kLastGamePage = 6;
	constexpr std::uint32_t kVoice = 240;     // numeros de nos lignes, sur un octet ; SoftLanding occupe 200 a 220
	constexpr std::uint32_t kVolume = 241;
	constexpr std::uint64_t kAddHeader = 88877;

	bool g_broken = false;

	std::uintptr_t Address(std::uint64_t a_id) { return REL::ID(a_id).address(); }

	bool French()
	{
		static const bool french = [] {
			const auto settings = RE::INISettingCollection::GetSingleton();
			const auto language = settings ? settings->GetSetting("sLanguage:General") : nullptr;
			const auto text = language ? language->GetString() : std::string_view{};
			return text.starts_with("fr") || text.starts_with("FR");
		}();
		return french;
	}

	const char* Word(const char* a_english, const char* a_french) { return French() ? a_french : a_english; }

	template <class Result = void, class... Args>
	Result Call(std::uint64_t a_id, Args... a_args)
	{
		return reinterpret_cast<Result (*)(Args...)>(Address(a_id))(a_args...);
	}

	template <class Result = void, class... Args>
	Result Virtual(void* a_this, std::size_t a_index, Args... a_args)
	{
		return (*reinterpret_cast<Result (***)(void*, Args...)>(a_this))[a_index](a_this, a_args...);
	}

	std::byte* Off(void* a_from, std::size_t a_by) { return static_cast<std::byte*>(a_from) + a_by; }

	// Valeurs affichables par l'interface du jeu : 08 proprietaire, 18 valeur
	template <class T>
	void Put(void* a_value, T a_to)
	{
		if (auto* const owner = *reinterpret_cast<void**>(Off(a_value, 0x08)); owner && Virtual<bool>(owner, 5)) {
			Virtual(owner, 2, a_value);
		}
		auto& value = *reinterpret_cast<T*>(Off(a_value, 0x18));
		if (value != a_to) {
			value = a_to;
			Virtual(a_value, 9, true);
		}
	}
	void  Put(void* a_value, const char* a_text) { Virtual(a_value, 13, a_text); }
	void* Data(void* a_nested) { return Virtual<void*>(a_nested, 11); }

	std::string VolumeText() { return std::to_string(Settings::volume.load()) + "%"; }

	// Une ligne : 00 nom, 20 description, 60 numero, 80 genre, A0 page, 128 curseur, 2B0 interrupteur
	template <class Fill>
	void Line(void* a_list, std::uint32_t a_number, std::uint32_t a_kind, const char* a_name, const char* a_about, Fill a_fill)
	{
		alignas(16) std::byte line[0x4A0]{};
		Call(88730, static_cast<void*>(line));
		Put(Off(line, 0x00), a_name);
		Put(Off(line, 0x20), a_about);
		Put(Off(line, 0x60), a_number);
		Put(Off(line, 0x80), a_kind);
		Put(Off(line, 0xA0), static_cast<std::uint32_t>(kPage));
		a_fill(static_cast<void*>(line));
		Call(88843, a_list, static_cast<void*>(line));
		Call(88731, static_cast<void*>(line));
	}

	void Lines(void* a_list)
	{
		Line(a_list, kVoice, 3, Word("Voice", "Voix"), Word("Whether SELEN speaks at all.", "Active ou coupe la voix de SELEN."), [](void* a_line) {
			Put(Data(Off(a_line, 0x2B0)), Settings::enabled.load());
		});
		Line(a_list, kVolume, 0, "Volume", Word("How loud SELEN speaks. 100% is the usual volume.", "Volume de la voix de SELEN. 100% est le volume normal."), [](void* a_line) {
			void* const data = Data(Off(a_line, 0x128));
			Put(data, static_cast<float>(Settings::volume) / static_cast<float>(Settings::kMaxVolume));
			Put(Off(data, 0x20), VolumeText().c_str());
		});
	}

	// Si quelque chose dans le menu n'est pas comme prevu, on n'y touche plus
	template <class Function>
	bool Tried(Function a_function)
	{
		__try {
			a_function();
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	void Broken()
	{
		g_broken = true;
		REX::ERROR("Menu Parametres : contenu inattendu, page SELEN abandonnee. settings.ini marche toujours");
	}

	void* g_header = nullptr;
	void* g_clear = nullptr;
	void* g_reset = nullptr;
	void* g_switch = nullptr;
	void* g_slider = nullptr;

	// Ajoute notre page apres la derniere du jeu : 00 nom, 20 numero.
	// Un autre mod accroche ici peut nous rappeler pour ses propres pages : on ne
	// reagit donc qu'a celle du jeu, et on ajoute la notre par la fonction d'origine.
	void HeaderHook(void* a_list, void* a_header)
	{
		const auto number = *reinterpret_cast<const std::uint32_t*>(Off(a_header, 0x20 + 0x18));
		reinterpret_cast<decltype(&HeaderHook)>(g_header)(a_list, a_header);
		if (g_broken || number > kLastGamePage) {
			REX::INFO("Menu Parametres : page {} laissee telle quelle", number);
			return;
		}
		if (Tried([&] {
				Put(a_header, "SELEN");
				Put(Off(a_header, 0x20), static_cast<std::uint32_t>(kPage));
				Call(kAddHeader, a_list, a_header);
			})) {
			REX::INFO("Menu Parametres : page SELEN ajoutee");
		} else {
			Broken();
		}
	}

	// Le jeu vide une page avant de la remplir ; il ne connait pas nos lignes
	void ClearHook(void* a_lines, const std::uint8_t* a_page)
	{
		const bool ours = *a_page == kPage;
		reinterpret_cast<decltype(&ClearHook)>(g_clear)(a_lines, a_page);
		if (ours && !g_broken && !Tried([&] { Lines(Off(a_lines, 0) - 0x28); })) {
			Broken();
		}
	}

	// Bouton "Par defaut". Le jeu remplit ensuite la page lui-meme.
	void ResetHook(void* a_model, std::uint8_t a_page)
	{
		if (a_page == kPage) {
			Settings::enabled = true;
			Settings::volume = Settings::kUsualVolume;
			Settings::Changed();
		}
		reinterpret_cast<decltype(&ResetHook)>(g_reset)(a_model, a_page);
	}

	struct Switched
	{
		std::uint32_t number;
		bool          on;
	};
	struct Slid
	{
		std::uint32_t number;
		float         value;
		std::byte     text[16];
	};

	void SwitchHook(const Switched* a_what, void* a_model)
	{
		if (a_what->number == kVoice) {
			Settings::enabled = a_what->on;
			Settings::Changed();
		}
		reinterpret_cast<decltype(&SwitchHook)>(g_switch)(a_what, a_model);
	}

	void SliderHook(void* a_to, Slid* a_what)
	{
		if (a_what->number == kVolume && a_what->value >= 0.0f && a_what->value <= 1.0f) {
			constexpr int step = 5;
			Settings::volume = static_cast<int>(std::lround(a_what->value * Settings::kMaxVolume / step)) * step;
			Settings::Changed();
			const auto text = VolumeText();
			Call(36345, static_cast<void*>(a_what->text), text.c_str(), std::uint64_t{ 0 });
		}
		reinterpret_cast<decltype(&SliderHook)>(g_slider)(a_to, a_what);
	}

	struct Place
	{
		std::uint64_t in, at, to;  // fonction, position de l'appel, fonction appelee dans le jeu intact
		void*         hook;
		void**        original;
	};

	const Place kPlaces[]{
		{ 89074, 0x1A, 88707, reinterpret_cast<void*>(&SwitchHook), &g_switch },
		{ 88691, 0x1352, 88972, reinterpret_cast<void*>(&SliderHook), &g_slider },
		{ 88709, 0x11B, 88757, reinterpret_cast<void*>(&ResetHook), &g_reset },
		{ 88725, 0x4E, 88974, reinterpret_cast<void*>(&ClearHook), &g_clear },
		{ 88718, 0x9B6, kAddHeader, reinterpret_cast<void*>(&HeaderHook), &g_header },  // en dernier : rend la page visible
	};

	// Ou mene l'appel : au jeu, ou deja a un autre mod, qu'on appellera alors a sa suite. 0 si ce n'est pas l'appel attendu.
	std::uintptr_t Target(const Place& a_place)
	{
		const auto at = Address(a_place.in) + a_place.at;
		if (*reinterpret_cast<const std::uint8_t*>(at) != 0xE8) {
			return 0;
		}
		std::int32_t by;
		std::memcpy(&by, reinterpret_cast<const void*>(at + 1), sizeof(by));
		const auto target = at + 5 + by;
		if (target == Address(a_place.to)) {
			return target;
		}
		const auto game = reinterpret_cast<std::uintptr_t>(REX::W32::GetModuleHandleW(nullptr));
		const auto header = game + *reinterpret_cast<const std::uint32_t*>(game + 0x3C);
		const auto size = *reinterpret_cast<const std::uint32_t*>(header + 0x50);  // SizeOfImage
		return target >= game && target < game + size ? 0 : target;
	}

	bool Take(const Place& a_place, std::uintptr_t a_target)
	{
		const auto    at = Address(a_place.in) + a_place.at;
		const auto    branch = static_cast<std::int64_t>(REL::GetTrampoline().allocate_branch5(reinterpret_cast<std::uintptr_t>(a_place.hook)));
		const auto    by = branch - static_cast<std::int64_t>(at + 5);
		std::uint32_t protect = 0;
		*a_place.original = reinterpret_cast<void*>(a_target);
		if (by != static_cast<std::int32_t>(by) || !REX::W32::VirtualProtect(reinterpret_cast<void*>(at + 1), 4, REX::W32::PAGE_EXECUTE_READWRITE, &protect)) {
			return false;
		}
		_InterlockedExchange(reinterpret_cast<volatile long*>(at + 1), static_cast<long>(by));
		REX::W32::VirtualProtect(reinterpret_cast<void*>(at + 1), 4, protect, &protect);
		return true;
	}
}

void Menu::Install()
{
	// Tout est verifie avant de modifier quoi que ce soit
	std::uintptr_t targets[std::size(kPlaces)]{};
	for (std::size_t i = 0; i < std::size(kPlaces); ++i) {
		targets[i] = Target(kPlaces[i]);
		if (!targets[i]) {
			REX::WARN("Menu Parametres : appel {} inattendu, reglages dans settings.ini seulement", i);
			return;
		}
		if (targets[i] != Address(kPlaces[i].to)) {
			REX::INFO("Menu Parametres : appel {} deja pris par un autre mod, il continue de marcher", i);
		}
	}
	for (std::size_t i = 0; i < std::size(kPlaces); ++i) {
		if (!Take(kPlaces[i], targets[i])) {
			REX::WARN("Menu Parametres : appel {} impossible a modifier", i);
			return;
		}
	}
	REX::INFO("Menu Parametres : pret");
}
