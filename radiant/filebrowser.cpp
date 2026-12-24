#include "filebrowser.h"

#include "container/stack.h"
#include "debugging/debugging.h"
#include "generic/callback.h"
#include "gtkutil/toolbar.h"
#include "iarchive.h"
#include "idraw.h"
#include "ifilesystem.h"
#include "mainframe.h"
#include "mapfile.h"
#include "os/path.h"
#include "preferencesystem.h"
#include "renderable.h"
#include "renderer.h"
#include "signal/signal.h"
#include "stream/stringstream.h"
#include "stringio.h"
#include "view.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

template<std::size_t SIZE>
class PreviewTypeIdMap
{
	typedef const char* TypeName;
	typedef TypeName TypeNames[SIZE];
	TypeNames m_typeNames;
	TypeName* m_typeNamesEnd;

public:
	PreviewTypeIdMap() : m_typeNamesEnd( m_typeNames ){
	}
	TypeId getTypeId( const char* name ){
		TypeName* i = std::find_if( m_typeNames, m_typeNamesEnd, [name]( const char* other ){ return string_equal( name, other ); } );
		if ( i == m_typeNamesEnd ) {
			ASSERT_MESSAGE( m_typeNamesEnd != m_typeNames + SIZE, "reached maximum number of type names supported (" << SIZE << ')' );
			*m_typeNamesEnd++ = name;
		}
		return i - m_typeNames;
	}
};

/* specialized copy of class CompiledGraph */
class PreviewGraph final : public scene::Graph, public scene::Instantiable::Observer
{
	typedef std::map<PathConstReference, scene::Instance*> InstanceMap;

	InstanceMap m_instances;
	scene::Path m_rootpath;
	Signal0 m_boundsChanged;
	PreviewTypeIdMap<NODETYPEID_MAX> m_nodeTypeIds;
	PreviewTypeIdMap<INSTANCETYPEID_MAX> m_instanceTypeIds;

	scene::Instantiable::Observer& m_observer;

public:
	PreviewGraph( scene::Instantiable::Observer& observer ) : m_observer( observer ){
	}

	void addSceneChangedCallback( const SignalHandler& handler ) override {
	}
	void sceneChanged() override {
	}

	scene::Node& root() override {
		ASSERT_MESSAGE( !m_rootpath.empty(), "scenegraph root does not exist" );
		return m_rootpath.top();
	}
	void insert_root( scene::Node& root ) override {
		ASSERT_MESSAGE( m_rootpath.empty(), "scenegraph root already exists" );

		root.IncRef();

		Node_traverseSubgraph( root, InstanceSubgraphWalker( this, scene::Path(), 0 ) );

		m_rootpath.push( makeReference( root ) );
	}
	void erase_root() override {
		ASSERT_MESSAGE( !m_rootpath.empty(), "scenegraph root does not exist" );

		scene::Node& root = m_rootpath.top();

		m_rootpath.pop();

		Node_traverseSubgraph( root, UninstanceSubgraphWalker( this, scene::Path() ) );

		root.DecRef();
	}
	class Layer* currentLayer() override {
		return nullptr;
	}
	void boundsChanged() override {
		m_boundsChanged();
	}

	void traverse( const Walker& walker ) override {
		traverse_subgraph( walker, m_instances.begin() );
	}
	void traverse_subgraph( const Walker& walker, const scene::Path& start ) override {
		traverse_subgraph( walker, m_instances.find( PathConstReference( start ) ) );
	}

	scene::Instance* find( const scene::Path& path ) override {
		const InstanceMap::iterator i = m_instances.find( PathConstReference( path ) );
		return i == m_instances.end() ? nullptr : i->second;
	}

	void insert( scene::Instance* instance ) override {
		m_instances.insert( InstanceMap::value_type( PathConstReference( instance->path() ), instance ) );
		m_observer.insert( instance );
	}
	void erase( scene::Instance* instance ) override {
		m_observer.erase( instance );
		m_instances.erase( PathConstReference( instance->path() ) );
	}

	SignalHandlerId addBoundsChangedCallback( const SignalHandler& boundsChanged ) override {
		return m_boundsChanged.connectLast( boundsChanged );
	}
	void removeBoundsChangedCallback( SignalHandlerId id ) override {
		m_boundsChanged.disconnect( id );
	}

