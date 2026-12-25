#include "terrain_generator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include "debugging/debugging.h"
#include "iplugin.h"
#include "string/string.h"
#include "modulesystem/singletonmodule.h"
#include "typesystem.h"

#include "scenelib.h"

#include "terrain_math.h"
#include "noise.h"
#include "terrain_engine.h"
#include "brush_builder.h"

#include "ibrush.h"
#include "ientity.h"
#include "ieclass.h"
#include "iscenegraph.h"
#include "iundo.h"
#include "iselection.h"
#include "qerplugin.h"
#include "ipluginui.h"
#include "modulesystem/moduleregistry.h"

namespace terrain_generator
{

const char* init( void* hApp, void* pMainWidget ){
	return "";
}

const char* getName(){
	return "TerrainGenerator";
}

const char* getCommandList(){
	return "About;Generate Terrain";
}

const char* getCommandTitleList(){
	return "";
}

// The entity carrying terrain metadata for a selected instance: the instance's
// node if it is an entity, otherwise its parent (a selected brush's func_group).
static Entity* instance_entity( scene::Instance& instance ){
	const scene::Path& p = instance.path();
	if ( Node_isEntity( p.top() ) )
		return Node_getEntity( p.top().get() );
	if ( p.size() > 1 && Node_isEntity( p.parent() ) )
		return Node_getEntity( p.parent().get() );
	return nullptr;
}

// Generated terrain stores the footprint size it was built from as a key
// on its func_group(s), so regeneration reuses that size (stops growth)
// while taking position from the live selection (follows if moved).
static const char* const TERRAINGEN_KEY = "_terraingen_size";

// Fills w/l/h and returns true if any selected node (or its parent entity)
// carries a stored footprint size.
static bool read_stored_size( double& w, double& l, double& h ){
	struct Reader : public SelectionSystem::Visitor {
		const char* key;
		double *w, *l, *h;
		mutable bool found = false;
		Reader( const char* k, double* a, double* b, double* c ) : key( k ), w( a ), l( b ), h( c ){}
		void visit( scene::Instance& instance ) const override {
			if ( found )
				return;
			Entity* e = instance_entity( instance );
			if ( e == nullptr )
				return;
			const char* v = e->getKeyValue( key );
			if ( v != nullptr && v[0] != '\0'
			     && std::sscanf( v, "%lf %lf %lf", w, l, h ) == 3
			     && *w >= 1.0 && *l >= 1.0 )
				found = true;
		}
	} reader( TERRAINGEN_KEY, &w, &l, &h );
	GlobalSelectionSystem().foreachSelected( reader );
	return reader.found;
}

struct SelBounds { double x0, x1, y0, y1, z0, z1; bool valid; };

// Writes the footprint size onto the entity of every selected node (the
// freshly generated func_group(s), whose brushes the build step selects).
static void write_stored_size( const SelBounds& s ){
	char buf[128];
	std::snprintf( buf, sizeof( buf ), "%g %g %g",
	               s.x1 - s.x0, s.y1 - s.y0, s.z1 - s.z0 );
	struct Writer : public SelectionSystem::Visitor {
		const char* key;
		const char* value;
		Writer( const char* k, const char* v ) : key( k ), value( v ){}
		void visit( scene::Instance& instance ) const override {
			if ( Entity* e = instance_entity( instance ) )
				e->setKeyValue( key, value );
		}
	} writer( TERRAINGEN_KEY, buf );
	GlobalSelectionSystem().foreachSelected( writer );
}

// Query the live selection bounds from the selection system, so the
// user can make a selection while the window is open and retry.
static SelBounds query_sel( double min_size = 64.0 ){
	const AABB& b = GlobalSelectionSystem().getBoundsSelected();
	SelBounds s;
	s.x0 = b.origin[0] - b.extents[0];
	s.x1 = b.origin[0] + b.extents[0];
	s.y0 = b.origin[1] - b.extents[1];
	s.y1 = b.origin[1] + b.extents[1];
	s.z0 = b.origin[2] - b.extents[2];
	s.z1 = b.origin[2] + b.extents[2];
	s.valid = ( s.x1 - s.x0 >= min_size && s.y1 - s.y0 >= min_size );
	return s;
}

namespace
{
const char* const DEFAULT_TEXTURE = "textures/";

const std::string c_targets[] = { "Use Selection", "Manual Size" };
const std::string c_squares[] = { "8", "16", "32", "64", "128", "256", "512", "1024" };
// index matches the values of ShapeType, Axis and NoiseType
const std::string c_shapes[] = { "Flat (None)", "Hill", "Crater", "Ridge", "Slope", "Volcano", "Valley", "Tunnel", "Slope Tunnel" };
const std::string c_axes[] = { "X Axis", "Y Axis" };
const std::string c_noises[] = { "Perlin Noise", "Simplex Noise", "Regular (Random)" };
const std::string c_gridSteps[] = { "1", "2", "4", "8", "16", "32", "64", "128", "256", "512", "1024" };

// Shape height label per shape type
const char* const c_shapeHeightLabels[] = {
	nullptr,           // Flat - row hidden
	"Peak Height:",    // Hill
	"Crater Depth:",   // Crater
	"Ridge Height:",   // Ridge
	"Slope Height:",   // Slope
	"Volcano Height:", // Volcano
	"Valley Depth:",   // Valley
	"Tunnel Height:",  // Tunnel
	"Slope Height:",   // SlopeTunnel
};

struct Number
{
	double number;
	SpinnerOptions options;

