#pragma once

#include <atomic>

// Reglages partages entre le mod (main.cpp) et sa page dans les parametres du jeu (menu.cpp)
namespace Settings
{
	inline constexpr int kMaxVolume = 150;
	inline constexpr int kUsualVolume = 100;

	inline std::atomic<bool> enabled{ true };
	inline std::atomic<int>  volume{ kUsualVolume };  // en pourcentage

	// A appeler apres un changement : enregistre, puis fait entendre la voix
	void Changed();
}

namespace Menu
{
	// Ajoute la page SELEN aux parametres du jeu. Doit etre appele des le chargement
	// du plugin : le jeu ne construit sa liste de pages qu'une fois.
	void Install();
}
