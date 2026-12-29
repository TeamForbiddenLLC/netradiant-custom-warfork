# The editor with its modules and plugins. The source lists mirror the Makefile: after changing one,
# run cmake/check-sources.py. Some directories hold files that are not built, so do not glob them.

nr_executable( radiant
	LINK commandlib gtkutil gfx ui ri l_net quickhull xmllib PkgConfig::XML PkgConfig::GLIB nr_ri_headers nr_sdl ZLIB::ZLIB ${CMAKE_DL_LIBS}
	SOURCES
		radiant/autosave.cpp
		radiant/browserwidgets.cpp
		radiant/brushmanip.cpp
		radiant/brushmodule.cpp
		radiant/brushnode.cpp
		radiant/brush.cpp
		radiant/brush_primit.cpp
		radiant/brushtokens.cpp
		radiant/brushxml.cpp
		radiant/build.cpp
		radiant/camwindow.cpp
		radiant/clippertool.cpp
		radiant/colors.cpp
		radiant/commands.cpp
		radiant/console.cpp
		radiant/csg.cpp
		radiant/detachedmenu.cpp
		radiant/dialog.cpp
		radiant/eclass_def.cpp
		radiant/eclass_doom3.cpp
		radiant/eclass_fgd.cpp
		radiant/eclass.cpp
		radiant/eclass_xml.cpp
		radiant/entity.cpp
		radiant/entityinspector.cpp
		radiant/entitylist.cpp
		radiant/environment.cpp
		radiant/error.cpp
		radiant/feedback.cpp
		radiant/filebrowser.cpp
		radiant/filetypes.cpp
		radiant/filterbar.cpp
		radiant/filters.cpp
		radiant/findtexturedialog.cpp
		radiant/grid.cpp
		radiant/groupdialog.cpp
		radiant/gtkdlgs.cpp
		radiant/gtkmisc.cpp
		radiant/help.cpp
		radiant/image.cpp
		radiant/issuebrowser.cpp
		radiant/layerswindow.cpp
		radiant/mainframe.cpp
		radiant/main.cpp
		radiant/map.cpp
		radiant/modelwindow.cpp
		radiant/mru.cpp
		radiant/nonmodal.cpp
		radiant/nullmodel.cpp
		radiant/parse.cpp
		radiant/patchdialog.cpp
		radiant/patchmanip.cpp
		radiant/patchmodule.cpp
		radiant/patch.cpp
		radiant/pluginapi.cpp
		radiant/pluginmanager.cpp
		radiant/pluginmenu.cpp
		radiant/plugin.cpp
		radiant/plugintoolbar.cpp
		radiant/points.cpp
		radiant/prefab.cpp
		radiant/prefab_test.cpp
		radiant/prefabwindow.cpp
		radiant/preferencedictionary.cpp
		radiant/preferences.cpp
		radiant/qe3.cpp
		radiant/referencecache.cpp
		radiant/renderer.cpp
		radiant/renderstate.cpp
		radiant/scenegraph.cpp
		radiant/selection.cpp
		radiant/selection_mtor_clip.cpp
		radiant/selection_mtor_drag.cpp
		radiant/selection_mtor_rotate.cpp
		radiant/selection_mtor_scale.cpp
		radiant/selection_mtor_skew.cpp
		radiant/selection_mtor_translate.cpp
		radiant/selection_mtor_uv.cpp
		radiant/select.cpp
		radiant/script.cpp
		radiant/server.cpp
		radiant/sockets.cpp
		radiant/stacktrace.cpp
		radiant/surfacedialog.cpp
		radiant/texmanip.cpp
		radiant/textures.cpp
		radiant/texturetools.cpp
		radiant/texwindow.cpp
		radiant/theme.cpp
		radiant/toolbars.cpp
		radiant/tools.cpp
		radiant/treemodel.cpp
		radiant/undo.cpp
		radiant/url.cpp
		radiant/view.cpp
		radiant/viewwidget.cpp
		radiant/watchbsp.cpp
		radiant/winding.cpp
		radiant/windowobservers.cpp
		radiant/xmlstuff.cpp
		radiant/xywindow.cpp
		libs/shell/shell.cpp
)
if( WIN32 )
	target_link_options( radiant PRIVATE -mwindows )
