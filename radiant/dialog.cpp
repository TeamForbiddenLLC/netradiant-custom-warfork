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

//
// Base dialog class, provides a way to run modal dialogs and
// set/get the widget values in member variables.
//
// Leonardo Zide (leo@lokigames.com)
//

#include "dialog.h"

#include "gtkutil/filechooser.h"
#include "os/path.h"
#include "shell/shell.h"

#include <cmath>

/// \brief Calls an export callback, and passes the value to \p function.
template<typename Value, typename Function>
static void export_to( const Callback<void(const Callback<void(Value)>&)>& exportCallback, const Function& function ){
	exportCallback( ConstMemberCaller<Function, void(Value), &Function::operator()>( function ) );
}

void DialogForm::importData(){
	for ( const auto& item : items )
		item->importData( *item );
}

void DialogForm::exportData() const {
	for ( const auto& item : items )
		item->exportData( *item );
}

/// \brief Step of a spin box in the position after the first digit of the value, like QAbstractSpinBox::AdaptiveDecimalStepType.
static double spinner_step( double value, int decimals, bool up ){
	const double smallest = std::pow( 10., -decimals );
	const bool towardsZero = ( value < 0 ) == up;
	value = std::abs( value );
	if ( decimals == 0 ) {
		return value < 100 ? 1 : std::pow( 10., std::floor( std::log10( towardsZero ? value - 1 : value ) ) - 1 );
	}
	if ( value < smallest ) {
		return smallest;
	}
	if ( towardsZero ) {
		value /= 1.01;
	}
	const double shift = std::pow( 10., 1 - std::floor( std::log10( value ) ) );
	return std::max( smallest, std::pow( 10., std::floor( std::log10( std::round( value * shift ) / shift ) ) - 1 ) );
}

static std::string spinner_text( double number, int decimals ){
	char text[64];
	snprintf( text, sizeof( text ), "%.*f", decimals, number );
	return text;
}

/// \param label place of the name, which can be dragged to change the value
bool Spinner_build( ui::Ui& ui, const char* name, double& value, const SpinnerOptions& item, const ui::Rect& label ){
	const double before = value;
	mu_Context& mu = ui.mu();
	const ui::Rect rect = ui::next( ui );
	const ui::Id id = ui.id( name );
	const bool editing = ui.field.id == id;
	if ( editing ) {
		const char* text = ui.field.edit.text().c_str();
		char* end;
		const double number = strtod( text, &end );
		if ( end != text && std::isfinite( number ) ) {
			value = number;
		}
	}
	const auto step = [&item, &value]( bool up ){
		return item.step != 0 ? item.step : spinner_step( value, item.decimals, up );
	};
	const auto stepBy = [&]( int steps, double factor ){
		value += steps * factor * step( steps > 0 );
		if ( item.wrap && ( value > item.max || value < item.min ) ) {
			value = value > item.max ? item.min : item.max;
		}
		value = std::clamp( value, item.min, item.max );
		value = strtod( spinner_text( value, item.decimals ).c_str(), nullptr );
		if ( editing ) {
			ui.field.edit.selectAll();
			ui.field.edit.insert( spinner_text( value, item.decimals ) );
			ui.field.edit.selectAll();
		}
	};
	const auto factor = [&item]( uint8_t modifiers ){
		const bool ctrl = modifiers & ui::ModCtrl;
		return ( modifiers & ui::ModShift ) && item.decimals != 0 ? ctrl ? .01 : .1 : ctrl ? 10. : 1.;
	};

	static int dragged; // rest of the distance
	const ui::Id drag = ui.id( std::string( name ) + "!drag" );
	mu_update_control( &mu, drag, label, 0 );
	if ( ui.pressed( drag ) ) {
		dragged = 0;
	}
	else if ( mu.focus == drag && mu.mouse_down == ui::MouseLeft ) {
		dragged += mu.mouse_delta.x;
		if ( const int steps = dragged / ui.px( 20 ) ) {
			dragged %= ui.px( 20 );
			stepBy( steps, factor( ui.modifiers() ) );
		}
	}
	if ( mu.focus == drag || mu.hover == drag ) {
		shell::globalShell().setCursor( shell::Shell::Cursor::SizeH );
	}

	bool down = ui.mouseY() >= rect.y + rect.h / 2;
	if ( editing ) {
		for ( ui::Event& event : ui.events() )
		{
			if ( event.consumed ) {
				continue;
			}
			if ( event.type == ui::Event::KeyDown && ( event.key.code == ui::KeyPageUp || event.key.code == ui::KeyPageDown ) ) {
				event.consumed = true;
				stepBy( event.key.code == ui::KeyPageUp ? 10 : -10, 1 );
			}
			else if ( event.type == ui::Event::Wheel && event.wheel != 0 && mu_mouse_over( &mu, rect ) ) {
				event.consumed = true;
				mu.scroll_delta = {}; // the page stays
				stepBy( event.wheel > 0 ? 1 : -1, factor( event.key.mods ) );
			}
			else if ( event.type == ui::Event::KeyDown && ( event.key.code == ui::KeyUp || event.key.code == ui::KeyDown ) ) {
				down = event.key.code == ui::KeyDown;
			}
		}
	}
	mu_layout_set_next( &mu, rect, 0 );
	ui::spinBox( ui, name, value, { .min = item.min, .max = item.max, .step = step( !down ), .decimals = item.decimals } );
	return value != before;
}