	TypeId getNodeTypeId( const char* name ) override {
		return m_nodeTypeIds.getTypeId( name );
	}
	TypeId getInstanceTypeId( const char* name ) override {
		return m_instanceTypeIds.getTypeId( name );
	}

	void clear(){
		DeleteSubgraph( root() );
	}

private:
	void traverse_subgraph( const Walker& walker, InstanceMap::iterator i ){
		Stack<InstanceMap::iterator> stack;
		if ( i != m_instances.end() ) {
			const std::ptrdiff_t startSize = static_cast<std::ptrdiff_t>( ( *i ).first.get().size() );
			const auto relativeDepth = [startSize]( const scene::Path& path ){
				return static_cast<std::ptrdiff_t>( path.size() ) - startSize + 1;
			};
			do
			{
				if ( i != m_instances.end()
				     && static_cast<std::ptrdiff_t>( stack.size() ) < relativeDepth( ( *i ).first.get() ) ) {
					stack.push( i );
					++i;
					if ( !walker.pre( stack.top()->first, *stack.top()->second ) ) {
						while ( i != m_instances.end()
						        && static_cast<std::ptrdiff_t>( stack.size() ) < relativeDepth( ( *i ).first.get() ) )
						{
							++i;
						}
					}
				}
				else
				{
					walker.post( stack.top()->first, *stack.top()->second );
					stack.pop();
				}
			}
			while ( !stack.empty() );
		}
	}
};


void TraversablePreviewNodeSet::notifyInsertAll(){
	if ( m_observer ) {
		for ( auto& node : m_children )
		{
			m_observer->insert( node );
		}
	}
}
void TraversablePreviewNodeSet::notifyEraseAll(){
	if ( m_observer ) {
		for ( auto& node : m_children )
		{
			m_observer->erase( node );
		}
	}
}
void TraversablePreviewNodeSet::attach( Observer* observer ){
	ASSERT_MESSAGE( m_observer == 0, "TraversablePreviewNodeSet::attach: observer cannot be attached" );
	m_observer = observer;
	notifyInsertAll();
}
void TraversablePreviewNodeSet::detach( Observer* observer ){
	ASSERT_MESSAGE( m_observer == observer, "TraversablePreviewNodeSet::detach: observer cannot be detached" );
	notifyEraseAll();
	m_observer = 0;
}
void TraversablePreviewNodeSet::insert( scene::Node& node ){
	ASSERT_MESSAGE( (volatile intptr_t)&node != 0, "TraversablePreviewNodeSet::insert: sanity check failed" );

	ASSERT_MESSAGE( m_children.find( NodeSmartReference( node ) ) == m_children.end(), "TraversablePreviewNodeSet::insert - element already exists" );

	m_children.push_back( NodeSmartReference( node ) );

	if ( m_observer ) {
		m_observer->insert( node );
	}
}
void TraversablePreviewNodeSet::erase( scene::Node& node ){
	ASSERT_MESSAGE( (volatile intptr_t)&node != 0, "TraversablePreviewNodeSet::erase: sanity check failed" );

	ASSERT_MESSAGE( m_children.find( NodeSmartReference( node ) ) != m_children.end(), "TraversablePreviewNodeSet::erase - failed to find element" );

	if ( m_observer ) {
		m_observer->erase( node );
	}

	m_children.erase( NodeSmartReference( node ) );
}
void TraversablePreviewNodeSet::traverse( const Walker& walker ){
	UnsortedNodeSet::iterator i = m_children.begin();
	while ( i != m_children.end() )
	{
		// post-increment the iterator
		Node_traverseSubgraph( *i++, walker );
		// the Walker can safely remove the current node from
		// this container without invalidating the iterator
	}
}


class PreviewMapFile final : public MapFile
{
public:
	void save() override {
	}
	bool saved() const override {
		return true;
	}
	void changed() override {
	}
	void setChangedCallback( const Callback<void()>& changed ) override {
	}
	std::size_t changes() const override {
		return 0;
	}
};

