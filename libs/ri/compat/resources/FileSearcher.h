#pragma once

#include "system/SystemTypes.h"


/// \brief Finds shader artifacts by name in a single directory.
class cFileSearcher
{
	tString m_root;
public:
	/// \param root Directory path with trailing slash.
	explicit cFileSearcher( const tString& root ) : m_root( root ){
	}
	/// Returns the full path, or an empty string if there is no such file.
	tWString GetFilePath( const tString& name ) const;
};

