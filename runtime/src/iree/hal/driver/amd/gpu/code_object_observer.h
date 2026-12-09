// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifndef IREE_HAL_DRIVER_AMD_GPU_CODE_OBJECT_OBSERVER_H_
#define IREE_HAL_DRIVER_AMD_GPU_CODE_OBJECT_OBSERVER_H_

#include "amdf/base.h"
#include "iree/hal/driver/amd/gpu/image/image.h"

#ifdef __cplusplus
extern "C" {
#endif  // __cplusplus

// Facts borrowed for one synchronous placement notification.
typedef struct iree_hal_amd_gpu_code_object_load_t {
  // Native identity of the endpoint on which this placement was loaded.
  const amdf_endpoint_native_identity_t* native_identity;
  // Parsed executable and its contiguous source bytes, shared by all placements.
  const iree_hal_amd_gpu_image_t* image;
  // GPU address of image-relative byte zero for this placement.
  uint64_t load_base;
  // Native queue ordinal for a TSAN placement; zero for a shared placement.
  uint32_t queue_ordinal;
} iree_hal_amd_gpu_code_object_load_t;

// Device-owned, immutable, and live through release of all its executables.
// Calls may overlap on different placements. Callbacks run on the loading or
// releasing thread and may hold the TSAN queue registry lock. They must not
// create, destroy, submit to, or wait on resources of the originating device.
typedef struct iree_hal_amd_gpu_code_object_observer_t {
  // Observer-owned context passed unchanged to both callbacks.
  void* user_data;
  // After code publication and before dispatch can select this placement.
  // Returns an opaque handle or zero to decline the notification.
  uint64_t (*on_load)(void* user_data,
                      const iree_hal_amd_gpu_code_object_load_t* load);
  // Once per nonzero handle, after native use joins and before backing release.
  void (*on_unload)(void* user_data, uint64_t handle);
} iree_hal_amd_gpu_code_object_observer_t;

#ifdef __cplusplus
}  // extern "C"
#endif  // __cplusplus

#endif  // IREE_HAL_DRIVER_AMD_GPU_CODE_OBJECT_OBSERVER_H_