endif()

# only these files use the version, so a new commit does not rebuild everything
set_source_files_properties(
	contrib/prtview/AboutDialog.cpp
	contrib/ufoaiplug/ufoai.cpp
	radiant/console.cpp
	radiant/gtkdlgs.cpp
	radiant/main.cpp
	radiant/mainframe.cpp
	radiant/map.cpp
	radiant/qe3.cpp
	PROPERTIES COMPILE_DEFINITIONS "${NR_VERSION_DEFINITIONS}" )

nr_module( archivezip
	DIRECTORY modules
	LINK ZLIB::ZLIB
	SOURCES
		plugins/archivezip/archive.cpp
		plugins/archivezip/pkzip.cpp
		plugins/archivezip/plugin.cpp
		plugins/archivezip/zlibstream.cpp
)

nr_module( archivewad
	DIRECTORY modules
	SOURCES
		plugins/archivewad/archive.cpp
		plugins/archivewad/plugin.cpp
		plugins/archivewad/wad.cpp
)

nr_module( archivepak
	DIRECTORY modules
	SOURCES
		plugins/archivepak/archive.cpp
		plugins/archivepak/pak.cpp
		plugins/archivepak/plugin.cpp
)

nr_module( entity
	DIRECTORY modules
	SOURCES
		plugins/entity/angle.cpp
		plugins/entity/angles.cpp
		plugins/entity/colour.cpp
		plugins/entity/doom3group.cpp
		plugins/entity/eclassmodel.cpp
		plugins/entity/entity.cpp
		plugins/entity/filters.cpp
		plugins/entity/generic.cpp
		plugins/entity/group.cpp
		plugins/entity/light.cpp
		plugins/entity/miscmodel.cpp
		plugins/entity/model.cpp
		plugins/entity/modelskinkey.cpp
		plugins/entity/namedentity.cpp
		plugins/entity/origin.cpp
		plugins/entity/plugin.cpp
		plugins/entity/prefab.cpp
		plugins/entity/rotation.cpp
		plugins/entity/scale.cpp
		plugins/entity/skincache.cpp
		plugins/entity/targetable.cpp
)

nr_module( image
	DIRECTORY modules
	LINK crnlib ddslib etclib webplib nr_jpeg
	SOURCES
		plugins/image/bmp.cpp
		plugins/image/crn.cpp
		plugins/image/dds.cpp
		plugins/image/image.cpp
		plugins/image/jpeg.cpp
		plugins/image/ktx.cpp
		plugins/image/pcx.cpp
		plugins/image/tga.cpp
		plugins/image/webp.cpp
)

nr_module( imageq2
	DIRECTORY modules
	SOURCES
		plugins/imageq2/imageq2.cpp
		plugins/imageq2/wal32.cpp
		plugins/imageq2/wal.cpp
)

nr_module( imagehl
	DIRECTORY modules
	SOURCES
		plugins/imagehl/hlw.cpp
		plugins/imagehl/imagehl.cpp
		plugins/imagehl/mip.cpp
		plugins/imagehl/sprite.cpp
)

nr_module( imagepng
	DIRECTORY modules
	LINK nr_png
	SOURCES
		plugins/imagepng/plugin.cpp
)

nr_module( mapq3
	DIRECTORY modules
	SOURCES
		plugins/mapq3/parse.cpp
		plugins/mapq3/plugin.cpp
		plugins/mapq3/write.cpp
)

nr_module( mapxml
	DIRECTORY modules
	LINK PkgConfig::XML PkgConfig::GLIB
	SOURCES
		plugins/mapxml/plugin.cpp
		plugins/mapxml/xmlparse.cpp
		plugins/mapxml/xmlwrite.cpp
)

nr_module( assmodel
	DIRECTORY modules
	LINK nr_assimp
	SOURCES
		plugins/assmodel/mdlimage.cpp
		plugins/assmodel/model.cpp
		plugins/assmodel/plugin.cpp
)

nr_module( shaders
	DIRECTORY modules
	LINK commandlib PkgConfig::GLIB
	SOURCES
		plugins/shaders/plugin.cpp
		plugins/shaders/shaders.cpp
)

