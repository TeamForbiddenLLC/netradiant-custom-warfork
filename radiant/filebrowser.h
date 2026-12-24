#pragma once

/// \file
/// \brief What the model browser and the prefab browser have in common: a page of the side panel with a toolbar, a tree of directories,
/// and a view that shows the files of one directory as small scenes, which can be turned with the mouse.

#include "browserwidgets.h"
#include "panel.h"
#include "viewwidget.h"

#include "gtkutil/cursor.h"
#include "gtkutil/mousepresses.h"

#include "generic/static.h"
#include "instancelib.h"
#include "irender.h"
#include "math/aabb.h"
#include "math/matrix.h"
#include "math/vector.h"
#include "preferences.h"
#include "scenelib.h"
#include "selectionlib.h"
#include "string/string.h"
#include "transformlib.h"
#include "traverselib.h"

#include <memory>
#include <set>
#include <vector>

class VolumeTest;

/* specialized copy of class TraversableNodeSet */
/// \brief A sequence of node references which notifies an observer of inserts and deletions. No undo.
class TraversablePreviewNodeSet : public scene::Traversable
{
	UnsortedNodeSet m_children;
	Observer* m_observer{};

	void notifyInsertAll();
	void notifyEraseAll();
public:
	TraversablePreviewNodeSet() = default;
	TraversablePreviewNodeSet( const TraversablePreviewNodeSet& ) = delete;
	TraversablePreviewNodeSet& operator=( const TraversablePreviewNodeSet& ) = delete;
	~TraversablePreviewNodeSet(){
		notifyEraseAll();
	}

	void attach( Observer* observer );
	void detach( Observer* observer );
	void insert( scene::Node& node ) override;
	void erase( scene::Node& node ) override;
	void traverse( const Walker& walker ) override;
	bool empty() const override {
		return m_children.empty();
	}
	scene::Traversable& getTraversable(){
		return *this;
	}
};

