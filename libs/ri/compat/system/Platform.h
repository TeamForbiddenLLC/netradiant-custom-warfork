#pragma once

#include "system/SystemTypes.h"


/// \brief The file access RIProgram uses to load shaders.
class cPlatform
{
public:
	/// Returns 0 if the file can not be opened.
	static unsigned long GetFileSize( const tWString& path );
	static bool CopyFileToBuffer( const tWString& path, void* buffer, unsigned long size );
};