/* specialized copy of class MapRoot, with a dummy MapFile for preview instances */
class PreviewGraphRoot final : public scene::Node::Symbiot, public scene::Instantiable, public scene::Traversable::Observer
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<PreviewGraphRoot, scene::Instantiable>::install( m_casts );
			NodeContainedCast<PreviewGraphRoot, scene::Traversable>::install( m_casts );
			NodeContainedCast<PreviewGraphRoot, TransformNode>::install( m_casts );
			NodeContainedCast<PreviewGraphRoot, MapFile>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	IdentityTransform m_transform;
	TraversablePreviewNodeSet m_traverse;
	InstanceSet m_instances;
	PreviewMapFile m_mapFile;
public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	scene::Traversable& get( NullType<scene::Traversable> ){
		return m_traverse;
	}
	TransformNode& get( NullType<TransformNode> ){
		return m_transform;
	}
	MapFile& get( NullType<MapFile> ){
		return m_mapFile;
	}

	PreviewGraphRoot() : m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
		m_node.m_isRoot = true;

		m_traverse.attach( this );
	}
	~PreviewGraphRoot() = default;
	void release() override {
		m_traverse.detach( this );
		delete this;
	}
	scene::Node& node(){
		return m_node;
	}

	void insert( scene::Node& child ) override {
		m_instances.insert( child );
	}
	void erase( scene::Node& child ) override {
		m_instances.erase( child );
	}

	scene::Instance* create( const scene::Path& path, scene::Instance* parent ) override {
		return new SelectableInstance( path, parent );
	}
	void forEachInstance( const scene::Instantiable::Visitor& visitor ) override {
		m_instances.forEachInstance( visitor );
	}
	void insert( scene::Instantiable::Observer* observer, const scene::Path& path, scene::Instance* instance ) override {
		m_instances.insert( observer, path, instance );
	}
	scene::Instance* erase( scene::Instantiable::Observer* observer, const scene::Path& path ) override {
		return m_instances.erase( observer, path );
	}
};


void FileBrowserFolder::insert( const char* filepath ) const {
	const char* slash = strchr( filepath, '/' );
	if( slash == nullptr ){
		m_files.emplace( filepath );
	}
	else{
		m_folders.emplace( StringRange( filepath, slash ) ).first->insert( slash + 1 );
	}
}

CellPos::CellPos( int width, int cellSize ) :
	m_cellSize( cellSize ), m_fontHeight( GlobalDraw().fontHeight() ),
	m_fontDescent( GlobalDraw().fontDescent() ),
	m_plusWidth( 8 ),
	m_plusHeight( 0 ),
	m_cellsInRow( std::max( 1, ( width - m_plusWidth ) / ( m_cellSize * 2 + m_plusWidth ) ) ){
}


class FileBrowserWidget final : public ViewWidget
{
	FileBrowser& m_browser;
	MousePresses m_mouse;
public:
	FileBrowserWidget( FileBrowser& browser ) : ViewWidget( browser.m_names.view ), m_browser( browser ){
	}
protected:
	int samples() const override {
		return 8;
	}
	void resized( int width, int height ) override {
		m_browser.m_width = width;
		m_browser.m_height = height;
		m_browser.m_originInvalid = true;
		m_browser.setTransforms();
	}
	void paint( gfx::DrawContext& context ) override {
		m_browser.render( context );
	}

	void mousePress( const MouseEvent& event ) override {
		const auto press = m_mouse.press( event );
		if( press == MousePresses::Left2x ){
			mouseDoubleClick();
		}
		else if ( press == MousePresses::Left || press == MousePresses::Right ) {
			m_browser.tracking_MouseDown();
			if ( press == MousePresses::Left ) {
				m_browser.testSelect( event.x(), event.y() );
			}
		}
	}
	void mouseDoubleClick(){
		if ( m_browser.m_currentFolder != nullptr && m_browser.m_currentId >= 0 ) {
			m_browser.insertIntoMap( m_browser.currentFilePath().c_str() );
		}
	}
	void mouseRelease( const MouseEvent& event ) override {
		const auto release = m_mouse.release( event );
		const bool clicked = m_browser.m_move_started && m_browser.m_move_amount < 16; // not after losing the focus
		if ( release == MousePresses::Left || release == MousePresses::Right ) {
			m_browser.tracking_MouseUp();
		}
		if ( release == MousePresses::Left && clicked && m_browser.m_currentFolder != nullptr && m_browser.m_currentId >= 0 ) {
			m_browser.assignToSelected( m_browser.currentFilePath().c_str() );
		}
		else if( release == MousePresses::Right && clicked && m_browser.m_currentFolder != nullptr ){
			m_browser.setTransforms();
			m_browser.queueDraw();
		}
	}
	void wheel( const WheelEvent& event ) override {
		// a whole step for each notch, less for the fractions that trackpads give
		m_browser.setOriginZ( m_browser.m_originZ + int( std::lround( 64 * event.delta() ) ) );
	}
};


