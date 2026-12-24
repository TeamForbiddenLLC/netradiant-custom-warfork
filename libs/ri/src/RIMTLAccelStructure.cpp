// Metal backend: acceleration structures for inline ray queries.
//
// Slang lowers RayQuery to Metal's intersection_query against an
// acceleration_structure<instancing>, so the Standard renderer's radiance
// cascades can trace on Metal once these exist. There are no ray-tracing
// pipelines on this backend; only builds, refits and per-dispatch binding.
//
// Differences from the Vulkan/D3D12 paths:
//   * A Metal acceleration structure owns its memory. The caller's storage
//     buffer (RIAccelStructureDesc::storage) is not used.
//   * A TLAS references its BLASes by gpuResourceID through indirect instance
//     descriptors (RIWriteAccelInstances converts the Vulkan records), and
//     Metal only makes resident what an encoder names, so every live
//     acceleration structure is kept in device.mtl.accelResidency and declared
//     by each encoder that builds or traces a TLAS.
#include "graphics/RIMTL.h"

#if DEVICE_IMPL_MTL

#include "RIMTLInternal.h"
#include "graphics/RIBuffer.h"
#include "graphics/RICommand.h"
#include "graphics/RIDescriptor.h"
#include "graphics/RIFormat.h"
#include "system/Hasher.h"
#include "system/LowLevelSystem.h"

#include <cstring>
#include <vector>