	// the number may be out of range while it is typed
	double value() const {
		const double factor = std::pow( 10., options.decimals );
		return std::round( std::clamp( number, options.min, options.max ) * factor ) / factor;
	}
	void setValue( double value ){
		number = value;
		number = this->value();
	}
};

// Everything that "Reset to Default" resets, besides the texture
struct Settings
{
	Number manual_w{ 1024, { .min = 64, .max = 131072, .step = 64 } };
	Number manual_l{ 1024, { .min = 64, .max = 131072, .step = 64 } };
	Number manual_h{ 64, { .min = 64, .max = 131072, .step = 64 } };
	int sq_index = 3; // 64
	bool advanced = false;
	Number step_x{ 64, { .min = 8, .max = 512, .step = 8 } };
	Number step_y{ 64, { .min = 8, .max = 512, .step = 8 } };
	// Jitters each vertex's X/Y position (standard terrain only) so
	// triangles vary in size instead of tiling identical rectangles.
	bool jitter = false;
	int shape_index = (int)ShapeType::Flat;
	// Direction for Slope/Ridge/Valley and tunnels; ignored by radially
	// symmetric shapes.
	int axis_index = (int)Axis::X;
	// Auto-derived from the selection for Slope/Slope Tunnel, when the target is switched to Use Selection
	Number shape_height{ 256, { .min = 0, .max = 4096, .decimals = 2, .step = 8 } };
	Number tunnel_height{ 256, { .min = 0, .max = 4096, .decimals = 2, .step = 8 } };
	Number terrace{ 0, { .min = 0, .max = 512, .decimals = 2, .step = 8 } };
	// Every generated vertex height snaps to a multiple of this, so it lands
	// cleanly on the editor's grid for manual editing later.
	int grid_step_index = 0; // 1
	int noise_index = (int)NoiseType::Perlin;
	Number variance{ 32, { .min = 0, .max = 1024, .decimals = 2, .step = 1 } };
	Number frequency{ 0.005, { .min = 0.0001, .max = 1, .decimals = 4, .step = 0.001 } };
};

// All settings are remembered while the window is closed
class TerrainWindow final : public PluginWindow
{
	IToolWindow* m_window{};
	int m_target_index = 0; // Use Selection
	Settings m_settings;
	std::string m_texture;
	std::string m_last_shader; // of the texture browser

