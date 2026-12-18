/*
 *
 * Copyright (C) 2020-2024 Intel Corporation
 *
 * SPDX-License-Identifier: MIT
 *
 */

#include "gtest/gtest.h"

#include <unordered_map>

#include "logging/logging.hpp"
#include "utils/utils.hpp"
#include "test_harness/test_harness.hpp"

namespace lzt = level_zero_tests;
#include <level_zero/zes_api.h>

namespace {

#ifdef USE_ZESINIT
class TempModuleZesTest : public lzt::ZesSysmanCtsClass {
public:
  bool is_temp_supported = false;
};
#define TEMPERATURE_TEST TempModuleZesTest
#else // USE_ZESINIT
class TempModuleTest : public lzt::SysmanCtsClass {
public:
  bool is_temp_supported = false;
};
#define TEMPERATURE_TEST TempModuleTest
#endif // USE_ZESINIT

constexpr double max_valid_temperature = 125;
constexpr double min_valid_temperature = 10;

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenComponentCountZeroWhenRetrievingTempHandlesThenNonZeroCountIsReturned) {
  for (auto device : devices) {
    uint32_t count = lzt::get_temp_handle_count(device);
    if (count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenComponentCountZeroWhenRetrievingSysmanTempThenNotNullTempHandlesAreReturned) {
  for (auto device : devices) {
    uint32_t count = lzt::get_temp_handle_count(device);
    if (count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";

      auto temp_handles = lzt::get_temp_handles(device, count);
      ASSERT_EQ(temp_handles.size(), count);
      for (auto temp_handle : temp_handles) {
        ASSERT_NE(nullptr, temp_handle);
      }
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenInvalidComponentCountWhenRetrievingTempHandlesThenActualComponentCountIsUpdated) {
  for (auto device : devices) {
    uint32_t actual_count = lzt::get_temp_handle_count(device);
    if (actual_count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";
      lzt::get_temp_handles(device, actual_count);
      uint32_t test_count = actual_count + 1;
      lzt::get_temp_handles(device, test_count);
      EXPECT_EQ(test_count, actual_count);
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenValidComponentCountWhenCallingApiTwiceThenSimilarTempHandlesReturned) {
  for (auto device : devices) {
    uint32_t count = lzt::get_temp_handle_count(device);
    if (count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";

      auto temp_handlesInitial = lzt::get_temp_handles(device, count);
      for (auto temp_handle : temp_handlesInitial) {
        ASSERT_NE(nullptr, temp_handle);
      }

      count = 0;
      auto temp_handlesLater = lzt::get_temp_handles(device, count);
      for (auto temp_handle : temp_handlesLater) {
        ASSERT_NE(nullptr, temp_handle);
      }
      EXPECT_EQ(temp_handlesInitial, temp_handlesLater);
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenValidTempHandleWhenRetrievingTempPropertiesThenValidPropertiesAreReturned) {
  for (auto device : devices) {
    uint32_t count = lzt::get_temp_handle_count(device);
    if (count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";

      auto deviceProperties = lzt::get_sysman_device_properties(device);
      auto temp_handles = lzt::get_temp_handles(device, count);
      for (auto temp_handle : temp_handles) {
        ASSERT_NE(nullptr, temp_handle);
        auto properties = lzt::get_temp_properties(temp_handle);
        if (properties.onSubdevice) {
          EXPECT_LT(properties.subdeviceId, deviceProperties.numSubdevices);
        }
        EXPECT_GE(properties.type, ZES_TEMP_SENSORS_GLOBAL);
      }
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenValidTempHandleWhenRetrievingTempPropertiesThenExpectSamePropertiesReturnedTwice) {
  for (auto device : devices) {
    uint32_t count = lzt::get_temp_handle_count(device);
    if (count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";

      auto temp_handles = lzt::get_temp_handles(device, count);
      for (auto temp_handle : temp_handles) {
        ASSERT_NE(nullptr, temp_handle);
        auto properties_initial = lzt::get_temp_properties(temp_handle);
        auto properties_later = lzt::get_temp_properties(temp_handle);
        EXPECT_EQ(properties_initial.type, properties_later.type);
        if (properties_initial.onSubdevice && properties_later.onSubdevice) {
          EXPECT_EQ(properties_initial.subdeviceId,
                    properties_later.subdeviceId);
        }
        EXPECT_EQ(properties_initial.isThreshold1Supported,
                  properties_later.isThreshold1Supported);
        EXPECT_EQ(properties_initial.isCriticalTempSupported,
                  properties_later.isCriticalTempSupported);
        EXPECT_EQ(properties_initial.isThreshold2Supported,
                  properties_later.isThreshold2Supported);
      }
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

LZT_TEST_F(
    TEMPERATURE_TEST,
    GivenValidTempHandleWhenRetrievingTempStateThenValidStateIsReturned) {
  for (auto device : devices) {
    uint32_t count = lzt::get_temp_handle_count(device);
    if (count > 0) {
      is_temp_supported = true;
      LOG_INFO << "Temperature handles are available on this device!";

      std::unordered_map<zes_temp_sensors_t, double> max_temperature_per_type;

      auto temp_handles = lzt::get_temp_handles(device, count);
      for (auto temp_handle : temp_handles) {
        ASSERT_NE(nullptr, temp_handle);
        auto properties = lzt::get_temp_properties(temp_handle);
        auto current_temperature = lzt::get_temp_state(temp_handle);
        EXPECT_LE(current_temperature, max_valid_temperature);
        auto &max_temperature = max_temperature_per_type[properties.type];
        if (current_temperature > max_temperature) {
          max_temperature = current_temperature;
        }
      }

      for (const auto &[sensor_type, max_temperature] :
           max_temperature_per_type) {
        LOG_DEBUG << "Maximum temperature reported by "
                  << lzt::to_string(sensor_type)
                  << " sensor(s): " << max_temperature;
        EXPECT_GE(max_temperature, min_valid_temperature);
      }
    } else {
      LOG_INFO << "No temperature handles found for this device!";
    }
  }

  if (!is_temp_supported) {
    FAIL() << "No temperature handles found on any of the devices!";
  }
}

} // namespace
