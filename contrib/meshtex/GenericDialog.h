/**
 * @file GenericDialog.h
 * Declares the GenericDialog class.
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

#pragma once

#include <string>

#include "RefCounted.h"

#include "DialogWidgets.h"


/**
 * Framework for a basic dialog window with OK/Apply/Cancel buttons. It stays
 * open while the user works in the views.
 *
 * A subclass should handle building the contained widgets and customizing the
 * Apply logic. The values of the widgets are its member variables, so they are
 * kept while the window is hidden.
 *
 * @ingroup generic-ui
 */
class GenericDialog : public RefCounted, private PluginWindow
{
protected: // protected methods

   /// @name Lifecycle
   //@{
   GenericDialog(const std::string& key,
                 const char *title,
                 const ui::Rect& place);
   virtual ~GenericDialog();
   //@}

private: // private methods

   /// @name Unimplemented to prevent copy/assignment
   //@{
   GenericDialog(const GenericDialog&);
   const GenericDialog& operator=(const GenericDialog&);
   //@}

public: // public methods

   /// @name Interrogation
   //@{
   const std::string& GetKey() const;
   //@}
   /// @name Window management
   //@{
   virtual void Raise();
   virtual void Show(const std::string& triggerCommand);
   virtual void Hide();
   //@}
   /// @name Button logic
   //@{
   virtual bool Apply();
   //@}

protected: // protected methods

   /// @name Window content
   //@{
   virtual void BuildWidgets(DialogWidgets& widgets,
                             ui::Rect area) = 0;
   //@}

private: // private methods

   /// @name PluginWindow implementation
   //@{
   void build(ui::Ui& ui,
              const ui::Rect& rect) override;
   bool usesReturn() const override;
   bool startsWithField() const override;
   void accept() override;
   //@}

protected: // protected member vars

   /**
    * Unique key for this dialog.
    */
   const std::string _key;

   /**
    * Command token that most recently summoned this dialog.
    */
   std::string _triggerCommand;

private: // private member vars

   /**
    * Title of the window.
    */
   const char *_title;

   /**
    * Default place of the window, in units of the interface.
    */
   const ui::Rect _place;

   /**
    * The window; NULL until it is shown the first time.
    */
   IToolWindow *_window;
};
