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

///\file
///\brief Represents the misc_prefab entity: a reference to a .map prefab source shown as one unit.

#include "prefab.h"

#include "cullable.h"
#include "renderable.h"
#include "editable.h"

#include "selectionlib.h"
#include "instancelib.h"
#include "transformlib.h"
#include "traverselib.h"
#include "entitylib.h"
#include "eclasslib.h"
#include "render.h"
#include "math/frustum.h"
#include "pivot.h"
#include "mapfile.h"
#include "iprefab.h"
#include "string/string.h"
#include "stream/stringstream.h"

#include "origin.h"
#include "angles.h"
#include "scale.h"
#include "filters.h"
#include "namedentity.h"
#include "keyobservers.h"
#include "namekeys.h"

#include "entity.h"

const char PREFAB_EXCLUDE_NAME[] = "misc_prefab";

namespace
{

class PrefabLayerAssignWalker : public scene::Traversable::Walker
{
	Layer* m_layer;
public:
	PrefabLayerAssignWalker( Layer* layer ) : m_layer( layer ){
	}
	bool pre( scene::Node& node ) const override {
		node.m_layer = m_layer;
		Entity* entity = Node_getEntity( node );
		if ( entity != 0 && string_equal( entity->getClassName(), "misc_model" ) ) {
			return false;
		}
		return true;
	}
	void post( scene::Node& node ) const override {
	}
};

void prefab_assign_layer( scene::Node& node, Layer* layer ){
	node.m_layer = layer;
	Entity* entity = Node_getEntity( node );
	if ( entity != 0 && string_equal( entity->getClassName(), "misc_model" ) ) {
		return;
	}
	if ( scene::Traversable* traversable = Node_getTraversable( node ) ) {
		traversable->traverse( PrefabLayerAssignWalker( layer ) );
	}
}

}

