#pragma once

#include "generic/callback.h"
#include "shell/shell.h"

/// \brief State shown by checkable menu items and buttons. They ask for it each time they are drawn.
class ToggleItem
{
	BoolExportCallback m_exportCallback;
public:
	ToggleItem( const BoolExportCallback& exportCallback ) : m_exportCallback( exportCallback ){
	}
	/// \brief Has to be called after the state has changed.
	void update(){
		shell::globalShell().ui().requestRedraw();
	}
	/// \brief Passes the current state to \p callback once.
	void addCallback( const BoolImportCallback& callback ){
		m_exportCallback( callback );
	}
	typedef MemberCaller<ToggleItem, void(const BoolImportCallback&), &ToggleItem::addCallback> AddCallbackCaller;
};

/// \brief Whether a view or panel is shown.
class ToggleShown
{
	bool m_shown;
public:
	ToggleItem m_item;

	ToggleShown( const ToggleShown& other ) = delete;
	ToggleShown& operator=( const ToggleShown& other ) = delete;

	ToggleShown( bool shown ) : m_shown( shown ), m_item( ActiveCaller( *this ) ){
	}
	void update(){
		m_item.update();
	}
	bool active() const {
		return m_shown;
	}
	void exportActive( const BoolImportCallback& importCallback ){
		importCallback( active() );
	}
	typedef MemberCaller<ToggleShown, void(const BoolImportCallback&), &ToggleShown::exportActive> ActiveCaller;
	void set( bool shown ){
		m_shown = shown;
	}
	void toggle(){
		m_shown = !m_shown;
		update();
	}
	typedef MemberCaller<ToggleShown, void(), &ToggleShown::toggle> ToggleCaller;
};

inline void ToggleShown_importBool( ToggleShown& self, bool value ){
	self.set( value );
}
typedef ReferenceCaller<ToggleShown, void(bool), ToggleShown_importBool> ToggleShownImportBoolCaller;
inline void ToggleShown_exportBool( const ToggleShown& self, const BoolImportCallback& importer ){
	importer( self.active() );
}
typedef ConstReferenceCaller<ToggleShown, void(const BoolImportCallback&), ToggleShown_exportBool> ToggleShownExportBoolCaller;