static void DialogItem_build( ui::Ui& ui, DialogItem& item, const int labelWidth ){
	const bool enabled = item.enabled();
	// widgets without an own disabled state work on a copy, so they show the value and don't change it
	DialogItem copy;
	if ( !enabled ) {
		copy = item;
	}
	DialogItem& value = enabled ? item : copy;
	ui::Rect label;
	const auto field = [&]( std::initializer_list<int> widths, int height = 0 ){
		std::vector<int> all{ labelWidth };
		all.insert( all.end(), widths );
		mu_layout_row( &ui.mu(), int( all.size() ), all.data(), height );
		if ( enabled ) {
			ui::label( ui, item.name, MU_OPT_ALIGNRIGHT );
		}
		else{
			ui.drawText( ui::next( ui ), item.name, ui.theme().textDisabled, MU_OPT_ALIGNRIGHT );
		}
		label = ui.mu().last_rect;
	};
	switch ( item.type )
	{
	case DialogItem::CheckBox:
		field( { -1 } );
		ui::checkbox( ui, item.text, value.checked );
		break;
	case DialogItem::Combo:
		field( { -1 } );
		if ( enabled ) {
			if ( ui::combo( ui, "!value", item.index, item.options ) && item.changed ) {
				item.changed( item );
			}
		}
		else{
			std::string text = item.index >= 0 && item.index < int( item.options.size() ) ? item.options[item.index] : std::string();
			ui::textField( ui, "!value", text, { .enabled = false } );
		}
		break;
	case DialogItem::Slider: {
		field( { -1 } );
		float number = value.number;
		if ( ui::slider( ui, "!value", number, item.min, item.max, item.decimals == 0 ? "%.0f" : "%.1f" ) ) {
			value.number = std::round( number / item.step ) * item.step;
		}
		break;
	}
	case DialogItem::Radio: {
		std::vector<int> widths;
		for ( const std::string& option : item.options )
			widths.push_back( ui.font().width( option ) + ui.px( 34 ) );
		widths.insert( widths.begin(), labelWidth );
		mu_layout_row( &ui.mu(), int( widths.size() ), widths.data(), 0 );
		ui::label( ui, item.name, MU_OPT_ALIGNRIGHT );
		for ( size_t i = 0; i < item.options.size(); ++i )
			ui::radio( ui, item.options[i], value.index, int( i ) );
		break;
	}
	case DialogItem::RadioIcons: {
		std::vector<int> widths( item.options.size() + 1, ui.px( 70 ) );
		widths[0] = labelWidth;
		mu_layout_row( &ui.mu(), int( widths.size() ), widths.data(), ui.px( 56 ) );
		ui::label( ui, item.name, MU_OPT_ALIGNRIGHT );
		for ( size_t i = 0; i < item.options.size(); ++i )
		{
			const ui::Rect rect = ui::next( ui );
			const ui::Id id = ui.id( item.options[i] );
			mu_update_control( &ui.mu(), id, rect, 0 );
			if ( ui.pressed( id ) ) {
				value.index = int( i );
			}
			ui.drawIcon( rect, item.options[i], ui.px( 48 ) );
			ui.drawBox( rect, value.index == int( i ) ? ui.theme().accent : ui.theme().border );
		}
		break;
	}
	case DialogItem::Text:
		field( { -1 } );
		ui::textField( ui, "!value", value.string, { .suggestions = value.options, .enabled = enabled } );
		break;
	case DialogItem::Path:
		field( { ui.px( -90 ), -1 } );
		ui::textField( ui, "!value", value.string, { .enabled = enabled } );
		if ( ui::button( ui, "Browse...", enabled ) ) {
			ui.post( [&item]{
				const std::string start = path_is_absolute( item.string.c_str() ) ? item.string : std::string();
				if ( item.directory ) {
					if ( const std::string folder = dir_dialog( start ); !folder.empty() ) {
						item.string = folder;
					}
				}
				else if ( const char* file = file_dialog( true, "Choose File", start.c_str() ) ) {
					item.string = file;
				}
			} );
		}
		break;
	case DialogItem::Spinner:
		field( { ui.px( 120 ), -1 } );
		if ( enabled ) {
			Spinner_build( ui, "!value", item.number, { .min = item.min, .max = item.max, .decimals = item.decimals }, label );
		}
		else{
			std::string text = spinner_text( item.number, item.decimals );
			ui::textField( ui, "!value", text, { .enabled = false } );
		}
		ui::label( ui, item.suffix );
		break;
	}
	const ui::Rect last = ui.mu().last_rect;
	const ui::Rect line{ label.x, last.y, last.x + last.w - label.x, last.h };
	if ( !enabled && ( item.type == DialogItem::CheckBox || item.type == DialogItem::Slider ) ) { // fade it
		ui::Color colour = ui.theme().panel;
		colour.a = 150;
		ui.drawRect( last, colour );
	}
	if ( !item.tooltip.empty() && mu_mouse_over( &ui.mu(), line ) ) {
		ui.tooltip( item.tooltip );
	}
}

