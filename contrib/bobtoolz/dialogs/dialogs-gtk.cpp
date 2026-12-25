/*
   BobToolz plugin for GtkRadiant
   Copyright (C) 2001 Gordon Biggans

   This library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public
   License as published by the Free Software Foundation; either
   version 2.1 of the License, or (at your option) any later version.

   This library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with this library; if not, write to the Free Software
   Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#include "dialogs-gtk.h"
#include "../funchandlers.h"

#include "../lists.h"
#include "../misc.h"

#include "ipluginui.h"

#include <algorithm>
#include <string>
#include <vector>

namespace
{
/// \brief Texts are copied to arrays of fixed size. Does not cut characters in parts.
void limitLength( std::string& text, std::size_t length ){
	if ( text.size() > length ) {
		while ( length > 0 && ( text[length] & 0xC0 ) == 0x80 )
			--length;
		text.resize( length );
	}
}

void tooltip( ui::Ui& ui, const char* text ){
	if ( mu_mouse_over( &ui.mu(), ui.mu().last_rect ) ) {
		ui.tooltip( text );
	}
}

void checkbox( ui::Ui& ui, const char* text, bool& value, bool enabled ){
	if ( enabled ) {
		ui::checkbox( ui, text, value );
		return;
	}
	ui::Rect rect = ui::next( ui );
	const int size = ui.px( 16 );
	const ui::Rect box{ rect.x, rect.y + ( rect.h - size ) / 2, size, size };
	ui.drawBox( box, ui.theme().border );
	if ( value ) {
		ui.drawIcon( box, ":check", size, ui.theme().textDisabled );
	}
	ui::cutLeft( rect, size + ui.px( 6 ) );
	ui.drawText( rect, text, ui.theme().textDisabled );
}

/// \brief Spin box at the next place of the layout.
void spinner( ui::Ui& ui, const char* name, double& value, SpinnerOptions options, const ui::Rect& label = {}, bool enabled = true ){
	if ( options.step == 0 ) {
		options.step = 1;
	}
	if ( enabled ) {
		GlobalPluginUi().spinner( ui, name, value, options, label );
		value = std::clamp( value, options.min, options.max );
	}
	else{
		char text[64];
		snprintf( text, sizeof( text ), "%.*f", options.decimals, value );
		std::string shown = text;
		ui::textField( ui, name, shown, { .enabled = false } );
	}
}

/// \brief Text field with a list to choose from.
void editableCombo( ui::Ui& ui, const char* name, std::string& value, const std::vector<std::string>& options, std::size_t maxLength ){
	const ui::Rect rect = ui::next( ui );
	ui::Rect field = rect;
	const ui::Rect arrow = ui::cutRight( field, ui.px( 20 ) );
	ui::textFieldRaw( ui, ui.id( name ), field, value, { .suggestions = options } );
	mu_push_id( &ui.mu(), name, int( strlen( name ) ) );
	const ui::Id list = ui.id( "!list" );
	const bool open = ui.isPopupOpen( list );
	mu_layout_set_next( &ui.mu(), arrow, 0 );
	if ( ui::iconButton( ui, ":down", "", open ) ) {
		open ? ui.closePopups() : ui.openPopup( list, rect );
	}
	if ( ui.beginPopup( list, rect.w ) ) {
		for ( int i = 0; i < int( options.size() ); ++i )
		{
			const bool checked = options[i] == value;
			mu_push_id( &ui.mu(), &i, sizeof( i ) );
			if ( ui::menuItem( ui, options[i], { .checked = &checked } ) ) {
				value = options[i];
				ui.field.id = 0; // a field that is edited would keep its text
			}
			mu_pop_id( &ui.mu() );
		}
		ui.endPopup();
	}
	mu_pop_id( &ui.mu() );
	limitLength( value, maxLength );
}

/// \brief Lines with a label at the left.
struct Form
{
	ui::Ui& ui;
	const int labelWidth; // unscaled

	ui::Rect label( const char* text ) const {
		ui::row( ui, { ui.px( labelWidth ), -1 } );
		ui::label( ui, text );
		return ui.mu().last_rect;
	}
	void spin( const char* text, double& value, const SpinnerOptions& options, const char* tip = nullptr ) const {
		const ui::Rect rect = label( text );
		if ( tip != nullptr ) {
			tooltip( ui, tip );
		}
		spinner( ui, text, value, options, rect );
		if ( tip != nullptr ) {
			tooltip( ui, tip );
		}
	}
	void edit( const char* text, std::string& value, std::size_t maxLength ) const {
		label( text );
		ui::textField( ui, text, value );
		limitLength( value, maxLength );
	}
	void combo( const char* text, std::string& value, const std::vector<std::string>& options, std::size_t maxLength ) const {
		label( text );
		editableCombo( ui, text, value, options, maxLength );
	}
	void check( const char* text, bool& value, bool enabled = true ) const {
		label( "" );
		checkbox( ui, text, value, enabled );
	}
};

/// \brief Tabs with a frame below them, which has the height of its largest page.
template<typename Build>
void tabbed( ui::Ui& ui, const char* name, std::span<const char* const> labels, int& current, int height, const Build& build ){
	ui::row( ui, { -1 } );
	ui::tabs( ui, name, labels, current );
	ui::row( ui, { -1 }, height );
	ui::beginRegion( ui, name, ui::next( ui ), false );
	build();
	ui::endRegion( ui );
}
/// \brief Height of a frame with this number of lines in it.
int framed( const ui::Ui& ui, int lines ){
	return lines * ui.rowHeight() + ( lines - 1 ) * ui.px( 4 ) + ui.px( 5 ) * 2;
}
}


/*--------------------------------
        Modal Dialog Boxes
   ---------------------------------*/

