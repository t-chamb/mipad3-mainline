/*
 * Copyright (C) 2021 The Android Open Source Project
 * Changes for the Xiaomi Mi Pad 3 (cappu), 2026.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Health HAL for the Mi Pad 3: the AOSP default service (hardware/interfaces/health/aidl/default)
 * with one device rule.
 *
 * The bq27520 fuel gauge raises its state-of-charge threshold flags (SOC1, SOCF) whenever the
 * battery voltage under load comes near the gauge's terminate voltage, not only near empty: at 18%
 * and the 1.0-1.5 A of a boot on a 500 mA USB port it sags to about 3.44 V and the flags come and
 * go within seconds. Mainline's bq27xxx driver reports SOCF as capacity level Critical and either
 * flag as health Dead, and Android shuts down at once on Critical, charger or not. The stock
 * system never read these flags and shut down at 0%. So: Critical only at 0%, and no Dead from
 * these flags while there is charge left; everything else comes from the kernel unchanged.
 */

#include <android-base/logging.h>
#include <android/binder_interface_utils.h>
#include <health-impl/Health.h>
#include <health/utils.h>

#ifndef CHARGER_FORCE_NO_UI
#define CHARGER_FORCE_NO_UI 0
#endif

#if !CHARGER_FORCE_NO_UI
#include <health-impl/ChargerUtils.h>
#endif

using aidl::android::hardware::health::BatteryCapacityLevel;
using aidl::android::hardware::health::BatteryHealth;
using aidl::android::hardware::health::HalHealthLoop;
using aidl::android::hardware::health::Health;
using aidl::android::hardware::health::HealthInfo;

#if !CHARGER_FORCE_NO_UI
using aidl::android::hardware::health::charger::ChargerCallback;
using aidl::android::hardware::health::charger::ChargerModeMain;
#endif

namespace {

class CappuHealth : public Health {
  public:
    using Health::Health;

    void UpdateHealthInfo(HealthInfo* info) override {
        if (info->batteryLevel <= 0) return;
        if (info->batteryCapacityLevel == BatteryCapacityLevel::CRITICAL) {
            info->batteryCapacityLevel = BatteryCapacityLevel::LOW;
            if (!mReported) {
                LOG(INFO) << "gauge reports Critical at " << info->batteryLevel << "% ("
                          << info->batteryVoltageMillivolts << " mV); taken as Low";
                mReported = true;
            }
        }
        // bq27xxx's Dead comes only from the SOC1/SOCF flags; heat and cold are reported apart
        if (info->batteryHealth == BatteryHealth::DEAD) info->batteryHealth = BatteryHealth::GOOD;
    }

  private:
    bool mReported = false;
};

constexpr const char* gInstanceName = "default";
constexpr std::string_view gChargerArg{"--charger"};

}  // namespace

int main(int argc, char** argv) {
#ifdef __ANDROID_RECOVERY__
    android::base::InitLogging(argv, android::base::KernelLogger);
#endif

    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder = ndk::SharedRefBase::make<CappuHealth>(gInstanceName, std::move(config));

    if (argc >= 2 && argv[1] == gChargerArg) {
#if !CHARGER_FORCE_NO_UI
        return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));
#endif
        LOG(INFO) << "Starting charger mode without UI.";
    } else {
        LOG(INFO) << "Starting health HAL.";
    }

    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