	void set_texture( ui::Ui& ui, const std::string& texture ){
		m_texture = texture;
		ui.field.id = ui.field.finishedId = 0; // a field that is edited would keep its text
	}
	// Prefer the stored footprint height over the live (grown)
	// selection, which would over-steepen the slope.
	void derive_slope_height(){
		double sw, sl, sh;
		if ( read_stored_size( sw, sl, sh ) ) {
			m_settings.shape_height.setValue( sh );
		}
		else {
			const SelBounds s = query_sel();
			if ( s.valid )
				m_settings.shape_height.setValue( s.z1 - s.z0 );
		}
	}
	void do_generate();
	void build( ui::Ui& ui, const ui::Rect& rect ) override;
	bool startsWithField() const override {
		return true;
	}
public:
	void show(){
		if ( m_window == nullptr ) {
			m_window = &GlobalPluginUi().createWindow( *this, "!terrainGenerator", "Terrain Generator", { 300, 40, 420, 586 } );
		}
		if ( !m_window->shown() ) {
			// Prefers the live browser selection, then the remembered texture,
			// then the hardcoded default.
			const char* browser_shader = GlobalRadiant().TextureBrowser_getSelectedShader();
			if ( !string_empty( browser_shader ) ) {
				m_texture = browser_shader;
			}
			else if ( m_texture.empty() ) {
				m_texture = DEFAULT_TEXTURE;
			}
			m_last_shader = m_texture;
		}
		m_window->show();
	}
};

void TerrainWindow::build( ui::Ui& ui, const ui::Rect& rect ){
	// picking a shader in the texture browser updates the texture field
	if ( const char* shader = GlobalRadiant().TextureBrowser_getSelectedShader(); m_last_shader != shader ) {
		m_last_shader = shader;
		set_texture( ui, m_last_shader );
	}

	const int labelWidth = ui.px( 110 );
	const auto field = [&]( const char* label ){
		ui::row( ui, { labelWidth, -1 } );
		ui::label( ui, label );
	};
	const auto combo = [&]( const char* label, const char* name, int& index, std::span<const std::string> options ){
		field( label );
		return ui::combo( ui, name, index, options );
	};
	const auto spinner = [&]( const char* label, const char* name, Number& number ){
		field( label );
		GlobalPluginUi().spinner( ui, name, number.number, number.options, {} );
	};
	const auto size = [&]( const char* label, bool valid, double value ){
		field( label );
		ui::label( ui, valid ? std::to_string( (int)value ) : "—" );
	};
	const auto tooltip = [&ui]( const char* text ){
		if ( mu_mouse_over( &ui.mu(), ui.mu().last_rect ) ) {
			ui.tooltip( text );
		}
	};
	Settings& set = m_settings;

	ui::beginRegion( ui, "!form", rect );

	const bool target_changed = combo( "Target:", "!target", m_target_index, c_targets );
	const bool use_sel = ( m_target_index == 0 );

	// Selection size: live, read-only labels
	if ( use_sel ) {
		const SelBounds s = query_sel();
		size( "Width (X):",  s.valid, s.x1 - s.x0 );
		size( "Length (Y):", s.valid, s.y1 - s.y0 );
		size( "Height (Z):", s.valid, std::max( s.z1 - s.z0, 64.0 ) );
	}
	else {
		spinner( "Width (X):",  "!width",  set.manual_w );
		spinner( "Length (Y):", "!length", set.manual_l );
		spinner( "Height (Z):", "!height", set.manual_h );
	}

	if ( set.advanced ) {
		field( "Sub-square Size:" );
	}
	else {
		ui::row( ui, { labelWidth, ui.px( 90 ), -1 } );
		ui::label( ui, "Sub-square Size:" );
		ui::combo( ui, "!square", set.sq_index, c_squares );
	}
	ui::checkbox( ui, "Advanced", set.advanced );
	if ( set.advanced ) {
		spinner( "Step X:", "!stepX", set.step_x );
		spinner( "Step Y:", "!stepY", set.step_y );
	}

	const auto is_tunnel_shape = [&set]{
		return set.shape_index == (int)ShapeType::Tunnel || set.shape_index == (int)ShapeType::SlopeTunnel;
	};
	// Irregular grid only applies to standard terrain (generate_height_map),
	// not tunnels.
	if ( !is_tunnel_shape() ) {
		field( "" );
		ui::checkbox( ui, "Irregular Grid", set.jitter );
		tooltip( "Varies triangle sizes instead of a uniform grid.\n"
		         "Occasionally produces an oddly steep or spiky triangle —\n"
		         "if that happens, just regenerate." );
	}

	// Shape switches change labels and visibility only: axis and shape height
	// are fully sticky.
	combo( "Base Shape:", "!shape", set.shape_index, c_shapes );
	const ShapeType st = (ShapeType)set.shape_index;
	const bool is_slope = ( st == ShapeType::Slope || st == ShapeType::SlopeTunnel );
	if ( is_slope || st == ShapeType::Ridge || st == ShapeType::Valley || is_tunnel_shape() ) {
		combo( "Axis:", "!axis", set.axis_index, c_axes );
	}
	if ( target_changed && use_sel && is_slope ) {
		ui.post( [this]{ derive_slope_height(); } );
	}
	if ( st != ShapeType::Flat ) {
		spinner( c_shapeHeightLabels[set.shape_index], "!shapeHeight", set.shape_height );
	}
	if ( st == ShapeType::SlopeTunnel ) {
		spinner( "Tunnel Height:", "!tunnelHeight", set.tunnel_height );
	}
	// Terrace not applicable to flat tunnels (no slope to step),
	// but valid for slope tunnels where the floor descends along Y
	if ( st != ShapeType::Flat && st != ShapeType::Tunnel ) {
		spinner( "Terrace Step:", "!terrace", set.terrace );
	}

	combo( "Grid Step:", "!gridStep", set.grid_step_index, c_gridSteps );
	combo( "Noise Type:", "!noise", set.noise_index, c_noises );
	spinner( "Variance:", "!variance", set.variance );
	spinner( "Frequency:", "!frequency", set.frequency );

	ui::row( ui, { labelWidth, -ui.px( 48 ) - ui.style().spacing, -1 } );
	ui::label( ui, "Texture:" );
	ui::textField( ui, "!texture", m_texture );
	// Leave the browser open after picking (auto-closing it was fragile/poor UX).
	if ( ui::button( ui, "Pick" ) ) {
		ui.post( []{ GlobalRadiant().TextureBrowser_show(); } );
	}
	tooltip( "Open the texture browser to pick a shader.\n"
	         "If the browser is docked in the main window layout,\n"
	         "select a texture there and it fills in here automatically." );

	// Resets every remembered setting to its original default. Always
	// visible (not mode-gated). Target mode is deliberately left alone.
	field( "" );
	if ( ui::button( ui, "Reset to Default" ) ) {
		ui.post( [this, &ui]{
			m_settings = Settings();
			set_texture( ui, DEFAULT_TEXTURE );
		} );
	}

	ui::row( ui, { -1 }, ui.px( 12 ) );
	ui::next( ui );
	const int width = ui.px( 90 );
	ui::row( ui, { ( ui.mu().last_rect.w - ui.style().spacing ) / 2 - width - ui.style().spacing, width, width } );
	ui::next( ui );
	if ( ui::button( ui, "Generate" ) ) {
		ui.post( [this]{ do_generate(); } );
	}
	if ( ui::button( ui, "Close" ) ) {
		ui.post( [this]{ m_window->hide(); } );
	}
	ui::endRegion( ui );
}

void TerrainWindow::do_generate(){
	if ( m_target_index == 0 ) {
		if ( GlobalSelectionSystem().countSelected() == 0 ) {
			GlobalRadiant().m_pfnMessageBox(
				"No brush is selected.\n\n"
				"Please select a brush in the viewport first,\n"
				"or switch the Target to \"Manual Size\".",
				"Terrain Generator - No Selection",
				EMessageBoxType::Error, 0 );
			return;
		}
		if ( !query_sel().valid ) {
			GlobalRadiant().m_pfnMessageBox(
				"The selected brush is too small.\n\n"
				"The terrain area must be at least 64 x 64 units.\n"
				"Please select a larger brush,\n"
				"or switch the Target to \"Manual Size\".",
				"Terrain Generator - Brush Too Small",
				EMessageBoxType::Error, 0 );
			return;
		}
	}
	if ( m_texture.find_first_not_of( " \t\n\v\f\r" ) == std::string::npos ) {
		GlobalRadiant().m_pfnMessageBox(
			"No texture specified.\n\n"
			"Please enter a texture path or use the Pick button\n"
			"to select one from the texture browser.",
			"Terrain Generator - No Texture",
			EMessageBoxType::Error, 0 );
		return;
	}

	// --- Read parameters ---
	const Settings& set    = m_settings;
	const bool use_manual  = ( m_target_index == 1 );
	const bool advanced    = set.advanced;
	const double step_x    = advanced ? set.step_x.value() : std::stoi( c_squares[set.sq_index] );
	const double step_y    = advanced ? set.step_y.value() : std::stoi( c_squares[set.sq_index] );
	const ShapeType shape  = (ShapeType)set.shape_index;
	const Axis      axis   = (Axis)set.axis_index;
	const NoiseType noise  = (NoiseType)set.noise_index;
	const bool jitter_grid = set.jitter;
	const double tun_height = set.tunnel_height.value();
	const double variance     = set.variance.value();
	const double frequency    = set.frequency.value();
	const double terrace      = set.terrace.value();
	const double grid_step    = std::stoi( c_gridSteps[set.grid_step_index] );
	const std::string texture_str = m_texture;
	const char* texture       = texture_str.c_str();

	// --- Determine bounds (must happen before deleting the selection brush) ---
	BrushData target;

	// Footprint to record on the generated entities, so a later
	// regeneration reuses it instead of growing.
	SelBounds used_bounds{};
	bool      used_bounds_valid = false;

	if ( use_manual ) {
		target = make_manual_brush_data( set.manual_w.value(), set.manual_l.value(), set.manual_h.value() );
	}
	else {
		// Reuse the stored size but recenter on the live selection (peaks/
		// walls extend symmetrically, so live center == footprint center).
		// A fresh brush has no stored size and uses its own bounds directly.
		double sw, sl, sh;
		SelBounds s{};
		if ( read_stored_size( sw, sl, sh ) ) {
			const SelBounds live = query_sel();
			if ( live.valid ) {
				const double cx = ( live.x0 + live.x1 ) * 0.5;
				const double cy = ( live.y0 + live.y1 ) * 0.5;
				s.x0 = cx - sw * 0.5; s.x1 = cx + sw * 0.5;
				s.y0 = cy - sl * 0.5; s.y1 = cy + sl * 0.5;
				s.z0 = live.z0;       s.z1 = live.z0 + sh;
				s.valid = true;
			}
		}
		else {
			s = query_sel( step_x < step_y ? step_x : step_y );
		}
		if ( s.valid ) {
			target.min_x = s.x0;
			target.max_x = s.x1;
			target.min_y = s.y0;
			target.max_y = s.y1;
			target.min_z = s.z0;
			// Slopes use the slope height (so the low edge stays at z0+64
			// instead of sinking below the floor on a steep drop); other
			// shapes use the selection height.
			const bool is_slope = ( shape == ShapeType::Slope || shape == ShapeType::SlopeTunnel );
			const double top_h  = is_slope ? std::max( set.shape_height.value(), 64.0 )
			                               : std::max( s.z1 - s.z0, 64.0 );
			target.max_z    = s.z0 + top_h;
			target.width_x  = target.max_x - target.min_x;
			target.length_y = target.max_y - target.min_y;
			target.height_z = target.max_z - target.min_z;

			// Remember the footprint to record on the generated entities
			// once the build step completes.
			used_bounds       = s;
			used_bounds_valid = true;
		}
		else {
			target = make_manual_brush_data( set.manual_w.value(), set.manual_l.value(), set.manual_h.value() );
		}
	}

	// For Slope/SlopeTunnel in Use Selection mode, the spinbox holds the
	// full brush Z height; negate the drop amount (Z − 64) so the engine
	// formula (base_z = shape_height * nx) descends to min_z + 64 instead
	// of ascending.
	const bool   slope_from_sel = !use_manual
	                           && ( shape == ShapeType::Slope || shape == ShapeType::SlopeTunnel );
	const double shape_height   = slope_from_sel
	                           ? -( set.shape_height.value() - 64.0 )
	                           : set.shape_height.value();

	// One undo step covering both removing the source brush and creating
	// the generated geometry, so a single Undo restores the original
	// brush and removes everything we added.
	UndoableCommand undo( "terrainGenerator.generate" );

	// --- Delete the selection brush now that its bounds are captured ---
	if ( !use_manual ) {
		while ( GlobalSelectionSystem().countSelected() > 0 ) {
			scene::Path path( GlobalSelectionSystem().ultimateSelected().path() );
			scene::Path parent_path( path );
			parent_path.pop();

			Path_deleteTop( path );

			// Remove a group entity left empty by the deletion, mirroring
			// Radiant's own delete behavior (never the worldspawn or root).
			if ( parent_path.size() > 1
			     && Node_isEntity( parent_path.top() )
			     && !parent_path.top().get().isRoot() ) {
				Entity* entity = Node_getEntity( parent_path.top() );
				scene::Traversable* children = Node_getTraversable( parent_path.top() );
				const bool worldspawn = entity != 0 && string_equal( entity->getClassName(), "worldspawn" );
				if ( !worldspawn && children != 0 && children->empty() )
					Path_deleteTop( parent_path );
			}
		}
		SceneChangeNotify();
	}

	adjust_bounds_to_fit_grid( target, step_x, step_y );

	// Clear any leftover selection so that only the geometry we are
	// about to generate ends up selected (the build step selects it).
	GlobalSelectionSystem().setSelectedAll( false );

	// --- Generate ---
	const bool is_tunnel = ( shape == ShapeType::Tunnel || shape == ShapeType::SlopeTunnel );

	globalOutputStream() << "TerrainGenerator: generating "
	                     << ( is_tunnel ? "tunnel" : "terrain" )
	                     << " - bounds ("
	                     << target.width_x << " x " << target.length_y << " x " << target.height_z
	                     << "), step (" << step_x << " x " << step_y << ")"
	                     << ", texture: " << texture << "\n";

	if ( is_tunnel ) {
		const double cave_height    = ( shape == ShapeType::SlopeTunnel ) ? tun_height   : shape_height;
		const double slope_height   = ( shape == ShapeType::SlopeTunnel ) ? shape_height : 0;
		const double tunnel_terrace = ( shape == ShapeType::SlopeTunnel ) ? terrace      : 0.0;
		auto maps = generate_tunnel_height_maps( target, step_x, step_y, cave_height, slope_height, variance, frequency, noise, tunnel_terrace, axis, grid_step );
		build_tunnel_brushes( target, step_x, step_y, maps, texture, cave_height, slope_height, axis );
	}
	else {
		bool split_diagonally = ( variance > 0 || shape != ShapeType::Flat || jitter_grid );
		auto height_map = generate_height_map( target, step_x, step_y, shape, shape_height, variance, frequency, noise, terrace, axis, jitter_grid, grid_step );
		build_terrain_brushes( target, step_x, step_y, height_map, texture, split_diagonally );
	}

	globalOutputStream() << "TerrainGenerator: generation complete\n";

	// Record the footprint size on the generated (now selected) entities so
	// a future regeneration reuses it instead of the grown geometry's size.
	if ( used_bounds_valid )
		write_stored_size( used_bounds );
}

TerrainWindow g_window;
}

void dispatch( const char* command, float* vMin, float* vMax, bool bSingleBrush ){
	if ( string_equal( command, "About" ) ) {
		GlobalRadiant().m_pfnMessageBox(
			"Terrain Generator\n\n"
			"Procedural CSG generation tool for id Tech 3 engines.\n\n"
			"Developed by vallz and vld",
			"About Terrain Generator",
			EMessageBoxType::Info, 0 );
		return;
	}
	if ( string_equal( command, "Generate Terrain" ) ) {
		// Re-running the command while the window is open just raises it.
		g_window.show();
	}
}

} // namespace terrain_generator

