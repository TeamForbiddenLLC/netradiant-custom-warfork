#pragma once

#include "ui/ui.h"

/// \brief A page with every widget, for trying them out and for the tests.
struct Demo
{
	ui::Ui& ui;
	ui::Renderer& renderer;
	std::function<void()> openFile, quit;

	int tab{};
	float columns = .68f, rows = .6f;
	bool grid = true, snap{};
	int mode{}, presses{};
	float amount = .4f;
	double spin = 64;
	std::string name = "info_player_start", other;
	int option{}, theme{};
	std::vector<std::string> options{ "Wireframe", "Flat", "Textured", "Lighting" };
	std::vector<std::string> classes{ "info_player_start", "info_player_deathmatch", "light", "light_spot", "func_door", "func_button", "trigger_push", "trigger_teleport" };
	float colour[3]{ .9f, .56f, .14f };
	int listRow = 2, tableRow = -1, treeRow{}, sorted{}, tile{};
	std::vector<ui::Column> tableColumns{ { "Class", 150 }, { "Id", 60 }, { "Origin", 130 } };
	std::vector<bool> expanded = std::vector<bool>( 200, false );
	ui::Editor editor;
	std::string status = "Ready", dropped;
	std::vector<ui::TextureId> textures;
	int answer = -2;
	bool dialog{};
	int viewReleases{}; ///< of mouse buttons in the view

	Demo( ui::Ui& ui, ui::Renderer& renderer );
	void build();

private:
	void menus( ui::Rect& area );
	void controls();
	void lists( ui::Rect area );
	void images( ui::Rect area );
};
