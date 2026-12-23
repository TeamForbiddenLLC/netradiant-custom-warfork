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

#include "prefabwindow.h"

#include <set>
#include <deque>
#include <vector>
#include <algorithm>
#include <cstring>

#include "ifiletypes.h"
#include "ifilesystem.h"
#include "iarchive.h"
#include "igl.h"
#include "irender.h"
#include "renderable.h"
#include "renderer.h"
#include "view.h"
#include "ientity.h"
#include "iundo.h"
#include "iprefab.h"
#include "mapfile.h"
#include "os/path.h"
#include "math/vector.h"
#include "math/matrix.h"
#include "math/aabb.h"
#include "string/string.h"
#include "stringio.h"
#include "stream/stringstream.h"
#include "generic/callback.h"
#include "signal/signal.h"
#include "container/stack.h"

#include "gtkutil/glwidget.h"
#include "gtkutil/toolbar.h"
#include "gtkutil/cursor.h"
#include "gtkutil/fbo.h"
#include "gtkutil/mousepresses.h"
#include "gtkutil/guisettings.h"
#include "gtkutil/widget.h"

#include <QWidget>
#include <QToolBar>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QSplitter>
#include <QTreeView>
#include <QHeaderView>
#include <QStandardItemModel>
#include <QScrollBar>
#include <QOpenGLWidget>

#include "mainframe.h"
#include "camwindow.h"
#include "grid.h"
#include "instancelib.h"
#include "traverselib.h"
#include "selectionlib.h"
#include "scenelib.h"
#include "transformlib.h"
#include "map.h"
#include "brush.h"
#include "patch.h"
#include "preferencesystem.h"
#include "preferences.h"