class Prefab :
	public Bounded,
	public Cullable,
	public Snappable
{
	EntityKeyValues m_entity;
	KeyObserverMap m_keyObservers;
	MatrixTransform m_transform;

	OriginKey m_originKey;
	Vector3 m_origin;
	AnglesKey m_anglesKey;
	Vector3 m_angles;
	ScaleKey m_scaleKey;
	Vector3 m_scale;

	ClassnameFilter m_filter;
	NamedEntity m_named;
	NameKeys m_nameKeys;

	TraversableNode m_fragmentTraverse;
	scene::Node* m_fragmentRoot;
	bool m_hasContent;
	scene::Node& m_node;

	RenderablePivot m_renderOrigin;
	RenderableNamedEntity m_renderName;

	AABB m_aabb_local;
	AABB m_aabb_empty;
	RenderableWireframeAABB m_renderPlaceholder;

	Callback<void()> m_transformChanged;
	Callback<void()> m_evaluateTransform;

	void construct(){
		m_keyObservers.insert( "classname", ClassnameFilter::ClassnameChangedCaller( m_filter ) );
		m_keyObservers.insert( Static<KeyIsName>::instance().m_nameKey, NamedEntity::IdentifierChangedCaller( m_named ) );
		m_keyObservers.insert( "origin", OriginKey::OriginChangedCaller( m_originKey ) );
		m_keyObservers.insert( "angle", m_anglesKey.getAngleChangedCallback() );
		m_keyObservers.insert( "angles", m_anglesKey.getAnglesChangedCallback() );
		m_keyObservers.insert( "modelscale", ScaleKey::UniformScaleChangedCaller( m_scaleKey ) );
		m_keyObservers.insert( "prefab", PrefabChangedCaller( *this ) );
	}

	void updateAabbLocal(){
		EntityClass& eclass = m_entity.getEntityClass();
		if ( eclass.fixedsize ) {
			m_aabb_local = aabb_for_minmax( eclass.mins, eclass.maxs );
		}
		else {
			m_aabb_local = aabb_for_minmax( Vector3( -16, -16, -16 ), Vector3( 16, 16, 16 ) );
		}
	}

public:
	void updateTransform(){
		m_transform.localToParent() = g_matrix4_identity;
		matrix4_transform_by_euler_xyz_degrees( m_transform.localToParent(), m_origin, m_angles, m_scale );
		m_transformChanged();
	}

	void originChanged(){
		m_origin = m_originKey.m_origin;
		updateTransform();
	}
	typedef MemberCaller<Prefab, void(), &Prefab::originChanged> OriginChangedCaller;
	void anglesChanged(){
		m_angles = m_anglesKey.m_angles;
		updateTransform();
	}
	typedef MemberCaller<Prefab, void(), &Prefab::anglesChanged> AnglesChangedCaller;
	void scaleChanged(){
		m_scale = m_scaleKey.m_scale;
		if ( m_scale[0] <= 0 || m_scale[1] <= 0 || m_scale[2] <= 0 || m_scale[0] != m_scale[1] || m_scale[0] != m_scale[2] ) {
			globalErrorStream() << "misc_prefab: modelscale must be a positive uniform factor; using 1\n";
			m_scale = SCALEKEY_IDENTITY;
		}
		updateTransform();
	}
	typedef MemberCaller<Prefab, void(), &Prefab::scaleChanged> ScaleChangedCaller;

	///\brief Callback for the prefab key: unload the old fragment and load the new one.
	void prefabChanged( const char* value ){
		reloadFragment();
	}
	typedef MemberCaller<Prefab, void(const char*), &Prefab::prefabChanged> PrefabChangedCaller;

	void reloadFragment(){
		if ( m_fragmentRoot != nullptr ) {
			m_fragmentTraverse.erase( *m_fragmentRoot );
			m_fragmentRoot = nullptr;
			m_hasContent = false;
		}

		bool success = false;
		scene::Node* root = GlobalPrefabLoader().loadFragment( m_entity.getKeyValue( "prefab" ), success );
		m_fragmentRoot = root;
		m_hasContent = success;
		m_fragmentTraverse.insert( *root );
		prefab_assign_layer( *root, m_node.m_layer );
		m_transformChanged();
	}

	Prefab( EntityClass* eclass, scene::Node& node, const Callback<void()>& transformChanged, const Callback<void()>& evaluateTransform ) :
		m_entity( eclass ),
		m_originKey( OriginChangedCaller( *this ) ),
		m_origin( ORIGINKEY_IDENTITY ),
		m_anglesKey( AnglesChangedCaller( *this ), m_entity ),
		m_angles( ANGLESKEY_IDENTITY ),
		m_scaleKey( ScaleChangedCaller( *this ), m_entity ),
		m_scale( SCALEKEY_IDENTITY ),
		m_filter( m_entity, node ),
		m_named( m_entity ),
		m_nameKeys( m_entity ),
		m_fragmentRoot( nullptr ),
		m_hasContent( false ),
		m_node( node ),
		m_renderName( m_named, g_vector3_identity, PREFAB_EXCLUDE_NAME ),
		m_renderPlaceholder( m_aabb_local ),
		m_transformChanged( transformChanged ),
		m_evaluateTransform( evaluateTransform ){
		m_entity.m_isContainer = false;
		updateAabbLocal();
		construct();
	}
	Prefab( const Prefab& other, scene::Node& node, const Callback<void()>& transformChanged, const Callback<void()>& evaluateTransform ) :
		m_entity( other.m_entity ),
		m_originKey( OriginChangedCaller( *this ) ),
		m_origin( ORIGINKEY_IDENTITY ),
		m_anglesKey( AnglesChangedCaller( *this ), m_entity ),
		m_angles( ANGLESKEY_IDENTITY ),
		m_scaleKey( ScaleChangedCaller( *this ), m_entity ),
		m_scale( SCALEKEY_IDENTITY ),
		m_filter( m_entity, node ),
		m_named( m_entity ),
		m_nameKeys( m_entity ),
		m_fragmentRoot( nullptr ),
		m_hasContent( false ),
		m_node( node ),
		m_renderName( m_named, g_vector3_identity, PREFAB_EXCLUDE_NAME ),
		m_renderPlaceholder( m_aabb_local ),
		m_transformChanged( transformChanged ),
		m_evaluateTransform( evaluateTransform ){
		m_entity.m_isContainer = false;
		updateAabbLocal();
		construct();
	}
	~Prefab(){
		if ( m_fragmentRoot != nullptr ) {
			m_fragmentTraverse.erase( *m_fragmentRoot );
			m_fragmentRoot = nullptr;
		}
	}

	InstanceCounter m_instanceCounter;
	void instanceAttach( const scene::Path& path ){
		if ( ++m_instanceCounter.m_count == 1 ) {
			m_filter.instanceAttach();
			m_entity.instanceAttach( path_find_mapfile( path.begin(), path.end() ) );
			m_entity.attach( m_keyObservers );
			if ( m_fragmentRoot == nullptr ) {
				reloadFragment();
			}
		}
	}
	void instanceDetach( const scene::Path& path ){
		if ( --m_instanceCounter.m_count == 0 ) {
			m_entity.detach( m_keyObservers );
			m_entity.instanceDetach( path_find_mapfile( path.begin(), path.end() ) );
			m_filter.instanceDetach();
			if ( m_fragmentRoot != nullptr ) {
				m_fragmentTraverse.erase( *m_fragmentRoot );
				m_fragmentRoot = nullptr;
				m_hasContent = false;
			}
		}
	}

	EntityKeyValues& getEntity(){
		return m_entity;
	}
	const EntityKeyValues& getEntity() const {
		return m_entity;
	}

	scene::Traversable& getTraversable(){
		return m_fragmentTraverse;
	}
	Namespaced& getNamespaced(){
		return m_nameKeys;
	}
	Nameable& getNameable(){
		return m_named;
	}
	TransformNode& getTransformNode(){
		return m_transform;
	}

	void attach( scene::Traversable::Observer* observer ){
		m_fragmentTraverse.attach( observer );
	}
	void detach( scene::Traversable::Observer* observer ){
		m_fragmentTraverse.detach( observer );
	}

	const AABB& localAABB() const override {
		// When content exists, the instance's world bounds must come from the fragment children only.
		// The placeholder box is for missing/empty sources and must not inflate selection bounds.
		return m_hasContent ? m_aabb_empty : m_aabb_local;
	}
	VolumeIntersectionValue intersectVolume( const VolumeTest& volume, const Matrix4& localToWorld ) const override {
		if ( m_hasContent ) {
			// The placeholder box is not the visual extent when content exists. Let the fragment children
			// perform their own culling; this also keeps the entity's render state active for visible children.
			return c_volumePartial;
		}
		return volume.TestAABB( localAABB(), localToWorld );
	}
	void testSelect( Selector& selector, SelectionTest& test, const Matrix4& localToWorld ){
		if ( m_hasContent ) {
			// With content, the fragment children perform their own geometry selection and attribute
			// hits to this entity. The placeholder box is not drawn and must not be pickable: it
			// would make hollow parts (e.g. arch openings) select the prefab.
			return;
		}
		test.BeginMesh( localToWorld );
		SelectionIntersection best;
		aabb_testselect( m_aabb_local, test, best );
		if ( best.valid() ) {
			selector.addIntersection( best );
		}
	}

	void renderSolid( Renderer& renderer, const VolumeTest& volume, const Matrix4& localToWorld, bool selected ) const {
		if ( selected ) {
			m_renderOrigin.render( renderer, volume, localToWorld );
		}
		if ( !m_hasContent ) {
			renderer.SetState( m_entity.getEntityClass().m_state_fill, Renderer::eFullMaterials );
			renderer.addRenderable( m_renderPlaceholder, localToWorld );
		}
		renderer.SetState( m_entity.getEntityClass().m_state_wire, Renderer::eWireframeOnly );
		if ( m_renderName.excluded_not()
		  && ( selected || ( g_showNames && ( volume.fill() || aabb_fits_view( m_aabb_local, volume.GetModelview(), volume.GetViewport(), g_showNamesRatio ) ) ) ) ) {
			m_renderName.render( renderer, volume, localToWorld, selected );
		}
	}
	void renderWireframe( Renderer& renderer, const VolumeTest& volume, const Matrix4& localToWorld, bool selected ) const {
		if ( selected ) {
			m_renderOrigin.render( renderer, volume, localToWorld );
		}
		if ( !m_hasContent ) {
			renderer.SetState( m_entity.getEntityClass().m_state_wire, Renderer::eWireframeOnly );
			renderer.addRenderable( m_renderPlaceholder, localToWorld );
		}
		renderer.SetState( m_entity.getEntityClass().m_state_wire, Renderer::eWireframeOnly );
		if ( m_renderName.excluded_not()
		  && ( selected || ( g_showNames && aabb_fits_view( m_aabb_local, volume.GetModelview(), volume.GetViewport(), g_showNamesRatio ) ) ) ) {
			m_renderName.render( renderer, volume, localToWorld, selected );
		}
	}

	void translate( const Vector3& translation ){
		m_origin = origin_translated( m_origin, translation );
	}
	void rotate( const Quaternion& rotation ){
		m_angles = angles_rotated( m_angles, rotation );
	}
	void scale( const Vector3& scaling ){
		const float factor = ( scaling[0] + scaling[1] + scaling[2] ) / 3.0f;
		if ( factor > 0.0f ) {
			const float current = m_scale[0] > 0.0f ? m_scale[0] : 1.0f;
			const float next = current * factor;
			m_scale = Vector3( next, next, next );
		}
	}
	void snapto( float snap ) override {
		m_originKey.m_origin = origin_snapped( m_originKey.m_origin, snap );
		m_originKey.write( &m_entity );
	}
	void revertTransform(){
		m_origin = m_originKey.m_origin;
		m_angles = m_anglesKey.m_angles;
		m_scale = m_scaleKey.m_scale;
	}
	void freezeTransform(){
		m_originKey.m_origin = m_origin;
		m_originKey.write( &m_entity );
		if ( m_anglesKey.m_angles != m_angles ) {
			m_anglesKey.m_angles = m_angles;
			m_anglesKey.write( &m_entity );
		}
		m_scaleKey.m_scale = m_scale;
		m_scaleKey.write( &m_entity );
	}
	void transformChanged(){
		revertTransform();
		m_evaluateTransform();
		updateTransform();
	}
	typedef MemberCaller<Prefab, void(), &Prefab::transformChanged> TransformChangedCaller;
};

