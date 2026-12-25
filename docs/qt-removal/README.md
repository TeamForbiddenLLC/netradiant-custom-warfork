# Removing Qt and OpenGL from the editor

Work packages, one file each. This directory is deleted when the work is finished.

- Waves 0 to 3 are finished: the editor runs on `libs/shell` and `libs/ui`, without Qt. Everything except the plugins is ported.
- Wave 4: 4A bobtoolz, 4B meshtex, 4C other plugins. The plugin interface, SunPlug and brushexport are finished
- Wave 5: 5A removal of the leftovers, 5B review against the Qt editor

## Rules

- Work only in your own worktree (`worktree.sh PACKAGE`), on its branch `mu/PACKAGE`. Commit there. Never push, never touch other worktrees.
- Edit only the files your package owns. If something else has to change, describe it in your report. `Makefile`: only add lines for your new files.
- Keep the logic of existing code, replace what has to be replaced. No unrelated cleanups, no `#ifdef` for old and new.
- Labels, order, shortcuts, defaults and undo names stay the same.
- Code style: tabs, spaces inside parentheses `f( x )`, `{` on the line of the function, attached `else{`. C++20 without exceptions and RTTI. Comments only where the code does not explain itself.
- Build with `docs/qt-removal/make.sh TARGET...` (2 jobs, as others build at the same time).
- Run tests with `MTL_DEBUG_LAYER=1`. A test that fails is reported as failing. Do not loosen a test or a comparison limit to make it pass.
- Temporary files go to your scratch directory, not into the repository.
- A class name that exists in two source files is a silent error of the linker: put local classes into an unnamed namespace.
- Only modal dialogs that block in Qt block here too.
- Commit messages end with the attribution line you are given.

## The new editor

- `libs/ui/README.md` explains the interface library. The most important rule: build functions only build. Whatever changes the scene, opens
  a dialog or takes long goes into `ui.post( ... )`.
- `radiant/panel.h`: `Panel` (content of a page) and `ToolWindow` (window that stays open while the views are used: Escape, Return, saved place).
  `RotateDialog` in `radiant/select.cpp` is a small example with its test `interface/tools-transform.txt`.
- `Spinner_build()` in `radiant/dialog.h`: spin box with steps that depend on the value and a label that can be dragged, like the ones of the Qt editor.
- `radiant/textureentry.h`: names for the autocompletion of texture fields, for example `GlobalTextureEntryCompletion::instance().suggestions()`. `radiant/groupdialog.h`: pages of the side panel.
- `radiant/browserwidgets.h`: scroll bar and directory tree; `radiant/filebrowser.h`: view of thumbnails; `radiant/nonmodal.h`: fields that show and change the selection.
- `Ui::postFirst()`: for a field that is left by a click, so that its value belongs to what was selected before.
- `radiant/viewwidget.h`: base class of drawn views, with their mouse input. `libs/gtkutil/cursor.h`: motion that is handled later, frozen pointer.
- `include/ipluginui.h`: windows of plugins. `contrib/sunplug/sunplug.cpp` has a small modal dialog, `contrib/brushexport/interface.cpp` a window that stays
  open. Plugins are linked with `libui` and use the `ui::Ui` of the editor. They can't use anything else of `radiant/` or `libs/shell`.
- `radiant/dialog.h`: `Dialog` made of `DialogForm`s with import and export functions, used by the preferences. `ui::beginDialog`, `Ui::runModal` for others.
- `radiant/gtkmisc.h`, `libs/gtkutil/{menu,toolbar}.h`: menus and toolbars are data, connected to commands by name.
- Files that are not ported are in the repository, but not compiled: `git grep -lP '\bQ[A-Z]\w+'`. The complete Qt editor is in
  `../netradiant-qt-reference`, for reading and running. Never change anything there.

## Tests

- `regression_tests/radiant/interface/*.txt`: scripts that press what the user sees and expect something. Add your own. The commands are
  listed at the top of `radiant/script.cpp`. Run: `SCRIPTS=regression_tests/radiant/interface regression_tests/radiant/rendering/run.sh install OUTPUT [script...]`
- `regression_tests/radiant/rendering/run.sh install OUTPUT [script...]` runs the scripts that were also run in the Qt editor, and
  `compare.py REFERENCE OUTPUT --out DIR` compares screenshots and maps. The reference is `../netradiant-qt-reference/reference-output`.
  All 10 maps in `edits` have to be identical. The views differ in text (other font and size), nothing else.
  Set `WARFORK_DATA=/Users/michaelpollind/Documents/warfork-testing/basewf` (read only).
- `make.sh editor-test` runs all interface scripts. They all pass now and still have to at the end.
- Look at your screenshots and at the ones of the Qt editor in `../netradiant-qt-reference/reference-output/panels`: same content, order and proportions; the exact look is that of `libs/ui`. Do not open windows: scripts run without one.
- `ui-test`, `gfx-test` and `shell-test` are targets of `make.sh` for the libraries.

## Report

What is done, what is not, decisions that others depend on, changes needed in files you don't own, results of each check with numbers,
and anything you noticed that looks wrong in the original.
