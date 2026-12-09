// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "iree/hal/driver/amd/gpu/rocprofiler_observer.h"

#include <string.h>

#include "iree/base/checked_math.h"

#if defined(IREE_PLATFORM_LINUX) && UINTPTR_MAX == UINT64_MAX
#include <dlfcn.h>

static_assert(sizeof(iree_hal_amd_gpu_rocprof_agent_id_t) == 24, "SDK ABI");
static_assert(offsetof(iree_hal_amd_gpu_rocprof_agent_id_t, value) == 8,
              "SDK ABI");
static_assert(offsetof(iree_hal_amd_gpu_rocprof_agent_id_t,
                       value.windows_adapter.physical_adapter_index) == 16,
              "SDK ABI");
static_assert(sizeof(iree_hal_amd_gpu_rocprof_kernel_symbol_t) == 72,
              "SDK ABI");
static_assert(offsetof(iree_hal_amd_gpu_rocprof_kernel_symbol_t, kernel_name) ==
                  8,
              "SDK ABI");
static_assert(sizeof(iree_hal_amd_gpu_rocprof_code_object_load_t) == 96,
              "SDK ABI");
static_assert(offsetof(iree_hal_amd_gpu_rocprof_code_object_load_t,
                       load_base) == 32,
              "SDK ABI");
static_assert(offsetof(iree_hal_amd_gpu_rocprof_code_object_load_t, symbols) ==
                  80,
              "SDK ABI");
#endif

static iree_string_view_t iree_hal_amd_gpu_rocprof_kernel_name(
    const iree_hal_amd_gpu_metadata_kernel_t* kernel) {
  return kernel->symbol_name.size ? kernel->symbol_name : kernel->name;
}

static uint64_t iree_hal_amd_gpu_rocprofiler_on_load(
    void* user_data, const iree_hal_amd_gpu_code_object_load_t* load) {
  iree_hal_amd_gpu_rocprofiler_observer_t* adapter = user_data;
  const amdf_endpoint_native_identity_t* identity = load->native_identity;
  iree_hal_amd_gpu_rocprof_agent_id_t agent_id = {0};
  switch (identity->type) {
    case AMDF_ENDPOINT_NATIVE_IDENTITY_TYPE_LINUX_DEVICE:
      agent_id.type = IREE_HAL_AMD_GPU_ROCPROF_AGENT_ID_DRM_RENDER_MINOR;
      agent_id.value.drm_render_minor = identity->value.linux_device.minor;
      break;
    case AMDF_ENDPOINT_NATIVE_IDENTITY_TYPE_WINDOWS_ADAPTER:
      agent_id.type = IREE_HAL_AMD_GPU_ROCPROF_AGENT_ID_WINDOWS_ADAPTER;
      agent_id.value.windows_adapter.luid =
          identity->value.windows_adapter.luid;
      agent_id.value.windows_adapter.physical_adapter_index =
          identity->value.windows_adapter.physical_adapter_index;
      break;
    default:
      return 0;
  }

  const iree_hal_amd_gpu_image_t* image = load->image;
  iree_const_byte_span_t elf;
  if (!iree_byte_sequence_try_get_contiguous_span(image->source, &elf)) {
    IREE_ASSERT(false, "native executable storage must be contiguous");
    return 0;
  }

  const iree_host_size_t count = image->metadata.kernel_count;
  // One call-local allocation for descriptors, pointers and terminated names.
  iree_hal_amd_gpu_rocprof_kernel_symbol_t* symbols = NULL;
  const iree_hal_amd_gpu_rocprof_kernel_symbol_t** pointers = NULL;
  if (count) {
    iree_host_size_t bytes = 0;
    if (!iree_host_size_checked_mul_add(
            0, count, sizeof(*symbols) + sizeof(*pointers) + 1, &bytes)) {
      return 0;
    }
    for (iree_host_size_t i = 0; i < count; ++i) {
      iree_string_view_t name =
          iree_hal_amd_gpu_rocprof_kernel_name(&image->metadata.kernels[i]);
      if (!iree_host_size_checked_add(bytes, name.size, &bytes)) {
        return 0;
      }
    }
    iree_status_t status = iree_allocator_malloc_uninitialized(
        adapter->host_allocator, bytes, (void**)&symbols);
    if (!iree_status_is_ok(status)) {
      iree_status_ignore(status);
      return 0;
    }
    pointers =
        (const iree_hal_amd_gpu_rocprof_kernel_symbol_t**)(symbols + count);
    char* cursor = (char*)(pointers + count);
    for (iree_host_size_t i = 0; i < count; ++i) {
      const iree_hal_amd_gpu_metadata_kernel_t* meta =
          &image->metadata.kernels[i];
      const iree_hal_amd_gpu_image_kernel_t* kernel = &image->kernels[i];
      iree_string_view_t name = iree_hal_amd_gpu_rocprof_kernel_name(meta);
      if (name.size) {
        memcpy(cursor, name.data, name.size);
      }
      cursor[name.size] = '\0';
      symbols[i] = (iree_hal_amd_gpu_rocprof_kernel_symbol_t){
          .size = sizeof(*symbols),
          .kernel_name = cursor,
          .kernel_object = load->load_base + kernel->descriptor_offset,
          .kernel_entry_address = load->load_base + kernel->entry_offset,
          .kernel_code_entry_byte_offset =
              (int64_t)(kernel->entry_offset - kernel->descriptor_offset),
          .kernarg_segment_size = meta->kernarg_segment_size,
          .kernarg_segment_alignment = meta->kernarg_segment_alignment,
          .group_segment_size = meta->group_segment_fixed_size,
          .private_segment_size = meta->private_segment_fixed_size,
          .sgpr_count = meta->sgpr_count,
          .arch_vgpr_count = meta->vgpr_count,
          .accum_vgpr_count = meta->agpr_count,
      };
      pointers[i] = &symbols[i];
      cursor += name.size + 1;
    }
  }

  const iree_hal_amd_gpu_rocprof_code_object_load_t info = {
      .size = sizeof(info),
      .agent_id = agent_id,
      .load_base = load->load_base,
      .load_size = image->byte_length,
      .load_delta = (int64_t)(load->load_base - image->virtual_base),
      .memory_base = elf.data,
      .memory_size = elf.data_length,
      .symbols = pointers,
      .symbol_count = count,
  };
  uint64_t id = 0;
  int status = adapter->notify_load(&info, &id);
  iree_allocator_free(adapter->host_allocator, symbols);
  return status == 0 ? id : 0;
}

