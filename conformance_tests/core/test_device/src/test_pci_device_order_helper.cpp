/*
 *
 * Copyright (C) 2023 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "utils/utils.hpp"
#include "utils/utils_child.hpp"
#include "test_harness/test_harness.hpp"
#include "logging/logging.hpp"

namespace lzt = level_zero_tests;

int main(int argc, char **argv) {
  return lzt::run_child([] {
    ASSERT_ZE_RESULT_SUCCESS(zeInit(0));

    // The parent counts the devices of the same driver.
    const auto devices = lzt::get_devices(lzt::get_default_driver());
    EXPECT_FALSE(devices.empty());
    for (auto device : devices) {
      ze_pci_ext_properties_t pci_properties = {};
      pci_properties.stype = ZE_STRUCTURE_TYPE_PCI_EXT_PROPERTIES;
      const ze_result_t result =
          zeDevicePciGetPropertiesExt(device, &pci_properties);
      if (result == ZE_RESULT_ERROR_UNSUPPORTED_FEATURE) {
        lzt::skip_child("zeDevicePciGetPropertiesExt is not supported");
      }
      ASSERT_ZE_RESULT_SUCCESS(result);
      std::cout << pci_properties.address.domain << ":"
                << pci_properties.address.bus << ":"
                << pci_properties.address.device << "."
                << pci_properties.address.function << std::endl;
    }
  });
}