template<std::size_t SIZE>
class PrefabTypeIdMap
{
	typedef const char* TypeName;
	typedef TypeName TypeNames[SIZE];
	TypeNames m_typeNames;
	TypeName* m_typeNamesEnd;

public:
	PrefabTypeIdMap() : m_typeNamesEnd( m_typeNames ){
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
class PrefabPreviewGraph final : public scene::Graph, public scene::Instantiable::Observer
{
	typedef std::map<PathConstReference, scene::Instance*> InstanceMap;

	InstanceMap m_instances;
	scene::Path m_rootpath;
	scene::Instantiable::Observer& m_observer;
	Signal0 m_boundsChanged;
	PrefabTypeIdMap<NODETYPEID_MAX> m_nodeTypeIds;
	PrefabTypeIdMap<INSTANCETYPEID_MAX> m_instanceTypeIds;

public:

	PrefabPreviewGraph( scene::Instantiable::Observer& observer ) : m_observer( observer ){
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
	Layer* currentLayer() override {
		return nullptr;
	}
	void boundsChanged() override {
		m_boundsChanged();
	}

	void traverse( const Walker& walker ) override {
		traverse_subgraph( walker, m_instances.begin() );
	}

	void traverse_subgraph( const Walker& walker, const scene::Path& start ) override {
		if ( !m_instances.empty() ) {
			InstanceMap::iterator i = m_instances.find( PathConstReference( start ) );
			if ( i != m_instances.end() ) {
				traverse_subgraph( walker, i );
			}
		}
	}

	scene::Instance* find( const scene::Path& path ) override {
		InstanceMap::iterator i = m_instances.find( PathConstReference( path ) );
		if ( i == m_instances.end() ) {
			return 0;
		}
		return ( *i ).second;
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


/* specialized copy of class TraversableNodeSet (no undo tracking) */
class TraversablePrefabNodeSet : public scene::Traversable
{
	UnsortedNodeSet m_children;
	Observer* m_observer;

	void copy( const TraversablePrefabNodeSet& other ){
		m_children = other.m_children;
	}
	void notifyInsertAll(){
		if ( m_observer ) {
			for ( auto& node : m_children )
			{
				m_observer->insert( node );
			}
		}
	}
	void notifyEraseAll(){
		if ( m_observer ) {
			for ( auto& node : m_children )
			{
				m_observer->erase( node );
			}
		}
	}
public:
	TraversablePrefabNodeSet()
		: m_observer( 0 ){
	}
	TraversablePrefabNodeSet( const TraversablePrefabNodeSet& other )
		: scene::Traversable( other ), m_observer( 0 ){
		copy( other );
		notifyInsertAll();
	}
	~TraversablePrefabNodeSet(){
		notifyEraseAll();
	}
	TraversablePrefabNodeSet& operator=( const TraversablePrefabNodeSet& other ){
		if ( m_observer ) {
			nodeset_diff( m_children, other.m_children, m_observer );
		}
		copy( other );
		return *this;
	}
	void swap( TraversablePrefabNodeSet& other ){
		std::swap( m_children, other.m_children );
		std::swap( m_observer, other.m_observer );
	}

	void attach( Observer* observer ){
		ASSERT_MESSAGE( m_observer == 0, "TraversablePrefabNodeSet::attach: observer cannot be attached" );
		m_observer = observer;
		notifyInsertAll();
	}
	void detach( Observer* observer ){
		ASSERT_MESSAGE( m_observer == observer, "TraversablePrefabNodeSet::detach: observer cannot be detached" );
		notifyEraseAll();
		m_observer = 0;
	}
	void insert( scene::Node& node ) override {
		ASSERT_MESSAGE( (intptr_t)&node != 0, "TraversablePrefabNodeSet::insert: sanity check failed" );

		ASSERT_MESSAGE( m_children.find( NodeSmartReference( node ) ) == m_children.end(), "TraversablePrefabNodeSet::insert - element already exists" );

		m_children.push_back( NodeSmartReference( node ) );

		if ( m_observer ) {
			m_observer->insert( node );
		}
	}
	void erase( scene::Node& node ) override {
		ASSERT_MESSAGE( (intptr_t)&node != 0, "TraversablePrefabNodeSet::erase: sanity check failed" );

		ASSERT_MESSAGE( m_children.find( NodeSmartReference( node ) ) != m_children.end(), "TraversablePrefabNodeSet::erase - failed to find element" );

		if ( m_observer ) {
			m_observer->erase( node );
		}

		m_children.erase( NodeSmartReference( node ) );
	}
	void traverse( const Walker& walker ) override {
		UnsortedNodeSet::iterator i = m_children.begin();
		while ( i != m_children.end() )
		{
			Node_traverseSubgraph( *i++, walker );
		}
	}
	bool empty() const override {
		return m_children.empty();
	}
};

class PrefabPreviewMapFile final : public MapFile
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
class PrefabPreviewGraphRoot final :
	public scene::Node::Symbiot,
	public scene::Instantiable,
	public scene::Traversable::Observer
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<PrefabPreviewGraphRoot, scene::Instantiable>::install( m_casts );
			NodeContainedCast<PrefabPreviewGraphRoot, scene::Traversable>::install( m_casts );
			NodeContainedCast<PrefabPreviewGraphRoot, TransformNode>::install( m_casts );
			NodeContainedCast<PrefabPreviewGraphRoot, MapFile>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	IdentityTransform m_transform;
	TraversablePrefabNodeSet m_traverse;
	InstanceSet m_instances;
	PrefabPreviewMapFile m_mapFile;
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

	PrefabPreviewGraphRoot() : m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
		m_node.m_isRoot = true;

		m_traverse.attach( this );
	}
	~PrefabPreviewGraphRoot() = default;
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

/* wrapper node holding one loaded prefab fragment */
class PrefabPreviewNode final :
	public scene::Node::Symbiot,
	public scene::Instantiable,
	public scene::Traversable::Observer
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<PrefabPreviewNode, scene::Instantiable>::install( m_casts );
			NodeContainedCast<PrefabPreviewNode, scene::Traversable>::install( m_casts );
			NodeContainedCast<PrefabPreviewNode, TransformNode>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	InstanceSet m_instances;
	TraversablePrefabNodeSet m_traverse;
	MatrixTransform m_transform;

	void construct(){
		m_traverse.attach( this );
	}
	void destroy(){
		m_traverse.detach( this );
	}

public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	scene::Traversable& get( NullType<scene::Traversable> ){
		return m_traverse;
	}
	TransformNode& get( NullType<TransformNode> ){
		return m_transform;
	}

	PrefabPreviewNode() :
		m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
		construct();
	}
	~PrefabPreviewNode(){
		destroy();
	}

	void release() override {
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

class PrefabFS
{
public:
	const CopiedString m_folderName;
	PrefabFS() = default;
	PrefabFS( const StringRange range ) : m_folderName( range ){
	}
	bool operator<( const PrefabFS& other ) const {
		return string_less( m_folderName.c_str(), other.m_folderName.c_str() );
	}
	mutable std::set<PrefabFS> m_folders;
	mutable std::set<CopiedString> m_files;
	void insert( const char* filepath ) const {
		const char* slash = strchr( filepath, '/' );
		if( slash == nullptr ){
			m_files.emplace( filepath );
		}
		else{
			m_folders.emplace( StringRange( filepath, slash ) ).first->insert( slash + 1 );
		}
	}
};

class PrefabCellPos
{
	const int m_cellSize; //half size of prefab square (radius)
	const int m_fontHeight;
	const int m_fontDescent;
	const int m_plusWidth; //pre offset on the left
	const int m_plusHeight; //above text
	const int m_cellsInRow;

	int m_index = 0;
public:
	PrefabCellPos( int width, int cellSize, int fontHeight ) :
		m_cellSize( cellSize ), m_fontHeight( fontHeight ),
		m_fontDescent( GlobalOpenGL().m_font->getPixelDescent() ),
		m_plusWidth( 8 ),
		m_plusHeight( 0 ),
		m_cellsInRow( std::max( 1, ( width - m_plusWidth ) / ( m_cellSize * 2 + m_plusWidth ) ) ){
	}
	void operator++(){
		++m_index;
	}
	Vector3 getOrigin( int index ) const {
		const int x = ( index % m_cellsInRow ) * m_cellSize * 2 + m_cellSize + ( index % m_cellsInRow + 1 ) * m_plusWidth;
		const int z = ( index / m_cellsInRow ) * m_cellSize * 2 + m_cellSize + ( index / m_cellsInRow + 1 ) * ( m_fontHeight + m_plusHeight );
		return Vector3( x, 0, -z );
	}
	Vector3 getOrigin() const {
		return getOrigin( m_index );
	}
	Vector3 getTextPos( int index ) const {
		const int x = ( index % m_cellsInRow ) * m_cellSize * 2 + ( index % m_cellsInRow + 1 ) * m_plusWidth;
		const int z = ( index / m_cellsInRow ) * m_cellSize * 2 + ( index / m_cellsInRow + 1 ) * ( m_fontHeight + m_plusHeight ) - 1 + m_fontDescent;
		return Vector3( x, 0, -z );
	}
	Vector3 getTextPos() const {
		return getTextPos( m_index );
	}
	int getCellSize() const {
		return m_cellSize;
	}
	int totalHeight( int height, int cellCount ) const {
		return std::max( height, ( ( cellCount - 1 ) / m_cellsInRow + 1 ) * ( m_cellSize * 2 + m_fontHeight + m_plusHeight ) + m_fontHeight );
	}
	int testSelect( int x, int z ) const {
		return std::min( m_cellsInRow - 1, ( x / ( m_cellSize * 2 + m_plusWidth ) ) ) + ( m_cellsInRow * ( z / ( m_cellSize * 2 + m_fontHeight + m_plusHeight ) ) );
	}
};

static void prefabTransformChangedLocal( scene::Instance& wrapperInstance );
static void PrefabGraph_clear();

class PrefabBrowser final : public scene::Instantiable::Observer
{
	// track wrapper instances in the order of insertion
	std::vector<scene::Instance*> m_prefabInstances;
public:
	PrefabFS m_prefabFS;
	CopiedString m_prefFoldersToLoad = "*prefabs/99*";
	PrefabBrowser() : m_scrollAdjustment( [this]( int value ){
		setOriginZ( -value );
	} )
	{}
	~PrefabBrowser() = default;

	const int m_MSAA = 8;
	Vector3 m_background_color = Vector3( .25f );

	QWidget* m_parent = nullptr;
	QOpenGLWidget* m_gl_widget = nullptr;
	QScrollBar* m_gl_scroll = nullptr;
	QTreeView* m_treeView = nullptr;

	int m_width;
	int m_height;

	int m_originZ = 0; // <= 0
	DeferredAdjustment m_scrollAdjustment;

	int m_cellSize = 80;

	CopiedString m_currentFolderPath;
	const PrefabFS* m_currentFolder = nullptr;
	int m_currentPrefabId = -1;

	PrefabCellPos constructCellPos() const {
		return PrefabCellPos( m_width, m_cellSize, GlobalOpenGL().m_font->getPixelHeight() );
	}
	void testSelect( int x, int z ){
		m_currentPrefabId = constructCellPos().testSelect( x, z - m_originZ );
		if( m_currentPrefabId >= static_cast<int>( m_prefabInstances.size() ) )
			m_currentPrefabId = -1;
	}
private:
	int totalHeight() const {
		return constructCellPos().totalHeight( m_height, m_prefabInstances.size() );
	}
	void updateScroll() const {
		m_gl_scroll->setMinimum( 0 );
		m_gl_scroll->setMaximum( totalHeight() - m_height );
		m_gl_scroll->setValue( -m_originZ );
		m_gl_scroll->setPageStep( m_height );
		m_gl_scroll->setSingleStep( 20 );
	}
public:
	void setOriginZ( int origin ){
		m_originZ = origin;
		m_originInvalid = true;
		validate();
		queueDraw();
	}
	void queueDraw() const {
		if ( m_gl_widget != nullptr )
			widget_queue_draw( *m_gl_widget );
	}
	bool m_originInvalid = true;
	void validate(){
		if( m_originInvalid ){
			m_originInvalid = false;
			const int lowest = std::min( m_height - totalHeight(), 0 );
			m_originZ = std::max( lowest, std::min( m_originZ, 0 ) );
			updateScroll();
		}
	}

private:
	void trackingDelta( int x, int y, const QMouseEvent *event ){
		m_move_amount += std::abs( x ) + std::abs( y );
		if ( event->buttons() & Qt::MouseButton::RightButton && y != 0 ) { // scroll view
			const int scale = event->modifiers().testFlag( Qt::KeyboardModifier::ShiftModifier )? 4 : 1;
			setOriginZ( m_originZ + y * scale );
		}
		else if ( event->buttons() & Qt::MouseButton::LeftButton && ( x != 0 || y != 0 ) && m_currentPrefabId >= 0 ) { // rotate selected preview
			ASSERT_MESSAGE( m_currentPrefabId < static_cast<int>( m_prefabInstances.size() ), "prefabBrowser.m_currentPrefabId out of range" );
			scene::Instance *instance = m_prefabInstances[m_currentPrefabId];
			if( TransformNode *transformNode = Node_getTransformNode( instance->path().top().get() ) ){
				Matrix4 rot( g_matrix4_identity );
				matrix4_pivoted_rotate_by_euler_xyz_degrees( rot, Vector3( y, 0, x ) * ( 45.f / m_cellSize ), constructCellPos().getOrigin( m_currentPrefabId ) );
				matrix4_premultiply_by_matrix4( const_cast<Matrix4&>( transformNode->localToParent() ), rot );
				prefabTransformChangedLocal( *instance );
				queueDraw();
			}
		}
	}
	FreezePointer m_freezePointer;
	bool m_move_started = false;
public:
	int m_move_amount;
	void tracking_MouseUp(){
		if( m_move_started ){
			m_move_started = false;
			m_freezePointer.unfreeze_pointer( false );
		}
	}
	void tracking_MouseDown(){
		tracking_MouseUp();
		m_move_started = true;
		m_move_amount = 0;
		m_freezePointer.freeze_pointer( m_gl_widget,
			[this]( int x, int y, const QMouseEvent *event ){
				trackingDelta( x, y, event );
			},
			[this](){
				tracking_MouseUp();
			} );
	}

	void insert( scene::Instance* instance ) override {
		if( instance->path().size() == 2 ){
			m_prefabInstances.push_back( instance );
			m_originZ = 0;
			m_originInvalid = true;
		}
	}
	void erase( scene::Instance* instance ) override {
		m_prefabInstances.clear();
		m_currentFolder = nullptr;
		m_currentPrefabId = -1;
		m_originZ = 0;
		m_originInvalid = true;
	}
	template<typename Functor>
	void forEachPrefabInstance( const Functor& functor ) const {
		for( scene::Instance* instance : m_prefabInstances )
			functor( instance );
	}
};

PrefabBrowser g_PrefabBrowser;
PrefabPreviewGraph* g_prefabPreviewGraph = nullptr;

class PrefabTransformChangedLocalWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		instance.transformChangedLocal();
		return true;
	}
};

static void prefabTransformChangedLocal( scene::Instance& wrapperInstance ){
	PrefabTransformChangedLocalWalker walker;
	g_prefabPreviewGraph->traverse_subgraph( walker, wrapperInstance.path() );
}

class PrefabGeometryBoundsWalker final : public scene::Graph::Walker
{
public:
	mutable AABB m_aabb;
	mutable bool m_has = false;
	mutable int m_miscModelDepth = 0;

	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( Entity* entity = Node_getEntity( node ) ){
			if( string_equal( entity->getClassName(), "misc_model" ) )
				++m_miscModelDepth;
			return true;
		}
		const bool geometry = Instance_getBrush( instance ) != 0
			|| Instance_getPatch( instance ) != 0
			|| ( m_miscModelDepth > 0 && Instance_getRenderable( instance ) != 0 );
		if( geometry ){
			if( const Bounded* bounded = Instance_getBounded( instance ) ){
				const AABB aabb = aabb_for_oriented_aabb_safe( bounded->localAABB(), instance.localToWorld() );
				if( aabb_valid( aabb ) ){
					if( m_has )
						aabb_extend_by_aabb_safe( m_aabb, aabb );
					else
					{
						m_aabb = aabb;
						m_has = true;
					}
				}
			}
		}
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if( Entity* entity = Node_getEntity( path.top().get() ) ){
			if( string_equal( entity->getClassName(), "misc_model" ) )
				--m_miscModelDepth;
		}
	}
};

class prefabs_set_transforms
{
	mutable PrefabCellPos m_cellPos = g_PrefabBrowser.constructCellPos();
public:
	void operator()( scene::Instance* instance ) const {
		if( TransformNode *transformNode = Node_getTransformNode( instance->path().top().get() ) ){
			const_cast<Matrix4&>( transformNode->localToParent() ) = g_matrix4_identity;
			prefabTransformChangedLocal( *instance );

			PrefabGeometryBoundsWalker bounds;
			g_prefabPreviewGraph->traverse_subgraph( bounds, instance->path() );
			if( bounds.m_has ){
				const AABB& aabb = bounds.m_aabb;
				const float maxExtent = std::max( aabb.extents[0], std::max( aabb.extents[1], aabb.extents[2] ) );
				if( maxExtent > 0.0001f ){
					const float scale = static_cast<float>( m_cellPos.getCellSize() ) / maxExtent;
					AABB oriented = aabb;
					oriented.extents.z() *= 2; // prioritize Z for orientation
					const std::size_t minAxis = vector3_min_abs_component_index( oriented.extents );
					const Matrix4 rotation = matrix4_rotation_for_euler_xyz_degrees(
						minAxis == 0 ? Vector3( 0, 0, -90 )
						: minAxis == 2 ? Vector3( 90, 0, 0 )
						: g_vector3_identity );
					const_cast<Matrix4&>( transformNode->localToParent() ) =
						matrix4_multiplied_by_matrix4(
							matrix4_translation_for_vec3( m_cellPos.getOrigin() ),
							matrix4_multiplied_by_matrix4(
								rotation,
								matrix4_multiplied_by_matrix4(
									matrix4_scale_for_vec3( Vector3( scale, scale, scale ) ),
									matrix4_translation_for_vec3( -aabb.origin ) ) ) );
					prefabTransformChangedLocal( *instance );
				}
			}
		}
		++m_cellPos;
	}
};

class PrefabRenderer final : public Renderer
{
	struct state_type
	{
		state_type() :
			m_state( 0 ){
		}
		Shader* m_state;
	};
public:
	PrefabRenderer( RenderStateFlags globalstate ) :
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

