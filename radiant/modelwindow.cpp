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

#include "modelwindow.h"

#include "filebrowser.h"

#include "../plugins/entity/model.h"
#include "camwindow.h"
#include "grid.h"
#include "ieclass.h"
#include "ientity.h"
#include "ifiletypes.h"
#include "imodel.h"
#include "iselection.h"
#include "iundo.h"
#include "mainframe.h"
#include "renderer.h"

/// \brief The instances that show a model are children of its PreviewNode.
class ModelBrowser final : public FileBrowser
{
public:
	ModelBrowser() : FileBrowser( {
		.page = "Model Browser",
		.pageTitle = "Model Browser Preferences",
		.cellSizeLabel = "Model View Size",
		.refreshTooltip = "Reload Model Folders Tree View",
		.view = "!models",
		.loading = "Loading Models",
		.defaultFolder = "models/",
		.foldersSetting = "ModelBrowserFolders",
		.cellSizeSetting = "ModelBrowserCellSize",
		.treeWidthSetting = "ModelBrowserSplit",
		.backgroundSetting = "ColorModBroBackground",
	}, 3, "*models/99*" ){
	}
protected:
	std::set<CopiedString, StringLessNoCase> fileExtensions() const override {
		class : public IFileTypeList
		{
		public:
			std::set<CopiedString, StringLessNoCase> m_modelExtensions;
			void addType( const char* moduleName, filetype_t type ) override {
				m_modelExtensions.emplace( moduleName );
			}
		} typelist;
		GlobalFiletypes().getTypeList( ModelLoader::Name, &typelist, true, false, false );
		return typelist.m_modelExtensions;
	}
	scene::Node& loadFile( const char* path ) override {
		auto *modelNode = new PreviewNode<SingletonModel>;
		modelNode->m_content.modelChanged( path );
		return modelNode->node();
	}
	scene::Node& transformedNode( const scene::Instance& instance ) const override {
		return instance.path().parent();
	}
	void transformChanged( scene::Instance& instance ) override {
		instance.parent()->transformChangedLocal();
		instance.transformChangedLocal();
	}
	bool getBounds( scene::Instance& instance, AABB& bounds ) override {
		if( Bounded *bounded = Instance_getBounded( instance ) ){
			bounds = bounded->localAABB();
			return true;
		}
		return false;
	}
	bool emptyTakesCell() const override {
		return false;
	}
	void renderFiles( Renderer& renderer, const VolumeTest& volume ) override {
		forEachInstance( [&]( scene::Instance& instance ){
			if( Renderable *renderable = Instance_getRenderable( instance ) )
				renderable->renderSolid( renderer, volume );
		} );
	}
	void insertIntoMap( const char* path ) override {
		/* create misc_model */
		UndoableCommand undo( "insertModel" );
		// todo
		// GlobalEntityClassManager() search for "misc_model"
		// otherwise search for entityClass->miscmodel_is
		// otherwise go with GlobalEntityClassManager().findOrInsert( "misc_model", false );
		EntityClass* entityClass = GlobalEntityClassManager().findOrInsert( "misc_model", false );
		NodeSmartReference node( GlobalEntityCreator().createEntity( entityClass ) );

		Node_getTraversable( GlobalSceneGraph().root() )->insert( node );

		scene::Path entitypath( makeReference( GlobalSceneGraph().root() ) );
		entitypath.push( makeReference( node.get() ) );
		scene::Instance& instance = findInstance( entitypath );

		if ( Transformable* transform = Instance_getTransformable( instance ) ) { // might be cool to consider model aabb here
			transform->setType( TRANSFORM_PRIMITIVE );
			transform->setTranslation( vector3_snapped( Camera_getOrigin( *g_pParentWnd->GetCamWnd() ) - Camera_getViewVector( *g_pParentWnd->GetCamWnd() ) * 128.f, GetSnapGridSize() ) );
			transform->freezeTransform();
		}

		GlobalSelectionSystem().setSelectedAll( false );
		Instance_setSelected( instance, true );

		Node_getEntity( node )->setKeyValue( entityClass->miscmodel_key(), path );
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
					entity->setKeyValue( entity->getEntityClass().miscmodel_key(), m_filePath );
				}
			}
		} visitor( path );
		UndoableCommand undo( "entityAssignModel" );
		GlobalSelectionSystem().foreachSelected( visitor );
	}
};

static ModelBrowser g_ModelBrowser;


void ModelBrowser_Construct(){
	g_ModelBrowser.construct();
}
void ModelBrowser_Destroy(){
	g_ModelBrowser.destroy();
}

Panel* ModelBrowser_constructWindow(){
	return g_ModelBrowser.constructWindow();
}
void ModelBrowser_destroyWindow(){
	g_ModelBrowser.destroyWindow();
}

void ModelBrowser_flushReferences(){
	g_ModelBrowser.flushReferences();
}

const Vector3& ModelBrowser_getBackgroundColour(){
	return g_ModelBrowser.getBackgroundColour();
}
void ModelBrowser_setBackgroundColour( const Vector3& colour ){
	g_ModelBrowser.setBackgroundColour( colour );
}
