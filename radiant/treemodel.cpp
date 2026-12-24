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

#include "treemodel.h"

#include "debugging/debugging.h"

#include <algorithm>

#include "iscenegraph.h"
#include "nameable.h"

#include "generic/callback.h"
#include "scenelib.h"
#include "string/string.h"
#include "generic/reference.h"


inline Nameable* Node_getNameable( scene::Node& node ){
	return NodeTypeCast<Nameable>::cast( node );
}

const char* node_get_name( scene::Node& node ){
	Nameable* nameable = Node_getNameable( node );
	return ( nameable != 0 )
	       ? nameable->name()
	       : "node";
}

const char* node_get_name_safe( scene::Node& node ){
	// https://github.com/TTimo/GtkRadiant/issues/289
	// Reference cannot be bound to dereferenced null pointer in well-defined
	// C++ code, and Clang will assume that comparison below always evaluates
	// to true, resulting in a segmentation fault.  Use a dirty hack to force
	// Clang to check those "bad" references for null nonetheless.
	// At least here check is vital , 0 is g_null_node
	volatile intptr_t n = (intptr_t)&node;  // see the comment on line 54
	if ( n == 0 ) {
		return "";
	}
	return node_get_name( node );
}

void node_attach_name_changed_callback( scene::Node& node, const NameCallback& callback ){
	volatile intptr_t n = (intptr_t)&node;  // see the comment on line 54
	if ( n != 0 ) {
		Nameable* nameable = Node_getNameable( node );
		if ( nameable != 0 ) {
			nameable->attach( callback );
		}
	}
}
void node_detach_name_changed_callback( scene::Node& node, const NameCallback& callback ){
	volatile intptr_t n = (intptr_t)&node;  // see the comment on line 54
	if ( n != 0 ) {
		Nameable* nameable = Node_getNameable( node );
		if ( nameable != 0 ) {
			nameable->detach( callback );
		}
	}
}

void graph_tree_model_set_name( const scene::Instance& instance, const char* name );


#include "iselection.h"

namespace
{
scene::Node* g_null_node = 0;
}

class NullInstance : public scene::Instance
{
public:
	NullInstance() : scene::Instance( scene::Path( makeReference( *g_null_node ) ), 0, 0, Static<InstanceTypeCastTable>::instance() ){
	}
};

namespace
{
NullInstance g_null_instance;
}


struct GraphTreeNode::Compare
{
	bool operator()( const GraphTreeNode *one, const GraphTreeNode *other ) const {
		const int n = string_compare( one->m_name.c_str(), other->m_name.c_str() );
		return n != 0? n < 0 : one->m_node < other->m_node;
	}
};

GraphTreeNode::GraphTreeNode( scene::Instance& instance, const char *name, scene::Node* node ) :
	m_instance( instance ), m_parent( 0 ), m_name( name ), m_node( node ){
}
GraphTreeNode::~GraphTreeNode(){
	ASSERT_MESSAGE( empty(), "GraphTreeNode::~GraphTreeNode: memory leak" );
}

GraphTreeNode::iterator GraphTreeNode::insert( GraphTreeNode* value ){
	value->m_parent = this;
	return m_childnodes.insert( std::lower_bound( begin(), end(), value, Compare() ), value );
//.		ASSERT_MESSAGE( inserted, "GraphTreeNode::insert: already added" );
}
GraphTreeNode::iterator GraphTreeNode::find( const char *name, const scene::Node* node ) const {
	return std::lower_bound( begin(), end(), name, [node]( const GraphTreeNode *other, const char *name ){
		const int n = string_compare( other->m_name.c_str(), name );
		return n != 0? n < 0 : other->m_node < node;
	} );
}


GraphTreeModel::GraphTreeModel() : m_root( new GraphTreeNode( g_null_instance, "", nullptr ) ){
}
GraphTreeModel::~GraphTreeModel(){
	delete m_root;
}

void GraphTreeModel::changed(){
	++m_revision;
	if ( onChange ) {
		onChange();
	}
}

GraphTreeNode* GraphTreeModel::findParent( const scene::Instance& instance ) const {
	const scene::Path& path = instance.path();
	GraphTreeNode* parent = m_root;
	for ( scene::Path::const_iterator i = path.begin(); i != path.end() - 1; ++i )
	{
		GraphTreeNode::iterator child = parent->find( node_get_name_safe( ( *i ).get() ), ( *i ).get_pointer() );
		ASSERT_MESSAGE( child != parent->end(), "ERROR" );
		parent = *child;
	}
	return parent;
}

void GraphTreeModel::insert( const scene::Instance& instance ){
	GraphTreeNode* parent = findParent( instance );

	parent->insert( new GraphTreeNode( const_cast<scene::Instance&>( instance ), node_get_name_safe( instance.path().top().get() ), instance.path().top().get_pointer() ) );

	node_attach_name_changed_callback( instance.path().top(), ConstReferenceCaller<scene::Instance, void(const char*), graph_tree_model_set_name>( instance ) );
	changed();
}

void GraphTreeModel::remove( const scene::Instance& instance ){
	node_detach_name_changed_callback( instance.path().top(), ConstReferenceCaller<scene::Instance, void(const char*), graph_tree_model_set_name>( instance ) );

	GraphTreeNode* parent = findParent( instance );

	GraphTreeNode::iterator i = parent->find( node_get_name_safe( instance.path().top().get() ), instance.path().top().get_pointer() );
	GraphTreeNode* node( *i );
	if ( onErase ) {
		onErase( node );
	}
	parent->erase( i );
	delete node;
	changed();
}

void GraphTreeModel::rename( const scene::Instance& instance, const char* name ){
	GraphTreeNode* parent = findParent( instance );

	GraphTreeNode::iterator i = parent->find( node_get_name_safe( instance.path().top().get() ), instance.path().top().get_pointer() );
	GraphTreeNode* node( *i );
	parent->erase( i );
	node->m_name = name;
	parent->insert( node );
	changed();
}

GraphTreeModel* graph_tree_model_new(){
	return new GraphTreeModel;
}

void graph_tree_model_delete( GraphTreeModel* model ){
	delete model;
}

void graph_tree_model_insert( GraphTreeModel* model, const scene::Instance& instance ){
	model->insert( instance );
}

void graph_tree_model_erase( GraphTreeModel* model, const scene::Instance& instance ){
	model->remove( instance );
}


GraphTreeModel* scene_graph_get_tree_model(); // temp hack
void graph_tree_model_set_name( const scene::Instance& instance, const char* name ){
	scene_graph_get_tree_model()->rename( instance, name );
}