static void iree_hal_amd_gpu_rocprofiler_on_unload(void* user_data,
                                                   uint64_t id) {
  iree_hal_amd_gpu_rocprofiler_observer_t* adapter = user_data;
  (void)adapter->notify_unload(id);
}

void iree_hal_amd_gpu_rocprofiler_observer_initialize_with(
    iree_hal_amd_gpu_rocprof_notify_load_fn_t notify_load,
    iree_hal_amd_gpu_rocprof_notify_unload_fn_t notify_unload,
    iree_allocator_t host_allocator,
    iree_hal_amd_gpu_rocprofiler_observer_t* out) {
  IREE_ASSERT(notify_load && notify_unload);
  *out = (iree_hal_amd_gpu_rocprofiler_observer_t){
      .observer = {.user_data = out,
                   .on_load = iree_hal_amd_gpu_rocprofiler_on_load,
                   .on_unload = iree_hal_amd_gpu_rocprofiler_on_unload},
      .notify_load = notify_load,
      .notify_unload = notify_unload,
      .host_allocator = host_allocator,
  };
}

#if defined(IREE_PLATFORM_LINUX) && UINTPTR_MAX == UINT64_MAX
static bool iree_hal_amd_gpu_rocprofiler_try_bind(
    void* scope, iree_allocator_t host_allocator,
    iree_hal_amd_gpu_rocprofiler_observer_t* out) {
  void* load = dlsym(scope, "rocprofiler_notify_code_object_load");
  void* unload = dlsym(scope, "rocprofiler_notify_code_object_unload");
  Dl_info load_info, unload_info;
  if (!load || !unload || !dladdr(load, &load_info) ||
      !dladdr(unload, &unload_info) ||
      load_info.dli_fbase != unload_info.dli_fbase) {
    return false;
  }
  iree_hal_amd_gpu_rocprofiler_observer_initialize_with(
      (iree_hal_amd_gpu_rocprof_notify_load_fn_t)load,
      (iree_hal_amd_gpu_rocprof_notify_unload_fn_t)unload, host_allocator, out);
  return true;
}
#endif

void iree_hal_amd_gpu_rocprofiler_observer_initialize(
    iree_allocator_t host_allocator,
    iree_hal_amd_gpu_rocprofiler_observer_t* out) {
  *out = (iree_hal_amd_gpu_rocprofiler_observer_t){0};
#if defined(IREE_PLATFORM_LINUX) && UINTPTR_MAX == UINT64_MAX
  // Acquire a device-scoped reference even when the caller loaded the SDK
  // RTLD_LOCAL. Never bring a profiler into an unprofiled process.
  const char* const names[] = {"librocprofiler-sdk.so.1",
                               "librocprofiler-sdk.so"};
  for (iree_host_size_t i = 0; i < IREE_ARRAYSIZE(names); ++i) {
    void* library = dlopen(names[i], RTLD_LAZY | RTLD_NOLOAD);
    if (!library) {
      continue;
    }
    if (iree_hal_amd_gpu_rocprofiler_try_bind(library, host_allocator, out)) {
      out->library = library;
      return;
    }
    dlclose(library);
  }
  // Also support symbols directly exported by the application or a preload.
  iree_hal_amd_gpu_rocprofiler_try_bind(RTLD_DEFAULT, host_allocator, out);
#endif
}

void iree_hal_amd_gpu_rocprofiler_observer_deinitialize(
    iree_hal_amd_gpu_rocprofiler_observer_t* adapter) {
#if defined(IREE_PLATFORM_LINUX) && UINTPTR_MAX == UINT64_MAX
  if (adapter->library) {
    dlclose(adapter->library);
  }
#endif
  *adapter = (iree_hal_amd_gpu_rocprofiler_observer_t){0};
}