class PrefabInstance : public SelectableInstance, public TransformModifier, public Renderable, public SelectionTestable
{
	class TypeCasts
	{
		InstanceTypeCastTable m_casts;
	public:
		TypeCasts(){
			m_casts = SelectableInstance::StaticTypeCasts::instance().get();
			InstanceContainedCast<PrefabInstance, Bounded>::install( m_casts );
			InstanceContainedCast<PrefabInstance, Cullable>::install( m_casts );
			InstanceStaticCast<PrefabInstance, Renderable>::install( m_casts );
			InstanceStaticCast<PrefabInstance, SelectionTestable>::install( m_casts );
			InstanceStaticCast<PrefabInstance, Transformable>::install( m_casts );
			InstanceIdentityCast<PrefabInstance>::install( m_casts );
		}
		InstanceTypeCastTable& get(){
			return m_casts;
		}
	};

	Prefab& m_contained;
public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	STRING_CONSTANT( Name, "PrefabInstance" );

	PrefabInstance( const scene::Path& path, scene::Instance* parent, Prefab& prefab ) :
		SelectableInstance( path, parent, this, StaticTypeCasts::instance().get() ),
		TransformModifier( Prefab::TransformChangedCaller( prefab ), ApplyTransformCaller( *this ) ),
		m_contained( prefab ){
		m_contained.instanceAttach( Instance::path() );
	}
	~PrefabInstance(){
		m_contained.instanceDetach( Instance::path() );
	}