/*

   Major clean up of variable names etc required, excluding Mars's ones,
   which are nicely done :)

 */

EMessageBoxReturn DoMessageBox( const char* lpText, const char* lpCaption, EMessageBoxType type ){
	return GlobalRadiant().m_pfnMessageBox( lpText, lpCaption, type, 0 );
}

bool DoIntersectBox( IntersectRS* rs ){
	int brushOptions = BRUSH_OPT_WHOLE_MAP;
	bool useDetail = false, duplicateOnly = false;

	const bool accepted = GlobalPluginUi().runDialog( "Intersect", 230, 5, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		ui::row( ui, { -1 } );
		ui::radio( ui, "Use Whole Map", brushOptions, BRUSH_OPT_WHOLE_MAP );
		ui::radio( ui, "Use Selected Brushes", brushOptions, BRUSH_OPT_SELECTED );
		ui::row( ui, { -1 }, ui.px( 9 ) );
		const ui::Rect line = ui::next( ui );
		ui.drawRect( { line.x, line.y + line.h / 2, line.w, 1 }, ui.theme().border );
		ui::row( ui, { -1 } );
		ui::checkbox( ui, "Include Detail Brushes", useDetail );
		ui::checkbox( ui, "Select Duplicate Brushes Only", duplicateOnly );
	} ) == 0;

	if( accepted ){
		rs->nBrushOptions = brushOptions;
		rs->bUseDetail = useDetail;
		rs->bDuplicateOnly = duplicateOnly;
		return true;
	}
	return false;
}

