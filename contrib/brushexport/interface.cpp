#include "callbacks.h"
#include "ipluginui.h"

namespace
{
class ExportWindow final : public PluginWindow
{
	void materials( ui::Ui& ui, const ui::Rect& rect ){
		auto& list = g_dialog.materialist;
		ui::Rect edited{};
		const ui::ListEvent event = ui::list( ui, "!materials", rect, int( list.size() ), g_dialog.selected, [&]( const ui::ListRow& row ){
			if ( g_dialog.editing && row.selected ) {
				edited = row.rect;
			}
			else{
				ui.drawText( ui::inset( row.rect, ui.px( 3 ) ), list[row.index], ui.theme().text );
			}
		} );
		const auto edit = [&]{
			g_dialog.editing = true;
			ui.field.focusRequest = ui.id( "!edit" );
			ui.requestRedraw();
		};
		if ( event.changed ) {
			g_dialog.editing = false;
		}
		if ( event.clicked >= 0 && event.clicks == 2 ) {
			edit();
		}
		if ( event.focused && !g_dialog.editing && g_dialog.selected >= 0 ) {
			if ( ui.keyPressed( { ui::KeyDelete } ) ) {
				ui.post( callbacks::OnRemoveMaterial );
			}
			else if ( ui.keyPressed( { ui::KeyF1 + 1 } ) ) {
				edit();
			}
		}
		if ( edited.w > 0 && ( ui::textFieldRaw( ui, ui.id( "!edit" ), edited, list[g_dialog.selected], {} ) & ui::Finished ) ) {
			g_dialog.editing = false;
		}
	}
	void build( ui::Ui& ui, const ui::Rect& rect ) override {
		const auto tooltip = [&ui]( const char* text ){
			if ( mu_mouse_over( &ui.mu(), ui.mu().last_rect ) ) {
				ui.tooltip( text );
			}
		};
		const int line = ui.rowHeight() + ui.style().spacing;
		ui::Rect middle = ui::inset( rect, ui.px( 4 ) );
		const ui::Rect top = ui::cutTop( middle, line * 4 );
		const ui::Rect bottom = ui::cutBottom( middle, line * 6 + ui.px( 4 ) );
		const int half = top.w / 2;

		ui::beginRegion( ui, "!top", top, false );
		ui::row( ui, { half, -1 } );
		ui::radio( ui, "Collapse mesh", g_dialog.mode, COLLAPSE_ALL );
		tooltip( "Collapse all brushes into a single group" );
		const bool chosen = !g_dialog.exportTooltip.empty();
		if ( ui::button( ui, "Save", chosen ) ) {
			ui.post( []{ callbacks::OnExportClicked( false ); } );
		}
		if ( chosen ) {
			tooltip( g_dialog.exportTooltip.c_str() );
		}
		ui::radio( ui, "Collapse by material", g_dialog.mode, COLLAPSE_BY_MATERIAL );
		tooltip( "Collapse into groups by material" );
		if ( ui::button( ui, "Save As" ) ) {
			ui.post( []{ callbacks::OnExportClicked( true ); } );
		}
		ui::radio( ui, "Don't collapse", g_dialog.mode, COLLAPSE_NONE );
		tooltip( "Every brush is stored in its own group" );
		if ( ui::button( ui, "Cancel" ) ) {
			ui.post( [this]{ window->hide(); } );
		}
		ui::row( ui, { -1 } );
		ui::label( ui, "Ignored materials:", MU_OPT_ALIGNCENTER );
		ui::endRegion( ui );

		materials( ui, middle );

		ui::beginRegion( ui, "!bottom", bottom, false );
		ui::row( ui, { -1 } );
		if ( ui::textField( ui, "!material", g_dialog.materialname ) & ui::Submitted ) {
			ui.post( callbacks::OnAddMaterial );
		}
		ui::row( ui, { half, -1 } );
		if ( ui::button( ui, "Add" ) ) {
			ui.post( callbacks::OnAddMaterial );
		}
		if ( ui::button( ui, "Remove" ) ) {
			ui.post( callbacks::OnRemoveMaterial );
		}
		ui::row( ui, { -1 } );
		ui::checkbox( ui, "Use short material names (max. 20 chars)", g_dialog.limitmatnames );
		ui::checkbox( ui, "Create (o)bjects instead of (g)roups", g_dialog.objects );
		ui::checkbox( ui, "Weld vertices", g_dialog.weld );
		tooltip( "inside groups/objects" );
		ui::checkbox( ui, "Create material information (.mtl file)", g_dialog.exportmaterials );
		ui::endRegion( ui );
	}
	bool startsWithField() const override {
		return true;
	}
public:
	IToolWindow* window{};
};
ExportWindow g_window;
}

// spawn or unhide plugin window
void CreateWindow(){
	if ( g_window.window == nullptr ) {
		g_window.window = &GlobalPluginUi().createWindow( g_window, "!brushExport", "BrushExport-Plugin 3.0 by namespace", { 300, 80, 340, 460 } );
	}
	g_window.window->show();
}