	void render( const Matrix4& modelview, const Matrix4& projection ){
		GlobalShaderCache().render( m_globalstate, modelview, projection );
	}
private:
	std::vector<state_type> m_state_stack;
	RenderStateFlags m_globalstate;
};

class PrefabGeometryRenderWalker final : public scene::Graph::Walker
{
	Renderer& m_renderer;
	const VolumeTest& m_view;
public:
	mutable int m_miscModelDepth = 0;
	PrefabGeometryRenderWalker( Renderer& renderer, const VolumeTest& view ) : m_renderer( renderer ), m_view( view ){
	}

	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		scene::Node& node = path.top().get();
		if( Entity* entity = Node_getEntity( node ) ){
			if( string_equal( entity->getClassName(), "misc_model" ) )
				++m_miscModelDepth;
			return true;
		}
		const bool geometry = Instance_getBrush( instance ) != 0
			|| Instance_getPatch( instance ) != 0
			|| ( m_miscModelDepth > 0 && Instance_getRenderable( instance ) != 0 );
		if( geometry ){
			if( Renderable* renderable = Instance_getRenderable( instance ) )
				renderable->renderSolid( m_renderer, m_view );
		}
		return true;
	}
	void post( const scene::Path& path, scene::Instance& instance ) const override {
		if( Entity* entity = Node_getEntity( path.top().get() ) ){
			if( string_equal( entity->getClassName(), "misc_model" ) )
				--m_miscModelDepth;
		}
	}
};

