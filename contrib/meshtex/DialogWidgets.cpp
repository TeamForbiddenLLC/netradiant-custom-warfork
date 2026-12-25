/**
 * @file DialogWidgets.cpp
 * Implements the DialogWidgets class.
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

#include "DialogWidgets.h"
#include "PluginUIMessages.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>


/**
 * Constructor.
 *
 * @param ui The user interface of the editor.
 */
DialogWidgets::DialogWidgets(ui::Ui& ui) :
   ui(ui),
   enabled(true)
{
}

/**
 * Take the place of one line of widgets from the top of an area.
 *
 * @param [in,out] area The area.
 *
 * @return The place.
 */
ui::Rect
DialogWidgets::CutLine(ui::Rect& area) const
{
   const ui::Rect line = ui::cutTop(area, ui.rowHeight());
   ui::cutTop(area, ui.style().spacing);
   return line;
}

/**
 * Get the height of a group.
 *
 * @param lines The number of lines below the title.
 *
 * @return The height, including the space below the group.
 */
int
DialogWidgets::GroupHeight(int lines) const
{
   return (lines + 1) * (ui.rowHeight() + ui.style().spacing) + ui.px(12);
}

/**
 * Take the place of a group from the top of an area, and draw its frame and
 * title.
 *
 * @param [in,out] area    The area.
 * @param          height  The height, see GroupHeight.
 * @param          title   The title.
 * @param [in,out] checked State of the checkbox in the title; NULL if none.
 *
 * @return The place for the content.
 */
ui::Rect
DialogWidgets::Group(ui::Rect& area,
                     int height,
                     const char *title,
                     bool *checked)
{
   ui::Rect rect = ui::cutTop(area, height);
   ui::cutBottom(rect, ui.px(4));
   ui.drawBox(rect, ui.theme().border);
   rect = ui::inset(rect, ui.px(4));
   const ui::Rect line = CutLine(rect);
   if (checked != nullptr)
   {
      Check(line, title, *checked);
   }
   else
   {
      Label(line, title);
   }
   return rect;
}

/**
 * Text.
 *
 * @param rect The place.
 * @param text The text.
 */
void
DialogWidgets::Label(const ui::Rect& rect,
                     const char *text)
{
   ui.drawText(rect, text, enabled ? ui.theme().text : ui.theme().textDisabled);
}

/**
 * Checkbox.
 *
 * @param          rect  The place.
 * @param          text  The label, unique in its group.
 * @param [in,out] value The state.
 */
void
DialogWidgets::Check(const ui::Rect& rect,
                     const char *text,
                     bool& value)
{
   // A disabled checkbox changes a copy.
   bool copy = value;
   mu_layout_set_next(&ui.mu(), rect, 0);
   ui::checkbox(ui, text, enabled ? value : copy);
   FadeDisabled(rect);
}

/**
 * One of two radio buttons for a boolean value.
 *
 * @param          rect   The place.
 * @param          text   The label, unique in its group.
 * @param [in,out] value  The value.
 * @param          option The value that this button stands for.
 */
void
DialogWidgets::Radio(const ui::Rect& rect,
                     const char *text,
                     bool& value,
                     bool option)
{
   int current = value;
   mu_layout_set_next(&ui.mu(), rect, 0);
   if (ui::radio(ui, text, current, option) && enabled)
   {
      value = option;
   }
   FadeDisabled(rect);
}

/**
 * Spin box for a factor.
 *
 * @param          rect  The place.
 * @param          name  Unique name in its group.
 * @param [in,out] value The value.
 * @param          step  The step.
 */
void
DialogWidgets::Spin(const ui::Rect& rect,
                    const char *name,
                    float& value,
                    float step)
{
   double number = value;
   Spin(rect, name, number, { .min = -FACTOR_MAX, .max = FACTOR_MAX, .decimals = FACTOR_DECIMALS, .step = step });
   value = RoundFactor(number);
}

/**
 * Spin box for a row or column number.
 *
 * @param          rect  The place.
 * @param          name  Unique name in its group.
 * @param [in,out] value The value.
 */
