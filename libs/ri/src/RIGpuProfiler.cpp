#include "graphics/RIGpuProfiler.h"

#include "graphics/RITypes.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cmath>
#include <iterator>
#include <vector>

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <chrono>

#if (DEVICE_IMPL_MTL)
#include "graphics/RICommand.h"
#include "graphics/RIDevice.h"
#include "graphics/RIMTL.h"
#endif

#include <memory>
#include <string>
#include <unordered_map>

namespace {
// Tracy plots need a name pointer that outlives the capture; intern each
// scope name once. Scopes sharing a name (e.g. one cull per viewport) are
// summed into one plot per frame.
void publishToTracy(const std::vector<GpuPassTiming> &results, float totalMs) {
#ifdef TRACY_ENABLE
  static std::unordered_map<std::string, std::unique_ptr<std::string>> names;
  TracyPlot("GPU frame ms", totalMs);
  static std::unordered_map<std::string, std::unique_ptr<std::string>> busyNames;
  std::unordered_map<const char *, double> sums;
  for (const GpuPassTiming &t : results) {
    if (t.depth != 1)
      continue;
    auto &slot = names[t.name];
    if (!slot)
      slot = std::make_unique<std::string>("GPU " + t.name + " ms");
    sums[slot->c_str()] += t.ms;
    if (t.encoders) {
      auto &busySlot = busyNames[t.name];
      if (!busySlot)
        busySlot = std::make_unique<std::string>("GPU " + t.name + " busy ms");
      sums[busySlot->c_str()] += t.busyMs;
    }
  }
  for (const auto &[name, ms] : sums)
    TracyPlot(name, ms);
#else
  (void)results;
  (void)totalMs;
#endif
}
} // namespace


#if (DEVICE_IMPL_VULKAN)
static constexpr VkPipelineStageFlags2 kTimestampStage =
    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
#endif

void RIGpuProfiler::init(struct RIDevice *device) {
  // dispose() is tolerant of a null or partially initialized device.
  dispose(device);
  m_enabled = false;
  if (!device)
    return;

#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && device->vk.device &&
      device->physicalAdapter.vk.physicalDevice) {
    const uint64_t freq = device->physicalAdapter.timestampFrequencyHz;
    if (freq == 0)
      return;
    VkPhysicalDevice phys = device->physicalAdapter.vk.physicalDevice;
    const uint32_t qfIdx = device->queues[RI_QUEUE_GRAPHICS].vk.queueFamilyIdx;
    uint32_t qfCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qfCount, nullptr);
    std::vector<VkQueueFamilyProperties> qfProps(qfCount);
    vkGetPhysicalDeviceQueueFamilyProperties(phys, &qfCount, qfProps.data());
    const uint32_t validBits =
        (qfIdx < qfCount) ? qfProps[qfIdx].timestampValidBits : 0;
    if (validBits == 0)
      return;
    m_validBitsMask = (validBits >= 64) ? ~0ull : ((1ull << validBits) - 1ull);
    m_ticksToMs = 1000.0 / (double)freq;
    for (auto &slot : m_slots) {
      VkQueryPoolCreateInfo ci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
      ci.queryCount = kMaxQueries;
      if (!VK_WrapResult(vkCreateQueryPool(device->vk.device, &ci, nullptr,
                                           &slot.pool))) {
        for (auto &s : m_slots) {
          if (s.pool) {
            vkDestroyQueryPool(device->vk.device, s.pool, nullptr);
            s.pool = VK_NULL_HANDLE;
          }
        }
        return;
      }
      slot.timelineValue = 0;
      slot.resolved = true;
      slot.queryCount = 0;
      slot.scopes.clear();
      // Two queries timing the BLAS command buffer. A pool of its own: the
      // main pool is reset inside the primary buffer, which runs after it.
      VkQueryPoolCreateInfo aux = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
      aux.queryType = VK_QUERY_TYPE_TIMESTAMP;
      aux.queryCount = 2;
      if (vkCreateQueryPool(device->vk.device, &aux, nullptr, &slot.auxPool) !=
          VK_SUCCESS)
        slot.auxPool = VK_NULL_HANDLE;
      slot.auxBegun = false;
      slot.auxWritten = false;
    }
    m_enabled = true;
    return;
  }
#endif