void PrefabBrowser_render(){
	g_PrefabBrowser.validate();

	const int W = g_PrefabBrowser.m_width;
	const int H = g_PrefabBrowser.m_height;
	gl().glViewport( 0, 0, W, H );

	gl().glDepthMask( GL_TRUE );
	gl().glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );

	gl().glClearColor( g_PrefabBrowser.m_background_color[0],
	                   g_PrefabBrowser.m_background_color[1],
	                   g_PrefabBrowser.m_background_color[2], 0 );
	gl().glClear( GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT );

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
	m_modelview[13] = H / 2.f - g_PrefabBrowser.m_originZ;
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

	gl().glMatrixMode( GL_PROJECTION );
	gl().glLoadMatrixf( reinterpret_cast<const float*>( &m_projection ) );

	gl().glMatrixMode( GL_MODELVIEW );
	gl().glLoadMatrixf( reinterpret_cast<const float*>( &m_modelview ) );

	if( g_PrefabBrowser.m_currentFolder != nullptr ){
		{	// prepare for 2d stuff
			gl().glDisable( GL_BLEND );

			gl().glClientActiveTexture( GL_TEXTURE0 );
			gl().glActiveTexture( GL_TEXTURE0 );

			gl().glDisableClientState( GL_TEXTURE_COORD_ARRAY );
			gl().glDisableClientState( GL_NORMAL_ARRAY );
			gl().glDisableClientState( GL_COLOR_ARRAY );

			gl().glDisable( GL_TEXTURE_2D );
			gl().glDisable( GL_LIGHTING );
			gl().glDisable( GL_COLOR_MATERIAL );
			gl().glDisable( GL_DEPTH_TEST );
		}

		{	// brighter background squares
			gl().glColor4f( g_PrefabBrowser.m_background_color[0] + .05f,
			                g_PrefabBrowser.m_background_color[1] + .05f,
			                g_PrefabBrowser.m_background_color[2] + .05f, 1.f );
			gl().glDepthMask( GL_FALSE );
			gl().glPolygonMode( GL_FRONT_AND_BACK, GL_FILL );
			gl().glDisable( GL_CULL_FACE );

			PrefabCellPos cellPos = g_PrefabBrowser.constructCellPos();
			gl().glBegin( GL_QUADS );
			for( std::size_t i = g_PrefabBrowser.m_currentFolder->m_files.size(); i != 0; --i ){
				const Vector3 origin = cellPos.getOrigin();
				const float minx = origin.x() - cellPos.getCellSize();
				const float maxx = origin.x() + cellPos.getCellSize();
				const float minz = origin.z() - cellPos.getCellSize();
				const float maxz = origin.z() + cellPos.getCellSize();
				gl().glVertex3f( minx, 0, maxz );
				gl().glVertex3f( minx, 0, minz );
				gl().glVertex3f( maxx, 0, minz );
				gl().glVertex3f( maxx, 0, maxz );
				++cellPos;
			}
			gl().glEnd();
		}

		// one directional light source directly behind the viewer
		{
			GLfloat inverse_cam_dir[4], ambient[4], diffuse[4];

			ambient[0] = ambient[1] = ambient[2] = 0.4f;
			ambient[3] = 1;
			diffuse[0] = diffuse[1] = diffuse[2] = 0.4f;
			diffuse[3] = 1;

			inverse_cam_dir[0] = -m_view.getViewDir()[0];
			inverse_cam_dir[1] = -m_view.getViewDir()[1];
			inverse_cam_dir[2] = -m_view.getViewDir()[2];
			inverse_cam_dir[3] = 0;

			gl().glLightfv( GL_LIGHT0, GL_POSITION, inverse_cam_dir );

			gl().glLightfv( GL_LIGHT0, GL_AMBIENT, ambient );
			gl().glLightfv( GL_LIGHT0, GL_DIFFUSE, diffuse );

			gl().glEnable( GL_LIGHT0 );
		}

		{
			PrefabRenderer renderer( globalstate );

			if( g_prefabPreviewGraph != nullptr ){
				PrefabGeometryRenderWalker walker( renderer, m_view );
				g_prefabPreviewGraph->traverse( walker );
			}

			renderer.render( m_modelview, m_projection );
		}

		{	// prepare for 2d stuff
			gl().glColor4f( 1, 1, 1, 1 );
			gl().glDisable( GL_BLEND );

			gl().glClientActiveTexture( GL_TEXTURE0 );
			gl().glActiveTexture( GL_TEXTURE0 );

			gl().glDisableClientState( GL_TEXTURE_COORD_ARRAY );
			gl().glDisableClientState( GL_NORMAL_ARRAY );
			gl().glDisableClientState( GL_COLOR_ARRAY );

			gl().glDisable( GL_TEXTURE_2D );
			gl().glDisable( GL_LIGHTING );
			gl().glDisable( GL_COLOR_MATERIAL );
			gl().glDisable( GL_DEPTH_TEST );
			gl().glLineWidth( 1 );
		}
		{	// render prefab file names
			PrefabCellPos cellPos = g_PrefabBrowser.constructCellPos();
			for( const CopiedString& string : g_PrefabBrowser.m_currentFolder->m_files ){
				const Vector3 pos = cellPos.getTextPos();
				if( m_view.TestPoint( pos ) ){
					gl().glRasterPos3f( pos.x(), pos.y(), pos.z() );
					GlobalOpenGL().drawString( string.c_str() );
				}
				++cellPos;
			}
		}
	}

	// bind back to the default texture so that we don't have problems
	// elsewhere using/modifying texture maps between contexts
	gl().glBindTexture( GL_TEXTURE_2D, 0 );
}


