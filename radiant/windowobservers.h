/*
   Copyright (C) 2001-2006, William Joseph.
   All Rights Reserved.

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

#include "windowobserver.h"
#include "gtkutil/event.h"

void GlobalWindowObservers_add( class WindowObserver* observer );

/// \brief Tells the observers about modifiers that have changed. Called for each key and mouse event.
void GlobalWindowObservers_updateModifiers( Modifiers modifiers );

inline ButtonIdentifier button_for_button( MouseButton button ){
	switch ( button )
	{
	case MouseButton::Left:
		return c_buttonLeft;
	case MouseButton::Middle:
		return c_buttonMiddle;
	case MouseButton::Right:
		return c_buttonRight;
	default:
		return c_buttonInvalid;
	}
}

inline ModifierFlags modifiers_for_state( Modifiers state ){
	ModifierFlags modifiers = c_modifierNone;
	if ( state.testFlag( Modifiers::Shift ) ) {
		modifiers |= c_modifierShift;
	}
	if ( state.testFlag( Modifiers::Control ) ) {
		modifiers |= c_modifierControl;
	}
	if ( state.testFlag( Modifiers::Alt ) ) {
		modifiers |= c_modifierAlt;
	}
	return modifiers;
}
