/**
 * @file GenericDialog.cpp
 * Implements the GenericDialog class.
 * @ingroup generic-ui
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

#include "GenericDialog.h"


/**
 * Constructor. The window is created when it is shown the first time. Note
 * that as this is a protected method, GenericDialog objects cannot be created
 * directly; only subclasses of GenericDialog can be created.
 *
 * @param key   Unique key to identify this dialog.
 * @param title Title of the window.
 * @param place Default place of the window, in units of the interface.
 */
GenericDialog::GenericDialog(const std::string& key,
                             const char *title,
                             const ui::Rect& place) :
   _key(key),
   _title(title),
   _place(place),
   _window(nullptr)
{
}

/**
 * Virtual destructor.
 */
GenericDialog::~GenericDialog()
{
   // the window is owned by the editor
}

/**
 * Get the unique key that identifies this dialog.
 *
 * @return The key.
 */
const std::string&
GenericDialog::GetKey() const
{
   return _key;
}

/**
 * Raise this dialog window to the top of the window stack.
 */
void
GenericDialog::Raise()
{
   // Don't bother if not visible.
   if (_window != nullptr && _window->shown())
   {
      _window->show();
   }
}

/**
 * Make this dialog window visible and foreground.
 *
 * @param triggerCommand The command token that summoned the dialog.
 */
void
GenericDialog::Show(const std::string& triggerCommand)
{
   // Remember the command token that summoned the dialog; subclasses can make
   // use of this information.
   _triggerCommand = triggerCommand;
   if (_window == nullptr)
   {
      _window = &GlobalPluginUi().createWindow(*this, ("!meshTex" + _key).c_str(),
                                               _title, _place);
   }
   // Show the window, at the top of the stack.
   _window->show();
}

/**
 * Hide this dialog window.
 */
void
GenericDialog::Hide()
{
   if (_window != nullptr)
   {
      _window->hide();
   }
}

/**
 * Default handler for Apply logic. This method should be overridden by
 * subclass implementations that need to execute some logic when OK or Apply
 * is clicked. The return value should be the success of that logic. A
 * successful OK will cause the window to be hidden.
 *
 * @return true if the apply logic executed; always the case in this skeleton
 *         implementation.
 */
bool
GenericDialog::Apply()
{
   // Default logic does nothing.
   return true;
}

/**
 * Build the content of the window: the widgets of the subclass, and the buttons
 * below them.
 *
 * @param ui   The user interface of the editor.
 * @param rect The place.
 */
void
GenericDialog::build(ui::Ui& ui,
                     const ui::Rect& rect)
{
   ui::Rect area = ui::inset(rect, ui.px(4));
   ui::Rect buttons = ui::cutBottom(area, ui.rowHeight());
   if (_window->active())
   {
      // Escape closes the window, but keeps a number that is being edited. The
      // field would restore its original text.
      for (const ui::Event& event : ui.events())
      {
         if (event.type == ui::Event::KeyDown && event.key.code == ui::KeyEscape)
         {
            ui.field.id = 0;
         }
      }
   }
   DialogWidgets widgets(ui);
   BuildWidgets(widgets, area);

   // From right to left.
   const auto button = [&](const char *text)
   {
      mu_layout_set_next(&ui.mu(), ui::cutRight(buttons, ui.px(80)), 0);
      ui::cutRight(buttons, ui.px(6));
      return ui::button(ui, text);
   };
   if (button("Cancel"))
   {
      ui.post([this]{ Hide(); });
   }
   if (button("Apply"))
   {
      ui.post([this]{ Apply(); });
   }
   if (button("OK"))
   {
      ui.post([this]{ accept(); });
   }
}

/**
 * Return is the same as the OK button.
 *
 * @return true.
 */
bool
GenericDialog::usesReturn() const
{
   return true;
}

/**
 * Typed keys go to the first number, not to the shortcuts of the editor.
 *
 * @return true.
 */
bool
GenericDialog::startsWithField() const
{
   return true;
}

/**
 * Action of the OK button: run the Apply logic, and hide the window if that was
 * successful.
 */
void
GenericDialog::accept()
{
   if (Apply())
   {
      Hide();
   }
}
