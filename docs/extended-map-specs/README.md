# Extended map file specifications

Specifications for extensions to the Quake 3 family text `.map` format that
MakeRadiant reads and writes — extended primitives and entity-based map features.
They are written as standalone format documents so that other editors, compilers,
and tools can implement compatible readers and writers.

- [trisoupDef](trisoupDef.md) — `trisoupDef` primitive: a polygon mesh surface
  stored as an OBJ-flavoured block inside a map entity, with exact polygon
  loops, quad diagonal choices, per-corner UVs and normals, and authored
  collision type.
- [misc_prefab](misc_prefab.md) — `misc_prefab` reference entity: how a compiler
  resolves a prefab `.map` source and expands it into filtered, namespaced,
  transformed ordinary entities and primitives at map load time.