class PrefabBrowserGLWidget : public QOpenGLWidget
{
	PrefabBrowser& m_prefabBro;
	FBO *m_fbo{};
	qreal m_scale;
	MousePresses m_mouse;
public:
	PrefabBrowserGLWidget( PrefabBrowser& prefabBrowser ) : QOpenGLWidget(), m_prefabBro( prefabBrowser )
	{
	}

	~PrefabBrowserGLWidget() override {
		delete m_fbo;
		glwidget_context_destroyed();
	}
protected:
	void initializeGL() override
	{
		glwidget_context_created( *this );
	}
	void resizeGL( int w, int h ) override
	{
		m_scale = devicePixelRatioF();
		m_prefabBro.m_width = float_to_integer( w * m_scale );
		m_prefabBro.m_height = float_to_integer( h * m_scale );
		m_prefabBro.m_originInvalid = true;
		m_prefabBro.forEachPrefabInstance( prefabs_set_transforms() );

		delete m_fbo;
		m_fbo = new FBO( m_prefabBro.m_width, m_prefabBro.m_height, true, m_prefabBro.m_MSAA );
	}
	void paintGL() override
	{
		if( ScreenUpdates_Enabled() && m_fbo->bind() ){
			GlobalOpenGL_debugAssertNoErrors();
			PrefabBrowser_render();
			GlobalOpenGL_debugAssertNoErrors();
			m_fbo->blit();
			m_fbo->release();
		}
	}