void DialogForm::build( ui::Ui& ui ){
	int labelWidth = std::min( ui.px( 190 ), mu_get_current_container( &ui.mu() )->body.w * 2 / 5 );
	for ( const auto& item : items )
		labelWidth = std::max( labelWidth, ui.font().width( item->name ) );
	for ( const auto& item : items )
	{
		const DialogItem* key = item.get(); // names may be empty or repeat
		mu_push_id( &ui.mu(), &key, sizeof( key ) );
		DialogItem_build( ui, *item, labelWidth );
		mu_pop_id( &ui.mu() );
	}
}

// =============================================================================
// Dialog class

DialogForm* Dialog::addForm( const char* title ){
	auto& form = m_forms.emplace_back( std::make_unique<DialogForm>() );
	form->title = title;
	return form.get();
}

void Dialog::build( ui::Ui& ui ){
	for ( const auto& form : m_forms )
	{
		ui::heading( ui, form->title );
		form->build( ui );
	}
	ui::row( ui, { ui.px( -90 ), -1 } );
	ui::label( ui, "" );
	if ( ui::button( ui, "OK" ) ) {
		EndModal( DialogCode::Accepted );
	}
}

DialogCode Dialog::DoModal(){
	Create();
	for ( const auto& form : m_forms )
		form->importData();

	ui::Ui& ui = shell::globalShell().ui();
	m_running = m_opened = true;
	m_code = DialogCode::Rejected;
	ui.runModal( [&]{
		// widgets use these keys too, but they always close the dialog, except while a list is open
		bool accept = false, reject = false;
		if ( !ui.popupOpen() ) {
			for ( const ui::Event& event : ui.events() )
				if ( event.type == ui::Event::KeyDown && !event.consumed && ( event.key.mods & ~ui::ModKeypad ) == 0 ) {
					accept |= event.key.code == ui::KeyReturn || event.key.code == ui::KeyEnter;
					reject |= event.key.code == ui::KeyEscape;
				}
		}
		ui::beginDialog( ui, title, width, height );
		build( ui );
		if ( m_running && ( accept || reject ) ) {
			EndModal( reject ? DialogCode::Rejected : DialogCode::Accepted );
		}
		ui::endDialog( ui );
		return m_running;
	} );
	const DialogCode code = m_code;
	if ( code == DialogCode::Accepted ) {
		for ( const auto& form : m_forms )
			form->exportData();
	}
	PostModal( code );
	return code;
}