	Bounded& get( NullType<Bounded> ){
		return m_contained;
	}
	Cullable& get( NullType<Cullable> ){
		return m_contained;
	}

	void renderSolid( Renderer& renderer, const VolumeTest& volume ) const override {
		m_contained.renderSolid( renderer, volume, Instance::localToWorld(), getSelectable().isSelected() );
	}
	void renderWireframe( Renderer& renderer, const VolumeTest& volume ) const override {
		m_contained.renderWireframe( renderer, volume, Instance::localToWorld(), getSelectable().isSelected() );
	}
	void testSelect( Selector& selector, SelectionTest& test ) override {
		m_contained.testSelect( selector, test, Instance::localToWorld() );
	}
	void evaluateTransform(){
		if ( getType() == TRANSFORM_PRIMITIVE ) {
			m_contained.translate( getTranslation() );
			if ( getRotation() != c_quaternion_identity ) {
				m_contained.rotate( getRotation() );
			}
			if ( getScale() != c_scale_identity ) {
				m_contained.scale( getScale() );
			}
		}
	}
	void applyTransform(){
		m_contained.revertTransform();
		evaluateTransform();
		m_contained.freezeTransform();
	}
	typedef MemberCaller<PrefabInstance, void(), &PrefabInstance::applyTransform> ApplyTransformCaller;
};