bool DoPolygonBox( PolygonRS* rs ){
	double sides = 6, borderWidth = 16;
	bool border = false, inverse = false, align = false;

	const bool accepted = GlobalPluginUi().runDialog( "Polygon Builder", 360, 3, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		const std::initializer_list<int> widths{ ui.px( 115 ), ui.px( 90 ), ui.px( 6 ), -1 };
		ui::row( ui, widths );
		ui::label( ui, "Number Of Sides" );
		spinner( ui, "Number Of Sides", sides, { .min = 3, .max = 128 }, ui.mu().last_rect );
		ui::next( ui );
		// either of border or inverse may be used
		if ( ui::checkbox( ui, "Use Border", border ) && border ) {
			inverse = false;
		}
		ui::row( ui, widths );
		if ( border ) {
			ui::label( ui, "Border Width" );
		}
		else{
			ui.drawText( ui::next( ui ), "Border Width", ui.theme().textDisabled );
		}
		spinner( ui, "Border Width", borderWidth, { .min = 8, .max = 256 }, border ? ui.mu().last_rect : ui::Rect{}, border );
		ui::next( ui );
		if ( ui::checkbox( ui, "Inverse Polygon", inverse ) && inverse ) {
			border = false;
		}
		ui::row( ui, widths );
		ui::next( ui );
		ui::next( ui );
		ui::next( ui );
		ui::checkbox( ui, "Align Top Edge", align );
	} ) == 0;

	if( accepted ){
		rs->nSides = sides;
		rs->nBorderWidth = borderWidth;

		rs->bUseBorder = border;
		rs->bInverse = inverse;
		rs->bAlignTop = align;

		return true;
	}
	return false;
}

// mars
// for stair builder stuck as close as i could to the MFC version
// obviously feel free to change it at will :)
bool DoBuildStairsBox( BuildStairsRS* rs ){
	double stairHeight = 8;
	int direction = MOVE_NORTH, style = STYLE_ORIGINAL;
	bool detail = false;
	std::string mainTexture = rs->mainTexture, riserTexture;

	const bool accepted = GlobalPluginUi().runDialog( "Stair Builder", 400, 6, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		const Form form{ ui, 90 };
		form.spin( "Stair Height", stairHeight, { .min = 1, .max = 1024 } );

		ui::row( ui, { ui.px( 90 ), ui.px( 65 ), ui.px( 65 ), ui.px( 65 ), -1 } );
		ui::label( ui, "Direction:" );
		ui::radio( ui, "North", direction, MOVE_NORTH );
		ui::radio( ui, "South", direction, MOVE_SOUTH );
		ui::radio( ui, "East", direction, MOVE_EAST );
		ui::radio( ui, "West", direction, MOVE_WEST );

		ui::row( ui, { ui.px( 90 ), ui.px( 85 ), ui.px( 95 ), -1 } );
		ui::label( ui, "Style:" );
		ui::radio( ui, "Original", style, STYLE_ORIGINAL );
		ui::radio( ui, "Bob's Style", style, STYLE_BOB );
		ui::radio( ui, "Corner Style", style, STYLE_CORNER );

		form.check( "Use Detail Brushes", detail, style == STYLE_BOB );
		form.edit( "Main Texture", mainTexture, std::size( rs->mainTexture ) - 1 );
		form.edit( "Riser Texture", riserTexture, std::size( rs->riserTexture ) - 1 );
	} ) == 0;

	if( accepted )
	{
		rs->stairHeight = stairHeight;
		rs->direction = direction;
		rs->style = style;
		rs->bUseDetail = detail;

		strcpy( rs->mainTexture, mainTexture.c_str() );
		strcpy( rs->riserTexture, riserTexture.c_str() );

		return true;
	}
	return false;
}

bool DoDoorsBox( DoorRS* rs ){
	char buffer[256];
	const std::vector<std::string> mainTextures = LoadListStore( GetFilename( buffer, "bt/door-tex.txt" ) );
	const std::vector<std::string> trimTextures = LoadListStore( GetFilename( buffer, "bt/door-tex-trim.txt" ) );
	std::string mainTexture = rs->mainTexture, trimTexture;
	bool scaleMainH = true, scaleMainV = true, scaleTrimH = true, scaleTrimV = false;
	int orientation = DIRECTION_NS;

	const bool accepted = GlobalPluginUi().runDialog( "Door Builder", 430, 8, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		const Form form{ ui, 160 };
		form.combo( "Door Front/Back Texture", mainTexture, mainTextures, std::size( rs->mainTexture ) - 1 );
		form.check( "Scale Main Texture Horizontally", scaleMainH );
		form.check( "Scale Main Texture Vertically", scaleMainV );
		form.combo( "Door Trim Texture", trimTexture, trimTextures, std::size( rs->trimTexture ) - 1 );
		form.check( "Scale Trim Texture Horizontally", scaleTrimH );
		form.check( "Scale Trim Texture Vertically", scaleTrimV );
		form.label( "Orientation" );
		ui::radio( ui, "North - South", orientation, DIRECTION_NS );
		form.label( "" );
		ui::radio( ui, "East - West", orientation, DIRECTION_EW );
	} ) == 0;

	if( accepted ){
		strcpy( rs->mainTexture, mainTexture.c_str() );
		strcpy( rs->trimTexture, trimTexture.c_str() );

		rs->bScaleMainH = scaleMainH;
		rs->bScaleMainV = scaleMainV;
		rs->bScaleTrimH = scaleTrimH;
		rs->bScaleTrimV = scaleTrimV;

		rs->nOrientation = orientation;
		return true;
	}
	return false;
}

