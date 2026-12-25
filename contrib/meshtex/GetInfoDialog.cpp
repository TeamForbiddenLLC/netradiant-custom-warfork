/**
 * @file GetInfoDialog.cpp
 * Implements the GetInfoDialog class.
 * @ingroup meshtex-ui
 */

/*
 * Copyright 2012 Joel Baxter
 *
 * This file is part of MeshTex.
 *
 * MeshTex is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * MeshTex is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with MeshTex.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "GenericPluginUI.h"
#include "GetInfoDialog.h"
#include "PluginUIMessages.h"


/**
 * Constructor. See MeshEntity::GetInfo for details of how these arguments
 * are interpreted.
 *
 * @param refRow             Pointer to reference row number; NULL if none.
 * @param refCol             Pointer to reference column number; NULL if none.
 * @param rowTexInfoCallback Pointer to callback for reference row info; NULL
 *                           if none.
 * @param colTexInfoCallback Pointer to callback for reference column info;
 *                           NULL if none.
 */
GetInfoDialog::GetInfoVisitor::GetInfoVisitor(
   const int *refRow,
   const int *refCol,
   const MeshEntity::TexInfoCallback *rowTexInfoCallback,
   const MeshEntity::TexInfoCallback *colTexInfoCallback) :
   _refRow(refRow),
   _refCol(refCol),
   _rowTexInfoCallback(rowTexInfoCallback),
   _colTexInfoCallback(colTexInfoCallback)
{
}

/**
 * Visitor action; invoke MeshEntity::GetInfo on a mesh.
 *
 * @param [in,out] meshEntity The mesh.
 *
 * @return true.
 */
bool
GetInfoDialog::GetInfoVisitor::Execute(MeshEntity& meshEntity) const
{
   meshEntity.GetInfo(_refRow, _refCol, _rowTexInfoCallback, _colTexInfoCallback);
   return true;
}

/**
 * Constructor. Connect the row and column texture info callbacks to the
 * appropriate methods on the Set S/T Scale dialog object.
 *
 * @param key            The unique key identifying this dialog.
 * @param setScaleDialog Reference-counted handle on the Set S/T Scale dialog.
 */
GetInfoDialog::GetInfoDialog(const std::string& key,
                             SmartPointer<SetScaleDialog>& setScaleDialog) :
   GenericDialog(key, DIALOG_GET_INFO_TITLE, { 300, 80, 300, 150 }),
   _useRefRow(true),
   _useRefCol(true),
   _refRow(0),
   _refCol(0),
   _transfer(false),
   _setScaleDialog(setScaleDialog),
   _rowTexInfoCallback(
      MeshEntity::TexInfoCallbackMethod<SetScaleDialog,
                                        &SetScaleDialog::PopulateSWidgets>(*setScaleDialog)),
   _colTexInfoCallback(
      MeshEntity::TexInfoCallbackMethod<SetScaleDialog,
                                        &SetScaleDialog::PopulateTWidgets>(*setScaleDialog)),
   _nullVisitor(new MeshVisitor())
{
}

/**
 * Destructor.
 */
GetInfoDialog::~GetInfoDialog()
{
}

/**
 * Build the contained widgets.
 *
 * @param widgets The widgets.
 * @param area    The place.
 */
void
GetInfoDialog::BuildWidgets(DialogWidgets& widgets,
                            ui::Rect area)
{
   const auto refSlice = [&](const char *text, bool& use, int& number)
   {
      ui::Rect line = widgets.CutLine(area);
      widgets.Check(ui::cutLeft(line, line.w / 2), text, use);
      widgets.enabled = use;
      widgets.Spin(line, text, number);
      widgets.enabled = true;
   };
   // Widgets for specifying the reference row and column if any.
   refSlice(DIALOG_GET_INFO_S_ROW_HEADER, _useRefRow, _refRow);
   refSlice(DIALOG_GET_INFO_T_COL_HEADER, _useRefCol, _refCol);
   // Checkbox to enable the callbacks to Set S/T Scale.
   widgets.Check(widgets.CutLine(area), DIALOG_GET_INFO_XFER_OPT_LABEL, _transfer);
}

/**
 * Handler for the Apply logic for this dialog. Interrogate the selected mesh
 * entities.
 *
 * @return false if no meshes are selected, false if multiple meshes are
 *         selected along with the transfer option, true otherwise.
 */
bool
GetInfoDialog::Apply()
{
   // Before doing anything, check to see if there are some meshes selected.
   _nullVisitor->ResetVisitedCount();
   GlobalSelectionSystem().foreachSelected(*_nullVisitor);
   if (_nullVisitor->GetVisitedCount() == 0)
   {
      // Nope. Warn and bail out.
      GenericPluginUI::WarningReportDialog(DIALOG_WARNING_TITLE,
                                           DIALOG_NOMESHES_MSG);
      return false;
   }

   // If the option to transfer info to Set S/T Scale is active, then only one
   // mesh may be selected.
   if (_transfer && _nullVisitor->GetVisitedCount() != 1)
   {
      // Multiple selected. Warn and bail out.
      GenericPluginUI::ErrorReportDialog(DIALOG_ERROR_TITLE,
                                         DIALOG_MULTIMESHES_ERROR);
      return false;
   }

   const int *refRow = _useRefRow ? &_refRow : nullptr;
   const int *refCol = _useRefCol ? &_refCol : nullptr;
   // If transferring to Set S/T Scale, get the callbacks.
   const MeshEntity::TexInfoCallback *rowTexInfoCallback =
      _useRefRow && _transfer ? &_rowTexInfoCallback : nullptr;
   const MeshEntity::TexInfoCallback *colTexInfoCallback =
      _useRefCol && _transfer ? &_colTexInfoCallback : nullptr;

   // We don't need to instantiate an UndoableCommand since we won't be making
   // any changes.

   // Interrogate every selected mesh.
   SmartPointer<GetInfoVisitor> infoVisitor(
      new GetInfoVisitor(refRow, refCol, rowTexInfoCallback, colTexInfoCallback));
   GlobalSelectionSystem().foreachSelected(*infoVisitor);

   // If we populated something in the Set S/T Scale dialog, give that dialog a
   // courtesy raise.
   if (_transfer)
   {
      _setScaleDialog->Raise();
   }

   // Done!
   return true;
}
