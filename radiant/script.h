#pragma once

/// \brief Runs the commands in the file \p path, one per event loop iteration, and quits.
/// Used by regression_tests/radiant/rendering. \see script.cpp for the commands.
/// \return false if the file can't be read
bool Script_start( const char* path );