bool DoApertureDoorsBox( ApertureDoorRS* rs ){
	char buffer[256];
	const std::vector<std::string> mainTextures = LoadListStore( GetFilename( buffer, "bt/door-tex.txt" ) );
	const std::vector<std::string> trimTextures = LoadListStore( GetFilename( buffer, "bt/door-tex-trim.txt" ) );

	ApertureDoorRS edited = *rs;
	double segments = rs->segments;
	int fromWinding = rs->fromWinding, slopedSegments = rs->slopedSegments, innerType = int( rs->innerType ), silenceType = int( rs->silenceType ), speedUse = rs->speedUse;
	std::string mainTexture = rs->textureMain.get_short(), trimTexture = rs->textureTrim.get_short();
	std::string innerMainTexture = rs->innerTextureMain.get_short(), innerTrimTexture = rs->innerTextureTrim.get_short();

	const bool accepted = GlobalPluginUi().runDialog( "Aperture Door Builder", 420, 21, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		const Form form{ ui, 130 };
		constexpr SpinnerOptions depth{ .min = 0, .max = 999999, .decimals = 2 };

		constexpr const char* fromTabs[] = { "From params", "From winding" };
		tabbed( ui, "!from", fromTabs, fromWinding, framed( ui, 2 ), [&]{
			if ( fromWinding == 0 ) {
				form.spin( "Number Of Segments", segments, { .min = 3, .max = 256 } );
				form.check( "Offset Start Angle", edited.offsetStartAngle );
			}
		} );

		form.combo( "Main Texture", mainTexture, mainTextures, TexturePath::max_prefixless_length );
		form.combo( "Trim Texture", trimTexture, trimTextures, TexturePath::max_prefixless_length );

		constexpr const char* slopedTabs[] = { "Normal segments", "Sloped segments" };
		const int innerHeight = framed( ui, 4 );
		tabbed( ui, "!sloped", slopedTabs, slopedSegments, innerHeight + framed( ui, 1 ) + ui.px( 4 ), [&]{
			if ( slopedSegments == 0 ) {
				constexpr const char* innerTabs[] = { "No extra layer", "Segmented", "Sloped" };
				tabbed( ui, "!inner", innerTabs, innerType, innerHeight, [&]{
					if ( ApertureDoorRS::Inner( innerType ) != ApertureDoorRS::Inner::none ) { // both others have the same fields
						form.combo( "Main Texture", innerMainTexture, mainTextures, TexturePath::max_prefixless_length );
						form.combo( "Trim Texture", innerTrimTexture, trimTextures, TexturePath::max_prefixless_length );
						form.spin( "Depth1", edited.innerDepth1, depth );
						form.spin( "Depth2", edited.innerDepth2, depth );
					}
				} );
			}
			else{
				form.check( "Round outline", edited.slopedSegmentsRoundize );
				form.spin( "Depth1", edited.slopedDepth1, depth );
				form.spin( "Depth2", edited.slopedDepth2, depth );
			}
		} );

		constexpr const char* silenceTabs[] = { "Silence: no", "Brush" };
		tabbed( ui, "!silence", silenceTabs, silenceType, framed( ui, 1 ), [&]{
			if ( ApertureDoorRS::Silence( silenceType ) == ApertureDoorRS::Silence::brush ) {
				const int axis = ui.px( 16 ), width = ui.px( 90 );
				ui::row( ui, { ui.px( 50 ), axis, width, axis, width, axis, -1 } );
				ui::label( ui, "Offset" );
				const char *axes[]{ "X:", "Y:", "Z:" };
				for( int i = 0; i != 3; ++i ){
					ui::label( ui, axes[i] );
					spinner( ui, axes[i], edited.silenceBrushesOffset[i], { .min = -999999, .max = 999999, .step = 256 }, ui.mu().last_rect );
				}
			}
		} );

		constexpr const char* speedTabs[] = { "Open time", "Open speed" };
		tabbed( ui, "!speed", speedTabs, speedUse, framed( ui, 1 ), [&]{
			if ( speedUse == 0 ) {
				form.spin( "Time", edited.time, { .min = 0.001, .max = 256, .decimals = 3, .step = 0.1 } );
			}
			else{
				form.spin( "Speed", edited.speed, { .min = -1, .max = 999999, .decimals = 2 } ); // negative speed = infinite speed
			}
		} );

		ui::row( ui, { ui.px( form.labelWidth ), -1 } );
		ui::checkbox( ui, "Set distance", edited.distanceSet );
		spinner( ui, "!distance", edited.distance, { .min = -999999, .max = 999999, .decimals = 2 }, {}, edited.distanceSet );

		form.spin( "Open Angle *", edited.openAngle, { .min = -180, .max = 180, .decimals = 3 },
		           "0 = seamless\n180 = seamless reverted\n90 = radially\n<0 = overlapping" );
		form.check( "Health", edited.health );
		form.spin( "Wait", edited.wait, { .min = -1, .max = 999999, .decimals = 2 } );
	} ) == 0;

	if( accepted ){
		*rs = edited;
		rs->fromWinding = fromWinding;
		rs->segments = segments;

		rs->textureMain = mainTexture.c_str();
		rs->textureTrim = trimTexture.c_str();

		rs->innerType = ApertureDoorRS::Inner( innerType );
		rs->innerTextureMain = innerMainTexture.c_str();
		rs->innerTextureTrim = innerTrimTexture.c_str();

		rs->slopedSegments = slopedSegments;
		rs->silenceType = ApertureDoorRS::Silence( silenceType );
		rs->speedUse = speedUse;

		return true;
	}
	return false;
}

