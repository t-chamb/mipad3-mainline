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

#include "Sensor.h"

#include <algorithm>

#include <utils/SystemClock.h>

using ::ndk::ScopedAStatus;

namespace aidl::android::hardware::sensors::cappu {

namespace {

// What a sensor that was enabled without a batch() call runs at (SENSOR_DELAY_NORMAL).
constexpr int64_t kDefaultSamplingPeriodNs = 200 * 1000 * 1000;

}  // namespace

Sensor::Sensor(const SensorSpec& spec, int32_t flags, Source* source,
               ISensorsEventCallback* callback)
    : mSource(source), mCallback(callback) {
    mInfo.sensorHandle = spec.handle;
    mInfo.name = spec.name;
    mInfo.vendor = spec.vendor;
    mInfo.version = 1;
    mInfo.type = spec.type;
    mInfo.typeAsString = "";
    mInfo.maxRange = source->maxRange();
    mInfo.resolution = source->resolution();
    mInfo.power = spec.powerMa;
    mInfo.minDelayUs = source->minDelayUs();
    mInfo.maxDelayUs = source->maxDelayUs();
    // nothing is batched in a FIFO: the events go out as they are read
    mInfo.fifoReservedEventCount = 0;
    mInfo.fifoMaxEventCount = 0;
    mInfo.requiredPermission = "";
    mInfo.flags = flags;

    mSamplingPeriodNs = std::clamp<int64_t>(kDefaultSamplingPeriodNs, mInfo.minDelayUs * 1000LL,
                                            mInfo.maxDelayUs * 1000LL);
}

bool Sensor::isOnChange() const {
    return (mInfo.flags & SensorInfo::SENSOR_FLAG_BITS_MASK_REPORTING_MODE) ==
           SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE;
}

bool Sensor::isWakeUp() const {
    return mInfo.flags & SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;
}

void Sensor::activate(bool enable) {
    std::lock_guard<std::mutex> lock(mMutex);
    if (mEnabled == enable) return;
    mEnabled = enable;
    if (enable) {
        // A sample the source was reading already belongs to the time before: the first
        // event comes from a read that starts now. An on-change sensor reports its
        // current value first.
        mEnabledSinceNs = ::android::elapsedRealtimeNano();
        mHavePrevious = false;
        mSource->subscribe(this, mSamplingPeriodNs);
    } else {
        mSource->unsubscribe(this);
    }
}

void Sensor::batch(int64_t samplingPeriodNs) {
    std::lock_guard<std::mutex> lock(mMutex);
    mSamplingPeriodNs = std::clamp<int64_t>(samplingPeriodNs, mInfo.minDelayUs * 1000LL,
                                            mInfo.maxDelayUs * 1000LL);
    if (mEnabled) mSource->subscribe(this, mSamplingPeriodNs);
}

int64_t Sensor::activePeriodNs() const {
    std::lock_guard<std::mutex> lock(mMutex);
    return mEnabled ? mSamplingPeriodNs : 0;
}

ScopedAStatus Sensor::flush() {
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mEnabled) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    // Nothing is batched: the flush is complete as soon as it is asked for.
    Event event;
    event.sensorHandle = mInfo.sensorHandle;
    event.sensorType = SensorType::META_DATA;
    event.timestamp = 0;
    event.payload.set<EventPayload::Tag::meta>(EventPayload::MetaData{
            .what = EventPayload::MetaData::MetaDataEventType::META_DATA_FLUSH_COMPLETE});
    mCallback->postEvents({event}, isWakeUp());
    return ScopedAStatus::ok();
}

void Sensor::onSample(const Sample& sample) {
    Event event;
    event.sensorHandle = mInfo.sensorHandle;
    event.sensorType = mInfo.type;
    event.timestamp = sample.timestampNs;
    makePayload(sample, &event.payload);

    std::lock_guard<std::mutex> lock(mMutex);
    if (!mEnabled || sample.timestampNs < mEnabledSinceNs) return;
    if (isOnChange()) {
        if (mHavePrevious && event.payload == mPrevious) return;
        mPrevious = event.payload;
        mHavePrevious = true;
    }
    mCallback->postEvents({event}, isWakeUp());
}

VectorSensor::VectorSensor(const SensorSpec& spec, Source* source, const Calibration* calibration,
                           ISensorsEventCallback* callback)
    : Sensor(spec, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE, source, callback),
      mCalibration(calibration) {}

void VectorSensor::makePayload(const Sample& sample, EventPayload* payload) const {
    Vec3 bias{};
    SensorStatus status = SensorStatus::ACCURACY_HIGH;
    if (mCalibration) mCalibration->get(&bias, &status);
    payload->set<EventPayload::Tag::vec3>(EventPayload::Vec3{.x = sample.values[0] - bias[0],
                                                             .y = sample.values[1] - bias[1],
                                                             .z = sample.values[2] - bias[2],
                                                             .status = status});
}

UncalibratedSensor::UncalibratedSensor(const SensorSpec& spec, Source* source,
                                       const Calibration* calibration,
                                       ISensorsEventCallback* callback)
    : Sensor(spec, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE, source, callback),
      mCalibration(calibration) {}

void UncalibratedSensor::makePayload(const Sample& sample, EventPayload* payload) const {
    Vec3 bias;
    SensorStatus status;
    mCalibration->get(&bias, &status);
    payload->set<EventPayload::Tag::uncal>(EventPayload::Uncal{.x = sample.values[0],
                                                               .y = sample.values[1],
                                                               .z = sample.values[2],
                                                               .xBias = bias[0],
                                                               .yBias = bias[1],
                                                               .zBias = bias[2]});
}

LightSensor::LightSensor(const SensorSpec& spec, Source* source, ISensorsEventCallback* callback)
    : Sensor(spec, SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE, source, callback) {}

void LightSensor::makePayload(const Sample& sample, EventPayload* payload) const {
    payload->set<EventPayload::Tag::scalar>(sample.values[0]);
}

}  // namespace aidl::android::hardware::sensors::cappu