class TerrainGeneratorDependencies :
	public GlobalRadiantModuleRef,
	public GlobalUndoModuleRef,
	public GlobalSceneGraphModuleRef,
	public GlobalSelectionModuleRef,
	public GlobalEntityModuleRef,
	public GlobalEntityClassManagerModuleRef,
	public GlobalBrushModuleRef
{
public:
	TerrainGeneratorDependencies() :
		GlobalEntityModuleRef( GlobalRadiant().getRequiredGameDescriptionKeyValue( "entities" ) ),
		GlobalEntityClassManagerModuleRef( GlobalRadiant().getRequiredGameDescriptionKeyValue( "entityclass" ) ),
		GlobalBrushModuleRef( GlobalRadiant().getRequiredGameDescriptionKeyValue( "brushtypes" ) ){
	}
};

class TerrainGeneratorModule : public TypeSystemRef
{
	_QERPluginTable m_plugin;
public:
	typedef _QERPluginTable Type;
	STRING_CONSTANT( Name, "TerrainGenerator" );

	TerrainGeneratorModule(){
		m_plugin.m_pfnQERPlug_Init                = &terrain_generator::init;
		m_plugin.m_pfnQERPlug_GetName             = &terrain_generator::getName;
		m_plugin.m_pfnQERPlug_GetCommandList      = &terrain_generator::getCommandList;
		m_plugin.m_pfnQERPlug_GetCommandTitleList = &terrain_generator::getCommandTitleList;
		m_plugin.m_pfnQERPlug_Dispatch            = &terrain_generator::dispatch;
	}

	_QERPluginTable* getTable(){
		return &m_plugin;
	}
};

typedef SingletonModule<TerrainGeneratorModule, TerrainGeneratorDependencies> SingletonTerrainGeneratorModule;
SingletonTerrainGeneratorModule g_TerrainGeneratorModule;

extern "C" void RADIANT_DLLEXPORT Radiant_RegisterModules( ModuleServer& server ){
	initialiseModule( server );
	g_TerrainGeneratorModule.selfRegister();
}