nr_module( vfspk3
	DIRECTORY modules
	LINK filematch PkgConfig::GLIB
	SOURCES
		plugins/vfspk3/archive.cpp
		plugins/vfspk3/vfs.cpp
		plugins/vfspk3/vfspk3.cpp
)

nr_module( bobtoolz
	DIRECTORY plugins
	LINK commandlib mathlib ui PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/bobtoolz/bobToolz-GTK.cpp
		contrib/bobtoolz/bsploader.cpp
		contrib/bobtoolz/cportals.cpp
		contrib/bobtoolz/DBobView.cpp
		contrib/bobtoolz/DBrush.cpp
		contrib/bobtoolz/DEntity.cpp
		contrib/bobtoolz/DEPair.cpp
		contrib/bobtoolz/dialogs/dialogs-gtk.cpp
		contrib/bobtoolz/DMap.cpp
		contrib/bobtoolz/DPatch.cpp
		contrib/bobtoolz/DPlane.cpp
		contrib/bobtoolz/DPoint.cpp
		contrib/bobtoolz/DShape.cpp
		contrib/bobtoolz/DTrainDrawer.cpp
		contrib/bobtoolz/DTreePlanter.cpp
		contrib/bobtoolz/DVisDrawer.cpp
		contrib/bobtoolz/DWinding.cpp
		contrib/bobtoolz/funchandlers-GTK.cpp
		contrib/bobtoolz/lists.cpp
		contrib/bobtoolz/misc.cpp
		contrib/bobtoolz/ScriptParser.cpp
		contrib/bobtoolz/shapes.cpp
		contrib/bobtoolz/visfind.cpp
)

nr_module( brushexport
	DIRECTORY plugins
	LINK ui PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/brushexport/callbacks.cpp
		contrib/brushexport/export.cpp
		contrib/brushexport/interface.cpp
		contrib/brushexport/plugin.cpp
)

nr_module( prtview
	DIRECTORY plugins
	LINK ui PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/prtview/AboutDialog.cpp
		contrib/prtview/ConfigDialog.cpp
		contrib/prtview/LoadPortalFileDialog.cpp
		contrib/prtview/portals.cpp
		contrib/prtview/prtview.cpp
)

nr_module( shaderplug
	DIRECTORY plugins
	LINK xmllib PkgConfig::GLIB nr_ri_headers PkgConfig::XML
	SOURCES
		contrib/shaderplug/shaderplug.cpp
)

nr_module( sunplug
	DIRECTORY plugins
	LINK ui PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/sunplug/sunplug.cpp
)

nr_module( terrain_generator
	DIRECTORY plugins
	LINK ui PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/terrain_generator/terrain_generator.cpp
		contrib/terrain_generator/noise.cpp
		contrib/terrain_generator/terrain_engine.cpp
		contrib/terrain_generator/brush_builder.cpp
)

nr_module( ufoaiplug
	DIRECTORY plugins
	LINK PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/ufoaiplug/ufoai_filters.cpp
		contrib/ufoaiplug/ufoai_gtk.cpp
		contrib/ufoaiplug/ufoai_level.cpp
		contrib/ufoaiplug/ufoai.cpp
)

nr_module( meshtex
	DIRECTORY plugins
	LINK ui PkgConfig::GLIB nr_ri_headers
	SOURCES
		contrib/meshtex/DialogWidgets.cpp
		contrib/meshtex/GeneralFunctionDialog.cpp
		contrib/meshtex/GenericDialog.cpp
		contrib/meshtex/GenericMainMenu.cpp
		contrib/meshtex/GenericPluginUI.cpp
		contrib/meshtex/GetInfoDialog.cpp
		contrib/meshtex/MainMenu.cpp
		contrib/meshtex/MeshEntity.cpp
		contrib/meshtex/MeshVisitor.cpp
		contrib/meshtex/PluginModule.cpp
		contrib/meshtex/PluginRegistration.cpp
		contrib/meshtex/PluginUI.cpp
		contrib/meshtex/RefCounted.cpp
		contrib/meshtex/SetScaleDialog.cpp
)