void
DialogWidgets::Spin(const ui::Rect& rect,
                    const char *name,
                    int& value)
{
   double number = value;
   Spin(rect, name, number, { .min = 0, .max = 30, .step = 1 });
   value = std::clamp(number, 0., 30.);
}

/**
 * Make a factor valid.
 *
 * @param factor The factor.
 *
 * @return The factor in the allowed range, with the precision of the spin box.
 */
float
DialogWidgets::RoundFactor(double factor)
{
   char buffer[32];
   snprintf(buffer, sizeof(buffer), "%.*f", FACTOR_DECIMALS, std::clamp(factor, -FACTOR_MAX, FACTOR_MAX));
   return strtod(buffer, nullptr);
}

/**
 * Group for choosing a row or column.
 *
 * @param [in,out] area  The area to take the place from.
 * @param          title The title.
 * @param [in,out] slice The choice.
 */
void
DialogWidgets::Slice(ui::Rect& area,
                     const char *title,
                     MeshEntity::SliceDesignation& slice)
{
   mu_push_id(&ui.mu(), title, int(strlen(title)));
   ui::Rect group = Group(area, GroupHeight(1), title);
   SliceLine(CutLine(group), slice);
   mu_pop_id(&ui.mu());
}

/**
 * Group for choosing a reference row or column and its usage.
 *
 * @param [in,out] area     The area to take the place from.
 * @param          title    The title.
 * @param [in,out] use      true if there is a reference.
 * @param [in,out] refSlice The choice.
 */
void
DialogWidgets::RefSlice(ui::Rect& area,
                        const char *title,
                        bool& use,
                        MeshEntity::RefSliceDescriptor& refSlice)
{
   mu_push_id(&ui.mu(), title, int(strlen(title)));
   ui::Rect group = Group(area, GroupHeight(2), title, &use);
   const bool groupEnabled = enabled;
   enabled = groupEnabled && use;
   SliceLine(CutLine(group), refSlice.designation);
   Check(CutLine(group), DIALOG_SET_SCALE_REF_TOTAL_OPT_LABEL, refSlice.totalLengthOnly);
   enabled = groupEnabled;
   mu_pop_id(&ui.mu());
}

/**
 * Widgets for choosing either a number or the last row or column.
 *
 * @param          line  The place.
 * @param [in,out] slice The choice.
 */
void
DialogWidgets::SliceLine(const ui::Rect& line,
                         MeshEntity::SliceDesignation& slice)
{
   ui::Rect rest = line;
   Radio(ui::cutLeft(rest, ui.px(24)), "", slice.maxSlice, false);
   const bool lineEnabled = enabled;
   enabled = lineEnabled && !slice.maxSlice;
   Spin(ui::cutLeft(rest, ui.px(60)), "number", slice.index);
   enabled = lineEnabled;
   Radio(ui::cutRight(rest, ui.px(50)), DIALOG_SET_SCALE_MAX_OPT_LABEL, slice.maxSlice, true);
}

/**
 * Spin box, or a field that only shows the value if disabled.
 *
 * @param          rect    The place.
 * @param          name    Unique name in its group.
 * @param [in,out] value   The value. It may be out of range while it is edited.
 * @param          options Range and step.
 */
void
DialogWidgets::Spin(const ui::Rect& rect,
                    const char *name,
                    double& value,
                    const SpinnerOptions& options)
{
   // A radio button or checkbox may have the same name.
   const std::string id = std::string("!") + name;
   mu_layout_set_next(&ui.mu(), rect, 0);
   if (enabled)
   {
      GlobalPluginUi().spinner(ui, id.c_str(), value, options, {});
   }
   else
   {
      char buffer[32];
      snprintf(buffer, sizeof(buffer), "%.*f", options.decimals, value);
      std::string text(buffer);
      ui::textField(ui, id, text, { .enabled = false });
   }
}

/**
 * Cover a widget with the color of the window if it is disabled.
 *
 * @param rect The place of the widget.
 */
void
DialogWidgets::FadeDisabled(const ui::Rect& rect)
{
   if (!enabled)
   {
      ui::Color color = ui.theme().window;
      color.a = 150;
      ui.drawRect(rect, color);
   }
}
