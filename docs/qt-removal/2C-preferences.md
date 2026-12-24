# 2C: preferences, shortcuts, themes

The step before converted the files quickly and only checked what the comparison scripts do. Compare every function with the original in
`../netradiant-qt-reference/radiant`, find what got lost or behaves differently, fix it, and add interface tests for it.

Owned: `radiant/{dialog,preferences,commands,theme,colors,gtkmisc,mru,help,url,preferencedictionary}.*`, `radiant/main.cpp`,
`libs/gtkutil/{accelerator,menu,toolbar,messagebox,filechooser,clipboard}.*`, new `regression_tests/radiant/interface/{preferences,shortcuts,menus,colours,startup}*.txt`

To write:

- The shortcut editor, `DoCommandListDlg()`: list of commands with search, double click on a shortcut waits for the new key, conflicts ask which one to
  keep, reset. It also wrote `commandlist.txt`. The original is in `radiant/commands.cpp` of the Qt editor. The placeholder is in `radiant/unported.cpp`
- Setting "Input widgets font size" (`g_GuiFontOffset`) has no effect. Make it work at the next start if it can't change at run time
- Tooltips of preferences that the original had

Check in particular:

- Every page and field of the preferences against the original: name, order, range, decimals, dependencies between fields, OK and Cancel, "Clean"
- Path fields, `Dialog` with Enter and Escape, scrolling of long pages, small windows
- Existing `shortcuts.ini`, `local.pref` and `global.pref` load, including shortcuts with keypad and special keys, and settings of modules that aren't loaded are kept
- Game selection at startup, startup messages (`main.cpp`), a missing engine path, command line arguments
- Menus: all items, order, mnemonics, shown shortcuts, check marks and radio groups, recent files, right click on toolbars (show and hide buttons),
  right click and "keep open" on menu items (`Menu_build` calculates their place, which nobody tested), filter bar right clicks
- GUI themes, colour themes from `themes/_colors`, colour dialogs; icons in light themes
- Clipboard: copy and paste of brushes (offscreen it stays in the process)