#if (DEVICE_IMPL_MTL)
  if (RIIsTargetSelected(RI_DEVICE_API_MTL) && !mtlc_device_is_nil(device->mtl.device) &&
      mtlc_device_supports_stage_boundary_timestamps(device->mtl.device)) {
    bool ok = true;
    for (auto &slot : m_slots) {
      slot.samples = mtlc_device_new_timestamp_sample_buffer(device->mtl.device, 2 * kMtlMaxEncoders,
                                                             "RIGpuProfiler");
      slot.auxSamples = mtlc_device_new_timestamp_sample_buffer(
          device->mtl.device, 2 * kMtlMaxAuxEncoders, "RIGpuProfiler aux");
      ok = ok && !mtlc_counter_sample_buffer_is_nil(slot.samples);
      slot.timelineValue = 0;
      slot.resolved = true;
      slot.encoderCount = 0;
      slot.auxEncoderCount = 0;
    }
    if (!ok) {
      dispose(device);
      return;
    }
    m_mtlDevice = device;
    m_validBitsMask = ~0ull;
    m_ticksToMs = 1.0e-6; // Apple GPUs tick in ns; mtlCalibrate measures it
    mtlCalibrate(true);
    m_enabled = true;
    return;
  }
#endif

#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12) &&
      device->d3d12.device && device->d3d12.queues[RI_QUEUE_GRAPHICS]) {
    UINT64 freq = 0;
    if (!D3D12_WrapResult(device->d3d12.queues[RI_QUEUE_GRAPHICS]
                              ->GetTimestampFrequency(&freq)) ||
        freq == 0)
      return;
    m_ticksToMs = 1000.0 / (double)freq;
    auto failInit = [&]() {
      for (auto &s : m_slots) {
        if (!s.readback.isEmpty()) {
          s.readback.dispose(device);
          s.readback = {};
        }
        s.mapped = nullptr;
        if (s.queryHeap) {
          s.queryHeap->Release();
          s.queryHeap = nullptr;
        }
        s.timelineValue = 0;
        s.resolved = true;
        s.queryCount = 0;
        s.scopes.clear();
      }
    };
    const UINT64 readbackSize = sizeof(uint64_t) * kMaxQueries;
    for (auto &slot : m_slots) {
      const D3D12_QUERY_HEAP_DESC queryDesc = {
          D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kMaxQueries, 0};
      if (!D3D12_WrapResult(device->d3d12.device->CreateQueryHeap(
              &queryDesc, IID_PPV_ARGS(&slot.queryHeap)))) {
        failInit();
        return;
      }
      slot.readback = RIBuffer::create(
          device, {readbackSize, RI_BUFFER_USAGE_TRANSFER_DST,
                   RI_MEMORY_HOST_READBACK, 0});
      if (slot.readback.isEmpty() || !slot.readback.mappedAddress) {
        failInit();
        return;
      }
      slot.mapped = static_cast<uint64_t *>(slot.readback.mappedAddress);
      slot.timelineValue = 0;
      slot.resolved = true;
      slot.queryCount = 0;
      slot.scopes.clear();
    }
    m_enabled = true;
  }
#endif
}

void RIGpuProfiler::dispose(struct RIDevice *device) {
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK)) {
    for (auto &slot : m_slots) {
      if (slot.pool && device && device->vk.device) {
        vkDestroyQueryPool(device->vk.device, slot.pool, nullptr);
        slot.pool = VK_NULL_HANDLE;
      }
      if (slot.auxPool && device && device->vk.device) {
        vkDestroyQueryPool(device->vk.device, slot.auxPool, nullptr);
        slot.auxPool = VK_NULL_HANDLE;
      }
      slot.scopes.clear();
    }
  }
#endif
#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12)) {
    for (auto &slot : m_slots) {
      if (!slot.readback.isEmpty() && device) {
        slot.readback.dispose(device);
        slot.readback = {};
        slot.mapped = nullptr;
      }
      if (slot.queryHeap) {
        slot.queryHeap->Release();
        slot.queryHeap = nullptr;
      }
      slot.scopes.clear();
      slot.timelineValue = 0;
      slot.resolved = true;
      slot.queryCount = 0;
    }
  }
#else
  (void)device;