	void mousePressEvent( QMouseEvent *event ) override {
		setFocus();
		const auto press = m_mouse.press( event );
		if( press == MousePresses::Left2x ){
			mouseDoubleClick();
		}
		else if ( press == MousePresses::Left || press == MousePresses::Right ) {
			m_prefabBro.tracking_MouseDown();
			if ( press == MousePresses::Left ) {
				m_prefabBro.testSelect( event->x() * m_scale, event->y() * m_scale );
			}
		}
	}
	void mouseDoubleClick(){
		if ( m_prefabBro.m_currentFolder != nullptr && m_prefabBro.m_currentPrefabId >= 0 ) {
			const auto sstream = StringStream<128>( m_prefabBro.m_currentFolderPath, std::next( m_prefabBro.m_currentFolder->m_files.begin(), m_prefabBro.m_currentPrefabId )->c_str() );
			Prefab_InsertFromPath( sstream );
		}
	}
	void mouseReleaseEvent( QMouseEvent *event ) override {
		const auto release = m_mouse.release( event );
		if ( release == MousePresses::Left || release == MousePresses::Right ) {
			m_prefabBro.tracking_MouseUp();
		}
		if ( release == MousePresses::Left && m_prefabBro.m_move_amount < 16 && m_prefabBro.m_currentFolder != nullptr && m_prefabBro.m_currentPrefabId >= 0 ) { // assign prefab to selected misc_prefab entities
			const auto sstream = StringStream<128>( m_prefabBro.m_currentFolderPath, std::next( m_prefabBro.m_currentFolder->m_files.begin(), m_prefabBro.m_currentPrefabId )->c_str() );
			class EntityVisitor : public SelectionSystem::Visitor
			{
				const char* m_filePath;
			public:
				EntityVisitor( const char* filePath ) : m_filePath( filePath ){
				}
				void visit( scene::Instance& instance ) const override {
					if( Entity* entity = Node_getEntity( instance.path().top() ) ){
						if( string_equal( entity->getClassName(), "misc_prefab" ) ){
							entity->setKeyValue( "prefab", m_filePath );
						}
					}
				}
			} visitor( sstream );
			UndoableCommand undo( "prefabAssign" );
			GlobalSelectionSystem().foreachSelected( visitor );
		}
		else if( release == MousePresses::Right && m_prefabBro.m_move_amount < 16 && m_prefabBro.m_currentFolder != nullptr ){
			m_prefabBro.forEachPrefabInstance( prefabs_set_transforms() );
			m_prefabBro.queueDraw();
		}
	}
	void wheelEvent( QWheelEvent *event ) override {
		setFocus();
		if( !m_prefabBro.m_parent->isActiveWindow() ){
			m_prefabBro.m_parent->activateWindow();
			m_prefabBro.m_parent->raise();
		}

		m_prefabBro.setOriginZ( m_prefabBro.m_originZ + std::copysign( 64, event->angleDelta().y() ) );
	}
};


static void PrefabTreeView_onRowActivated( const QModelIndex& index ){
	StringOutputStream sstream( 64 );
	const PrefabFS *prefabFS = &g_PrefabBrowser.m_prefabFS;
	{
		std::deque<QModelIndex> iters;
		iters.push_front( index );
		while( iters.front().parent().isValid() )
			iters.push_front( iters.front().parent() );
		for( const QModelIndex& i : iters ){
			const auto dir = i.data( Qt::ItemDataRole::DisplayRole ).toByteArray();
			const auto found = prefabFS->m_folders.find( PrefabFS( StringRange( dir.constData(), strlen( dir.constData() ) ) ) );
			if( found != prefabFS->m_folders.end() ){ // ok to not find, while loading root
				prefabFS = &( *found );
				sstream << dir.constData() << '/';
			}
		}
	}

	PrefabGraph_clear();

	g_PrefabBrowser.m_currentFolder = prefabFS;
	g_PrefabBrowser.m_currentFolderPath = sstream;
	g_PrefabBrowser.m_currentPrefabId = -1;

	{
		ScopeDisableScreenUpdates disableScreenUpdates( g_PrefabBrowser.m_currentFolderPath.c_str(), "Loading Prefabs" );

		for( const CopiedString& filename : g_PrefabBrowser.m_currentFolder->m_files ){
			sstream( g_PrefabBrowser.m_currentFolderPath, filename );
			auto *prefabNode = new PrefabPreviewNode;
			bool success = false;
			scene::Node* fragmentRoot = GlobalPrefabLoader().loadFragment( sstream.c_str(), success );
			// loadFragment returns a refcount-0 node. Hold ownership across the insert: the
			// traversable duplicate-check briefly refs/unrefs the node, which would otherwise
			// drop it to zero and free it before push_back retains it.
			NodeSmartReference fragmentRootRef( *fragmentRoot );
			Node_getTraversable( prefabNode->node() )->insert( fragmentRootRef );
			NodeSmartReference node( prefabNode->node() );
			Node_getTraversable( g_prefabPreviewGraph->root() )->insert( node );
		}
		g_PrefabBrowser.forEachPrefabInstance( prefabs_set_transforms() );
	}

	g_PrefabBrowser.queueDraw();

	//deactivate, so SPACE and RETURN wont be broken for 2d
	g_PrefabBrowser.m_treeView->clearFocus();
}


