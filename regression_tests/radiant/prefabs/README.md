# Prefab developer tests

The editor-only prefab system can be checked without interacting with the GUI using the developer self-test hook:

```text
radiant.exe -prefabtest <report.txt> <host.map>
```

The hook loads the host map normally, inspects the live scene, writes PASS/FAIL lines to the report, saves a round-trip copy as `<report.txt>.roundtrip.map`, and exits with code 0/1. The round-trip map must contain only `misc_prefab` reference blocks (no brushes or entities from the prefab sources).

`run_prefab_tests.ps1 -RadiantExe <path-to-radiant.exe> -HostMapDir <dir>` runs all `host_*.map` files in a directory and requires `SUMMARY 0 failures`.

## Test material

- `C:\Users\German\Documents\My Games\Warfork 2.1\basewf\models\mapobjects\wdm16\source\*.map` contains standard prefab source candidates; matching `.ase` files are in `...\wdm16\*.ase`.
- `studies/prefab-test/` (local, ignored) contains generated host maps used during development: single/multiple prefab instances, rotations/uniform scale, missing sources, and `pairs_host.map` with all 26 matching `.map`/`.ase` pairs.
- `studies/prefab-filtered-keys.md` lists the keys currently dropped by the v1 import allowlist (for later review).
- `docs/extended-map-specs/misc_prefab.md` is the import specification for implementing `misc_prefab` expansion in `makebsp`.

## Important comparison notes

`makebsp -map2ase` exports only planar/trisoup draw surfaces and skips `MST_PATCH` surfaces and any surface whose shader has `surfaceparm nodraw` (`q3map/map2model.c`, `ClassifySurface`). Surface counts between prefab source brushes and `.ase` therefore never match; compare shader sets and non-patch vertex positions instead.