#endif
#if (DEVICE_IMPL_MTL)
  for (auto &slot : m_slots) {
    if (!mtlc_counter_sample_buffer_is_nil(slot.samples))
      mtlc_counter_sample_buffer_release(slot.samples);
    if (!mtlc_counter_sample_buffer_is_nil(slot.auxSamples))
      mtlc_counter_sample_buffer_release(slot.auxSamples);
    slot.samples = mtlc_counter_sample_buffer_from_id(nullptr);
    slot.auxSamples = mtlc_counter_sample_buffer_from_id(nullptr);
  }
  m_mtlDevice = nullptr;
#endif
  m_enabled = false;
  m_openStack.clear();
  m_openLabelCount = 0;
}

#if (DEVICE_IMPL_MTL)
// Tick length from two sampleTimestamps calls against steady_clock. The anchor
// stays put, so the estimate sharpens as the session runs.
void RIGpuProfiler::mtlCalibrate(bool force) {
  if (!m_mtlDevice)
    return;
  const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  if (!force && now - m_mtlLastCalibNs < 1000000000ll)
    return;
  m_mtlLastCalibNs = now;
  uint64_t cpu = 0, gpu = 0;
  mtlc_device_sample_timestamps(m_mtlDevice->mtl.device, &cpu, &gpu);
  if (force || m_mtlAnchorGpu == 0) {
    m_mtlAnchorGpu = gpu;
    m_mtlAnchorNs = now;
    return;
  }
  const int64_t dn = now - m_mtlAnchorNs;
  if (gpu > m_mtlAnchorGpu && dn >= 100000000ll)
    m_ticksToMs = (double)dn / 1.0e6 / (double)(gpu - m_mtlAnchorGpu);
}
#endif

void RIGpuProfiler::beginFrame(struct RICmd *cmd, uint32_t slot,
                               uint64_t timelineValue) {
  m_openStack.clear();
  m_frameScopeOpen = false;
  if (!m_enabled || slot >= m_slots.size())
    return;
  beginFrameSlot(cmd, slot, timelineValue);
  // Depth-0 scope around the whole primary command buffer: every pass scope
  // nests under it, so lastTotalMs() is the real GPU frame time, not just the
  // sum of the passes that happen to carry a scope.
  beginScope(cmd, "Frame");
  m_frameScopeOpen = true;
}

void RIGpuProfiler::beginFrameSlot(struct RICmd *cmd, uint32_t slot,
                                   uint64_t timelineValue) {
  m_activeSlot = slot;
#if (DEVICE_IMPL_MTL)
  if (RIIsTargetSelected(RI_DEVICE_API_MTL)) {
    Slot &s = m_slots[slot];
    if (!cmd || mtlc_counter_sample_buffer_is_nil(s.samples))
      return;
    // Encoders opened before the frame scope are not timed.
    RIMTL_CloseTransientEncoder(*cmd);
    cmd->mtl.tsBuffer = s.samples;
    cmd->mtl.tsEncoderCount = 0;
    cmd->mtl.tsEncoderCap = kMtlMaxEncoders;
    s.encoderCount = 0;
    s.scopes.clear();
    s.timelineValue = timelineValue;
    s.resolved = false;
    return;
  }
#endif
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK)) {
    Slot &s = m_slots[slot];
    if (!cmd || !cmd->vk.cmd || !s.pool)
      return;
    vkCmdResetQueryPool(cmd->vk.cmd, s.pool, 0, kMaxQueries);
    s.queryCount = 0;
    s.scopes.clear();
    s.timelineValue = timelineValue;
    s.resolved = false;
    return;
  }
#endif
#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12)) {
    Slot &s = m_slots[slot];
    s.queryCount = 0;
    s.scopes.clear();
    s.timelineValue = timelineValue;
    s.resolved = false;
  }
#endif
}

