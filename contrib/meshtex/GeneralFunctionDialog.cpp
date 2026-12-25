/**
 * @file GeneralFunctionDialog.cpp
 * Implements the GeneralFunctionDialog class.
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
#include "GeneralFunctionDialog.h"
#include "PluginUIMessages.h"

#include "iundo.h"


/**
 * Constructor. See MeshEntity::GeneralFunction for details of how these
 * arguments are interpreted.
 *
 * @param sFactors      Factors to determine the S texture coords; NULL if S
 *                      axis unaffected.
 * @param tFactors      Factors to determine the T texture coords; NULL if T
 *                      axis unaffected.
 * @param alignRow      Pointer to zero-point row; if NULL, row 0 is assumed.
 * @param alignCol      Pointer to zero-point column; if NULL, column 0 is
 *                      assumed.
 * @param refRow        Pointer to reference row description, including how
 *                      to use the reference; NULL if no reference.
 * @param refCol        Pointer to reference column description, including
 *                      how to use the reference; NULL if no reference.
 * @param surfaceValues true if calculations are for S/T values on the mesh
 *                      surface; false if calculations are for S/T values at
 *                      the control points.
 */
GeneralFunctionDialog::GeneralFunctionVisitor::GeneralFunctionVisitor(
   const MeshEntity::GeneralFunctionFactors *sFactors,
   const MeshEntity::GeneralFunctionFactors *tFactors,
   const MeshEntity::SliceDesignation *alignRow,
   const MeshEntity::SliceDesignation *alignCol,
   const MeshEntity::RefSliceDescriptor *refRow,
   const MeshEntity::RefSliceDescriptor *refCol,
   bool surfaceValues) :
   _sFactors(sFactors),
   _tFactors(tFactors),
   _alignRow(alignRow),
   _alignCol(alignCol),
   _refRow(refRow),
   _refCol(refCol),
   _surfaceValues(surfaceValues)
{
}

/**
 * Visitor action; invoke MeshEntity::GeneralFunction on a mesh.
 *
 * @param [in,out] meshEntity The mesh.
 *
 * @return true.
 */
bool
GeneralFunctionDialog::GeneralFunctionVisitor::Execute(MeshEntity& meshEntity) const
{
   meshEntity.GeneralFunction(_sFactors, _tFactors,
                              _alignRow, _alignCol, _refRow, _refCol,
                              _surfaceValues);
   return true;
}

/**
 * Constructor.
 *
 * @param key The unique key identifying this dialog.
 */
GeneralFunctionDialog::GeneralFunctionDialog(const std::string& key) :
   GenericDialog(key, DIALOG_GEN_FUNC_TITLE, { 200, 80, 980, 314 }),
   _surfaceValues(true),
   _sApply(true),
   _tApply(true),
   _sFactors{ .oldValue = 1 },
   _tFactors{ .oldValue = 1 },
   _alignRow{ false, 0 },
   _alignCol{ false, 0 },
   _useRefRow(true),
   _useRefCol(true),
   _refRow{ { false, 0 }, true },
   _refCol{ { false, 0 }, true },
   _nullVisitor(new MeshVisitor())
{
}

/**
 * Destructor.
 */
GeneralFunctionDialog::~GeneralFunctionDialog()
{
}

/**
 * Build the contained widgets.
 *
 * @param widgets The widgets.
 * @param area    The place.
 */