static DialogItem* DialogForm_add( DialogForm* form, DialogItem::Type type, const char* name ){
	auto& item = form->items.emplace_back( std::make_unique<DialogItem>() );
	item->type = type;
	item->name = name;
	return item.get();
}

static DialogItem* DialogForm_addIndex( DialogForm* form, DialogItem::Type type, const char* name, StringArrayRange values, const IntImportCallback& importCallback, const IntExportCallback& exportCallback ){
	DialogItem* item = DialogForm_add( form, type, name );
	for ( const char *value : values )
		item->options.push_back( value );
	item->importData = [exportCallback]( DialogItem& item ){
		export_to<int>( exportCallback, [&item]( int value ){ item.index = value; } );
	};
	item->exportData = [importCallback]( const DialogItem& item ){ importCallback( item.index ); };
	return item;
}

static DialogItem* DialogForm_addInt( DialogForm* form, DialogItem::Type type, const char* name, int lower, int upper, const IntImportCallback& importCallback, const IntExportCallback& exportCallback ){
	DialogItem* item = DialogForm_add( form, type, name );
	item->min = lower;
	item->max = upper;
	item->importData = [exportCallback]( DialogItem& item ){
		export_to<int>( exportCallback, [&item]( int value ){ item.number = value; } );
	};
	item->exportData = [importCallback]( const DialogItem& item ){ importCallback( int( std::lround( item.number ) ) ); };
	return item;
}

static DialogItem* DialogForm_addFloat( DialogForm* form, DialogItem::Type type, const char* name, double lower, double upper, int decimals, const FloatImportCallback& importCallback, const FloatExportCallback& exportCallback ){
	DialogItem* item = DialogForm_add( form, type, name );
	item->min = lower;
	item->max = upper;
	item->decimals = decimals;
	item->importData = [exportCallback]( DialogItem& item ){
		export_to<float>( exportCallback, [&item]( float value ){ item.number = value; } );
	};
	item->exportData = [importCallback]( const DialogItem& item ){ importCallback( float( item.number ) ); };
	return item;
}

DialogItem* Dialog::addCheckBox( DialogForm* form, const char* name, const char* flag, const BoolImportCallback& importCallback, const BoolExportCallback& exportCallback ){
	DialogItem* item = DialogForm_add( form, DialogItem::CheckBox, name );
	item->text = flag;
	item->importData = [exportCallback]( DialogItem& item ){
		export_to<bool>( exportCallback, [&item]( bool value ){ item.checked = value; } );
	};
	item->exportData = [importCallback]( const DialogItem& item ){ importCallback( item.checked ); };
	return item;
}

DialogItem* Dialog::addCheckBox( DialogForm* form, const char* name, const char* flag, bool& data ){
	return addCheckBox( form, name, flag, BoolImportCaller( data ), BoolExportCaller( data ) );
}

DialogItem* Dialog::addCombo( DialogForm* form, const char* name, StringArrayRange values, const IntImportCallback& importCallback, const IntExportCallback& exportCallback ){
	return DialogForm_addIndex( form, DialogItem::Combo, name, values, importCallback, exportCallback );
}

DialogItem* Dialog::addCombo( DialogForm* form, const char* name, int& data, StringArrayRange values ){
	return addCombo( form, name, values, IntImportCaller( data ), IntExportCaller( data ) );
}