void RIGpuProfiler::endFrame(struct RICmd *cmd, bool willSubmit) {
  if (m_frameScopeOpen) {
    m_frameScopeOpen = false;
    if (willSubmit)
      endScope(cmd);
  }
#if (DEVICE_IMPL_MTL)
  if (m_enabled && RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd &&
      !mtlc_counter_sample_buffer_is_nil(cmd->mtl.tsBuffer)) {
    RIMTL_CloseTransientEncoder(*cmd);
    m_slots[m_activeSlot].encoderCount = cmd->mtl.tsEncoderCount;
    cmd->mtl.tsBuffer = mtlc_counter_sample_buffer_from_id(nullptr);
    cmd->mtl.tsEncoderCount = 0;
    cmd->mtl.tsEncoderCap = 0;
  }
#endif
  if (!willSubmit) {
    if (m_enabled) {
      Slot &s = m_slots[m_activeSlot];
      s.timelineValue = 0;
      s.resolved = true;
    }
    return;
  }
#if (DEVICE_IMPL_D3D12)
  if (m_enabled && RIIsTargetSelected(RI_DEVICE_API_D3D12) && cmd &&
      cmd->d3d12.cmdList) {
    Slot &s = m_slots[m_activeSlot];
    if (s.queryCount != 0)
      cmd->d3d12.cmdList->ResolveQueryData(
          s.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP, 0, s.queryCount,
          s.readback.d3d12.resource, 0);
  }
#else
  (void)cmd;
#endif
}

void RIGpuProfiler::beginScope(struct RICmd *cmd, const char *name) {
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && vkCmdBeginDebugUtilsLabelEXT &&
      cmd && cmd->vk.cmd) {
    VkDebugUtilsLabelEXT label = {VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT};
    label.pLabelName = name ? name : "";
    vkCmdBeginDebugUtilsLabelEXT(cmd->vk.cmd, &label);
    ++m_openLabelCount;
  }
#endif
#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12) && cmd && cmd->d3d12.cmdList) {
    // Metadata 0 = WINPIX_EVENT_UNICODE_VERSION with a wchar_t payload. DRED
    // records breadcrumb context strings only for Unicode events, so this is
    // what lets a device-removal dump name the scope that hung.
    wchar_t label[128] = {};
    const int length = name ? MultiByteToWideChar(CP_UTF8, 0, name, -1, label,
                                                  int(std::size(label)))
                            : 0;
    if (length <= 0)
      label[0] = L'\0';
    label[std::size(label) - 1] = L'\0';
    constexpr UINT kPixEventUnicodeVersion = 0;
    cmd->d3d12.cmdList->BeginEvent(
        kPixEventUnicodeVersion, label,
        (UINT)((std::wcslen(label) + 1) * sizeof(wchar_t)));
    ++m_openLabelCount;
  }
#endif
  if (!m_enabled)
    return;
  Slot &s = m_slots[m_activeSlot];
  const uint32_t depth = (uint32_t)m_openStack.size();
  uint32_t beginIdx = UINT32_MAX;
#if (DEVICE_IMPL_MTL)
  // Metal: beginIdx/endIdx hold the first/last encoder index of the scope.
  if (RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd &&
      !mtlc_counter_sample_buffer_is_nil(cmd->mtl.tsBuffer)) {
    RIMTL_CloseTransientEncoder(*cmd);
    const uint32_t count = cmd->mtl.tsEncoderCount;
    // Opened inside a render pass: that pass's encoder is the first one.
    const bool inRender = !mtlc_render_command_encoder_is_nil(cmd->mtl.render);
    const uint32_t first = (inRender && count > 0) ? count - 1 : count;
    if (first < cmd->mtl.tsEncoderCap)
      beginIdx = first;
  }
#endif
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && cmd && cmd->vk.cmd && s.pool &&
      s.queryCount < kMaxQueries) {
    beginIdx = s.queryCount++;
    vkCmdWriteTimestamp2(cmd->vk.cmd, kTimestampStage, s.pool, beginIdx);
  }
#endif
#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12) && cmd && cmd->d3d12.cmdList &&
      s.queryCount < kMaxQueries) {
    beginIdx = s.queryCount++;
    cmd->d3d12.cmdList->EndQuery(s.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP,
                                 beginIdx);
  }
#endif
  s.scopes.push_back(
      Scope{std::string(name ? name : ""), depth, beginIdx, UINT32_MAX});
  m_openStack.push_back((uint32_t)(s.scopes.size() - 1));
  m_labelStack.push_back(internLabel(name));
#if (DEVICE_IMPL_MTL)
  if (RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd)
    cmd->mtl.encoderLabel = m_labelStack.back();
#endif
}

const char *RIGpuProfiler::internLabel(const char *name) {
  return m_labelNames.emplace(name ? name : "").first->c_str();
}

