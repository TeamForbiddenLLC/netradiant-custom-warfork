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

/// \file
/// \brief Sorted tree of the names in the scene graph, for the entity list.

#include "generic/reference.h"
#include "string/string.h"

#include <functional>
#include <vector>

namespace scene
{
class Instance;
class Node;
}

class GraphTreeNode
{
	struct Compare;
	typedef std::vector<GraphTreeNode*> ChildNodes;
	ChildNodes m_childnodes;
public:
	Reference<scene::Instance> m_instance;
	GraphTreeNode* m_parent;
	CopiedString m_name;
	scene::Node* m_node;
	// state in the entity list
	bool m_expanded{};
	bool m_selected{};
	int m_row{}; ///< the last one it was shown in

	typedef ChildNodes::const_iterator iterator;

	GraphTreeNode( scene::Instance& instance, const char *name, scene::Node* node );
	~GraphTreeNode();
	GraphTreeNode( GraphTreeNode&& ) noexcept = delete;

	iterator begin() const {
		return m_childnodes.begin();
	}
	iterator end() const {
		return m_childnodes.end();
	}
	bool empty() const {
		return m_childnodes.empty();
	}

	iterator insert( GraphTreeNode* value );
	void erase( iterator i ){
		m_childnodes.erase( i );
	}
	/// \brief The place of this name and node, or where it has to be inserted.
	iterator find( const char *name, const scene::Node* node ) const;
};

class GraphTreeModel
{
	GraphTreeNode* m_root;
	GraphTreeNode* findParent( const scene::Instance& instance ) const;
	void changed();
public:
	unsigned m_revision{}; ///< changes with each modification
	std::function<void()> onChange;
	std::function<void( GraphTreeNode* )> onErase; ///< before \p node is deleted

	GraphTreeModel();
	~GraphTreeModel();
	/// \brief It is not shown. Its children are the roots of maps.
	const GraphTreeNode& root() const {
		return *m_root;
	}
	void insert( const scene::Instance& instance );
	void remove( const scene::Instance& instance );
	void rename( const scene::Instance& instance, const char* name );
};

GraphTreeModel* graph_tree_model_new();
void graph_tree_model_delete( GraphTreeModel* model );

void graph_tree_model_insert( GraphTreeModel* model, const scene::Instance& instance );
void graph_tree_model_erase( GraphTreeModel* model, const scene::Instance& instance );