namespace {

// MTLAccelerationStructureUsage
constexpr mtlc_uinteger kUsageRefit = 1u << 0;
constexpr mtlc_uinteger kUsagePreferFastBuild = 1u << 1;
// MTLAttributeFormatFloat3
constexpr mtlc_uinteger kAttributeFormatFloat3 = 30;
// MTLAccelerationStructureInstanceDescriptorTypeIndirect (macOS 14+)
constexpr mtlc_uinteger kInstanceDescriptorTypeIndirect = 3;

static_assert(sizeof(mtlc_indirect_instance_descriptor) == 72,
              "MTLIndirectAccelerationStructureInstanceDescriptor is 72 bytes");

mtlc_uinteger ri_mtl_accel_usage(uint32_t flags) {
  mtlc_uinteger usage = 0;
  if (flags & RI_ACCEL_BUILD_ALLOW_UPDATE)
    usage |= kUsageRefit;
  if (flags & RI_ACCEL_BUILD_PREFER_FAST_BUILD)
    usage |= kUsagePreferFastBuild;
  return usage;
}

// Owned descriptor; the caller releases it. Must run inside an autorelease
// pool (the geometry array is autoreleased). Buffers may be NULL for a size
// query: Metal sizes a structure from counts and formats alone.
struct mtlc_primitive_acceleration_structure_descriptor
ri_mtl_blas_descriptor(const RIAccelGeometryDesc *geometries, uint32_t count, uint32_t flags) {
  std::vector<void *> triangles;
  triangles.reserve(count);
  for (uint32_t i = 0; i < count; ++i) {
    const RIAccelGeometryDesc &g = geometries[i];
    if (g.type != RI_ACCEL_GEOMETRY_TYPE_TRIANGLES) {
      HPL_Error("Graphics", false, "RI MTL: only triangle geometry is supported in a BLAS");
      continue;
    }
    const RIAccelTrianglesDesc &t = g.triangles;
    if (t.vertexFormat != RI_FORMAT_RGB32_SFLOAT)
      HPL_Error("Graphics", false, "RI MTL: BLAS vertex format %u is not RGB32_SFLOAT",
                (unsigned)t.vertexFormat);
    HPL_Assert(!t.transformBuffer, "RI MTL: BLAS geometry transforms are not supported");
    struct mtlc_acceleration_structure_triangle_geometry_descriptor d =
        mtlc_acceleration_structure_triangle_geometry_descriptor_init();
    if (t.vertexBuffer)
      mtlc_acceleration_structure_triangle_geometry_descriptor_set_vertex_buffer(
          d, t.vertexBuffer->mtl.buffer);
    mtlc_acceleration_structure_triangle_geometry_descriptor_set_vertex_buffer_offset(
        d, t.vertexOffset);
    mtlc_acceleration_structure_triangle_geometry_descriptor_set_vertex_stride(d, t.vertexStride);
    mtlc_acceleration_structure_triangle_geometry_descriptor_set_vertex_format(
        d, kAttributeFormatFloat3);
    uint32_t triangleCount = t.vertexNum / 3;
    if (t.indexBuffer || t.indexNum) {
      if (t.indexBuffer)
        mtlc_acceleration_structure_triangle_geometry_descriptor_set_index_buffer(
            d, t.indexBuffer->mtl.buffer);
      mtlc_acceleration_structure_triangle_geometry_descriptor_set_index_buffer_offset(
          d, t.indexOffset);
      mtlc_acceleration_structure_triangle_geometry_descriptor_set_index_type(
          d, t.indexType == RI_INDEX_TYPE_16 ? MTLC_INDEX_TYPE_UINT16 : MTLC_INDEX_TYPE_UINT32);
      triangleCount = t.indexNum / 3;
    }
    mtlc_acceleration_structure_triangle_geometry_descriptor_set_triangle_count(d, triangleCount);
    mtlc_acceleration_structure_triangle_geometry_descriptor_set_opaque(
        d, (g.flags & RI_ACCEL_GEOMETRY_OPAQUE) != 0);
    mtlc_acceleration_structure_triangle_geometry_descriptor_set_allow_duplicate_intersection_function_invocation(
        d, (g.flags & RI_ACCEL_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION) == 0);
    triangles.push_back(d.obj);
  }
  // The array retains its elements, so the init references are dropped now.
  struct ns_array array = ns_array_with_objects(triangles.data(), triangles.size());
  for (void *obj : triangles)
    mtlc_acceleration_structure_triangle_geometry_descriptor_release(
        mtlc_acceleration_structure_triangle_geometry_descriptor_from_id(obj));
  struct mtlc_primitive_acceleration_structure_descriptor desc =
      mtlc_primitive_acceleration_structure_descriptor_init();
  mtlc_primitive_acceleration_structure_descriptor_set_geometry_descriptors(desc, array);
  mtlc_primitive_acceleration_structure_descriptor_set_usage(desc, ri_mtl_accel_usage(flags));
  return desc;
}

// Owned descriptor; the caller releases it. instanceBuffer may be NULL for a
// size query.
struct mtlc_instance_acceleration_structure_descriptor
ri_mtl_tlas_descriptor(const RIBuffer *instanceBuffer, uint64_t offset, uint32_t count,
                       uint32_t flags) {
  struct mtlc_instance_acceleration_structure_descriptor desc =
      mtlc_instance_acceleration_structure_descriptor_init();
  mtlc_instance_acceleration_structure_descriptor_set_instance_descriptor_type(
      desc, kInstanceDescriptorTypeIndirect);
  mtlc_instance_acceleration_structure_descriptor_set_instance_descriptor_stride(
      desc, sizeof(mtlc_indirect_instance_descriptor));
  if (instanceBuffer)
    mtlc_instance_acceleration_structure_descriptor_set_instance_descriptor_buffer(
        desc, instanceBuffer->mtl.buffer);
  mtlc_instance_acceleration_structure_descriptor_set_instance_descriptor_buffer_offset(desc,
                                                                                        offset);
  mtlc_instance_acceleration_structure_descriptor_set_instance_count(desc, count);
  mtlc_instance_acceleration_structure_descriptor_set_usage(desc, ri_mtl_accel_usage(flags));
  return desc;
}

void ri_mtl_accel_residency_add(RIDevice &device, void *obj) {
  RIMTLResidency *r = device.mtl.accelResidency;
  if (!r || !obj || r->index.count(obj))
    return;
  r->index[obj] = (uint32_t)r->objects.size();
  r->objects.push_back(obj);
}

void ri_mtl_accel_residency_remove(RIDevice &device, void *obj) {
  RIMTLResidency *r = device.mtl.accelResidency;
  if (!r || !obj)
    return;
  auto it = r->index.find(obj);
  if (it == r->index.end())
    return;
  const uint32_t pos = it->second;
  void *last = r->objects.back();
  r->objects[pos] = last;
  r->index[last] = pos;
  r->objects.pop_back();
  r->index.erase(obj);
}

} // namespace