void PrefabBrowser_constructTreeModel( const PrefabFS& prefabFS, QStandardItemModel* model, QStandardItem* parent ){
	auto *item = new QStandardItem( prefabFS.m_folderName.c_str() );
	parent->appendRow( item );
	for( const PrefabFS& m : prefabFS.m_folders )
		PrefabBrowser_constructTreeModel( m, model, item ); //recursion
}

typedef std::map<CopiedString, std::size_t> PrefabFoldersMap;

class PrefabFolders
{
public:
	PrefabFoldersMap m_prefabFoldersMap;
	// parse string of format *pathToLoad/depth*path2ToLoad/depth*
	// */depth* for root path
	PrefabFolders( const char* pathsString ){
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
				m_prefabFoldersMap.emplace( folder, depth );
			}
			start = end;
		}

		if( m_prefabFoldersMap.empty() )
			m_prefabFoldersMap.emplace( "prefabs/", 99 );
	}
};

class PrefabPaths_ArchiveVisitor : public Archive::Visitor
{
	PrefabFS& m_prefabFS;
public:
	const PrefabFoldersMap& m_prefabFoldersMap;
	PrefabPaths_ArchiveVisitor( PrefabFS& prefabFS, const PrefabFoldersMap& prefabFoldersMap )
		: m_prefabFS( prefabFS ), m_prefabFoldersMap( prefabFoldersMap ){
	}
	void visit( const char* name ) override {
		if( string_equal_nocase( path_get_extension( name ), "map" ) ){
			m_prefabFS.insert( name );
		}
	}
};

void PrefabPaths_addFromArchive( PrefabPaths_ArchiveVisitor& visitor, const char *archiveName ){
	Archive *archive = GlobalFileSystem().getArchive( archiveName, false );
	if ( archive != nullptr ) {
		for( const auto& folder : visitor.m_prefabFoldersMap ){
			archive->forEachFile( Archive::VisitorFunc( visitor, Archive::eFiles, folder.second ), folder.first.c_str() );
		}
	}
}
typedef ReferenceCaller<PrefabPaths_ArchiveVisitor, void(const char*), PrefabPaths_addFromArchive> PrefabPaths_addFromArchiveCaller;

static void PrefabGraph_clear(){
	if( g_prefabPreviewGraph != nullptr )
		g_prefabPreviewGraph->clear();
}

void PrefabBrowser_constructTree(){
	if( g_PrefabBrowser.m_treeView == nullptr )
		return;

	g_PrefabBrowser.m_currentFolder = nullptr;
	g_PrefabBrowser.m_currentFolderPath = "";
	g_PrefabBrowser.m_currentPrefabId = -1;

	g_PrefabBrowser.m_prefabFS.m_folders.clear();
	g_PrefabBrowser.m_prefabFS.m_files.clear();
	PrefabGraph_clear();
	g_PrefabBrowser.queueDraw();

	PrefabFolders prefabFolders( g_PrefabBrowser.m_prefFoldersToLoad.c_str() );

	PrefabPaths_ArchiveVisitor visitor( g_PrefabBrowser.m_prefabFS, prefabFolders.m_prefabFoldersMap );
	GlobalFileSystem().forEachArchive( PrefabPaths_addFromArchiveCaller( visitor ), false, false );

	if( QAbstractItemModel* oldModel = g_PrefabBrowser.m_treeView->model() ){
		g_PrefabBrowser.m_treeView->setModel( nullptr );
		delete oldModel;
	}
	auto *model = new QStandardItemModel( g_PrefabBrowser.m_treeView );

	{
		if( !g_PrefabBrowser.m_prefabFS.m_files.empty() ){ // prefabs in the root: add blank item for access
			model->invisibleRootItem()->appendRow( new QStandardItem( "" ) );
		}

		for( const PrefabFS& m : g_PrefabBrowser.m_prefabFS.m_folders )
			PrefabBrowser_constructTreeModel( m, model, model->invisibleRootItem() );
	}

	g_PrefabBrowser.m_treeView->setModel( model );
}

class PrefabBrowser_QTreeView : public QTreeView
{
protected:
	bool event( QEvent *event ) override {
		if( event->type() == QEvent::ShortcutOverride ){
			event->accept();
			return true;
		}
		return QTreeView::event( event );
	}
};