class PrefabNode final :
	public scene::Node::Symbiot,
	public scene::Instantiable,
	public scene::Cloneable,
	public scene::Traversable::Observer
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<PrefabNode, scene::Instantiable>::install( m_casts );
			NodeStaticCast<PrefabNode, scene::Cloneable>::install( m_casts );
			NodeContainedCast<PrefabNode, scene::Traversable>::install( m_casts );
			NodeContainedCast<PrefabNode, Snappable>::install( m_casts );
			NodeContainedCast<PrefabNode, TransformNode>::install( m_casts );
			NodeContainedCast<PrefabNode, Entity>::install( m_casts );
			NodeContainedCast<PrefabNode, Nameable>::install( m_casts );
			NodeContainedCast<PrefabNode, Namespaced>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	InstanceSet m_instances;
	Prefab m_contained;

	void construct(){
		m_contained.attach( this );
	}
	void destroy(){
		m_contained.detach( this );
	}

public:
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	scene::Traversable& get( NullType<scene::Traversable> ){
		return m_contained.getTraversable();
	}
	Snappable& get( NullType<Snappable> ){
		return m_contained;
	}
	TransformNode& get( NullType<TransformNode> ){
		return m_contained.getTransformNode();
	}
	Entity& get( NullType<Entity> ){
		return m_contained.getEntity();
	}
	Nameable& get( NullType<Nameable> ){
		return m_contained.getNameable();
	}
	Namespaced& get( NullType<Namespaced> ){
		return m_contained.getNamespaced();
	}

	PrefabNode( EntityClass* eclass ) :
		m_node( this, this, StaticTypeCasts::instance().get(), GlobalSceneGraph().currentLayer() ),
		m_contained( eclass, m_node, InstanceSet::TransformChangedCaller( m_instances ), InstanceSetEvaluateTransform<PrefabInstance>::Caller( m_instances ) ){
		construct();
	}
	PrefabNode( const PrefabNode& other ) :
		scene::Node::Symbiot( other ),
		scene::Instantiable( other ),
		scene::Cloneable( other ),
		scene::Traversable::Observer( other ),
		m_node( this, this, StaticTypeCasts::instance().get(), other.m_node.m_layer ),
		m_contained( other.m_contained, m_node, InstanceSet::TransformChangedCaller( m_instances ), InstanceSetEvaluateTransform<PrefabInstance>::Caller( m_instances ) ){
		construct();
	}
	~PrefabNode(){
		destroy();
	}

	void release() override {
		delete this;
	}
	scene::Node& node(){
		return m_node;
	}
	scene::Node& clone() const override {
		return ( new PrefabNode( *this ) )->node();
	}

	void insert( scene::Node& child ) override {
		m_instances.insert( child );
	}
	void erase( scene::Node& child ) override {
		m_instances.erase( child );
	}

	scene::Instance* create( const scene::Path& path, scene::Instance* parent ) override {
		return new PrefabInstance( path, parent, m_contained );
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

scene::Node& New_Prefab( EntityClass* eclass ){
	return ( new PrefabNode( eclass ) )->node();
}