void RIGpuProfiler::endScope(struct RICmd *cmd) {
  if (m_enabled && !m_openStack.empty()) {
    Slot &s = m_slots[m_activeSlot];
    const uint32_t idx = m_openStack.back();
    m_openStack.pop_back();
    if (!m_labelStack.empty())
      m_labelStack.pop_back();
#if (DEVICE_IMPL_MTL)
    if (RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd)
      cmd->mtl.encoderLabel = m_labelStack.empty() ? nullptr : m_labelStack.back();
#endif
    Scope &sc = s.scopes[idx];
#if (DEVICE_IMPL_MTL)
    if (RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd && sc.beginIdx != UINT32_MAX &&
        !mtlc_counter_sample_buffer_is_nil(cmd->mtl.tsBuffer)) {
      RIMTL_CloseTransientEncoder(*cmd);
      uint32_t count = cmd->mtl.tsEncoderCount;
      if (count > cmd->mtl.tsEncoderCap)
        count = cmd->mtl.tsEncoderCap;
      if (count > sc.beginIdx)
        sc.endIdx = count - 1;
    }
#endif
#if (DEVICE_IMPL_VULKAN)
    if (RIIsTargetSelected(RI_DEVICE_API_VK) && cmd && cmd->vk.cmd && s.pool &&
        sc.beginIdx != UINT32_MAX && s.queryCount < kMaxQueries) {
      sc.endIdx = s.queryCount++;
      vkCmdWriteTimestamp2(cmd->vk.cmd, kTimestampStage, s.pool, sc.endIdx);
    }
#endif
#if (DEVICE_IMPL_D3D12)
    if (RIIsTargetSelected(RI_DEVICE_API_D3D12) && cmd && cmd->d3d12.cmdList &&
        sc.beginIdx != UINT32_MAX && s.queryCount < kMaxQueries) {
      sc.endIdx = s.queryCount++;
      cmd->d3d12.cmdList->EndQuery(s.queryHeap, D3D12_QUERY_TYPE_TIMESTAMP,
                                   sc.endIdx);
    }
#endif
  }
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && vkCmdEndDebugUtilsLabelEXT &&
      cmd && cmd->vk.cmd && m_openLabelCount != 0) {
    vkCmdEndDebugUtilsLabelEXT(cmd->vk.cmd);
    --m_openLabelCount;
  }
#endif
#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12) && cmd && cmd->d3d12.cmdList &&
      m_openLabelCount != 0) {
    cmd->d3d12.cmdList->EndEvent();
    --m_openLabelCount;
  }
#endif
}

void RIGpuProfiler::beginAux(struct RICmd *cmd, uint32_t slot) {
  m_auxSlot = slot;
  if (!m_enabled || slot >= m_slots.size())
    return;
  Slot &s = m_slots[slot];
  s.auxBegun = false;
  s.auxWritten = false;
#if (DEVICE_IMPL_MTL)
  if (RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd &&
      !mtlc_counter_sample_buffer_is_nil(s.auxSamples)) {
    RIMTL_CloseTransientEncoder(*cmd);
    cmd->mtl.tsBuffer = s.auxSamples;
    cmd->mtl.tsEncoderCount = 0;
    cmd->mtl.tsEncoderCap = kMtlMaxAuxEncoders;
    s.auxEncoderCount = 0;
    s.auxBegun = true;
  }
#endif
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && cmd && cmd->vk.cmd && s.auxPool) {
    vkCmdResetQueryPool(cmd->vk.cmd, s.auxPool, 0, 2);
    vkCmdWriteTimestamp2(cmd->vk.cmd, kTimestampStage, s.auxPool, 0);
    s.auxBegun = true;
  }
#else
  (void)cmd;
#endif
}

void RIGpuProfiler::endAux(struct RICmd *cmd) {
  if (!m_enabled || m_auxSlot >= m_slots.size())
    return;
  Slot &s = m_slots[m_auxSlot];
#if (DEVICE_IMPL_MTL)
  if (RIIsTargetSelected(RI_DEVICE_API_MTL) && cmd && s.auxBegun &&
      !mtlc_counter_sample_buffer_is_nil(cmd->mtl.tsBuffer)) {
    RIMTL_CloseTransientEncoder(*cmd);
    s.auxEncoderCount = cmd->mtl.tsEncoderCount;
    s.auxWritten = s.auxEncoderCount != 0;
    cmd->mtl.tsBuffer = mtlc_counter_sample_buffer_from_id(nullptr);
    cmd->mtl.tsEncoderCount = 0;
    cmd->mtl.tsEncoderCap = 0;
  }
#endif
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && cmd && cmd->vk.cmd && s.auxBegun) {
    vkCmdWriteTimestamp2(cmd->vk.cmd, kTimestampStage, s.auxPool, 1);
    s.auxWritten = true;
  }