void RIMTL_AccelStructureGetMemoryReqs(struct RIDevice &device,
                                       const struct RIAccelStructureDesc *desc,
                                       uint64_t *outStorageSize, uint64_t *outBuildScratchSize,
                                       uint64_t *outUpdateScratchSize) {
  if (outStorageSize)
    *outStorageSize = 0;
  if (outBuildScratchSize)
    *outBuildScratchSize = 0;
  if (outUpdateScratchSize)
    *outUpdateScratchSize = 0;
  if (!desc || !device.accelerationStructureEnabled)
    return;
  RIMTLAutoreleasePool pool;
  struct mtlc_acceleration_structure_sizes sizes {};
  if (desc->type == RI_ACCEL_STRUCTURE_TYPE_TOP_LEVEL) {
    auto d = ri_mtl_tlas_descriptor(nullptr, 0, desc->geometryOrInstanceNum, desc->flags);
    sizes = mtlc_device_acceleration_structure_sizes_with_descriptor(device.mtl.device, d.obj);
    mtlc_instance_acceleration_structure_descriptor_release(d);
  } else {
    auto d = ri_mtl_blas_descriptor(desc->geometries, desc->geometryOrInstanceNum, desc->flags);
    sizes = mtlc_device_acceleration_structure_sizes_with_descriptor(device.mtl.device, d.obj);
    mtlc_primitive_acceleration_structure_descriptor_release(d);
  }
  if (outStorageSize)
    *outStorageSize = sizes.acceleration_structure_size;
  if (outBuildScratchSize)
    *outBuildScratchSize = sizes.build_scratch_buffer_size;
  if (outUpdateScratchSize)
    *outUpdateScratchSize = sizes.refit_scratch_buffer_size;
}

int RIMTL_InitAccelStructure(struct RIDevice &device, struct RIAccelStructure &as,
                             const struct RIAccelStructureDesc *desc) {
  if (!desc || !device.accelerationStructureEnabled)
    return RI_FAIL;
  uint64_t size = desc->storageSize;
  if (size == 0)
    RIMTL_AccelStructureGetMemoryReqs(device, desc, &size, nullptr, nullptr);
  if (size == 0)
    return RI_FAIL;
  RIMTLAutoreleasePool pool;
  as.mtl.structure = mtlc_device_new_acceleration_structure_with_size(device.mtl.device, size);
  if (mtlc_acceleration_structure_is_nil(as.mtl.structure)) {
    HPL_Error("Graphics", false, "RI MTL: could not allocate a %llu-byte acceleration structure",
              (unsigned long long)size);
    return RI_FAIL;
  }
  as.mtl.resourceId = mtlc_acceleration_structure_gpu_resource_id(as.mtl.structure).impl;
  ri_mtl_accel_residency_add(device, as.mtl.structure.obj);
  as.type = desc->type;
  as.flags = desc->flags;
  as.cookie = hash_random();
  return RI_SUCCESS;
}

void RIMTL_DisposeAccelStructure(struct RIDevice &device, struct RIAccelStructure &as) {
  if (!mtlc_acceleration_structure_is_nil(as.mtl.structure)) {
    ri_mtl_accel_residency_remove(device, as.mtl.structure.obj);
    mtlc_acceleration_structure_release(as.mtl.structure);
  }
  memset(&as.mtl, 0, sizeof(as.mtl));
  as.cookie = 0;
}

void RIMTL_SetAccelStructureDebugName(struct RIDevice &device, struct RIAccelStructure &as,
                                      const char *name) {
  (void)device;
  if (mtlc_acceleration_structure_is_nil(as.mtl.structure) || !name)
    return;
  RIMTLAutoreleasePool pool;
  mtlc_acceleration_structure_set_label(as.mtl.structure, ri_mtl_str(name));
}

void RIMTL_BuildBlas(struct RIDevice &device, struct RICmd &cmd,
                     const struct RIBuildBlasDesc *descs, uint32_t numDescs) {
  (void)device;
  if (!numDescs)
    return;
  RIMTLAutoreleasePool pool;
  struct mtlc_acceleration_structure_command_encoder enc = RIMTL_AccelEncoder(cmd);
  for (uint32_t i = 0; i < numDescs; ++i) {
    const RIBuildBlasDesc &b = descs[i];
    if (!b.dst || mtlc_acceleration_structure_is_nil(b.dst->mtl.structure) || !b.scratchBuffer)
      continue;
    auto d = ri_mtl_blas_descriptor(b.geometries, b.geometryNum, b.dst->flags);
    if (b.mode == RI_ACCEL_BUILD_MODE_UPDATE && b.src &&
        !mtlc_acceleration_structure_is_nil(b.src->mtl.structure))
      mtlc_acceleration_structure_command_encoder_refit(enc, b.src->mtl.structure, d.obj,
                                                        b.dst->mtl.structure,
                                                        b.scratchBuffer->mtl.buffer,
                                                        b.scratchOffset);
    else
      mtlc_acceleration_structure_command_encoder_build(enc, b.dst->mtl.structure, d.obj,
                                                        b.scratchBuffer->mtl.buffer,
                                                        b.scratchOffset);
    mtlc_primitive_acceleration_structure_descriptor_release(d);
  }
}