FileBrowser::FileBrowser( const Names& names, std::size_t instanceDepth, const char* foldersToLoad )
	: m_names( names ), m_instanceDepth( instanceDepth ), m_prefFoldersToLoad( foldersToLoad ){
}
FileBrowser::~FileBrowser() = default;

void FileBrowser::testSelect( int x, int z ){
	m_currentId = constructCellPos().testSelect( x, z - m_originZ );
	if( m_currentId >= static_cast<int>( m_instances.size() ) )
		m_currentId = -1;
}

void FileBrowser::setOriginZ( int origin ){
	m_originZ = origin;
	m_originInvalid = true;
	validate();
	queueDraw();
}

void FileBrowser::queueDraw() const {
	if ( m_view != nullptr )
		m_view->queueDraw();
}

void FileBrowser::validate(){
	if( m_originInvalid ){
		m_originInvalid = false;
		const int lowest = std::min( m_height - totalHeight(), 0 );
		m_originZ = std::max( lowest, std::min( m_originZ, 0 ) );
	}
}

void FileBrowser::trackingDelta( int x, int y, const MouseEvent& event ){
	m_move_amount += std::abs( x ) + std::abs( y );
	if ( event.pressed( MouseButton::Right ) && y != 0 ) { // scroll view
		const int scale = event.modifiers().testFlag( Modifiers::Shift )? 4 : 1;
		setOriginZ( m_originZ + y * scale );
	}
	else if ( event.pressed( MouseButton::Left ) && ( x != 0 || y != 0 ) && m_currentId >= 0 ) { // rotate selected
		ASSERT_MESSAGE( m_currentId < static_cast<int>( m_instances.size() ), "FileBrowser::m_currentId out of range" );
		scene::Instance& instance = *m_instances[m_currentId];
		if( TransformNode *transformNode = Node_getTransformNode( transformedNode( instance ) ) ){
			Matrix4 rot( g_matrix4_identity );
			matrix4_pivoted_rotate_by_euler_xyz_degrees( rot, Vector3( y, 0, x ) * ( 45.f / m_cellSize ), constructCellPos().getOrigin( m_currentId ) );
			matrix4_premultiply_by_matrix4( const_cast<Matrix4&>( transformNode->localToParent() ), rot );
			transformChanged( instance );
			queueDraw();
		}
	}
}
void FileBrowser::tracking_MouseUp(){
	if( m_move_started ){
		m_move_started = false;
		m_freezePointer.unfreeze_pointer( false );
	}
}
void FileBrowser::tracking_MouseDown(){
	tracking_MouseUp();
	m_move_started = true;
	m_move_amount = 0;
	m_freezePointer.freeze_pointer( static_cast<const ViewWidget*>( m_view.get() ),
		[this]( int x, int y, const MouseEvent& event ){
			trackingDelta( x, y, event );
		},
		[this](){
			tracking_MouseUp();
		} );
}

void FileBrowser::insert( scene::Instance* instance ){
	if( instance->path().size() == m_instanceDepth ){
		m_instances.push_back( instance );
		m_originZ = 0;
		m_originInvalid = true;
	}
}
void FileBrowser::erase( scene::Instance* instance ){ // just invalidate everything (also happens on resource flush and refresh)
	m_instances.clear();
	m_currentFolder = nullptr;
	m_currentId = -1;
	m_originZ = 0;
	m_originInvalid = true;
	queueDraw();
}

CopiedString FileBrowser::currentFilePath() const {
	return CopiedString( StringStream<128>( m_currentFolderPath, std::next( m_currentFolder->m_files.begin(), m_currentId )->c_str() ).c_str() );
}

