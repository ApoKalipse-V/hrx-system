// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifndef IREE_HAL_DRIVER_AMD_GPU_ROCPROFILER_OBSERVER_H_
#define IREE_HAL_DRIVER_AMD_GPU_ROCPROFILER_OBSERVER_H_

#include "iree/hal/driver/amd/gpu/code_object_observer.h"

#ifdef __cplusplus
extern "C" {
#endif

// Mirrors rocprofiler-sdk/experimental/code_object_notify.h from rocm-systems
// PR #17492 (header Git blob 1c8dc15d25026c6a44ade8ec0265d3039c3ee059).
// All pointers in a load descriptor are borrowed until notify_load returns.
enum {
  IREE_HAL_AMD_GPU_ROCPROF_AGENT_ID_DRM_RENDER_MINOR = 2,
  IREE_HAL_AMD_GPU_ROCPROF_AGENT_ID_WINDOWS_ADAPTER = 3,
};

typedef struct iree_hal_amd_gpu_rocprof_agent_id_t {
  // SDK namespace selecting the active payload (not the libamdf type).
  uint32_t type;
  // Must be zero in the pinned ABI.
  uint32_t reserved;
  union {
    // SDK agent handle for callers that enumerate SDK agents; unused by HRX.
    struct {
      uint64_t handle;
    } agent_id;
    // Minor of the Linux DRM render node.
    uint32_t drm_render_minor;
    struct {
      // All 64 bits of the logical adapter's LUID.
      uint64_t luid;
      // Physical adapter within that logical adapter.
      uint32_t physical_adapter_index;
      // Must be zero in the pinned ABI.
      uint32_t reserved;
    } windows_adapter;
    // SDK reserves a fixed 16-byte payload for all namespaces.
    uint8_t raw[16];
  } value;
} iree_hal_amd_gpu_rocprof_agent_id_t;

typedef struct iree_hal_amd_gpu_rocprof_kernel_symbol_t {
  // Size in bytes of this ABI descriptor.
  uint64_t size;
  // NUL-terminated ELF symbol name (normally the .kd symbol).
  const char* kernel_name;
  // GPU address of the kernel descriptor.
  uint64_t kernel_object;
  // GPU address of the first instruction.
  uint64_t kernel_entry_address;
  // Signed byte offset from the descriptor to the first instruction.
  int64_t kernel_code_entry_byte_offset;
  // Size of the kernel argument block in bytes.
  uint32_t kernarg_segment_size;
  // Required alignment of the argument block in bytes.
  uint32_t kernarg_segment_alignment;
  // Static LDS bytes per workgroup.
  uint32_t group_segment_size;
  // Static scratch bytes per work-item.
  uint32_t private_segment_size;
  // Allocated scalar registers.
  uint32_t sgpr_count;
  // Allocated architectural vector registers (excluding accumulators).
  uint32_t arch_vgpr_count;
  // Allocated accumulator vector registers.
  uint32_t accum_vgpr_count;
  // Must be zero in the pinned ABI.
  uint32_t reserved;
} iree_hal_amd_gpu_rocprof_kernel_symbol_t;

typedef struct iree_hal_amd_gpu_rocprof_code_object_load_t {
  // Size in bytes of this ABI descriptor.
  uint64_t size;
  // Endpoint on which this placement was loaded.
  iree_hal_amd_gpu_rocprof_agent_id_t agent_id;
  // GPU address of the lowest loaded segment.
  uint64_t load_base;
  // Loaded GPU address extent in bytes, including gaps between segments.
  uint64_t load_size;
  // Signed relocation in bytes: load_base minus the linked ELF virtual base.
  int64_t load_delta;
  // Host pointer to the original ELF bytes, not the relocated GPU image.
  const void* memory_base;
  // Length of the original ELF in bytes.
  uint64_t memory_size;
  // Optional source URI; NULL lets the SDK synthesize one.
  const char* uri;
  // Borrowed array of descriptor pointers, not an array of inline descriptors.
  const iree_hal_amd_gpu_rocprof_kernel_symbol_t** symbols;
  // Number of pointers in symbols; zero for an image with no kernels.
  uint64_t symbol_count;
} iree_hal_amd_gpu_rocprof_code_object_load_t;

typedef int (*iree_hal_amd_gpu_rocprof_notify_load_fn_t)(
    const iree_hal_amd_gpu_rocprof_code_object_load_t* info,
    uint64_t* out_code_object_id);
typedef int (*iree_hal_amd_gpu_rocprof_notify_unload_fn_t)(
    uint64_t code_object_id);

// Device-owned adapter. A zeroed adapter has no observer callbacks.
typedef struct iree_hal_amd_gpu_rocprofiler_observer_t {
  // Interface borrowed by executables; its user_data points back here.
  iree_hal_amd_gpu_code_object_observer_t observer;
  // SDK entry point assigning a code-object ID to a placement.
  iree_hal_amd_gpu_rocprof_notify_load_fn_t notify_load;
  // Paired SDK entry point retiring that ID.
  iree_hal_amd_gpu_rocprof_notify_unload_fn_t notify_unload;
  // Allocator for call-local symbol descriptors and names.
  iree_allocator_t host_allocator;
  // Device-held RTLD_NOLOAD reference, or NULL for borrowed entry points.
  void* library;
} iree_hal_amd_gpu_rocprofiler_observer_t;

// Returns the device-owned interface, or NULL when no SDK is bound.
static inline const iree_hal_amd_gpu_code_object_observer_t*
iree_hal_amd_gpu_rocprofiler_observer_get(
    const iree_hal_amd_gpu_rocprofiler_observer_t* adapter) {
  return adapter->observer.on_load ? &adapter->observer : NULL;
}

// Discovers a resident SDK in the current process at device creation.
void iree_hal_amd_gpu_rocprofiler_observer_initialize(
    iree_allocator_t host_allocator,
    iree_hal_amd_gpu_rocprofiler_observer_t* out);

// Binds a pair of entry points borrowed through deinitialization. Once
// initialized, the adapter's address must remain stable.
void iree_hal_amd_gpu_rocprofiler_observer_initialize_with(
    iree_hal_amd_gpu_rocprof_notify_load_fn_t notify_load,
    iree_hal_amd_gpu_rocprof_notify_unload_fn_t notify_unload,
    iree_allocator_t host_allocator,
    iree_hal_amd_gpu_rocprofiler_observer_t* out);

void iree_hal_amd_gpu_rocprofiler_observer_deinitialize(
    iree_hal_amd_gpu_rocprofiler_observer_t* adapter);

#ifdef __cplusplus
}  // extern "C"
#endif

#endif  // IREE_HAL_DRIVER_AMD_GPU_ROCPROFILER_OBSERVER_H_