EMessageBoxReturn DoPathPlotterBox( PathPlotterRS* rs ){
	double points = 50, multiplier = 3, gravity = -800;
	bool noUpdate = false, showExtra = false;

	constexpr const char* buttons[] = { "Enable", "Disable", "Cancel" };
	const int button = GlobalPluginUi().runDialog( "Path Plotter", 300, 5, buttons, [&]( ui::Ui& ui ){
		const Form form{ ui, 120 };
		form.spin( "Number Of Points", points, { .min = 1, .max = 200 } );
		form.label( "Distance Multiplier" );
		spinner( ui, "Distance Multiplier", multiplier, { .min = 1, .max = 10, .decimals = 2 }, ui.mu().last_rect );
		tooltip( ui, "Path Distance = dist(start -> apex) * multiplier" );
		form.spin( "Gravity", gravity, { .min = -10000, .max = -1, .decimals = 2 } );
		form.check( "No Dynamic Update", noUpdate );
		form.check( "Show Bounding Lines", showExtra );
	} );

	if ( button == 0 ) {
		rs->nPoints = points;
		rs->fMultiplier = multiplier;
		rs->fGravity = gravity;

		rs->bNoUpdate = noUpdate;
		rs->bShowExtra = showExtra;
	}

	return button == 0 ? eIDYES : button == 1 ? eIDNO : eIDCANCEL;
}

EMessageBoxReturn DoCTFColourChangeBox(){
	constexpr const char* buttons[] = { "Red->Blue", "Blue->Red", "Cancel" };
	const int button = GlobalPluginUi().runDialog( "CTF Colour Changer", 290, 0, buttons, []( ui::Ui& ui ){} );
	return button == 0 ? eIDOK : button == 1 ? eIDYES : eIDCANCEL;
}


