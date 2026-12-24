/*
   Copyright (C) 1999-2006 Id Software, Inc. and contributors.
   For a list of contributors, see the accompanying CONTRIBUTORS file.

   This file is part of GtkRadiant.

   GtkRadiant is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   GtkRadiant is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with GtkRadiant; if not, write to the Free Software
   Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
 */

#pragma once

#include "ui/ui.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <list>

#include "generic/callback.h"
#include "string/string.h"

inline void BoolImport( bool& self, bool value ){
	self = value;
}
typedef ReferenceCaller<bool, void(bool), BoolImport> BoolImportCaller;

inline void BoolExport( bool& self, const BoolImportCallback& importCallback ){
	importCallback( self );
}
typedef ReferenceCaller<bool, void(const BoolImportCallback&), BoolExport> BoolExportCaller;


inline void IntImport( int& self, int value ){
	self = value;
}
typedef ReferenceCaller<int, void(int), IntImport> IntImportCaller;

inline void IntExport( int& self, const IntImportCallback& importCallback ){
	importCallback( self );
}
typedef ReferenceCaller<int, void(const IntImportCallback&), IntExport> IntExportCaller;


inline void SizeImport( std::size_t& self, std::size_t value ){
	self = value;
}
typedef ReferenceCaller<std::size_t, void(std::size_t), SizeImport> SizeImportCaller;

inline void SizeExport( std::size_t& self, const SizeImportCallback& importCallback ){
	importCallback( self );
}
typedef ReferenceCaller<std::size_t, void(const SizeImportCallback&), SizeExport> SizeExportCaller;


inline void FloatImport( float& self, float value ){
	self = value;
}
typedef ReferenceCaller<float, void(float), FloatImport> FloatImportCaller;

inline void FloatExport( float& self, const FloatImportCallback& importCallback ){
	importCallback( self );
}
typedef ReferenceCaller<float, void(const FloatImportCallback&), FloatExport> FloatExportCaller;


inline void StringImport( CopiedString& self, const char* value ){
	self = value;
}
typedef ReferenceCaller<CopiedString, void(const char*), StringImport> StringImportCaller;
inline void StringExport( CopiedString& self, const StringImportCallback& importCallback ){
	importCallback( self.c_str() );
}
typedef ReferenceCaller<CopiedString, void(const StringImportCallback&), StringExport> StringExportCaller;


/// \brief One line of a form. Its value is a copy, which the import and export functions exchange with the setting.
struct DialogItem
{
	enum Type { CheckBox, Combo, Slider, Radio, RadioIcons, Text, Path, Spinner } type{};
	std::string name; ///< label on the left
	std::string text; ///< of the check box
	std::string tooltip;
	std::string suffix; ///< Spinner: unit of the value
	std::vector<std::string> options; ///< names, or icon files with RadioIcons; Text: for the autocompletion
	double min{}, max{}, step{ 1 };
	int decimals{};
	bool directory{}; ///< Path: browse for a directory

	bool checked{};
	int index{}; ///< Combo, Radio, RadioIcons
	double number{}; ///< Slider, Spinner
	std::string string; ///< Text, Path

	std::function<void( DialogItem& )> importData; ///< setting to value
	std::function<void( const DialogItem& )> exportData; ///< value to setting
	std::function<void( const DialogItem& )> changed; ///< Combo: the user has chosen another one

	bool disabled{};
	const DialogItem* dependsOn{}; ///< check box that enables this item
	bool enabled() const {
		return !disabled && ( dependsOn == nullptr || ( dependsOn->checked && dependsOn->enabled() ) );
	}
};

/// \brief Lines below each other. Items stay at their address.
struct SpinnerOptions
{
	double min{}, max{};
	int decimals{};
	bool wrap{}; ///< steps go on at the other end
	double step{}; ///< 0: depends on the value
};
/// \brief Spin box at the next place of the layout, whose steps depend on the value.
/// \param label place of its name, which can be dragged to change the value
/// \return true if \p value was changed
bool Spinner_build( ui::Ui& ui, const char* name, double& value, const SpinnerOptions& options, const ui::Rect& label );