void FileBrowser::setTransforms(){
	CellPos cellPos = constructCellPos();
	for( scene::Instance* instance : m_instances ){
		if( TransformNode *transformNode = Node_getTransformNode( transformedNode( *instance ) ) ){
			AABB aabb;
			if( getBounds( *instance, aabb ) ){
				const float scale = cellPos.getCellSize() / aabb.extents[ vector3_max_abs_component_index( aabb.extents ) ];
				aabb.extents.z() *= 2; // prioritize Z for orientation
				const Matrix4 rotation = matrix4_rotation_for_euler_xyz_degrees(
				                             vector3_min_abs_component_index( aabb.extents ) == 0? Vector3( 0, 0, -90 )
				                             : vector3_min_abs_component_index( aabb.extents ) == 2? Vector3( 90, 0, 0 )
				                             : g_vector3_identity );
				const_cast<Matrix4&>( transformNode->localToParent() ) =
				        matrix4_multiplied_by_matrix4(
				            matrix4_translation_for_vec3( cellPos.getOrigin() ),
				            matrix4_multiplied_by_matrix4(
				                rotation,
				                matrix4_multiplied_by_matrix4(
				                    matrix4_scale_for_vec3( Vector3( scale, scale, scale ) ),
				                    matrix4_translation_for_vec3( -aabb.origin )
				                )
				            )
				        );
				transformChanged( *instance );
				++cellPos;
			}
			else if( emptyTakesCell() ){
				++cellPos;
			}
		}
	}
}


class PreviewRenderer final : public Renderer
{
	struct state_type
	{
		state_type() :
			m_state( 0 ){
		}
		Shader* m_state;
	};
public:
	PreviewRenderer( RenderStateFlags globalstate ) :
		m_globalstate( globalstate ){
		m_state_stack.push_back( state_type() );
	}

	void SetState( Shader* state, EStyle style ) override {
		ASSERT_NOTNULL( state );
		if ( style == eFullMaterials ) {
			m_state_stack.back().m_state = state;
		}
	}
	EStyle getStyle() const override {
		return eFullMaterials;
	}
	void PushState() override {
		m_state_stack.push_back( m_state_stack.back() );
	}
	void PopState() override {
		ASSERT_MESSAGE( !m_state_stack.empty(), "popping empty stack" );
		m_state_stack.pop_back();
	}
	void Highlight( EHighlightMode mode, bool bEnable = true ) override {
	}
	void addRenderable( const OpenGLRenderable& renderable, const Matrix4& localToWorld ) override {
		m_state_stack.back().m_state->addRenderable( renderable, localToWorld );
	}

	void render( gfx::DrawContext& context, const Matrix4& modelview, const Matrix4& projection ){
		GlobalShaderCache().render( context, m_globalstate, modelview, projection );
	}
private:
	std::vector<state_type> m_state_stack;
	RenderStateFlags m_globalstate;
};

