/**
 * @file SetScaleDialog.cpp
 * Implements the SetScaleDialog class.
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
#include "SetScaleDialog.h"
#include "PluginUIMessages.h"

#include "iundo.h"


/**
 * Constructor.
 *
 * @param rowArgs The row (S axis) arguments; NULL if none.
 * @param colArgs The column (T axis) arguments; NULL if none.
 */
SetScaleDialog::SetScaleVisitor::SetScaleVisitor(
   const SliceArgs *rowArgs,
   const SliceArgs *colArgs) :
   _rowArgs(rowArgs),
   _colArgs(colArgs)
{
}

/**
 * Visitor action; invoke MeshEntity::SetScale on a mesh.
 *
 * @param [in,out] meshEntity The mesh entity.
 *
 * @return true.
 */
bool
SetScaleDialog::SetScaleVisitor::Execute(MeshEntity& meshEntity) const
{
   if (_rowArgs != nullptr)
   {
      meshEntity.SetScale(MeshEntity::ROW_SLICE_TYPE,
                          _rowArgs->alignSlice, _rowArgs->refSlice,
                          _rowArgs->naturalScale, _rowArgs->scaleOrTiles);
   }
   if (_colArgs != nullptr)
   {
      meshEntity.SetScale(MeshEntity::COL_SLICE_TYPE,
                          _colArgs->alignSlice, _colArgs->refSlice,
                          _colArgs->naturalScale, _colArgs->scaleOrTiles);
   }
   return true;
}

/**
 * Constructor.
 *
 * @param key The unique key identifying this dialog.
 */
SetScaleDialog::SetScaleDialog(const std::string& key) :
   GenericDialog(key, DIALOG_SET_SCALE_TITLE, { 610, 80, 400, 356 }),
   _nullVisitor(new MeshVisitor())
{
}

/**
 * Destructor.
 */
SetScaleDialog::~SetScaleDialog()
{
}

/**
 * Build the contained widgets.
 *
 * @param widgets The widgets.
 * @param area    The place.
 */
void
SetScaleDialog::BuildWidgets(DialogWidgets& widgets,
                             ui::Rect area)
{
   const int gap = widgets.ui.px(4);
   ui::Rect left = ui::cutLeft(area, area.w / 2);
   ui::cutRight(left, gap / 2);
   ui::cutLeft(area, gap / 2);
   BuildAxis(widgets, left, DIALOG_SET_SCALE_S_ACTIVE_OPT_LABEL,
             DIALOG_SET_SCALE_S_ALIGN_FRAME_TITLE, DIALOG_SET_SCALE_S_REF_ROW_OPT_LABEL, _sAxis);
   BuildAxis(widgets, area, DIALOG_SET_SCALE_T_ACTIVE_OPT_LABEL,
             DIALOG_SET_SCALE_T_ALIGN_FRAME_TITLE, DIALOG_SET_SCALE_T_REF_COL_OPT_LABEL, _tAxis);
}

/**
 * Build the group of widgets for one texture axis. They are only active while
 * the checkbox in the title is checked.
 *
 * @param          widgets    The widgets.
 * @param          area       The place.
 * @param          title      Title of the group.
 * @param          alignTitle Title of the group for the alignment row/column.
 * @param          refTitle   Title of the group for the reference row/column.
 * @param [in,out] axis       The values.
 */
void
SetScaleDialog::BuildAxis(DialogWidgets& widgets,
                          ui::Rect area,
                          const char *title,
                          const char *alignTitle,
                          const char *refTitle,
                          Axis& axis)
{
   mu_Context& mu = widgets.ui.mu();
   mu_push_id(&mu, title, int(strlen(title)));
   area = widgets.Group(area, area.h, title, &axis.apply);
   widgets.enabled = axis.apply;
   {
      // Widgets for specifying the scaling.
      ui::Rect group = widgets.Group(area, widgets.GroupHeight(2), DIALOG_SET_SCALE_METHOD_FRAME_TITLE);
      const auto method = [&](const char *text, bool naturalScale, float& value)
      {
         ui::Rect line = widgets.CutLine(group);
         widgets.Radio(ui::cutLeft(line, line.w / 2), text, axis.naturalScale, naturalScale);
         widgets.enabled = axis.apply && axis.naturalScale == naturalScale;
         widgets.Spin(line, text, value, 1);
         widgets.enabled = axis.apply;
      };
      method(DIALOG_SET_SCALE_NATURAL_OPT_LABEL, true, axis.scale);
      method(DIALOG_SET_SCALE_TILES_OPT_LABEL, false, axis.tiles);
   }
   widgets.Slice(area, alignTitle, axis.alignSlice);
   widgets.RefSlice(area, refTitle, axis.useRefSlice, axis.refSlice);
   widgets.enabled = true;
   mu_pop_id(&mu);
}

/**
 * Get the arguments for the visitor from the values of the widgets.
 *
 * @return The arguments. They point to this object.
 */
SetScaleDialog::SetScaleVisitor::SliceArgs
SetScaleDialog::Axis::GetArgs() const
{
   return { &alignSlice, useRefSlice ? &refSlice : nullptr,
            naturalScale, naturalScale ? scale : tiles };
}

/**
 * Set some of the values.
 *
 * @param scale Texture scaling.
 * @param tiles Texture tiles.
 */
void
SetScaleDialog::Axis::Populate(float scale,
                               float tiles)
{
   this->scale = DialogWidgets::RoundFactor(scale);
   this->tiles = DialogWidgets::RoundFactor(tiles);
   // A field that is being edited would keep its text.
   GlobalPluginUi().ui().field.id = 0;
}

/**
 * Handler for the Apply logic for this dialog. Apply the specified scaling to
 * the selected mesh entities.
 *
 * @return true if any meshes are selected, false otherwise.
 */
bool
SetScaleDialog::Apply()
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

   // See if we're going to be affecting the S and/or T texture axis.
   if (!_sAxis.apply && !_tAxis.apply)
   {
      // Not affecting either, so bail out.
      return true;
   }

   const SetScaleVisitor::SliceArgs row = _sAxis.GetArgs();
   const SetScaleVisitor::SliceArgs col = _tAxis.GetArgs();

   // Let Radiant know the name of the operation responsible for the changes
   // that are about to happen.
   UndoableCommand undo(_triggerCommand.c_str());

   // Apply the specified scaling to every selected mesh.
   SmartPointer<SetScaleVisitor> scaleVisitor(new SetScaleVisitor(_sAxis.apply ? &row : nullptr,
                                                             _tAxis.apply ? &col : nullptr));
   GlobalSelectionSystem().foreachSelected(*scaleVisitor);

   // Done!
   return true;
}

/**
 * Allow an external caller to set some of the S-axis entries.
 *
 * @param scale Texture scaling.
 * @param tiles Texture tiles.
 */
void
SetScaleDialog::PopulateSWidgets(float scale,
                                 float tiles)
{
   // Use the texture info to populate some of our widgets.
   _sAxis.Populate(scale, tiles);
}

/**
 * Allow an external caller to set some of the T-axis entries.
 *
 * @param scale Texture scaling.
 * @param tiles Texture tiles.
 */
void
SetScaleDialog::PopulateTWidgets(float scale,
                                 float tiles)
{
   // Use the texture info to populate some of our widgets.
   _tAxis.Populate(scale, tiles);
}