void RIMTL_BuildTlas(struct RIDevice &device, struct RICmd &cmd,
                     const struct RIBuildTlasDesc *descs, uint32_t numDescs) {
  if (!numDescs)
    return;
  RIMTLAutoreleasePool pool;
  struct mtlc_acceleration_structure_command_encoder enc = RIMTL_AccelEncoder(cmd);
  // The instances name their BLASes by resource ID: make them all resident
  // (and visible to hazard tracking) for the build.
  if (const RIMTLResidency *r = device.mtl.accelResidency; r && !r->objects.empty())
    mtlc_acceleration_structure_command_encoder_use_resources(enc, r->objects.data(),
                                                              r->objects.size(),
                                                              MTLC_RESOURCE_USAGE_READ);
  for (uint32_t i = 0; i < numDescs; ++i) {
    const RIBuildTlasDesc &b = descs[i];
    if (!b.dst || mtlc_acceleration_structure_is_nil(b.dst->mtl.structure) || !b.scratchBuffer ||
        !b.instanceBuffer)
      continue;
    auto d = ri_mtl_tlas_descriptor(b.instanceBuffer, b.instanceOffset, b.instanceNum,
                                    b.dst->flags);
    if (b.mode == RI_ACCEL_BUILD_MODE_UPDATE && b.src &&
        !mtlc_acceleration_structure_is_nil(b.src->mtl.structure))
      mtlc_acceleration_structure_command_encoder_refit(enc, b.src->mtl.structure, d.obj,
                                                        b.dst->mtl.structure,
                                                        b.scratchBuffer->mtl.buffer,
                                                        b.scratchOffset);
    else
      mtlc_acceleration_structure_command_encoder_build(enc, b.dst->mtl.structure, d.obj,
                                                        b.scratchBuffer->mtl.buffer,
                                                        b.scratchOffset);
    mtlc_instance_acceleration_structure_descriptor_release(d);
  }
}

void RIMTL_WriteAccelInstances(void *dst, const void *vkInstances, uint32_t count) {
  // VkAccelerationStructureInstanceKHR: a row-major 3x4 transform, then
  // customIndex:24|mask:8, sbtOffset:24|flags:8 and the BLAS reference.
  struct VkInstance {
    float m[3][4];
    uint32_t customIndexAndMask;
    uint32_t sbtOffsetAndFlags;
    uint64_t reference;
  };
  static_assert(sizeof(VkInstance) == 64, "VkAccelerationStructureInstanceKHR is 64 bytes");
  const VkInstance *src = static_cast<const VkInstance *>(vkInstances);
  auto *out = static_cast<mtlc_indirect_instance_descriptor *>(dst);
  for (uint32_t i = 0; i < count; ++i) {
    const VkInstance &s = src[i];
    mtlc_indirect_instance_descriptor d {};
    // MTLPackedFloat4x3 is column-major: column c holds row entries m[0..2][c].
    for (int c = 0; c < 4; ++c)
      for (int r = 0; r < 3; ++r)
        d.transformation_matrix[c][r] = s.m[r][c];
    // The instance flag bits match MTLAccelerationStructureInstanceOptions:
    // cull disable 1, flip facing / front counter-clockwise 2, opaque 4,
    // non-opaque 8.
    d.options = (s.sbtOffsetAndFlags >> 24) & 0xFu;
    d.mask = s.customIndexAndMask >> 24;
    d.intersection_function_table_offset = 0;
    // Slang lowers InstanceID() to the user instance ID.
    d.user_id = s.customIndexAndMask & 0xFFFFFFu;
    d.acceleration_structure_id.impl = s.reference; // getDeviceAddress = gpuResourceID
    memcpy(&out[i], &d, sizeof(d));
  }
}

#endif // DEVICE_IMPL_MTL