#else
  (void)cmd;
#endif
  s.auxBegun = false;
}

void RIGpuProfiler::trackFrameGap(uint64_t beginTick, uint64_t endTick,
                                  uint64_t timelineValue) {
  // scopes[0] is the "Frame" scope beginFrame opens. The time between the
  // previous frame's end and this one's begin is GPU idle on the graphics
  // queue: waiting on the swapchain acquire, the uploader or the BLAS submit.
  // Only adjacent frames are compared (a frame that skipped submission leaves
  // a hole the gap would otherwise absorb).
  if (m_prevFrameTimeline != 0 && timelineValue > m_prevFrameTimeline &&
      timelineValue - m_prevFrameTimeline <= 4 && beginTick >= m_prevFrameEndTick) {
    const double gap = double(beginTick - m_prevFrameEndTick) * m_ticksToMs;
    if (std::isfinite(gap) && gap <= double(FLT_MAX)) {
      m_lastGapMs = float(gap);
#ifdef TRACY_ENABLE
      TracyPlot("GPU gap ms", m_lastGapMs);
#endif
    }
  }
  m_prevFrameTimeline = timelineValue;
  m_prevFrameEndTick = endTick;
}

void RIGpuProfiler::resolve(struct RIDevice *device,
                            uint64_t completedTimeline) {
  if (!m_enabled)
    return;
#if (DEVICE_IMPL_MTL)
  if (RIIsTargetSelected(RI_DEVICE_API_MTL)) {
    (void)device;
    mtlCalibrate(false);
    // Earliest valid start / latest valid end over encoders [first, last].
    // 0 or MTLCounterErrorValue: the encoder did no work at that boundary.
    auto valid = [](uint64_t v) { return v != 0 && v != MTLC_COUNTER_ERROR_VALUE; };
    auto span = [&](const std::vector<uint64_t> &data, uint32_t first, uint32_t last,
                    uint64_t &b, uint64_t &e) {
      bool haveB = false, haveE = false;
      for (uint32_t i = first; i <= last && !haveB; ++i)
        if (valid(data[2 * i])) { b = data[2 * i]; haveB = true; }
      for (uint32_t i = last + 1; i-- > first && !haveE;)
        if (valid(data[2 * i + 1])) { e = data[2 * i + 1]; haveE = true; }
      return haveB && haveE && e >= b;
    };
    uint64_t bestValue = 0;
    for (auto &slot : m_slots) {
      if (slot.resolved || slot.timelineValue == 0 ||
          slot.timelineValue > completedTimeline)
        continue;
      slot.resolved = true;
      if (slot.auxWritten) {
        slot.auxWritten = false;
        const uint32_t n = std::min(slot.auxEncoderCount, kMtlMaxAuxEncoders);
        m_mtlScratch.assign(2 * n, 0);
        uint64_t b = 0, e = 0;
        if (mtlc_counter_sample_buffer_resolve(slot.auxSamples, 0, 2 * n, m_mtlScratch.data()) == 2 * n &&
            span(m_mtlScratch, 0, n - 1, b, e)) {
          m_lastBlasMs = float(double(e - b) * m_ticksToMs);
#ifdef TRACY_ENABLE
          TracyPlot("GPU blas ms", m_lastBlasMs);
#endif
        }
      }
      const uint32_t n = std::min(slot.encoderCount, kMtlMaxEncoders);
      if (n == 0 || slot.timelineValue < bestValue)
        continue;
      m_mtlScratch.assign(2 * n, 0);
      if (mtlc_counter_sample_buffer_resolve(slot.samples, 0, 2 * n, m_mtlScratch.data()) != 2 * n)
        continue;
      bestValue = slot.timelineValue;
      // HPL_GPU_ENCODER_LOG=1: every 40th frame, each encoder's start and end
      // in ms from the frame's first one, with its innermost scope. Shows
      // where the GPU sat idle, which the per-scope numbers only hint at.
      static const bool kEncoderLog = std::getenv("HPL_GPU_ENCODER_LOG") != nullptr;
      static uint32_t encoderLogFrame = 0;
      if (kEncoderLog && ++encoderLogFrame % 40u == 0) {
        const uint64_t origin = m_mtlScratch[0];
        for (uint32_t i = 0; i < n; ++i) {
          const char *name = "";
          for (const Scope &sc : slot.scopes)
            if (sc.beginIdx != UINT32_MAX && i >= sc.beginIdx && i <= sc.endIdx)
              name = sc.name.c_str();
          const uint64_t is = m_mtlScratch[2 * i], ie = m_mtlScratch[2 * i + 1];
          fprintf(stderr, "ENC %3u start %8.3f end %8.3f raw %d%d %s\n", i,
                  (double)(int64_t)(is - origin) * m_ticksToMs,
                  (double)(int64_t)(ie - origin) * m_ticksToMs, valid(is), valid(ie), name);
        }
        fprintf(stderr, "ENC ----\n");
      }
      m_lastResults.clear();
      m_lastResults.reserve(slot.scopes.size());
      float total = 0.0f;
      std::vector<std::pair<uint64_t, uint64_t>> intervals;
      for (const Scope &sc : slot.scopes) {
        float ms = 0.0f;
        uint64_t b = 0, e = 0;
        GpuPassTiming timing{sc.name, 0.0f, sc.depth};
        if (sc.beginIdx != UINT32_MAX && sc.endIdx != UINT32_MAX && sc.endIdx < n) {
          if (span(m_mtlScratch, sc.beginIdx, sc.endIdx, b, e)) {
            const double elapsed = (double)(e - b) * m_ticksToMs;
            if (std::isfinite(elapsed) && elapsed <= (double)FLT_MAX)
              ms = (float)elapsed;
          }
          // Busy: union of the encoders' own [start, end] intervals. Apple
          // GPUs overlap encoders, so a plain sum could exceed the span.
          intervals.clear();
          for (uint32_t i = sc.beginIdx; i <= sc.endIdx; ++i) {
            const uint64_t is = m_mtlScratch[2 * i], ie = m_mtlScratch[2 * i + 1];
            ++timing.encoders;
            // A torn sample can pass valid(): no encoder runs for 10 s.
            if (valid(is) && valid(ie) && ie >= is && double(ie - is) * m_ticksToMs < 10000.0)
              intervals.emplace_back(is, ie);
            else
              ++timing.unsampled;
          }
          std::sort(intervals.begin(), intervals.end());
          uint64_t busy = 0, curB = 0, curE = 0;
          bool open = false;
          for (const auto &[ib, ie] : intervals) {
            if (open && ib <= curE) {
              curE = std::max(curE, ie);
              continue;
            }
            if (open)
              busy += curE - curB;
            curB = ib;
            curE = ie;
            open = true;
          }
          if (open)
            busy += curE - curB;
          const double busyMs = (double)busy * m_ticksToMs;
          if (std::isfinite(busyMs) && busyMs <= (double)FLT_MAX)
            timing.busyMs = (float)busyMs;
        }
        timing.ms = ms;
        m_lastResults.push_back(timing);
        if (sc.depth == 0)
          total += ms;
      }
      m_lastTotalMs = total;
      publishToTracy(m_lastResults, total);
      uint64_t fb = 0, fe = 0;
      if (!slot.scopes.empty() && slot.scopes[0].beginIdx != UINT32_MAX &&
          slot.scopes[0].endIdx != UINT32_MAX && slot.scopes[0].endIdx < n &&
          span(m_mtlScratch, slot.scopes[0].beginIdx, slot.scopes[0].endIdx, fb, fe))
        trackFrameGap(fb, fe, slot.timelineValue);
    }
    return;
  }
#endif
#if (DEVICE_IMPL_VULKAN)
  if (RIIsTargetSelected(RI_DEVICE_API_VK) && device && device->vk.device) {
    uint64_t bestValue = 0;
    for (auto &slot : m_slots) {
      if (slot.resolved || slot.timelineValue == 0 ||
          slot.timelineValue > completedTimeline)
        continue;
      slot.resolved = true;
      if (slot.auxWritten && slot.auxPool) {
        slot.auxWritten = false;
        uint64_t aux[2] = {};
        if (vkGetQueryPoolResults(device->vk.device, slot.auxPool, 0, 2,
                                  sizeof(aux), aux, sizeof(uint64_t),
                                  VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
          const uint64_t b = aux[0] & m_validBitsMask;
          const uint64_t e = aux[1] & m_validBitsMask;
          if (e >= b) {
            m_lastBlasMs = float(double(e - b) * m_ticksToMs);
#ifdef TRACY_ENABLE
            TracyPlot("GPU blas ms", m_lastBlasMs);
#endif
          }
        }
      }
      if (slot.queryCount == 0)
        continue;
      uint64_t data[kMaxQueries] = {};
      const VkResult r = vkGetQueryPoolResults(
          device->vk.device, slot.pool, 0, slot.queryCount,
          sizeof(uint64_t) * slot.queryCount, data, sizeof(uint64_t),
          VK_QUERY_RESULT_64_BIT);
      if (r != VK_SUCCESS || slot.timelineValue < bestValue)
        continue;
      bestValue = slot.timelineValue;
      m_lastResults.clear();
      m_lastResults.reserve(slot.scopes.size());
      float total = 0.0f;
      for (const Scope &sc : slot.scopes) {
        float ms = 0.0f;
        if (sc.beginIdx != UINT32_MAX && sc.endIdx != UINT32_MAX) {
          const uint64_t b = data[sc.beginIdx] & m_validBitsMask;
          const uint64_t e = data[sc.endIdx] & m_validBitsMask;
          if (e >= b) {
            const double elapsed = (double)(e - b) * m_ticksToMs;
            if (std::isfinite(elapsed) && elapsed <= (double)FLT_MAX)
              ms = (float)elapsed;
          }
        }
        m_lastResults.push_back(GpuPassTiming{sc.name, ms, sc.depth});
        if (sc.depth == 0)
          total += ms;
      }
      m_lastTotalMs = total;
      publishToTracy(m_lastResults, total);
      if (!slot.scopes.empty() && slot.scopes[0].beginIdx != UINT32_MAX &&
          slot.scopes[0].endIdx != UINT32_MAX)
        trackFrameGap(data[slot.scopes[0].beginIdx] & m_validBitsMask,
                      data[slot.scopes[0].endIdx] & m_validBitsMask,
                      slot.timelineValue);
    }
    return;
  }
#endif
#if (DEVICE_IMPL_D3D12)
  if (RIIsTargetSelected(RI_DEVICE_API_D3D12)) {
    uint64_t bestValue = 0;
    for (auto &slot : m_slots) {
      if (slot.resolved || slot.timelineValue == 0 ||
          slot.timelineValue > completedTimeline)
        continue;
      slot.resolved = true;
      if (slot.queryCount == 0 || !slot.mapped || slot.timelineValue < bestValue)
        continue;
      bestValue = slot.timelineValue;
      m_lastResults.clear();
      m_lastResults.reserve(slot.scopes.size());
      float total = 0.0f;
      for (const Scope &sc : slot.scopes) {
        float ms = 0.0f;
        if (sc.beginIdx != UINT32_MAX && sc.endIdx != UINT32_MAX) {
          const uint64_t b = slot.mapped[sc.beginIdx];
          const uint64_t e = slot.mapped[sc.endIdx];
          if (e >= b) {
            const double elapsed = (double)(e - b) * m_ticksToMs;
            if (std::isfinite(elapsed) && elapsed <= (double)FLT_MAX)
              ms = (float)elapsed;
          }
        }
        m_lastResults.push_back(GpuPassTiming{sc.name, ms, sc.depth});
        if (sc.depth == 0)
          total += ms;
      }
      m_lastTotalMs = total;
      publishToTracy(m_lastResults, total);
      if (!slot.scopes.empty() && slot.scopes[0].beginIdx != UINT32_MAX &&
          slot.scopes[0].endIdx != UINT32_MAX)
        trackFrameGap(slot.mapped[slot.scopes[0].beginIdx],
                      slot.mapped[slot.scopes[0].endIdx], slot.timelineValue);
    }
  }
#else
  (void)device;
  (void)completedTimeline;
#endif
}

