// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "iree/hal/driver/amd/gpu/rocprofiler_observer.h"

#include <cstring>

#include "iree/testing/gtest.h"
#include "iree/testing/status_matchers.h"

namespace {

class RocprofilerObserverTest : public ::testing::Test {
 protected:
  void SetUp() override {
    iree_byte_span_t elf = iree_make_byte_span(nullptr, 4);
    IREE_ASSERT_OK(iree_allocator_clone(iree_allocator_system(),
                                        iree_make_const_byte_span("\x7f"
                                                                  "ELF",
                                                                  4),
                                        reinterpret_cast<void**>(&elf.data)));
    IREE_ASSERT_OK(iree_byte_sequence_create_from_span_move(
        &elf, iree_allocator_system(), &image_.source));
    identity_.type = AMDF_ENDPOINT_NATIVE_IDENTITY_TYPE_LINUX_DEVICE;
    identity_.value.linux_device.minor = 128;
    image_.byte_length = 4096;
  }
  void TearDown() override {
    iree_hal_amd_gpu_rocprofiler_observer_deinitialize(&adapter_);
    iree_byte_sequence_release(image_.source);
  }
  uint64_t Load(iree_hal_amd_gpu_rocprof_notify_load_fn_t fn,
                iree_allocator_t allocator = iree_allocator_system()) {
    iree_hal_amd_gpu_rocprofiler_observer_initialize_with(
        fn,
        [](uint64_t id) {
          EXPECT_EQ(id, 42u);
          return 0;
        },
        allocator, &adapter_);
    return adapter_.observer.on_load(adapter_.observer.user_data, &load_);
  }
  iree_hal_amd_gpu_rocprofiler_observer_t adapter_ = {};
  amdf_endpoint_native_identity_t identity_ = {};
  iree_hal_amd_gpu_image_t image_ = {};
  iree_hal_amd_gpu_code_object_load_t load_ = {&identity_, &image_, 0x1000, 0};
};

TEST_F(RocprofilerObserverTest, PublishesElfAndSymbolsAtRelocatedAddresses) {
  EXPECT_EQ(iree_hal_amd_gpu_rocprofiler_observer_get(&adapter_), nullptr);
  iree_hal_amd_gpu_metadata_kernel_t metadata[2] = {};
  metadata[0].name = IREE_SV("display");
  metadata[0].symbol_name = iree_make_string_view("name.kd.trailing", 7);
  metadata[0].kernarg_segment_size = 16;
  metadata[0].kernarg_segment_alignment = 8;
  metadata[0].group_segment_fixed_size = 32;
  metadata[0].private_segment_fixed_size = 64;
  metadata[0].vgpr_count = 4;
  metadata[0].sgpr_count = 12;
  metadata[0].agpr_count = 2;
  metadata[1].name = IREE_SV("fallback");
  iree_hal_amd_gpu_image_kernel_t kernels[2] = {
      {.descriptor_offset = 256, .entry_offset = 64},
      {.descriptor_offset = 512, .entry_offset = 640}};
  image_.virtual_base = 0x5000;
  image_.metadata.kernel_count = 2;
  image_.metadata.kernels = metadata;
  image_.kernels = kernels;
  const uint64_t handle =
      Load([](const iree_hal_amd_gpu_rocprof_code_object_load_t* info,
              uint64_t* id) {
        EXPECT_EQ(info->size, sizeof(*info));
        EXPECT_EQ(info->agent_id.type,
                  IREE_HAL_AMD_GPU_ROCPROF_AGENT_ID_DRM_RENDER_MINOR);
        EXPECT_EQ(info->agent_id.value.drm_render_minor, 128u);
        EXPECT_EQ(info->agent_id.reserved, 0u);
        EXPECT_EQ(info->load_base, 0x1000u);
        EXPECT_EQ(info->load_size, 4096u);
        EXPECT_EQ(info->load_delta, -0x4000);
        EXPECT_EQ(info->memory_size, 4u);
        EXPECT_EQ(std::memcmp(info->memory_base,
                              "\x7f"
                              "ELF",
                              4),
                  0);
        EXPECT_EQ(info->uri, nullptr);
        EXPECT_EQ(info->symbol_count, 2u);
        const auto& first = *info->symbols[0];
        EXPECT_EQ(first.size, sizeof(first));
        EXPECT_EQ(first.reserved, 0u);
        EXPECT_STREQ(first.kernel_name, "name.kd");
        EXPECT_EQ(first.kernel_object, 0x1100u);
        EXPECT_EQ(first.kernel_entry_address, 0x1040u);
        EXPECT_EQ(first.kernel_code_entry_byte_offset, -192);
        EXPECT_EQ(first.kernarg_segment_size, 16u);
        EXPECT_EQ(first.kernarg_segment_alignment, 8u);
        EXPECT_EQ(first.group_segment_size, 32u);
        EXPECT_EQ(first.private_segment_size, 64u);
        EXPECT_EQ(first.sgpr_count, 12u);
        EXPECT_EQ(first.arch_vgpr_count, 4u);
        EXPECT_EQ(first.accum_vgpr_count, 2u);
        EXPECT_STREQ(info->symbols[1]->kernel_name, "fallback");
        EXPECT_EQ(info->symbols[1]->kernel_code_entry_byte_offset, 128);
        *id = 42;
        return 0;
      });
  ASSERT_EQ(handle, 42u);
  const auto* observer = iree_hal_amd_gpu_rocprofiler_observer_get(&adapter_);
  ASSERT_NE(observer, nullptr);
  observer->on_unload(observer->user_data, handle);
}

TEST_F(RocprofilerObserverTest, EmptySymbolListAndSdkError) {
  EXPECT_EQ(Load([](const iree_hal_amd_gpu_rocprof_code_object_load_t* info,
                    uint64_t* id) {
              EXPECT_EQ(info->load_delta, 0x1000);
              EXPECT_EQ(info->symbol_count, 0u);
              EXPECT_EQ(info->symbols, nullptr);
              *id = 99;
              return 1;
            }),
            0u);
}

TEST_F(RocprofilerObserverTest, DistinguishesPhysicalAdaptersWithTheSameLuid) {
  static constexpr uint64_t kLuid = 0xFEDCBA9876543210ull;
  identity_.type = AMDF_ENDPOINT_NATIVE_IDENTITY_TYPE_WINDOWS_ADAPTER;
  identity_.value.windows_adapter.luid = kLuid;
  for (uint32_t index : {0u, 3u}) {
    identity_.value.windows_adapter.physical_adapter_index = index;
    uint64_t handle =
        Load([](const iree_hal_amd_gpu_rocprof_code_object_load_t* info,
                uint64_t* id) {
          EXPECT_EQ(info->agent_id.type,
                    IREE_HAL_AMD_GPU_ROCPROF_AGENT_ID_WINDOWS_ADAPTER);
          EXPECT_EQ(info->agent_id.reserved, 0u);
          const auto& adapter = info->agent_id.value.windows_adapter;
          EXPECT_EQ(adapter.luid, kLuid);
          EXPECT_EQ(adapter.reserved, 0u);
          *id = 1 + adapter.physical_adapter_index;
          return 0;
        });
    EXPECT_EQ(handle, 1u + index);
  }
}

TEST_F(RocprofilerObserverTest, SkipsUnsupportedIdentityAndScratchFailure) {
  auto unexpected = [](const iree_hal_amd_gpu_rocprof_code_object_load_t*,
                       uint64_t*) {
    ADD_FAILURE() << "unexpected SDK notification";
    return 0;
  };
  identity_.type = AMDF_ENDPOINT_NATIVE_IDENTITY_TYPE_NONE;
  EXPECT_EQ(Load(unexpected), 0u);
  identity_.type = AMDF_ENDPOINT_NATIVE_IDENTITY_TYPE_LINUX_DEVICE;
  iree_hal_amd_gpu_metadata_kernel_t metadata = {};
  image_.metadata.kernels = &metadata;
  image_.metadata.kernel_count = 1;
  EXPECT_EQ(Load(unexpected, iree_allocator_null()), 0u);
}

}  // namespace