class DialogForm
{
public:
	std::string title;
	std::vector<std::unique_ptr<DialogItem>> items;

	void importData();
	void exportData() const;
	/// \brief Builds the lines at the current place of the layout.
	void build( ui::Ui& ui );
};

enum class DialogCode { Rejected, Accepted };

/// \brief Dialog that consists of forms. Changes have no effect until it is accepted.
class Dialog
{
	std::vector<std::unique_ptr<DialogForm>> m_forms;
	bool m_running{};
	DialogCode m_code{};
protected:
	bool m_opened{}; ///< set when the dialog is shown
public:
	std::string title;
	int width{ 560 }, height{ 200 };

	virtual ~Dialog() = default;

	/// \brief Must not be called from a build function.
	DialogCode DoModal();
	void EndModal( DialogCode code ){
		m_running = false;
		m_code = code;
	}
	/// \brief Adds the forms. Called once, before the dialog is shown for the first time.
	virtual void BuildDialog() = 0;
	/// \brief Builds the content. Call EndModal() to close.
	virtual void build( ui::Ui& ui );
	virtual void PostModal( DialogCode code ) { };
	void Create(){
		if ( m_forms.empty() ) {
			BuildDialog();
		}
	}
	void Destroy(){
		m_forms.clear();
	}

	DialogForm* addForm( const char* title );
	const std::vector<std::unique_ptr<DialogForm>>& forms() const {
		return m_forms;
	}

	DialogItem* addCheckBox( DialogForm* form, const char* name, const char* flag, const BoolImportCallback& importCallback, const BoolExportCallback& exportCallback );
	DialogItem* addCheckBox( DialogForm* form, const char* name, const char* flag, bool& data );
	DialogItem* addCombo( DialogForm* form, const char* name, StringArrayRange values, const IntImportCallback& importCallback, const IntExportCallback& exportCallback );
	DialogItem* addCombo( DialogForm* form, const char* name, int& data, StringArrayRange values );
	DialogItem* addSlider( DialogForm* form, const char* name, int& data, int lower, int upper, int step_increment, int page_increment );
	DialogItem* addSlider( DialogForm* form, const char* name, float& data, double lower, double upper, double step_increment, double page_increment );
	DialogItem* addRadio( DialogForm* form, const char* name, StringArrayRange names, const IntImportCallback& importCallback, const IntExportCallback& exportCallback );
	DialogItem* addRadio( DialogForm* form, const char* name, int& data, StringArrayRange names );
	DialogItem* addRadioIcons( DialogForm* form, const char* name, StringArrayRange icons, const IntImportCallback& importCallback, const IntExportCallback& exportCallback );
	DialogItem* addRadioIcons( DialogForm* form, const char* name, int& data, StringArrayRange icons );
	DialogItem* addTextEntry( DialogForm* form, const char* name, const StringImportCallback& importCallback, const StringExportCallback& exportCallback );
	DialogItem* addEntry( DialogForm* form, const char* name, CopiedString& data ){
		return addTextEntry( form, name, StringImportCallback( StringImportCaller( data ) ), StringExportCallback( StringExportCaller( data ) ) );
	}
	DialogItem* addPathEntry( DialogForm* form, const char* name, bool browse_directory, const StringImportCallback& importCallback, const StringExportCallback& exportCallback );
	DialogItem* addPathEntry( DialogForm* form, const char* name, CopiedString& data, bool directory );
	DialogItem* addSpinner( DialogForm* form, const char* name, int& data, int lower, int upper );
	DialogItem* addSpinner( DialogForm* form, const char* name, int lower, int upper, const IntImportCallback& importCallback, const IntExportCallback& exportCallback );
	DialogItem* addSpinner( DialogForm* form, const char* name, double lower, double upper, const FloatImportCallback& importCallback, const FloatExportCallback& exportCallback, int decimals );
	DialogItem* addSpinner( DialogForm* form, const char* name, float& data, double lower, double upper, int decimals );
};