QWidget* PrefabBrowser_constructWindow( QWidget* toplevel ){
	g_PrefabBrowser.m_parent = toplevel;

	auto *splitter = new QSplitter;
	auto *containerWidgetLeft = new QWidget; // Adding a QLayout to a QSplitter is not supported, use proxy widget
	auto *containerWidgetRight = new QWidget; // Adding a QLayout to a QSplitter is not supported, use proxy widget
	splitter->addWidget( containerWidgetLeft );
	splitter->addWidget( containerWidgetRight );
	auto *vbox = new QVBoxLayout( containerWidgetLeft );
	auto *hbox = new QHBoxLayout( containerWidgetRight );

	hbox->setContentsMargins( 0, 0, 0, 0 );
	vbox->setContentsMargins( 0, 0, 0, 0 );
	hbox->setSpacing( 0 );
	vbox->setSpacing( 0 );

	{	// menu bar
		auto *toolbar = new QToolBar;
		vbox->addWidget( toolbar );
		const int iconSize = toolbar->style()->pixelMetric( QStyle::PixelMetric::PM_SmallIconSize );
		toolbar->setIconSize( QSize( iconSize, iconSize ) );

		toolbar_append_button( toolbar, "Reload Prefab Folders Tree View", "refresh_modelstree.png", FreeCaller<void(), PrefabBrowser_constructTree>() );
	}
	{	// TreeView
		g_PrefabBrowser.m_treeView = new PrefabBrowser_QTreeView;
		g_PrefabBrowser.m_treeView->setHeaderHidden( true );
		g_PrefabBrowser.m_treeView->setEditTriggers( QAbstractItemView::EditTrigger::NoEditTriggers );
		g_PrefabBrowser.m_treeView->setUniformRowHeights( true ); // optimization
		g_PrefabBrowser.m_treeView->setFocusPolicy( Qt::FocusPolicy::ClickFocus );
		g_PrefabBrowser.m_treeView->setExpandsOnDoubleClick( false );
		g_PrefabBrowser.m_treeView->header()->setStretchLastSection( false ); // non greedy column sizing
		g_PrefabBrowser.m_treeView->header()->setSectionResizeMode( QHeaderView::ResizeMode::ResizeToContents );


		QObject::connect( g_PrefabBrowser.m_treeView, &QAbstractItemView::activated, PrefabTreeView_onRowActivated );

		PrefabBrowser_constructTree();

		vbox->addWidget( g_PrefabBrowser.m_treeView );
	}
	{	// gl_widget
		g_PrefabBrowser.m_gl_widget = new PrefabBrowserGLWidget( g_PrefabBrowser );
		hbox->addWidget( g_PrefabBrowser.m_gl_widget );
	}
	{	// gl_widget scrollbar
		auto *scroll = g_PrefabBrowser.m_gl_scroll = new QScrollBar;
		hbox->addWidget( scroll );

		QObject::connect( scroll, &QAbstractSlider::valueChanged, []( int value ){
			g_PrefabBrowser.m_scrollAdjustment.value_changed( value );
		} );
	}

	splitter->setStretchFactor( 0, 0 ); // consistent treeview side sizing on resizes
	splitter->setStretchFactor( 1, 1 );
	g_guiSettings.addSplitter( splitter, "PrefabBrowser/splitter", { 160, 500 } );
	return splitter;
}

void PrefabBrowser_destroyWindow(){
	g_PrefabBrowser.m_gl_widget = nullptr;
	g_PrefabBrowser.m_treeView = nullptr;
}


const Vector3& PrefabBrowser_getBackgroundColour(){
	return g_PrefabBrowser.m_background_color;
}

void PrefabBrowser_setBackgroundColour( const Vector3& colour ){
	g_PrefabBrowser.m_background_color = colour;
	g_PrefabBrowser.queueDraw();
}

void PrefabCellSizeImport( int& oldvalue, int value ){
	if( oldvalue != value ){
		oldvalue = value;
		g_PrefabBrowser.forEachPrefabInstance( prefabs_set_transforms() );
		g_PrefabBrowser.m_originInvalid = true;
		g_PrefabBrowser.queueDraw();
	}
}
typedef ReferenceCaller<int, void(int), PrefabCellSizeImport> PrefabCellSizeImportCaller;

void PrefabFoldersToLoadImport( CopiedString& self, const char* value ){
	if( self != value ){
		self = value;
		PrefabBrowser_constructTree();
	}
}
typedef ReferenceCaller<CopiedString, void(const char*), PrefabFoldersToLoadImport> PrefabFoldersToLoadImportCaller;

void PrefabBrowser_constructPage( PreferenceGroup& group ){
	PreferencesPage page( group.createPage( "Prefab Browser", "Prefab Browser Preferences" ) );

	page.appendSpinner( "Prefab View Size", 16, 8192,
	                    IntImportCallback( PrefabCellSizeImportCaller( g_PrefabBrowser.m_cellSize ) ),
	                    IntExportCallback( IntExportCaller( g_PrefabBrowser.m_cellSize ) ) );
	page.appendEntry( "List of *folderToLoad/depth*",
	                  StringImportCallback( PrefabFoldersToLoadImportCaller( g_PrefabBrowser.m_prefFoldersToLoad ) ),
	                  StringExportCallback( StringExportCaller( g_PrefabBrowser.m_prefFoldersToLoad ) ) );
}
void PrefabBrowser_registerPreferencesPage(){
	PreferencesDialog_addSettingsPage( makeCallbackF( PrefabBrowser_constructPage ) );
}

void PrefabBrowser_Construct(){
	GlobalPreferenceSystem().registerPreference( "PrefabBrowserFolders", CopiedStringImportStringCaller( g_PrefabBrowser.m_prefFoldersToLoad ), CopiedStringExportStringCaller( g_PrefabBrowser.m_prefFoldersToLoad ) );
	GlobalPreferenceSystem().registerPreference( "PrefabBrowserCellSize", IntImportStringCaller( g_PrefabBrowser.m_cellSize ), IntExportStringCaller( g_PrefabBrowser.m_cellSize ) );
	GlobalPreferenceSystem().registerPreference( "ColorPrefabBroBackground", Vector3ImportStringCaller( g_PrefabBrowser.m_background_color ), Vector3ExportStringCaller( g_PrefabBrowser.m_background_color ) );

	PrefabBrowser_registerPreferencesPage();

	g_prefabPreviewGraph = new PrefabPreviewGraph( g_PrefabBrowser );
	g_prefabPreviewGraph->insert_root( ( new PrefabPreviewGraphRoot )->node() );
}

void PrefabBrowser_Destroy(){
	g_prefabPreviewGraph->erase_root();
	delete g_prefabPreviewGraph;
	g_prefabPreviewGraph = nullptr;
}

void PrefabBrowser_flushReferences(){
	PrefabGraph_clear();
	g_PrefabBrowser.queueDraw();
}
