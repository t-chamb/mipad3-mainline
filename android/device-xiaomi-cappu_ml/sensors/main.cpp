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

#define LOG_TAG "sensors-cappu"

#include <signal.h>
#include <stdlib.h>
#include <unistd.h>

#include <thread>

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

#include "Sensors.h"

using aidl::android::hardware::sensors::cappu::Sensors;

int main() {
    // At shutdown init stops the services with SIGTERM and gives them a few seconds
    // before SIGKILL (system/core/init/reboot.cpp). The HAL takes that time to write
    // the calibration its store has not written yet (it writes at most every few
    // seconds), then exits. SIGTERM is blocked before any thread starts, so that all of
    // them inherit the mask and only the thread below takes the signal.
    sigset_t termination;
    sigemptyset(&termination);
    sigaddset(&termination, SIGTERM);
    CHECK_EQ(pthread_sigmask(SIG_BLOCK, &termination, nullptr), 0);

    ABinderProcess_setThreadPoolMaxThreadCount(0);

    auto sensors = ndk::SharedRefBase::make<Sensors>();
    std::thread([sensors, termination] {
        int signal;
        if (sigwait(&termination, &signal) != 0) return;
        ALOGI("SIGTERM: writing the calibration and exiting");
        sensors->writeCalibration();
        _exit(EXIT_SUCCESS);
    }).detach();

    const std::string instance = std::string() + Sensors::descriptor + "/default";
    binder_status_t status =
            AServiceManager_addService(sensors->asBinder().get(), instance.c_str());
    CHECK_EQ(status, STATUS_OK);

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