/*
x=0, z<=0
origin -----> +x
      |  --
      | |  |
      |  --
      \/ -z
*/
void FileBrowser::render( gfx::DrawContext& context ){
	validate();

	const int W = m_width;
	const int H = m_height;
	const gfx::Colour background( m_background_color, 0 );
	context.clear( &background, true );

	const unsigned int globalstate = RENDER_DEPTHTEST
	                               | RENDER_COLOURWRITE
	                               | RENDER_DEPTHWRITE
	                               | RENDER_ALPHATEST
	                               | RENDER_BLEND
	                               | RENDER_CULLFACE
	                               | RENDER_COLOURARRAY
	                               | RENDER_FOG
	                               | RENDER_COLOURCHANGE
	                               | RENDER_FILL
	                               | RENDER_LIGHTING
	                               | RENDER_TEXTURE
	                               | RENDER_SMOOTH
	                               | RENDER_SCALED
	                               | RENDER_OFFSETFILL;


	Matrix4 m_projection;

	m_projection[0] = 1.0f / ( W / 2.f );
	m_projection[5] = 1.0f / ( H / 2.f );
	m_projection[10] = 1.0f / ( 9999 );

	m_projection[12] = 0;
	m_projection[13] = 0;
	m_projection[14] = -1;

	m_projection[1] = m_projection[2] = m_projection[3] =
	m_projection[4] = m_projection[6] = m_projection[7] =
	m_projection[8] = m_projection[9] = m_projection[11] = 0;

	m_projection[15] = 1;


	Matrix4 m_modelview;
	// translation
	m_modelview[12] = -W / 2.f;
	m_modelview[13] = H / 2.f - m_originZ;
	m_modelview[14] = 9999;

	// axis base
	//XZ:
	m_modelview[0]  =  1;
	m_modelview[1]  =  0;
	m_modelview[2]  =  0;

	m_modelview[4]  =  0;
	m_modelview[5]  =  0;
	m_modelview[6]  =  1;

	m_modelview[8]  =  0;
	m_modelview[9]  =  1;
	m_modelview[10] =  0;


	m_modelview[3] = m_modelview[7] = m_modelview[11] = 0;
	m_modelview[15] = 1;



	View m_view( true );
	m_view.Construct( m_projection, m_modelview, W, H );


	context.projection = m_projection;
	context.modelview = m_modelview;


	if( m_currentFolder != nullptr ){
		{	// brighter background squares
			context.colour = gfx::Colour( m_background_color + Vector3( .05f ) );

			CellPos cellPos = constructCellPos();
			context.begin( gfx::Primitive::Quads );
			for( std::size_t i = m_currentFolder->m_files.size(); i != 0; --i ){
				const Vector3 origin = cellPos.getOrigin();
				const float minx = origin.x() - cellPos.getCellSize();
				const float maxx = origin.x() + cellPos.getCellSize();
				const float minz = origin.z() - cellPos.getCellSize();
				const float maxz = origin.z() + cellPos.getCellSize();
				context.vertex( minx, 0, maxz );
				context.vertex( minx, 0, minz );
				context.vertex( maxx, 0, minz );
				context.vertex( maxx, 0, maxz );
				++cellPos;
			}
			context.end();
		}

		// one directional light source directly behind the viewer
		context.setLight( vector3_negated( m_view.getViewDir() ), gfx::Colour( .4f, .4f, .4f ), gfx::Colour( .4f, .4f, .4f ) );

		{
			PreviewRenderer renderer( globalstate );

			renderFiles( renderer, m_view );

			renderer.render( context, m_modelview, m_projection );
		}

		{	// render file names
			CellPos cellPos = constructCellPos();
			for( const CopiedString& string : m_currentFolder->m_files ){
				const Vector3 pos = cellPos.getTextPos();
				if( m_view.TestPoint( pos ) ){
					context.drawText( pos, string.c_str() );
				}
				++cellPos;
			}
		}
	}
}

void FileBrowser::showFolder( const std::string& path ){
	const FileBrowserFolder *folder = &m_fs;
	StringOutputStream sstream( 64 );
	for( std::size_t start = 0, end; ( end = path.find( '/', start ) ) != std::string::npos; start = end + 1 ){
		const auto found = folder->m_folders.find( FileBrowserFolder( StringRange( path.c_str() + start, path.c_str() + end ) ) );
		if( found != folder->m_folders.end() ){ // ok to not find, while loading root
			folder = &( *found );
			sstream << found->m_folderName << '/';
		}
	}

	m_graph->clear(); // this goes 1st: resets m_currentFolder

	m_currentFolder = folder;
	m_currentFolderPath = sstream;
	m_currentId = -1;

	{
		ScopeDisableScreenUpdates disableScreenUpdates( m_currentFolderPath.c_str(), m_names.loading );

		for( const CopiedString& filename : m_currentFolder->m_files ){
			sstream( m_currentFolderPath, filename );
			NodeSmartReference node( loadFile( sstream ) );
			Node_getTraversable( m_graph->root() )->insert( node );
		}
		setTransforms();
	}

	queueDraw();
}


typedef std::map<CopiedString, std::size_t> FoldersMap;

