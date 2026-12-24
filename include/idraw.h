#pragma once

/// \file
/// \brief Gives modules the device of the drawing interface: textures, labels and font metrics.

#include "generic/constant.h"
#include "gfx/draw.h"

struct DrawModule
{
	INTEGER_CONSTANT( Version, 1 );
	STRING_CONSTANT( Name, "draw" );

	gfx::DrawDevice* device{};
};

#include "modulesystem.h"

template<typename Type>
class GlobalModule;
typedef GlobalModule<DrawModule> GlobalDrawModule;

template<typename Type>
class GlobalModuleRef;
typedef GlobalModuleRef<DrawModule> GlobalDrawModuleRef;

inline gfx::DrawDevice& GlobalDraw(){
	return *GlobalDrawModule::getTable().device;
}
