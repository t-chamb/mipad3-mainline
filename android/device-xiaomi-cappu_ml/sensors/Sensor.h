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
 * The sensors of Android: each listens to a hardware source (Source.h) while the
 * framework has it on, at the period the framework asked for, and makes events of its
 * samples. Structure after hardware/interfaces/sensors/aidl/default (Sensor.h).
 */

#pragma once

#include <mutex>
#include <string>
#include <vector>

#include <aidl/android/hardware/sensors/BnSensors.h>

#include "Calibration.h"
#include "Source.h"

namespace aidl::android::hardware::sensors::cappu {

class ISensorsEventCallback {
  public:
    virtual ~ISensorsEventCallback() = default;
    virtual void postEvents(const std::vector<Event>& events, bool wakeup) = 0;
};

// What a sensor reports besides its source's figures.
struct SensorSpec {
    int32_t handle;
    SensorType type;
    std::string name;
    std::string vendor;
    float powerMa;  // datasheet, normal mode
};

class Sensor : public SampleListener {
  public:
    using EventPayload = Event::EventPayload;

    // flags: the reporting mode (SensorInfo::SENSOR_FLAG_BITS_*)
    Sensor(const SensorSpec& spec, int32_t flags, Source* source, ISensorsEventCallback* callback);

    const SensorInfo& getSensorInfo() const { return mInfo; }

    void activate(bool enable);
    void batch(int64_t samplingPeriodNs);
    ::ndk::ScopedAStatus flush();

    // The sampling period it runs at, 0 if it is off.
    int64_t activePeriodNs() const;

    void onSample(const Sample& sample) override;

  protected:
    virtual void makePayload(const Sample& sample, EventPayload* payload) const = 0;

  private:
    bool isOnChange() const;
    bool isWakeUp() const;

    SensorInfo mInfo;
    Source* const mSource;
    ISensorsEventCallback* const mCallback;

    // Guards everything below. Held while an event is posted, so that a flush complete
    // comes after every event posted before the flush.
    mutable std::mutex mMutex;
    bool mEnabled = false;
    int64_t mSamplingPeriodNs;
    int64_t mEnabledSinceNs = 0;
    // on-change sensors: the last value reported since the sensor was enabled
    bool mHavePrevious = false;
    EventPayload mPrevious;
};

// Accelerometer, gyroscope, magnetic field: the sample less the bias of the
// calibration, with its accuracy; without a calibration the sample as it is, of high
// accuracy.
class VectorSensor : public Sensor {
  public:
    VectorSensor(const SensorSpec& spec, Source* source, const Calibration* calibration,
                 ISensorsEventCallback* callback);

  protected:
    void makePayload(const Sample& sample, EventPayload* payload) const override;

  private:
    const Calibration* const mCalibration;
};

// Gyroscope and magnetic field uncalibrated: the sample and, apart, the bias the
// calibrated sensor takes off it.
class UncalibratedSensor : public Sensor {
  public:
    UncalibratedSensor(const SensorSpec& spec, Source* source, const Calibration* calibration,
                       ISensorsEventCallback* callback);

  protected:
    void makePayload(const Sample& sample, EventPayload* payload) const override;

  private:
    const Calibration* const mCalibration;
};

// Ambient light, in lux: an on-change sensor.
class LightSensor : public Sensor {
  public:
    LightSensor(const SensorSpec& spec, Source* source, ISensorsEventCallback* callback);

  protected:
    void makePayload(const Sample& sample, EventPayload* payload) const override;
};

}  // namespace aidl::android::hardware::sensors::cappu
