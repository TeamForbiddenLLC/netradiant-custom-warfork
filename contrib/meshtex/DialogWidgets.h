/**
 * @file DialogWidgets.h
 * Declares the DialogWidgets class.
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

#pragma once

#include "ipluginui.h"

#include "MeshEntity.h"

/**
 * The widgets that the dialogs of this plugin are made of. An instance is only
 * used while a dialog is being built. Widgets built while "enabled" is false
 * look faded, and can't be used.
 *
 * @ingroup meshtex-ui
 */
class DialogWidgets
{
private: // private constants

   /**
    * Factors are between -FACTOR_MAX and FACTOR_MAX.
    */
   static constexpr double FACTOR_MAX = 999;

   static constexpr int FACTOR_DECIMALS = 3;

public: // public methods

   DialogWidgets(ui::Ui& ui);

   /// @name Layout
   //@{
   ui::Rect CutLine(ui::Rect& area) const;
   int GroupHeight(int lines) const;
   ui::Rect Group(ui::Rect& area,
                  int height,
                  const char *title,
                  bool *checked = nullptr);
   //@}
   /// @name Widgets
   //@{
   void Label(const ui::Rect& rect,
              const char *text);
   void Check(const ui::Rect& rect,
              const char *text,
              bool& value);
   void Radio(const ui::Rect& rect,
              const char *text,
              bool& value,
              bool option);
   void Spin(const ui::Rect& rect,
             const char *name,
             float& value,
             float step);
   void Spin(const ui::Rect& rect,
             const char *name,
             int& value);
   static float RoundFactor(double factor);
   //@}
   /// @name Groups for the choice of rows and columns
   //@{
   void Slice(ui::Rect& area,
              const char *title,
              MeshEntity::SliceDesignation& slice);
   void RefSlice(ui::Rect& area,
                 const char *title,
                 bool& use,
                 MeshEntity::RefSliceDescriptor& refSlice);
   //@}

private: // private methods

   void SliceLine(const ui::Rect& line,
                  MeshEntity::SliceDesignation& slice);
   void Spin(const ui::Rect& rect,
             const char *name,
             double& value,
             const SpinnerOptions& options);
   void FadeDisabled(const ui::Rect& rect);

public: // public member vars

   ui::Ui& ui;

   /**
    * State of the widgets that are built next.
    */
   bool enabled;
};