// parse string of format *pathToLoad/depth*path2ToLoad/depth*
// */depth* for root path
static FoldersMap foldersToLoad_parse( const char* pathsString, const char* defaultFolder ){
	FoldersMap foldersMap;
	const auto str = StringStream<128>( PathCleaned( pathsString ) );

	const char* start = str.c_str();
	while( true ){
		while( *start == '*' )
			++start;
		const char* end = start;
		while( *end && *end != '*' )
			++end;
		if( start == end )
			break;
		const char* slash = nullptr;
		for( const char* s = start; s != end; ++s )
			if( *s == '/' )
				slash = s;
		if( slash != nullptr && end - slash > 1 ){
			std::size_t depth;
			Size_importString( depth, CopiedString( StringRange( slash + 1, end ) ).c_str() );
			StringRange folder( start, ( start == slash )? slash : slash + 1 );
			foldersMap.emplace( folder, depth );
		}
		start = end;
	}

	if( foldersMap.empty() )
		foldersMap.emplace( defaultFolder, 99 );
	return foldersMap;
}

class FilePaths_ArchiveVisitor : public Archive::Visitor
{
	const std::set<CopiedString, StringLessNoCase>& m_extensions;
	FileBrowserFolder& m_fs;
public:
	const FoldersMap& m_foldersMap;
	FilePaths_ArchiveVisitor( const std::set<CopiedString, StringLessNoCase>& extensions, FileBrowserFolder& fs, const FoldersMap& foldersMap )
		: m_extensions( extensions ), m_fs( fs ), m_foldersMap( foldersMap ){
	}
	void visit( const char* name ) override {
		if( m_extensions.contains( path_get_extension( name ) ) ){
			m_fs.insert( name );
		}
	}
};

void FilePaths_addFromArchive( FilePaths_ArchiveVisitor& visitor, const char *archiveName ){
	Archive *archive = GlobalFileSystem().getArchive( archiveName, false );
	if ( archive != nullptr ) {
		for( const auto& folder : visitor.m_foldersMap ){
			archive->forEachFile( Archive::VisitorFunc( visitor, Archive::eFiles, folder.second ), folder.first.c_str() );
		}
	}
}
typedef ReferenceCaller<FilePaths_ArchiveVisitor, void(const char*), FilePaths_addFromArchive> FilePaths_addFromArchiveCaller;

static DirectoryTree::Node constructTreeNode( const FileBrowserFolder& folder, const std::string& parentPath ){
	DirectoryTree::Node node{ folder.m_folderName.c_str(), parentPath + folder.m_folderName.c_str() + '/' };
	for( const FileBrowserFolder& child : folder.m_folders )
		node.children.push_back( constructTreeNode( child, node.path ) ); //recursion
	return node;
}

void FileBrowser::constructTree(){
	if( m_view == nullptr )
		return;

	m_graph->clear();
	m_currentFolder = nullptr;
	m_currentFolderPath = "";
	m_currentId = -1;
	m_fs.m_folders.clear();
	m_fs.m_files.clear();
	queueDraw();

	const auto extensions = fileExtensions();
	const FoldersMap foldersMap = foldersToLoad_parse( m_prefFoldersToLoad.c_str(), m_names.defaultFolder );
	FilePaths_ArchiveVisitor visitor( extensions, m_fs, foldersMap );
	GlobalFileSystem().forEachArchive( FilePaths_addFromArchiveCaller( visitor ), false, false );

	std::vector<DirectoryTree::Node> nodes;
	if( !m_fs.m_files.empty() ) // files in the root: add blank item for access
		nodes.push_back( { "", "/" } );
	for( const FileBrowserFolder& folder : m_fs.m_folders )
		nodes.push_back( constructTreeNode( folder, "" ) );
	m_treeView.set( std::move( nodes ) );
}


/// \brief For scripts: the files can be found by their path.
void FileBrowser::reportShown( ui::Ui& ui, const ui::Rect& rect ) const {
	if( m_currentFolder == nullptr )
		return;
	CellPos cellPos = constructCellPos();
	for( const CopiedString& file : m_currentFolder->m_files ){
		const int size = cellPos.getCellSize();
		const int x = rect.x + cellPos.getOrigin().x() - size;
		const int y = rect.y + m_originZ - cellPos.getOrigin().z() - size;
		const int top = std::max( rect.y, y );
		const int bottom = std::min( rect.y + rect.h, y + size * 2 );
		if( top < bottom )
			ui.onShown( StringStream( m_currentFolderPath, file ).c_str(), { x, top, size * 2, bottom - top } );
		++cellPos;
	}
}