DialogItem* Dialog::addSlider( DialogForm* form, const char* name, int& data, int lower, int upper, int step_increment, int page_increment ){
	DialogItem* item = DialogForm_addInt( form, DialogItem::Slider, name, lower, upper, IntImportCaller( data ), IntExportCaller( data ) );
	item->step = step_increment;
	return item;
}

DialogItem* Dialog::addSlider( DialogForm* form, const char* name, float& data, double lower, double upper, double step_increment, double page_increment ){
	DialogItem* item = DialogForm_addFloat( form, DialogItem::Slider, name, lower, upper, 1, FloatImportCaller( data ), FloatExportCaller( data ) );
	item->step = .1; // as before, whatever the caller asks for
	return item;
}

DialogItem* Dialog::addRadio( DialogForm* form, const char* name, StringArrayRange names, const IntImportCallback& importCallback, const IntExportCallback& exportCallback ){
	return DialogForm_addIndex( form, DialogItem::Radio, name, names, importCallback, exportCallback );
}

DialogItem* Dialog::addRadio( DialogForm* form, const char* name, int& data, StringArrayRange names ){
	return addRadio( form, name, names, IntImportCaller( data ), IntExportCaller( data ) );
}

DialogItem* Dialog::addRadioIcons( DialogForm* form, const char* name, StringArrayRange icons, const IntImportCallback& importCallback, const IntExportCallback& exportCallback ){
	return DialogForm_addIndex( form, DialogItem::RadioIcons, name, icons, importCallback, exportCallback );
}

DialogItem* Dialog::addRadioIcons( DialogForm* form, const char* name, int& data, StringArrayRange icons ){
	return addRadioIcons( form, name, icons, IntImportCaller( data ), IntExportCaller( data ) );
}

DialogItem* Dialog::addTextEntry( DialogForm* form, const char* name, const StringImportCallback& importCallback, const StringExportCallback& exportCallback ){
	DialogItem* item = DialogForm_add( form, DialogItem::Text, name );
	item->importData = [exportCallback]( DialogItem& item ){
		export_to<const char*>( exportCallback, [&item]( const char* value ){ item.string = value; } );
	};
	item->exportData = [importCallback]( const DialogItem& item ){ importCallback( item.string.c_str() ); };
	return item;
}

DialogItem* Dialog::addPathEntry( DialogForm* form, const char* name, bool browse_directory, const StringImportCallback& importCallback, const StringExportCallback& exportCallback ){
	DialogItem* item = addTextEntry( form, name, importCallback, exportCallback );
	item->type = DialogItem::Path;
	item->directory = browse_directory;
	return item;
}

DialogItem* Dialog::addPathEntry( DialogForm* form, const char* name, CopiedString& data, bool browse_directory ){
	return addPathEntry( form, name, browse_directory, StringImportCallback( StringImportCaller( data ) ), StringExportCallback( StringExportCaller( data ) ) );
}

DialogItem* Dialog::addSpinner( DialogForm* form, const char* name, int lower, int upper, const IntImportCallback& importCallback, const IntExportCallback& exportCallback ){
	return DialogForm_addInt( form, DialogItem::Spinner, name, lower, upper, importCallback, exportCallback );
}

DialogItem* Dialog::addSpinner( DialogForm* form, const char* name, int& data, int lower, int upper ){
	return addSpinner( form, name, lower, upper, IntImportCallback( IntImportCaller( data ) ), IntExportCallback( IntExportCaller( data ) ) );
}

DialogItem* Dialog::addSpinner( DialogForm* form, const char* name, double lower, double upper, const FloatImportCallback& importCallback, const FloatExportCallback& exportCallback, int decimals ){
	return DialogForm_addFloat( form, DialogItem::Spinner, name, lower, upper, decimals, importCallback, exportCallback );
}

DialogItem* Dialog::addSpinner( DialogForm* form, const char* name, float& data, double lower, double upper, int decimals ){
	return addSpinner( form, name, lower, upper, FloatImportCallback( FloatImportCaller( data ) ), FloatExportCallback( FloatExportCaller( data ) ), decimals );
}
