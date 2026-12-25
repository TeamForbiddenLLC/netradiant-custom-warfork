
#pragma once

#include "export.h"

#include <string>
#include <vector>

struct BrushexportDialog
{
	std::string exportTooltip; ///< empty until a file was chosen
	std::vector<std::string> materialist;
	int selected = -1;
	bool editing = false; ///< the selected material

	int mode = COLLAPSE_NONE;

	bool exportmaterials = true;
	bool limitmatnames = false;
	bool objects = false;
	bool weld = true;

	std::string materialname;
};

inline BrushexportDialog g_dialog{};


namespace callbacks {

void OnExportClicked( bool choose_path );
void OnAddMaterial();
void OnRemoveMaterial();

} // callbacks
