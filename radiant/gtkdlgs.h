/*
   Copyright (c) 2001, Loki software, inc.
   All rights reserved.

   Redistribution and use in source and binary forms, with or without modification,
   are permitted provided that the following conditions are met:

   Redistributions of source code must retain the above copyright notice, this list
   of conditions and the following disclaimer.

   Redistributions in binary form must reproduce the above copyright notice, this
   list of conditions and the following disclaimer in the documentation and/or
   other materials provided with the distribution.

   Neither the name of Loki software nor the names of its contributors may be used
   to endorse or promote products derived from this software without specific prior
   written permission.

   THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS ``AS IS''
   AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
   IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
   DISCLAIMED. IN NO EVENT SHALL THE REGENTS OR CONTRIBUTORS BE LIABLE FOR ANY
   DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
   (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
   LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
   ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
   SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#pragma once

#include "string/string.h"
#include "ui/ui.h"

#include <functional>
#include <span>

inline constexpr const char* c_buttonsOkCancel[] = { "OK", "Cancel" };
inline constexpr const char* c_buttonsFindClose[] = { "Find", "Close" };
inline constexpr const char* c_buttonsClose[] = { "Close" };
/// \brief Shows a modal dialog with buttons below its content. Return presses the first one. Must not be called from a build function.
/// \param rows height of the content in lines
/// \return index of the pressed button; -1 if closed by Escape
int ButtonDialog_run( const char* title, int width, int rows, std::span<const char* const> buttons, const std::function<void( ui::Ui& )>& build );
inline constexpr int c_dialogLabelWidth = 100;
/// \brief Line of a dialog: label, which can be dragged to change the value, and spin box.
bool DialogSpinner_build( ui::Ui& ui, const char* label, double& value, const struct SpinnerOptions& options );

bool DoLightIntensityDlg( int *intensity );
void DoShaderInfoDlg( const char* name, const char* filename, const char* title );
void DoShaderView( const char *shaderFileName, const char *shaderName, bool external_editor );
void DoInstallDevFilesDlg( const char *enginePath );

void Game_constructPreferences( class PreferencesPage& page );

enum class EBrushPrefab;
void DoSides( EBrushPrefab type );
void DoAbout();


#include "string/stringfwd.h"
extern CopiedString g_TextEditor_editorCommand;
