# Removing Qt and OpenGL from the editor

Work packages, one file each. This directory is deleted when the work is finished.

- Wave 0: drawing interface `libs/gfx/draw.h`, reference scripts in `regression_tests/radiant/rendering`
- Wave 1: [1A convert the drawing code](1A-convert-drawing.md), [1B RI implementation](1B-ri-drawing.md)
- Wave 2: the editor switches to `libs/shell` and `libs/ui`; 2A 2D views, 2B camera, 2C preferences and dialogs
- Wave 3: 3A entity inspector, 3B texture browser, 3C surface inspector, 3D model and prefab browsers, 3E layers, issues,
  console, filters, 3F remaining dialogs
- Wave 4: plugin interface; 4A bobtoolz, 4B meshtex, 4C other plugins
- Wave 5: 5A removal of the leftovers, 5B review against the Qt editor

## Rules

- Work only in your own worktree (`worktree.sh PACKAGE`), on its branch `mu/PACKAGE`. Commit there. Never push, never touch other worktrees.
- Edit only the files your package owns. If something else has to change, describe it in your report. `Makefile`: only add lines for your new files.
- Keep the logic of existing code, replace what has to be replaced. No unrelated cleanups, no `#ifdef` for old and new.
- Labels, order, shortcuts, defaults and undo names stay the same.
- Code style: tabs, spaces inside parentheses `f( x )`, `{` on the line of the function, attached `else{`. C++20 without exceptions and RTTI. Comments only where the code does not explain itself.
- Build with `docs/qt-removal/make.sh TARGET...` (2 jobs, as others build at the same time).
- Run tests with `MTL_DEBUG_LAYER=1`. A test that fails is reported as failing. Do not loosen a test or a comparison limit to make it pass.
- Commit messages end with the attribution line you are given.

## Comparing with the Qt editor

`regression_tests/radiant/rendering/run.sh INSTALLDIR OUTPUT [script...]` drives the editor with `scripts/*.txt`, and
`compare.py REFERENCE OUTPUT --out DIR` compares screenshots and maps. See the comments in both. All scripts together take about 10 s.

## Report

What is done, what is not, decisions that others depend on, changes needed in files you don't own, results of each check with numbers,
and anything you noticed that looks wrong in the original.
