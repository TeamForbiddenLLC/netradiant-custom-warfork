#pragma once

/// \file
/// File dialogs of the system. They must not be called from a build function; use Ui::post().

#include <string>

/// \return null if cancelled; valid until the next call
const char* file_dialog( bool open, const char* title, const char* path = nullptr, const char* pattern = nullptr, bool want_load = false, bool want_import = false, bool want_save = false );

/// \brief Prompts the user to browse for a directory, starting at \p path, which must be absolute or empty.
/// \return empty if cancelled
std::string dir_dialog( const std::string& path = {} );