void FileBrowser::build( ui::Ui& ui, const ui::Rect& rect ){
	// the left side keeps its width when the panel is resized
	const float pixel = shell::globalShell().scale();
	const int size = std::max( 1, rect.w - ui.px( 5 ) );
	const float ratio = m_treeWidth * pixel / size;
	float newRatio = ratio;
	ui::Split split = ui::splitter( ui, "!split", rect, true, newRatio );
	if( newRatio != ratio )
		m_treeWidth = int( std::lround( newRatio * size / pixel ) );

	// not a ToolBar, as these are listed in the menu of the main window's toolbars
	const ui::Rect toolbar = ui::cutTop( split.first, ToolBar_size( ui ) );
	ui.drawRect( toolbar, ui.theme().panel );
	mu_layout_set_next( &ui.mu(), { toolbar.x + ui.px( 1 ), toolbar.y + ui.px( 1 ), ui.px( 26 ), ui.px( 26 ) }, 0 );
	if( ui::iconButton( ui, "refresh_modelstree.png", m_names.refreshTooltip ) )
		ui.post( [this]{ constructTree(); } );

	if( std::string path = m_treeView.build( ui, "!directories", split.first ); !path.empty() )
		ui.post( [this, path = std::move( path )]{ showFolder( path ); } );

	validate();
	const ui::Rect bar = ui::cutRight( split.second, ScrollBar_size( ui ) );
	int value = -m_originZ;
	if( ScrollBar_build( ui, "!scrollbar", bar, value, totalHeight(), m_height ) )
		setOriginZ( -value );
	m_view->build( ui, split.second );
	if( ui.onShown )
		reportShown( ui, split.second );
}


scene::Graph& FileBrowser::graph() const {
	return *m_graph;
}

Panel* FileBrowser::constructWindow(){
	m_view = std::make_unique<FileBrowserWidget>( *this );
	constructTree();
	return this;
}

void FileBrowser::destroyWindow(){
	m_view.reset();
}

void FileBrowser::flushReferences(){
	m_graph->clear();
	queueDraw();
}

void FileBrowser::setBackgroundColour( const Vector3& colour ){
	m_background_color = colour;
	queueDraw();
}

void FileBrowser::cellSizeImport( int value ){
	if( m_cellSize != value ){
		m_cellSize = value;
		setTransforms();
		m_originInvalid = true;
		queueDraw();
	}
}

void FileBrowser::foldersToLoadImport( const char* value ){
	if( m_prefFoldersToLoad != value ){
		m_prefFoldersToLoad = value;
		constructTree();
	}
}

void FileBrowser::constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( m_names.page, m_names.pageTitle ) );

	page.appendSpinner( m_names.cellSizeLabel, 16, 8192,
	                    MemberCaller<FileBrowser, void(int), &FileBrowser::cellSizeImport>( *this ),
	                    IntExportCaller( m_cellSize ) );
	page.appendEntry( "List of *folderToLoad/depth*",
	                  MemberCaller<FileBrowser, void(const char*), &FileBrowser::foldersToLoadImport>( *this ),
	                  StringExportCaller( m_prefFoldersToLoad ) );
}

void FileBrowser::construct(){
	PreferenceSystem& preferences = GlobalPreferenceSystem();
	preferences.registerPreference( m_names.foldersSetting, CopiedStringImportStringCaller( m_prefFoldersToLoad ), CopiedStringExportStringCaller( m_prefFoldersToLoad ) );
	preferences.registerPreference( m_names.cellSizeSetting, IntImportStringCaller( m_cellSize ), IntExportStringCaller( m_cellSize ) );
	preferences.registerPreference( m_names.treeWidthSetting, IntImportStringCaller( m_treeWidth ), IntExportStringCaller( m_treeWidth ) );
	preferences.registerPreference( m_names.backgroundSetting, Vector3ImportStringCaller( m_background_color ), Vector3ExportStringCaller( m_background_color ) );

	PreferencesDialog_addSettingsPage( MemberCaller<FileBrowser, void(PreferenceGroup&), &FileBrowser::constructPage>( *this ) );

	m_graph = std::make_unique<PreviewGraph>( *this );
	m_graph->insert_root( ( new PreviewGraphRoot )->node() );
}

void FileBrowser::destroy(){
	m_graph->erase_root();
	m_graph.reset();
}