void
GeneralFunctionDialog::BuildWidgets(DialogWidgets& widgets,
                                    ui::Rect area)
{
   ui::Ui& ui = widgets.ui;
   // Everything except the equations is in two columns in the middle.
   const int columnWidth = std::min(ui.px(250), area.w / 2);
   const auto cutColumns = [&](int height)
   {
      ui::Rect rect = ui::cutTop(area, height);
      ui::cutLeft(rect, rect.w / 2 - columnWidth);
      return std::pair(ui::cutLeft(rect, columnWidth - ui.px(4)),
                       ui::Rect{ rect.x + ui.px(4), rect.y, columnWidth - ui.px(4), rect.h });
   };

   // Mutually exclusive "Surface values" and "Control values" radio buttons.
   {
      auto [left, right] = cutColumns(ui.rowHeight());
      widgets.Radio(left, DIALOG_GEN_FUNC_SURFACE_VALUES, _surfaceValues, true);
      widgets.Radio(right, DIALOG_GEN_FUNC_CONTROL_VALUES, _surfaceValues, false);
   }
   ui::cutTop(area, ui.px(4));
   ui.drawRect(ui::cutTop(area, 1), ui.theme().border);
   ui::cutTop(area, ui.px(5));

   // Rows of factors. All the other widgets on a row are only active when its
   // checkbox is checked.
   const auto equation = [&](const char *name, bool& apply, MeshEntity::GeneralFunctionFactors& factors)
   {
      const struct { const char *label; float& value; } data[] = {
         { name, factors.oldValue },
         { DIALOG_GEN_FUNC_OLD_S_LABEL, factors.rowDistance },
         { DIALOG_GEN_FUNC_ROW_DIST_LABEL, factors.colDistance },
         { DIALOG_GEN_FUNC_COL_DIST_LABEL, factors.rowNumber },
         { DIALOG_GEN_FUNC_ROW_NUM_LABEL, factors.colNumber },
         { DIALOG_GEN_FUNC_COL_NUM_LABEL, factors.constant },
      };
      ui::Rect line = widgets.CutLine(area);
      mu_push_id(&ui.mu(), name, int(strlen(name)));
      widgets.Check(ui::cutLeft(line, ui.px(22)), "", apply);
      widgets.enabled = apply;
      int spinWidth = line.w;
      for (const auto& [label, value] : data)
      {
         spinWidth -= ui.font().width(label);
      }
      spinWidth /= std::size(data);
      for (const auto& [label, value] : data)
      {
         widgets.Label(ui::cutLeft(line, ui.font().width(label)), label);
         widgets.Spin(ui::cutLeft(line, spinWidth), label, value, .01f);
      }
      widgets.enabled = true;
      mu_pop_id(&ui.mu());
   };
   equation(DIALOG_GEN_FUNC_S_FUNC_LABEL, _sApply, _sFactors);
   equation(DIALOG_GEN_FUNC_T_FUNC_LABEL, _tApply, _tFactors);

   // Widgets for specifying the alignment and reference row & column.
   auto [left, right] = cutColumns(area.h);
   widgets.Slice(left, DIALOG_GEN_FUNC_COL_ALIGN_FRAME_LABEL, _alignCol);
   widgets.RefSlice(left, DIALOG_GEN_FUNC_REF_ROW_FRAME_LABEL, _useRefRow, _refRow);
   widgets.Slice(right, DIALOG_GEN_FUNC_ROW_ALIGN_FRAME_LABEL, _alignRow);
   widgets.RefSlice(right, DIALOG_GEN_FUNC_REF_COL_FRAME_LABEL, _useRefCol, _refCol);
}

/**
 * Handler for the Apply logic for this dialog. Apply the specified equations
 * to the selected mesh entities.
 *
 * @return true if any meshes are selected, false otherwise.
 */
bool
GeneralFunctionDialog::Apply()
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
   if (!_sApply && !_tApply)
   {
      // Not affecting either, so bail out.
      return true;
   }

   // Let Radiant know the name of the operation responsible for the changes
   // that are about to happen.
   UndoableCommand undo(_triggerCommand.c_str());

   // Apply the specified equation to every selected mesh.
   SmartPointer<GeneralFunctionVisitor> funcVisitor(
      new GeneralFunctionVisitor(_sApply ? &_sFactors : nullptr,
                                 _tApply ? &_tFactors : nullptr,
                                 &_alignRow, &_alignCol,
                                 _useRefRow ? &_refRow : nullptr,
                                 _useRefCol ? &_refCol : nullptr,
                                 _surfaceValues));
   GlobalSelectionSystem().foreachSelected(*funcVisitor);

   // Done!
   return true;
}