EMessageBoxReturn DoResetTextureBox( ResetTextureRS* rs ){
	const std::string current = std::string( "Currently Selected Texture:   " ) + GetCurrentTexture();
	std::string oldName = rs->textureName, newName = rs->newTextureName;
	bool resetNames = false;
	struct
	{
		const char* title;
		double value;
		SpinnerOptions options;
		bool reset;
	} values[] = {
		{ "New Horizontal Scale", .5, { .min = -1024, .max = 1024, .decimals = 3, .step = .25 } },
		{ "New Vertical Scale", .5, { .min = -1024, .max = 1024, .decimals = 3, .step = .25 } },
		{ "New Horizontal Shift", 0, { .min = -999999, .max = 999999, .decimals = 2 } },
		{ "New Vertical Shift", 0, { .min = -999999, .max = 999999, .decimals = 2 } },
		{ "New Rotation Value", 0, { .min = -360, .max = 360, .decimals = 2, .wrap = true } },
	};

	constexpr const char* buttons[] = { "Use Selected Brushes", "Use All Brushes", "Cancel" };
	const int button = GlobalPluginUi().runDialog( "Texture Reset", 420, 14, buttons, [&]( ui::Ui& ui ){
		ui::row( ui, { -1 } );
		ui::label( ui, current );

		ui::checkbox( ui, "Reset Texture Names", resetNames );
		const auto name = [&]( const char* label, std::string& value, std::size_t maxLength ){
			ui::row( ui, { ui.px( 16 ), ui.px( 80 ), -1 } );
			ui::next( ui );
			ui.drawText( ui::next( ui ), label, resetNames ? ui.theme().text : ui.theme().textDisabled );
			ui::textField( ui, label, value, { .enabled = resetNames } );
			limitLength( value, maxLength );
		};
		name( "Old Name: ", oldName, std::size( rs->textureName ) - 1 );
		name( "New Name: ", newName, std::size( rs->newTextureName ) - 1 );

		for ( auto& [ title, value, options, reset ] : values )
		{
			ui::row( ui, { -1 } );
			ui::checkbox( ui, title, reset );
			ui::row( ui, { ui.px( 16 ), -1 } );
			ui::next( ui );
			mu_push_id( &ui.mu(), title, int( strlen( title ) ) );
			spinner( ui, "!value", value, options, {}, reset );
			mu_pop_id( &ui.mu() );
		}
	} );

	if( button == 0 || button == 1 ){
		if ( ( rs->bResetTextureName = resetNames ) ) {
			strcpy( rs->textureName,     oldName.c_str() );
			strcpy( rs->newTextureName,  newName.c_str() );
		}
		if ( ( rs->bResetScale[0] = values[0].reset ) )
			rs->fScale[0] = values[0].value;

		if ( ( rs->bResetScale[1] = values[1].reset ) )
			rs->fScale[1] = values[1].value;

		if ( ( rs->bResetShift[0] = values[2].reset ) )
			rs->fShift[0] = values[2].value;

		if ( ( rs->bResetShift[1] = values[3].reset ) )
			rs->fShift[1] = values[3].value;

		if ( ( rs->bResetRotation = values[4].reset ) )
			rs->rotation = values[4].value;
	}

	return button == 0 ? eIDOK : button == 1 ? eIDYES : eIDCANCEL;
}


// ailmanki
// add a simple input for the MakeChain thing..
bool DoMakeChainBox( MakeChainRS* rs ){
	double linkNum = 1; // the least
	std::string linkName;

	const bool accepted = GlobalPluginUi().runDialog( "Make Chain", 400, 2, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		const Form form{ ui, 220 };
		form.spin( "Number of elements in chain", linkNum, { .min = 1, .max = 1000 } );
		form.edit( "Basename for chain's targetnames", linkName, std::size( rs->linkName ) - 1 );
	} ) == 0;

	if( accepted ){
		rs->linkNum = linkNum;
		strcpy( rs->linkName, linkName.c_str() );
		return true;
	}
	return false;
}
