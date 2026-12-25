/*
   PrtView plugin for GtkRadiant
   Copyright (C) 2001 Geoffrey Dewan, Loki software and qeradiant.com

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

// LoadPortalFileDialog.cpp : implementation file
//

#include "LoadPortalFileDialog.h"

#include "stream/stringstream.h"
#include "os/path.h"

#include "ipluginui.h"

#include "prtview.h"
#include "portals.h"


bool DoLoadPortalFileDialog(){
	portals.fn = StringStream( PathExtensionless( GlobalRadiant().getMapName() ), ".prt" );

	std::string line = portals.fn.c_str();
	bool show_3d = portals.show_3d;
	bool show_2d = portals.show_2d;

	if ( GlobalPluginUi().runDialog( "Load .prt", 420, 3, c_buttonsOkCancel, [&]( ui::Ui& ui ){
		ui::row( ui, { -ui.rowHeight() - ui.style().spacing, -1 } );
		ui::textField( ui, "!file", line );
		if ( ui::iconButton( ui, "file_open.png", "" ) ) {
			ui.post( [&line, &ui]{
				if ( const char* filename = GlobalRadiant().m_pfnFileDialog( true, "Locate portal (.prt) file", line.c_str(), "*.prt", true, false, false ) ) {
					line = filename;
					ui.field.id = ui.field.finishedId = 0; // a field that is edited would keep its text
				}
			} );
		}
		ui::row( ui, { -1 } );
		ui::checkbox( ui, "Show 3D", show_3d );
		ui::checkbox( ui, "Show 2D", show_2d );
	} ) == 0 ) {
		portals.fn = line.c_str();

		portals.Purge();

		portals.show_3d = show_3d;
		portals.show_2d = show_2d;
		return true;
	}

	return false;
}
