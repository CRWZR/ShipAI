#pragma once

// Detecte l'amarrage et le desamarrage en comparant l'etat du vaisseau d'un
// controle a l'autre. Sans dependance au jeu, pour pouvoir etre teste a part.

class DockWatch
{
public:
	enum class Change
	{
		kNone,
		kDocked,
		kUndocked
	};

	// Un chargement, un voyage rapide ou un autre vaisseau : on repart de ce
	// qu'on voit, sans rien annoncer.
	Change Update(const void* a_ship, bool a_docked, bool a_loading)
	{
		if (!a_ship || a_loading) {
			_ship = nullptr;
			return Change::kNone;
		}
		if (a_ship != _ship) {
			_ship = a_ship;
			_docked = a_docked;
			return Change::kNone;
		}
		if (a_docked == _docked) {
			return Change::kNone;
		}
		_docked = a_docked;
		return a_docked ? Change::kDocked : Change::kUndocked;
	}

private:
	const void* _ship{ nullptr };
	bool        _docked{ false };
};
