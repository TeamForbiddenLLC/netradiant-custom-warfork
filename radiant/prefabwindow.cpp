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

#include "filebrowser.h"

#include "brush.h"
#include "ientity.h"
#include "iprefab.h"
#include "iselection.h"
#include "iundo.h"
#include "map.h"
#include "math/aabb.h"
#include "patch.h"
#include "renderer.h"

class PrefabTransformChangedLocalWalker final : public scene::Graph::Walker
{
public:
	bool pre( const scene::Path& path, scene::Instance& instance ) const override {
		instance.transformChangedLocal();
		return true;
	}
};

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

/// \brief The instances that show a prefab are the ones of its PreviewNode.
class PrefabBrowser final : public FileBrowser
{
public:
	PrefabBrowser() : FileBrowser( {
		.page = "Prefab Browser",
		.pageTitle = "Prefab Browser Preferences",
		.cellSizeLabel = "Prefab View Size",
		.refreshTooltip = "Reload Prefab Folders Tree View",
		.view = "!prefabs",
		.loading = "Loading Prefabs",
		.defaultFolder = "prefabs/",
		.foldersSetting = "PrefabBrowserFolders",
		.cellSizeSetting = "PrefabBrowserCellSize",
		.treeWidthSetting = "PrefabBrowserSplit",
		.backgroundSetting = "ColorPrefabBroBackground",
	}, 2, "*prefabs/99*" ){
	}
protected:
	std::set<CopiedString, StringLessNoCase> fileExtensions() const override {
		return { "map" };
	}
	scene::Node& loadFile( const char* path ) override {
		auto *prefabNode = new PreviewNode<TraversablePreviewNodeSet>;
		bool success = false;
		scene::Node* fragmentRoot = GlobalPrefabLoader().loadFragment( path, success );
		// loadFragment returns a refcount-0 node. Hold ownership across the insert: the
		// traversable duplicate-check briefly refs/unrefs the node, which would otherwise
		// drop it to zero and free it before push_back retains it.
		NodeSmartReference fragmentRootRef( *fragmentRoot );
		prefabNode->m_content.insert( fragmentRootRef );
		return prefabNode->node();
	}
	scene::Node& transformedNode( const scene::Instance& instance ) const override {
		return instance.path().top();
	}
	void transformChanged( scene::Instance& instance ) override {
		PrefabTransformChangedLocalWalker walker;
		graph().traverse_subgraph( walker, instance.path() );
	}
	bool getBounds( scene::Instance& instance, AABB& bounds ) override {
		const_cast<Matrix4&>( Node_getTransformNode( transformedNode( instance ) )->localToParent() ) = g_matrix4_identity;
		transformChanged( instance );

		PrefabGeometryBoundsWalker walker;
		graph().traverse_subgraph( walker, instance.path() );
		bounds = walker.m_aabb;
		return walker.m_has && bounds.extents[ vector3_max_abs_component_index( bounds.extents ) ] > 0.0001f;
	}
	bool emptyTakesCell() const override {
		return true;
	}
	void renderFiles( Renderer& renderer, const VolumeTest& volume ) override {
		PrefabGeometryRenderWalker walker( renderer, volume );
		graph().traverse( walker );
	}
	void insertIntoMap( const char* path ) override {
		Prefab_InsertFromPath( path );
	}
	void assignToSelected( const char* path ) override {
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
		} visitor( path );
		UndoableCommand undo( "prefabAssign" );
		GlobalSelectionSystem().foreachSelected( visitor );
	}
};

static PrefabBrowser g_PrefabBrowser;


void PrefabBrowser_Construct(){
	g_PrefabBrowser.construct();
}
void PrefabBrowser_Destroy(){
	g_PrefabBrowser.destroy();
}

Panel* PrefabBrowser_constructWindow(){
	return g_PrefabBrowser.constructWindow();
}
void PrefabBrowser_destroyWindow(){
	g_PrefabBrowser.destroyWindow();
}

void PrefabBrowser_flushReferences(){
	g_PrefabBrowser.flushReferences();
}

const Vector3& PrefabBrowser_getBackgroundColour(){
	return g_PrefabBrowser.getBackgroundColour();
}
void PrefabBrowser_setBackgroundColour( const Vector3& colour ){
	g_PrefabBrowser.setBackgroundColour( colour );
}