/// \brief Node with the content of one file. Its transformation puts the content into a cell of the view.
/// \tparam Content has attach(), detach() and getTraversable()
template<class Content>
class PreviewNode final :
	public scene::Node::Symbiot,
	public scene::Instantiable,
	public scene::Traversable::Observer
{
	class TypeCasts
	{
		NodeTypeCastTable m_casts;
	public:
		TypeCasts(){
			NodeStaticCast<PreviewNode, scene::Instantiable>::install( m_casts );
			NodeContainedCast<PreviewNode, scene::Traversable>::install( m_casts );
			NodeContainedCast<PreviewNode, TransformNode>::install( m_casts );
		}
		NodeTypeCastTable& get(){
			return m_casts;
		}
	};

	scene::Node m_node;
	InstanceSet m_instances;
	MatrixTransform m_transform;
public:
	Content m_content;
	typedef LazyStatic<TypeCasts> StaticTypeCasts;

	scene::Traversable& get( NullType<scene::Traversable> ){
		return m_content.getTraversable();
	}
	TransformNode& get( NullType<TransformNode> ){
		return m_transform;
	}

	PreviewNode() : m_node( this, this, StaticTypeCasts::instance().get(), nullptr ){
		m_content.attach( this );
	}
	~PreviewNode(){
		m_content.detach( this );
	}
	PreviewNode( const PreviewNode& ) = delete;
	PreviewNode& operator=( const PreviewNode& ) = delete;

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

class FileBrowserFolder
{
public:
	const CopiedString m_folderName;
	FileBrowserFolder() = default;
	FileBrowserFolder( const StringRange range ) : m_folderName( range ){
	}
	bool operator<( const FileBrowserFolder& other ) const {
		return string_less( m_folderName.c_str(), other.m_folderName.c_str() );
	}
	mutable std::set<FileBrowserFolder> m_folders;
	mutable std::set<CopiedString> m_files;
	void insert( const char* filepath ) const;
};

class CellPos
{
	const int m_cellSize; //half size of the square (radius)
	const int m_fontHeight;
	const int m_fontDescent;
	const int m_plusWidth; //pre offset on the left
	const int m_plusHeight; //above text
	const int m_cellsInRow;

	int m_index = 0;
public:
	CellPos( int width, int cellSize );
	void operator++(){
		++m_index;
	}
	Vector3 getOrigin( int index ) const { // origin of the square
		const int x = ( index % m_cellsInRow ) * m_cellSize * 2 + m_cellSize + ( index % m_cellsInRow + 1 ) * m_plusWidth;
		const int z = ( index / m_cellsInRow ) * m_cellSize * 2 + m_cellSize + ( index / m_cellsInRow + 1 ) * ( m_fontHeight + m_plusHeight );
		return Vector3( x, 0, -z );
	}
	Vector3 getOrigin() const { // origin of the square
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
	int testSelect( int x, int z ) const { // index of cell at ( x, z )
		return std::min( m_cellsInRow - 1, ( x / ( m_cellSize * 2 + m_plusWidth ) ) ) + ( m_cellsInRow * ( z / ( m_cellSize * 2 + m_fontHeight + m_plusHeight ) ) );
	}
};

class FileBrowser : public scene::Instantiable::Observer, public Panel
{
public:
	/// \brief Texts and names of settings.
	struct Names
	{
		const char* page; ///< preferences page
		const char* pageTitle;
		const char* cellSizeLabel;
		const char* refreshTooltip;
		const char* view; ///< ViewWidget
		const char* loading; ///< title of the progress window
		const char* defaultFolder; ///< if the setting is empty
		const char* foldersSetting;
		const char* cellSizeSetting;
		const char* treeWidthSetting;
		const char* backgroundSetting;
	};

	/// \param instanceDepth length of the paths of the instances that show a file
	/// \param foldersToLoad default of the setting
	FileBrowser( const Names& names, std::size_t instanceDepth, const char* foldersToLoad );
	~FileBrowser();

	// parts of the editor's interface to the browser
	void construct(); ///< settings and scene
	void destroy();
	Panel* constructWindow();
	void destroyWindow();
	void flushReferences();
	const Vector3& getBackgroundColour() const {
		return m_background_color;
	}
	void setBackgroundColour( const Vector3& colour );

	void build( ui::Ui& ui, const ui::Rect& rect ) override;

	void insert( scene::Instance* instance ) override;
	void erase( scene::Instance* instance ) override;

protected:
	/// \brief A file with this name in the listed folders shall be shown.
	virtual std::set<CopiedString, StringLessNoCase> fileExtensions() const = 0;
	/// \return node to insert into the scene of the browser
	virtual scene::Node& loadFile( const char* path ) = 0;
	/// \brief The node whose transformation puts the file into its cell.
	virtual scene::Node& transformedNode( const scene::Instance& instance ) const = 0;
	virtual void transformChanged( scene::Instance& instance ) = 0;
	/// \brief Bounds of the untransformed content.
	/// \return false if the file keeps its transformation
	virtual bool getBounds( scene::Instance& instance, AABB& bounds ) = 0;
	/// \brief A file without bounds takes a cell.
	virtual bool emptyTakesCell() const = 0;
	virtual void renderFiles( Renderer& renderer, const VolumeTest& volume ) = 0;
	/// \brief Double click: creates an entity.
	virtual void insertIntoMap( const char* path ) = 0;
	/// \brief Click: assigns the file to the selected entities.
	virtual void assignToSelected( const char* path ) = 0;

	template<typename Functor>
	void forEachInstance( const Functor& functor ) const {
		for( scene::Instance* instance : m_instances )
			functor( *instance );
	}

	scene::Graph& graph() const;

private:
	friend class FileBrowserWidget;

	const Names m_names;
	const std::size_t m_instanceDepth;
	std::unique_ptr<class PreviewGraph> m_graph;
	std::vector<scene::Instance*> m_instances; // in the order of insertion

	std::unique_ptr<class FileBrowserWidget> m_view;
	DirectoryTree m_treeView;
	int m_treeWidth{ 160 }; // in units of the interface

	FileBrowserFolder m_fs;
	CopiedString m_prefFoldersToLoad;
	Vector3 m_background_color{ .25f, .25f, .25f };
	int m_cellSize = 80;

	int m_width{};
	int m_height{};
	int m_originZ = 0; // <= 0
	bool m_originInvalid = true;

	CopiedString m_currentFolderPath;
	const FileBrowserFolder* m_currentFolder = nullptr;
	int m_currentId = -1; // selected index in m_instances, m_currentFolder->m_files; these must be in sync!

	FreezePointer m_freezePointer;
	bool m_move_started = false;
	int m_move_amount{};

	CellPos constructCellPos() const {
		return CellPos( m_width, m_cellSize );
	}
	void testSelect( int x, int z );
	int totalHeight() const {
		return constructCellPos().totalHeight( m_height, m_instances.size() );
	}
	void setOriginZ( int origin );
	void validate();
	void queueDraw() const;
	void trackingDelta( int x, int y, const MouseEvent& event );
	void tracking_MouseUp();
	void tracking_MouseDown();
	void setTransforms();
	void render( gfx::DrawContext& context );
	CopiedString currentFilePath() const;

	void constructTree();
	void showFolder( const std::string& path );
	void reportShown( ui::Ui& ui, const ui::Rect& rect ) const;

	void constructPage( PreferenceGroup& group );
	void cellSizeImport( int value );
	void foldersToLoadImport( const char* value );
};
