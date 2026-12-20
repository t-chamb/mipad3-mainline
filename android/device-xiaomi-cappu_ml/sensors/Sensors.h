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
 * ISensors for the Mi Pad 3. The FMQ and wake lock handling are those of
 * hardware/interfaces/sensors/aidl/default (Sensors.h); the sensors are made of the
 * IIO devices of the board (Source.h, Sensor.h), the gyroscope and the magnetometer
 * calibrated at run time (Calibration.h).
 */

#pragma once

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include <aidl/android/hardware/common/fmq/SynchronizedReadWrite.h>
#include <aidl/android/hardware/sensors/BnSensors.h>
#include <fmq/AidlMessageQueue.h>
#include <fmq/EventFlag.h>

#include "Calibration.h"
#include "Sensor.h"
#include "Source.h"

namespace aidl::android::hardware::sensors::cappu {

using ::aidl::android::hardware::common::fmq::MQDescriptor;
using ::aidl::android::hardware::common::fmq::SynchronizedReadWrite;
using ::android::AidlMessageQueue;
using ::android::hardware::EventFlag;

class Sensors : public BnSensors, public ISensorsEventCallback {
  public:
    Sensors();
    ~Sensors() override;

    ::ndk::ScopedAStatus activate(int32_t in_sensorHandle, bool in_enabled) override;
    ::ndk::ScopedAStatus batch(int32_t in_sensorHandle, int64_t in_samplingPeriodNs,
                               int64_t in_maxReportLatencyNs) override;
    ::ndk::ScopedAStatus configDirectReport(int32_t in_sensorHandle, int32_t in_channelHandle,
                                            ISensors::RateLevel in_rate,
                                            int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus flush(int32_t in_sensorHandle) override;
    ::ndk::ScopedAStatus getSensorsList(std::vector<SensorInfo>* _aidl_return) override;
    ::ndk::ScopedAStatus initialize(
            const MQDescriptor<Event, SynchronizedReadWrite>& in_eventQueueDescriptor,
            const MQDescriptor<int32_t, SynchronizedReadWrite>& in_wakeLockDescriptor,
            const std::shared_ptr<ISensorsCallback>& in_sensorsCallback) override;
    ::ndk::ScopedAStatus injectSensorData(const Event& in_event) override;
    ::ndk::ScopedAStatus registerDirectChannel(const ISensors::SharedMemInfo& in_mem,
                                               int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus setOperationMode(ISensors::OperationMode in_mode) override;
    ::ndk::ScopedAStatus unregisterDirectChannel(int32_t in_channelHandle) override;

    void postEvents(const std::vector<Event>& events, bool wakeup) override;

    // Before the process exits (main.cpp): writes the calibration that is not in its
    // file yet. The sensors keep running; estimates after this are not written.
    void writeCalibration();

  private:
    static constexpr const char* kWakeLockName = "SensorsHAL_WAKEUP";

    Sensor* addSensor(std::unique_ptr<Sensor> sensor);
    Sensor* findSensor(int32_t handle) const;
    void updateCalibrationInputs();
    void deleteEventFlagLocked();
    void readWakeLockFMQ();
    void updateWakeLock(int32_t eventsWritten, int32_t eventsHandled);

    // Calibration: the estimators listen to their sources while one of the sensors they
    // serve is on (updateCalibrationInputs()).
    std::unique_ptr<CalibrationStore> mCalibrationStore;
    std::unique_ptr<GyroCalibration> mGyroCalibration;
    std::unique_ptr<MagCalibration> mMagCalibration;
    std::mutex mCalibrationInputsLock;

    // the sensors by handle; filled in the constructor and never changed after
    std::map<int32_t, std::unique_ptr<Sensor>> mSensors;
    Sensor* mGyroscope = nullptr;
    Sensor* mGyroscopeUncalibrated = nullptr;
    Sensor* mMagneticField = nullptr;
    Sensor* mMagneticFieldUncalibrated = nullptr;

    // Event FMQ the sensor events are written to, and its event flag
    std::unique_ptr<AidlMessageQueue<Event, SynchronizedReadWrite>> mEventQueue;
    EventFlag* mEventQueueFlag = nullptr;
    // guards mEventQueue and mEventQueueFlag
    std::mutex mWriteLock;

    // Wake Lock FMQ: the framework says through it which WAKE_UP events it has handled
    std::unique_ptr<AidlMessageQueue<int32_t, SynchronizedReadWrite>> mWakeLockQueue;
    std::thread mWakeLockThread;
    std::atomic_bool mReadWakeLockQueueRun = false;

    std::shared_ptr<ISensorsCallback> mCallback;

    // guards the three below
    std::mutex mWakeLockLock;
    uint32_t mOutstandingWakeUpEvents = 0;
    int64_t mAutoReleaseWakeLockTime = 0;
    bool mHasWakeLock = false;

    // The hardware. Declared last, so destroyed first: that stops the threads that call
    // the sensors and the estimators above.
    std::unique_ptr<IioVectorSource> mAccelerometerSource;
    std::unique_ptr<IioVectorSource> mGyroscopeSource;
    std::unique_ptr<IioVectorSource> mMagnetometerSource;
    std::unique_ptr<IioLightSource> mLightSource;
};

}  // namespace aidl::android::hardware::sensors::cappu
