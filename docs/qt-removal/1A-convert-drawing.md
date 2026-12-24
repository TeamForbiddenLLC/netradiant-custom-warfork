# 1A. Convert the drawing code to gfx::DrawContext

**Goal:** no file outside the OpenGL implementation calls `gl()` or uses a `GL_` constant or type. The Qt editor still builds, runs and looks the same.

**Interface:** `libs/gfx/draw.h`. Read it first; its semantics follow what the callers need. You may correct or extend it if a caller can't be
expressed, but 1B implements it at the same time: keep changes few, additive if possible, and list them in the report.

**Owned:** `include/{irender,iglrender,igl,igtkgl}.h`, new `include/idraw.h`, `libs/{render,entitylib,pivot,texturelib}.h`,
`libs/gtkutil/{glfont,glwidget,fbo,xorrectangle}.*`, `plugins/**`, drawing code in `contrib/**`, and in `radiant/` every file that uses
`gl()`, `GL_*` or `GlobalOpenGL()`. New `radiant/draw_gl.{h,cpp}`. Not `libs/{gfx/draw_ri*,gfx/shaders,ui,shell,ri}`.

## Steps
1. `include/idraw.h`: module `GlobalDraw()` that gives modules the `gfx::DrawDevice`, in the way `igl.h` does for `OpenGLBinding`.
2. `OpenGLRenderable::render( RenderStateFlags )` becomes `render( gfx::DrawContext& context, RenderStateFlags state )`. `ShaderCache::render()`
   gets the context as well. Keep the class name for now.
3. `radiant/draw_gl.*`: the interface on OpenGL. Temporary code, so simple beats fast: compare `state` with the last applied state at each draw.
   It must not depend on GL state left by others, because views share a context. `drawOcclusionPoints` may keep using queries.
4. `OpenGLState` in `iglrender.h`: enums from `draw.h`, `gfx::Program` in place of `GLProgram*`. `renderstate.cpp` translates it to `gfx::State`
   in place of `OpenGLState_apply`'s deltas. Take care of its rules: globalstate masks, `RENDER_TEXTURE` sets the colour to white with the
   state's alpha, tints, the `RENDER_TEXT` matrices, `RENDER_SCREEN`, front face by handedness, polygon offset values. GLSL programs move to `draw_gl.cpp`.
5. Geometry: arrays go through `gfx::Arrays`, small immediate mode code through `begin()/vertex()/end()`. Members of type `GLenum` become `gfx::Primitive`.
   Drop dead `#if 0` branches that only contain GL calls.
6. Views (`xywindow`, `camwindow`, `texwindow`, `modelwindow`, `prefabwindow`, `surfacedialog`), `textures.cpp`, `xorrectangle.h`, `RenderTextLabel`.
   The edge flags in `camwindow.cpp` are `Arrays::edges`.
7. `include/igl.h` stays, for `draw_gl.cpp`, `glfont`, `fbo`, `glwidget` and `qgl.cpp` only.

`contrib/{camera,gtkgensurf,hydratoolz,bkgrnd2d}` and `plugins/{textool,spritemodel,sample}`: check in the `Makefile` whether they are built. Leave files that aren't.

## Checks
- `git grep -nE 'gl\(\)\.|\bGL_[A-Z]' -- radiant libs include plugins contrib` lists only the files named in step 7 and code that isn't built.
- `binaries-radiant` builds without new warnings, debug and release.
- `run.sh` with all scripts, compared with the reference output: every map identical, every image within the default limits. Look at the images too.
